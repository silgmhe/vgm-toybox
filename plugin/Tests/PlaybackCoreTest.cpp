/*
	The playback core test - it links the core (playback/) plus the fake tone backend and **no
	format engine at all**:

	    add_executable(vgm_core_test ... Source/playback/*.cpp Source/backends/fake/FakeBackend.cpp)

	A core that still depended on libvgm would not link here, which is exactly the point: this
	target is the mechanical proof of the decoupling (see docs/desgin/playback-backend-design.md).

	On top of that it checks the mixer against signals whose levels are known analytically - the
	fake backend plays three sine tones of amplitude 0.25, so an rms of 0.25/sqrt(2) is one tone
	and 0.25/sqrt(2)*sqrt(3) is all three. That is a much tighter criterion than comparing two
	emulations, and it keeps working when the libvgm backend changes.

	The settings store (settings/) is checked here too: it is the same kind of code - a plain
	class, no engine, no window - and the checks that matter about it are about a file, so they
	want a temporary directory rather than a running application.

	Run: <build dir>/plugin/vgm_core_test
*/

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <set>
#include <thread>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "Standalone/TrayController.h"
#include "Standalone/TrayMenu.h"
#include "backends/fake/FakeBackend.h"
#include "i18n/LanguageManager.h"
#include "playback/BackendRegistry.h"
#include "playback/HostClockSource.h"
#include "playback/PlaybackEngine.h"
#include "playback/SessionState.h"
#include "playback/StartupSong.h"
#include "playback/TransportPresets.h"
#include "playback/WaveExport.h"
#include "settings/SettingsStore.h"

#include "TestSupport.h"

void runTrackScopeTests (void);

namespace
{
	/**
		Something worth reading in the log that cannot be a gate, because it measures the machine
		rather than the engine - how a virtual machine schedules two threads, how fast it renders.
		Printed, never counted.
	*/
	void warn (bool ok, const char* what)
	{
		std::printf ("    %s %s\n", ok ? " OK " : "WARN", what);
	}

	/** RMS of a sine of amplitude 0.25 - the level of exactly one fake track. */
	constexpr double kTrackRms = 0.25 / 1.4142135623730951;

	/** Output buses the routing checks render into; the rest count as "not connected".
		(A namespace-scope constant, so the lambdas below can use it as an array bound.) */
	constexpr int kRoutedBuses = 3;

	struct RenderedBuffer
	{
		double rms = 0.0;
		double rmsRight = 0.0;
		double peak = 0.0;
	};

	RenderedBuffer renderSeconds (toybox::PlaybackEngine& engine, double seconds, double sampleRate, int blockSize)
	{
		RenderedBuffer result;
		const int totalSamples = (int) (seconds * sampleRate);

		std::vector<float> blockL ((size_t) blockSize), blockR ((size_t) blockSize);
		toybox::playback::OutputBusBuffers buses[1] = { { blockL.data(), blockR.data() } };

		double sumL = 0.0;
		double sumR = 0.0;
		size_t count = 0;

		while ((int) count < totalSamples)
		{
			std::fill (blockL.begin(), blockL.end(), 0.0f);
			std::fill (blockR.begin(), blockR.end(), 0.0f);
			engine.render (buses, 1, blockSize);

			for (int i = 0; i < blockSize && (int) count < totalSamples; ++i)
			{
				const double l = (double) blockL[(size_t) i];
				const double r = (double) blockR[(size_t) i];
				sumL += l * l;
				sumR += r * r;
				result.peak = juce::jmax (result.peak, std::abs (l));
				++count;
			}
		}

		result.rms = (count > 0) ? std::sqrt (sumL / (double) count) : 0.0;
		result.rmsRight = (count > 0) ? std::sqrt (sumR / (double) count) : 0.0;
		return result;
	}

	bool near (double value, double expected, double tolerance)
	{
		return std::abs (value - expected) <= tolerance;
	}

	/**
		The tray icon, without a desktop. Records what the controller asked for and gives the
		test the callbacks the real icon would have fired, so the close policy and the menu can be
		driven without a notification area.
	*/
	class FakeTrayIcon final : public toybox::standalone::TrayIconPresenter
	{
	public:
		bool show (const juce::String&,
				   std::function<void()> onActivate,
				   toybox::standalone::TrayMenuCallbacks menu) override
		{
			++showCalls;
			visible = showResult;
			activate = std::move (onActivate);
			menuCallbacks = std::move (menu);
			return showResult;
		}

		void hide (void) override
		{
			visible = false;
		}

		bool visible = false;
		bool showResult = true;
		int showCalls = 0;
		std::function<void()> activate;
		toybox::standalone::TrayMenuCallbacks menuCallbacks;
	};

	/** Records the one traversal TrayMenu performs. The platform adapters only translate these
		events, so this is the place to prove order, separators and nesting. */
	class RecordingTrayMenuRenderer final : public toybox::standalone::TrayMenuRenderer
	{
	public:
		void addSeparator (void) override
		{
			events.push_back ("sep");
		}

		void addItem (const toybox::standalone::TrayMenuEntry& entry) override
		{
			events.push_back ("item:" + entry.id);
		}

		void beginSubmenu (const toybox::standalone::TrayMenuGroup& group) override
		{
			events.push_back ("begin:" + group.title);
		}

		void endSubmenu (void) override
		{
			events.push_back ("end");
		}

		std::vector<juce::String> events;
	};

	const toybox::standalone::TrayMenuEntry* findTrayEntry (
		const toybox::standalone::TrayMenuModel& model, const juce::String& id)
	{
		for (const auto& group : model)
		{
			for (const auto& entry : group.entries)
			{
				if (entry.id == id)
				{
					return &entry;
				}
			}
		}

		return nullptr;
	}
}

