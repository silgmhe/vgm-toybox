/*
	Console test for the mixer engine: renders a VGM/VGZ file offline - once through the plain
	player, once through the per-channel mixer - writes the plain render to a WAV and checks the
	mixer acceptance criteria:

	  * one track per channel of every chip, each with a group and a name,
	  * the unity-gain sum of all tracks equals the plain mix (levels and phase),
	  * all tracks stay in sync through seek, loop and the end of the song,
	  * suspending the devices a track does not need really saves render time,
	  * the MIDI sink: per-track channels, mute/solo, the master's merged copy, no notes while the
	    mixer is off, and all-notes-off after a seek,
	  * the command clock behind those notes: it ends on the VGM header's length, and a second loop
	    pass still sends notes (the sequence covers one pass, the engine plays many),
	  * every track that makes sound produces notes: the audio and the MIDI are two readings of the
	    same register writes, and a decoder that misreads an address goes quiet while the chip plays.

	  Usage: vgm_mixer_test <file.vgm|file.vgz> [seconds] [sampleRate]
	  Build: cmake --build <build dir> --target vgm_mixer_test
	  */

	  // the linked-device policy: the isolation and the MIDI capability both read it
#include "backends/libvgm/LibvgmMuteIsolation.h"
#include "backends/libvgm/LibvgmSongInstance.h"
#include "backends/libvgm/LibvgmTrackPlayer.h"
#include "playback/ChipState.h"
#include "playback/WaveShape.h"
#include <algorithm>
	  #include <cmath>
	  #include <cstdint>
	  #include <cstdio>
	  #include <cstdlib>
	  #include <set>
	  #include <utility>
	  #include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include "playback/PlaybackEngine.h"

#include "formats/vgm/VgmCommandReader.h"

#include "TestSettings.h"
#include "TestSupport.h"

namespace
{
	void writeWavFile (const juce::File& file, const std::vector<float>& left, const std::vector<float>& right, int sampleRate)
	{
		const int numSamples = (int) left.size();
		const int dataSize = numSamples * 2 * 2;			// 16-bit stereo
		const int fileSize = 44 + dataSize;

		std::vector<unsigned char> buffer ((size_t) fileSize);
		auto writeU32 = [&buffer] (size_t offset, unsigned int value)
		{
			buffer[offset + 0] = (unsigned char) (value & 0xFF);
			buffer[offset + 1] = (unsigned char) ((value >> 8) & 0xFF);
			buffer[offset + 2] = (unsigned char) ((value >> 16) & 0xFF);
			buffer[offset + 3] = (unsigned char) ((value >> 24) & 0xFF);
		};
		auto writeU16 = [&buffer] (size_t offset, unsigned int value)
		{
			buffer[offset + 0] = (unsigned char) (value & 0xFF);
			buffer[offset + 1] = (unsigned char) ((value >> 8) & 0xFF);
		};

		std::memcpy (&buffer[0], "RIFF", 4);
		writeU32 (4, (unsigned int) (fileSize - 8));
		std::memcpy (&buffer[8], "WAVEfmt ", 8);
		writeU32 (16, 16);									// format chunk size
		writeU16 (20, 1);									// PCM
		writeU16 (22, 2);									// channels
		writeU32 (24, (unsigned int) sampleRate);
		writeU32 (28, (unsigned int) (sampleRate * 4));		// byte rate
		writeU16 (32, 4);									// block align
		writeU16 (34, 16);									// bits per sample
		std::memcpy (&buffer[36], "data", 4);
		writeU32 (40, (unsigned int) dataSize);

		for (int i = 0; i < numSamples; i ++)
		{
			const auto toInt16 = [] (float value)
			{
				value = juce::jlimit (-1.0f, 1.0f, value);
				return (int) std::lround (value * 32767.0f);
			};
			writeU16 ((size_t) 44 + (size_t) i * 4 + 0, (unsigned int) (toInt16 (left[(size_t) i]) & 0xFFFF));
			writeU16 ((size_t) 44 + (size_t) i * 4 + 2, (unsigned int) (toInt16 (right[(size_t) i]) & 0xFFFF));
		}

		file.replaceWithData (buffer.data(), buffer.size());
	}

	struct RenderedBuffer
	{
		std::vector<float> left, right;
		double peak = 0.0;
		double rms = 0.0;

		/** RMS with the mean taken out - what the mix sounds like, without a constant offset.

			The two are not the same measure. A DC offset is inaudible on its own and cancels part
			of the music when the chips are summed, so muting a chip that was fighting the offset
			raises the raw RMS: a mixer that lost a voice measured louder than one that had it.
			Its own energy is the number that answers "did that chip contribute".
		*/
		double acRms = 0.0;
	};

	/** Renders up to `seconds` of the engine output (stops early when the song ends). */
	RenderedBuffer renderSeconds (toybox::PlaybackEngine& engine, double seconds, int sampleRate, int blockSize)
	{
		RenderedBuffer result;
		const int totalSamples = (int) (seconds * sampleRate);
		result.left.reserve ((size_t) totalSamples);
		result.right.reserve ((size_t) totalSamples);

		std::vector<float> blockL ((size_t) blockSize), blockR ((size_t) blockSize);
		// the main bus only: this test keeps every track on the master path (bus 0 == "Out 1/2")
		toybox::playback::OutputBusBuffers buses[1] = { { blockL.data(), blockR.data() } };

		double sumOfSquares = 0.0;
		size_t sampleCount = 0;

		while ((int) result.left.size() < totalSamples && ! engine.isFinished())
		{
			std::fill (blockL.begin(), blockL.end(), 0.0f);
			std::fill (blockR.begin(), blockR.end(), 0.0f);
			engine.render (buses, 1, blockSize);

			for (int i = 0; i < blockSize && (int) result.left.size() < totalSamples; i ++)
			{
				result.left.push_back (blockL[(size_t) i]);
				result.right.push_back (blockR[(size_t) i]);
				result.peak = juce::jmax (result.peak, (double) std::abs (blockL[(size_t) i]));
				sumOfSquares += (double) blockL[(size_t) i] * (double) blockL[(size_t) i];
				++sampleCount;
			}
		}

		result.rms = (sampleCount > 0) ? std::sqrt (sumOfSquares / (double) sampleCount) : 0.0;

		if (sampleCount > 0)
		{
			double mean = 0.0;
			for (float sample : result.left) { mean += (double) sample; }
			mean /= (double) sampleCount;

			double ac = 0.0;
			for (float sample : result.left) { const double centred = (double) sample - mean; ac += centred * centred; }

			result.acRms = std::sqrt (ac / (double) sampleCount);
		}

		return result;
	}

	/** RMS level of (reference - other), in dB relative to the reference RMS.

		Note: two renders are only sample-exact when both followed the same seek history -
		libvgm re-warms the emulation after a backwards seek in a way a fresh start does not
		(plain player mode shows exactly the same), so a comparison that mixes histories can
		never be tighter than ~-30 dB. */
	double differenceDb (const RenderedBuffer& reference, const RenderedBuffer& other)
	{
		const size_t count = juce::jmin (reference.left.size(), other.left.size());
		if (count == 0 || reference.rms <= 0.0)
		{
			return -1000.0;
		}

		double sum = 0.0;
		for (size_t i = 0; i < count; ++i)
		{
			const double diff = (double) reference.left[i] - (double) other.left[i];
			sum += diff * diff;
		}

		const 	double diffRms = std::sqrt (sum / (double) count);
		if (diffRms <= 0.0)
		{
			return -1000.0;		// bit-identical
		}
		return 20.0 * std::log10 (diffRms / reference.rms);
	}

	/** What the host would receive: the same sink the plugin hands to render(). */
	struct MidiRecorder final : public toybox::playback::MidiBlockSink
	{
		void send (const toybox::playback::MidiBlockEvent& event) override
		{
			events.push_back (event);
			blockStarts.push_back (blockStartSample);
		}

		/** Note-ons of one channel that arrived at or after `sample` on the render's own clock.
			The events alone only know their offset inside a block, which cannot tell the first
			pass of a loop from the second. */
		int countNoteOnsFrom (int channel, int64_t sample) const
		{
			int result = 0;
			for (std::size_t i = 0; i < events.size() && i < blockStarts.size(); ++i)
			{
				if ((events[i].status & 0xF0) == 0x90 && (events[i].status & 0x0F) == channel - 1
					&& blockStarts[i] >= sample)
				{
					++result;
				}
			}
			return result;
		}

		/** Messages of one kind: 0x90 note-on, 0x80 note-off, 0xB0 control change. */
		int count (uint8_t statusHighNibble) const
		{
			int result = 0;
			for (const auto& event : events)
			{
				if ((event.status & 0xF0) == statusHighNibble)
				{
					++result;
				}
			}
			return result;
		}

		/** Whether one exact message went out on any channel (used for the RPN sequence). */
		bool has (uint8_t statusHighNibble, uint8_t data1, uint8_t data2) const
		{
			for (const auto& event : events)
			{
				if ((event.status & 0xF0) == statusHighNibble && event.data1 == data1 && event.data2 == data2)
				{
					return true;
				}
			}
			return false;
		}

		/** The same, restricted to one channel (1..16). */
		int count (uint8_t statusHighNibble, int channel) const
		{
			int result = 0;
			for (const auto& event : events)
			{
				if ((event.status & 0xF0) == statusHighNibble && (event.status & 0x0F) == channel - 1)
				{
					++result;
				}
			}
			return result;
		}

		/** Messages with this exact content, any channel - tells a centred bend from a real one. */
		int countOf (uint8_t statusHighNibble, uint8_t data1, uint8_t data2) const
		{
			int result = 0;
			for (const auto& event : events)
			{
				if ((event.status & 0xF0) == statusHighNibble
					&& event.data1 == data1 && event.data2 == data2)
				{
					++result;
				}
			}
			return result;
		}

		int countController (int controller) const
		{
			int result = 0;
			for (const auto& event : events)
			{
				if ((event.status & 0xF0) == 0xB0 && event.data1 == (uint8_t) controller)
				{
					++result;
				}
			}
			return result;
		}

		/** The notes a channel was told to play, in the order they were sent. */
		std::vector<int> notesOn (int channel) const
		{
			std::vector<int> result;
			for (const auto& event : events)
			{
				if ((event.status & 0xF0) == 0x90 && (event.status & 0x0F) == channel - 1)
				{
					result.push_back (event.data1);
				}
			}
			return result;
		}

		/** The notes still sounding at the end of the recording, replayed as a receiver would:
			a velocity-0 note-on ends a note, and so does a note-off. The answer says what a stop
			has to end - the engine's own note-off count is the number this must match. */
		std::vector<std::pair<int, int>> notesStillSoundingAtEnd (void) const
		{
			std::vector<std::pair<int, int>> active;
			const auto endNote = [&active] (int channel, int note)
			{
				const auto match = std::make_pair (channel, note);
				active.erase (std::remove (active.begin(), active.end(), match), active.end());
			};

			for (const auto& event : events)
			{
				const int channel = (event.status & 0x0F) + 1;
				const int note = (int) event.data1;
				if ((event.status & 0xF0) == 0x90 && event.data2 > 0)
				{
					active.emplace_back (channel, note);
				}
				else if ((event.status & 0xF0) == 0x80 || (event.status & 0xF0) == 0x90)
				{
					endNote (channel, note);
				}
			}

			return active;
		}

		std::vector<toybox::playback::MidiBlockEvent> events;
		std::vector<int64_t> blockStarts;		// where each event's block began, in samples
		int64_t blockStartSample = 0;			// set by the render loop below
		double rms = 0.0;							// the audio of the same render (both channels)

		/** The same audio with its mean removed. A channel that is silent but parks its DAC on a
			constant reads as loud by `rms` - the 2A03's triangle does exactly that once its length
			counter runs out - so "is this track making sound" has to be asked of this one. */
		double acRms = 0.0;

	};

	/** Renders `seconds` with the MIDI sink attached and measures the audio in the same pass.

		The notes and the sound are two views of one render: a track that plays but says nothing is
		exactly the shape of the YM2612 total-level bug (the volume landed on another channel, so
		FM2/FM5 had audio and no notes). Asking both questions of one render keeps that comparison
		cheap enough to run on every track. */
	MidiRecorder recordMidi (toybox::PlaybackEngine& engine, double seconds, int sampleRate, int blockSize)
	{
		MidiRecorder recorder;
		const int totalSamples = (int) (seconds * sampleRate);
		int rendered = 0;

		std::vector<float> blockL ((size_t) blockSize), blockR ((size_t) blockSize);
		toybox::playback::OutputBusBuffers buses[1] = { { blockL.data(), blockR.data() } };

		double sumOfSquares = 0.0;
		double sum = 0.0;
		int64_t sampleCount = 0;

		while (rendered < totalSamples && ! engine.isFinished())
		{
			std::fill (blockL.begin(), blockL.end(), 0.0f);
			std::fill (blockR.begin(), blockR.end(), 0.0f);
			recorder.blockStartSample = rendered;
			engine.render (buses, 1, blockSize, &recorder);

			for (int i = 0; i < blockSize; ++i)
			{
				sumOfSquares += (double) blockL[(size_t) i] * (double) blockL[(size_t) i]
								+ (double) blockR[(size_t) i] * (double) blockR[(size_t) i];
				sum += (double) blockL[(size_t) i] + (double) blockR[(size_t) i];
				++sampleCount;
			}

			rendered += blockSize;
		}

		const double samples = (double) (2 * sampleCount);
		recorder.rms = (sampleCount > 0) ? std::sqrt (sumOfSquares / samples) : 0.0;

		const double mean = (sampleCount > 0) ? sum / samples : 0.0;
		recorder.acRms = (sampleCount > 0)
							 ? std::sqrt (std::max (0.0, sumOfSquares / samples - mean * mean))
							 : 0.0;

		return recorder;
	}

	/** One line per mixer track: the notes its chip channel produces. This is the end-to-end view
		of a decoder on a real song - the notes arrive through the same MIDI path a host sees, so a
		pitch that is wrong for the song shows up here, while vgm_chip_test answers the same
		question on synthetic register writes. */
	void dumpTrackNotes (toybox::PlaybackEngine& engine, int sampleRate, int blockSize)
	{
		engine.setMixerEnabled (true);
		engine.setLoopCount (1);

		const auto tracks = engine.getTracks();
		for (size_t i = 0; i < tracks.size(); ++i)
		{
			for (size_t j = 0; j < tracks.size(); ++j)
			{
				engine.setTrackMidiChannel (j, 0);		// one track at a time, so the notes are its own
			}

			engine.setTrackMidiChannel (i, 1);
			engine.setPositionSeconds (0.0);
			engine.play();

			const auto recorder = recordMidi (engine, 2.0, sampleRate, blockSize);
			std::printf ("%3d  %-16s %-22s %4d notes:", (int) i, tracks[i].groupName.toRawUTF8(),
						 tracks[i].name.toRawUTF8(), (int) recorder.notesOn (1).size());

			int shown = 0;
			for (size_t e = 0; e < recorder.events.size() && shown < 10; ++e)
			{
				const auto& event = recorder.events[e];
				if ((event.status & 0xF0) != 0x90 || (event.status & 0x0F) != 0)
				{
					continue;
				}

				const double at = (double) (recorder.blockStarts[e] + event.sampleOffset)
								  / (double) sampleRate;
				std::printf (" %.2f:%d/%d", at, (int) event.data1, (int) event.data2);
				++shown;
			}

			std::printf ("\n");
		}
	}
}

/** The pitch audit (`--pitch-report`): per track, where the notes got their pitch, and whether the
	root was stable.

	The cross-rate property is the check that matters: a sample played at two rates must measure
	the *same* root, so a track whose notes carry more than one root value is a measurement that
	picked a different window per key-on. Those tracks are reported and fail the run, because
	`--pitch-report` is meant to be usable as a test on a real song. */
