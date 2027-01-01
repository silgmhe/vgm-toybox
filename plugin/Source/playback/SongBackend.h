#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

#include <juce_core/juce_core.h>

#include "chips/ChipTypes.h"
#include "midi/MidiCapability.h"
#include "playback/MidiSequence.h"
#include "playback/ChipState.h"
#include "playback/WaveExport.h"

/**
	The playback backend port - the standard every format engine (libvgm today, an SNES/SPC
	engine tomorrow) is plugged into.

	Nothing in this header may include a format engine's headers: the core (PlaybackEngine and
	everything above it) only ever sees these types. The rule is enforced by a source guard in
	the build script ("no backend headers outside Source/backends/").

	Three ports, from the outside in:

	  plugins and players -> PlaybackEngine -> ISongBackend -> ISongInstance -> ITrackPlayer

	* `ISongBackend`  recognises a file image and opens it.
	* `ISongInstance` is one open song: its metadata, its tracks and its capabilities.
	* `ITrackPlayer`  is one renderable, *isolated* instance - a song player that can be asked
	  to output only a single track. The mixer creates one per track (see IsolationMode).

	Real-time contract (the core relies on it, the tests guard it):

	1. `ITrackPlayer::render()` runs on the audio thread: **no locks, no allocation, no logging,
	   no exceptions**. Switching track parameters (gain / pan / mute / solo) never goes through
	   a backend at all - the core mixes with plain atomics.
	2. Everything else is message-thread only and is called while the engine holds its lock, so
	   a backend may allocate and log there.
	3. `render()` writes at most `numSamples` frames into the two float buffers and returns how
	   many it wrote; the caller leaves the rest silent. Full scale is +/- 1.0.
	4. Backends never call back into the core from the audio thread - the "finished" state is a
	   plain atomic the backend writes and the core reads.
*/
namespace toybox::playback
{

/** Opaque handle of a sound device inside the loaded song. Was libvgm's `PLR_DEV_INFO::id`. */
using DeviceId = uint32_t;

/** Opaque handle of one track (a channel of a device, or a whole device). */
using TrackId = uint32_t;

/** The song image, owned by the core and shared by every player of the song. */
struct SongMemory
{
	const void* data = nullptr;
	std::size_t size = 0;
	juce::File file;				// for the extension check and for the UI

	/** **Which song of a multi-song file to open**, or -1 for the one the header names. A backend that
		has only one song ignores it; one that has many (NSF, GBS) uses it to start elsewhere - the
		header's choice is a default, not the whole list.
	*/
	int songIndex = -1;

	bool isValid (void) const { return data != nullptr && size > 0; }
};

/** One sound device the song uses - the chips card shows these. */
struct ChipInfo
{
	juce::String name;				// "YM2612", "SN76489", ...
	juce::String core;				// the emulation core libvgm picked ("Nuked", "MAME", ...)
	DeviceId deviceId {};
};

// MidiCapability now lives in midi/MidiCapability.h: it describes what a decoder can produce, and
// a capability table has to be testable without a window. Declared in this namespace, so every
// use of `playback::MidiCapability` reads the same.

/** One mixer track: a channel of a device, or the whole device when it cannot be split. */
struct TrackInfo
{
	TrackId id {};
	DeviceId deviceId {};
	int deviceIndex = 0;			// devices are numbered in song order; tracks of one device group
	int channelIndex = -1;			// -1 = the whole device (it cannot be isolated any further)
	bool isolatable = true;			// false: the backend cannot render this device channel by channel
	juce::String name;				// "Pulse 1" / "Ch 3" / "All"
	juce::String groupName;			// the group header above the strip row (device name, "#2" ...)
	MidiCapability midiCapability = MidiCapability::unavailable;

