#include <cstdio>
#include "PlaybackEngine.h"

#include <set>

#include <juce_audio_basics/juce_audio_basics.h>
// for MessageManager::callAsync(): the install half of an asynchronous load has to run on the
// message thread (review M-1). juce_events is a dependency of every target that compiles this
// file, including the headless core tests, which never call the async path.
#include <juce_events/juce_events.h>

#include "chips/ChipTypes.h"		// PitchSource: the pitch report names where a note came from
#include "playback/BackendRegistry.h"
#include "playback/SessionState.h"

namespace toybox
{

PlaybackEngine::PlaybackEngine (void)
{
	seekThread = std::thread ([this] { runSeekWorker (); });
}

PlaybackEngine::~PlaybackEngine (void)
{
	// A result that is already queued on the message loop must see this before it touches the
	// engine, and the worker has to be gone before the lock (and the object) does: the pool is
	// stopped here, and the job itself only touches its own copies, so interrupting it is safe.
	// The timeout keeps a pathological build from hanging the host on teardown.
	alive->store (false);
	loadPool.removeAllJobs (true, 3000);

	// The worker may be inside a replay holding the lock, so it is stopped and joined before the
	// lock is taken below.
	seekThreadShouldStop.store (true);
	seekCv.notify_all ();

	if (seekThread.joinable ())
	{
		seekThread.join ();
	}

	const juce::ScopedLock sl (lock);
	resetState();
}

//==============================================================================
// message thread

double PlaybackEngine::outputSampleRate (void) const
{
	const juce::ScopedLock sl (lock);
	return sampleRate;
}

void PlaybackEngine::prepare (double newSampleRate, int maxBlock)
{
	bool needsRebuild = false;

	{
		const juce::ScopedLock sl (lock);

		const double newRate = (newSampleRate > 0.0) ? newSampleRate : 44100.0;
		const int newBlockSize = juce::jmax (1, maxBlock);
		const bool settingsChanged = (newRate != sampleRate) || (newBlockSize != maxBlockSize);

		sampleRate = newRate;
		maxBlockSize = newBlockSize;

		// the scratch the mix renders each track into (allocated here, never on the audio thread)
		mixLeft.assign ((size_t) maxBlockSize, 0.0f);
		mixRight.assign ((size_t) maxBlockSize, 0.0f);
		// the internal master bus: tracks routed to `Master` accumulate here before it is handed to
		// the master's own target bus
		masterLeft.assign ((size_t) maxBlockSize, 0.0f);
		masterRight.assign ((size_t) maxBlockSize, 0.0f);

		needsRebuild = loaded.load() && settingsChanged;
	}

	if (! needsRebuild)
	{
		return;
	}

	// The sound cores are created at the output sample rate, so a loaded song has to be re-created
	// when it changes - otherwise the emulation would keep running at the old rate (wrong pitch and
	// playback speed). rebuildPlayers() builds outside the lock and only installs under it, so a
	// sample-rate change does not silence the audio thread for the whole rebuild.
	juce::String errorMessage;
	rebuildPlayers (errorMessage);
	if (! errorMessage.isEmpty())
	{
		juce::Logger::writeToLog ("[VGMToybox] reload after sample rate change failed: " + errorMessage);
	}
}

bool PlaybackEngine::loadFile (const juce::File& file, juce::String& errorMessage)
{
	// Reading the file is the one part of a load whose cost is unbounded - a 30 MB VGM from a cold
	// cache, or a file something else is still writing - and it touches nothing this engine owns,
	// so the audio thread keeps rendering through it instead of falling silent for as long as the
	// disk takes (the review's H-1).
	const bool exists = file.existsAsFile();
	juce::MemoryBlock data;
	const bool readable = exists && file.loadFileAsData (data) && data.getSize() > 0;

	if (! readable)
	{
		const juce::ScopedLock sl (lock);
		resetState();	// stop playback and release the previous file first
		errorMessage = exists ? "Could not read the file." : "The file does not exist.";
		return false;
	}

	// **A new file starts at its first song.** Headers do name one, but on real rips that is often a
	// jingle or a bare sound effect - the Super Mario USA NSF names track 16, which plays one DPCM and
	// stops, while its music sits on 1-14. The selector lets a listener go anywhere from there, and the
	// index is an argument here rather than a member so a second load path cannot forget it.
	return loadImage (std::move (data), file, true, 0, errorMessage);
}

bool PlaybackEngine::selectSong (int index, juce::String& errorMessage)
{
	juce::MemoryBlock image;
	juce::File file;
	bool playing = false;

	if (! takeSongForRebuild (index, image, file, playing, errorMessage))
	{
		return false;
	}

	// **A rebuild, not a read.** The same path a file open takes, so tracks, timeline and players stay
	// consistent with each other; only the song the backend starts from changes. The synchronous form
	// exists for tests and for a caller already off the message thread; the window uses the
	// asynchronous one below, because a rebuild costs the same 200-odd milliseconds a file open does.
	return loadImage (std::move (image), file, playing, index, errorMessage);
}

bool PlaybackEngine::selectSongAsync (int index, LoadCallback onDone)
{
	juce::MemoryBlock image;
	juce::File file;
	bool playing = false;
	juce::String error;

	if (! takeSongForRebuild (index, image, file, playing, error))
	{
		return false;
	}

	const BuildConfig config = makeBuildConfig (index);
	const int generation = ++loadGeneration;
	auto* const engine = this;
	const auto lifetime = alive;

	loadPool.addJob ([engine, lifetime, config, image = std::move (image), file, generation,
					  playing, onDone = std::move (onDone)] () mutable
	{
		juce::String buildError;
		LoadedSong built = buildSong (config, image, file, buildError);
		const bool ok = built.song != nullptr;

		juce::MessageManager::getInstance()->callAsync (
			[engine, lifetime, generation, built = std::move (built), image = std::move (image),
			 file, ok, buildError, playing, onDone = std::move (onDone)] () mutable
			{
				if (! lifetime->load ())
				{
					return;		// the engine is gone; the result is dropped
				}

				engine->finishLoad (generation, std::move (built), std::move (image), file, ok,
									buildError, playing, onDone);
			});
	});

	return true;
}

bool PlaybackEngine::takeSongForRebuild (int index, juce::MemoryBlock& image, juce::File& file,
										 bool& playing, juce::String& errorMessage)
{
	if (index < 0 || index >= songCount)
	{
		// A single-song format lands here for any index but zero, which is what "returns false when
		// the format has a single song" in the header means.
		errorMessage = "No such song.";
		return false;
	}

	const juce::ScopedLock sl (lock);
	image = fileData;
	file = currentFile;
	playing = isPlaying ();

	if (image.getSize() == 0)
	{
		errorMessage = "No song is loaded.";
		return false;
	}

	return true;
}

bool PlaybackEngine::loadImage (juce::MemoryBlock image, const juce::File& file, bool startPlaying,
								int song,
								juce::String& errorMessage)
{
	// This is a request of its own: a load that is still building on the worker must not install
	// itself over it.
	++loadGeneration;

	// Outside the lock: unpacking and starting the sound cores, into a song of its own. The
	// current song keeps playing while this happens - a failed load still stops playback in
	// installLoaded(), exactly as it always has. The configuration is copied first so the build
	// never reads a member render() can see - the same copy loadFileAsync() hands to its worker.
	const BuildConfig config = makeBuildConfig (song);
	LoadedSong built = buildSong (config, image, file, errorMessage);

	return installLoaded (std::move (built), std::move (image), file, startPlaying);
}

bool PlaybackEngine::installLoaded (LoadedSong&& built, juce::MemoryBlock&& image,
									const juce::File& file, bool startPlaying)
{
	// Under the lock: the swap, and nothing else.
	const juce::ScopedLock sl (lock);

	resetState();

	if (built.song == nullptr)
	{
		return false;	// errorMessage was filled in by the backend
	}

	// the backend unpacks a compressed container (.vgz) itself - the image stays as it was read
	fileData = std::move (image);
	currentFile = file;

	recordSongs (built.song->getInfo ());

	installSong (std::move (built));

	positionSeconds = 0.0;
	finished = false;
	playing = startPlaying;

	return true;
}

void PlaybackEngine::loadFileAsync (const juce::File& file, LoadCallback onDone, bool startPlaying)
{
	// Snapshot on the message thread: from here on the job only touches its own copies, so a
	// sample-rate change, a mode switch or a close on the message thread cannot race the build.
	// **A new file opens at its first song**, and this snapshot carries it: the index is an argument to
	// the build rather than a member the worker could read while the message thread writes it.
	const BuildConfig config = makeBuildConfig (0);
	const int generation = ++loadGeneration;
	auto* const engine = this;
	const auto lifetime = alive;

	loadPool.addJob ([engine, lifetime, config, file, generation, startPlaying,
					  onDone = std::move (onDone)] () mutable
	{
		juce::MemoryBlock data;
		juce::String error;
		bool ok = file.existsAsFile();

		if (! ok)
		{
			error = "The file does not exist.";
		}
		else if (! file.loadFileAsData (data) || data.getSize() == 0)
		{
			ok = false;
			error = "Could not read the file.";
		}

		LoadedSong built;
		if (ok)
		{
			built = buildSong (config, data, file, error);
			ok = built.song != nullptr;
		}

		// Back to the message thread for the swap, where every other mutator lives and where the
		// callback that touches the window has to run.
		juce::MessageManager::getInstance()->callAsync (
			[engine, lifetime, generation, built = std::move (built), data = std::move (data),
			 file, ok, error, startPlaying, onDone = std::move (onDone)] () mutable
			{
				if (! lifetime->load())
				{
					return;		// the engine is gone; the result is dropped
				}

				engine->finishLoad (generation, std::move (built), std::move (data), file, ok, error,
									startPlaying, onDone);
			});
	});
}

void PlaybackEngine::finishLoad (int generation, LoadedSong&& built, juce::MemoryBlock&& image,
								 const juce::File& file, bool ok, const juce::String& errorMessage,
								 bool startPlaying, const LoadCallback& onDone)
{
	// A newer request (or unloadFile()) bumped the generation while this one was building: it owns
	// the engine now, and this result is dropped without reporting - a stale failure must not
	// paint an error over a song that loaded fine, and a stale success must not replace it.
	if (generation != loadGeneration.load())
	{
		return;
	}

	bool installed = false;

	if (ok)
	{
		installed = installLoaded (std::move (built), std::move (image), file, startPlaying);
	}
	else
	{
		const juce::ScopedLock sl (lock);
		resetState();	// a failed load stops playback and releases the previous song, as always
	}

	if (onDone != nullptr)
	{
		onDone (installed, errorMessage);
	}
}

PlaybackEngine::BuildConfig PlaybackEngine::makeBuildConfig (void) const
{
	BuildConfig config;
	config.sampleRate = sampleRate;
	config.maxBlockSize = maxBlockSize;
	config.loopCount = loopCount;
	config.fadeSeconds = fadeSeconds;
	config.mixerEnabled = mixerEnabled;
	config.defaultRouting = defaultRouting;
	config.defaultMidiChanneling = defaultMidiChanneling;
	config.chips = chips;

	// A rebuild reopens the song that is playing, not the one the file's header names.
	config.songIndex = currentSongIndex;
	return config;
}

PlaybackEngine::BuildConfig PlaybackEngine::makeBuildConfig (int song) const
{
	BuildConfig config = makeBuildConfig ();
	config.songIndex = song;
	return config;
}

//==============================================================================
// project state

void PlaybackEngine::writeState (juce::MemoryBlock& destData) const
{
	// Everything is copied out under the lock and encoded after it: the snapshot is bounded work
	// (worst case a 16 MB image), the base64 plus gzip pass is not, and a host autosaving used to
	// be the reason this must not hold the lock for half a second.
	//
	// The transport is not in here on purpose: whether the song was playing when the project was
	// saved is an accident of when the host autosaved, so a project always opens stopped (and
	// readState() installs that state with the song instead of starting it).
	playback::SessionState state;
	{
		const juce::ScopedLock sl (lock);

		state.loopCount = loopCount;
		state.fadeSeconds = fadeSeconds;
		state.volume = masterVolume.load();
		state.syncEnabled = dawSync.isEnabled();
		state.syncCueSeconds = dawSync.getCueSeconds();
		state.syncCueOffsetMs = dawSync.getCueOffsetMs();
		state.syncKnobRangeMs = dawSync.getKnobRangeMs();
		state.mixerEnabled = mixerEnabled;
		state.mixerMasterGain = mixerMasterGain.load();
		state.masterMuted = masterMuted.load();
	state.dcBlockEnabled = dcBlockEnabled.load();
		state.masterOutput = masterOutput.load();
		state.masterMidiChannel = masterMidiChannel.load();
		state.defaultRouting = defaultRouting;
		state.defaultMidiChanneling = defaultMidiChanneling;

		// The name, not the path: a project has to open where the file never existed, and the
		// extension is the one part of the name that still does something (it picks the backend).
		state.songName = currentFile.getFileName();
		state.songImage = fileData;

		state.tracks.reserve (tracks.size());
		for (size_t i = 0; i < tracks.size(); ++i)
		{
			playback::SessionTrackState track;
			track.index = i;
			track.gain = tracks[i]->gain.load();
			track.pan = tracks[i]->pan.load();
			track.mute = tracks[i]->mute.load();
			track.solo = tracks[i]->solo.load();
			track.output = tracks[i]->output.load();
			track.midiChannel = tracks[i]->midiChannel.load();
			state.tracks.push_back (track);
		}
	}

	destData = playback::encodeSessionState (state);
}

bool PlaybackEngine::readState (const void* data, int sizeInBytes, juce::String& errorMessage)
{
	playback::SessionState state;
	if (! playback::decodeSessionState (data, sizeInBytes, state, errorMessage))
	{
		return false;
	}

	const bool hasSong = state.songImage.getSize() > 0;

	// The cue is a position on the *host's* timeline, so it survives a save/reopen unchanged.
	// The range goes in before the offset, otherwise a remembered offset would be clamped against
	// the default range first. A project written while the cue could be cleared stored -1 there;
	// clamping it to 0 - the DAW's start - is exactly what that state meant, and doing it here
	// rather than relying on setCueSeconds() ignoring the value keeps a previously loaded cue from
	// surviving the load.
	dawSync.setEnabled (state.syncEnabled);
	dawSync.setKnobRangeMs (state.syncKnobRangeMs);
	dawSync.setCueOffsetMs (state.syncCueOffsetMs);
	dawSync.setCueSeconds (juce::jmax (0.0, state.syncCueSeconds));

	if (hasSong)
	{
		// The values buildSong() consults have to be in place *before* the load: the mixer mode
		// decides whether one player per track is created, the routing scheme where the new
		// tracks go. They are set on the fields rather than through the public setters because
		// those would rebuild the song that is being replaced.
		{
			const juce::ScopedLock sl (lock);
			loopCount = state.loopCount;
			fadeSeconds = state.fadeSeconds;
			mixerEnabled = state.mixerEnabled;
			defaultRouting = state.defaultRouting;
			defaultMidiChanneling = state.defaultMidiChanneling;
		}

		setMixerMasterGain (state.mixerMasterGain);
		setMasterVolume (state.volume);
		setMasterMuted (state.masterMuted);
	setDcBlockEnabled (state.dcBlockEnabled);
		setMasterOutput ((playback::OutputTarget) state.masterOutput);
		setMasterMidiChannel (state.masterMidiChannel);

		// Restored stopped, deliberately: a host opening a project must not make sound on its own
		// (the transport is not part of the state either - see writeState()).
		//
		// **At the first song**, which is what this path did before the index became an argument: the
		// saved state has no field for it, and a multi-song file restored into a jingle would be worse
		// than one restored into its music.
		if (! loadImage (state.songImage, juce::File (state.songName), false, 0, errorMessage))
		{
			return false;
		}
	}
	else
	{
		// No song rides along (nothing was loaded when this was saved, or it was over the
		// embedding limit). The rest of the state still restores, and a song that happens to be
		// loaded stays consistent with it.
		setLoopCount (state.loopCount);
		setFadeSeconds (state.fadeSeconds);
		setMixerEnabled (state.mixerEnabled);
		setDefaultRouting (state.defaultRouting);
		setDefaultMidiChanneling (state.defaultMidiChanneling);
		setMixerMasterGain (state.mixerMasterGain);
		setMasterVolume (state.volume);
		setMasterMuted (state.masterMuted);
		setMasterOutput ((playback::OutputTarget) state.masterOutput);
		setMasterMidiChannel (state.masterMidiChannel);
	}

	// Only now: installSong() replaced the track list, and how many tracks there are is a fact of
	// the song that was just built. Values for tracks it does not have are dropped - the project
	// may have been saved with a different song loaded.
	const size_t trackCount = getTracks().size();
	for (const auto& track : state.tracks)
	{
		if (track.index >= trackCount)
		{
			continue;
		}

		setTrackGain (track.index, track.gain);
		setTrackPan (track.index, track.pan);
		setTrackMute (track.index, track.mute);
		setTrackSolo (track.index, track.solo);
		setTrackOutput (track.index, track.output);
		setTrackMidiChannel (track.index, track.midiChannel);
	}

	if (! hasSong && state.songName.isNotEmpty() && ! state.songEmbedded)
	{
		errorMessage = "The song is too large to save with the project - load it again.";
		return false;
	}

	return true;
}

juce::MemoryBlock PlaybackEngine::getSongImage (void) const
{
	const juce::ScopedLock sl (lock);
	return fileData;
}

void PlaybackEngine::unloadFile (void)
{
	// A load that is still building must not install itself into the file that is being closed.
	++loadGeneration;

	const juce::ScopedLock sl (lock);
	resetState();
}

void PlaybackEngine::setDcBlockEnabled (bool shouldBeEnabled)
{
	if (dcBlockEnabled.exchange (shouldBeEnabled) != shouldBeEnabled)
	{
		// The filter's memory belongs to the signal that produced it: switching the block on with
		// stale state would push a step through the first block.
		for (auto& st : dcBlockStates)
		{
			st = {};
		}
	}
}

void PlaybackEngine::setMixerEnabled (bool shouldBeEnabled)
{
	{
		const juce::ScopedLock sl (lock);
		if (shouldBeEnabled == mixerEnabled)
		{
			return;
		}

		mixerEnabled = shouldBeEnabled;
		midiResetGeneration.fetch_add (1);
		if (! loaded.load())
		{
			return;
		}
	}

	// rebuild the players for the new mode; the track settings stay, they belong to the layout, and
	// rebuildPlayers() carries them over. The lock is not held across the rebuild - only the install
	// needs it - so switching the mixer does not stall the audio thread.
	juce::String errorMessage;
	rebuildPlayers (errorMessage);
	if (! errorMessage.isEmpty())
	{
		juce::Logger::writeToLog ("[VGMToybox] switching the mixer failed: " + errorMessage);
	}
}

void PlaybackEngine::play (void)
{
	if (! loaded.load())
	{
		return;
	}
	if (finished.load())
	{
		setPositionSeconds (0.0);	// restart a finished song
	}
	// Resuming from pause deliberately keeps the rings: a paused block does not advance them, so
	// the first ~3W samples after resuming blend the pre-pause tail with the new audio (a brief
	// seam, display only). Stop and seek are the operations that clear them (D9).
	playing = true;
	paused = false;
	midiResetGeneration.fetch_add (1);
}

void PlaybackEngine::pause (void)
{
	playing = false;
	paused = true;
	midiResetGeneration.fetch_add (1);
}

void PlaybackEngine::stop (void)
{
	playing = false;
	paused = false;
	finished = false;
	midiResetGeneration.fetch_add (1);

	const juce::ScopedLock sl (lock);
	for (auto& player : trackPlayers)
	{
		player->seekSeconds (0.0);
	}
	positionSeconds = 0.0;
	resetTrackScopes ();
}

void PlaybackEngine::setPositionSeconds (double seconds)
{
	const juce::ScopedLock sl (lock);
	setPositionSecondsLocked (seconds);
}

void PlaybackEngine::requestPositionSeconds (double seconds)
{
	const double duration = getPlayLengthSeconds ();
	const double target = duration > 0.0 ? juce::jlimit (0.0, duration, seconds)
										 : juce::jmax (0.0, seconds);

	// **Always on the worker, because "one player" does not mean "cheap".** A backend that cannot be
	// seeked into has to run the driver from its beginning to the target, and an in-place backend
	// does that with a single player - so the count says nothing about the cost. It used to be
	// `playerCount > 1`, which left every NSF seek on the message thread: dragging the bar across a
	// long song froze the window for seconds and then jumped, and the in-place path is exactly the
	// one-player case.
	//
	// The request is published, the transport draws the target immediately, and the audio thread
	// renders silence until the player has caught up - it cannot take the lock while the worker
	// holds it, which is what a frozen window was buying instead.
	positionSeconds.store (target);
	finished.store (false);
	midiResetGeneration.fetch_add (1);

	seekTargetSeconds.store (target);
	seekRequested.store (true);
	seekCv.notify_one ();
}

void PlaybackEngine::seekAllPlayersTo (double target)
{
	// Every track seeks to the very same sample, which is what keeps them in sync.
	//
	// A backend that isolates by instance - one player per track, each silenced down to its own
	// channel - makes this the most expensive operation in the program: thirteen instances each
	// replay the song from the beginning. They are independent, so they replay at the same time
	// instead of one after another, which turns thirteen sequential replays into roughly one,
	// spread across the cores. The lock is held throughout, so the audio thread renders silence
	// while this runs rather than reading half-seeked players.
	if (trackPlayers.size() > 1)
	{
		const size_t workers = (size_t) juce::jlimit (1, (int) trackPlayers.size (),
													  juce::SystemStats::getNumCpus ());

		std::atomic<size_t> next { 0 };
		std::vector<std::thread> threads;
		threads.reserve (workers);

		for (size_t t = 0; t < workers; ++t)
		{
			threads.emplace_back ([this, &next, target]
			{
				for (;;)
				{
					const size_t index = next.fetch_add (1);

					if (index >= trackPlayers.size ())
					{
						return;
					}

					trackPlayers[index]->seekSeconds (target);
				}
			});
		}

		for (auto& thread : threads)
		{
			thread.join ();
		}
	}
	else
	{
		for (auto& player : trackPlayers)
		{
			player->seekSeconds (target);
		}
	}

	// A seek is a new position: the scope rings must not show the waveforms from before it.
	resetTrackScopes ();
}

void PlaybackEngine::runSeekWorker (void)
{
	for (;;)
	{
		double target = 0.0;

		{
			std::unique_lock<std::mutex> ul (seekMutex);
			seekCv.wait (ul, [this] { return seekThreadShouldStop.load () || seekRequested.load (); });

			if (seekThreadShouldStop.load ())
			{
				return;
			}

			// Cleared before the replay, so a request arriving during it is not lost - it simply
			// becomes the next round rather than being swallowed by this one.
			seekRequested.store (false);
			target = seekTargetSeconds.load ();
		}

		{
			const juce::ScopedLock sl (lock);
			seekAllPlayersTo (target);
			positionSeconds.store (target);
			finished.store (false);
		}
	}
}

void PlaybackEngine::followDawTransport (void)
{
	// The sync switch and the loaded flag are atomics, so a block that does not follow costs
	// nothing. Everything past this point - the players, the cached timeline - belongs to the
	// lock, which is the rule render() follows below: the message thread swaps the song and
	// rewrites the timeline, and the timeline is a handful of doubles that have to come from one
	// song rather than from two. The price is one try-lock per block while the host drives (~20 ns
	// against 10 ms of audio); a block that loses it is simply retried, since the mapping is
	// absolute.
	if (! dawSync.isActive() || ! loaded.load())
	{
		return;
	}

	const juce::ScopedTryLock syncTry (lock);
	if (! syncTry.isLocked() || trackPlayers.empty())
	{
		return;
	}

	// The decision itself is pure arithmetic over atomics and the snapshot taken above.
	const auto decision = dawSync.decide (cachedTimeline, positionSeconds.load(), playing.load());
	if (! decision.reposition)
	{
		return;
	}

	// The transport state changes *before* the seek, because a backend's start() may mean "begin at
	// the beginning" rather than "resume" - libvgm's does (VGMPlayer::Start() calls Reset()), so
	// starting after the seek would undo it. Seeking last is what makes the position the final
	// word. The other order was audible: the first block after the host started played from the top
	// of the song, and the next block seeked again to where it should have been.
	const bool engineWasPlaying = playing.load();

	if (decision.play)
	{
		if (! engineWasPlaying)
		{
			for (auto& player : trackPlayers)
			{
				player->start();
			}
		}
	}
	else
	{
		for (auto& player : trackPlayers)
		{
			player->pause();
		}
	}

	// A seek is the expensive part, which is why the mapping only asks for one when the engine is
	// more than 30 ms off, or when the transport state has to change at all.
	setPositionSecondsLocked (decision.position);

	playing = decision.play;
	paused = false;	// the host owns the transport; the local pause light must not survive it
	finished = false;
}

void PlaybackEngine::setPositionSecondsLocked (double seconds)
{
	if (trackPlayers.empty())
	{
		return;
	}

	const double duration = getPlayLengthSeconds();
	// The same guard as the transport's, for the same reason: a backend that has not reported a
	// length must not have its seeks folded to zero on the way through.
	const double target = duration > 0.0 ? juce::jlimit (0.0, duration, seconds)
										 : juce::jmax (0.0, seconds);

seekAllPlayersTo (target);

	positionSeconds = target;
	finished = false;
	midiResetGeneration.fetch_add (1);
}

void PlaybackEngine::setLoopCount (int loops)
{
	const juce::ScopedLock sl (lock);
	loopCount = loops;
	updatePlayerTimeline();
	refreshCachedTimes();	// the cached duration includes the loop repetitions
}

void PlaybackEngine::setFadeSeconds (double seconds)
{
	const juce::ScopedLock sl (lock);
	fadeSeconds = seconds;
	updatePlayerTimeline();
	refreshCachedTimes();	// the cached duration includes the fade time
}

void PlaybackEngine::setMasterVolume (float linear)
{
	// The output volume is applied by render() itself (the last gain stage), so no player has
	// to be touched and no lock is needed.
	masterVolume.store (juce::jmax (0.0f, linear));
}

void PlaybackEngine::setMixerMasterGain (float linear)
{
	// the mixer master is a mix-time gain like the track gains: one atomic, read by render()
	mixerMasterGain.store (juce::jmax (0.0f, linear));
}

void PlaybackEngine::setSourceGain (float linear)
{
	sourceGain.store (linear > 0.0f ? linear : 0.0f);

	const juce::ScopedLock sl (lock);

	for (auto& player : trackPlayers)
	{
		player->setOutputGain (sourceGain.load ());
	}
}

void PlaybackEngine::setChipMuted (size_t chipIndex, bool shouldBeMuted)
{
	const juce::ScopedLock sl (lock);
	if (chipIndex >= chips.size())
	{
		return;
	}

	ChipEntry& chip = chips[chipIndex];
	chip.muted = shouldBeMuted;

	if (trackPlayers.empty())
	{
		return;
	}

	// The players only need to know which devices are audible - the backend decides what that
	// means for its own state (libvgm suspends the device, which also saves the CPU).
	applyChipMutes();
}

//==============================================================================
// mixer parameters (plain atomics - the audio thread reads them without the lock)

void PlaybackEngine::setTrackGain (size_t trackIndex, float linearGain)
{
	if (trackIndex < tracks.size())
	{
		tracks[trackIndex]->gain.store (juce::jmax (0.0f, linearGain));
	}
}

float PlaybackEngine::getTrackGain (size_t trackIndex) const
{
	return (trackIndex < tracks.size()) ? tracks[trackIndex]->gain.load() : 0.0f;
}

void PlaybackEngine::setTrackPan (size_t trackIndex, float pan)
{
	if (trackIndex < tracks.size())
	{
		tracks[trackIndex]->pan.store (juce::jlimit (-1.0f, 1.0f, pan));
	}
}

float PlaybackEngine::getTrackPan (size_t trackIndex) const
{
	return (trackIndex < tracks.size()) ? tracks[trackIndex]->pan.load() : 0.0f;
}

void PlaybackEngine::setTrackMute (size_t trackIndex, bool shouldBeMuted)
{
	if (trackIndex < tracks.size())
	{
		tracks[trackIndex]->mute.store (shouldBeMuted);
		midiResetGeneration.fetch_add (1);
	}
}

bool PlaybackEngine::isTrackMuted (size_t trackIndex) const
{
	return (trackIndex < tracks.size()) && tracks[trackIndex]->mute.load();
}

void PlaybackEngine::setTrackSolo (size_t trackIndex, bool shouldBeSoloed)
{
	if (trackIndex >= tracks.size())
	{
		return;
	}

	TrackState& state = *tracks[trackIndex];
	if (state.solo.load() == shouldBeSoloed)
	{
		return;
	}

	state.solo.store (shouldBeSoloed);
	soloCount.fetch_add (shouldBeSoloed ? 1 : -1);
	midiResetGeneration.fetch_add (1);
}

bool PlaybackEngine::isTrackSoloed (size_t trackIndex) const
{
	return (trackIndex < tracks.size()) && tracks[trackIndex]->solo.load();
}

bool PlaybackEngine::isTrackAudible (size_t trackIndex) const
{
	if (trackIndex >= tracks.size())
	{
		return false;
	}

	const TrackState& state = *tracks[trackIndex];
	return trackIsAudible (state.mute.load(), state.solo.load(), soloCount.load() > 0);
}

float PlaybackEngine::getTrackPeak (size_t trackIndex, int channel) const
{
	if (trackIndex >= tracks.size())
	{
		return 0.0f;
	}

	const TrackState& state = *tracks[trackIndex];
	return (channel == 1) ? state.peakR.load() : state.peakL.load();
}

float PlaybackEngine::getOutputPeak (int channel) const
{
	return (channel == 1) ? outputPeakR.load() : outputPeakL.load();
}

double PlaybackEngine::getTrackPositionSeconds (size_t trackIndex) const
{
	const juce::ScopedLock sl (lock);
	// One player serves every track in the one-pass mode, so the position of any track is the
	// position of that player - asking for the nth player there would answer -1 for all but the
	// first.
	const size_t index = inPlaceMode ? 0 : trackIndex;

	if (index >= trackPlayers.size())
	{
		return -1.0;
	}

	return trackPlayers[index]->positionSeconds();
}

//==============================================================================
// meters

void PlaybackEngine::clearTrackPeaks (void)
{
	// plain atomics, so this needs no lock and is safe from the audio thread
	for (auto& track : tracks)
	{
		track->peakL.store (0.0f);
		track->peakR.store (0.0f);
	}
}

void PlaybackEngine::clearOutputPeaks (void)
{
	outputPeakL.store (0.0f);
	outputPeakR.store (0.0f);
}

//==============================================================================
// song facts

void PlaybackEngine::refreshCachedTimes (void)
{
	if (song == nullptr)
	{
		cachedTimeline = {};
		return;
	}

	applyTimesTo (song->getInfo(), cachedTimeline, loopCount, fadeSeconds);
}

void PlaybackEngine::applyTimesTo (const playback::SongInfo& info,
								   playback::SongTimeline& timeline, int loops, double fade)
{
	// `loopCount` and `fadeSeconds` are passed in instead of read from `info`: the backend only
	// knows the song's own loop point, while how often the loop repeats and how long the fade is
	// are the engine's settings, and the mapping needs both sides.
	timeline = playback::makeSongTimeline (info.durationSeconds, info.singlePassSeconds,
										   info.loopLengthSeconds, loops, fade,
										   info.loopsForever);
}

double PlaybackEngine::getPlayLengthSeconds (void) const
{
	return (song != nullptr) ? song->getInfo().durationSeconds : 0.0;
}

juce::String PlaybackEngine::getTag (const juce::String& tagName) const
{
	// no lock: the map is only ever mutated from the message thread (load/reset) and the UI
	// polls it at 15 Hz - taking the render lock here would make the audio thread's try-lock
	// fail every now and then, dropping a whole block to silence
	auto it = tags.find (tagName);
	return (it == tags.end()) ? juce::String() : it->second;
}

//==============================================================================
// player bookkeeping (the lock is held by the caller)

void PlaybackEngine::updatePlayerTimeline (void)
{
	if (song != nullptr)
	{
		song->setTimeline (loopCount, fadeSeconds);		// the facts follow immediately
	}
	for (auto& player : trackPlayers)
	{
		player->setTimeline (loopCount, fadeSeconds);
	}
}

void PlaybackEngine::applyChipMutes (void)
{
	applyChipMutesTo (chips, trackPlayers);
}

void PlaybackEngine::applyChipMutesTo (const std::vector<ChipEntry>& chips,
									   const std::vector<std::unique_ptr<playback::ITrackPlayer>>& players)
{
	for (const auto& player : players)
	{
		for (const auto& chip : chips)
		{
			player->setChipAudible (chip.deviceId, ! chip.muted);
		}
	}
}

void PlaybackEngine::applyDefaultRouting (void)
{
	applyRoutingTo (defaultRouting, tracks);
}

void PlaybackEngine::applyDefaultMidiChanneling (void)
{
	// **Per track, through the setter the strip selectors use.** That setter is where the rule
	// lives: changing a channel bumps `midiResetGeneration`, which makes the next block send the
	// offs for the notes that were sounding on the old channels. Writing the atomics directly here
	// - what this did first - left those notes playing forever after the switch, and it was a
	// second writer of the same rule (rules §13), which is exactly how the two paths drifted apart.
	for (size_t i = 0; i < tracks.size (); ++i)
	{
		setTrackMidiChannel (i, playback::midiChannelForTrack (defaultMidiChanneling, (int) i));
	}
}

void PlaybackEngine::applyMidiChannelingTo (playback::DefaultMidiChanneling mode,
											std::vector<std::unique_ptr<TrackState>>& tracks)
{
	// **For the track list buildSong() has just made**, which is why there is no
	// `midiResetGeneration` bump here: a fresh track list has no sounding notes to end, and
	// installSong() bumps it once for the whole new song. The path that acts on a song already
	// playing is applyDefaultMidiChanneling(), and it goes through setTrackMidiChannel() precisely
	// so the "channel changed, end the notes" rule is not written a second time.
	for (size_t i = 0; i < tracks.size (); ++i)
	{
		tracks[i]->midiChannel.store (playback::midiChannelForTrack (mode, (int) i));
	}
}

void PlaybackEngine::applyRoutingTo (playback::DefaultRouting routing,
									 std::vector<std::unique_ptr<TrackState>>& tracks)
{
	// Track n goes to bus n under `spreadAcrossBuses`, everything to the master otherwise. The
	// scheme survives loading another song: buildSong() applies it to the fresh track states.
	for (size_t i = 0; i < tracks.size(); ++i)
	{
		tracks[i]->output.store (playback::defaultTargetForTrack (routing, (int) i));
	}
}

void PlaybackEngine::applyTrackIsolationTo (bool mixerEnabled,
											const std::vector<playback::TrackInfo>& layout,
											std::vector<std::unique_ptr<playback::ITrackPlayer>>& players)
{
	if (! mixerEnabled)
	{
		return;
	}

	// **Only when there really is one player per track.** `setTrackAudible (id, true)` means "this
	// instance is that one track", which is only true for `IsolationMode::multiInstance`. An
	// in-place backend hands every track to a single player, so telling that player "you are track
	// 1" makes it solo channel 0 and mute the rest - and nothing ever tells it otherwise, because
	// solo is applied at the mix stage and never pushed back down.
	//
	// Measured on an NSF: the whole mix went silent the moment the mixer was switched on, and the
	// player's `soloTrack` stayed at 0 for the rest of the session. The load path guarded this with
	// `perTrack`; the rebuild path did not, which is why it took a mode switch to trigger.
	if (players.size() != layout.size())
	{
		return;
	}

	for (size_t t = 0; t < players.size(); ++t)
	{
		players[t]->setTrackAudible (layout[t].id, true);
	}
}

PlaybackEngine::LoadedSong PlaybackEngine::buildSong (const BuildConfig& config,
													  const juce::MemoryBlock& image,
													  const juce::File& file,
													  juce::String& errorMessage)
{
	// Static and self-contained on purpose: this runs while the engine is still playing the
	// previous song - and now also on a worker thread (review M-1) - so it may only look at the
	// configuration it was handed and the caller's copy of the chip list. It must not touch a
	// single member that render() can see. Everything it produces goes into the returned struct.
	LoadedSong pending;

	playback::SongMemory memory;
	memory.data = image.getData();
	memory.size = image.getSize();
	memory.file = file;
	memory.songIndex = config.songIndex;

	// Compile-time registration (idempotent): the plugin ships its backends inside the same
	// binary, so there is nothing to load at runtime (ADR-008).
	playback::registerBuiltInBackends();
	auto* backend = playback::BackendRegistry::getInstance().findFor (memory);
	if (backend == nullptr)
	{
		errorMessage = "Unsupported file format.";
		return pending;
	}

	pending.song = backend->open (memory, errorMessage);
	if (pending.song == nullptr)
	{
		return pending;
	}

	// the slow part of a real load: unpacking a .vgz and starting every sound core
	if (! pending.song->prepare (config.sampleRate, config.maxBlockSize, errorMessage))
	{
		pending.song.reset();
		return pending;
	}

	pending.song->setTimeline (config.loopCount, config.fadeSeconds);
	pending.midiSequence = pending.song->getMidiSequence();

	// song facts
	pending.tags = pending.song->getInfo().tags;
	applyTimesTo (pending.song->getInfo(), pending.timeline, config.loopCount,
				  config.fadeSeconds);

	// chips, keeping the mute toggles when the same song is rebuilt (sample-rate change, mode
	// switch) - the caller passes the list the engine currently shows
	std::map<playback::DeviceId, bool> previousMutes;
	for (const auto& chip : config.chips)
	{
		previousMutes[chip.deviceId] = chip.muted;
	}

	for (const auto& chipInfo : pending.song->getInfo().chips)
	{
		ChipEntry chip;
		chip.name = chipInfo.name;
		chip.core = chipInfo.core;
		chip.deviceId = chipInfo.deviceId;

		if (const auto it = previousMutes.find (chip.deviceId); it != previousMutes.end())
		{
			chip.muted = it->second;
		}

		pending.chips.push_back (std::move (chip));
	}

	// the track list and one control state per track
	pending.layout = pending.song->getTracks();
	for (size_t i = 0; i < pending.layout.size(); ++i)
	{
		pending.tracks.push_back (std::make_unique<TrackState>());
	}

	// A new song inherits the routing scheme the user picked with the mixer card's shortcut
	// buttons - untouched, that is "everything to the master bus", the classic behaviour.
	applyRoutingTo (config.defaultRouting, pending.tracks);

	// The same for MIDI channels: the card's MIDI buttons decide what a new song starts on.
	// Untouched, that is "off" - the silence a plugin should send until it is asked for notes.
	applyMidiChannelingTo (config.defaultMidiChanneling, pending.tracks);

	// One player per track when the backend can isolate them, a single un-isolated one otherwise
	// (plain player mode always uses a single player).
	const playback::BackendCapabilities caps = pending.song->getCapabilities();
	const bool perTrack = config.mixerEnabled
						   && caps.isolation == playback::IsolationMode::multiInstance
						   && ! pending.layout.empty();

	// One player for every track, because this backend produces all of them from a single pass.
	// The difference is eight emulations of a 6502 against one.
	const bool inPlace = config.mixerEnabled
						 && caps.isolation == playback::IsolationMode::inPlaceChannelMix
						 && ! pending.layout.empty();

	pending.inPlace = inPlace;

	const size_t playersWanted = perTrack ? pending.layout.size() : 1;

	for (size_t i = 0; i < playersWanted; ++i)
	{
		auto player = pending.song->createPlayer ((int) i, errorMessage);

		// **Null now means one thing only: the load failed.** A track with nothing to play gets a
		// `SilentTrackPlayer` from the backend instead, so every entry in this list is a real
		// object and no caller has to ask whether one exists.
		if (player == nullptr)
		{
			pending.players.clear();
			pending.song.reset();
			return pending;
		}

		player->start();
		pending.players.push_back (std::move (player));
	}

	if (perTrack)
	{
		applyTrackIsolationTo (config.mixerEnabled, pending.layout, pending.players);
	}

	applyChipMutesTo (pending.chips, pending.players);

	return pending;
}

void PlaybackEngine::installSong (LoadedSong&& built)
{
	// the only part of a load that has to be serialised against render(): pointer moves, the cached
	// facts and a handful of flags. The players of the outgoing song are destroyed here, with
	// everything else that goes out of scope - bounded work, unlike building them.
	song = std::move (built.song);

	// The chips card is only offered when the backend can honour it, and every load path passes
	// through here - buildSong is static and cannot record it itself.
	chipsMuteable.store (song != nullptr && song->getCapabilities ().canMuteChips);
	midiEmittable.store (song != nullptr && song->getCapabilities ().canEmitMidi);

	trackPlayers = std::move (built.players);
	playerCount.store ((int) trackPlayers.size ());

	for (auto& player : trackPlayers)
	{
		player->setOutputGain (sourceGain.load ());
	}
	trackLayout = std::move (built.layout);
	tracks = std::move (built.tracks);
	soloCount = built.soloCount;
	chips = std::move (built.chips);
	tags = std::move (built.tags);
	midiSequence.store (built.midiSequence, std::memory_order_release);
	midiCursor = 0;
	// Force one flush on the first block: a song swap must end the notes the previous song left
	// sounding, not leave them hanging in the host.
	midiResetGeneration.fetch_add (1);
	midiSeenGeneration = midiResetGeneration.load() - 1;
	midiWasEnabled = false;
	midiLastSongTime = -1.0;

	cachedTimeline = built.timeline;

	// Buffer space for the one-pass path: one interleaved stereo pair per track, plus the
	// de-interleaved copies the mixer reads. Allocated here because this runs on the message
	// thread; render() must not allocate.
	inPlaceMode = built.inPlace && ! trackPlayers.empty ();

	if (inPlaceMode)
	{
		const size_t count = tracks.size ();
		const size_t stride = (size_t) juce::jmax (1, maxBlockSize);

		inPlaceStereo.assign (count * stride * 2, 0.0f);
		inPlaceLeft.assign (count * stride, 0.0f);
		inPlaceRight.assign (count * stride, 0.0f);
		inPlaceBuffers.assign (count, nullptr);

		for (size_t i = 0; i < count; ++i)
		{
			inPlaceBuffers[i] = inPlaceStereo.data () + i * stride * 2;
		}
	}
	else
	{
		inPlaceStereo.clear ();
		inPlaceLeft.clear ();
		inPlaceRight.clear ();
		inPlaceBuffers.clear ();
	}

	// Per-track scope rings: one per track, sized from the current rate and block so the largest
	// window the settings allow is always readable (playback/TrackScope.h). Built here on the
	// message thread under the lock; render() only writes into them. `mixerEnabled` and the
	// player layout are the build facts behind `hasTrackScopes()` - not a guess from track counts.
	trackScopes.clear ();
	trackScopesUsable = mixerEnabled && ! trackLayout.empty ()
						 && (inPlaceMode || trackPlayers.size () == trackLayout.size ());

	if (trackScopesUsable)
	{
		const std::size_t capacity = playback::scope::ringCapacityFor (sampleRate, maxBlockSize);
		trackScopes.reserve (trackLayout.size ());

		for (std::size_t i = 0; i < trackLayout.size (); ++i)
		{
			trackScopes.emplace_back (capacity);
		}
	}

	trackScopeGeneration.fetch_add (1, std::memory_order_release);
	resetMixScope ();

	positionSeconds = 0.0;
	finished = false;
	loaded = true;
}

void PlaybackEngine::destroyPlayers (void)
{
	trackPlayers.clear();
}

void PlaybackEngine::rebuildPlayers (juce::String& errorMessage)
{
	const bool wasPlaying = playing.load();
	const double position = getPositionSeconds();

	// Snapshot first: the build must not read a member the audio thread or the UI can change
	// while it runs (review M-1). `chips` is the list on screen, so its mute toggles carry over.
	const BuildConfig config = makeBuildConfig();

	auto built = buildSong (config, fileData, currentFile, errorMessage);
	if (built.song == nullptr)
	{
		const juce::ScopedLock sl (lock);
		resetState();
		return;
	}

	{
		const juce::ScopedLock sl (lock);

		// A rebuild is the *same* song, so the mixer values the user set belong to its tracks and
		// have to survive it. The player objects are new (the old ones stay with the audio thread
		// until this swap), so the values are copied rather than the objects shared. The old code
		// got the same effect by keeping the track-state list across a rebuild.
		for (size_t i = 0; i < built.tracks.size() && i < tracks.size(); ++i)
		{
			built.tracks[i]->gain.store (tracks[i]->gain.load());
			built.tracks[i]->pan.store (tracks[i]->pan.load());
			built.tracks[i]->mute.store (tracks[i]->mute.load());
			built.tracks[i]->solo.store (tracks[i]->solo.load());
			built.tracks[i]->output.store (tracks[i]->output.load());
			built.tracks[i]->midiChannel.store (tracks[i]->midiChannel.load());
		}

		built.soloCount = 0;
		for (const auto& track : built.tracks)
		{
			if (track->solo.load())
			{
				++built.soloCount;
			}
		}

		applyTrackIsolationTo (mixerEnabled, built.layout, built.players);
		applyChipMutesTo (built.chips, built.players);

		if (built.song != nullptr)
		{
				recordSongs (built.song->getInfo ());
		}

	installSong (std::move (built));
	}

	if (position > 0.0)
	{
		const juce::ScopedLock sl (lock);
		setPositionSecondsLocked (position);
	}
	if (! wasPlaying)
	{
		playing = false;	// stay where we were, paused or stopped
	}
}

void PlaybackEngine::recordSongs (const playback::SongInfo& info)
{
	// One place decides what "how many songs, which one" means for an installed song, so the two
	// install paths (a fresh build and a rebuild) cannot drift apart.
	songCount = (std::max) (1, info.songCount);
	currentSongIndex = info.songIndex > 0 ? info.songIndex : 0;
}

void PlaybackEngine::resetState (void)
{
	playing = false;
	paused = false;
	finished = false;
	loaded = false;

	// **Nothing is open, so nothing has songs.** Leaving these behind made getSongCount() describe the
	// file that was just unloaded, and only the panel's own isLoaded() check kept the stale number off
	// the screen - a caller reading it after unloadFile() would have believed it.
	songCount = 1;
	currentSongIndex = 0;

	destroyPlayers();
	song.reset();
	trackLayout.clear();
	tracks.clear();
	trackScopes.clear();
	trackScopesUsable = false;
	trackScopeGeneration.fetch_add (1, std::memory_order_release);
	resetMixScope ();
	soloCount = 0;
	midiSequence.store (nullptr, std::memory_order_release);
	midiCursor = 0;
	midiWasEnabled = false;
	midiLastSongTime = -1.0;

	fileData.reset();
	currentFile = juce::File();
	chips.clear();
	tags.clear();

	positionSeconds = 0.0;
	cachedTimeline = {};

	// A chip-state snapshot belongs to the song that produced it. Left behind, it outlives a
	// switch to a format with no chip state at all - and the keyboard went on drawing the
	// previous song's rows, because captureChipState() only ever told the caller whether the
	// snapshot was valid, and it still was.
	//
	// Cleared here rather than on pause or stop on purpose: a paused song is still the song on
	// screen, and the last waveform is exactly what someone pausing wants to look at.
	const std::lock_guard<std::mutex> stateGuard (stateMutex);
	stateSnapshot = playback::ChipStateSnapshot {};
}

//==============================================================================
// output routing (plain atomics - the audio thread reads them per block, no lock)

void PlaybackEngine::setTrackOutput (size_t trackIndex, playback::OutputTarget target)
{
	if (trackIndex >= tracks.size())
	{
		return;
	}

	// anything outside the declared buses falls back to the master bus, so the mix stays valid
	tracks[trackIndex]->output.store (playback::isRealOutputBus (target) ? target : playback::kMasterOutput);
}

playback::OutputTarget PlaybackEngine::getTrackOutput (size_t trackIndex) const
{
	return (trackIndex < tracks.size()) ? tracks[trackIndex]->output.load() : playback::kMasterOutput;
}

std::vector<PlaybackEngine::TrackPitchSummary> PlaybackEngine::getPitchSummary (void) const
{
	std::vector<TrackPitchSummary> summary (trackLayout.size());

	const auto* const sequence = midiSequence.load (std::memory_order_acquire);

	if (sequence == nullptr)
	{
		return summary;
	}

	// per track, the set of roots its notes measured: a sample played at two rates must report one
	std::vector<std::set<int>> roots (trackLayout.size());

	for (const auto& event : sequence->events)
	{
		if (event.type != playback::MidiEventType::noteOn || event.sourceTrack >= summary.size())
		{
			continue;
		}

		TrackPitchSummary& track = summary[event.sourceTrack];
		++track.notes;

		switch ((chips::PitchSource) event.pitchSource)
		{
		case chips::PitchSource::registerExact:  ++track.registerExact; break;
		case chips::PitchSource::registerWithRoot:
		case chips::PitchSource::sampleInferred: ++track.sampleInferred; break;
		case chips::PitchSource::unpitched:      ++track.unpitched; break;
		}

		if (event.rootCents != 0)
		{
			roots[event.sourceTrack].insert ((int) event.rootCents);
		}
	}

	for (std::size_t i = 0; i < summary.size(); ++i)
	{
		summary[i].distinctRoots = (int) roots[i].size();
	}

	return summary;
}

void PlaybackEngine::setTrackMidiChannel (size_t trackIndex, int channel)
{
	if (trackIndex < tracks.size())
	{
		tracks[trackIndex]->midiChannel.store (juce::jlimit (0, 16, channel));
		midiResetGeneration.fetch_add (1);
	}
}

int PlaybackEngine::getTrackMidiChannel (size_t trackIndex) const
{
	return (trackIndex < tracks.size()) ? tracks[trackIndex]->midiChannel.load() : 0;
}

void PlaybackEngine::setMasterOutput (playback::OutputTarget busIndex)
{
	// the master bus cannot target itself: anything invalid becomes bus 0 ("Out 1/2")
	masterOutput.store (playback::isRealOutputBus (busIndex) ? busIndex : 0);
}

void PlaybackEngine::setDefaultRouting (playback::DefaultRouting mode)
{
	// the lock guards the track list while it is walked; the targets themselves are atomics
	const juce::ScopedLock sl (lock);
	defaultRouting = mode;
	applyDefaultRouting();
}

void PlaybackEngine::setDefaultMidiChanneling (playback::DefaultMidiChanneling mode)
{
	// same shape as setDefaultRouting(): remember the choice for the next load, and re-channel
	// what is playing now so the card's buttons and the strips cannot disagree
	const juce::ScopedLock sl (lock);
	defaultMidiChanneling = mode;
	applyDefaultMidiChanneling();
}

bool PlaybackEngine::isAnalysing (void) const
{
	const juce::ScopedLock sl (lock);
	return song != nullptr && song->isAnalysing ();
}

bool PlaybackEngine::waitForAnalysis (int timeoutMs) const
{
	// Polled rather than signalled: the work is on a thread the engine does not own, and waking
	// it up to tell someone it has finished would be more machinery than a five-millisecond
	// check. The timeout is there so a caller can never hang on a scan that stopped early.
	const auto deadline = juce::Time::getMillisecondCounter () + (juce::uint32) juce::jmax (0, timeoutMs);

	while (true)
	{
		{
			const juce::ScopedLock sl (lock);

			// A load still in flight has no song yet, and "nothing loaded" is not the same answer
			// as "nothing outstanding" - the caller wants the second one, so this keeps waiting.
			if (song != nullptr && ! song->isAnalysing ())
			{
				return true;
			}
		}

		if (juce::Time::getMillisecondCounter () >= deadline)
		{
			return false;
		}

		juce::Thread::sleep (5);
	}
}

bool PlaybackEngine::isOutputBusConnected (int busIndex) const
{
	if (busIndex < 0 || busIndex >= playback::kOutputBusCount)
	{
		return false;
	}

	return (connectedBuses.load() & ((uint64_t) 1 << busIndex)) != 0;
}

//==============================================================================
// audio thread

void PlaybackEngine::render (const playback::OutputBusBuffers* buses, int numBuses, int numSamples,
							 playback::MidiBlockSink* midiSink)
{
	// The block's timeline, in the order it has to happen - each step is a function of its own
	// below. None of them allocates; only the mixing steps touch the players (review M-1: this
	// function used to be all of them at once, 220 lines).
	const int busCount = juce::jmin (numBuses, playback::kOutputBusCount);

	publishBusConnectivity (buses, busCount);
	clearBusBuffers (buses, busCount, numSamples);

	// The DAW sync is looked at *before* the "is it playing" test below: following the host can be
	// what starts (or stops) the transport, and the early-out would never see a start.
	followDawTransport();

	// check the cheap atomics first: while paused or idle the audio thread must not touch
	// the lock at all (a failed try-lock costs a whole silent block). Following the host is the one
	// thing above that can have taken it already - and only while sync is on with a loaded song,
	// which is what followDawTransport() costs per block (review M-1).
	if (! playing.load() || ! loaded.load())
	{
		// A stop, a pause, the end of the song or an unload: the notes the engine started are
		// still sounding on the host side, and this idle block is the last place to end them.
		// flushActiveNotesOff() sends one note-off each and empties the set, so only the first
		// idle block says anything.
		flushActiveNotesOff (midiSink, 0);
		reportSilenceWhenIdle();
		return;
	}

	// The lock guards the players against the (rare, user-initiated) commands and against
	// (re)building them - the UI polling reads cached values instead, so this try-lock
	// succeeds while the song plays.
	const juce::ScopedTryLock stl (lock);
	if (! stl.isLocked() || trackPlayers.empty())
	{
		if (! stl.isLocked())
		{
			// A command held the lock across this block: we go silent instead of glitching, and this
			// counter is the only trace of it - the core test asserts a load does not cause it.
			starvedBlocks.fetch_add (1);
		}
		return;
	}

	const int usable = juce::jmin (numSamples, (int) mixLeft.size());
	if (usable <= 0)
	{
		return;
	}

	// The master bus accumulates its own copy - tracks routed to a real bus never pass through
	// it, so the master fader/mute/meter only ever see what was sent to the master.
	juce::FloatVectorOperations::clear (masterLeft.data(), usable);
	juce::FloatVectorOperations::clear (masterRight.data(), usable);

	// MIDI is generated from the same block start as the audio, before the players advance.
	if (midiSink != nullptr && ! trackPlayers.empty())
	{
		const double blockStart = trackPlayers[0]->positionSeconds();
		if (blockStart >= 0.0)
		{
			emitMidiForBlock (blockStart, usable, sampleRate, midiSink);
		}
	}

	if (mixerEnabled)
	{
		mixTracks (buses, busCount, usable);
	}
	else
	{
		renderPlainPlayer (usable);
	}

	finaliseMasterBus (buses, busCount, usable);
	applyOutputVolume (buses, busCount, numSamples);

	if (buses != nullptr && busCount > 0)
	{
		// Captured after the blocker, so the scope shows what the host receives rather than what
		// the chips produced before the offset was removed.
		captureScope (buses[0].left, numSamples);
	}

	if (stateCaptureWanted.load (std::memory_order_relaxed))
	{
		// try_lock on this side too: if the message thread happens to be copying the previous
		// snapshot, losing one frame of display is free; waiting for it would drop a block.
		//
		// Free for a sustaining note, which is what most of this file assumes. Not free for a drum:
		// a hit lasts five to twenty milliseconds, so a skipped block can hold the whole of it and
		// the row never lights. That is why the players count hits rather than sampling them - see
		// `LibvgmTrackPlayer::pendingHits` and docs/memo/2026-11-01-visualisation-traps.md.
		std::unique_lock<std::mutex> guard (stateMutex, std::try_to_lock);

		if (guard.owns_lock () && ! trackPlayers.empty ())
		{
			trackPlayers[0]->captureState (stateSnapshot);
		}
	}

	publishPositionAndEnd();
}

void PlaybackEngine::emitMidiForBlock (double blockStartSeconds, int numSamples, double hostSampleRate,
									   playback::MidiBlockSink* sink)
{
	const auto sendAllNotesOff = [this, sink] (int sampleOffset)
	{
		// The per-note offs are the part a receiver cannot ignore: it was told to start these
		// notes, so it has to act on their off. All Notes Off follows on the same channels as a
		// backstop, for a receiver that took the note-on and mishandled the off - but no
		// all-sound-off, because cutting the release tail is a different (and harsher) thing
		// than ending the note.
		flushActiveNotesOff (sink, sampleOffset);

		// With bends off the output carries no 0xE0 at all - a MIDI monitor should show notes and
		// nothing else - so the centring message is only worth sending when bends are in use.
		if (midiPitchBendEnabled.load())
		{
			for (int channel = 0; channel < 16; ++channel)
			{
				// A bend left by the passage just cut would sit on the channel until the next
				// bend arrives; centring it makes the silence that follows actually neutral.
				// Only what this engine bent is its to put back.
				if ((midiBentChannels & (1u << channel)) != 0)
				{
					sink->send ({ sampleOffset, (uint8_t) (0xE0 | channel), 0, 64 });
				}
			}
		}

		midiBentChannels = 0;
	};

	if (! mixerEnabled)
	{
		if (midiWasEnabled)
		{
			sendAllNotesOff (0);
			midiWasEnabled = false;
		}
		return;
	}

	// A backend can publish its stream after the song is already playing: an NSF has to be run
	// before its notes exist, and that run happens on a thread of its own. Picking it up here
	// starts the notes the moment it lands rather than on the next load. The generation bump
	// makes the cursor seek to where playback already is - without it the host would be sent
	// every note from the top of the song at once.
	// Pick it up first, then read it again: a stream that arrives during this block is usable in
	// this same block. Taking one snapshot before the pickup left the notes - and the RPN that has
	// to be declared before them - waiting for the next block, which in a short render is the
	// whole window.
	if (midiSequence.load (std::memory_order_acquire) == nullptr && song != nullptr)
	{
		if (const auto* arrived = song->getMidiSequence (); arrived != nullptr)
		{
			midiSequence.store (arrived, std::memory_order_release);
			midiCursor = 0;
			midiResetGeneration.fetch_add (1);
		}
	}

	auto* const sequence = midiSequence.load (std::memory_order_acquire);

	if (sequence == nullptr)
	{
		return;
	}

	// The sequence covers one playthrough, the engine reports what it actually plays (a second
	// loop pass is a position past the song end, an infinite loop jumps back to the loop point).
	// Mapping makes both look like the pass the sequence was built for; the jump back is then the
	// same "the position went backwards" test a seek uses, so a loop ends the notes it started
	// and resumes at the loop point exactly like a seek to it would.
	// Which channels are routed (0-based bit set). The bend-range RPN is a channel setting, so it
	// goes only to channels something actually plays on.
	uint32_t usedChannels = 0;
	for (const auto& track : tracks)
	{
		const int channel = track->midiChannel.load();
		if (channel >= 1 && channel <= 16)
		{
			usedChannels |= 1u << (channel - 1);
		}
	}

	const int masterChannel = masterMidiChannel.load();
	if (masterChannel >= 1 && masterChannel <= 16)
	{
		usedChannels |= 1u << (masterChannel - 1);
	}

	const int bendRange = midiPitchBendRange.load();
	const bool bendEnabled = midiPitchBendEnabled.load();

	// The receiving instrument's bend range is the one thing about pitch bend MIDI cannot tell
	// us, so the engine declares it: RPN 0 (pitch bend sensitivity) whenever the setting changes
	// or a channel comes into use. An instrument that honours RPN follows it; one that does not
	// has to be set by hand, which is what the setting in the window is for. A seek is not a
	// reason to repeat it - the value stays until something changes it.
	if (bendRange != midiSeenBendRange || bendEnabled != midiSeenBendEnabled
		|| usedChannels != midiSeenChannels)
	{
		if (bendEnabled)
		{
			for (int channel = 0; channel < 16; ++channel)
			{
				if ((usedChannels & (1u << channel)) == 0)
				{
					continue;
				}

				const uint8_t status = (uint8_t) (0xB0 | channel);
				sink->send ({ 0, status, 101, 0 });			// RPN 0, parameter 0
				sink->send ({ 0, status, 100, 0 });			// = pitch bend sensitivity
				sink->send ({ 0, status, 6, (uint8_t) juce::jlimit (0, 127, bendRange) });
				sink->send ({ 0, status, 38, 0 });			// cents part: whole semitones only
				sink->send ({ 0, status, 101, 127 });		// deselect the parameter, so the
				sink->send ({ 0, status, 100, 127 });		// next data entry is not swallowed
			}
		}
		else if (midiBentChannels != 0)
		{
			// Bends are off now, but a bend this engine sent may still be holding a channel
			// off-centre - and in this mode nothing will ever move it back. One centred message
			// per bent channel retires exactly the state the mode created; with no bend sent
			// there is nothing to retire, so a session that never bent sends no 0xE0 at all.
			for (int channel = 0; channel < 16; ++channel)
			{
				if ((midiBentChannels & (1u << channel)) != 0)
				{
					sink->send ({ 0, (uint8_t) (0xE0 | channel), 0, 64 });
				}
			}

			midiBentChannels = 0;
		}

		midiSeenBendRange = bendRange;
		midiSeenBendEnabled = bendEnabled;
		midiSeenChannels = usedChannels;
	}

	const int generation = midiResetGeneration.load();
	const double songTime = playback::songTimeWithinPass (cachedTimeline, blockStartSeconds);
	if (generation != midiSeenGeneration
		|| (midiLastSongTime >= 0.0 && songTime + 0.001 < midiLastSongTime))
	{
		sendAllNotesOff (0);	// ends the notes and puts back the bends: both masks are drained there
		midiSeenGeneration = generation;
		midiCursor = (std::size_t) (std::lower_bound (sequence->events.begin(),
													   sequence->events.end(),
													   songTime,
													   [] (const playback::MidiEvent& event, double time)
													   {
														   return event.timeSeconds < time;
													   })
									 - sequence->events.begin());
	}

	midiLastSongTime = songTime;
	midiWasEnabled = true;

	const double blockEnd = songTime + (double) numSamples / hostSampleRate;
	const bool anySolo = soloCount.load() > 0;

	// What the host is told and what a stop has to end are the same fact, so the note state is
	// updated exactly where the message goes out - including the master's merged copy, which is
	// a second note on a second channel.
	const auto trackNote = [this] (int wireChannel, uint8_t noteStatus,
								   uint8_t note, uint8_t velocity)
	{
		if (wireChannel < 0 || wireChannel >= 16 || note > 127)
		{
			return;
		}

		const uint64_t bit = (uint64_t) 1 << (note & 63);
		if ((noteStatus & 0xF0) == 0x90 && velocity > 0)
		{
			midiActiveNotes[wireChannel][note >> 6] |= bit;
		}
		else if ((noteStatus & 0xF0) == 0x80 || (noteStatus & 0xF0) == 0x90)
		{
			midiActiveNotes[wireChannel][note >> 6] &= ~bit;
		}
	};

	// A bend that actually went out is remembered per channel: it is the only state a stop or a
	// seek has to put back, and only on the channel that received it.
	const auto trackBend = [this] (int wireChannel, uint8_t noteStatus)
	{
		if (noteStatus == 0xE0 && wireChannel >= 0 && wireChannel < 16)
		{
			midiBentChannels |= 1u << wireChannel;
		}
	};

	while (midiCursor < sequence->events.size())
	{
		const playback::MidiEvent& event = sequence->events[midiCursor];
		if (event.timeSeconds >= blockEnd)
		{
			break;
		}

		++midiCursor;
		if (event.timeSeconds < songTime - 0.001)
		{
			continue;
		}

		if (event.sourceTrack >= tracks.size())
		{
			continue;
		}

		const TrackState& track = *tracks[event.sourceTrack];
		const bool audible = trackIsAudible (track.mute.load(), track.solo.load(), anySolo);
		if (! audible)
		{
			continue;
		}

		const int channel = track.midiChannel.load();
		const int sampleOffset = juce::jlimit (0, juce::jmax (0, numSamples - 1),
											  (int) std::lround ((event.timeSeconds - songTime)
																 * hostSampleRate));

		uint8_t status = 0;
		uint8_t data1 = event.data1;
		uint8_t data2 = event.data2;
		switch (event.type)
		{
		case playback::MidiEventType::noteOn:  status = 0x90; break;
		case playback::MidiEventType::noteOff: status = 0x80; break;
		case playback::MidiEventType::controlChange: status = 0xB0; break;
		case playback::MidiEventType::pitchBend:
			{
				// The 14-bit value depends on the receiver's range, so it is built here rather
				// than in the sequence. Off: no message at all - the note keeps its semitone.
				const int value = playback::encodePitchBend (event.bendCents, bendRange, bendEnabled);
				if (value < 0)
				{
					continue;
				}

				status = 0xE0;
				data1 = (uint8_t) (value & 0x7F);
				data2 = (uint8_t) ((value >> 7) & 0x7F);
			}
			break;
		}

		if (status == 0)
		{
			continue;
		}

		if (channel > 0)
		{
			const int wireChannel = channel - 1;
			sink->send ({ sampleOffset, (uint8_t) (status | wireChannel), data1, data2 });
			trackNote (wireChannel, status, data1, data2);
			trackBend (wireChannel, status);
		}

		// The master is an extra merged copy. Master mute silences that copy; if the direct
		// channel is the master channel, sending it twice would make the second note-off cut
		// the first note short.
		if (masterChannel > 0 && channel > 0 && masterChannel != channel && ! masterMuted.load())
		{
			const int wireChannel = masterChannel - 1;
			sink->send ({ sampleOffset, (uint8_t) (status | wireChannel), data1, data2 });
			trackNote (wireChannel, status, data1, data2);
			trackBend (wireChannel, status);
		}
	}
}

void PlaybackEngine::flushActiveNotesOff (playback::MidiBlockSink* sink, int sampleOffset)
{
	if (sink == nullptr)
	{
		return;
	}

	// The cheap test first: an idle block with nothing sounding (the normal case, every block
	// while the transport is stopped) must not walk the whole 16 x 128 set.
	uint64_t any = 0;
	for (int channel = 0; channel < 16; ++channel)
	{
		any |= midiActiveNotes[channel][0] | midiActiveNotes[channel][1];
	}
	if (any == 0)
	{
		return;
	}

	uint32_t channels = 0;
	for (int channel = 0; channel < 16; ++channel)
	{
		for (int note = 0; note < 128; ++note)
		{
			const uint64_t bit = (uint64_t) 1 << (note & 63);
			if ((midiActiveNotes[channel][note >> 6] & bit) == 0)
			{
				continue;
			}

			sink->send ({ sampleOffset, (uint8_t) (0x80 | channel), (uint8_t) note, 0 });
			midiActiveNotes[channel][note >> 6] &= ~bit;
			channels |= 1u << channel;
		}
	}

	// All Notes Off on the channels that had something to end: a backstop for a receiver that
	// took the note-on and mishandled the off, and the only thing that ends a note whose off
	// never appeared in the sequence (a mute during the note drops it). A channel nothing was
	// playing on gets no message - its state is not this engine's to rewrite.
	for (int channel = 0; channel < 16; ++channel)
	{
		if ((channels & (1u << channel)) != 0)
		{
			sink->send ({ sampleOffset, (uint8_t) (0xB0 | channel), 123, 0 });
		}
	}
}

void PlaybackEngine::publishBusConnectivity (const playback::OutputBusBuffers* buses, int busCount)
{
	// Publish which buses the host connected (the mixer card marks the others "not connected").
	// This runs before the early exits - the layout is valid while nothing plays, too.
	uint64_t connected = 0;
	for (int bus = 0; bus < busCount; ++bus)
	{
		if (buses[bus].isConnected())
		{
			connected |= (uint64_t) 1 << bus;
		}
	}
	connectedBuses.store (connected);
}

void PlaybackEngine::clearBusBuffers (const playback::OutputBusBuffers* buses, int busCount, int numSamples)
{
	// clear every connected bus first: the early exits and the mix path both leave the rest
	// of the block silent (a bus the host did not connect has no buffers to clear)
	for (int bus = 0; bus < busCount; ++bus)
	{
		if (buses[bus].left != nullptr)
		{
			juce::FloatVectorOperations::clear (buses[bus].left, numSamples);
		}
		if (buses[bus].right != nullptr)
		{
			juce::FloatVectorOperations::clear (buses[bus].right, numSamples);
		}
	}
}

void PlaybackEngine::reportSilenceWhenIdle (void)
{
	// No block publishes a level while nothing renders, so the meters would freeze at the
	// last block's peak - report silence instead. (The UI is not gated on this, it also
	// drops its meters when the transport is not playing; this keeps the engine's getters
	// truthful for every other reader.)
	if (! playing.load())
	{
		clearTrackPeaks();
		clearOutputPeaks();
	}
}

void PlaybackEngine::renderPlainPlayer (int usable)
{
	// the strips are inactive in plain player mode, so their meters stay at zero instead of
	// freezing at whatever they showed when the mixer was switched off
	clearTrackPeaks();

	// plain player mode is the master path on its own: the single player renders the whole
	// song, so switching the mixer off is "only the master bus outputs"
	playback::ITrackPlayer& player = *trackPlayers[0];
	player.render (masterLeft.data(), masterRight.data(), usable);
}

void PlaybackEngine::mixTracks (const playback::OutputBusBuffers* buses, int busCount, int usable)
{
	const bool anySolo = (soloCount.load() > 0);
	// One atomic read per block: the per-track copy below is only paid while the oscilloscope is
	// on screen. The rings are message-thread data replaced under the engine lock, which render()
	// holds here; the audio thread only writes their atomics.
	const bool captureScopes = trackScopeWanted.load (std::memory_order_relaxed);

	// One pass for every track when the backend can do it. The result arrives interleaved, one
	// stereo pair per track; it is split here so the mixing below reads a track the same way
	// whichever path produced it.
	int inPlaceRendered = 0;

	if (inPlaceMode && ! trackPlayers.empty () && ! inPlaceBuffers.empty ())
	{
		inPlaceRendered = trackPlayers.front ()->renderTracks (inPlaceBuffers.data (),
															  (int) inPlaceBuffers.size (), usable);

		if (inPlaceRendered > 0)
		{
			const size_t stride = (size_t) juce::jmax (1, maxBlockSize);

			for (size_t t = 0; t < inPlaceBuffers.size (); ++t)
			{
				const float* src = inPlaceBuffers[t];
				float* destL = inPlaceLeft.data () + t * stride;
				float* destR = inPlaceRight.data () + t * stride;

				for (int i = 0; i < inPlaceRendered; ++i)
				{
					destL[i] = src[(size_t) i * 2 + 0];
					destR[i] = src[(size_t) i * 2 + 1];
				}
			}
		}
	}

	const bool usingInPlace = inPlaceMode && inPlaceRendered > 0;
	const size_t numTracks = usingInPlace ? inPlaceBuffers.size ()
										  : juce::jmin (trackPlayers.size(), tracks.size());

	for (size_t t = 0; t < numTracks; ++t)
	{
		TrackState& state = *tracks[t];

		int rendered = 0;
		const float* srcL = nullptr;
		const float* srcR = nullptr;

		if (usingInPlace)
		{
			const size_t stride = (size_t) juce::jmax (1, maxBlockSize);
			rendered = inPlaceRendered;
			srcL = inPlaceLeft.data () + t * stride;
			srcR = inPlaceRight.data () + t * stride;
		}
		else
		{
			playback::ITrackPlayer& player = *trackPlayers[t];
			rendered = player.render (mixLeft.data(), mixRight.data(), usable);
			srcL = mixLeft.data();
			srcR = mixRight.data();
		}

		if (rendered <= 0)
		{
			state.peakL.store (0.0f);
			state.peakR.store (0.0f);

			if (captureScopes && t < trackScopes.size ())
			{
				// A track that produced no samples this block still advances the scope's timeline
				// with silence; leaving the old ring contents would freeze a stale waveform.
				trackScopes[t].writeSilence ((size_t) usable);
			}

			continue;
		}

		// The gain the mix applies (mute/solo included), shared by the output and the scope copy.
		const float effectiveGain = trackIsAudible (state.mute.load(), state.solo.load(), anySolo)
									  ? state.gain.load() : 0.0f;
		const float pan = juce::jlimit (-1.0f, 1.0f, state.pan.load());
		// balance law: the centre keeps both sides at unity, panning attenuates the far side
		const float gainL = effectiveGain * (pan > 0.0f ? 1.0f - pan : 1.0f);
		const float gainR = effectiveGain * (pan < 0.0f ? 1.0f + pan : 1.0f);

		// where this track goes: the internal master bus, or straight to one output bus
		const playback::OutputTarget target = state.output.load();
		const bool toMaster = (target == playback::kMasterOutput);
		const bool toBus = ! toMaster
						   && playback::isRealOutputBus (target)
						   && target < busCount
						   && buses[target].isConnected();

		float* destL = toMaster ? masterLeft.data() : (toBus ? buses[target].left : nullptr);
		float* destR = toMaster ? masterRight.data() : (toBus ? buses[target].right : nullptr);

		float peakL = 0.0f;
		float peakR = 0.0f;
		for (int i = 0; i < rendered; ++i)
		{
			const float l = srcL[(size_t) i] * gainL;
			const float r = srcR[(size_t) i] * gainR;

			// a track whose target bus is not connected is silent (the strip's dropdown
			// marks that bus as "not connected", so this is never a surprise)
			if (destL != nullptr)
			{
				destL[i] += l;
				destR[i] += r;
			}

			// the track meter keeps showing the track's own level, wherever it is routed
			peakL = juce::jmax (peakL, std::abs (l));
			peakR = juce::jmax (peakR, std::abs (r));
		}
		state.peakL.store (peakL);
		state.peakR.store (peakR);

		if (captureScopes && t < trackScopes.size ())
		{
			// The scope copy sits after gain and mute/solo and before pan (D2): one curve per track,
			// mono, matching the meter's level without letting pan shrink the drawing.
			const int produced = juce::jmin (rendered, usable);
			trackScopes[t].writeMixed (srcL, srcR, effectiveGain, produced);
			trackScopes[t].writeSilence ((size_t) (usable - produced));
		}
	}

	if (captureScopes)
	{
		// In-place playback that returned no samples falls back to the single player below for
		// track 0 only; the remaining rings still advance with silence so no row stays frozen.
		for (size_t t = numTracks; t < trackScopes.size (); ++t)
		{
			trackScopes[t].writeSilence ((size_t) usable);
		}
	}
}

void PlaybackEngine::finaliseMasterBus (const playback::OutputBusBuffers* buses, int busCount, int usable)
{
	// --- the master bus: fader -> mute -> meter -> its target bus -----------------------------
	// the mixer master (the master strip's fader): a mix-time gain on the master sum
	const float mixerMaster = mixerMasterGain.load();
	if (mixerMaster != 1.0f)
	{
		juce::FloatVectorOperations::multiply (masterLeft.data(), mixerMaster, usable);
		juce::FloatVectorOperations::multiply (masterRight.data(), mixerMaster, usable);
	}

	if (masterMuted.load())
	{
		// muting the master silences only what the master contributes - tracks on real buses
		// keep playing, and the master meter (which measures the master bus) reads zero
		juce::FloatVectorOperations::clear (masterLeft.data(), usable);
		juce::FloatVectorOperations::clear (masterRight.data(), usable);
	}

	// the master meter: the level of the master bus, read lock-free by the UI
	float peakL = 0.0f;
	float peakR = 0.0f;
	for (int i = 0; i < usable; ++i)
	{
		peakL = juce::jmax (peakL, std::abs (masterLeft[(size_t) i]));
		peakR = juce::jmax (peakR, std::abs (masterRight[(size_t) i]));
	}
	outputPeakL.store (peakL);
	outputPeakR.store (peakR);

	const playback::OutputTarget masterTarget = masterOutput.load();
	const bool masterTargetConnected = buses != nullptr
										&& playback::isRealOutputBus (masterTarget)
										&& masterTarget < busCount
										&& buses[masterTarget].isConnected();

	if (masterTargetConnected)
	{
		float* destL = buses[masterTarget].left;
		float* destR = buses[masterTarget].right;
		for (int i = 0; i < usable; ++i)
		{
			destL[i] += masterLeft[(size_t) i];
			destR[i] += masterRight[(size_t) i];
		}
	}
}

void PlaybackEngine::applyOutputVolume (const playback::OutputBusBuffers* buses, int busCount, int numSamples)
{
	if (dcBlockEnabled.load ())
	{
		applyDcBlock (buses, busCount, numSamples);
	}

	// The output volume (the transport card's slider) is the very last stage and applies to
	// every bus - it is the plugin's own output level, so direct outputs are not exempt.
	const float outputVolume = masterVolume.load();
	if (outputVolume != 1.0f)
	{
		for (int bus = 0; bus < busCount; ++bus)
		{
			if (buses[bus].left != nullptr)
			{
				juce::FloatVectorOperations::multiply (buses[bus].left, outputVolume, numSamples);
			}
			if (buses[bus].right != nullptr)
			{
				juce::FloatVectorOperations::multiply (buses[bus].right, outputVolume, numSamples);
			}
		}
	}
}

void PlaybackEngine::applyDcBlock (const playback::OutputBusBuffers* buses, int busCount, int numSamples)
{
	// A one-pole high pass: y[n] = x[n] - x[n-1] + r * y[n-1]. r is set for a corner at five hertz,
	// low enough that nothing musical is touched and high enough that the drift is gone within a
	// second or so.
	const double rate = sampleRate > 0.0 ? sampleRate : 44100.0;
	const float r = (float) (1.0 - 2.0 * juce::MathConstants<double>::pi * 5.0 / rate);

	for (int bus = 0; bus < juce::jmin (busCount, (int) dcBlockStates.size()); ++bus)
	{
		auto& state = dcBlockStates[(size_t) bus];

		if (buses[bus].left != nullptr)
		{
			for (int i = 0; i < numSamples; ++i)
			{
				const float x = buses[bus].left[i];
				const float y = x - state.lastInL + r * state.lastOutL;
				state.lastInL = x;
				state.lastOutL = y;
				buses[bus].left[i] = y;
			}
		}

		if (buses[bus].right != nullptr)
		{
			for (int i = 0; i < numSamples; ++i)
			{
				const float x = buses[bus].right[i];
				const float y = x - state.lastInR + r * state.lastOutR;
				state.lastInR = x;
				state.lastOutR = y;
				buses[bus].right[i] = y;
			}
		}
	}
}

void PlaybackEngine::publishPositionAndEnd (void)
{
	// publish the position for the lock-free UI getter (an O(1) query, still under the lock);
	// the first player carries the song timeline in both modes
	const double position = trackPlayers[0]->positionSeconds();

	// Not while a seek is outstanding: the players are still at the old position until the worker
	// is done, and publishing that would drag the bar back to where it came from for a moment.
	if (position >= 0.0 && ! seekRequested.load ())
	{
		positionSeconds.store (position);
	}

	if (trackPlayers[0]->isFinished())
	{
		finished = true;
		playing = false;	// the song is over -> silence
		paused = false;
	}
}





void PlaybackEngine::captureScope (const float* left, int numSamples)
{
	if (left == nullptr || numSamples <= 0)
	{
		return;
	}

	const auto count = (uint32_t) kScopeSamples;
	auto position = scopeWrite.load (std::memory_order_relaxed);

	for (int i = 0; i < numSamples; ++i)
	{
		scopeSamples[(position + (uint32_t) i) % count].store (left[i], std::memory_order_relaxed);
	}

	scopeWrite.store ((position + (uint32_t) numSamples) % count, std::memory_order_relaxed);
}

void PlaybackEngine::setStateCaptureWanted (bool wanted)
{
	stateCaptureWanted.store (wanted);
}

bool PlaybackEngine::captureChipState (playback::ChipStateSnapshot& snapshot) const
{
	std::unique_lock<std::mutex> guard (stateMutex, std::try_to_lock);

	if (! guard.owns_lock ())
	{
		return false;
	}

	snapshot = stateSnapshot;
	return snapshot.valid;
}

chips::RenderedNote PlaybackEngine::renderNoteAt (int trackIndex, double hz,
												  const chips::VoicePatch* patch,
												  const chips::NoteRenderShape& shape) const
{
	if (trackIndex < 0 || trackIndex >= (int) trackPlayers.size ())
	{
		return {};
	}

	const auto* player = trackPlayers[(size_t) trackIndex].get ();

	return player->renderNoteAt (trackIndex, hz, patch, shape);
}

int PlaybackEngine::readScope (float* dest, int maxSamples) const
{
	if (dest == nullptr || maxSamples <= 0)
	{
		return 0;
	}

	const auto count = (uint32_t) kScopeSamples;
	const auto wanted = (uint32_t) juce::jmin (maxSamples, (int) count);
	const auto end = scopeWrite.load (std::memory_order_relaxed);

	for (uint32_t i = 0; i < wanted; ++i)
	{
		// Walk backwards from the newest sample so the caller always gets the most recent window.
		const auto index = (end + count - wanted + i) % count;
		dest[i] = scopeSamples[index].load (std::memory_order_relaxed);
	}

	return (int) wanted;
}

//==============================================================================
// the per-track scope (the Oscilloscope page)

void PlaybackEngine::resetMixScope (void)
{
	// The combined ring has no write counter that readScope() clamps against: it always returns
	// the last kScopeSamples slots. Clearing it therefore means zeroing those slots, not just
	// rewinding scopeWrite - otherwise a stop or seek would expose older samples from the wrap.
	for (auto& sample : scopeSamples)
	{
		sample.store (0.0f, std::memory_order_relaxed);
	}

	scopeWrite.store (0, std::memory_order_relaxed);
}

void PlaybackEngine::resetTrackScopes (void)
{
	for (auto& ring : trackScopes)
	{
		ring.reset ();
	}

	resetMixScope ();
	trackScopeGeneration.fetch_add (1, std::memory_order_release);
}

void PlaybackEngine::setTrackScopeWanted (bool wanted)
{
	if (wanted == trackScopeWanted.load (std::memory_order_relaxed))
	{
		return;
	}

	const bool wasWanted = trackScopeWanted.exchange (wanted, std::memory_order_relaxed);

	if (wanted && ! wasWanted)
	{
		// A view that comes back must not show the samples left over from before it left - the
		// rings kept whatever the last visit captured.
		const juce::ScopedLock sl (lock);
		resetTrackScopes ();
	}
}

int PlaybackEngine::readTrackScope (size_t trackIndex, float* dest, int maxSamples,
									uint64_t* endSample) const
{
	if (trackIndex >= trackScopes.size ())
	{
		return 0;
	}

	return trackScopes[trackIndex].readLatest (dest, maxSamples, endSample);
}

std::size_t PlaybackEngine::getTrackScopeCapacity (void) const
{
	return trackScopes.empty () ? 0 : trackScopes.front ().capacity ();
}

} // namespace toybox