int main (int /*argc*/, char* /*argv*/[])
{
	constexpr double sampleRate = 48000.0;
	constexpr int blockSize = 256;
	constexpr double renderLength = 0.4;		// shorter than the one second fake song

	// the fake backend only looks at the extension, but loadFile() needs a real file
	const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
						  .getChildFile ("toybox_core_test.fake");
	file.replaceWithText ("fake song");

	toybox::PlaybackEngine engine;
	engine.prepare (sampleRate, blockSize);

	// ---------------------------------------------------------------- [1] the port
	std::printf ("[1] loading through the playback port\n");

	juce::String error;
	check (engine.loadFile (file, error), "the fake song loads");
	check (error.isEmpty(), "loading reports no error");

	const auto& tracks = engine.getTracks();
	check (tracks.size() == 3, "the backend reports three tracks");
	check (engine.getChips().size() == 2, "the backend reports two chips");
	check (engine.getTag ("Title") == "Fake Song", "the song tags come through");
	check (near (engine.getDurationSeconds(), 1.0, 1e-9), "the duration fact comes through");
	check (near (engine.getLoopPointSeconds(), 0.5, 1e-9), "the loop point fact comes through");

	bool namesOk = ! tracks.empty();
	for (const auto& track : tracks)
	{
		namesOk = namesOk && track.name.isNotEmpty() && track.groupName.isNotEmpty();
	}
	check (namesOk, "every track carries a name and a group");
	check (tracks.size() > 2 && tracks[0].deviceId == 100 && tracks[2].deviceId == 200,
		   "tracks carry their device and group index");

	{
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
		check (tracks[0].chipIndex == 0 && tracks[1].chipIndex == 0 && tracks[2].chipIndex == 1,
			   "the two tones of the first chip share entry 0, the second chip is entry 1");
	}

	// ---------------------------------------------------------------- [2] the mix
	std::printf ("[2] the mixer over the fake backend\n");
	check (engine.isMixerEnabled(), "the mixer is on by default");

	engine.setLoopCount (1);
	const auto all = renderSeconds (engine, renderLength, sampleRate, blockSize);
	const double expectedAll = kTrackRms * std::sqrt (3.0);
	std::printf ("    three tones: rms %.6f (expected %.6f)\n", all.rms, expectedAll);
	check (near (all.rms, expectedAll, 0.002), "the mixer sums the tracks at unity gain");

	for (int i = 1; i < 3; ++i)
	{
		engine.setTrackMute ((size_t) i, true);
	}
	engine.setPositionSeconds (0.0);
	const auto one = renderSeconds (engine, renderLength, sampleRate, blockSize);
	std::printf ("    one tone:    rms %.6f (expected %.6f)\n", one.rms, kTrackRms);
	check (near (one.rms, kTrackRms, 0.002), "muting two tracks leaves exactly one tone");

	for (int i = 1; i < 3; ++i)
	{
		engine.setTrackMute ((size_t) i, false);
	}
	engine.setTrackSolo (0, true);
	engine.setPositionSeconds (0.0);
	const auto soloed = renderSeconds (engine, renderLength, sampleRate, blockSize);
	engine.setTrackSolo (0, false);
	check (near (soloed.rms, kTrackRms, 0.002), "solo sounds like muting the other tracks");

	// the remaining checks measure one track, so the others are muted while they run
	for (int i = 1; i < 3; ++i)
	{
		engine.setTrackMute ((size_t) i, true);
	}

	engine.setTrackGain (0, 0.5f);
	engine.setPositionSeconds (0.0);
	const auto halved = renderSeconds (engine, renderLength, sampleRate, blockSize);
	engine.setTrackGain (0, 1.0f);
	check (near (halved.rms / kTrackRms, 0.5, 0.01), "gain 0.5 halves the track");

	engine.setTrackPan (0, -1.0f);
	engine.setPositionSeconds (0.0);
	const auto panned = renderSeconds (engine, renderLength, sampleRate, blockSize);
	engine.setTrackPan (0, 0.0f);
	check (panned.peak > 0.1 && panned.rmsRight < 1e-6, "panning hard left silences the right channel");

	for (size_t i = 0; i < tracks.size(); ++i)
	{
		engine.setTrackMute (i, true);
	}
	engine.setPositionSeconds (0.0);
	const auto muted = renderSeconds (engine, renderLength, sampleRate, blockSize);
	check (muted.rms < 1e-9, "muting every track silences the mixer");
	for (size_t i = 0; i < tracks.size(); ++i)
	{
		engine.setTrackMute (i, false);
	}

	// ------------------------------------------------- [3] the volume stages, seek, end
	std::printf ("[3] the two volume stages, seek and the end of the song\n");

	engine.setMixerMasterGain (0.5f);
	engine.setPositionSeconds (0.0);
	const auto masterHalf = renderSeconds (engine, renderLength, sampleRate, blockSize);
	check (near (masterHalf.rms / all.rms, 0.5, 0.01), "the mixer master scales the whole mix");
	const float meterWithMaster = engine.getOutputPeak (0);

	engine.setMasterVolume (0.5f);
	engine.setPositionSeconds (0.0);
	const auto volumeHalf = renderSeconds (engine, renderLength, sampleRate, blockSize);
	check (near (volumeHalf.rms / masterHalf.rms, 0.5, 0.01),
		   "the output volume is a second, independent stage");
	check (std::abs (engine.getOutputPeak (0) - meterWithMaster) < 0.01f,
		   "the master meter shows the mixer level, not the output volume");

	engine.setMasterVolume (1.0f);
	engine.setMixerMasterGain (1.0f);

	engine.setPositionSeconds (0.4);
	check (near (engine.getPositionSeconds(), 0.4, 0.01), "the seek lands where it was asked to");
	check (engine.getTracks().size() > 1
			   && near (engine.getTrackPositionSeconds (1), 0.4, 0.01),
		   "every track sits on the seek target");

	engine.play();
	renderSeconds (engine, 0.8, sampleRate, blockSize);
	check (engine.isFinished(), "the song reports its end");

	// the meters must not freeze at the last level when the transport stops (no block publishes
	// a peak then - render() returns early, so the engine reports silence instead)
	engine.setMixerEnabled (true);
	engine.setPositionSeconds (0.2);
	engine.play();
	renderSeconds (engine, 0.1, sampleRate, blockSize);
	check (engine.getOutputPeak (0) > 0.01f, "the master meter reads a level while it plays");
	check (engine.getTrackPeak (0, 0) > 0.01f, "the track meters read a level while it plays");

	engine.stop();
	renderSeconds (engine, 0.05, sampleRate, blockSize);	// the audio callback keeps running
	check (engine.getOutputPeak (0) == 0.0f, "stopping clears the master meter");
	check (engine.getTrackPeak (0, 0) == 0.0f, "stopping clears the track meters");

	// ---------------------------------- [3b] where a looped playthrough sits in MIDI time
	// The MIDI sequence is built from one pass of the command stream, the engine playing N loops
	// counts across the repeats - so the cursor's coordinate has to be folded back into that
	// pass, or the notes stop when the first one ends while the audio plays on. The fake backend
	// has no loop point, so this is checked as the pure arithmetic it is.
	{
		const auto timeline = toybox::playback::makeSongTimeline (52.0, 30.0, 20.0, 2, 3.0, false);
		check (near (timeline.loopStartSeconds(), 10.0, 1.0e-9), "the test's loop starts at 10 s");
		check (near (toybox::playback::songTimeWithinPass (timeline, 12.0), 12.0, 1.0e-9),
			   "first pass: the song time is the position");
		check (near (toybox::playback::songTimeWithinPass (timeline, 30.0), 30.0, 1.0e-9),
			   "the end of the first pass still maps to itself");
		check (near (toybox::playback::songTimeWithinPass (timeline, 42.0), 22.0, 1.0e-9),
			   "a second pass folds back into the loop region");
		check (near (toybox::playback::songTimeWithinPass (timeline, 52.0), 12.0, 1.0e-9),
			   "and the fade tail is one more pass of the loop");

		// an infinite loop reports single-pass coordinates already: the fold must leave them
		// alone (the jump back is what restarts the notes there)
		const auto forever = toybox::playback::makeSongTimeline (0.0, 30.0, 20.0, 0, 0.0, true);
		check (near (toybox::playback::songTimeWithinPass (forever, 28.0), 28.0, 1.0e-9),
			   "an infinite loop's own coordinate is not folded");

		// no loop point: a position has no other pass to belong to
		const auto once = toybox::playback::makeSongTimeline (10.0, 10.0, 0.0, 1, 0.0, false);
		check (near (toybox::playback::songTimeWithinPass (once, 25.0), 25.0, 1.0e-9),
			   "a song without a loop is passed through");
	}

	// ------------------------------------------- [3c] the pitch-bend scale
	// A 14-bit bend spans whatever range the receiving instrument uses, and nothing in MIDI says
	// which: the same 50 cents is 341 units on a +/- 12 instrument and 2048 on a +/- 2 one. The
	// sequence stores the bend as pitch, and this is the one place that turns it into bytes - so
	// the scale is checked here as the pure function it is, including the "bends off" answer,
	// which is not "centred" but "no message at all".
	{
		using toybox::playback::encodePitchBend;
		check (encodePitchBend (0, 12, true) == 8192, "no bend is the centre value");
		check (encodePitchBend (50, 12, true) == 8192 + 341,
			   "50 cents on a +/- 12 instrument is 341 units");
		check (encodePitchBend (-50, 12, true) == 8192 - 341, "and the same the other way");
		check (encodePitchBend (50, 2, true) == 8192 + 2048,
			   "the same 50 cents on a +/- 2 instrument is six times as many units");
		check (encodePitchBend (1200, 12, true) == 16383, "a full-scale bend saturates, it does not wrap");
		check (encodePitchBend (-1200, 12, true) == 0, "and so does the other end");
		check (encodePitchBend (25, 0, true) == encodePitchBend (25, 1, true),
			   "a range below the encoder's is read as the narrowest");
		check (encodePitchBend (25, 99, true) == encodePitchBend (25, 24, true),
			   "and above it as the widest");
		check (encodePitchBend (50, 12, false) < 0, "with bends off no message is produced at all");
	}

	// ------------------------------------------------- [5] output routing (multi-out)
	std::printf ("[5] output routing\n");

	// The routing checks render into kRoutedBuses buses; the others (up to kOutputBusCount) are
	// simply not handed over, which is exactly how a host reports "this bus is not connected".
	std::vector<std::vector<float>> busBuffersL ((size_t) kRoutedBuses, std::vector<float> ((size_t) blockSize));
	std::vector<std::vector<float>> busBuffersR ((size_t) kRoutedBuses, std::vector<float> ((size_t) blockSize));

	const auto renderBuses = [&] (double seconds)
	{
		std::vector<RenderedBuffer> result ((size_t) kRoutedBuses);
		const int totalSamples = (int) (seconds * sampleRate);
		std::vector<double> sums ((size_t) kRoutedBuses, 0.0);

		toybox::playback::OutputBusBuffers buses[kRoutedBuses];
		for (int bus = 0; bus < kRoutedBuses; ++bus)
		{
			buses[bus] = { busBuffersL[(size_t) bus].data(), busBuffersR[(size_t) bus].data() };
		}

		size_t count = 0;
		while ((int) count < totalSamples)
		{
			engine.render (buses, kRoutedBuses, blockSize);

			for (int i = 0; i < blockSize && (int) count < totalSamples; ++i)
			{
				for (int bus = 0; bus < kRoutedBuses; ++bus)
				{
					const double value = (double) busBuffersL[(size_t) bus][(size_t) i];
					sums[(size_t) bus] += value * value;
					result[(size_t) bus].peak = juce::jmax (result[(size_t) bus].peak, std::abs (value));
				}
				++count;
			}
		}

		for (int bus = 0; bus < kRoutedBuses; ++bus)
		{
			result[(size_t) bus].rms = (count > 0) ? std::sqrt (sums[(size_t) bus] / (double) count) : 0.0;
		}
		return result;
	};

	engine.setMixerEnabled (true);
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto baseline = renderBuses (renderLength);
	check (near (baseline[0].rms, expectedAll, 0.002), "everything on the master path fills the main bus");
	check (baseline[1].rms < 1e-9 && baseline[2].rms < 1e-9, "the other buses stay silent");

	// one track straight to "Out 3/4"
	engine.setTrackOutput (0, 1);
	engine.setPositionSeconds (0.0);
	const auto routed = renderBuses (renderLength);
	std::printf ("    track 1 -> Out 3/4: main %.6f, Out 3/4 %.6f\n", routed[0].rms, routed[1].rms);
	check (near (routed[1].rms, kTrackRms, 0.002), "the direct out carries exactly that one track");
	check (routed[0].rms < expectedAll - 0.01, "and that track left the master mix");
	check (near (std::sqrt (routed[0].rms * routed[0].rms
							+ routed[1].rms * routed[1].rms
							+ routed[2].rms * routed[2].rms),
				 expectedAll, 0.002),
		   "all buses together still equal the untouched mix");
	engine.setTrackOutput (0, toybox::playback::kMasterOutput);

	// the master mix follows the master's own target
	engine.setMasterOutput (2);
	engine.setPositionSeconds (0.0);
	const auto moved = renderBuses (renderLength);
	check (moved[0].rms < 1e-9 && near (moved[2].rms, expectedAll, 0.002),
		   "the master mix moves to the master's target bus");
	engine.setMasterOutput (0);

	// muting the master silences only the master path
	engine.setTrackOutput (0, 1);
	engine.setMasterMuted (true);
	engine.setPositionSeconds (0.0);
	const auto mutedMaster = renderBuses (renderLength);
	check (mutedMaster[0].rms < 1e-9, "a muted master bus is silent");
	check (near (mutedMaster[1].rms, kTrackRms, 0.002), "while the direct out keeps playing");
	check (engine.getOutputPeak (0) == 0.0f, "and the master meter reads zero");
	engine.setMasterMuted (false);
	engine.setTrackOutput (0, toybox::playback::kMasterOutput);

	// a track whose target bus is not connected drops out (bus 5 is not rendered here)
	engine.setTrackOutput (1, 5);
	engine.setPositionSeconds (0.0);
	const auto dropped = renderBuses (renderLength);
	const double expectedRest = kTrackRms * std::sqrt (2.0);	// the two remaining tones
	std::printf ("    track 2 -> an unconnected bus: main %.6f (expected %.6f)\n",
				 dropped[0].rms, expectedRest);
	check (near (dropped[0].rms, expectedRest, 0.002), "a track on an unconnected bus is silent");
	engine.setTrackOutput (1, toybox::playback::kMasterOutput);

	// --------------------------------------- [6] the routing scheme new songs start with
	std::printf ("[6] the default routing scheme\n");

	// spreading applies to the loaded song right away ...
	engine.setDefaultRouting (toybox::playback::DefaultRouting::spreadAcrossBuses);
	check (engine.getTrackOutput (0) == 0, "spread sends track 1 to Out 1/2");
	check (engine.getTrackOutput (1) == 1, "spread sends track 2 to Out 3/4");
	check (engine.getTrackOutput (2) == 2, "spread sends track 3 to Out 5/6");

	// ... and the next song inherits it (loading the same file again = a fresh track list)
	engine.setPositionSeconds (0.0);
	engine.play();
	check (engine.loadFile (file, error), "the song loads again");
	check (engine.getDefaultRouting() == toybox::playback::DefaultRouting::spreadAcrossBuses,
		   "the scheme survived the load");
	check (engine.getTrackOutput (0) == 0 && engine.getTrackOutput (1) == 1,
		   "and the new song starts spread across the buses");

	// switching back to the master scheme applies and sticks the same way
	engine.setDefaultRouting (toybox::playback::DefaultRouting::master);
	check (engine.getTrackOutput (0) == toybox::playback::kMasterOutput,
		   "sending everything to the master applies at once");
	check (engine.loadFile (file, error), "the song loads once more");
	check (engine.getTrackOutput (0) == toybox::playback::kMasterOutput
			   && engine.getTrackOutput (1) == toybox::playback::kMasterOutput,
		   "and the new song starts on the master bus");
	engine.setPositionSeconds (0.0);
	engine.play();

	// -------------------------------------------------------- [4] the mixer switched off
	std::printf ("[4] the mixer switched off (single un-isolated player)\n");

	engine.setMixerEnabled (false);
	engine.setPositionSeconds (0.0);
	engine.play();
	const auto plain = renderSeconds (engine, renderLength, sampleRate, blockSize);
	std::printf ("    plain player: rms %.6f\n", plain.rms);
	check (near (plain.rms, expectedAll, 0.002), "the plain player renders the whole fake song");

	// ------------------------------------------- [5] which argument becomes the startup song
	// The rule behind "double-click a song and it starts playing" is a pure function
	// (playback/StartupSong.h) precisely so it can be checked here. The defect it used to carry -
	// a song whose name contains a space was never recognised, because the raw command line string
	// was split by hand - was one line of it, and nothing could reach it from a test.
	std::printf ("[5] startup arguments\n");

	const auto args = [] (std::initializer_list<const char*> list)
	{
		juce::StringArray array;
		for (const auto* text : list)
		{
			array.add (text);
		}
		return array;
	};
	const auto canOpen = [] (const juce::File& candidate) { return candidate.hasFileExtension (".vgm"); };

	check (toybox::playback::chooseStartupSong (args ({}), canOpen) == juce::File (),
		   "no arguments: there is nothing to open");
	check (toybox::playback::chooseStartupSong (args ({ "--some-option" }), canOpen) == juce::File (),
		   "an option alone is not a song");

	// the case that used to fail: a real file whose name contains spaces
	const auto spacedSong = juce::File::getSpecialLocation (juce::File::tempDirectory)
								.getChildFile ("toybox startup test.vgm");
	spacedSong.replaceWithText ("fake song");

	check (toybox::playback::chooseStartupSong (args ({ spacedSong.getFullPathName().toRawUTF8() }), canOpen) == spacedSong,
		   "a song whose path contains spaces is recognised");
	check (toybox::playback::chooseStartupSong (args ({ "--some-option", spacedSong.getFullPathName().toRawUTF8() }), canOpen) == spacedSong,
		   "an option in front of the song does not hide it");

	const auto otherSong = juce::File::getSpecialLocation (juce::File::tempDirectory)
							   .getChildFile ("toybox startup test 2.vgm");
	otherSong.replaceWithText ("fake song");
	check (toybox::playback::chooseStartupSong (args ({ spacedSong.getFullPathName().toRawUTF8(),
													   otherSong.getFullPathName().toRawUTF8() }), canOpen) == spacedSong,
		   "the first usable argument wins");

	const auto notASong = juce::File::getSpecialLocation (juce::File::tempDirectory)
							  .getChildFile ("toybox startup test.txt");
	notASong.replaceWithText ("not a song");
	check (toybox::playback::chooseStartupSong (args ({ notASong.getFullPathName().toRawUTF8() }), canOpen) == juce::File (),
		   "an existing file the backends cannot open is not a song");
	check (toybox::playback::chooseStartupSong (args ({ "/definitely/missing.vgz" }), canOpen) == juce::File (),
		   "a path that does not exist is not a song");

	spacedSong.deleteFile();
	otherSong.deleteFile();
	notASong.deleteFile();

	// ------------------------------------------- [6] a load must not starve the audio thread
	// The point of splitting a load into buildSong() (outside the lock) and installSong() (inside
	// it): while a song is unpacked and its sound cores start, the audio thread must keep getting
	// the lock. The fake backend is told to take its time - standing in for a .vgz and a dozen
	// chips - and a renderer paces itself like a 1 ms audio callback and counts the blocks it was
	// refused. Measured, not assumed: this is the check that would have caught H-1.
	std::printf ("[6] loading while the audio thread renders\n");

	{
		// The load and the undisturbed window measured below are the same length of time.
		constexpr int kLoadDelayMs = 120;
		toybox::backends::fake::setLoadDelayMilliseconds (kLoadDelayMs);

		toybox::PlaybackEngine engine;
		engine.prepare (sampleRate, blockSize);

		const auto firstSong = juce::File::getSpecialLocation (juce::File::tempDirectory)
								   .getChildFile ("toybox starvation test.fake");
		const auto secondSong = juce::File::getSpecialLocation (juce::File::tempDirectory)
									.getChildFile ("toybox starvation test 2.fake");
		firstSong.replaceWithText ("fake song");
		secondSong.replaceWithText ("fake song");

		juce::String error;
		check (engine.loadFile (firstSong, error), "a slow song loads to begin with");

		std::atomic<bool> stop { false };
		std::atomic<int> rendered { 0 };
		std::thread renderer ([&engine, &stop, &rendered, blockSize]
		{
			std::vector<float> left ((size_t) blockSize), right ((size_t) blockSize);
			toybox::playback::OutputBusBuffers buses[1] = { { left.data(), right.data() } };

			while (! stop.load())
			{
				engine.render (buses, 1, blockSize);
				rendered.fetch_add (1);
				juce::Thread::sleep (1);	// the shape of a real block: one call per millisecond
			}
		});

		juce::Thread::sleep (40);	// let the renderer get going

		// How many blocks this machine renders in the load's own window while nothing is happening.
		// The bar is that baseline rather than a fixed number, because a fixed number only encodes
		// the speed of the machine the check was written on: ">= 50" held on Windows (92-96 blocks in
		// 120 ms) and failed on a macOS runner (20), which said nothing about the engine.
		const int starvedBeforeBaseline = engine.getStarvedBlocks();
		const int renderedBeforeBaseline = rendered.load();
		juce::Thread::sleep (kLoadDelayMs);
		const int baselineBlocks = rendered.load() - renderedBeforeBaseline;
		const int baselineRefused = engine.getStarvedBlocks() - starvedBeforeBaseline;

		const int starvedBefore = engine.getStarvedBlocks();
		const int renderedBefore = rendered.load();

		check (engine.loadFile (secondSong, error), "a second song loads while the first is playing");

		const int refused = engine.getStarvedBlocks() - starvedBefore;
		const int renderedDuring = rendered.load() - renderedBefore;

		stop = true;
		renderer.join();

		std::printf ("    undisturbed: %d blocks in %d ms, %d refused | during the load: %d blocks, %d refused\n",
					 baselineBlocks, kLoadDelayMs, baselineRefused, renderedDuring, refused);

		// the renderer runs, and this window is long enough to mean something
		check (baselineBlocks >= 5, "the renderer runs while nothing else is happening");
		check (baselineRefused == 0, "and nothing is refused while it runs undisturbed");

		// **`refused` is the gate; the call count is only the precondition.**
		//
		// `render` increments `starvedBlocks` on every block whose try-lock failed, so a load that held
		// the lock refuses every call in this window - measured by holding it: 89 calls, 88 refused, one
		// FAIL on the line below. That is the engine's own number, not the machine's.
		//
		// The count cannot see that: the renderer adds to it after calling `render`, whether the call
		// was served or refused. It used to be gated at half the undisturbed rate, and that gate both
		// failed on a 3-core macOS runner (37 blocks undisturbed, 15 during the load, **0 refused** - the
		// VM was busy, the engine was idle) and would have passed the regression above. A threshold that
		// cannot tell those two apart is not a gate.
		//
		// What the count still proves is that the thread ran at all: zero calls means it never reached
		// `render`, which is what a load that joins or parks the audio thread would look like.
		check (renderedDuring > 0, "the audio thread reached render while the load ran");
		check (refused <= 2, "and was almost never refused the lock - the load builds outside it");

		toybox::backends::fake::setLoadDelayMilliseconds (0);
		firstSong.deleteFile();
		secondSong.deleteFile();
	}

	// A negative control for the check above: "nothing was refused" only means something if the
	// counter can move at all. Hammering a locking command from this thread while the renderer
	// keeps rendering is the same mechanism a load used to trigger for its whole duration.
	//
	// It reports, it does not gate. Whether the two threads ever happen to run at the same instant
	// is the machine's decision, not the engine's: the renderer's try-lock has to land inside the
	// few nanoseconds a command holds the lock, and a CI virtual machine is free to run the two
	// threads one after the other for the whole window. Measured on the same commit: 1 attempt and
	// 1 refusal on x64 and on macOS, 468 attempts and not one refusal on a 2-core arm64 runner.
	// A number that says more about the VM than about the engine does not belong in the gate.
	std::printf ("[6b] the starvation counter can actually fire\n");

	{
		toybox::PlaybackEngine engine;
		engine.prepare (sampleRate, blockSize);

		const auto controlSong = juce::File::getSpecialLocation (juce::File::tempDirectory)
									 .getChildFile ("toybox starvation control.fake");
		controlSong.replaceWithText ("fake song");

		juce::String error;
		check (engine.loadFile (controlSong, error), "a song loads for the control");

		std::atomic<bool> stop { false };
		std::atomic<int> attempts { 0 };
		std::thread renderer ([&engine, &stop, &attempts, blockSize]
		{
			std::vector<float> left ((size_t) blockSize), right ((size_t) blockSize);
			toybox::playback::OutputBusBuffers buses[1] = { { left.data(), right.data() } };

			while (! stop.load())
			{
				// Keep the fake song alive. It is exactly one second long, and this renderer outruns
				// it: 256 samples per millisecond is five times real time, and the window below is
				// half a second - the head start alone is enough to run it dry on a loaded runner.
				// Once the song ends, playing goes false and render() short-circuits *before* the
				// lock, so after that every counted attempt would fail to reach it and the numbers
				// printed below would say "nothing was refused" for the wrong reason.
				if (! engine.isPlaying())
				{
					engine.play();		// a finished song restarts from the top
				}

				// Counted before the call, not after it: a refused try-lock bumps the engine's
				// counter from inside render(), and this thread leaves the hammering loop as soon
				// as it sees that - so an attempt counted afterwards can miss the window and read
				// as zero. On the macOS runner it read exactly that, refusal already in hand.
				attempts.fetch_add (1);

				engine.render (buses, 1, blockSize);
				juce::Thread::sleep (1);	// the shape of a real block: one call per millisecond
			}
		});

		juce::Thread::sleep (40);

		// Each call holds the lock for a moment, and this thread spends the rest of the window
		// hammering a command that takes it. The deadline is the way out if the renderer never
		// catches the lock - it is not there to guess an iteration count.
		const int refusedBefore = engine.getStarvedBlocks();
		const int attemptsBefore = attempts.load();
		const auto deadline = juce::Time::getMillisecondCounter() + 500;

		while (engine.getStarvedBlocks() == refusedBefore
			   && juce::Time::getMillisecondCounter() < deadline)
		{
			engine.setChipMuted (0, false);
		}

		const int refused = engine.getStarvedBlocks() - refusedBefore;
		const int attemptsMade = attempts.load() - attemptsBefore;

		stop = true;
		renderer.join();

		std::printf ("    %d render attempts during the hammering, %d refused\n", attemptsMade, refused);
		warn (attemptsMade > 0, "the renderer really did try while the lock was hammered");
		warn (refused > 0, "the counter moves when a command really does hold the lock");

		controlSong.deleteFile();
	}

	// ------------------------------------------------------- [7] the project state
	// What a host saves and restores. The song is part of the state as *data*, so the test's own
	// file is deleted before the restore: a project has to open on a machine that never had it.
	std::printf ("[7] the project state\n");
	{
		toybox::PlaybackEngine source;
		source.prepare (sampleRate, blockSize);

		juce::String stateError;
		check (source.loadFile (file, stateError), "the state test starts from a loaded song");
		const size_t imageSize = source.getSongImage().getSize();

		source.setLoopCount (3);
		source.setFadeSeconds (2.5);
		source.setMasterVolume (0.6f);
		source.setMixerMasterGain (0.7f);
		source.setMasterMuted (true);
		source.setDefaultRouting (toybox::playback::DefaultRouting::spreadAcrossBuses);
		source.setTrackGain (0, 0.5f);
		source.setTrackPan (1, -0.25f);
		source.setTrackMute (2, true);
		source.setTrackSolo (1, true);
		source.setTrackOutput (0, (toybox::playback::OutputTarget) 2);
		source.setTrackMidiChannel (0, 5);
		source.setMasterMidiChannel (9);

		juce::MemoryBlock blob;
		source.writeState (blob);
		const auto* const head = static_cast<const unsigned char*> (blob.getData());
		check (blob.getSize() > 2 && head[0] == 0x1f && head[1] == 0x8b,
			   "the state is a gzip stream, not the old binary XML");

		file.deleteFile();
		check (! file.existsAsFile(), "the song file is gone before the restore");

		toybox::PlaybackEngine restored;
		restored.prepare (sampleRate, blockSize);
		check (restored.readState (blob.getData(), (int) blob.getSize(), stateError),
			   "the state restores into an engine that never saw the file");
		check (restored.isLoaded(), "the song came back from the bytes in the state");
		check (restored.getSongImage().getSize() == imageSize, "the image is byte for byte the same");
		check (restored.getFile().getFileName() == file.getFileName(), "the name came back too");
		check (restored.getTracks().size() == 3, "the track list came back from the song");

		check (restored.getLoopCount() == 3, "the loop count survives");
		check (near (restored.getFadeSeconds(), 2.5, 1e-9), "the fade survives");
		check (near (restored.getMasterVolume(), 0.6, 1e-6), "the output volume survives");
		check (near (restored.getMixerMasterGain(), 0.7, 1e-6), "the mixer master gain survives");
		check (restored.isMasterMuted(), "master mute survives");
		check (restored.getDefaultRouting() == toybox::playback::DefaultRouting::spreadAcrossBuses,
			   "the default routing survives");

		check (near (restored.getTrackGain (0), 0.5, 1e-6), "a track's gain survives");
		check (near (restored.getTrackPan (1), -0.25, 1e-6), "a track's pan survives");
		check (restored.isTrackMuted (2), "a track's mute survives");
		check (restored.isTrackSoloed (1), "a track's solo survives");
		check (restored.getTrackOutput (0) == (toybox::playback::OutputTarget) 2,
			   "a track's output survives");
		check (restored.getTrackMidiChannel (0) == 5, "a track's MIDI channel survives");
		check (restored.getMasterMidiChannel() == 9, "the master MIDI channel survives");

		// A project opens silent: whether the song was playing at save time is an accident of when
		// the host autosaved, so the restored transport is always stopped, at the top.
		check (! restored.isPlaying(), "the project opens stopped, it does not make sound on its own");
		check (near (restored.getPositionSeconds(), 0.0, 1e-9), "with the position at the top");
		check (near (renderSeconds (restored, 0.1, sampleRate, blockSize).rms, 0.0, 1e-9),
			   "and renders silence until Play is pressed");

		// The state spread the tracks across real output buses, and this helper renders the master
		// bus alone. The audible track is the soloed one, and the spread put it on a bus this
		// render never provides - silent by design (mixTracks() silences a target bus that is not
		// connected). Put it back on the master, so the check measures whether Play started the
		// transport rather than where the restored routing sent the sound.
		restored.setTrackOutput (1, toybox::playback::kMasterOutput);

		restored.setMasterMuted (false);	// the state had the master muted
		restored.play();
		check (restored.isPlaying() && renderSeconds (restored, 0.1, sampleRate, blockSize).rms > 0.0,
			   "Play after a restore still starts the song");

		// A state with no song is valid (a project can save an empty instance): the settings come
		// back and nothing is loaded.
		toybox::PlaybackEngine empty;
		empty.prepare (sampleRate, blockSize);
		empty.setLoopCount (2);
		empty.setMixerMasterGain (0.4f);
		juce::MemoryBlock emptyBlob;
		empty.writeState (emptyBlob);

		toybox::PlaybackEngine emptyRestored;
		emptyRestored.prepare (sampleRate, blockSize);
		check (emptyRestored.readState (emptyBlob.getData(), (int) emptyBlob.getSize(), stateError),
			   "an empty state restores");
		check (! emptyRestored.isLoaded() && near (emptyRestored.getMixerMasterGain(), 0.4, 1e-6),
			   "and brings back the settings without inventing a song");
	}

	// ------------------------------------------- [8] what the state refuses to load
	// The old format is not migrated (review §6 H-1): a version 1 XML and the old binary XML are
	// both turned away, and the engine keeps its state rather than guessing.
	std::printf ("[8] what the state refuses\n");
	{
		toybox::PlaybackEngine engineRefusing;
		engineRefusing.prepare (sampleRate, blockSize);

		const char oldFormat[] = "V C 2 !";	// the magic copyXmlToBinary() wrote
		juce::String refusal;
		check (! engineRefusing.readState (oldFormat, (int) sizeof (oldFormat), refusal),
			   "the old binary XML is refused");
		check (refusal.containsIgnoreCase ("incompatible"),
			   "and the message says why, for the status line");

		juce::MemoryBlock versionOneBlob;
		{
			juce::XmlElement versionOne ("VGMToyboxState");
			versionOne.setAttribute ("version", 1);
			versionOne.setAttribute ("file", "/somewhere/else/song.vgm");

			juce::MemoryOutputStream compressed;
			{
				juce::GZIPCompressorOutputStream gzip (compressed, 6, 15 | 16);
				versionOne.writeTo (gzip, juce::XmlElement::TextFormat().singleLine());
				gzip.flush();
			}
			versionOneBlob = compressed.getMemoryBlock();
		}

		juce::String versionRefusal;
		check (! engineRefusing.readState (versionOneBlob.getData(),
										   (int) versionOneBlob.getSize(), versionRefusal),
			   "a well-formed gzip state from version 1 is refused too");
		check (! engineRefusing.isLoaded() && engineRefusing.getTracks().empty(),
			   "and nothing was loaded on the way out");

		// Over the embedding limit the codec leaves the song out rather than writing a state no
		// project file should carry; the name and size stay so the reader can say what happened.
		toybox::playback::SessionState tooBig;
		tooBig.songName = "huge.vgz";
		tooBig.songImage.setSize ((size_t) toybox::playback::kMaxEmbeddedSongBytes + 1, true);

		const juce::MemoryBlock bigBlob = toybox::playback::encodeSessionState (tooBig);
		toybox::playback::SessionState readBack;
		juce::String codecError;
		check (toybox::playback::decodeSessionState (bigBlob.getData(), (int) bigBlob.getSize(),
													 readBack, codecError),
			   "a song over the limit still produces a readable state");
		check (! readBack.songEmbedded && readBack.songImage.getSize() == 0
				   && readBack.songSize == toybox::playback::kMaxEmbeddedSongBytes + 1,
			   "but the song itself is left out, with its name and size kept");
	}

	file.deleteFile();

	// ----------------------------------------------- [9] the settings store (settings/)
	// Read once at startup, written when a value changes, into a folder of its own under the
	// platform's application data directory. The store is pointed at a temporary directory here,
	// before its first use, so a test run cannot touch a developer's real preferences.
	std::printf ("[9] the settings store\n");

	const auto settingsDir = juce::File::getSpecialLocation (juce::File::tempDirectory)
								 .getChildFile ("vgmtoybox-settings-test");
	settingsDir.deleteRecursively();

	check (! settingsDir.isDirectory(), "the test starts out without a settings folder");

   #if JUCE_WINDOWS
	_putenv_s ("VGMTOYBOX_SETTINGS_DIR", settingsDir.getFullPathName().toRawUTF8());
   #else
	setenv ("VGMTOYBOX_SETTINGS_DIR", settingsDir.getFullPathName().toRawUTF8(), 1);
   #endif

	check (toybox::settings::SettingsStore::settingsDirectory() == settingsDir,
		   "the settings folder is the one the environment names");
	check (toybox::settings::SettingsStore::settingsFile().getFileName() == "settings.xml",
		   "and the file inside it is settings.xml");

	auto& settings = toybox::settings::SettingsStore::getInstance();

	check (toybox::settings::SettingsStore::settingsDirectory().isDirectory(),
		   "first use makes the folder (Linux does not always have it yet)");
	check (settings.getThemeMode() == toybox::settings::SettingsStore::ThemeMode::light,
		   "a store without a file reads the defaults");
	check (settings.lastError().isEmpty(),
		   "and a file that is not there yet is not an error");

	settings.setThemeMode (toybox::settings::SettingsStore::ThemeMode::dark);
	check (settings.getThemeMode() == toybox::settings::SettingsStore::ThemeMode::dark,
		   "a theme choice is remembered");
	check (settings.lastError().isEmpty(), "and written on the spot, without complaint");
	check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("dark"),
		   "the file on disk holds the choice");

	check (toybox::settings::SettingsStore::themeModeFromString ("DARK")
			   == toybox::settings::SettingsStore::ThemeMode::dark,
		   "the spelling in the file is case-insensitive");
	check (toybox::settings::SettingsStore::themeModeFromString ("something else")
			   == toybox::settings::SettingsStore::ThemeMode::light,
		   "and an unknown value reads back as the default");

	// The font choice is part of the appearance page. System UI is the default, a custom family
	// is stored alongside its mode, and turning custom off removes the family rather than
	// leaving a value that a later build might accidentally resurrect.
	check (settings.getFontMode() == toybox::settings::SettingsStore::FontMode::systemUI,
		   "the UI font follows the system by default");
	check (settings.getFontFamily().isEmpty(), "and a fresh store names no custom family");
	check (toybox::settings::SettingsStore::fontModeFromString ("CUSTOM")
			   == toybox::settings::SettingsStore::FontMode::custom,
		   "the font mode spelling is case-insensitive");
	check (toybox::settings::SettingsStore::fontModeFromString ("something else")
			   == toybox::settings::SettingsStore::FontMode::systemUI,
		   "and an unknown font mode reads back as the default");

	settings.setFontSelection (toybox::settings::SettingsStore::FontMode::custom, "  Arial  ");
	check (settings.getFontMode() == toybox::settings::SettingsStore::FontMode::custom,
		   "a custom font choice is remembered");
	check (settings.getFontFamily() == "Arial", "with its family trimmed");
	check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("Arial"),
		   "and the family reaches the file");
	check (settings.lastError().isEmpty(), "the font write reports no error");

	settings.setFontSelection (toybox::settings::SettingsStore::FontMode::systemUI, {});
	check (settings.getFontMode() == toybox::settings::SettingsStore::FontMode::systemUI,
		   "switching back to System UI is remembered");
	check (settings.getFontFamily().isEmpty(), "and clears the custom family");
	check (! toybox::settings::SettingsStore::settingsFile().loadFileAsString()
				.contains ("appearance.font.family"),
		   "the family key leaves the file too");

	settings.setFontSelection (toybox::settings::SettingsStore::FontMode::systemUI, {});

	// The standalone's "reuse the running window" switch: default on, and on disk the moment it
	// changes - the next launch reads it before there is a window or a settings page to ask.
	check (settings.getReuseWindow(), "reusing the running window is the default");
	settings.setReuseWindow (false);
	check (! settings.getReuseWindow(), "turning it off is remembered");
	check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("reuseWindow"),
		   "and it reaches the file, not just memory");
	settings.setReuseWindow (true);
	check (settings.getReuseWindow(), "and back on again");

	// The standalone's startup restore: the switch defaults on, and the remembered song is one
	// path in the same file - written when a load succeeds, cleared when the song is closed.
	check (settings.getRestoreLastSong(), "reopening the last song is the default");
	check (settings.getLastSong().getFullPathName().isEmpty(),
		   "and a fresh store remembers no song");

	const auto remembered = settingsDir.getChildFile ("remembered song.vgm");
	settings.setLastSong (remembered);
	check (settings.getLastSong() == remembered,
		   "the remembered song comes back as the file that was stored");
	check (toybox::settings::SettingsStore::settingsFile().loadFileAsString()
			   .contains ("remembered song.vgm"),
		   "with the path in the file, spaces and all");
	check (! settings.getLastSong().existsAsFile(),
		   "a path is kept even while the file is away (a drive may come back)");

	settings.setRestoreLastSong (false);
	check (! settings.getRestoreLastSong(), "the startup switch can be turned off");
	check (settings.lastError().isEmpty(), "and is written without complaint");

	// The MIDI page's two values. The range is the one thing about pitch bend MIDI cannot report,
	// so it is a preference rather than something read from the file; 12 is the default the page
	// recommends. Both ends of the accepted range are the encoder's, not the file's: a hand-edited
	// value outside them must read back clamped, or playback would bend by a different amount than
	// the encoder computed.
	check (settings.getMidiPitchBendRange() == toybox::settings::midi::pitchBendRange,
		   "the bend range defaults to the wide 12 semitones");
	check (settings.getMidiPitchBendEnabled(), "and bends are sent unless told otherwise");
	settings.setMidiPitchBendRange (7);
	check (settings.getMidiPitchBendRange() == 7, "a range is remembered");
	check (toybox::settings::SettingsStore::settingsFile().loadFileAsString()
			   .contains ("midi.pitchBendRange"),
		   "and it reaches the file");
	settings.setMidiPitchBendRange (0);
	check (settings.getMidiPitchBendRange() == toybox::settings::midi::minPitchBendRange,
		   "a range below the encoder's reads back clamped");
	settings.setMidiPitchBendRange (99);
	check (settings.getMidiPitchBendRange() == toybox::settings::midi::maxPitchBendRange,
		   "and so does one above");
	settings.setMidiPitchBendRange (toybox::settings::midi::pitchBendRange);

	settings.setMidiPitchBendEnabled (false);
	check (! settings.getMidiPitchBendEnabled(), "bends can be turned off");
	check (toybox::settings::SettingsStore::settingsFile().loadFileAsString()
			   .contains ("midi.pitchBendEnabled"),
		   "and the switch reaches the file");
	settings.setMidiPitchBendEnabled (true);

	settings.clearLastSong();
	check (settings.getLastSong().getFullPathName().isEmpty(), "closing the song forgets it");
	check (! toybox::settings::SettingsStore::settingsFile().loadFileAsString()
				.contains ("remembered song.vgm"),
		   "and the path leaves the file");

	// A file written by hand - or by an older build - is read as it is, not as what the process
	// happens to hold: "0" is off. The shape matters: JUCE's PropertiesFile reads <VALUE> children,
	// not attributes on the root, and a file it cannot understand is not an error - it simply
	// reads as the defaults, which is exactly how a hand-edited switch would look broken.
	check (toybox::settings::SettingsStore::settingsFile().replaceWithText (
			   "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
			   "<PROPERTIES>\n"
			   "  <VALUE name=\"standalone.reuseWindow\" val=\"0\"/>\n"
			   "  <VALUE name=\"standalone.restoreLastSong\" val=\"0\"/>\n"
			   "  <VALUE name=\"standalone.lastSong\" val=\"/music/hand written.vgm\"/>\n"
			   "  <VALUE name=\"theme.mode\" val=\"dark\"/>\n"
			   "  <VALUE name=\"appearance.font.mode\" val=\"custom\"/>\n"
			   "  <VALUE name=\"appearance.font.family\" val=\"Courier New\"/>\n"
			   "</PROPERTIES>\n"),
		   "a hand-written file can be put there");
	check (settings.reload(), "and it loads");
	check (! settings.getReuseWindow(), "the file that says 0 turns the switch off");
	check (! settings.getRestoreLastSong(), "the startup switch beside it is read too");
	check (settings.getLastSong().getFullPathName()
			   == juce::File ("/music/hand written.vgm").getFullPathName(),
		   "and so is the remembered song");
	check (settings.getThemeMode() == toybox::settings::SettingsStore::ThemeMode::dark,
		   "and the theme beside it is read too");
	check (settings.getFontMode() == toybox::settings::SettingsStore::FontMode::custom,
		   "and the custom font mode is read too");
	check (settings.getFontFamily() == "Courier New", "with the family it names");

	// A file someone broke by hand: it must be reported rather than thrown, and the store must
	// come through it still usable. Reading once is the contract, so reading again is the only
	// way to reach this from a running process - which is what reload() is there for.
	check (toybox::settings::SettingsStore::settingsFile().replaceWithText ("this is not xml <<<"),
		   "a broken file can be put there for the check");
	check (! settings.reload(), "a corrupt file fails to load");
	check (settings.lastError().isNotEmpty(), "and the failure is reported, not swallowed");

	check (settings.resetToDefaults(), "restoring the defaults rewrites the file");
	check (settings.getThemeMode() == toybox::settings::SettingsStore::ThemeMode::light,
		   "and puts the theme back");
	check (settings.getFontMode() == toybox::settings::SettingsStore::FontMode::systemUI,
		   "and puts the font back to System UI");
	check (settings.getFontFamily().isEmpty(), "and forgets the custom family");
	check (settings.getRestoreLastSong(), "and turns the startup restore back on");
	check (settings.getMidiPitchBendRange() == toybox::settings::midi::pitchBendRange,
		   "and puts the bend range back to 12");
	check (settings.getMidiPitchBendEnabled(), "and bends back on");
	check (settings.getLastSong().getFullPathName().isEmpty(),
		   "and forgets the remembered song, like every other stored value");

	// The tray switch: off by default, because hiding the window is a behaviour the user has
	// to ask for - and written under a key of its own the moment it changes.
	check (! settings.getCloseToTray(), "the tray switch is off by default");
	settings.setCloseToTray (true);
	check (settings.getCloseToTray(), "turning it on is remembered");
	check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("closeToTray"),
		   "and reaches the file, not just memory");
	check (settings.resetToDefaults(), "restoring the defaults rewrites the file again");
	check (! settings.getCloseToTray(), "and puts the tray switch back off");

	// The oscilloscope page's display preferences live in the same application-level file, and
	// the keyboard's redraw rate kept its value under a name of its own when the oscilloscope
	// got one (design doc §4.9): `keyboard.refreshHz`, no compatibility read of `ui.refreshHz`.
	{
		using namespace toybox::settings;

		check (settings.getKeyboardRefreshHz() == keyboard::defaultRefreshHz,
			   "the keyboard refresh rate defaults to 15 Hz");
		check (settings.getScopeColumns() == scope::defaultColumns,
			   "scope.columns defaults to automatic (0)");
		check (settings.getScopeWindowMs() == scope::defaultWindowMs,
			   "scope.windowMs defaults to 33 ms");
		check (settings.getScopeTrigger() == toybox::playback::scope::TriggerMode::peak,
			   "scope.trigger defaults to peak");
		check (settings.getScopeColorMode() == toybox::playback::ColorMode::track
				   && settings.getScopeColorMode() == color::defaultMode,
			   "scope.colorMode defaults to one colour per channel (track)");
		check (settings.getKeyboardColorMode() == color::defaultMode
				   && color::defaultMode == toybox::playback::ColorMode::track,
			   "keyboard.colorMode defaults to the same shared mode (track)");
		check (settings.getScopeRefreshHz() == scope::defaultRefreshHz,
			   "scope.refreshHz defaults to 30 Hz");
		check (settings.getScopeRemoveDc(), "scope.removeDc defaults on");
		check (! settings.getScopeNormalise(), "scope.normalise defaults off");
		check (settings.getScopeMutedDisplay() == toybox::playback::scope::MutedDisplayMode::zero,
			   "scope.mutedDisplay defaults to zero (flat line)");
		check (settings.getScopeWindowWheelStep() == scope::defaultWheelStepPercent,
			   "scope.windowWheelStep defaults to 25 percent");
		check (settings.getScopeAmplitudeWheelStep() == scope::defaultWheelStepPercent,
			   "scope.amplitudeWheelStep defaults to 25 percent");
		check (settings.getScopeMaxAmplitudeZoom() == scope::defaultMaxAmplitudeZoom,
			   "scope.maxAmplitudeZoom defaults to 32x");

		const auto* windowSetting = numericSetting ("scope.windowMs");
		const auto* windowStepSetting = numericSetting ("scope.windowWheelStep");
		const auto* amplitudeStepSetting = numericSetting ("scope.amplitudeWheelStep");
		const auto* maxAmplitudeSetting = numericSetting ("scope.maxAmplitudeZoom");
		const auto* scopeRateSetting = numericSetting ("scope.refreshHz");
		const auto* keyboardRateSetting = numericSetting ("keyboard.refreshHz");
		check (windowSetting != nullptr && juce::String (windowSetting->suffix) == " ms",
			   "scope.windowMs carries the ms suffix in the numeric settings table");
		check (windowStepSetting != nullptr && juce::String (windowStepSetting->suffix) == " %"
				   && windowStepSetting->minimum == scope::minWheelStepPercent
				   && windowStepSetting->maximum == scope::maxWheelStepPercent
				   && windowStepSetting->step == scope::wheelStepPercentStep,
			   "scope.windowWheelStep is a 5..100 percent slider with step 5 and a % suffix");
		check (amplitudeStepSetting != nullptr && juce::String (amplitudeStepSetting->suffix) == " %"
				   && amplitudeStepSetting->minimum == scope::minWheelStepPercent
				   && amplitudeStepSetting->maximum == scope::maxWheelStepPercent
				   && amplitudeStepSetting->step == scope::wheelStepPercentStep,
			   "scope.amplitudeWheelStep is a 5..100 percent slider with step 5 and a % suffix");
		const juce::String timesSuffix = juce::String::charToString ((juce::juce_wchar) 0x00D7);
		check (maxAmplitudeSetting != nullptr
				   && juce::String::fromUTF8 (maxAmplitudeSetting->suffix) == timesSuffix
				   && maxAmplitudeSetting->minimum == scope::minMaxAmplitudeZoom
				   && maxAmplitudeSetting->maximum == scope::maxMaxAmplitudeZoom
				   && maxAmplitudeSetting->step == scope::maxAmplitudeZoomStep
				   && maxAmplitudeSetting->defaultValue == scope::defaultMaxAmplitudeZoom,
			   "scope.maxAmplitudeZoom is a 1..64 slider with step 1, default 32 and a multiplication suffix");
		check (scopeRateSetting != nullptr && juce::String (scopeRateSetting->suffix) == " Hz",
			   "scope.refreshHz carries the Hz suffix");
		check (keyboardRateSetting != nullptr && juce::String (keyboardRateSetting->suffix) == " Hz",
			   "keyboard.refreshHz carries the Hz suffix");

		settings.setKeyboardRefreshHz (40);
		check (settings.getKeyboardRefreshHz() == 40, "the keyboard refresh rate round-trips");
		check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("keyboard.refreshHz")
				   && ! toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("ui.refreshHz"),
			   "and is stored under keyboard.refreshHz, not the old ui.refreshHz key");
		settings.setKeyboardRefreshHz (500);
		check (settings.getKeyboardRefreshHz() == keyboard::maxRefreshHz,
			   "the keyboard refresh rate clamps above 60 Hz");
		settings.setKeyboardRefreshHz (-5);
		check (settings.getKeyboardRefreshHz() == keyboard::minRefreshHz,
			   "and below 10 Hz");

		settings.setScopeColumns (3);
		check (settings.getScopeColumns() == 3, "scope.columns round-trips");
		settings.setScopeColumns (9);
		check (settings.getScopeColumns() == scope::maxColumns, "scope.columns clamps to 5");
		settings.setScopeColumns (-1);
		check (settings.getScopeColumns() == 0, "and negatives clamp to automatic");

		settings.setScopeWindowMs (80);
		check (settings.getScopeWindowMs() == 80, "scope.windowMs round-trips");
		check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("scope.windowMs"),
			   "scope.windowMs reaches the file");
		settings.setScopeWindowMs (500);
		check (settings.getScopeWindowMs() == scope::maxWindowMs, "scope.windowMs clamps to 100 ms");
		settings.setScopeWindowMs (-1);
		check (settings.getScopeWindowMs() == scope::minWindowMs, "and to 10 ms below");

		settings.setScopeRefreshHz (45);
		check (settings.getScopeRefreshHz() == 45, "scope.refreshHz round-trips");
		settings.setScopeRefreshHz (500);
		check (settings.getScopeRefreshHz() == scope::maxRefreshHz, "scope.refreshHz clamps to 60 Hz");
		settings.setScopeRefreshHz (0);
		check (settings.getScopeRefreshHz() == scope::minRefreshHz, "and to 10 Hz below");

		settings.setScopeTrigger (toybox::playback::scope::TriggerMode::off);
		check (settings.getScopeTrigger() == toybox::playback::scope::TriggerMode::off,
			   "scope.trigger round-trips");
		settings.setScopeColorMode (toybox::playback::ColorMode::track);
		check (settings.getScopeColorMode() == toybox::playback::ColorMode::track,
			   "scope.colorMode round-trips");

		// The keyboard has its own colour mode (design doc D2): every value round-trips, reaches
		// the file under keyboard.colorMode, and neither setting moves when the other changes.
		for (const auto mode : { toybox::playback::ColorMode::family,
								 toybox::playback::ColorMode::chip,
								 toybox::playback::ColorMode::single,
								 toybox::playback::ColorMode::track })
		{
			settings.setKeyboardColorMode (mode);
			check (settings.getKeyboardColorMode() == mode, "keyboard.colorMode round-trips every mode");
			check (settings.getScopeColorMode() == toybox::playback::ColorMode::track,
				   "changing keyboard.colorMode leaves scope.colorMode alone");
		}

		settings.setKeyboardColorMode (toybox::playback::ColorMode::chip);
		check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("keyboard.colorMode"),
			   "keyboard.colorMode reaches the file under its own key");
		settings.setScopeColorMode (toybox::playback::ColorMode::family);
		check (settings.getScopeColorMode() == toybox::playback::ColorMode::family
				   && settings.getKeyboardColorMode() == toybox::playback::ColorMode::chip,
			   "changing scope.colorMode leaves keyboard.colorMode alone");

		// The mixer has its own colour mode (design doc D5): default `track`, independent of the
		// scope's and keyboard's, and stored under its own key.
		check (settings.getMixerColorMode() == color::defaultMode,
			   "mixer.colorMode defaults to the shared mode (track)");
		for (const auto mode : { toybox::playback::ColorMode::family,
								 toybox::playback::ColorMode::chip,
								 toybox::playback::ColorMode::single,
								 toybox::playback::ColorMode::track })
		{
			settings.setMixerColorMode (mode);
			check (settings.getMixerColorMode() == mode, "mixer.colorMode round-trips every mode");
			check (settings.getScopeColorMode() == toybox::playback::ColorMode::family
					   && settings.getKeyboardColorMode() == toybox::playback::ColorMode::chip,
				   "changing mixer.colorMode leaves the scope and keyboard modes alone");
		}
		settings.setMixerColorMode (toybox::playback::ColorMode::family);
		check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("mixer.colorMode"),
			   "mixer.colorMode reaches the file under its own key");

		// The peak-hold line's two settings: defaults, bounds, step and suffix come from the
		// numeric table and SettingsDefaults.h::mixer.
		check (settings.getMixerPeakHoldMs() == mixer::defaultPeakHoldMs,
			   "mixer.peakHoldMs defaults to 1000 ms");
		check (settings.getMixerPeakFallDbPerSec() == mixer::defaultPeakFallDbPerSec,
			   "mixer.peakFallDbPerSec defaults to 24 dB/s");
		const auto* peakHoldSetting = numericSetting ("mixer.peakHoldMs");
		const auto* peakFallSetting = numericSetting ("mixer.peakFallDbPerSec");
		check (peakHoldSetting != nullptr && juce::String (peakHoldSetting->suffix) == " ms"
				   && peakHoldSetting->minimum == mixer::minPeakHoldMs
				   && peakHoldSetting->maximum == mixer::maxPeakHoldMs
				   && peakHoldSetting->step == mixer::peakHoldStepMs
				   && peakHoldSetting->defaultValue == mixer::defaultPeakHoldMs,
			   "mixer.peakHoldMs is a 0..3000 ms slider with step 100 and an ms suffix");
		check (peakFallSetting != nullptr && juce::String (peakFallSetting->suffix) == " dB/s"
				   && peakFallSetting->minimum == mixer::minPeakFallDbPerSec
				   && peakFallSetting->maximum == mixer::maxPeakFallDbPerSec
				   && peakFallSetting->step == mixer::peakFallStepDbPerSec
				   && peakFallSetting->defaultValue == mixer::defaultPeakFallDbPerSec,
			   "mixer.peakFallDbPerSec is a 6..120 dB/s slider with step 6 and a dB/s suffix");
		settings.setMixerPeakHoldMs (400);
		check (settings.getMixerPeakHoldMs() == 400, "mixer.peakHoldMs round-trips");
		check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("mixer.peakHoldMs"),
			   "mixer.peakHoldMs reaches the file");
		settings.setMixerPeakHoldMs (9999);
		check (settings.getMixerPeakHoldMs() == mixer::maxPeakHoldMs, "mixer.peakHoldMs clamps to 3000 ms");
		settings.setMixerPeakHoldMs (-1);
		check (settings.getMixerPeakHoldMs() == mixer::minPeakHoldMs, "and to 0 ms below");
		settings.setMixerPeakFallDbPerSec (60);
		check (settings.getMixerPeakFallDbPerSec() == 60, "mixer.peakFallDbPerSec round-trips");
		check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("mixer.peakFallDbPerSec"),
			   "mixer.peakFallDbPerSec reaches the file");
		settings.setMixerPeakFallDbPerSec (500);
		check (settings.getMixerPeakFallDbPerSec() == mixer::maxPeakFallDbPerSec,
			   "mixer.peakFallDbPerSec clamps to 120 dB/s");
		settings.setMixerPeakFallDbPerSec (1);
		check (settings.getMixerPeakFallDbPerSec() == mixer::minPeakFallDbPerSec,
			   "and to 6 dB/s below");

		settings.setScopeRemoveDc (false);
		check (! settings.getScopeRemoveDc(), "scope.removeDc round-trips");
		settings.setScopeNormalise (true);
		check (settings.getScopeNormalise(), "scope.normalise round-trips");

		settings.setScopeMutedDisplay (toybox::playback::scope::MutedDisplayMode::freeze);
		check (settings.getScopeMutedDisplay() == toybox::playback::scope::MutedDisplayMode::freeze,
			   "scope.mutedDisplay round-trips freeze");
		check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("scope.mutedDisplay"),
			   "scope.mutedDisplay reaches the file");

		settings.setScopeWindowWheelStep (40);
		check (settings.getScopeWindowWheelStep() == 40, "scope.windowWheelStep round-trips");
		check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("scope.windowWheelStep"),
			   "scope.windowWheelStep reaches the file");
		settings.setScopeWindowWheelStep (500);
		check (settings.getScopeWindowWheelStep() == scope::maxWheelStepPercent,
			   "scope.windowWheelStep clamps to 100 percent");
		settings.setScopeWindowWheelStep (0);
		check (settings.getScopeWindowWheelStep() == scope::minWheelStepPercent,
			   "and to 5 percent below");

		settings.setScopeAmplitudeWheelStep (15);
		check (settings.getScopeAmplitudeWheelStep() == 15, "scope.amplitudeWheelStep round-trips");
		settings.setScopeAmplitudeWheelStep (1000);
		check (settings.getScopeAmplitudeWheelStep() == scope::maxWheelStepPercent,
			   "scope.amplitudeWheelStep clamps to 100 percent");
		settings.setScopeAmplitudeWheelStep (1);
		check (settings.getScopeAmplitudeWheelStep() == scope::minWheelStepPercent,
			   "and to 5 percent below");

		settings.setScopeMaxAmplitudeZoom (12);
		check (settings.getScopeMaxAmplitudeZoom() == 12, "scope.maxAmplitudeZoom round-trips");
		check (toybox::settings::SettingsStore::settingsFile().loadFileAsString().contains ("scope.maxAmplitudeZoom"),
			   "scope.maxAmplitudeZoom reaches the file");
		settings.setScopeMaxAmplitudeZoom (500);
		check (settings.getScopeMaxAmplitudeZoom() == scope::maxMaxAmplitudeZoom,
			   "scope.maxAmplitudeZoom clamps to 64x");
		settings.setScopeMaxAmplitudeZoom (0);
		check (settings.getScopeMaxAmplitudeZoom() == scope::minMaxAmplitudeZoom,
			   "and to 1x below");
	}

	{
		using Settings = toybox::settings::SettingsStore;
		using TriggerMode = toybox::playback::scope::TriggerMode;
		using ColorMode = toybox::playback::ColorMode;

		check (Settings::triggerModeFromString ("rising") == TriggerMode::rising
				   && Settings::triggerModeFromString ("off") == TriggerMode::off
				   && Settings::triggerModeFromString ("peak") == TriggerMode::peak,
			   "every stored trigger spelling reads back");
		check (Settings::triggerModeFromString ("something else") == TriggerMode::peak,
			   "an unknown trigger spelling falls back to peak");
		check (Settings::toString (TriggerMode::rising) == "rising"
				   && Settings::toString (TriggerMode::off) == "off"
				   && Settings::toString (TriggerMode::peak) == "peak",
			   "the trigger writes its readable spelling");

		check (Settings::colorModeFromString ("chip") == ColorMode::chip
				   && Settings::colorModeFromString ("single") == ColorMode::single
				   && Settings::colorModeFromString ("track") == ColorMode::track
				   && Settings::colorModeFromString ("family") == ColorMode::family,
			   "every stored colour-mode spelling reads back");
		check (Settings::colorModeFromString ("something else") == toybox::settings::color::defaultMode
				   && Settings::colorModeFromString ("") == toybox::settings::color::defaultMode,
			   "an unknown or empty colour mode falls back to the shared default (track)");
		check (Settings::toString (toybox::settings::color::defaultMode) == "track",
			   "the shared colour-mode default still writes the track spelling");
		check (Settings::toString (ColorMode::chip) == "chip"
				   && Settings::toString (ColorMode::single) == "single"
				   && Settings::toString (ColorMode::track) == "track"
				   && Settings::toString (ColorMode::family) == "family",
			   "the colour mode writes its readable spelling");

		using MutedDisplayMode = toybox::playback::scope::MutedDisplayMode;
		check (Settings::mutedDisplayFromString ("zero") == MutedDisplayMode::zero
				   && Settings::mutedDisplayFromString ("freeze") == MutedDisplayMode::freeze,
			   "every stored muted-display spelling reads back");
		check (Settings::mutedDisplayFromString ("something else") == MutedDisplayMode::zero
				   && Settings::mutedDisplayFromString ("") == MutedDisplayMode::zero,
			   "an unknown or empty muted-display spelling falls back to zero");
		check (Settings::toString (MutedDisplayMode::zero) == "zero"
				   && Settings::toString (MutedDisplayMode::freeze) == "freeze",
			   "the muted-display mode writes its readable spelling");
	}

	// A hand-edited file with invalid oscilloscope values: out-of-range numbers clamp on read,
	// invalid enum spellings fall back to their defaults, and the old `ui.refreshHz` key is not
	// read at all (the keyboard rate therefore comes out at the minimum its own key is clamped to).
	{
		using TriggerMode = toybox::playback::scope::TriggerMode;
		using ColorMode = toybox::playback::ColorMode;

		check (toybox::settings::SettingsStore::settingsFile().replaceWithText (
				   "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
				   "<PROPERTIES>\n"
				   "  <VALUE name=\"scope.trigger\" val=\"bogus\"/>\n"
				   "  <VALUE name=\"scope.colorMode\" val=\"bogus\"/>\n"
				   "  <VALUE name=\"keyboard.colorMode\" val=\"bogus\"/>\n"
				   "  <VALUE name=\"mixer.colorMode\" val=\"bogus\"/>\n"
				   "  <VALUE name=\"mixer.peakHoldMs\" val=\"9999\"/>\n"
				   "  <VALUE name=\"mixer.peakFallDbPerSec\" val=\"1\"/>\n"
				   "  <VALUE name=\"scope.columns\" val=\"99\"/>\n"
				   "  <VALUE name=\"scope.windowMs\" val=\"999\"/>\n"
				   "  <VALUE name=\"scope.refreshHz\" val=\"1\"/>\n"
				   "  <VALUE name=\"scope.mutedDisplay\" val=\"bogus\"/>\n"
				   "  <VALUE name=\"scope.windowWheelStep\" val=\"999\"/>\n"
				   "  <VALUE name=\"scope.amplitudeWheelStep\" val=\"1\"/>\n"
				   "  <VALUE name=\"scope.maxAmplitudeZoom\" val=\"999\"/>\n"
				   "  <VALUE name=\"keyboard.refreshHz\" val=\"1\"/>\n"
				   "  <VALUE name=\"ui.refreshHz\" val=\"55\"/>\n"
				   "</PROPERTIES>\n"),
			   "a hand-written file with invalid oscilloscope values can be put there");
		check (settings.reload(), "and it loads");
		check (settings.getScopeTrigger() == TriggerMode::peak
				   && settings.getScopeColorMode() == ColorMode::track
				   && settings.getKeyboardColorMode() == ColorMode::track,
			   "invalid stored enum spellings fall back to peak and track");
		check (settings.getKeyboardColorMode() == toybox::settings::color::defaultMode,
			   "an invalid stored keyboard colour mode falls back to the shared default");
		check (settings.getMixerColorMode() == toybox::settings::color::defaultMode,
			   "an invalid stored mixer colour mode falls back to the shared default");
		check (settings.getMixerPeakHoldMs() == toybox::settings::mixer::maxPeakHoldMs
				   && settings.getMixerPeakFallDbPerSec() == toybox::settings::mixer::minPeakFallDbPerSec,
			   "out-of-range stored mixer peak settings clamp on read");
		check (settings.getScopeMutedDisplay() == toybox::playback::scope::MutedDisplayMode::zero,
			   "an invalid stored muted-display spelling falls back to zero");
		check (settings.getScopeColumns() == toybox::settings::scope::maxColumns
				   && settings.getScopeWindowMs() == toybox::settings::scope::maxWindowMs
				   && settings.getScopeRefreshHz() == toybox::settings::scope::minRefreshHz
				   && settings.getScopeWindowWheelStep() == toybox::settings::scope::maxWheelStepPercent
				   && settings.getScopeAmplitudeWheelStep() == toybox::settings::scope::minWheelStepPercent
				   && settings.getScopeMaxAmplitudeZoom() == toybox::settings::scope::maxMaxAmplitudeZoom,
			   "out-of-range stored oscilloscope numbers clamp on read");
		check (settings.getKeyboardRefreshHz() == toybox::settings::keyboard::minRefreshHz,
			   "the old ui.refreshHz key is ignored; the keyboard rate comes from keyboard.refreshHz");
	}

	check (settings.resetToDefaults(), "the scope checks leave the store at its defaults");
	check (settings.getKeyboardColorMode() == toybox::settings::color::defaultMode
			   && settings.getScopeColorMode() == toybox::settings::color::defaultMode
			   && settings.getMixerColorMode() == toybox::settings::color::defaultMode,
		   "resetToDefaults puts all colour modes back to the shared default");
	check (settings.getMixerPeakHoldMs() == toybox::settings::mixer::defaultPeakHoldMs
			   && settings.getMixerPeakFallDbPerSec() == toybox::settings::mixer::defaultPeakFallDbPerSec,
		   "resetToDefaults puts both mixer peak settings back to their defaults");

	// The oscilloscope's new keys are complete in both built-in packs. Switching to Simplified
	// Chinese must leave zero English keys missing (the count the Language page reports), and
	// every new key must translate to something other than itself.
	{
		auto& languages = toybox::i18n::LanguageManager::getInstance();
		check (languages.selectById ("builtin:zh-Hans"), "the built-in Chinese pack can be selected");
		check (languages.getCurrentMissingKeyCount() == 0,
			   "the Chinese pack translates every English key (no oscilloscope key missing)");

		const char* const scopeKeys[] =
		{
			"visualiser.scopeNoSong", "visualiser.scopeNoTracks", "visualiser.scopeMixerOff",
			"visualiser.scopeMixLabel", "oscilloscope.settingsTooltip", "settings.oscilloscope",
			"settings.oscilloscope.explanation", "settings.oscilloscope.columns",
			"settings.oscilloscope.columnsAuto", "settings.oscilloscope.windowMs",
			"settings.oscilloscope.trigger", "settings.oscilloscope.trigger.peak",
			"settings.oscilloscope.trigger.rising", "settings.oscilloscope.trigger.off",
			"settings.oscilloscope.colorMode",
			"settings.colorMode.family", "settings.colorMode.chip", "settings.colorMode.single",
			"settings.colorMode.track",
			"settings.keyboard.colorMode", "settings.keyboard.colorModeTooltip",
			"settings.oscilloscope.refreshHz",
			"settings.oscilloscope.refreshHzTooltip", "settings.oscilloscope.removeDc",
			"settings.oscilloscope.removeDcHint", "settings.oscilloscope.normalise",
			"settings.oscilloscope.normaliseHint",
			"settings.oscilloscope.windowWheelStep", "settings.oscilloscope.windowWheelStepTooltip",
			"settings.oscilloscope.amplitudeWheelStep", "settings.oscilloscope.amplitudeWheelStepTooltip",
			"settings.oscilloscope.maxAmplitudeZoom", "settings.oscilloscope.maxAmplitudeZoomTooltip",
			"settings.oscilloscope.mutedDisplay", "settings.oscilloscope.mutedDisplay.zero",
			"settings.oscilloscope.mutedDisplay.freeze", "settings.oscilloscope.mutedDisplayHint",
			"settings.mixer", "settings.mixer.explanation", "settings.mixer.colorMode",
			"settings.mixer.colorModeTooltip", "settings.mixer.peakHold",
			"settings.mixer.peakHoldTooltip", "settings.mixer.peakFall",
			"settings.mixer.peakFallTooltip", "settings.mixer.hint",
			"visualiser.scopeNormalised", "visualiser.scopeReadoutHint"
		};

		bool allTranslated = true;

		for (const char* key : scopeKeys)
		{
			const auto text = languages.translate (key);
			allTranslated = allTranslated && text.isNotEmpty() && text != key;
		}

		check (allTranslated, "every oscilloscope key has a Chinese translation");
		check (languages.selectById ("builtin:en"), "and the built-in English pack is selected again");
		check (languages.getCurrentMissingKeyCount() == 0, "the English pack is complete by definition");
	}

	// ------------------------------------------------- [9b] the tray close policy
	// The part of the feature that can strand a user: does a close hide the window, and does the
	// icon always come with a way back? Driven against a fake icon, so it runs on any machine.
	std::printf ("\n[9b] the tray and what a close does\n");

	// The tray labels go through the language manager, whose default is the system language.
	// Pin it to English so the expected labels below do not depend on the test machine - the
	// settings folder is already the temporary one, so this writes nothing outside it.
	toybox::i18n::LanguageManager::getInstance().selectById ("builtin:en");

	settings.setCloseToTray (false);

	// With the switch off, a close must behave exactly as it did before the tray existed: no
	// hidden window and no icon left behind.
	{
		auto offIcon = std::make_unique<FakeTrayIcon>();
		auto* off = offIcon.get();
		int offHides = 0;

		toybox::standalone::TrayController offTray (
			engine,
			settings,
			[&] { ++offHides; },
			[] {},
			[] {},
			[&] { return std::unique_ptr<toybox::standalone::TrayIconPresenter> (std::move (offIcon)); });

		check (! offTray.closeRequested(), "switch off lets the close quit");
		check (offHides == 0, "without hiding the window");
		check (off->showCalls == 0 && ! off->visible, "and without creating an icon");
	}

	settings.setCloseToTray (true);

	auto fakeIcon = std::make_unique<FakeTrayIcon>();
	auto* icon = fakeIcon.get();
	int hides = 0;
	int shows = 0;
	int quits = 0;

	toybox::standalone::TrayController tray (
		engine,
		settings,
		[&] { ++hides; },
		[&] { ++shows; },
		[&] { ++quits; },
		[&] { return std::unique_ptr<toybox::standalone::TrayIconPresenter> (std::move (fakeIcon)); });

	check (tray.closeRequested(), "with the switch on, a close is swallowed");
	check (tray.isIconVisible() && icon->visible, "and the icon is put up");
	check (hides == 1, "while the window is hidden, not closed");

	check (tray.closeRequested() && hides == 2, "a second close stays in the tray");
	check (tray.isIconVisible(), "without putting a second icon up");
	check (icon->showCalls == 1, "and without asking the presenter to show it again");

	check (icon->activate != nullptr, "the icon was given a way to bring the window back");
	icon->activate();
	check (shows == 1, "and a left click runs it");
	check (tray.isIconVisible(), "the icon stays: the application is still running");

	// The menu. Transport rows follow the engine; the ticks follow the two settings that have
	// more than one possible value.
	engine.setLoopCount (2);
	engine.setFadeSeconds (3.0);
	engine.pause();
	check (engine.isPaused(), "pause is a state of the engine, not of one window");

	const auto& menu = tray.getMenu();
	check (icon->menuCallbacks.build != nullptr && icon->menuCallbacks.invoke != nullptr,
		   "the controller handed the presenter its menu callbacks");

	// Build through the presenter callback, not getMenu(): this is the path a right-click takes.
	auto model = icon->menuCallbacks.build();

	const auto* play = findTrayEntry (model, "tray.play");
	const auto* stop = findTrayEntry (model, "tray.stop");
	check (play != nullptr && play->label == "Play", "a paused engine shows Play");
	check (stop != nullptr && stop->enabled, "Stop is enabled for a loaded song");
	check (findTrayEntry (model, "tray.loop.2") != nullptr
			   && findTrayEntry (model, "tray.loop.2")->ticked,
		   "the loop menu ticks the count in force");
	check (findTrayEntry (model, "tray.fade.3") != nullptr
			   && findTrayEntry (model, "tray.fade.3")->ticked,
		   "and the fade menu ticks the duration in force");

	check (toybox::transport::loopPresetIndex (0) == 3, "loop forever has its own row");
	check (toybox::transport::fadePresetIndex (7.9) == 4,
		   "a fade between presets picks the nearest row, not a threshold table");

	check (icon->menuCallbacks.invoke ("tray.show"), "Show Window runs from the menu");
	check (shows == 2, "and reaches the same callback as a left click");

	// The single renderer pass must replace the three hand-written traversals: order, automatic
	// submenu separators and per-entry separators all come from here.
	{
		RecordingTrayMenuRenderer renderer;
		toybox::standalone::renderTrayMenu (model, renderer);

		const std::vector<juce::String> expected
		{
			"item:tray.show", "sep", "item:tray.play", "item:tray.stop", "sep",
			"begin:Loop", "item:tray.loop.1", "item:tray.loop.2", "item:tray.loop.3",
			"item:tray.loop.forever", "end",
			"sep", "begin:Fade", "item:tray.fade.0", "item:tray.fade.1", "item:tray.fade.3",
			"item:tray.fade.5", "item:tray.fade.10", "end",
			"sep", "item:tray.quit"
		};

		check (renderer.events == expected, "one traversal emits the expected menu");
	}

	// A non-preset fade restored from an old session used to leave the tray menu with no tick;
	// the nearest row now matches what the transport panel shows.
	engine.setFadeSeconds (2.5);
	model = menu.build();
	check (findTrayEntry (model, "tray.fade.3") != nullptr
			   && findTrayEntry (model, "tray.fade.3")->ticked,
		   "a non-preset fade ticks the nearest row");
	check (findTrayEntry (model, "tray.fade.1") != nullptr
			   && ! findTrayEntry (model, "tray.fade.1")->ticked,
		   "and only one fade row is ticked");

	engine.setLoopCount (5);
	model = menu.build();
	check (findTrayEntry (model, "tray.loop.3") != nullptr
			   && findTrayEntry (model, "tray.loop.3")->ticked,
		   "an out-of-range loop count still ticks one row");

	engine.setLoopCount (2);
	engine.setFadeSeconds (3.0);
	model = menu.build();

	// The icon/tick split is a model invariant, not something each platform adapter happens to
	// get right: command rows carry a glyph, submenu rows use the native check mark.
	for (const auto& group : model)
	{
		for (const auto& entry : group.entries)
		{
			check (! (entry.ticked && entry.icon != toybox::standalone::TrayMenuIcon::none),
				   "a row never has a glyph and a native tick");

			if (group.isSubmenu())
			{
				check (entry.icon == toybox::standalone::TrayMenuIcon::none,
					   "a submenu row uses the native tick, not a glyph");
			}
			else
			{
				check (entry.icon != toybox::standalone::TrayMenuIcon::none,
					   "a top-level command row carries a glyph");
			}
		}
	}

	check (menu.invoke ("tray.play"), "Play runs");
	check (engine.isPlaying(), "and starts the song");
	check (! engine.isPaused(), "resuming clears the pause state");
	check (menu.build() [0].entries[0].label == "Show Window", "the first row is still Show Window");
	check (findTrayEntry (menu.build(), "tray.pause")->label == "Pause",
		   "the rebuilt menu now offers Pause");

	// A menu that was opened while playing hands back "tray.pause". If playback stopped in the
	// meantime, the rebuilt model no longer contains that id: the click is refused instead of
	// being turned into a play.
	engine.pause();
	check (! menu.invoke ("tray.pause"),
		   "a stale Pause click is refused once playback has stopped");
	check (! engine.isPlaying(), "and does not start the song instead");
	engine.play();

	check (menu.invoke ("tray.loop.1"), "a loop count can be chosen from the menu");
	check (engine.getLoopCount() == 1, "and reaches the engine");
	check (menu.invoke ("tray.fade.0"), "so can a fade");
	check (near (engine.getFadeSeconds(), 0.0, 1.0e-9), "and it reaches the engine too");

	check (findTrayEntry (menu.build(), "tray.back") == nullptr, "Back 5 s is gone");
	check (findTrayEntry (menu.build(), "tray.forward") == nullptr, "Forward 5 s is gone");

	engine.pause();
	check (menu.invoke ("tray.stop"), "Stop runs");
	check (! engine.isPaused(), "and clears the pause state so Stop keeps the light");

	// An empty engine: the transport rows have nothing to act on, and invoking one is refused
	// rather than silently starting an empty song.
	{
		toybox::PlaybackEngine emptyEngine;
		toybox::standalone::TrayMenu emptyMenu (emptyEngine, [] {}, [] {});
		const auto emptyModel = emptyMenu.build();
		check (findTrayEntry (emptyModel, "tray.play") != nullptr
				   && ! findTrayEntry (emptyModel, "tray.play")->enabled,
			   "no song greys out Play");
		check (findTrayEntry (emptyModel, "tray.stop") != nullptr
				   && ! findTrayEntry (emptyModel, "tray.stop")->enabled,
			   "and Stop");
		check (findTrayEntry (emptyModel, "tray.loop.1") != nullptr
				   && findTrayEntry (emptyModel, "tray.loop.1")->enabled,
			   "Loop stays available as a default for the next song");
		check (findTrayEntry (emptyModel, "tray.fade.0") != nullptr
				   && findTrayEntry (emptyModel, "tray.fade.0")->enabled,
			   "so does Fade");
		check (! emptyMenu.invoke ("tray.play"), "a greyed row cannot be invoked");
	}

	check (menu.invoke ("tray.quit"), "Quit is on the menu");
	check (quits == 1, "and runs the application's quit path");
	check (! tray.isIconVisible() && ! icon->visible, "taking the icon down as it goes");

	// A presenter that cannot show the icon (a build without a tray backend) must leave the
	// close alone rather than hide a window with no way back.
	{
		settings.setCloseToTray (true);
		auto failingIcon = std::make_unique<FakeTrayIcon>();
		failingIcon->showResult = false;
		int failingHides = 0;

		toybox::standalone::TrayController failingTray (
			engine,
			settings,
			[&] { ++failingHides; },
			[] {},
			[] {},
			[&] { return std::unique_ptr<toybox::standalone::TrayIconPresenter> (std::move (failingIcon)); });

		check (! failingTray.closeRequested(), "an icon that cannot be shown lets the close quit");
		check (failingHides == 0, "so the window is never hidden");
		check (! failingTray.isIconVisible(), "and no icon is claimed");
	}

	// The presenter itself must not claim to be visible when show() failed, even though the
	// controller no longer owns it after the failure.
	{
		FakeTrayIcon failedPresenter;
		failedPresenter.showResult = false;
		check (! failedPresenter.show ("", [] {}, {}), "the fake reports show failure");
		check (! failedPresenter.visible && failedPresenter.showCalls == 1,
			   "and its visible flag follows the result");
	}

	settingsDir.deleteRecursively();

	// ------------------------------------------------- [10] the DAW sync mapping
	std::printf ("\n[10] DAW sync: the cue mapping\n");
	{
		using namespace toybox::playback;

		// the song from the design doc: 60 s long, loop point at 3 s, looping forever
		const SongTimeline endless = makeSongTimeline (60.0, 60.0, 57.0, 0, 0.0, true);
		check (near (endless.loopStartSeconds(), 3.0, 1.0e-9),
			   "the loop point comes from the single pass, not from the length");
		check (near (endless.totalSeconds(), 60.0, 1.0e-9),
			   "an endless song reports one pass as its length");

		constexpr double cue = 10.0;
		HostClock host;
		host.usable = true;
		host.playing = true;

		auto at = [&] (double hostSeconds)
		{
			host.seconds = hostSeconds;
			return evaluateSync (endless, host, cue, 0.0, false);
		};

		auto decision = at (5.0);
		check (! decision.play && near (decision.position, 0.0, 1.0e-9),
			   "before the cue the song waits at zero");

		decision = at (10.0);
		check (decision.play && near (decision.position, 0.0, 1.0e-9),
			   "at the cue the song starts from the top");

		decision = at (25.0);
		check (decision.play && near (decision.position, 15.0, 1.0e-9),
			   "15 s after the cue the song is at 15 s");

		decision = at (70.0);
		check (decision.play && near (decision.position, 3.0, 1.0e-9),
			   "the host's 70 s is the loop point");

		decision = at (75.0);
		check (decision.play && near (decision.position, 8.0, 1.0e-9),
			   "and 75 s is 8 s into the loop");

		decision = at (127.0);
		check (decision.play && near (decision.position, 3.0, 1.0e-9),
			   "every further pass wraps the same way");

		// a backend that does not report the single pass: it is derived from the length
		const SongTimeline derived = makeSongTimeline (117.0, 0.0, 57.0, 2, 0.0, false);
		check (near (derived.singlePassSeconds, 60.0, 1.0e-9),
			   "a missing single-pass length is derived from the loop count");
	}

	{
		using namespace toybox::playback;

		// two passes of the same song with a 3 s fade: 117 s of song, ending at 120 s
		const SongTimeline twice = makeSongTimeline (117.0, 60.0, 57.0, 2, 3.0, false);
		check (near (twice.totalSeconds(), 117.0, 1.0e-9), "two passes are 60 s plus 57 s");
		check (near (twice.endSeconds(), 120.0, 1.0e-9), "and the fade is part of the end");

		HostClock host;
		host.usable = true;
		host.playing = true;

		auto at = [&] (double hostSeconds, double engineSeconds, bool enginePlaying)
		{
			host.seconds = hostSeconds;
			return evaluateSync (twice, host, 10.0, engineSeconds, enginePlaying);
		};

		auto decision = at (90.0, 0.0, false);
		check (decision.play && near (decision.position, 80.0, 1.0e-9),
			   "the second pass keeps counting past 60 s");

		// inside the fade the engine is already past the seekable length: it plays on, and the
		// mapping must not "correct" it back to the end of the last pass every block
		decision = at (128.0, 118.0, true);
		check (decision.play && ! decision.reposition,
			   "the fade tail plays on without being repositioned");

		decision = at (131.0, 117.0, false);
		check (! decision.play && near (decision.position, 117.0, 1.0e-9),
			   "after the fade the song stops at the end");
		check (! decision.reposition, "and an engine already sitting there is not moved");

		// x == end exactly: the pass is over at that instant, not one block later
		decision = at (130.0, 117.0, false);
		check (! decision.play && near (decision.position, 117.0, 1.0e-9),
			   "reaching the end exactly stops there");
		check (! decision.reposition, "and an engine at the end is not moved");

		decision = at (2.0, 80.0, true);
		check (! decision.play && near (decision.position, 0.0, 1.0e-9) && decision.reposition,
			   "the host jumping back before the cue parks the song at zero");
	}

	{
		using namespace toybox::playback;

		const SongTimeline once = makeSongTimeline (60.0, 60.0, 0.0, 1, 3.0, false);
		check (! once.hasLoop() && near (once.endSeconds(), 60.0, 1.0e-9),
			   "without a loop point the fade does not extend the length");

		HostClock host;
		host.usable = true;
		host.playing = true;
		host.seconds = 200.0;

		const auto ended = evaluateSync (once, host, 10.0, 60.0, false);
		check (! ended.play && near (ended.position, 60.0, 1.0e-9),
			   "past the end the song waits at the end");
		check (! ended.reposition, "a stopped engine at the end is not moved");

		// the same single pass WITH a loop point: N = 1 still honours the fade, it just does not
		// loop; treating it like "no loop point" would cut the tail off
		const SongTimeline onceWithLoop = makeSongTimeline (60.0, 60.0, 57.0, 1, 3.0, false);
		check (onceWithLoop.hasLoop() && near (onceWithLoop.totalSeconds(), 60.0, 1.0e-9),
			   "one pass with a loop point is still one pass long");
		check (near (onceWithLoop.endSeconds(), 63.0, 1.0e-9),
			   "and its fade is part of the end");

		host.seconds = 71.0;
		const auto tail = evaluateSync (onceWithLoop, host, 10.0, 60.0, true);
		check (tail.play && near (tail.position, 60.0, 1.0e-9) && ! tail.reposition,
			   "the fade tail of a single pass plays on past the pass's length");

		host.seconds = 73.0;
		const auto tailEnd = evaluateSync (onceWithLoop, host, 10.0, 60.0, true);
		check (! tailEnd.play && near (tailEnd.position, 60.0, 1.0e-9),
			   "and stops when the fade is over");

		// the correction threshold: a block's worth of drift is normal, a jump is not
		host.seconds = 20.0;
		check (! evaluateSync (once, host, 10.0, 10.020, true).reposition,
			   "20 ms of drift is left alone");
		check (evaluateSync (once, host, 10.0, 10.100, true).reposition,
			   "100 ms of drift is corrected");

		// an unusable clock must leave the engine alone instead of parking it at zero
		HostClock unusable;
		check (! evaluateSync (once, unusable, 10.0, 30.0, true).reposition,
			   "without a host clock the engine is left alone");
	}

	{
		using namespace toybox::playback;

		DawSync sync;
		check (! sync.isActive(), "sync is off until it is enabled");
		check (near (sync.getCueSeconds(), 0.0, 1.0e-9),
			   "the cue starts at the DAW's zero, so one always exists");

		HostClock clock;
		clock.usable = true;
		clock.playing = true;
		clock.seconds = 42.5;
		sync.publishHostClock (clock);
		check (sync.isHostUsable(), "a playing host makes its clock usable");

		sync.setEnabled (true);
		check (sync.isActive(), "enabled with a usable host: sync is active, no cue needed");
		check (sync.setCueFromHost(), "the cue can be taken from the host");
		check (near (sync.getCueSeconds(), 42.5, 1.0e-9), "the cue is the host position");
		check (sync.isActive(), "taking a cue does not change that");

		sync.setKnobRangeMs (10.0);
		sync.setCueOffsetMs (50.0);
		check (near (sync.getCueOffsetMs(), 10.0, 1.0e-9), "the offset is clamped to the knob range");
		check (near (sync.getEffectiveCueSeconds(), 42.51, 1.0e-9), "and the cue follows it");

		sync.setKnobRangeMs (0.5);
		check (near (sync.getKnobRangeMs(), DawSync::kMinKnobRangeMs, 1.0e-9),
			   "a range below the minimum is clamped");
		check (near (sync.getCueOffsetMs(), DawSync::kMinKnobRangeMs, 1.0e-9),
			   "and the offset is re-clamped with it");

		// a host that stops sending a clock keeps its last time instead of jumping to zero
		HostClock empty;
		empty.usable = false;
		sync.publishHostClock (empty);
		check (near (sync.getHostClock().seconds, 42.5, 1.0e-9),
			   "a host that stops reporting keeps the last known time");
		check (! sync.isHostPlaying(), "but reads as stopped");
		check (sync.isHostUsable(),
			   "and stays usable: the play head was seen while the transport ran");
		check (sync.isActive(), "so sync stays active after the host goes quiet");

		// The cue is never cleared - "reset" moves it back to the DAW's start, which is a cue like
		// any other, so sync keeps running instead of quietly dropping out while still lit.
		sync.setCueSeconds (0.0);
		check (sync.isActive(), "putting the cue back to zero leaves sync active");
		check (near (sync.getCueSeconds(), 0.0, 1.0e-9), "and the cue is the DAW's start");
	}

	// ------------------------------------------------- [11] the host's clock
	// The adapter between JUCE's PositionInfo and the clock the sync follows. Every host fills that
	// structure in differently, and the question it has to answer - "did the host report a time at
	// all" - is the one that decides whether the cue can be taken.
	std::printf ("\n[11] the host's clock\n");
	{
		using namespace toybox::playback;
		using PositionInfo = juce::AudioPlayHead::PositionInfo;

		// stands in for a wrapper: the test puts in whatever position block it wants
		struct FakeHead : juce::AudioPlayHead
		{
			juce::Optional<PositionInfo> getPosition (void) const override { return position; }
			juce::Optional<PositionInfo> position;
		};

		FakeHead head;

		// the standalone, and any host that offers no play head
		auto clock = readHostClock (nullptr, 48000.0);
		check (! clock.usable && ! clock.playing && clock.seconds == 0.0,
			   "no play head: nothing to follow, and nothing invented");

		// a play head that has no position this block
		clock = readHostClock (&head, 48000.0);
		check (! clock.usable, "a play head without a position is not usable either");

		// the all-zero object JUCE hands out when there is no context
		head.position = PositionInfo();
		clock = readHostClock (&head, 48000.0);
		check (! clock.usable, "an all-zero position means 'nothing said', not 'parked at 0 s'");

		// a stopped host that does report its play head: usable, and the time comes through
		PositionInfo parked;
		parked.setTimeInSamples (96000);
		head.position = parked;
		clock = readHostClock (&head, 48000.0);
		check (clock.usable && ! clock.playing && near (clock.seconds, 2.0, 1.0e-9),
			   "samples alone are converted at the rate the plugin runs at");

		// seconds win over samples - they survive the host's rate being another one
		PositionInfo both;
		both.setTimeInSamples (96000);
		both.setTimeInSeconds (2.5);
		head.position = both;
		clock = readHostClock (&head, 48000.0);
		check (near (clock.seconds, 2.5, 1.0e-9), "seconds are preferred over samples");

		// a tempo with no time at all still means "a host with a transport is here"
		PositionInfo tempoOnly;
		tempoOnly.setBpm (120.0);
		head.position = tempoOnly;
		clock = readHostClock (&head, 48000.0);
		check (clock.usable && clock.seconds == 0.0, "a tempo alone makes the cue takeable");

		// ... and so does a position in quarter notes
		PositionInfo ppqOnly;
		ppqOnly.setPpqPosition (4.0);
		head.position = ppqOnly;
		check (readHostClock (&head, 48000.0).usable, "as does a position in quarter notes");

		// a playing transport counts even at its zero, which is where most playbacks start
		PositionInfo fromZero;
		fromZero.setIsPlaying (true);
		head.position = fromZero;
		clock = readHostClock (&head, 48000.0);
		check (clock.usable && clock.playing, "a playing transport is usable at 0 s too");

		// a nonsense time is not a time: it must never become the cue
		PositionInfo broken;
		broken.setTimeInSeconds (std::numeric_limits<double>::quiet_NaN());
		head.position = broken;
		clock = readHostClock (&head, 48000.0);
		check (! clock.usable && clock.seconds == 0.0, "a non-finite time is refused");
	}

	// ------------------------------------------------- [12] a second instance's command line
	// "Double-click a song while the window is open": the running instance is handed the second
	// process's command line as one string, and the thing that must not break is a song in a
	// folder with a space in its name - the defect the startup rule was extracted for.
	std::printf ("\n[12] the command line of a second instance\n");
	{
		using namespace toybox::playback;

		// one plain argument
		auto arguments = parseCommandLine ("C:\\music\\song.vgm");
		check (arguments.size() == 1 && arguments[0] == "C:\\music\\song.vgm",
			   "a bare path is one argument");

		// the same path quoted, the way Explorer hands it over
		arguments = parseCommandLine ("\"C:\\my music\\song.vgz\"");
		check (arguments.size() == 1, "a quoted path is still one argument");
		check (arguments[0] == "C:\\my music\\song.vgz",
			   "and the quotes are delimiters, not part of the path");

		// options in front of it are separate arguments, and the rule ignores them later
		arguments = parseCommandLine ("--wait \"C:\\a b\\x.vgm\"");
		check (arguments.size() == 2 && arguments[1] == "C:\\a b\\x.vgm",
			   "whitespace inside quotes does not split");

		// macOS: JUCE joins several quoted paths with spaces
		arguments = parseCommandLine ("\"a b.vgm\" \"c d.vgz\"");
		check (arguments.size() == 2 && arguments[0] == "a b.vgm" && arguments[1] == "c d.vgz",
			   "two documents opened at once stay two arguments");

		check (parseCommandLine ({}).isEmpty(), "an empty line has no arguments");

		// and end to end: a real file whose name has a space is found, with or without an option
		auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
						.getChildFile ("second instance.vgm");
		file.replaceWithText ("not a song, but it exists");
		const auto accepts = [] (const juce::File&) { return true; };

		check (chooseSongFromInstance ("\"" + file.getFullPathName() + "\"", accepts) == file,
			   "the quoted song is the one that gets loaded");
		check (chooseSongFromInstance ("--song \"" + file.getFullPathName() + "\"", accepts) == file,
			   "an option in front of it changes nothing");
		check (! chooseSongFromInstance ("\"C:\\nope\\missing.vgm\"", accepts).existsAsFile(),
			   "a path that is not there is not a song");

		file.deleteFile();
	}

	// --- a note file declares the rate it was written at -----------------------------------------
	// **The one thing three of this branch's four regressions had in common**: the file said one
	// thing about its rate and held samples made at another. The panel's 8 kHz shape exported as a
	// file (`2c8a7f3`), the drag that kept it (`e0c4662`), the batch path that ignored the setting
	// (`40ffc53`) - none of them caught by anything, all found by a listener.
	//
	// So the writer's contract is asserted at the writer: ask for 48 kHz, read the header back.
	{
		namespace fs = std::filesystem;

		const auto dir = fs::temp_directory_path () / "vgmtoybox-note-export";
		fs::remove_all (dir);
		fs::create_directories (dir);

		auto patch = std::make_shared<toybox::chips::VoicePatch> ();
		patch->model = toybox::chips::ChipModel::ym2610;

		// A note as the exporter leaves it: rendered at the chip's own rate, and the rate travelling
		// with the samples.
		const double sourceRate = toybox::chips::noteRateFor (toybox::chips::ChipModel::ym2610);
		constexpr double kSeconds = 0.72;		// 40 000 samples at 55 556
		const std::size_t sampleCount = (std::size_t) (kSeconds * sourceRate);

		std::vector<float> samples (sampleCount);

		for (std::size_t i = 0; i < samples.size (); ++i)
		{
			samples[i] = (float) (0.5 * std::sin (2.0 * 3.14159265358979323846 * 440.0
												 * (double) i / sourceRate));
		}

		toybox::playback::ChipStateSnapshot snapshot;
		toybox::playback::ChannelState channel;
		channel.name = "FM 1";
		channel.chipName = "YM2610";
		channel.voicePatch = patch;
		channel.noteWaveform = std::make_shared<const std::vector<float>> (std::move (samples));
		channel.noteWaveformRate = (float) sourceRate;
		snapshot.channels.push_back (channel);

		// The header fields a reader trusts: the sample rate, and how many bytes of samples follow.
		const auto readHeader = [] (const fs::path& path, std::uint32_t& rate, std::uint32_t& dataBytes)
		{
			std::ifstream in (path, std::ios::binary);

			if (! in)
			{
				return false;
			}

			std::array<unsigned char, 44> header {};

			if (! in.read (reinterpret_cast<char*> (header.data ()), 44))
			{
				return false;
			}

			const auto word = [&header] (std::size_t at)
			{
				return (std::uint32_t) header[at] | ((std::uint32_t) header[at + 1] << 8)
					   | ((std::uint32_t) header[at + 2] << 16) | ((std::uint32_t) header[at + 3] << 24);
			};

			rate = word (24);
			dataBytes = word (40);
			return true;
		};

		const auto onlyFileIn = [] (const fs::path& folder)
		{
			for (const auto& entry : fs::directory_iterator (folder))
			{
				if (entry.is_regular_file () && entry.path ().extension () == ".wav")
				{
					return entry.path ();
				}
			}

			return fs::path ();
		};

		// 1. Asked for 48 kHz.
		{
			const auto outcome = toybox::playback::exportWavetables (snapshot, dir.string (),
																	 toybox::playback::ExportMode::single,
																	 2.0, toybox::playback::kNativeBits,
																	 48000.0);
			check (outcome.written == 1, "an FM note exports to exactly one file");

			std::uint32_t rate = 0;
			std::uint32_t dataBytes = 0;
			const auto path = onlyFileIn (dir);

			check (! path.empty () && readHeader (path, rate, dataBytes),
				   "and the file it wrote can be read back");

			check (rate == 48000, "the header declares the rate the export asked for");

			// The duration comes from the samples, not from the `seconds` argument - which is what
			// a note is: as long as the note, whatever a cycle would be.
			const double writtenSeconds = (double) dataBytes / 4.0 / (double) rate;
			check (std::abs (writtenSeconds - kSeconds) < 0.02,
				   "and its length is the note's, not the seconds setting's");
		}

		// 2. Asked for the chip's own rate: no conversion, so the sample count is the original. This
		//    is the `sampleRateChip` setting, and it must not be silently ignored.
		{
			fs::remove_all (dir);
			fs::create_directories (dir);

			const auto outcome = toybox::playback::exportWavetables (snapshot, dir.string (),
																	 toybox::playback::ExportMode::single,
																	 2.0, toybox::playback::kNativeBits,
																	 0.0);
			check (outcome.written == 1, "the same note exports at the chip's own rate");

			std::uint32_t rate = 0;
			std::uint32_t dataBytes = 0;
			const auto path = onlyFileIn (dir);

			check (! path.empty () && readHeader (path, rate, dataBytes),
				   "and that file can be read back too");

			check (std::abs ((double) rate - sourceRate) < 1.0,
				   "with the rate the samples were made at");
			check (dataBytes == (std::uint32_t) (sampleCount * 4),
				   "and every sample, nothing decimated");
		}

		fs::remove_all (dir);
	}

	runTrackScopeTests();

	std::printf ("Result    : %s\n", (toybox::test::failures() == 0) ? "all checks passed" : "FAILURES");
	return (toybox::test::failures() == 0) ? 0 : 1;
}