	/** **Which device this row really belongs to, and which channel within it.**

		`deviceId` is the device's public handle, and for a linked voice set that handle is its *parent's*
		- the row is created inside the head's loop - so it cannot be used to find the voice.
		`channelIndex` is the song-wide number and cannot be turned back into a device-local one either.

		These two are written where both facts are still known (`describeSong`), so no reader has to infer
		them from order or arithmetic. A negative `deviceChannel` means the row covers the whole device,
		because the core cannot isolate it any further.

		They sit at the end of the struct so the aggregate initialisers elsewhere keep their meaning.
	*/
	DeviceId sourceDeviceId {};
	int deviceChannel = -1;

	/** **The libvgm device type**, which is how a device is addressed at all. The id cannot always do it:
		the YM2610's SSG is reported with its parent's id, so `(id, channel)` matched the FM voices and put
		its three square waves on FM 1..3. Type plus channel names one voice; a song with two chips of the
		same type is outside what this pairing can express.
	*/
	uint16_t sourceDeviceType = 0;

	/** **What this channel makes its sound with**, for the mixer's type icon.

		Read from the decoder while the tracks are enumerated, because that is the only thing that
		knows: `name` above is free text from the driver, and the same square wave arrives as
		`Square A` from one chip, `Pulse 1` from another, `Ch 3` when the driver names nothing.
		`unknown` for a whole-device row (`deviceChannel < 0`), which has no single kind to draw.
	*/
	chips::ChannelKind channelKind = chips::ChannelKind::unknown;

	/** **Which chip card entry this track belongs to** - an index into `SongInfo::chips`
		(`PlaybackEngine::getChips()`). Written by the backend where both lists are built, so it is
		one fact rather than a name match in the UI: two chips of one model get their own entries,
		and a linked voice set (the SSG behind an OPN, the YMF262 behind an OPL4) shares its
		parent's entry. -1 = unknown (the backend did not fill it).
	*/
	int chipIndex = -1;
};

/** Metadata and timeline facts of an open song, in seconds. */
struct SongInfo
{
	juce::String formatName;					// the engine that opened the file ("VGMPlayer")
	/** Play length with the current loop setting; `loopsForever` songs report one pass. */
	double durationSeconds = 0.0;
	/** One playthrough, independent of the loop setting (excludes the fade tail). */
	double singlePassSeconds = 0.0;
	/** Length of the loop, or 0 when the song has no loop point. */
	double loopLengthSeconds = 0.0;
	/** Position the seek bar jumps back to, or < 0 when the song has no loop point. */
	double loopPointSeconds = -1.0;
	/** The song only ends when the user stops it (the backend reports an infinite runtime). */
	bool loopsForever = false;
	std::map<juce::String, juce::String> tags;
	std::vector<ChipInfo> chips;

	/** **How many songs the file holds and which one is open.** A single-song format reports 1/0; an
		NSF reports its own count, because the header's starting track is often not the one a listener
		wants - some rips put a jingle or a bare sound effect there and the music elsewhere.
	*/
	int songCount = 1;
	int songIndex = 0;
};

/** How a backend achieves "one instance per track". */
enum class IsolationMode
{
	/** Every track gets its own player instance (the emulation is suspended elsewhere). */
	multiInstance,
	/** One instance outputs one track internally (per-channel gain inside the emulation). */
	inPlaceChannelMix,
	/** No isolation at all - the song is a single track. */
	none
};

/** What the backend can do - the core degrades explicitly instead of assuming. */
struct BackendCapabilities
{
	bool canSeek = false;				// seekSeconds() works
	bool canLoop = false;				// the loopCount of setTimeline() is honoured
	bool canFade = false;				// the fadeSeconds of setTimeline() is honoured
	bool hasLoopPoint = false;			// the song carries a loop point (the seek bar marker)
	bool canMuteChips = false;			// setChipAudible() works (the chips card)

	/** The backend produces a MIDI sequence at all. Off for a backend that emulates rather than
		reads registers - offering a MIDI channel there would promise notes nothing can send. */
	bool canEmitMidi = false;
	IsolationMode isolation = IsolationMode::none;
	bool rendersAtHostRate = false;		// the backend can render at any host sample rate
	double nativeSampleRate = 0.0;		// its own rate when it cannot (0 = does not care)
};

/** One renderable player of a song, isolated to a single track. Created already prepared and
	loaded (ISongInstance::createPlayer()), so the core never has to know how a backend gets
	its bytes - unpacking a container is entirely the backend's business. */
class ITrackPlayer
{
public:
	virtual ~ITrackPlayer (void) = default;