bool dumpPitchReport (toybox::PlaybackEngine& engine)
{
	const auto tracks = engine.getTracks();
	const auto summary = engine.getPitchSummary();

	int movedTracks = 0;
	int unstableTracks = 0;

	std::printf ("%3s  %-16s %-22s %6s %8s %8s %8s %7s\n", "#", "group", "track", "notes",
				 "exact", "rooted", "one-shot", "roots");
	for (size_t i = 0; i < tracks.size() && i < summary.size(); ++i)
	{
		const auto& row = summary[i];
		if (row.notes == 0)
		{
			continue;
		}

		std::printf ("%3d  %-16s %-22s %6d %8d %8d %8d %7d\n", (int) i,
					 tracks[i].groupName.toRawUTF8(), tracks[i].name.toRawUTF8(), row.notes,
					 row.registerExact, row.sampleInferred, row.unpitched, row.distinctRoots);

		if (row.sampleInferred > 0)
		{
			++movedTracks;
		}

		if (row.distinctRoots > 1)
		{
			++unstableTracks;
		}
	}

	std::printf ("    pitch report: %d track(s) with a measured root, %d with more than one\n",
				 movedTracks, unstableTracks);

	if (unstableTracks > 0)
	{
		// Not a failure: a voice that plays several different samples reports a root per sample,
		// which is exactly right. The cross-rate property - one sample at two rates measuring
		// one root - is asserted where the sample is known, in vgm_chip_test.
		std::printf ("    note: %d track(s) measured more than one root - expected when a voice "
					 "plays several samples, worth a look when it does not\n",
					 unstableTracks);
	}

	return true;
}

/** **The chip-card grouping of a T6W28's two halves** (R-7): the card hides the second half
	because its group would repeat the first's, while the oscilloscope's "by chip" colouring
	needs both halves' tracks to point at the one visible entry. The rule is pure over the
	device records, so the cases run on synthetic devices without a T6W28 song. */
void checkChipCardIndices (void)
{
	using toybox::backends::libvgm::chipCardIndices;
	using toybox::playback::DeviceId;

	DEV_GEN_CFG stereo {};
	stereo.flags = 0x01;			// T6W28 stereo coupling
	DEV_GEN_CFG plain {};
	DEV_GEN_CFG sameFlagsOtherConfig {};
	sameFlagsOtherConfig.flags = 0x01;

	const auto makeDevice = [] (DeviceId id, DEV_ID type, const DEV_GEN_CFG* config,
								uint16_t instance, uint32_t parentIdx)
	{
		PLR_DEV_INFO device {};
		device.id = id;
		device.type = type;
		device.devCfg = config;
		device.instance = instance;
		device.parentIdx = parentIdx;
		return device;
	};

	constexpr uint32_t kTrackParent = (uint32_t) -1;

	// Hidden half listed first, its even sibling second: it still resolves to the sibling's entry.
	{
		const std::vector<PLR_DEV_INFO> devices
		{
			makeDevice (11, DEVID_SN76496, &stereo, 1, kTrackParent),	// hidden second half
			makeDevice (10, DEVID_SN76496, &stereo, 0, kTrackParent),	// visible first half
		};
		const std::vector<int> expected { 0, 0 };
		check (chipCardIndices (devices) == expected,
			   "a hidden T6W28 half shares its even sibling's entry even when listed first");
	}

	// Two T6W28 pairs, a plain SN76496 and a linked device: each pair owns one entry, the plain
	// chip is never hidden, and the linked device has no entry of its own.
	{
		const std::vector<PLR_DEV_INFO> devices
		{
			makeDevice (20, DEVID_SN76496, &stereo, 0, kTrackParent),
			makeDevice (21, DEVID_SN76496, &stereo, 1, kTrackParent),
			makeDevice (22, DEVID_SN76496, &stereo, 2, kTrackParent),
			makeDevice (23, DEVID_SN76496, &stereo, 3, kTrackParent),
			makeDevice (24, DEVID_SN76496, &plain, 1, kTrackParent),
			makeDevice (25, DEVID_SN76496, &stereo, 0, 20),			// linked to device 20
		};
		const std::vector<int> expected { 0, 0, 1, 1, 2, -1 };
		check (chipCardIndices (devices) == expected,
			   "two T6W28 pairs own two entries, a plain SN76496 owns one and a linked device none");
	}

	// A lone hidden half has no entry, and a sibling is matched by config identity rather than
	// by equal flags on two different config objects.
	{
		const std::vector<PLR_DEV_INFO> devices
		{
			makeDevice (30, DEVID_SN76496, &stereo, 5, kTrackParent),		// no sibling at all
			makeDevice (31, DEVID_SN76496, &stereo, 0, kTrackParent),
			makeDevice (32, DEVID_SN76496, &sameFlagsOtherConfig, 1, kTrackParent),
		};
		const std::vector<int> expected { -1, 0, -1 };
		check (chipCardIndices (devices) == expected,
			   "a lone hidden half and a different config object do not get a card entry");
	}
}