	virtual void start (void) = 0;
	/** Stops advancing the player. A backend that only advances inside render() (libvgm does)
		may implement this as a no-op - the core stops calling render() while it is paused. */
	virtual void pause (void) = 0;
	/** Returns false when the backend cannot seek (see BackendCapabilities::canSeek). */
	virtual bool seekSeconds (double seconds) = 0;
	/** Loop count (0 = forever) and fade time of the last repetition. Message thread. */
	virtual void setTimeline (int loopCount, double fadeSeconds) = 0;

	/** Makes this instance output only `track` (the isolation the mixer is built on). */
	virtual void setTrackAudible (TrackId track, bool audible) = 0;

	/** Scales this instance's output. Formats whose mix has headroom - the NES is the example, its
		five four-bit channels never reach full scale - ask for a boost here rather than at the
		engine's master, so a format default cannot change how another format sounds. Ignored by
		backends that do not need it. */
	virtual void setOutputGain (float linear) { juce::ignoreUnused (linear); }

	/** Every distinct sample the song has started, decoded and ready to be written.

		Empty when the format has no samples to speak of - a wavetable chip has shapes, and a song
		that has not reached its samples yet has none - rather than a flag the caller has to ask
		twice. The NES backend fills it from its DPCM list; a PCM chip's backend would fill the
		same one, which is why this returns a value the writer understands rather than bytes.

		Called from the message thread while the audio thread is running, so an implementation
		copies rather than hands back a reference.
	*/
	virtual std::vector<DecodedSample> samples (void) const { return {}; }

	/** Fills a snapshot of the chips' live state for display. Backends that cannot describe their
		chips leave it untouched and return false - a panel that shows nothing is better than one
		that shows invented numbers.

		This is the per-frame contract for the keyboard page and the mixer: the audio thread calls
		it once per block, so an implementation copies rather than lending out live register arrays.
	*/
	virtual bool captureState (ChipStateSnapshot& snapshot) const
	{
		juce::ignoreUnused (snapshot);
		return false;
	}

	/** **The same note at a different pitch**, for the export dialog's pinned-note option.

		The panel already holds every channel's patch, but re-rendering it there would need a chip
		driver, and drivers live in the backends - `chips/` may not include an engine header, and
		neither may `ui/`. So the question goes back to whoever owns one.

		The rate comes back with the samples - `chips::RenderedNote` - because export runs at the
		chip's own rate while the panel draws at `chips::kVisualNoteRate`, and the two differ.

		Default: a backend with no computed notes says so by leaving `wave` null, and the exporter
		keeps the waveform it already had rather than inventing one.
	*/
	/** @param patch the voice to render; required, because the caller already holds it.
		@param shape the note's length and normalisation, read where the settings live.

		**Both are passed rather than looked up.** A caller that holds the `ChannelState` already has
		its `voicePatch`; leaving the backend to find it again means matching a chip channel against
		a mixer row, and when that match fails the answer is an empty note - which the exporter cannot
		tell from "this row has nothing", so it keeps the panel's 8 kHz shape and the file comes out a
		staircase. That is exactly what happened to a dragged YM2610 voice.

		`shape` is the same rule one step out: this runs on the export pool, and reading
		`SettingsStore` here would be a second source of three values the message thread knows.
	*/
	virtual chips::RenderedNote renderNoteAt (int track, double hz,
											  const chips::VoicePatch* patch,
											  const chips::NoteRenderShape& shape) const
	{
		(void) track;
		(void) hz;
		(void) patch;
		(void) shape;
		return {};
	}
	/** Silences one device (the chips card). No-op when the backend cannot mute chips. */
	virtual void setChipAudible (DeviceId device, bool audible) = 0;