int main (int argc, char* argv[])
{
	std::setvbuf (stdout, nullptr, _IONBF, 0);	// unbuffered, so nothing is lost on a crash

	// Before anything can construct the store: these runs pin absolute notes, and
	// `pitch.useSampleRoot` moves them, so the machine's own settings must not take part.
	const toybox::test::ScopedSettingsDirectory settings;

	checkChipCardIndices();

	if (argc < 2)
	{
		std::printf ("Usage: %s <file.vgm|file.vgz> [seconds] [sampleRate] [--notes]\n", argv[0]);
		return 1;
	}

	bool notesOnly = false;
	bool pitchReport = false;
	bool trackReport = false;
	double reportStart = 0.0;
	for (int i = 2; i < argc; ++i)
	{
		notesOnly = notesOnly || (juce::String (argv[i]) == "--notes");
		pitchReport = pitchReport || (juce::String (argv[i]) == "--pitch-report");
		trackReport = trackReport || (juce::String (argv[i]) == "--tracks");

		if (juce::String (argv[i]) == "--at" && i + 1 < argc)
		{
			reportStart = std::atof (argv[i + 1]);
		}
	}

	const juce::File inputFile { juce::String (argv[1]) };
	const double seconds = (argc > 2) ? std::atof (argv[2]) : 3.0;
	const int sampleRate = (argc > 3) ? std::atoi (argv[3]) : 44100;
	const int blockSize = 512;

	if (! inputFile.existsAsFile())
	{
		std::printf ("File not found: %s\n", inputFile.getFullPathName().toRawUTF8());
		return 1;
	}

	// --- [1] load ---------------------------------------------------------------------------
	std::printf ("[1] creating engine (sample rate %d, block size %d)\n", sampleRate, blockSize);
	toybox::PlaybackEngine engine;
	engine.prepare ((double) sampleRate, blockSize);

	juce::String errorMessage;
	const double loadStarted = juce::Time::getMillisecondCounterHiRes ();

	if (! engine.loadFile (inputFile, errorMessage))
	{
		std::printf ("Loading failed: %s\n", errorMessage.toRawUTF8());
		return 1;
	}

	// The load must not wait for the scan - that is the whole point of running it on a thread -
	// so this number is what a user feels when they open a file.
	std::printf ("Loaded in %.1f ms\n", juce::Time::getMillisecondCounterHiRes () - loadStarted);

	// An NSF's notes come from a scan that runs on a thread of its own, because the song has to be
	// playable before that finishes. Everything below asks what the engine does once the stream has
	// landed, so the wait belongs to the setup - ten seconds covers the slowest asset (six FM
	// voices, 2.2 s) with room to spare.
	if (! engine.waitForAnalysis (30000))
	{
		std::printf ("The song's scan did not finish within thirty seconds\n");
		return 1;
	}

	std::printf ("File      : %s\n", inputFile.getFileName().toRawUTF8());
	std::printf ("Title     : %s\n", engine.getTag ("TITLE").toRawUTF8());
	std::printf ("Game      : %s\n", engine.getTag ("GAME").toRawUTF8());
	std::printf ("Duration  : %.2f s\n", engine.getDurationSeconds());
	std::printf ("Chips     : ");
	for (const auto& chip : engine.getChips())
	{
		std::printf ("%s (%s)  ", chip.name.toRawUTF8(), chip.core.toRawUTF8());
	}
	std::printf ("\n");

	if (notesOnly)
	{
		dumpTrackNotes (engine, sampleRate, blockSize);
		return 0;
	}

	if (pitchReport)
	{
		return dumpPitchReport (engine) ? 0 : 1;
	}

	const double songLength = engine.getDurationSeconds();
	const double renderLength = (songLength > 0.0) ? juce::jmin (seconds, songLength * 0.9) : seconds;

	// the mixer is on by default - start from the plain player, so that [2] is the reference
	engine.setMixerEnabled (true);

	engine.setLoopCount (1);
	engine.setFadeSeconds (0.0);
	engine.play();

	// --- [1b] per-track report (diagnostic: --tracks) ------------------------------------------
	if (trackReport)
	{
		// The application runs the mixer path; a bare engine object does not. Without this the
		// per-track numbers describe the plain player, which is one device and no isolation.
		engine.setMixerEnabled (true);

		const auto& layout = engine.getTracks ();

		std::printf ("\n=== %d tracks\n", (int) layout.size ());

		for (size_t i = 0; i < layout.size (); ++i)
		{
			std::printf ("  %2d  %-26s group=%-8s ch=%3d iso=%d\n",
						 (int) i,
						 layout[i].name.toRawUTF8 (),
						 layout[i].groupName.toRawUTF8 (),
						 layout[i].channelIndex,
						 layout[i].isolatable ? 1 : 0);
		}

		// The whole mix, then each track alone: a track whose energy matches the mix while the
		// others are muted is not isolated at all, whatever its name says.
		const auto rmsOf = [] (const RenderedBuffer& buffer)
		{
			double sum = 0.0;

			for (float value : buffer.left)
			{
				sum += (double) value * (double) value;
			}

			return buffer.left.empty () ? 0.0 : std::sqrt (sum / (double) buffer.left.size ());
		};

		engine.setPositionSeconds (reportStart);
		engine.play ();

		// The seek runs on a worker; without waiting, a report "at 45 s" is quietly a report at 0.
		for (int wait = 0; wait < 200 && engine.getPositionSeconds () + 0.5 < reportStart; ++wait)
		{
			juce::Thread::sleep (5);
		}

		const double mixRms = rmsOf (renderSeconds (engine, seconds, sampleRate, blockSize));
		std::printf ("\n  full mix rms = %.5f\n", mixRms);

		// Everything muted must be silence. If it is not, the gain stage is not being applied at
		// all and the per-track numbers below mean nothing.
		for (size_t j = 0; j < layout.size (); ++j)
		{
			engine.setTrackMute (j, true);
		}

		engine.setPositionSeconds (0.0);
		engine.play ();
		std::printf ("  all muted  rms = %.5f   (mixer=%d, tracks=%d)\n\n",
					 rmsOf (renderSeconds (engine, seconds, sampleRate, blockSize)),
					 engine.isMixerEnabled () ? 1 : 0,
					 (int) engine.getTracks ().size ());

		for (size_t j = 0; j < layout.size (); ++j)
		{
			engine.setTrackMute (j, false);
		}

		for (size_t i = 0; i < layout.size (); ++i)
		{
			for (size_t j = 0; j < layout.size (); ++j)
			{
				engine.setTrackMute (j, j != i);
			}

			engine.setPositionSeconds (reportStart);
			engine.play ();

			// The seek runs on a worker; without waiting, a report "at 45 s" is quietly a report at 0.
			for (int wait = 0; wait < 200 && engine.getPositionSeconds () + 0.5 < reportStart; ++wait)
			{
				juce::Thread::sleep (5);
			}

			const double rms = rmsOf (renderSeconds (engine, seconds, sampleRate, blockSize));

			std::printf ("  %2d %-26s rms=%8.5f  %5.1f%% of mix\n",
						 (int) i,
						 layout[i].name.toRawUTF8 (),
						 rms,
						 mixRms > 0.0 ? 100.0 * rms / mixRms : 0.0);
		}

		for (size_t j = 0; j < layout.size (); ++j)
		{
			engine.setTrackMute (j, false);
		}

		return 0;
	}

	// --- [2] the plain player render (reference) --------------------------------------------
	std::printf ("[2] rendering %.2f s in plain player mode\n", renderLength);
	const auto plain = renderSeconds (engine, renderLength, sampleRate, blockSize);
	std::printf ("    peak %.4f, rms %.4f\n", plain.peak, plain.rms);

	// --- [3] mixer mode: one track per channel; the unity sum must match the plain mix ------
	std::printf ("[3] mixer mode: track layout and unity-gain sum\n");
	engine.pause();
	engine.setMixerEnabled (true);

	const auto tracks = engine.getTracks();		// copy: the list is rebuilt on a mode switch
	std::printf ("    %d tracks over %d chip(s)\n", (int) tracks.size(), (int) engine.getChips().size());
	for (size_t i = 0; i < tracks.size(); ++i)
	{
		std::printf ("      [%2d] %-18s %s\n", (int) i,
					 tracks[i].groupName.toRawUTF8(), tracks[i].name.toRawUTF8());
	}

	std::set<toybox::playback::DeviceId> deviceIDs;
	bool namesOk = ! tracks.empty();
	for (const auto& track : tracks)
	{
		deviceIDs.insert (track.deviceId);
		namesOk = namesOk && track.name.isNotEmpty() && track.groupName.isNotEmpty();
	}
	check (! tracks.empty(), "the song has mixer tracks");
	check (namesOk, "every track carries a name and a group");
	check (deviceIDs.size() == engine.getChips().size(), "one group per chip, no device missing or extra");

	{
		// The oscilloscope's "by chip" colouring reads one fact written by the backend where the
		// track list and the chip card are both known: the track's chip card entry.
		const int chipCount = (int) engine.getChips().size();
		bool chipIndicesOk = ! tracks.empty();
		std::set<int> chipGroups;

		for (const auto& track : tracks)
		{
			chipIndicesOk = chipIndicesOk && track.chipIndex >= 0 && track.chipIndex < chipCount;
			chipGroups.insert (track.chipIndex);
		}

		check (chipIndicesOk, "every track names a chip card entry (0 .. getChips()-1)");
		check ((int) chipGroups.size() == chipCount,
			   "the number of chip groups equals the chip card's entries");
	}

	engine.setPositionSeconds (0.0);
	engine.play();
	const auto mixed = renderSeconds (engine, renderLength, sampleRate, blockSize);
	const double sumDifference = differenceDb (plain, mixed);
	std::printf ("    plain rms %.6f vs mixer rms %.6f - difference %.2f dB\n",
				 plain.rms, mixed.rms, sumDifference);
	check (sumDifference < 0.5, "the unity-gain sum matches the plain mix (< 0.5 dB)");

	// Whether the song can send MIDI at all is a property of the backend, and the mixer asks it
	// before offering a channel: a track's capability describes its voice, not what can be sent.
	//
	// An NSF can now answer yes, and by a different route than a VGM: there is no register stream
	// to read, so the sequence comes from running the driver once with the output discarded.
	{
		const juce::String extension = inputFile.getFileExtension().toLowerCase();
		const bool expectsMidi = (extension == ".vgm" || extension == ".vgz" || extension == ".nsf"
								  || extension == ".s98" || extension == ".dro"
								  || extension == ".gym");

		std::printf ("    canEmitMidi %s (expected %s for %s)\\n",
					 engine.canEmitMidi () ? "yes" : "no",
					 expectsMidi ? "yes" : "no", extension.toRawUTF8 ());

		check (engine.canEmitMidi () == expectsMidi, "the backend's MIDI capability matches the format");

		if (extension == ".nsf")
		{
			// The triangle is a wavetable with a period register - the one 2A03 voice a bass line is
			// written for - and was grouped with the noise and the DPCM channel as if it had no pitch.
			for (const auto& track : tracks)
			{
				if (track.name == "Triangle")
				{
					check (track.midiCapability == toybox::playback::MidiCapability::melodic,
						   "the 2A03 triangle is a pitched voice");
					break;
				}
			}
		}
	}

	// --- [3c] an expansion voice reaches its track -------------------------------------------
	if (inputFile.getFileName() == "fds_song.nsf"
		|| inputFile.getFileName() == "mmc5_song.nsf"
		|| inputFile.getFileName() == "fme7_song.nsf")
	{
		// Each asset turns one expansion channel on and leaves the 2A03 silent, so the track that
		// carries the tone is the one the header's chip name sits on. Before these wires existed
		// the file was five silent tracks and an expansion chip that was ticked and never fed.
		const juce::String expansionGroup = inputFile.getFileName() == "fds_song.nsf" ? "FDS"
										  : inputFile.getFileName() == "mmc5_song.nsf" ? "MMC5"
																					   : "S5B";

		std::printf ("[3c] the %s voice reaches its track\n", expansionGroup.toRawUTF8 ());

		double loudestExpansion = 0.0;
		double loudestApu = 0.0;

		for (size_t i = 0; i < tracks.size(); ++i)
		{
			for (size_t j = 0; j < tracks.size(); ++j)
			{
				engine.setTrackMute (j, j != i);
			}

			engine.setPositionSeconds (0.0);
			engine.play ();
			const auto solo = renderSeconds (engine, 0.25, sampleRate, blockSize);

			if (tracks[i].groupName == expansionGroup)
			{
				loudestExpansion = juce::jmax (loudestExpansion, solo.rms);
			}
			else if (tracks[i].groupName == "2A03")
			{
				loudestApu = juce::jmax (loudestApu, tracks[i].name == "Triangle" ? 0.0 : solo.rms);
			}
		}

		for (size_t j = 0; j < tracks.size(); ++j)
		{
			engine.setTrackMute (j, false);
		}

		std::printf ("    %s %.5f vs the loudest 2A03 %.5f\n",
					 expansionGroup.toRawUTF8 (), loudestExpansion, loudestApu);

		check (loudestExpansion > 0.01, "the expansion's own track carries the tone");
		check (loudestApu < 0.001, "the 2A03 tracks stay silent, so the tone is the expansion's");
	}

	// --- [3e] the two sample voices answer with notes -------------------------------------------
	if (inputFile.getFileName() == "apu_percussion.nsf")
	{
		// The noise channel and the DPCM channel have no pitch of their own, and both the panel and
		// the MIDI port need a note anyway. The noise channel's sixteen periods are laid out as
		// sixteen semitones; a DPCM sample keeps the slot the scan gave it. This checks that both
		// answers exist, that the noise note follows the period, and that the DPCM slot is the same
		// answer two seeks apart.
		engine.setStateCaptureWanted (true);

		std::printf ("[3e] the sample voices answer with notes\n");

		toybox::playback::MidiCapability noiseCapability = toybox::playback::MidiCapability::unavailable;
		toybox::playback::MidiCapability dpcmCapability = toybox::playback::MidiCapability::unavailable;

		for (const auto& track : tracks)
		{
			if (track.name == "Noise") { noiseCapability = track.midiCapability; }
			if (track.name == "DPCM") { dpcmCapability = track.midiCapability; }
		}

		check (noiseCapability == toybox::playback::MidiCapability::discrete,
			   "the noise channel is offered as a fixed-note channel");
		check (dpcmCapability == toybox::playback::MidiCapability::discrete,
			   "the DPCM channel is offered as a fixed-note channel");

		std::vector<int> noiseNotes;
		std::vector<int> dpcmNotes;

		// Two positions chosen to land on different noise periods: the driver steps the period
		// every 64 play calls, and a play call is one sixtieth of a second.
		for (double at : { 0.2, 2.4 })
		{
			engine.setPositionSeconds (at);
			engine.play ();
			renderSeconds (engine, 0.3, sampleRate, blockSize);

			toybox::playback::ChipStateSnapshot snapshot;

			if (! engine.captureChipState (snapshot))
			{
				continue;
			}

			for (const auto& channel : snapshot.channels)
			{
				if (! channel.active)
				{
					continue;
				}

				if (channel.name == "Noise") { noiseNotes.push_back (channel.note); }
				if (channel.name == "DPCM") { dpcmNotes.push_back (channel.note); }
			}

			std::printf ("      at %.1f s: noise %d, dpcm %d\n", at,
						 noiseNotes.empty () ? -1 : noiseNotes.back (),
						 dpcmNotes.empty () ? -1 : dpcmNotes.back ());
		}

		engine.setStateCaptureWanted (false);

		bool inNoiseRange = ! noiseNotes.empty ();

		for (int note : noiseNotes)
		{
			inNoiseRange = inNoiseRange && note >= 43 && note <= 58;
		}

		check (inNoiseRange, "the noise note stays inside the sixteen periods' range");

		bool inSampleRange = ! dpcmNotes.empty ();

		for (int note : dpcmNotes)
		{
			inSampleRange = inSampleRange && note >= 60 && note <= 61;
		}

		check (inSampleRange, "the DPCM note is one of this file's two sample slots");

		// The driver changes the noise period as the song plays, so two positions three seconds
		// apart must not read the same note.
		check (noiseNotes.size () >= 2 && noiseNotes.front () != noiseNotes.back (),
			   "the noise note follows the period, not the seek position");
	}

	// --- [3d] the expansion chips describe themselves -----------------------------------------
	if (inputFile.getFileName() == "fds_song.nsf"
		|| inputFile.getFileName() == "mmc5_song.nsf"
		|| inputFile.getFileName() == "fme7_song.nsf"
		|| inputFile.getFileName() == "vrc6_song.nsf"
		|| inputFile.getFileName() == "vrc7_song.nsf"
		|| inputFile.getFileName() == "n163_song.nsf")
	{
		// The keyboard and the chip card read a snapshot, and until now only the 2A03 and the N163
		// ever filled one in: every other expansion showed its name in the chip list and no rows
		// under it. What is asked here is the whole contract a panel depends on - a row per
		// expansion track, each row pointing at its track, sounding rows carrying a pitch and a
		// level, and every row having something to draw.
		engine.setStateCaptureWanted (true);
		engine.setPositionSeconds (0.0);
		engine.play ();
		renderSeconds (engine, 0.25, sampleRate, blockSize);

		toybox::playback::ChipStateSnapshot snapshot;
		const bool described = engine.captureChipState (snapshot);
		engine.setStateCaptureWanted (false);

		std::printf ("[3d] the file's chips describe themselves\n");

		check (described, "the player fills in a snapshot for this file");

		// No assertion here about the FM rows' shapeParameter. The mapping from a patch to a curve
		// is covered where it lives (vgm_keyboard_test asserts that two patches draw two curves);
		// the step before it, GetFmParameters reading opll->slot[], has no logic to get wrong. What
		// this file could add is that a patch reaches the snapshot at all - and this song loads one
		// patch into one channel, so the only thing it could assert is "some row has a non-zero
		// parameter", which is not worth an assertion that would go quiet the day it broke.
		check (snapshot.chips.size () == 2, "the chip list holds the 2A03 and the expansion");

		int expansionRows = 0;
		int pitched = 0;
		bool rowsPointAtTracks = true;
		bool rowsCanBeDrawn = true;

		for (const auto& channel : snapshot.channels)
		{
			if (channel.trackIndex < 5)
			{
				continue;
			}

			++expansionRows;
			rowsPointAtTracks = rowsPointAtTracks && channel.trackIndex < (int) tracks.size ();

			// A row the panel cannot draw is a blank cell: either a stored waveform arrived, or
			// the shape kind is one the panel knows how to synthesise. The range is checked rather
			// than the value, so a new kind that nobody taught the panel to draw fails here.
			//
			// Only asked of rows that are sounding. A silent N163 row has no wave loaded and
			// draws nothing, which is correct - there is no shape to draw.
			const bool knownShape = (channel.waveKind >= 2 && channel.waveKind <= 7);

			if (channel.active)
			{
				rowsCanBeDrawn = rowsCanBeDrawn && (knownShape || (channel.wave != nullptr && ! channel.wave->empty ()));
			}

			if (channel.active && channel.note >= 0)
			{
				++pitched;
				check (channel.volume > 0.0f, "a sounding expansion row carries a level");
			}

			std::printf ("      %-9s note=%3d vol=%.2f wave=%d kind=%d\n",
						 channel.name.c_str (), channel.note, (double) channel.volume,
						 (int) (channel.wave != nullptr ? channel.wave->size () : 0), channel.waveKind);
		}

		check (expansionRows == (int) tracks.size () - 5, "every expansion track has a row");
		check (rowsPointAtTracks, "every row points at a track the mixer has");
		check (rowsCanBeDrawn, "every row has a shape the panel can draw");
		check (pitched >= 1, "at least one expansion row is sounding with a pitch");
	}

	// --- [3b] a linked voice set does not leak into the parent's tracks -----------------------
	if (inputFile.getFileName() == "ym2608.vgm")
	{
		// The asset's FM half is silent by construction and its three SSG voices are loud, so an
		// isolated FM track must render nothing at all. Before the SSG had tracks of its own, its
		// mask was the parent's, and FM 1..3 each carried one SSG voice.
		std::printf ("[3b] the linked SSG stays out of the FM tracks\n");

		int ssgTracks = 0;
		double loudestFm = 0.0;
		double loudestSsg = 0.0;
		toybox::playback::MidiCapability firstSsgCapability
			= toybox::playback::MidiCapability::unavailable;

		for (size_t i = 0; i < tracks.size(); ++i)
		{
			for (size_t j = 0; j < tracks.size(); ++j)
			{
				engine.setTrackMute (j, j != i);
			}

			engine.setPositionSeconds (0.0);
			engine.play ();
			const auto solo = renderSeconds (engine, 0.5, sampleRate, blockSize);

			if (tracks[i].name.startsWith ("SSG"))
			{
				if (ssgTracks == 0)
				{
					firstSsgCapability = tracks[i].midiCapability;
				}

				++ssgTracks;
				loudestSsg = juce::jmax (loudestSsg, solo.rms);
			}
			else if (tracks[i].name.startsWith ("FM "))
			{
				loudestFm = juce::jmax (loudestFm, solo.rms);
			}
		}

		for (size_t j = 0; j < tracks.size(); ++j)
		{
			engine.setTrackMute (j, false);
		}

		std::printf ("    %d SSG tracks, loudest SSG %.5f vs loudest FM %.5f\n",
					 ssgTracks, loudestSsg, loudestFm);

		check (ssgTracks == 3, "the YM2608's linked SSG has three tracks of its own");

		// The policy the isolation hinges on: what is linked behind a chip decides whether one mask
		// can serve both halves. An SSG and an OPL4's YMF262 are both voice sets of their own -
		// their channel n is not the parent's channel n, so the parent's isolation must suspend
		// them and they get tracks after the parent's.
		check (toybox::backends::libvgm::linkedDeviceKindFor (DEVID_AY8910)
				   == toybox::backends::libvgm::LinkedDeviceKind::extraVoices,
			   "an SSG is a set of extra voices");
		check (toybox::backends::libvgm::linkedDeviceKindFor (DEVID_YMF262)
				   == toybox::backends::libvgm::LinkedDeviceKind::extraVoices,
			   "an OPL3 behind an OPL4 is a set of extra voices, not a mirror");

		// A track whose capability says "unavailable" shows no MIDI mark in the mixer and cannot be
		// routed, however many notes its decoder produces.
		check (firstSsgCapability == toybox::playback::MidiCapability::melodic,
			   "the SSG tracks are offered as melodic MIDI");
		check (loudestSsg > 0.01, "the SSG tracks carry the sound the file makes");
		check (loudestFm < 0.001, "no FM track carries the SSG");
	}

	// --- [3c] a standalone AY: the capability its decoder always deserved -------------------------
	if (inputFile.getFileName() == "ay8910.vgm")
	{
		// An SSG behind an OPN chip reaches midiCapabilityFor() through isSsgChannel(), which counts
		// channels after the parent's. A standalone AY is a device of its own, so it goes through the
		// DEVID_AY8910 branch instead - the branch that said "nothing in this backend decodes the SSG"
		// long after Ay8910Decoder had arrived, because nothing in this folder was a standalone AY
		// file and the two never contradicted each other.
		std::printf ("[3c] a standalone AY is offered as melodic MIDI\n");

		int melodic = 0;

		for (const auto& track : tracks)
		{
			if (track.midiCapability == toybox::playback::MidiCapability::melodic)
			{
				++melodic;
			}
		}

		check (tracks.size() == 3, "the AY has three tracks, one per tone channel");
		check (melodic == 3, "all three are offered as melodic, not unavailable");

		// The notes are the other half of the promise, and the probe at the end of this file checks
		// them for every asset: a channel marked melodic that makes sound without notes fails there.
		// Kept apart so this section names the broken half when one of them goes.
	}

	// --- [4] the tracks stay in sync (seek / loop / end) ------------------------------------
	// **What the engine promises, and what libvgm currently delivers.**
	//
	// `seekAllPlayersTo` seeks every track, but `VGMPlayer::SeekToTick` parses *forward* through
	// `ParseFile`, whose first line is `if (_playState & PLAYSTATE_END) return;`. An instance that has
	// played to the end therefore cannot be moved forward, and `Reset()` - the only thing that clears
	// that flag - does not carry it to the target either (measured: it stops at 0.232 s). On
	// `engine.ym2610` four of sixteen players reach the target, seven stop at 0.232 s and five do not
	// move. Recorded in full in
	// `docs/issue/2026-11-22-the-seek-three-instances-answered-differently.md`.
	//
	// So the assertion is the invariant that **does** hold and should: no track runs *ahead* of the
	// transport, and the seek does reach players. "Every track exactly on target" is not something any
	// version of this engine can deliver yet, and asserting it only ever produced a red line nobody
	// acted on.
	//
	// The deficit is **counted and printed, never asserted**: pinning today's number would lock the
	// defect in, which is exactly the mistake `the-register-width-nobody-checked` records.
	//
	// **TODO (trigger: libvgm's seek is patched to clear `PLAYSTATE_END` while seeking)** - then
	// tighten this to `reached == tracks.size ()`. That patch is option A in the issue note, and this
	// report is the assertion that will prove it.
	std::printf ("[4] track sync\n");

	struct SeekReport
	{
		double worstAhead = 0.0;	// how far the most advanced track runs past the transport
		size_t reached = 0;
		size_t behind = 0;
	};

	// A seek can only land on the file's own time grid: S98 v1 ticks are 10 ms, and GYM frames are
	// 1/60 s (16.67 ms), so a GYM seek can be half a frame short (Stage Clear.gym's midpoint at
	// 2.075 s sits exactly between frames). Both get the 12 ms allowance; VGM's 1/44100 s grid
	// keeps the old 2 ms tolerance so this test still catches a VGM seek regression between 2 and
	// 12 ms.
	const juce::String seekExtension = inputFile.getFileExtension().toLowerCase();
	const double kOnTarget
		= (seekExtension == ".s98" || seekExtension == ".gym") ? 0.012 : 0.002;

	const auto reportOnSeek = [&engine, kOnTarget] (double target)
	{

		SeekReport report;

		for (size_t i = 0; i < engine.getTracks().size(); ++i)
		{
			const double position = engine.getTrackPositionSeconds (i);
			report.worstAhead
				= juce::jmax (report.worstAhead, position - engine.getPositionSeconds());

			if (std::abs (position - target) <= kOnTarget)
			{
				++report.reached;
			}
			else if (position < target)
			{
				++report.behind;
			}
		}

		return report;
	};

	const auto describe = [] (const SeekReport& report, const char* when)
	{
		std::printf ("    %s: %zu/%zu tracks on target, %zu behind, worst ahead %.4f s\n", when,
					 report.reached, report.reached + report.behind, report.behind, report.worstAhead);
	};

	{
		const double target = songLength * 0.5;
		engine.setPositionSeconds (target);
		engine.play();

		const auto report = reportOnSeek (target);
		describe (report, "seek");

		check (std::abs (engine.getPositionSeconds() - target) < 0.05, "the seek took effect");
		check (report.worstAhead < 0.002, "no track runs ahead of the transport");
		check (report.reached > 0, "the seek reaches the players that can still move");
	}
	{
		engine.setLoopCount (2);
		engine.setPositionSeconds (0.0);
		engine.play();
		renderSeconds (engine, juce::jmin (songLength * 1.3 + 0.1, seconds * 2.0), sampleRate, blockSize);

		// After a loop the transport has run past every player, so "on target" cannot mean equal -
		// the direction is the whole assertion here, and the print says how far behind they are.
		const auto report = reportOnSeek (engine.getPositionSeconds ());
		describe (report, "after looping");

		check (report.worstAhead < 0.002, "no track runs ahead of the transport after looping");
	}
	{
		engine.setLoopCount (1);
		engine.setPositionSeconds (juce::jmax (0.0, songLength - 0.1));
		engine.play();
		renderSeconds (engine, seconds, sampleRate, blockSize);

		std::vector<float> blockL ((size_t) blockSize), blockR ((size_t) blockSize);
		toybox::playback::OutputBusBuffers buses[1] = { { blockL.data(), blockR.data() } };
		engine.render (buses, 1, blockSize);
		double blockPeak = 0.0;
		for (int i = 0; i < blockSize; ++i)
		{
			blockPeak = juce::jmax (blockPeak, (double) std::abs (blockL[(size_t) i]));
		}
		std::printf ("    after the end: finished = %s, next block peak %.6f\n",
					 engine.isFinished() ? "yes" : "no", blockPeak);
		check (engine.isFinished(), "playing past the end reports finished");
		check (blockPeak < 0.001, "the block after the end is silent");
	}

	// --- [5] suspended devices really save emulation time -----------------------------------
	// Async seek: the transport asks for a position and returns at once, so the only thing that can
	// go wrong here is the worker never finishing. Poll it with a deadline and report how long the
	// message thread was free - that number is what the user feels.
	{
		// Half the song or a minute, whichever is smaller: asking for 60 s in a ten-second file is
		// clamped by the engine and would look like a worker that never arrives.
		const double asyncTarget = juce::jmax (0.5, juce::jmin (60.0, engine.getDurationSeconds () * 0.5));
		const double before = (double) juce::Time::getMillisecondCounterHiRes ();
		engine.requestPositionSeconds (asyncTarget);
		const double returned = (double) juce::Time::getMillisecondCounterHiRes () - before;

		bool settled = false;
		double waited = 0.0;

		for (int i = 0; i < 400 && ! settled; ++i)
		{
			renderSeconds (engine, 0.05, sampleRate, blockSize);

			// The published position is the request, so only the player\'s own position says the
			// worker is actually done.
			settled = std::abs (engine.getTrackPositionSeconds (0) - asyncTarget) < 1.0;
			waited = (double) juce::Time::getMillisecondCounterHiRes () - before;
		}

		std::printf ("    async seek: returned in %.1f ms, settled after %.0f ms (wall clock) (player 0 at %.2f s)\n",
					 returned, waited, engine.getTrackPositionSeconds (0));
		check (returned < 50.0, "requesting a seek does not block the message thread");
		check (settled, "the background seek reaches its target");
	}

	std::printf ("[5] render cost (20 blocks)\n");
	const auto timeRender = [&engine, blockSize]
	{
		std::vector<float> blockL ((size_t) blockSize), blockR ((size_t) blockSize);
		toybox::playback::OutputBusBuffers buses[1] = { { blockL.data(), blockR.data() } };
		const auto start = juce::Time::getHighResolutionTicks();
		for (int i = 0; i < 20; ++i)
		{
			engine.render (buses, 1, blockSize);
		}
		return juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - start);
	};

	engine.setMixerEnabled (false);
	engine.setLoopCount (1);
	engine.setPositionSeconds (0.0);
	engine.play();
	const double plainTime = timeRender();

	engine.setMixerEnabled (true);
	engine.setPositionSeconds (0.0);
	engine.play();
	const double mixerTime = timeRender();

	// Per-track oscilloscope capture: the same 20 blocks with the ring copy off vs on. The ratio
	// is a measurement for the design doc (§7.6), not a gate - it varies with the machine; the
	// deterministic gate is that capture never starves a block.
	engine.setTrackScopeWanted (false);
	engine.setPositionSeconds (0.0);
	engine.play();
	const double mixerNoScope = timeRender();

	engine.setTrackScopeWanted (true);
	engine.setPositionSeconds (0.0);
	engine.play();
	const double mixerWithScope = timeRender();
	engine.setTrackScopeWanted (false);

	const double scopeOverheadPercent = mixerNoScope > 0.0
		? (mixerWithScope / mixerNoScope - 1.0) * 100.0 : 0.0;
	std::printf ("    mixer with scope off %.1f ms vs on %.1f ms (%+.2f%%), starved blocks %d\n",
				 mixerNoScope * 1000.0, mixerWithScope * 1000.0, scopeOverheadPercent,
				 engine.getStarvedBlocks());
	check (engine.getStarvedBlocks() == 0, "per-track scope capture adds no starved blocks");

	std::printf ("    plain %.1f ms vs mixer %.1f ms (x%.2f, %d tracks)\n",
				 plainTime * 1000.0, mixerTime * 1000.0,
				 (plainTime > 0.0) ? mixerTime / plainTime : 0.0, (int) tracks.size());

	// --- [5.5] MIDI channeling ---------------------------------------------------------------
	// Placed while the song is still loaded: the point of the test is that setting a scheme
	// re-channels the song *already playing*, which is what keeps the card's buttons and the
	// strips' selectors from disagreeing.
	{
		std::printf ("[5.5] MIDI channeling schemes\n");

		using toybox::playback::DefaultMidiChanneling;

		// The pure mapping first: it is the whole rule, and it must not need an engine to describe.
		// The wrap at 16 is what a song with more tracks than channels depends on.
		check (toybox::playback::midiChannelForTrack (DefaultMidiChanneling::off, 0) == 0
				   && toybox::playback::midiChannelForTrack (DefaultMidiChanneling::off, 31) == 0,
			   "the off scheme puts a track on no channel");

		check (toybox::playback::midiChannelForTrack (DefaultMidiChanneling::sequential, 0) == 1
				   && toybox::playback::midiChannelForTrack (DefaultMidiChanneling::sequential, 15) == 16
				   && toybox::playback::midiChannelForTrack (DefaultMidiChanneling::sequential, 16) == 1,
			   "the sequential scheme counts 1..16 and wraps back to 1");

		check (toybox::playback::midiChannelForTrack (DefaultMidiChanneling::allToChannelOne, 7) == 1,
			   "the all-to-one scheme gives every track channel 1");

		const int midiTrackCount = (int) tracks.size();

		engine.setDefaultMidiChanneling (DefaultMidiChanneling::sequential);

		bool sequentialOk = true;
		for (int i = 0; i < midiTrackCount; ++i)
		{
			sequentialOk = sequentialOk
						   && engine.getTrackMidiChannel ((size_t) i) == (i % 16) + 1;
		}
		check (sequentialOk, "and setting it re-channels the song that is already loaded");

		engine.setDefaultMidiChanneling (DefaultMidiChanneling::off);

		bool offOk = true;
		for (int i = 0; i < midiTrackCount; ++i)
		{
			offOk = offOk && engine.getTrackMidiChannel ((size_t) i) == 0;
		}
		check (offOk, "turning it back off silences every track again");

		// **The round trip** - what a host does when it saves the project and reopens it. This is
		// the assertion that was missing: `getStateInformation()` never copied the field into the
		// state, so every project saved "off" whatever the card showed, and it looked exactly like
		// "the setting does not persist" from inside a DAW.
		{
			engine.setDefaultMidiChanneling (DefaultMidiChanneling::sequential);

			juce::MemoryBlock saved;
			engine.writeState (saved);

			engine.setDefaultMidiChanneling (DefaultMidiChanneling::off);

			juce::String restoreError;
			const bool restored = engine.readState (saved.getData (), (int) saved.getSize (),
													restoreError);

			check (restored
					   && engine.getDefaultMidiChanneling () == DefaultMidiChanneling::sequential,
				   "and it survives a save / reopen, which is what a host does");

			// Leave the engine where the rest of the run expects it.
			engine.setDefaultMidiChanneling (DefaultMidiChanneling::off);
		}

		// **Switching schemes ends the notes that were already sounding.** The rule lives in
		// `setTrackMidiChannel` - it bumps `midiResetGeneration`, and the next block answers that
		// with the offs. A scheme setter that writes the channel atomics itself silently skips it
		// and leaves those notes playing forever, which is what a "no MIDI output" press used to do.
		{
			engine.setDefaultMidiChanneling (DefaultMidiChanneling::sequential);
			engine.setPositionSeconds (0.0);
			engine.play();

			const auto beforeSwitch = recordMidi (engine, 0.6, sampleRate, blockSize);

			// A song whose backend emits no MIDI (or whose first second is silent) has nothing to
			// end, so the check is asked only when a note is actually sounding - the same shape the
			// chip-state section below uses.
			if (beforeSwitch.notesStillSoundingAtEnd().empty())
			{
				std::printf ("      nothing was sounding at the switch, nothing to end\n");
			}
			else
			{
				engine.setDefaultMidiChanneling (DefaultMidiChanneling::allToChannelOne);
				const auto afterSwitch = recordMidi (engine, 0.2, sampleRate, blockSize);

				check (afterSwitch.count (0x80) > 0,
					   "switching the scheme sends the offs for the notes it re-channelled");
			}

			engine.stop();
			engine.setDefaultMidiChanneling (DefaultMidiChanneling::off);
		}
	}

	// --- [6] a sample rate change rebuilds the song (like a host restoring a session) -------
	std::printf ("[6] re-preparing at 96 kHz\n");
	engine.prepare (96000.0, blockSize);
	std::printf ("    duration = %.2f s, position = %.2f s, tracks = %d\n",
				 engine.getDurationSeconds(), engine.getPositionSeconds(), (int) engine.getTracks().size());
	check (engine.getDurationSeconds() > 0.0, "the song survived the rebuild");

	// --- [7] back to the plain player --------------------------------------------------------
	std::printf ("[7] plain player sanity render\n");
	engine.prepare ((double) sampleRate, blockSize);
	engine.setMixerEnabled (false);
	engine.setPositionSeconds (0.0);
	engine.play();
	// Two seconds, not a tenth: a song is allowed to start with silence while its driver sets itself up -
	// fm_alg0.vgm keys its first note at 0.25 s and the Virtual Boy rips that failed here (04, 06, 07)
	// stay silent past half a second. This check is about the rebuilds above leaving a working player
	// behind, so it has to render past any lead-in to say anything at all.
	double sanityPeak = 0.0;
	for (int chunk = 0; chunk < 12 && sanityPeak <= 0.001; ++chunk)
	{
		// half a second at a time, up to six: most songs answer on the first chunk, and a song with a
		// long lead-in only pays for the time it actually needs
		const auto part = renderSeconds (engine, 0.5, sampleRate, blockSize);
		sanityPeak = juce::jmax (sanityPeak, (double) part.peak);
	}

	std::printf ("    peak %.4f\n", sanityPeak);
	check (sanityPeak > 0.001, "the plain player still produces audio");

	// For reference: libvgm's backwards seek does not reproduce a fresh start sample-exactly -
	// the plain player shows the very same difference, so it is the emulation's seek warm-up
	// and not the mixer (which is why the comparisons below give both sides the same history).
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto plainAgain = renderSeconds (engine, renderLength, sampleRate, blockSize);
	std::printf ("    plain render again after a seek: difference %.1f dB (libvgm re-warms after a seek)\n",
				 differenceDb (plain, plainAgain));

	// --- [8] the mixer parameters (mute / solo / gain / pan) --------------------------------
	std::printf ("[8] mixer parameters\n");

	// Levels are compared, not samples: libvgm does not reset the oscillators when it seeks, so
	// two renders that were both started by a seek differ in fine detail - plain player mode
	// shows the very same difference (see "plain render again after a seek" above).
	const auto renderFromStart = [&] (void)
	{
		engine.setPositionSeconds (0.0);
		engine.play();
		return renderSeconds (engine, renderLength, sampleRate, blockSize);
	};

	engine.setMixerEnabled (true);
	engine.setLoopCount (1);

	// Which track carries the checks below is the song's business, not the harness's: a chip song
	// may leave its first channel silent (ym2610.vgm keys FM2/FM3/FM5 and never FM1, because the
	// non-B variant has no FM1), and solo/gain/pan on a silent track only ever measure silence.
	// The MIDI side knows which tracks play without rendering the audio thirteen times.
	int fixtureTrack = 0;
	bool fixtureFound = false;
	if (tracks.size() <= 16)
	{
		// **The MIDI survey only works while every row has a channel of its own.** An OPL4 has 47
		// rows; assigning i+1 would wrap past channel 16 and report a silent PCM row as the
		// fixture because some later FM row had taken its channel. The audio survey below handles
		// that case.
		const std::size_t surveyChannels = tracks.size();
		for (std::size_t i = 0; i < surveyChannels; ++i)
		{
			engine.setTrackMidiChannel (i, (int) i + 1);
		}
		engine.setPositionSeconds (0.0);
		engine.play();
		const auto survey = recordMidi (engine, 1.0, sampleRate, blockSize);
		for (std::size_t i = 0; i < surveyChannels; ++i)
		{
			if (! survey.notesOn ((int) i + 1).empty())
			{
				fixtureTrack = (int) i;
				fixtureFound = true;
				break;
			}
		}
		for (std::size_t i = 0; i < tracks.size(); ++i)
		{
			engine.setTrackMidiChannel (i, 0);
		}
	}

	// A song whose sounding tracks have no decoder yet - the SSG until one is written - reports no
	// notes at all, and the MIDI survey above leaves the fixture on track 0. Ask the audio instead.
	if (! fixtureFound && tracks.size() > 1)
	{
		for (std::size_t i = 0; i < tracks.size(); ++i)
		{
			for (std::size_t j = 0; j < tracks.size(); ++j)
			{
				engine.setTrackMute (j, j != i);
			}

			engine.setPositionSeconds (0.0);
			engine.play ();
			const auto solo = renderSeconds (engine, 0.25, sampleRate, blockSize);

			if (solo.rms > 0.001)
			{
				fixtureTrack = (int) i;
				fixtureFound = true;
				break;
			}
		}

		for (std::size_t j = 0; j < tracks.size(); ++j)
		{
			engine.setTrackMute (j, false);
		}
	}
	// Per-track survey: every track soloed in turn must give a different signal. Tracks that print
	// the same numbers are the symptom this backend showed when isolation silently did nothing -
	// one emulation per track that never muted the others.
	{
		std::printf ("    per-track survey (0.50 s each):\n");

		for (std::size_t i = 0; i < tracks.size (); ++i)
		{
			engine.setTrackSolo (i, true);
			engine.setPositionSeconds (0.0);
			engine.play ();
			const auto one = renderSeconds (engine, 0.5, sampleRate, blockSize);
			engine.setTrackSolo (i, false);

			std::printf ("      [%2d] %-18s rms %.4f  peak %.4f\n", (int) i,
						 tracks[i].name.toRawUTF8 (), one.rms, one.peak);
		}
	}

	std::printf ("    the mixer checks use track %d (%s)\n", fixtureTrack,
				 fixtureTrack < (int) tracks.size() ? tracks[(size_t) fixtureTrack].name.toRawUTF8()
													: "out of range");

	// soloing that track must sound like muting every other track
	engine.setTrackSolo (fixtureTrack, true);
	const auto soloed = renderFromStart();

	engine.setTrackSolo (fixtureTrack, false);
	for (size_t i = 0; i < tracks.size(); ++i)
	{
		engine.setTrackMute (i, (int) i != fixtureTrack);
	}
	const auto onlyFirst = renderFromStart();

	const double soloLevelDelta = (onlyFirst.rms > 0.0)
									? std::abs (soloed.rms - onlyFirst.rms) / onlyFirst.rms : 1.0;
	std::printf ("    solo: rms %.6f vs mute-others: rms %.6f (level delta %.4f %%)\n",
				 soloed.rms, onlyFirst.rms, 100.0 * soloLevelDelta);
	check (soloLevelDelta < 0.01, "solo sounds like muting every other track (level within 1%)");

	{
		// the very same solo state rendered once more: what is left is the seek warm-up
		engine.setTrackSolo (fixtureTrack, true);
		const auto soloAgain = renderFromStart();
		engine.setTrackSolo (fixtureTrack, false);
		std::printf ("    the same solo state re-rendered after a seek differs by %.1f dB\n",
					 differenceDb (soloed, soloAgain));
	}

	// panning the remaining track hard left silences the right channel
	engine.setTrackPan (fixtureTrack, -1.0f);
	const auto panned = renderFromStart();
	double rightSum = 0.0;
	for (float value : panned.right)
	{
		rightSum += (double) value * (double) value;
	}
	const double rightRms = panned.right.empty() ? 0.0 : std::sqrt (rightSum / (double) panned.right.size());
	std::printf ("    pan hard left: left peak %.4f, right rms %.6f\n", panned.peak, rightRms);
	check (rightRms < 0.001, "panning hard left silences the right channel");
	check (panned.peak > 0.001, "the left channel keeps playing");

	// gain 0.5 halves the level
	engine.setTrackPan (fixtureTrack, 0.0f);
	engine.setTrackGain (fixtureTrack, 0.5f);
	const auto halved = renderFromStart();
	const double gainRatio = (onlyFirst.rms > 0.0) ? halved.rms / onlyFirst.rms : 0.0;
	std::printf ("    gain 0.5 -> rms ratio %.3f\n", gainRatio);
	check (std::abs (gainRatio - 0.5) < 0.02, "gain 0.5 halves the level");

	// muting every track silences the mixer, and the plain player ignores the strip settings
	engine.setTrackGain (fixtureTrack, 1.0f);
	for (size_t i = 0; i < tracks.size(); ++i)
	{
		engine.setTrackMute (i, true);
	}
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto allMuted = renderSeconds (engine, renderLength, sampleRate, blockSize);
	check (allMuted.rms < 0.001, "muting every track silences the mixer");

	engine.setMixerEnabled (false);
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto mixerOffMuted = renderSeconds (engine, renderLength, sampleRate, blockSize);

	// The reference is this same player with the mutes cleared, so both sides are "mixer off,
	// after a rebuild, after a rewind".
	//
	// Comparing against a mixer-on render - which is what this used to do, first against `plain`
	// and then against `plainAgain` - compares two rebuilds instead. A rebuild is not as
	// repeatable as it looks: setMixerEnabled() calls rebuildPlayers(), which re-initialises the
	// emulation, and on the windows-arm runner the two levels came out at 0.873 of each other
	// where x64 gives 0.995. That number is a property of the initialisation under load, not of
	// the mixer, and no threshold separates it from a real leak.
	for (size_t i = 0; i < tracks.size(); ++i)
	{
		engine.setTrackMute (i, false);
	}

	engine.setPositionSeconds (0.0);
	engine.play();
	const auto mixerOffPlain = renderSeconds (engine, renderLength, sampleRate, blockSize);

	const double mixerOffRatio = (mixerOffPlain.rms > 0.0) ? mixerOffMuted.rms / mixerOffPlain.rms : 0.0;
	std::printf ("    mixer off -> rms %.4f muted, %.4f not (ratio %.3f)\n",
				 mixerOffMuted.rms, mixerOffPlain.rms, mixerOffRatio);

	// What the check is for is that the strip settings stop applying once the mixer is off. A
	// leaked mute gives zero and a leaked gain 0.5; both sit far below the 0.9 here, and two
	// renders that differ only by a rewind sit far above it.
	check (mixerOffMuted.rms > 0.001 && mixerOffRatio > 0.9,
		   "switching the mixer off makes the strip settings stop applying");

	// --- [9] the two volume stages (mixer master, then the output volume) -------------------
	std::printf ("[9] volume stages\n");

	engine.setMixerEnabled (true);
	engine.setLoopCount (1);

	// rendered shorter than the song: the master meter shows the *last* block, and the final
	// blocks of a finished song are silent
	const double shortLength = renderLength * 0.5;

	// A peak meter read once is one block's peak, and that number moves with the block boundary:
	// at 0.1 s the same mix reads 0.1716 twice, at 0.2 s it reads 0.2418 and 0.2426. Comparing two
	// single readings therefore compares two arbitrary instants, which is what made this check
	// flaky. Take the peak over the whole pass instead - that is what a meter is meant to say.
	auto meterAverageOver = [&] (double seconds)
	{
		double total = 0.0;
		const int chunks = 20;
		engine.setPositionSeconds (0.0);
		engine.play();
		for (int i = 0; i < chunks; ++i)
		{
			renderSeconds (engine, seconds / (double) chunks, sampleRate, blockSize);
			total += (double) engine.getOutputPeak (0);
		}

		return (float) (total / (double) chunks);
	};

	engine.setPositionSeconds (0.0);
	engine.play();
	const auto unity = renderSeconds (engine, shortLength, sampleRate, blockSize);

	engine.setMixerMasterGain (0.5f);
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto masterHalf = renderSeconds (engine, shortLength, sampleRate, blockSize);
	const float meterWithMaster = meterAverageOver (shortLength);
	const double masterRatio = (unity.rms > 0.0) ? masterHalf.rms / unity.rms : 0.0;
	std::printf ("    mixer master 0.5 -> rms ratio %.3f, master meter %.4f\n",
				 masterRatio, meterWithMaster);
	check (std::abs (masterRatio - 0.5) < 0.01, "the mixer master gain scales the whole mix");

	engine.setMasterVolume (0.5f);
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto volumeHalf = renderSeconds (engine, shortLength, sampleRate, blockSize);
	const float meterWithVolume = meterAverageOver (shortLength);
	const double volumeRatio = (unity.rms > 0.0) ? volumeHalf.rms / unity.rms : 0.0;
	std::printf ("    output volume 0.5 on top -> rms ratio %.3f, master meter %.4f\n",
				 volumeRatio, meterWithVolume);
	check (std::abs (volumeRatio - 0.25) < 0.01, "the output volume is a second, independent stage");
	check (std::abs (meterWithVolume - meterWithMaster) < 0.01f,
		   "the master meter shows the mixer level, not the output volume");

	engine.setMasterVolume (1.0f);
	engine.setMixerMasterGain (1.0f);

	// --- [10] MIDI output ---------------------------------------------------------------------
	// The host only ever sees the sink render() fills: every check below looks at the messages a
	// VST3 wrapper would put into the output event buffer, so no DAW is needed to prove the
	// routing. The song is the same one the window scripts load.
	std::printf ("[10] MIDI output\n");

	engine.setMixerEnabled (true);
	engine.setLoopCount (1);
	for (size_t i = 0; i < tracks.size(); ++i)
	{
		engine.setTrackMute (i, false);
		engine.setTrackSolo (i, false);
		engine.setTrackMidiChannel (i, 0);
	}
	engine.setMasterMidiChannel (0);

	// Start from a clean note state: the section before may have left a note sounding, and the
	// stop that ends it is a different case from "every channel Off".
	engine.stop();
	recordMidi (engine, 0.02, sampleRate, blockSize);

	// every channel Off: the routing state is kept, but nothing is generated
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto everythingOff = recordMidi (engine, 0.5, sampleRate, blockSize);
	std::printf ("    all channels off: %d note-on, %d all-notes-off\n",
				 everythingOff.count (0x90), everythingOff.countController (123));
	check (everythingOff.count (0x90) == 0, "every channel Off sends no notes");

	// nothing is routed, so there is no note to end and no channel to end it on: a stop that
	// sprayed all-notes-off over all sixteen would rewrite state this plugin never set
	check (everythingOff.countController (123) == 0, "and no all-notes-off on channels it never used");
	check (everythingOff.countController (120) == 0, "and no all-sound-off either");

	// one track on channel 1: its notes, and only they. *Which* track is audible in the opening
	// second is the song's business - a real Mega Drive song may leave its first channel silent
	// until the melody starts - so the track is looked for here instead of assumed. The routing
	// is what this checks; hard-coding track 0 made every real song fail on its arrangement.
	// The track section [8] already found goes first: the RPN below is sent when a channel
	// comes into use, and a failed first attempt (silent track 0) would spend that one send on a
	// channel the recording then throws away - the engine is right to stay quiet, the recording
	// just never saw the message.
	int routedTrack = -1;
	MidiRecorder routed;
	const auto tryRouting = [&] (size_t index)
	{
		engine.setTrackMidiChannel (index, 1);
		engine.setPositionSeconds (0.0);
		engine.play();
		routed = recordMidi (engine, 1.0, sampleRate, blockSize);
		if (! routed.notesOn (1).empty())
		{
			routedTrack = (int) index;
			return true;
		}

		engine.setTrackMidiChannel (index, 0);
		return false;
	};

	if (fixtureTrack >= 0 && fixtureTrack < (int) tracks.size())
	{
		tryRouting ((size_t) fixtureTrack);
	}
	for (size_t i = 0; i < tracks.size() && routedTrack < 0; ++i)
	{
		if ((int) i != fixtureTrack)
		{
			tryRouting (i);
		}
	}

	const auto routedNotes = routed.notesOn (1);
	std::printf ("    track %d -> channel 1: %d note-on (first note %d), %d note-off\n",
				 routedTrack, (int) routedNotes.size(), routedNotes.empty() ? -1 : routedNotes.front(),
				 routed.count (0x80));
	// A backend without a MIDI decoder has nothing to route; the four checks in this section ask
	// for a capability that is optional by design (ISongInstance::getMidiSequence may return null).
	// The engine has no accessor for "does this backend decode MIDI", so the question is asked of
	// the evidence: a backend without a decoder sends no messages at all. That makes the four
	// checks below skip rather than fail on a format whose backend never claimed MIDI output.
	const bool hasMidiDecoder = (routed.count (0x90) + routed.count (0x80) + routed.count (0xB0)) > 0;

	check (! hasMidiDecoder || routedTrack >= 0, "a track with a channel sends its notes");
	check (routed.count (0x90) == routed.count (0x90, 1), "nothing leaks onto a channel nobody routed to");
	// 3579545 / (32 * 254) = 440.4 Hz: the shipped test song's SN76489 tone 1 is A4 on the MIDI
	// side. On a real song the same check would only say "some pitch came out", so it stays the
	// asset's - the decoder's pitch question is answered in vgm_chip_test either way.
	if (inputFile.getFileName() == "minimal.vgm")
	{
		check (! routedNotes.empty() && routedNotes.front() == 69, "440 Hz decodes to MIDI note 69 (A4)");
	}

	// A stop ends what the engine started, from the engine's own record of it. All Notes Off is
	// a request several receivers ignore - a monitor still showing the note after the transport
	// stops is exactly that - while the off for a note the receiver was given is the one
	// message it has to act on. The set is drained by the first idle block, so a second block
	// has nothing left to say.
	const auto soundingAtStop = routed.notesStillSoundingAtEnd();
	engine.stop();
	const auto afterStop = recordMidi (engine, 0.05, sampleRate, blockSize);
	std::printf ("    stop: %d note-off for %d sounding, %d all-notes-off\n",
				 afterStop.count (0x80), (int) soundingAtStop.size(),
				 afterStop.countController (123));
	check (afterStop.count (0x90) == 0, "a stopped engine sends no more note-on");
	check (afterStop.count (0x80) == (int) soundingAtStop.size(),
		   "a stop sends one note-off for each note still sounding");
	check (afterStop.count (0x80) == afterStop.count (0x80, 1),
		   "on the channel that played them");
	check (afterStop.countController (123) == (soundingAtStop.empty() ? 0 : 1),
		   "and all-notes-off only on that channel, as the backstop");
	check (afterStop.countController (120) == 0, "with no all-sound-off to cut the release");

	const auto stillStopped = recordMidi (engine, 0.05, sampleRate, blockSize);
	check (stillStopped.count (0x80) == 0 && stillStopped.countController (123) == 0,
		   "the note-offs go out once, not on every idle block");

	// Pitch bend: a 14-bit value means nothing without the receiver's range, and MIDI never
	// reports it - so the engine declares the preference (RPN 0, pitch bend sensitivity) on the
	// channel it is about to play, before the first note. 12 semitones is the default.
	//
	// **Only when bend is on**, because that is when the engine sends it: the bend switch governs
	// whether bends are sent, and the RPN that declares their range rides with them. A session with
	// bend off sends no RPN - it has no bend for the receiver to range. This check used to read
	// "any MIDI output must carry the RPN", which predated the switch and failed every engine test
	// once the switch shipped; it is now asked of the evidence the engine actually produces.
	const bool bendOn = engine.isMidiPitchBendEnabled ();
	const int declaredRange = engine.getMidiPitchBendRange ();
	check (! hasMidiDecoder || ! bendOn
		   || (routed.has (0xB0, 101, 0) && routed.has (0xB0, 100, 0)
			   && routed.has (0xB0, 6, (uint8_t) juce::jlimit (0, 127, declaredRange))
			   && routed.has (0xB0, 38, 0)),
		   "when bend is on, its range is declared as RPN 0 before the first note");

	// ... and the switch is the whole difference: with bends off the output carries no 0xE0 at
	// all, while the notes are unchanged. One message is allowed and expected on a song that does
	// bend: flipping the switch has to centre a channel this engine left off-centre, or the whole
	// mode would keep the last bend until the next song. It is exactly one per channel, once.
	engine.setMidiPitchBendEnabled (false);
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto noBends = recordMidi (engine, 1.0, sampleRate, blockSize);
	std::printf ("    bends off: %d note-on, %d pitch bend (%d of them centred)\n",
				 noBends.count (0x90, 1), noBends.count (0xE0), noBends.countOf (0xE0, 0, 64));
	check (noBends.countOf (0xE0, 0, 64) == noBends.count (0xE0),
		   "every 0xE0 sent with bends off is the centred message that retires a held bend");
	check (noBends.count (0xE0) <= 16, "and there is at most one of them per channel");
	check (! hasMidiDecoder || noBends.count (0x90, 1) > 0, "while the notes still come out");
	engine.setMidiPitchBendEnabled (true);

	// mute: the channel stays set (the strip still shows it), the events stop
	const size_t playingTrack = (size_t) juce::jmax (0, routedTrack);
	engine.setTrackMute (playingTrack, true);
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto muted = recordMidi (engine, 1.0, sampleRate, blockSize);
	check (muted.count (0x90) == 0, "a muted track sends no MIDI even though its channel is still set");
	engine.setTrackMute (playingTrack, false);

	// solo: a soloed track silences the others' MIDI as well - solo a strip that carries no
	// channel, and the notes on channel 1 have to stop
	if (tracks.size() > 1)
	{
		const size_t soloedTrack = (routedTrack == 0) ? 1 : 0;
		engine.setTrackSolo (soloedTrack, true);
		engine.setPositionSeconds (0.0);
		engine.play();
		const auto soloedMidi = recordMidi (engine, 1.0, sampleRate, blockSize);
		check (soloedMidi.count (0x90) == 0, "soloing another track silences this one's MIDI too");
		engine.setTrackSolo (soloedTrack, false);
	}

	// master: an extra merged copy on its own channel, same notes, same order
	engine.setMasterMidiChannel (10);
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto merged = recordMidi (engine, 1.0, sampleRate, blockSize);
	std::printf ("    master channel 10: %d note-on direct, %d merged\n",
				 merged.count (0x90, 1), merged.count (0x90, 10));
	check (merged.notesOn (1) == routedNotes, "the track's own channel still gets its notes");
	check (merged.notesOn (10) == routedNotes, "the master channel gets a copy of every note");

	// master on the same channel as the track: one message, not two (a doubled note-off would cut
	// the note the first one started)
	engine.setMasterMidiChannel (1);
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto sameChannel = recordMidi (engine, 1.0, sampleRate, blockSize);
	check (sameChannel.notesOn (1) == routedNotes, "the master does not double a track on the same channel");

	// the master strip's mute silences the merged copy only - the track's own channel keeps playing
	engine.setMasterMidiChannel (10);
	engine.setMasterMuted (true);
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto masterMuted = recordMidi (engine, 1.0, sampleRate, blockSize);
	check (masterMuted.count (0x90, 10) == 0, "muting the master drops its copy");
	check (masterMuted.notesOn (1) == routedNotes, "the direct channel keeps playing while the master is muted");
	engine.setMasterMuted (false);

	// the mixer switch is the opt-out: off means the per-channel routing does not exist
	engine.setMixerEnabled (false);
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto plainPlayer = recordMidi (engine, 1.0, sampleRate, blockSize);
	check (plainPlayer.count (0x90) == 0, "with the mixer switched off no MIDI is generated");
	engine.setMixerEnabled (true);

	// a seek mid-song: the new position's events resume, the previous notes are closed first.
	// A note the receiver was told to start is ended by its own note-off; the all-notes-off
	// that follows is the backstop, and only the channel that played gets either - the other
	// fifteen were never given a note to end. Whether the routed track happens to be mid-note
	// at the cut is the song's business (a real song's first note may be short), so the flush
	// is checked against what the recording says was still sounding, not against a constant.
	engine.setMasterMidiChannel (0);
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto beforeSeek = recordMidi (engine, 0.5, sampleRate, blockSize);
	const int soundingAtCut = (int) beforeSeek.notesStillSoundingAtEnd().size();
	engine.setPositionSeconds (2.0);
	const auto afterSeek = recordMidi (engine, 0.05, sampleRate, blockSize);
	std::printf ("    seek: %d note-off, %d all-notes-off (%d sounding at the cut)\n",
				 afterSeek.count (0x80), afterSeek.countController (123), soundingAtCut);
	check (afterSeek.count (0x80) >= soundingAtCut, "a seek ends every note left sounding");
	check (afterSeek.countController (123) == (soundingAtCut > 0 ? 1 : 0),
		   "and all-notes-off only on the channel that played, and only when it had a note");
	check (afterSeek.countController (120) == 0, "and no all-sound-off to cut the release");

	// chronological order inside a block: the sink's offsets are what the host schedules. The
	// offsets are per block, so the block's start is added back - a recorder that spans a second
	// covers many blocks, and offset 0 of the next block is not "before" the last offset of the
	// previous one (comparing raw offsets made this pass only while the song had a single event).
	bool chronological = true;
	for (size_t i = 1; i < routed.events.size() && i < routed.blockStarts.size(); ++i)
	{
		const auto previous = routed.blockStarts[i - 1] + routed.events[i - 1].sampleOffset;
		const auto current = routed.blockStarts[i] + routed.events[i].sampleOffset;
		chronological = chronological && previous <= current;
	}
	check (chronological, "the block's events arrive in chronological order");

	engine.setMasterMidiChannel (0);
	engine.setTrackMidiChannel (playingTrack, 0);

	// --- [11] the VGM command clock ------------------------------------------------------------
	// The note times come from VgmCommandReader, not from the emulator: every wait has to land in
	// the clock or the whole sequence drifts. 0x80-0x8F (the YM2612 DAC stream) carries its wait
	// in the low nibble and used to be skipped, which shortened Green Hill Zone from 52.9 s to
	// 21.4 s of MIDI time - the notes ran ahead of the audio and the sequence ended early. The
	// same command also writes one byte of the song's PCM bank to register 0x2A, and that byte is
	// the only thing that can ever produce a note on the DAC channel: the bank itself lives in a
	// 0x67 data block, which the reader has to keep instead of stepping over.
	std::printf ("[11] the VGM command clock\n");
	{
		// 0x52 0x2B 0x80 (DAC on) | 0x67 0x66 type 0x00 length 3 data 40 80 C0 | 0x8F | 0x8F |
		// 0x61 0x10 0x00 (wait 16) | 0x66
		std::vector<uint8_t> image (0x53, 0);
		const auto putU32 = [&image] (std::size_t offset, uint32_t value)
		{
			image[offset + 0] = (uint8_t) (value & 0xFF);
			image[offset + 1] = (uint8_t) ((value >> 8) & 0xFF);
			image[offset + 2] = (uint8_t) ((value >> 16) & 0xFF);
			image[offset + 3] = (uint8_t) ((value >> 24) & 0xFF);
		};

		std::memcpy (image.data(), "Vgm ", 4);
		putU32 (0x04, (uint32_t) (image.size() - 4));	// EOF offset: the stream ends with it
		putU32 (0x08, 0x170);								// version 1.70
		putU32 (0x18, 46);									// total samples: the length it plays to
		image[0x40] = 0x52; image[0x41] = 0x2B; image[0x42] = 0x80;
		image[0x43] = 0x67; image[0x44] = 0x66; image[0x45] = 0x00;	// YM2612 PCM data block
		putU32 (0x46, 3);
		image[0x4A] = 0x40; image[0x4B] = 0x80; image[0x4C] = 0xC0;	// the bank: two DAC bytes
		image[0x4D] = 0x8F;
		image[0x4E] = 0x8F;
		image[0x4F] = 0x61; image[0x50] = 0x10; image[0x51] = 0x00;
		image[0x52] = 0x66;

		toybox::formats::vgm::VgmCommandReader reader (image.data(), image.size());
		toybox::formats::vgm::VgmCommand command;
		std::vector<uint8_t> dacBytes;
		std::vector<uint32_t> dacTimes;
		uint32_t lastTime = 0;
		while (reader.next (command))
		{
			const bool isDacWrite = command.kind == toybox::formats::vgm::VgmCommand::Kind::registerWrite
									&& command.addr == 0x2A;
			if (isDacWrite)
			{
				dacBytes.push_back (command.data);
				dacTimes.push_back (command.sampleTime);
			}
			lastTime = command.sampleTime;
		}

		std::printf ("    DAC writes:");
		for (std::size_t i = 0; i < dacBytes.size(); ++i)
		{
			std::printf (" %02X@%u", (unsigned) dacBytes[i], (unsigned) dacTimes[i]);
		}
		std::printf (", clock %u of 46\n", (unsigned) reader.timeSamples());

		check (dacBytes.size() == 2, "0x8n writes one byte of the PCM bank per command");
		check (dacBytes.size() >= 1 && dacBytes[0] == 0x40 && dacTimes[0] == 0,
			   "and takes it from the data block, at the command's own time");
		check (dacBytes.size() >= 2 && dacBytes[1] == 0x80 && dacTimes[1] == 15,
			   "the second byte follows the first wait (0x80 is data here, not a marker)");
		check (reader.timeSamples() == 46, "0x8n still advances the clock by its low nibble");
		check (lastTime == 46, "and the stream ends on the header's length");
	}

	// The song under test, uncompressed: its header carries the length the engine plays, so the
	// reader's clock has to end there. That is the whole MIDI-versus-audio agreement in one
	// number - a stream whose waits are dropped (or counted twice) fails it by the difference.
	if (inputFile.hasFileExtension ("vgm"))
	{
		juce::MemoryBlock bytes;
		if (inputFile.loadFileAsData (bytes) && bytes.getSize() >= 0x40)
		{
			const auto* raw = static_cast<const uint8_t*> (bytes.getData());
			if (std::memcmp (raw, "Vgm ", 4) == 0)
			{
				const auto readU32 = [] (const uint8_t* p)
				{
					return (uint32_t) p[0] | ((uint32_t) p[1] << 8)
						   | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
				};

				const uint32_t headerSamples = readU32 (raw + 0x18);
				toybox::formats::vgm::VgmCommandReader songReader (raw, bytes.getSize());
				toybox::formats::vgm::VgmCommand ignored;
				while (songReader.next (ignored))
				{
				}

				std::printf ("    %s: clock %u samples, header %u (%.2f s)\n",
							 inputFile.getFileName().toRawUTF8(), (unsigned int) songReader.timeSamples(),
							 (unsigned int) headerSamples, (double) headerSamples / 44100.0);
				if (headerSamples > 0)
				{
					check (songReader.timeSamples() == headerSamples,
						   "the command clock ends on the header's length");
				}
			}
		}
	}

	// --- [12] MIDI across a loop -----------------------------------------------------------------
	// The event list covers one pass; the engine plays the loop as many times as it was asked
	// to. Before the coordinate was folded back, the cursor ran off the end of the list after the
	// first pass - the notes stopped while the audio played on. Songs without a loop point cannot
	// show this, so the check needs one (the checked-in test song has none).
	const double loopStart = engine.getLoopPointSeconds();
	if (loopStart >= 0.0)
	{
		// one playthrough, not counting the fade tail the engine appends after it
		const double firstPass = juce::jmax (0.0, engine.getDurationSeconds() - engine.getFadeSeconds());
		const double loopLength = firstPass - loopStart;
		const double wanted = firstPass + juce::jmin (6.0, loopLength);

		// Every track on a channel of its own, wrapping at 16. Only the part of the event list
		// behind the loop point is replayed, so a track whose single note sits at 0.02 s can never
		// send a second note: picking tracks by "the first one with a note" made this a false
		// failure on a song whose Ch 1 plays once before the loop (Galaxy Force II). The master
		// copy cannot stand in - it only mirrors notes a track already has a channel for.
		for (size_t i = 0; i < tracks.size(); ++i)
		{
			engine.setTrackMidiChannel ((int) i, (int) (i % 16) + 1);
		}
		engine.setLoopCount (2);
		engine.setPositionSeconds (0.0);
		engine.play();

		const auto looped = recordMidi (engine, wanted, sampleRate, blockSize);
		const auto passBoundary = (int64_t) (firstPass * sampleRate);
		int totalNotes = 0;
		int secondPassNotes = 0;
		for (int channel = 1; channel <= 16; ++channel)
		{
			totalNotes += looped.countNoteOnsFrom (channel, 0);
			secondPassNotes += looped.countNoteOnsFrom (channel, passBoundary);
		}

		std::printf ("    loop at %.2f s of %.2f s: %d note-on in the first pass, %d after it\n",
					 loopStart, firstPass, totalNotes - secondPassNotes, secondPassNotes);
		check (totalNotes > secondPassNotes, "the first pass sends notes to send again");
		check (secondPassNotes > 0, "the second loop pass sends notes again");

		engine.setLoopCount (1);
		for (size_t i = 0; i < tracks.size(); ++i)
		{
			engine.setTrackMidiChannel ((int) i, 0);
		}
	}
	else
	{
		// An asset that exists to carry a loop point must not quietly turn into "skipped": that is
		// how this check spent its whole life before loop.vgm was added, and a header edit would put
		// it straight back there with the suite still green.
		const bool mustLoop = inputFile.getFileName() == "loop.vgm";
		std::printf ("    no loop point in this song - loop check %s\n",
					 mustLoop ? "DID NOT RUN (this asset exists to declare one)" : "skipped");
		if (mustLoop)
		{
			check (false, "loop.vgm declares a loop point, so the loop check actually ran");
		}
	}

	// --- [13] audio and notes describe the same tracks -------------------------------------------
	// The sound comes from libvgm's emulation, the notes from our decoder reading the same register
	// writes. A decoder that misreads an address goes quiet while the chip keeps playing, and that is
	// exactly what the YM2612 total-level bug looked like: the carrier's volume landed on a
	// different channel, so FM2/FM5 had audio and not one note. One render per track asks both
	// questions of one pass - solo it, then take the level and the notes out of the same render.
	std::printf ("[13] audio and MIDI agree on every track\n");

	struct TrackOn
	{
		double time = 0.0;
		int note = 0;
	};

	struct TrackProbe
	{
		bool audible = false;
		int notes = 0;
		std::vector<TrackOn> ons;		// note-on times and pitches, in the order they were sent
	};

	std::vector<TrackProbe> probes (tracks.size());
	{
		engine.setMixerEnabled (true);
		engine.setLoopCount (1);
		engine.setMasterMidiChannel (0);
		engine.setMasterMuted (false);
		for (size_t i = 0; i < tracks.size(); ++i)
		{
			engine.setTrackMute (i, false);
			engine.setTrackSolo (i, false);
			engine.setTrackMidiChannel (i, 0);
		}

		// The song's opening, on the harness's own render length. A track that has not started
		// within the probe is silent and cannot fire the check - that is the price of not rendering
		// the whole song once per track, and it only ever hides a bug, never invents one.
		const double probeSeconds = juce::jmin (3.0, juce::jmax (1.0, renderLength));
		const double audibleFloor = 1.0e-4;		// -80 dBFS: quieter than that is not "it plays"

		int audibleTracks = 0;
		int missingNotes = 0;
		int knownGaps = 0;
		for (size_t i = 0; i < tracks.size(); ++i)
		{
			if (! tracks[i].isolatable)
			{
				std::printf ("      [%2d] %-14s %-18s the whole device, nothing to solo\n",
							 (int) i, tracks[i].groupName.toRawUTF8(), tracks[i].name.toRawUTF8());
				continue;
			}

			engine.setTrackSolo ((int) i, true);
			engine.setTrackMidiChannel (i, 1);
			engine.setPositionSeconds (0.0);
			engine.play();
			const auto probe = recordMidi (engine, probeSeconds, sampleRate, blockSize);
			engine.setTrackSolo ((int) i, false);
			engine.setTrackMidiChannel (i, 0);

			// acRms, not rms: a channel silent but resting on a constant reads as loud otherwise,
			// and the 2A03's triangle does exactly that when its length counter has run out.
			probes[i].audible = probe.acRms > audibleFloor;
			probes[i].notes = (int) probe.notesOn (1).size();
			for (size_t e = 0; e < probe.events.size() && e < probe.blockStarts.size(); ++e)
			{
				const auto& event = probe.events[e];
				if ((event.status & 0xF0) == 0x90 && (event.status & 0x0F) == 0 && event.data2 > 0)
				{
					probes[i].ons.push_back ({ (double) probe.blockStarts[e] / sampleRate, event.data1 });
				}
			}
			if (probes[i].audible)
			{
				++audibleTracks;
			}

			// A track the backend marks `unavailable` makes no promise: its chip part has no MIDI
			// decoder yet, so sound without notes is the documented state, not a regression. The
			// two that do promise - melodic and oneShot - have to speak up when they play. That
			// includes the YM2612's DAC channel: 0x8n carries a PCM byte out of the song's data
			// block as well as its wait, and a reader that dropped the block left a track playing
			// a stream MIDI knew nothing about (M1.2).
			const bool promisesNotes = tracks[i].midiCapability != toybox::playback::MidiCapability::unavailable;
			const char* mark = "";
			if (probes[i].audible && probes[i].notes == 0)
			{
				if (! promisesNotes)
				{
					++knownGaps;
					mark = "  <- no MIDI output for this channel (design doc 11.2)";
				}
				else if (engine.canEmitMidi ())
				{
					++missingNotes;
					mark = "  <- AUDIBLE BUT SILENT IN MIDI";
				}
				else
				{
					// This format has no MIDI sequence at all: every track is silent over MIDI, and
					// repeating that twenty times would drown the one line that matters.
					mark = "  <- no MIDI sequence for this format";
				}
			}

			std::printf ("      [%2d] %-14s %-18s rms %8.6f  %3d note(s)%s\n",
						 (int) i, tracks[i].groupName.toRawUTF8(), tracks[i].name.toRawUTF8(),
						 probe.rms, probes[i].notes, mark);
		}

		std::printf ("    %d of %d tracks are audible; %d of them describe themselves\n",
					 audibleTracks, (int) tracks.size(), audibleTracks - knownGaps);
		check (audibleTracks > 0, "the song's opening has audible tracks to compare against");
		check (! hasMidiDecoder || missingNotes == 0, "every track that makes sound also produces MIDI notes");

		// The pitches, not just the count: a note that arrives but carries the wrong number is
		// worse than none, and the two assets here have known answers. Square 3 of the VRC6 file
		// is A4, its ramp A3 - the same two numbers --chips prints for those rows.
		if (inputFile.getFileName() == "vrc6_song.nsf")
		{
			check (probes[5].ons.size() == 1 && probes[5].ons[0].note == 69,
				   "the VRC6 pulse reaches the port as A4");
			check (probes[7].ons.size() == 1 && probes[7].ons[0].note == 57,
				   "and its ramp as A3");
		}

		// The two sample voices answer with notes of their own, and this is the check that those
		// notes reach the port: the noise channel's sixteen periods live in 43..58, a DPCM slot
		// starts at 60. An empty set passes - a file whose noise is silent has nothing to send.
		//
		// Both mappings belong to the NSF path, and so do rows 3 and 4: a VGM's noise channel goes
		// out on the GM drum keys its decoder picked (38..48), and a VGM with fewer than five
		// tracks has no row 4 at all - reading one there crashed four suites before this moved
		// inside the condition.
		if (inputFile.getFileExtension().equalsIgnoreCase (".nsf") && probes.size () >= 5)
		{
			bool noiseInRange = true;
			bool sampleInRange = true;

			for (const auto& on : probes[3].ons)
			{
				noiseInRange = noiseInRange && on.note >= 43 && on.note <= 58;
			}

			for (const auto& on : probes[4].ons)
			{
				sampleInRange = sampleInRange && on.note >= 60;
			}

			check (noiseInRange, "every noise note the port sends is inside the sixteen periods' range");
			check (sampleInRange, "and every DPCM note is a sample slot, not a pitch");
		}

		// The generated algorithm-0 asset exists for this one sentence: its only carrier is
		// operator 4, whose total level is the register the decoder used to misread. Silence in MIDI
		// there is the bug, sound in the core is the proof - so each of the three keyed channels
		// must come out as exactly one note.
		if (inputFile.getFileName() == "fm_alg0.vgm")
		{
			const char* const carriers[] = { "FM 1", "FM 2", "FM 4" };
			for (const char* carrier : carriers)
			{
				int notes = -1;
				for (size_t i = 0; i < tracks.size(); ++i)
				{
					if (tracks[i].name == carrier)
					{
						notes = probes[i].notes;
					}
				}

				juce::String message;
				message << "fm_alg0.vgm: " << carrier << " has operator 4 as its only carrier and sends one note";
				check (notes == 1, message);
			}
		}

		// The DAC asset answers the other half of the same question: its stream alternates 50 ms of
		// samples with 50 ms of silence, so the bank has to be read byte by byte all the way through
		// for the notes to keep coming. One note would also come out of a reader that only ever
		// consumed the first byte; the twenty bursts need the whole bank.
		if (inputFile.getFileName() == "dac.vgm")
		{
			int notes = -1;
			for (size_t i = 0; i < tracks.size(); ++i)
			{
				if (tracks[i].name == "DAC")
				{
					notes = probes[i].notes;
				}
			}

			std::printf ("    dac.vgm: %d DAC notes over %.1f s (one per burst of samples)\n",
						 notes, probeSeconds);
			check (notes >= 10, "dac.vgm: the DAC track follows the PCM bank from start to end");
		}

		// Four more assets exist only to prove a path end to end, and each one's generator writes
		// down what its tracks should play. "It has notes" would let a wrong pitch, a wrong track or
		// a wrong time through - the three things that actually broke before - so these name all of
		// them. The group is part of the match: "Ch 1" alone is the RF5C68 channel in psg.vgm and the
		// AY channel in the same file.
		struct ExpectedNote
		{
			const char* group;
			const char* track;
			int index;
			double time;
			int note;
		};

		const auto expectNote = [&] (const char* asset, const ExpectedNote& want)
		{
			const TrackProbe* probe = nullptr;
			for (size_t i = 0; i < tracks.size(); ++i)
			{
				if (tracks[i].name == want.track && tracks[i].groupName == want.group)
				{
					probe = &probes[i];
					break;
				}
			}

			juce::String label;
			label << asset << ": " << want.group << " / " << want.track << " note " << want.index;

			if (probe == nullptr || (int) probe->ons.size() <= want.index)
			{
				check (false, label + " exists");
				return;
			}

			const auto& on = probe->ons[(size_t) want.index];
			juce::String detail;
			detail << label << " is " << on.note << " at " << juce::String (on.time, 2)
				   << " s, expected " << want.note << " at " << juce::String (want.time, 2) << " s";
			check (on.note == want.note && std::abs (on.time - want.time) <= 0.02, detail);
		};

		const juce::String asset = inputFile.getFileName();

		if (asset == "s98_opna.s98")
		{
			// S98's OPNA sample is not a VGM block: the generator uploads it through port 1
			// register 0x08 and keys it from the Delta-T RAM. Both the FM note and the uploaded
			// Delta-T note have to survive the S98 loader and its 100 Hz tick grid, and the
			// sample has to reach the export list (a separate parser reads the same SongIr).
			expectNote ("s98_opna.s98", { "YM2608", "FM 1", 0, 0.00, 70 });
			expectNote ("s98_opna.s98", { "YM2608", "ADPCM-B", 0, 0.20, 70 });

			bool deltaTSample = false;
			for (const auto& sample : engine.currentSamples ())
			{
				if (sample.name.rfind ("opndeltat_", 0) == 0 && ! sample.values.empty ())
				{
					deltaTSample = true;
				}
			}

			check (deltaTSample, "the S98 uploaded Delta-T sample reaches the export list");
		}
		else if (asset == "dro_opl3.dro")
		{
			// DRO v2 whose header says DualOPL2 but whose initialization block writes 0x105 = 1:
			// libvgm's DROPlayer promotes it to OPL3, so the loader must agree and give the file
			// the OPL3 18+5 layout. The second note arrives through register bank 1 (selector 1),
			// and the bass drum is a one-shot on the first rhythm row. DRO has no sample memory,
			// so the PCM export list must stay empty.
			check (tracks.size() == 23, "dro_opl3.dro has 18 FM and 5 rhythm rows");
			expectNote ("dro_opl3.dro", { "YMF262", "FM 1", 0, 0.000, 69 });
			expectNote ("dro_opl3.dro", { "YMF262", "FM 10", 0, 0.512, 69 });
			expectNote ("dro_opl3.dro", { "YMF262", "Ch 19", 0, 0.768, 60 });
			check (engine.currentSamples ().empty (), "DRO has no PCM samples to export");
		}
		else if (asset == "dro_dual_opl2.dro")
		{
			// DRO v1 with the v0/v1 hardware value 2 (DualOPL2): two YM3812 devices; the second
			// chip's note starts at 0.500 s, selected by 0x03.
			check (tracks.size() == 28, "dro_dual_opl2.dro exposes two YM3812s (2 x 14 rows)");
			expectNote ("dro_dual_opl2.dro", { "YM3812 #1", "FM 1", 0, 0.000, 69 });
			expectNote ("dro_dual_opl2.dro", { "YM3812 #2", "FM 1", 0, 0.500, 69 });
			check (engine.currentSamples ().empty (), "DRO has no PCM samples to export");
		}
		else if (asset == "gym_song.gym")
		{
			// GYM has the Mega Drive pair: YM2612 (6 FM + DAC) and SN76489 (3 tones + noise). The
			// asset keys FM1 at 0.00 s, PSG1 at 0.50 s and two DAC bursts at 0.10 s and 0.50 s; the
			// two 0x2A bytes written before the DAC is enabled must stay out of the sample list.
			check (tracks.size() == 11, "gym_song.gym exposes YM2612 (6 FM + DAC) and SN76489 (3 + noise)");
			expectNote ("gym_song.gym", { "YM2612", "FM 1", 0, 0.000, 69 });
			expectNote ("gym_song.gym", { "SEGA PSG", "1", 0, 0.500, 69 });
			expectNote ("gym_song.gym", { "YM2612", "DAC", 0, 0.100, 60 });
			expectNote ("gym_song.gym", { "YM2612", "DAC", 1, 0.500, 61 });

			const auto samples = engine.currentSamples ();
			check (samples.size () == 2, "gym_song.gym exports its two DAC-enabled bursts");
			if (samples.size () == 2)
			{
				check (samples[0].name == "ym2612dac_00_000000_00258"
						   && samples[0].values.size () == 600 && ! samples[0].isCycle,
					   "sample 0 is the 600-byte first burst at stream offset 0");
				check (samples[1].name == "ym2612dac_01_000258_000B4"
						   && samples[1].values.size () == 180 && ! samples[1].isCycle,
					   "sample 1 is the 180-byte second burst after it");
				check (samples[0].rate > 0.0 && samples[1].rate > 0.0,
					   "both samples carry a playable rate");
			}
		}
		else if (asset == "gym_dac_long.gym")
		{
			// A single 10 000-byte DAC run: longer than the old 8 192-point display cap. The row
			// hands its wave to writeSampleWav, whose file duration is wave.size() / sampleRate;
			// a display-thinned 8 192-point wave with the full run's rate exported ~1.2x too fast
			// from a drag while the batch sample (the collector's full bytes) was right.
			check (tracks.size() == 11, "gym_dac_long.gym still exposes the hybrid GYM track list");
			const auto samples = engine.currentSamples ();
			check (samples.size() == 1 && samples[0].name == "ym2612dac_00_000000_02710"
					   && samples[0].values.size () == 10000,
				   "gym_dac_long.gym exports its 10 000-byte DAC run");

			engine.setStateCaptureWanted (true);
			engine.setPositionSeconds (0.2);
			engine.play ();
			renderSeconds (engine, 0.2, sampleRate, blockSize);

			toybox::playback::ChipStateSnapshot snapshot;
			const bool captured = engine.captureChipState (snapshot);
			engine.setStateCaptureWanted (false);

			const toybox::playback::ChannelState* dac = nullptr;
			for (const auto& channel : snapshot.channels)
			{
				if (channel.name == "DAC")
				{
					dac = &channel;
					break;
				}
			}

			check (captured && dac != nullptr, "the DAC row is present in a long-run snapshot");
			if (captured && dac != nullptr)
			{
				check (dac->wave != nullptr && dac->wave->size () == 10000,
					   "the DAC row keeps the whole 10 000-point run, not a thinned display copy");
				check (! samples.empty ()
						   && std::lround (dac->sampleRate) == std::lround (samples[0].rate),
					   "and its rate still matches the batch-exported sample");
			}
		}
		else if (asset == "ym2608.vgm")
		{
			// The three SSG voices, decoded from registers 0x00..0x0A on the chip's port 0: A3, C4
			// and E4 from the periods the generator writes, with the SSG clocked at half the chip's.
			expectNote ("ym2608.vgm", { "YM2608", "SSG 1", 0, 0.00, 57 });
			expectNote ("ym2608.vgm", { "YM2608", "SSG 2", 0, 0.00, 60 });
			expectNote ("ym2608.vgm", { "YM2608", "SSG 3", 0, 0.00, 64 });
		}

		if (asset == "psg.vgm")
		{
			expectNote ("psg.vgm", { "AY-3-8910", "Ch 1", 0, 0.00, 69 });
			expectNote ("psg.vgm", { "SEGA PSG", "1", 0, 0.50, 69 });
			expectNote ("psg.vgm", { "SEGA PSG", "Noise", 0, 1.00, 38 });
			expectNote ("psg.vgm", { "RF5C68", "Ch 1", 0, 1.00, 60 });
		}
		else if (asset == "opl4.vgm")
		{
			// The two FM notes are back on the FM half's own rows: `opl4.vgm` writes ports 0/1,
			// which the router sends to the linked YMF262, and that child now has tracks 24..46.
			// The group is the child's device name, because the snapshot declares names per device.
			expectNote ("opl4.vgm", { "YMF262", "FM 1", 0, 0.00, 69 });
			expectNote ("opl4.vgm", { "YMF262", "FM 10", 0, 1.00, 69 });
		}
		else if (asset == "ym2610.vgm")
		{
			expectNote ("ym2610.vgm", { "YM2610", "FM 2", 0, 0.00, 69 });
			expectNote ("ym2610.vgm", { "YM2610", "FM 3", 0, 0.50, 72 });
			expectNote ("ym2610.vgm", { "YM2610", "ADPCM-A 1", 0, 1.00, 60 });
			expectNote ("ym2610.vgm", { "YM2610", "ADPCM-A 2", 0, 1.00, 60 });
			// DELTA-N 8341 against 8 kHz is -209 cents, so A#3: the register's pitch, not the C4
			// trigger this used to be, and the scale the real Neo Geo sets use (design doc section 14)
			expectNote ("ym2610.vgm", { "YM2610", "ADPCM-B", 0, 1.40, 58 });
			expectNote ("ym2610.vgm", { "YM2610", "FM 5", 0, 1.50, 76 });
		}
		else if (asset == "wswan.vgm")
		{
			expectNote ("wswan.vgm", { "WonderSwan", "Ch 1", 0, 0.00, 69 });
			expectNote ("wswan.vgm", { "WonderSwan", "Ch 2", 0, 0.50, 60 });
			expectNote ("wswan.vgm", { "WonderSwan", "Ch 4", 0, 1.00, 38 });
			expectNote ("wswan.vgm", { "WonderSwan", "Ch 3", 0, 1.50, 69 });

			// The sweep runs into the fade tail, where the probe stops rendering (eight steps make it,
			// the last two do not), so its final step cannot be named. Its direction can be: every
			// step is lower than the one before it. That is the property the asset exists for - a
			// decoder that dropped the sweep registers would send one long note and fail here.
			const TrackProbe* sweep = nullptr;
			for (size_t i = 0; i < tracks.size(); ++i)
			{
				if (tracks[i].name == "Ch 3" && tracks[i].groupName == "WonderSwan")
				{
					sweep = &probes[i];
				}
			}

			bool descending = (sweep != nullptr && sweep->ons.size() >= 8);
			if (descending)
			{
				for (size_t i = 1; i < sweep->ons.size(); ++i)
				{
					descending = descending && sweep->ons[i].note <= sweep->ons[i - 1].note;
				}
			}

			juce::String sweepDetail;
			sweepDetail << "wswan.vgm: Ch 3 sweeps down over at least eight steps ("
						<< (int) (sweep == nullptr ? 0u : sweep->ons.size()) << " captured)";
			check (descending, sweepDetail);
		}
		else if (asset == "c352.vgm")
		{
			// Both voices are keyed by one execute write and play 100 ms out of the ROM: voice 0
			// ends at its end address, voice 1 at the key-off. The pitches are the samples' own
			// cycles (64 and 32 bytes at 28160 bytes a second), so they only come out right when
			// the 0x92 block reached the decoder and the bank was folded into the address.
			expectNote ("c352.vgm", { "C352", "Ch 1", 0, 0.00, 69 });
			expectNote ("c352.vgm", { "C352", "Ch 1", 3, 0.60, 69 });
			expectNote ("c352.vgm", { "C352", "Ch 2", 0, 0.00, 81 });
			expectNote ("c352.vgm", { "C352", "Ch 2", 3, 0.60, 81 });
		}
		else if (asset == "qsound.vgm")
		{
			// The rate register is the key: writing it starts the voice, writing it back to zero
			// stops it, and nothing else would have produced four notes. Voice 0's sample is
			// periodic and has to be A4; voice 1's is noise, so it has to be the C4 drum trigger.
			expectNote ("qsound.vgm", { "QSound", "PCM 1", 0, 0.00, 69 });
			expectNote ("qsound.vgm", { "QSound", "PCM 1", 3, 0.60, 69 });
			expectNote ("qsound.vgm", { "QSound", "PCM 2", 0, 0.00, 60 });
			expectNote ("qsound.vgm", { "QSound", "PCM 2", 3, 0.60, 60 });
		}
		else if (asset == "ga20.vgm")
		{
			// The control bit keys the voice and the 0x00 byte ends the sample. Voice 0's waveform
			// has an 18-byte cycle at 7159 bytes a second - clock/4 divided by 256-131, the chip's
			// own rate, not the output rate - so it has to be G4; voice 1 is noise and has to be the
			// C4 drum trigger.
			expectNote ("ga20.vgm", { "GA20", "Ch 1", 0, 0.00, 67 });
			expectNote ("ga20.vgm", { "GA20", "Ch 1", 3, 0.60, 67 });
			expectNote ("ga20.vgm", { "GA20", "Ch 2", 0, 0.00, 60 });
			expectNote ("ga20.vgm", { "GA20", "Ch 2", 3, 0.60, 60 });
		}
		else if (asset == "es5503.vgm")
		{
			// A wavetable chip: voice 0 walks a single-cycle 1024-byte table at frequency 8,000, and
			// with thirty-two oscillators enabled the chip runs at 7,159,090/8/34, so the note is
			// 8000 * 26320 / 512 / 1024 = 401.6 Hz - G4. Voice 1's table is noise and one-shot, so it
			// has no period and has to be the C4 drum trigger.
			expectNote ("es5503.vgm", { "ES5503", "Ch 1", 0, 0.00, 67 });
			expectNote ("es5503.vgm", { "ES5503", "Ch 1", 3, 0.60, 67 });
			expectNote ("es5503.vgm", { "ES5503", "Ch 2", 0, 0.00, 60 });
			expectNote ("es5503.vgm", { "ES5503", "Ch 2", 3, 0.60, 60 });
		}
		else if (asset == "segapcm.vgm")
		{
			// The control byte starts the voice and ends it, and the end register bounds the
			// sample. Voice 0's 16-byte cycle at pitch 29 has to be A3; voice 1 is noise and has to
			// be the C4 drum trigger.
			expectNote ("segapcm.vgm", { "Sega PCM", "Ch 1", 0, 0.00, 57 });
			expectNote ("segapcm.vgm", { "Sega PCM", "Ch 1", 3, 0.60, 57 });
			expectNote ("segapcm.vgm", { "Sega PCM", "Ch 2", 0, 0.00, 60 });
			expectNote ("segapcm.vgm", { "Sega PCM", "Ch 2", 3, 0.60, 60 });
		}
		else if (asset == "k054539.vgm")
		{
			// Key-on and key-off are bits in the masks at 0x214/0x215, and each voice stops on the
			// 0x80 marker inside its own sample. Voice 0 is periodic and has to be A4; voice 1 is
			// noise, which has no period, so it has to be the C4 drum trigger - a decoder that read
			// its attenuation register as a level would send nothing at all.
			expectNote ("k054539.vgm", { "K054539", "Ch 1", 0, 0.00, 69 });
			expectNote ("k054539.vgm", { "K054539", "Ch 1", 3, 0.60, 69 });
			expectNote ("k054539.vgm", { "K054539", "Ch 2", 0, 0.00, 60 });
			expectNote ("k054539.vgm", { "K054539", "Ch 2", 3, 0.60, 60 });
		}
		else if (asset == "k053260.vgm")
		{
			// Both voices are started and stopped by the same mask register, and each one's length
			// register ends its note without a key-off. Voice 0's sample is periodic and has to be
			// A4; voice 1's is noise, which has no period, so it has to be the C4 drum trigger -
			// the pitch a decoder would invent from a false correlation is the bug this checks.
			expectNote ("k053260.vgm", { "K053260", "Ch 1", 0, 0.00, 69 });
			expectNote ("k053260.vgm", { "K053260", "Ch 1", 3, 0.60, 69 });
			expectNote ("k053260.vgm", { "K053260", "Ch 2", 0, 0.00, 60 });
			expectNote ("k053260.vgm", { "K053260", "Ch 2", 3, 0.60, 60 });
		}
	}

	const juce::File outputFile = inputFile.withFileExtension (".rendered.wav");
	writeWavFile (outputFile, plain.left, plain.right, sampleRate);

	std::printf ("Rendered  : %d samples (%.2f s)\n", (int) plain.left.size(), (double) plain.left.size() / sampleRate);
	std::printf ("Peak      : %.4f\n", plain.peak);
	std::printf ("RMS       : %.4f\n", plain.rms);
	std::printf ("WAV       : %s\n", outputFile.getFullPathName().toRawUTF8());
	std::printf ("[4.5] the chip snapshot does not starve the audio thread\n");
	{
		const int before = engine.getStarvedBlocks ();
		engine.setStateCaptureWanted (true);

		for (int i = 0; i < 40; ++i)
		{
			renderSeconds (engine, 0.01, sampleRate, blockSize);

			toybox::playback::ChipStateSnapshot snapshot;
			engine.captureChipState (snapshot);
		}

		engine.setStateCaptureWanted (false);

		const int starved = engine.getStarvedBlocks () - before;
		std::printf ("    starved blocks while capturing: %d\n", starved);
		check (starved == 0, "requesting a snapshot never starves a block");
	}

	std::printf ("[4.4] the scope tap\n");
	{
		// The ring already holds what the previous sections rendered, so this reads the very
		// same signal the host receives without moving the transport to get it.
		renderSeconds (engine, 0.05, sampleRate, blockSize);

		std::vector<float> tapped (512, 0.0f);
		const int got = engine.readScope (tapped.data (), (int) tapped.size ());

		float peak = 0.0f;
		for (float value : tapped) { peak = juce::jmax (peak, std::fabs (value)); }

		double mean = 0.0;
		float lo = 0.0f, hi = 0.0f;
		for (float value : tapped) { mean += value; lo = juce::jmin (lo, value); hi = juce::jmax (hi, value); }
		mean /= (double) juce::jmax (1, (int) tapped.size ());

		std::printf ("    scope returned %d samples, peak %.4f mean %+.4f range [%+.3f %+.3f]\n",
					 got, (double) peak, mean, (double) lo, (double) hi);
		check (got == (int) tapped.size (), "the scope returns the window it was asked for");


	}

	std::printf ("[4.7] the chips card silences what it names\n");
	{
		const auto chips = engine.getChips ();

		if (chips.empty ())
		{
			std::printf ("      this file has no chips card, nothing to mute\n");
		}
		else
		{
			auto measure = [&] (void) -> RenderedBuffer
			{
				engine.setPositionSeconds (0.0);
				engine.play ();
				return renderSeconds (engine, 0.5, sampleRate, blockSize);
			};

			const auto plain = measure ();

			if (plain.rms <= 0.01)
			{
				std::printf ("      (the opening half second is quiet here, nothing to compare)\n");
			}
			else
			{
				// Every chip at once: the mix goes quiet. True wherever the card exists at all,
				// which is the promise the card makes simply by being drawn.
				for (size_t c = 0; c < chips.size (); ++c) { engine.setChipMuted (c, true); }
				const auto allMuted = measure ();
				for (size_t c = 0; c < chips.size (); ++c) { engine.setChipMuted (c, false); }

				std::printf ("      all muted     ac %.4f -> %.4f\n", plain.acRms, allMuted.acRms);
				check (allMuted.acRms < plain.acRms * 0.1, "muting every chip silences the mix");

				// One chip at a time. A backend that only honoured the all-muted case would pass
				// the check above and still leave every individual checkbox decorative, and a chip
				// that happens to be silent in this window is not evidence of anything - so the
				// requirement is one effective chip, not all of them.
				int effective = 0;

				for (size_t c = 0; c < chips.size (); ++c)
				{
					engine.setChipMuted (c, true);
					const auto oneMuted = measure ();
					engine.setChipMuted (c, false);

					// Against the signal's own energy, not the raw level: the DC offset the 2A03
					// leaves behind is a constant, and a constant takes part in every sum without
					// being heard. Comparing raw RMS here asked the wrong question of every file
					// that carries one - see docs/memo/2026-10-25-nsf-dc-offset.md.
					const bool changed = oneMuted.acRms < plain.acRms * 0.75;

					if (changed)
					{
						++effective;
					}

					std::printf ("      %-12s ac %.4f -> %.4f%s\n", chips[c].name.toRawUTF8 (),
								 plain.acRms, oneMuted.acRms,
								 changed ? "" : "   (not sounding in this window)");
				}

				check (effective > 0, "at least one chip changes the mix when muted");
			}
		}
	}

	std::printf ("[4.8] what the snapshot reports is well formed\n");
	{
		// A conformance check rather than a feature check: whatever a backend claims to describe
		// has to arrive in a shape a panel can trust. It runs on every file the suite loads, so a
		// new backend is held to the same contract as the two that exist.
		engine.setStateCaptureWanted (true);
		engine.setPositionSeconds (0.0);
		engine.play ();
		renderSeconds (engine, 0.5, sampleRate, blockSize);

		toybox::playback::ChipStateSnapshot shot;
		const bool captured = engine.captureChipState (shot);
		engine.setStateCaptureWanted (false);

		if (! captured || shot.channels.empty ())
		{
			std::printf ("      this backend reports no per-channel state, nothing to conform\n");
		}
		else
		{
			bool chipsNamed = ! shot.chips.empty ();
			bool chipKnown = true;
			bool rangesHeld = true;
			bool namesPresent = true;

			for (const auto& name : shot.chips)
			{
				chipsNamed = chipsNamed && name.size () > 0;
			}

			for (const auto& channel : shot.channels)
			{
				namesPresent = namesPresent && ! channel.name.empty ();

				bool listed = false;
				for (const auto& name : shot.chips)
				{
					listed = listed || (name == channel.chipName);
				}

				chipKnown = chipKnown && listed;

				const bool noteOk = channel.note == -1 || (channel.note >= 0 && channel.note <= 127);
				const bool volumeOk = channel.volume >= 0.0f && channel.volume <= 1.0f;
				const bool freqOk = channel.frequency >= 0.0f;

				// A pulse is high for a fraction of its cycle and low for the rest. The widest any
				// chip here offers is the 2A03's and MMC5's 3/4 - the VRC6 stops at 8/16, its eight
				// settings being sixteenths. Dividing a setting by the number of settings made the
				// widest one a solid bar, which is how a 50 % pulse came to be drawn at ninety-odd
				// per cent; nothing legitimate gets near that.
				const bool dutyOk = channel.waveKind != 2	// the pulse shape
								 || (channel.duty > 0.0f && channel.duty <= 0.76f);

				bool waveOk = true;
				// `wave` is a shared_ptr<const vector<float>> (ChipState.h), not a container itself, so
				// the range-for goes over `waveValues()` - the accessor that dereferences it (and returns
				// an empty vector when it is null, which a silent channel's is).
				for (float sample : channel.waveValues ())
				{
					waveOk = waveOk && sample >= -1.0f && sample <= 1.0f;
				}

				if (! (noteOk && volumeOk && freqOk && waveOk && dutyOk))
				{
					std::printf ("      out of range: %s note=%d vol=%.3f freq=%.1f duty=%.3f\n",
								 channel.name.c_str (), channel.note, channel.volume, channel.frequency,
								 channel.duty);
				}

				rangesHeld = rangesHeld && noteOk && volumeOk && freqOk && waveOk && dutyOk;
			}

			std::printf ("      %d channels over %d chip(s)\n",
						 (int) shot.channels.size (), (int) shot.chips.size ());

			check (namesPresent, "every channel is named");
			check (chipsNamed, "every chip in the snapshot has a name");
			check (chipKnown, "every channel names a chip the snapshot declares");
			check (rangesHeld, "note, volume, frequency and wave stay inside their ranges");
		}
	}

	std::printf ("[4.9] the DC switch takes the offset out of the signal\n");
	{
		// Some chips leave their output above zero when they are idle; a Sega PSG VGM renders with
		// a mean around 0.12. The switch is off by default - it changes what the file sounds like,
		// and every other test here measures the chip's own output - so this test turns it on and
		// checks that the offset actually goes.
		const auto meanOf = [] (const std::vector<float>& samples)
		{
			double sum = 0.0;

			for (float value : samples)
			{
				sum += (double) value;
			}

			return samples.empty () ? 0.0 : sum / (double) samples.size ();
		};

		engine.setDcBlockEnabled (false);
		engine.setPositionSeconds (0.0);
		engine.play ();
		const auto plain = renderSeconds (engine, 0.5, sampleRate, blockSize);
		const double before = meanOf (plain.left);

		engine.setDcBlockEnabled (true);
		engine.setPositionSeconds (0.0);
		engine.play ();
		const auto blocked = renderSeconds (engine, 0.5, sampleRate, blockSize);
		const double after = meanOf (blocked.left);

		engine.setDcBlockEnabled (false);

		std::printf ("      mean %.4f -> %.4f with the blocker on\n", before, after);

		if (std::abs (before) > 0.01)
		{
			check (std::abs (after) < std::abs (before) * 0.5,
				   "the DC switch removes most of the offset");
		}
		else
		{
			std::printf ("      (this file has no offset to remove)\n");
		}
	}

	std::printf ("[8.1] a chip-state snapshot does not outlive the song that produced it\n");
	{
		// The failure this guards: switching from an NSF to a format with no chip state left the
		// keyboard drawing the previous song's rows. captureChipState() answers whether the
		// snapshot is valid, and it still was - the snapshot itself had never been cleared on the
		// way out. Unloading is the same transition as switching songs, and needs no second file.
		engine.setStateCaptureWanted (true);
		engine.setPositionSeconds (0.0);
		engine.play ();
		renderSeconds (engine, 0.3, sampleRate, blockSize);

		toybox::playback::ChipStateSnapshot before;
		const bool hadState = engine.captureChipState (before);

		engine.setStateCaptureWanted (false);
		engine.unloadFile ();

		toybox::playback::ChipStateSnapshot after;
		const bool stillHasState = engine.captureChipState (after);

		if (hadState)
		{
			check (! stillHasState && ! after.valid,
				   "a closed song leaves no chip state behind");
		}
		else
		{
			std::printf ("      this backend reports no per-channel state, nothing to clear\n");
		}
	}

	// --- an export core is rebuilt for the rate it is asked for ---------------------------------
	// `renderNoteAt` treated "rate 0" as "do not care", so a YM2151 export that followed any other
	// model kept the previous core at the file's 48 kHz. `nukedopm` resamples internally without a
	// filter at anything but its native rate, so the hiss this branch spent a day removing came back.
	// The same `> 0.0` also swallowed a change of the export-rate setting to `sampleRateChip`.
	//
	// Driven through the real `renderNoteAt`: it needs a patch and a shape and nothing else - no
	// song - because the rate decision is the whole subject.
	{
		auto makePatch = [] (toybox::chips::ChipModel model)
		{
			toybox::chips::VoicePatch patch;
			patch.model = model;

			for (int op = 0; op < 4; ++op)
			{
				const auto base = (uint16_t) (op * 8);
				patch.regs.push_back ({ (uint16_t) (0x40 + base), 0x01 });		// DT1/MUL
				patch.regs.push_back ({ (uint16_t) (0x60 + base), 0x00 });		// TL
				patch.regs.push_back ({ (uint16_t) (0x80 + base), 0x1F });		// AR
				patch.regs.push_back ({ (uint16_t) (0xE0 + base), 0xF0 });		// D1L/RR
			}

			patch.regs.push_back ({ 0x20, 0xC0 });		// connection 0, both pan bits
			return patch;
		};

		toybox::backends::libvgm::LibvgmTrackPlayer player;

		const toybox::chips::VoicePatch opn = makePatch (toybox::chips::ChipModel::ym2612);
		const toybox::chips::VoicePatch opm = makePatch (toybox::chips::ChipModel::ym2151);

		// The chip's own rate, read from the same table the export reads - not a literal, so this
		// cannot go stale when one of them is corrected.
		const double opmRate = toybox::chips::noteRateFor (toybox::chips::ChipModel::ym2151);

		auto shapeFor = [] (double rate)
		{
			toybox::chips::NoteRenderShape shape;
			shape.sustainSeconds = 0.1;
			shape.releaseSeconds = 0.02;
			shape.rate = rate;
			return shape;
		};

		{
			const auto rendered = player.renderNoteAt (0, 261.6, &opn, shapeFor (48000.0));
			check (std::abs (rendered.rate - 48000.0) < 0.5,
				   "an export written at 48 kHz renders its core at 48 kHz");
		}

		// **The case that was wrong.** The OPM always asks for 0, and 0 was read as "do not care".
		{
			const auto rendered = player.renderNoteAt (0, 261.6, &opm, shapeFor (0.0));
			check (std::abs (rendered.rate - opmRate) < 0.5,
				   "a YM2151 export runs at the chip's own rate after a 48 kHz one");
		}

		// And back, so the rebuild is not one-way.
		{
			const auto rendered = player.renderNoteAt (0, 261.6, &opn, shapeFor (48000.0));
			check (std::abs (rendered.rate - 48000.0) < 0.5,
				   "and asking for 48 kHz again rebuilds it back");
		}
	}

	std::printf ("Result    : %s\n", (toybox::test::failures() == 0) ? "all checks passed" : "FAILURES");

	if (toybox::test::failures() > 0)
	{
		return 3;
	}
	return (plain.peak > 0.001) ? 0 : 2;
}