	/** Audio thread: see the real-time contract above. Returns the frames written. */
	virtual int render (float* left, float* right, int numSamples) = 0;

	/** Fills one buffer per track for the same block, for backends that can produce every track in
		a single pass (IsolationMode::inPlaceChannelMix). `buffers` holds `trackCount` stereo pairs,
		each `numSamples` frames long; the backend writes all of them or none.

		Returns the frames written, or 0 when it cannot render several tracks at once - the core then
		falls back to one player per track, which is what every backend did before this existed.
		Default is 0, so adding it changed nothing for anyone. */
	virtual int renderTracks (float* const* buffers, int trackCount, int numSamples)
	{
		(void) buffers;
		(void) trackCount;
		(void) numSamples;
		return 0;
	}

	/** Playback position in seconds (message thread; the core caches it for the UI). */
	virtual double positionSeconds (void) = 0;
	/** Set by the backend when the song reached its end (plain atomic, read lock-free). */
	virtual bool isFinished (void) const = 0;
};

/** One open song: metadata, track list and the factory for its players. */
class ISongInstance
{
public:
	virtual ~ISongInstance (void) = default;

	/** Metadata and timeline facts - refreshed by setTimeline(), so read it after calling it. */
	virtual const SongInfo& getInfo (void) const = 0;
	/** Optional MIDI event stream for this song; null when the backend has no decoder. */
	virtual const MidiSequence* getMidiSequence (void) const { return nullptr; }

	/** True while the stream above is still being produced.

		A format that has to be run to be understood cannot hand over its notes at load time, so
		it produces them on a thread of its own and publishes them when it is done. This says the
		work is still outstanding, so a caller can wait for it rather than conclude the song is
		silent - the suite does, and the keyboard shows "analysing" on the rows that need it.
	*/
	virtual bool isAnalysing (void) const { return false; }
	/** One entry per mixer track; empty when the song has no devices at all. */
	virtual const std::vector<TrackInfo>& getTracks (void) const = 0;
	virtual BackendCapabilities getCapabilities (void) const = 0;

	/** Host sample rate and maximum block size - call once after open(), before createPlayer().
		Returns false (and fills errorMessage) when the song cannot be prepared. */
	virtual bool prepare (double hostSampleRate, int maxBlockSize, juce::String& errorMessage) = 0;

	/** Loop count (0 = forever) and fade seconds; the next getInfo() reflects them and players
		created later already carry them (live players are updated by ITrackPlayer::setTimeline). */
	virtual void setTimeline (int loopCount, double fadeSeconds) = 0;

	/** **One player for `trackIndex`.** Prepared for the host and with the song loaded.

		Returns nullptr - and fills `errorMessage` - only when the song cannot be loaded.

		**Never null for a track that merely has nothing to play.** A backend can tell from the song
		data that a track carries no events at all, and an emulation built for it would cost a chip's
		full private state, a sample ROM included, to produce silence. Such a track gets a
		`SilentTrackPlayer` instead of an emulation: the row stays, the cost does not, and - the part
		that matters - every caller keeps the assumption that a player is always there. Returning
		null for these moved "does this track have a player" into every place that walks the list.

		Called once per track in multiInstance mode, once otherwise.
	*/
	virtual std::unique_ptr<ITrackPlayer> createPlayer (int trackIndex, juce::String& errorMessage) = 0;
};

/** A format backend: recognises a song image and opens it. */
class ISongBackend
{
public:
	virtual ~ISongBackend (void) = default;

	virtual juce::String getName (void) const = 0;
	/** The file extensions this backend handles (".vgm", ".vgz", ...) - drives the file dialog. */
	virtual juce::StringArray getFileExtensions (void) const = 0;
	/** Cheap check (magic bytes, extension) whether open() has a chance to succeed. */
	virtual bool canOpen (const SongMemory& memory) const = 0;
	/** Opens the song. Returns nullptr and fills errorMessage when it cannot. */
	virtual std::unique_ptr<ISongInstance> open (const SongMemory& memory, juce::String& errorMessage) = 0;
};

} // namespace toybox::playback
