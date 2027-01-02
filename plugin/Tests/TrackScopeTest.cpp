// Tests for the per-track oscilloscope: the pure display pipeline (playback/TrackScope) and the
// engine's per-track capture through the fake tone backend. The fake backend is the core test's
// backend (three known sine tones on two devices), so these run in vgm_core_test without libvgm.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include <juce_core/juce_core.h>

#include "TestSupport.h"
#include "playback/ChannelColors.h"
#include "playback/PlaybackEngine.h"
#include "playback/TrackScope.h"

namespace
{
	using namespace toybox;
	using namespace toybox::playback::scope;

	constexpr double kPi = 3.14159265358979323846;

	bool near (double value, double expected, double tolerance)
	{
		return std::abs (value - expected) <= tolerance;
	}

	/** A square-ish test signal: `dc` plus +/-`amplitude` alternating every `period` samples. */
	std::vector<float> makeAlternating (int count, double dc, double amplitude, int period)
	{
		std::vector<float> out ((size_t) count);

		for (int i = 0; i < count; ++i)
		{
			const bool positive = ((i / period) % 2) == 0;
			out[(size_t) i] = (float) (dc + (positive ? amplitude : -amplitude));
		}

		return out;
	}

	std::vector<float> makeSine (int count, double frequency, double amplitude, double sampleRate)
	{
		std::vector<float> out ((size_t) count);

		for (int i = 0; i < count; ++i)
		{
			out[(size_t) i] = (float) (amplitude * std::sin (2.0 * kPi * frequency * (double) i / sampleRate));
		}

		return out;
	}

	int countRisingCrossings (const float* samples, int count)
	{
		int crossings = 0;

		for (int i = 1; i < count; ++i)
		{
			if (samples[i - 1] <= 0.0f && samples[i] > 0.0f)
			{
				++crossings;
			}
		}

		return crossings;
	}

	// --- window and ring sizing ------------------------------------------------------------

	void testWindowAndRingCapacity (void)
	{
		check (windowSamplesFor (44100.0, 33) == 1455, "33 ms at 44.1 kHz is 1455 samples");
		check (windowSamplesFor (48000.0, 33) == 1584, "33 ms at 48 kHz is 1584 samples");
		check (windowSamplesFor (44100.0, 100) == 4410, "100 ms at 44.1 kHz is 4410 samples");
		check (windowSamplesFor (44100.0, 500) == 4410, "windows above the setting's maximum are clamped");
		check (windowSamplesFor (44100.0, 1) == 441, "windows below the setting's minimum are clamped");

		check (ringCapacityFor (44100.0, 512) == 16384, "44.1 kHz / 512 rounds up to 16384");
		check (ringCapacityFor (48000.0, 512) == 16384, "48 kHz / 512 rounds up to 16384");
		check (ringCapacityFor (96000.0, 512) == 32768, "96 kHz / 512 rounds up to 32768");
		check (ringCapacityFor (192000.0, 512) == 65536, "192 kHz / 512 rounds up to 65536");
		check (ringCapacityFor (48000.0, 2048) == 32768, "a larger block raises the capacity");

		bool coversWorstCase = true;
		bool powerOfTwo = true;

		for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
		{
			for (const int block : { 64, 512, 2048 })
			{
				const std::size_t capacity = ringCapacityFor (rate, block);
				const std::size_t needed = (std::size_t) block
										   + 3 * (std::size_t) windowSamplesFor (rate, settings::scope::maxWindowMs) + 1;

				coversWorstCase = coversWorstCase && capacity >= needed;
				powerOfTwo = powerOfTwo && (capacity & (capacity - 1)) == 0;
			}
		}

		check (coversWorstCase, "every rate and block leaves room for 3 maximum windows plus one block");
		check (powerOfTwo, "every capacity is a power of two");
	}

	// --- the lock-free ring ----------------------------------------------------------------

	void testRing (void)
	{
		ScopeRing ring (16);
		check (ring.capacity() == 16, "the ring keeps a power-of-two capacity");

		std::vector<float> dest (16, 0.0f);
		uint64_t endSample = 0;

		check (ring.readLatest (dest.data(), 16, &endSample) == 0 && endSample == 0,
			   "a fresh ring holds nothing");

		std::vector<float> first (10);

		for (int i = 0; i < 10; ++i)
		{
			first[(size_t) i] = (float) i;
		}

		ring.write (first.data(), first.size());
		check (ring.readLatest (dest.data(), 16, &endSample) == 10 && endSample == 10,
			   "after 10 writes the ring reports 10 samples");
		check (near (dest[0], 0.0, 1e-6) && near (dest[9], 9.0, 1e-6),
			   "readLatest returns the samples oldest first");

		std::fill (dest.begin(), dest.end(), -1.0f);
		check (ring.readLatest (dest.data(), 4, &endSample) == 4 && endSample == 10,
			   "readLatest truncates to the requested count");
		check (near (dest[0], 6.0, 1e-6) && near (dest[3], 9.0, 1e-6),
			   "and returns the newest samples when truncating");

		ring.reset();
		check (ring.readLatest (dest.data(), 16, &endSample) == 0 && endSample == 0,
			   "reset hides everything written before it");

		ring.writeSilence (5);
		const float tail[] = { 1.0f, 2.0f, 3.0f };
		ring.write (tail, 3);
		check (ring.readLatest (dest.data(), 8, &endSample) == 8 && endSample == 8,
			   "silence is written as real samples");
		check (near (dest[0], 0.0, 1e-6) && near (dest[4], 0.0, 1e-6)
				   && near (dest[5], 1.0, 1e-6) && near (dest[7], 3.0, 1e-6),
			   "and the samples after it keep their order");

		// Wrap: 20 samples into a 16-slot ring leaves the newest 16, starting at sample 4.
		ring.reset();
		std::vector<float> many (20);

		for (int i = 0; i < 20; ++i)
		{
			many[(size_t) i] = (float) i;
		}

		ring.write (many.data(), many.size());
		check (ring.readLatest (dest.data(), 20, &endSample) == 16 && endSample == 20,
			   "a wrapped ring returns its capacity, not the requested count");
		check (near (dest[0], 4.0, 1e-6) && near (dest[15], 19.0, 1e-6),
			   "and the oldest visible sample is the one that has not been overwritten");

		// writeMixed averages left and right and scales by the track gain.
		ScopeRing mixed (8);
		const float left[] = { 0.4f, -0.2f };
		const float right[] = { 0.2f, 0.6f };
		mixed.writeMixed (left, right, 0.5f, 2);
		check (mixed.readLatest (dest.data(), 2) == 2, "writeMixed appends one sample per frame");
		check (near (dest[0], 0.15, 1e-6) && near (dest[1], 0.10, 1e-6),
			   "writeMixed stores (left + right) / 2 times the gain");

		check (ring.readLatest (nullptr, 4) == 0 && ring.readLatest (dest.data(), 0) == 0,
			   "invalid reads return nothing");
		ring.writeMixed (left, right, 1.0f, 0);
		ring.write (nullptr, 4);
		check (ring.readLatest (dest.data(), 1) == 1, "empty or invalid writes do not advance the ring");

		// A moved-from ring reports no capacity and reads/writes nothing (it used to keep the old
		// size while its buffer was null).
		ScopeRing moved (std::move (ring));
		check (moved.capacity() == 16 && ring.capacity() == 0,
			   "moving a ring transfers its capacity and leaves the source empty");
		check (ring.readLatest (dest.data(), 4) == 0, "a moved-from ring reads nothing");
		ring.write (left, 2);
		check (ring.readLatest (dest.data(), 4) == 0, "and writing to it is a no-op");
	}

	// --- trigger detection -----------------------------------------------------------------

	void testTriggerDetection (void)
	{
		const float rise[] = { 1.0f, 1.0f, -1.0f, -1.0f, 2.0f, 0.5f };
		check (detectRisingEdgeTrigger (rise, 0, 6) == 4,
			   "the rising edge is the first positive sample after a non-positive stretch");
		check (detectRisingEdgeTrigger (rise, 2, 6) == 4,
			   "the search starts at the given index");

		const float noRise[] = { -1.0f, -2.0f, -0.5f };
		check (detectRisingEdgeTrigger (noRise, 0, 3) == -1,
			   "no rising edge returns -1");

		const float allPositive[] = { 1.0f, 2.0f, 0.5f };
		check (detectRisingEdgeTrigger (allPositive, 0, 3) == -1,
			   "an all-positive range has no crossing");
		check (detectRisingEdgeTrigger (rise, 2, 2) == -1, "an empty range has no crossing");

		// Peak-speed: picks the crossing of the tallest positive half-cycle.
		const float oneLobe[] = { -1.0f, -1.0f, 1.0f, 1.0f, 2.0f, 1.0f, -1.0f, -1.0f };
		check (detectPeakSpeedTrigger (oneLobe, 0, 8) == 2,
			   "a positive half-cycle is aligned on its rising crossing");

		// Equal peaks: the lobe whose peak is nearest its crossing wins (dist 1 beats dist 2).
		const float equalPeaks[] = { -1.0f, -1.0f, 1.0f, 1.0f, 2.0f, 1.0f,
									 -1.0f, -1.0f, 1.0f, 2.0f, 1.0f, -1.0f };
		check (detectPeakSpeedTrigger (equalPeaks, 0, 12) == 8,
			   "equal peaks prefer the shorter distance crossing-to-peak");

		// Taller peak in the second lobe wins regardless of distance.
		const float tallerSecond[] = { -1.0f, -1.0f, 1.0f, 1.0f, 2.0f, 1.0f,
									   -1.0f, -1.0f, 1.0f, 1.0f, 3.0f, 1.0f, -1.0f };
		check (detectPeakSpeedTrigger (tallerSecond, 0, 13) == 8,
			   "the tallest positive half-cycle provides the trigger");

		// The range end cuts the second lobe before its peak, so the first lobe still wins.
		check (detectPeakSpeedTrigger (tallerSecond, 0, 9) == 2,
			   "the search does not look past the range end");

		const float noPositive[] = { -1.0f, 0.0f, -1.0f, 0.0f };
		check (detectPeakSpeedTrigger (noPositive, 0, 4) == -1,
			   "a range with no positive half-cycle returns -1");
		check (detectPeakSpeedTrigger (noPositive, 1, 1) == -1, "an empty range returns -1");
		check (detectPeakSpeedTrigger (nullptr, 0, 4) == -1, "a null buffer returns -1");
	}

	// --- the display pipeline --------------------------------------------------------------

	void testComputeTrace (void)
	{
		TraceState state;
		TraceOptions options;

		check (TraceOptions {}.normalise == settings::scope::normalise
				   && TraceOptions {}.removeDc == settings::scope::removeDc
				   && near (TraceOptions {}.maxAmplitudeZoom,
							(double) settings::scope::defaultMaxAmplitudeZoom, 1e-12),
			   "a default TraceOptions matches the shipped display defaults");

		// 1. Not enough history for one window: flat line, no division by a window of zero.
		{
			const std::vector<float> shortHistory = makeAlternating (50, 0.0, 0.2, 5);
			const Trace trace = computeTrace (shortHistory.data(), 50, 50, 100, 0.0, state, options);
			check (trace.flat && trace.count == 0 && near (trace.flatY, 0.0, 1e-9),
				   "fewer samples than one window draws a centred flat line");
		}

		// 2. Trigger off shows the newest window; mean and normalised scale are exact.
		{
			const std::vector<float> history = makeAlternating (300, 0.25, 0.2, 5);
			state = TraceState {};
			options = TraceOptions {};
			options.trigger = TriggerMode::off;
			options.normalise = true;

			const Trace trace = computeTrace (history.data(), 300, 300, 100, 0.0, state, options);
			check (! trace.flat, "an AC signal is not flat");
			check (trace.startIndex == 200 && trace.count == 100,
				   "trigger off starts the window at historyCount - W");
			check (near (trace.mean, 0.25, 1e-5), "the mean is the window's DC offset");
			check (near (state.smoothedPeak, 0.2, 1e-5), "the smoothed peak starts at the window's AC peak");
			check (near (trace.scale, 0.86 / 0.2, 1e-3),
				   "normalisation scales the peak to 86 percent of the tile");

			check (near (traceValue (trace, 0.45f, true), 0.86, 1e-3),
				   "with DC removal the positive peak lands at +0.86");
			check (near (traceValue (trace, 0.05f, true), -0.86, 1e-3),
				   "and the negative peak at -0.86");
			check (near (traceValue (trace, 0.45f, false), 1.0, 1e-6),
				   "without DC removal a normalised DC-shifted signal clamps at +1");
			check (near (traceValue (trace, 5.0f, true), 1.0, 1e-6)
					   && near (traceValue (trace, -5.0f, true), -1.0, 1e-6),
				   "trace values are clamped to -1..1");
		}

		// 3. Fixed scale: normalise off maps full scale to the tile at scale 1.
		{
			const std::vector<float> history = makeAlternating (300, 0.25, 0.2, 5);
			state = TraceState {};
			options = TraceOptions {};
			options.trigger = TriggerMode::off;
			options.normalise = false;

			const Trace trace = computeTrace (history.data(), 300, 300, 100, 0.0, state, options);
			check (! trace.flat && near (trace.scale, 1.0, 1e-9),
				   "normalise off uses the fixed full-scale mapping");
			check (near (traceValue (trace, 0.45f, true), 0.2, 1e-5)
					   && near (traceValue (trace, 0.45f, false), 0.45, 1e-5),
				   "fixed scale plots the sample as-is (DC removed or not)");

			// Remove DC off changes the plotted value, never the window mean.
			check (near (trace.mean, 0.25, 1e-5), "the mean is still reported without DC removal");
		}

		// 4. Silent and constant-DC tracks draw a flat line; removeDc off offsets it.
		{
			const std::vector<float> constant (300, 0.25f);
			state = TraceState {};
			options = TraceOptions {};
			options.trigger = TriggerMode::off;
			options.removeDc = true;

			Trace trace = computeTrace (constant.data(), 300, 300, 100, 0.0, state, options);
			check (trace.flat && near (trace.flatY, 0.0, 1e-6),
				   "a constant track is flat at the centre when DC removal is on");

			options.removeDc = false;
			trace = computeTrace (constant.data(), 300, 300, 100, 0.0, state, options);
			check (trace.flat && near (trace.flatY, 0.25, 1e-5),
				   "with DC removal off the flat line sits at the track's DC offset");

			// A tiny AC ripple under the silence threshold is treated as silence.
			const std::vector<float> tiny = makeAlternating (300, 0.0, 0.0002, 5);
			options.removeDc = true;
			trace = computeTrace (tiny.data(), 300, 300, 100, 0.0, state, options);
			check (trace.flat, "an AC peak under the silence threshold is drawn flat");
		}

		// 5. The peak normaliser decays with the trigger time constant.
		{
			const std::vector<float> loud = makeAlternating (300, 0.0, 0.2, 5);
			const std::vector<float> quiet = makeAlternating (300, 0.0, 0.05, 5);
			state = TraceState {};
			options = TraceOptions {};
			options.trigger = TriggerMode::off;
			options.normalise = true;

			computeTrace (loud.data(), 300, 300, 100, 0.0, state, options);
			check (near (state.smoothedPeak, 0.2, 1e-5), "first frame records the AC peak");

			const Trace quietTrace = computeTrace (quiet.data(), 300, 300, 100, kTriggerDecaySeconds,
												   state, options);
			const double decayed = 0.2 * std::exp (-1.0);
			check (near (state.smoothedPeak, decayed, 1e-4),
				   "after one time constant the previous peak has fallen to 1/e");
			check (near (quietTrace.scale, 0.86 / decayed, 1e-3),
				   "the scale follows the decayed peak, not this frame's smaller peak");

			const std::vector<float> medium = makeAlternating (300, 0.0, 0.1, 5);
			computeTrace (medium.data(), 300, 300, 100, 0.1, state, options);
			check (near (state.smoothedPeak, 0.1, 1e-5),
				   "a louder frame replaces the decayed peak immediately");

			const Trace floorTrace = computeTrace (quiet.data(), 300, 300, 100, 1000.0, state, options);
			check (near (floorTrace.scale, 0.86 / 0.05, 1e-6),
				   "a quiet frame scales by its own peak once the decay has run out");

			const std::vector<float> veryQuiet = makeAlternating (300, 0.0, 0.005, 5);
			const Trace cappedTrace = computeTrace (veryQuiet.data(), 300, 300, 100, 1000.0, state, options);
			check (near (cappedTrace.scale, 0.86 / kMinFullScalePeak, 1e-6),
				   "very quiet signals are not blown up past the minimum full-scale peak");
			check (near (kMinFullScalePeak, 0.010, 1e-12), "the minimum full-scale peak is 0.010");
		}

		// 6. Peak trigger: the window is centred on the found crossing.
		{
			std::vector<float> history (300, 0.0f);
			history[228] = 1.0f;
			history[229] = 2.0f;
			history[230] = 1.0f;

			state = TraceState {};
			options = TraceOptions {};
			const Trace trace = computeTrace (history.data(), 300, 1000, 100, 0.0, state, options);
			check (trace.startIndex == 228 - 49,
				   "the display window starts W/2 before the trigger crossing");
			check (state.hasTrigger && state.lastTriggerSample == 700 + 228,
				   "the trigger is remembered by its absolute sample index");
		}

		// 7. Trigger hold keeps the old trigger while it still fits in the history.
		{
			std::vector<float> history (300, 0.0f);
			history[228] = 1.0f;
			history[229] = 2.0f;
			history[230] = 1.0f;

			state = TraceState {};
			options = TraceOptions {};
			computeTrace (history.data(), 300, 1000, 100, 0.0, state, options);

			const std::vector<float> silence (300, 0.0f);
			// 10 samples later the old trigger (928) sits at offset 218 of the new history
			// [710, 1010): inside [W/2, count-1-W/2] = [50, 249], so the window stays centred on it.
			const Trace held = computeTrace (silence.data(), 300, 1010, 100, 0.033, state, options);
			check (held.startIndex == 218 - 49, "a held trigger keeps the window centred on it");
			check (held.flat && state.hasTrigger, "the held frame can be flat while the trigger stays held");

			// Once the old trigger falls out of the history the newest window is shown.
			const Trace dropped = computeTrace (silence.data(), 300, 1300, 100, 0.033, state, options);
			check (dropped.startIndex == 200,
				   "a held trigger that left the history falls back to the newest window");

			// Trigger off ignores (and does not move) the held trigger.
			const uint64_t heldBefore = state.lastTriggerSample;
			options.trigger = TriggerMode::off;
			const Trace off = computeTrace (history.data(), 300, 1300, 100, 0.0, state, options);
			check (off.startIndex == 200 && state.lastTriggerSample == heldBefore,
				   "trigger off shows the newest window and leaves the held trigger alone");
		}

		// 8. Rising-edge trigger centres on the rising crossing found in the search window.
		{
			std::vector<float> history (300, 0.0f);
			history[220] = 1.0f;
			history[221] = 0.5f;

			state = TraceState {};
			options = TraceOptions {};
			options.trigger = TriggerMode::rising;

			const Trace trace = computeTrace (history.data(), 300, 300, 100, 0.0, state, options);
			check (trace.startIndex == 220 - 49,
				   "the rising-edge trigger aligns the window on the crossing");
			check (state.hasTrigger && state.lastTriggerSample == 220,
				   "and records the crossing's absolute sample");
		}

		// 9. No trigger in a fresh history: newest window, no hold.
		{
			const std::vector<float> silence (300, 0.0f);
			state = TraceState {};
			options = TraceOptions {};
			const Trace trace = computeTrace (silence.data(), 300, 300, 100, 0.0, state, options);
			check (trace.startIndex == 200 && trace.flat,
				   "with no trigger and no held one the newest window is shown");
			check (! state.hasTrigger, "a frame without a trigger does not invent one");
		}

		// 10. Partially filled history (W <= count < 3W): the first frames after a seek still
		// draw a window from what has been captured instead of collapsing to flat.
		{
			const std::vector<float> partial = makeAlternating (150, 0.25, 0.2, 5);
			state = TraceState {};
			options = TraceOptions {};
			options.trigger = TriggerMode::off;

			const Trace trace = computeTrace (partial.data(), 150, 150, 100, 0.0, state, options);
			check (! trace.flat && trace.startIndex == 50 && trace.count == 100,
				   "a partially filled history shows the newest complete window");
			check (near (trace.mean, 0.25, 1e-5), "using only the samples that exist");

			// With a trigger mode the search range is [count - W, count - W/2); a positive
			// crossing there still aligns the window and stays inside the partial history.
			std::vector<float> lips (150, 0.0f);
			lips[80] = 1.0f;
			lips[81] = 2.0f;
			lips[82] = 1.0f;
			state = TraceState {};
			options.trigger = TriggerMode::peak;
			const Trace aligned = computeTrace (lips.data(), 150, 150, 100, 0.0, state, options);
			check (aligned.startIndex == 80 - 49 && aligned.count == 100,
				   "a trigger inside a partial history centres its window without leaving the history");
		}

		// 11. Odd window lengths still produce a window strictly inside the history, both with a
		// trigger and on the newest-window fallback.
		{
			const std::vector<float> silence (300, 0.0f);
			state = TraceState {};
			options = TraceOptions {};
			const Trace fallback = computeTrace (silence.data(), 300, 300, 101, 0.0, state, options);
			check (fallback.startIndex == 199 && fallback.count == 101,
				   "an odd window width on the fallback path uses the newest W samples");

			std::vector<float> history (300, 0.0f);
			history[220] = 1.0f;
			history[221] = 2.0f;
			history[222] = 1.0f;
			state = TraceState {};
			const Trace aligned = computeTrace (history.data(), 300, 300, 101, 0.0, state, options);
			check (aligned.startIndex == 220 - 50 && aligned.count == 101,
				   "an odd window width centres the trigger crossing symmetrically");
		}
	}

	// --- wheel stepping and per-tile amplitude zoom -----------------------------------------

	void testWheelStepsAndAmplitudeZoom (void)
	{
		check (wheeledWindowMs (33, 1, 25) == 26,
			   "one 25% wheel-up step shortens 33 ms to 26 ms");
		check (wheeledWindowMs (33, -1, 25) == 41,
			   "one 25% wheel-down step lengthens 33 ms to 41 ms");
		check (wheeledWindowMs (26, -1, 25) == 33 && wheeledWindowMs (41, 1, 25) == 33,
			   "opposite 25% steps return 26/41 ms to 33 ms");
		check (wheeledWindowMs (33, 1, 50) == 22 && wheeledWindowMs (33, -1, 50) == 50,
			   "a 50% step moves 33 ms to 22/50 ms");
		check (wheeledWindowMs (33, 1, 100) == 17 && wheeledWindowMs (33, -1, 100) == 66,
			   "a 100% step halves or doubles the window (rounded)");
		check (wheeledWindowMs (22, 1, 5) == 21,
			   "a 5% step rounds 22 ms to 21 ms");
		check (wheeledWindowMs (10, 1, 25) == settings::scope::minWindowMs
				   && wheeledWindowMs (100, -1, 25) == settings::scope::maxWindowMs,
			   "window steps clamp at 10 ms and 100 ms");
		check (wheeledWindowMs (5, 1, 25) == settings::scope::minWindowMs
				   && wheeledWindowMs (500, -1, 25) == settings::scope::maxWindowMs,
			   "an out-of-range window is clamped before stepping too");
		check (wheeledWindowMs (55, 0, 25) == 55,
			   "a zero-direction window step keeps the clamped value");

		check (near (wheeledAmplitudeZoom (1.0, 1, 25), 1.25, 1e-9),
			   "one 25% Alt+wheel-up step scales amplitude to 1.25x");
		check (near (wheeledAmplitudeZoom (1.0, -1, 25), 0.80, 1e-9),
			   "one 25% Alt+wheel-down step scales amplitude to 0.80x");
		check (near (wheeledAmplitudeZoom (0.80, -1, 25), 0.64, 1e-9),
			   "a second down step reaches 0.64x");
		check (near (wheeledAmplitudeZoom (1.0, 1, 10), 1.10, 1e-9)
				   && near (wheeledAmplitudeZoom (1.0, -1, 100), 0.50, 1e-9),
			   "other step percentages scale the amplitude proportionally");
		check (near (wheeledAmplitudeZoom (31.0, 1, 25), 32.0, 1e-9),
			   "the default 32x ceiling clamps a wheel-up step from 31x");
		check (near (wheeledAmplitudeZoom (32.0, 1, 25), 32.0, 1e-9),
			   "a wheel-up at the 32x default ceiling stays there");
		check (near (wheeledAmplitudeZoom (2.0, 1, 25, 2.0), 2.0, 1e-9)
				   && near (wheeledAmplitudeZoom (0.26, -1, 25), kMinAmplitudeZoom, 1e-9),
			   "a configured maxAmplitudeZoom sets the ceiling and 0.25x stays the floor");
		check (near (wheeledAmplitudeZoom (1.0, -1, 25, 0.1), kMinAmplitudeZoom, 1e-9),
			   "a ceiling below the floor is treated as the floor");
		check (near (wheeledAmplitudeZoom (40.0, 0, 25), 32.0, 1e-9)
				   && near (wheeledAmplitudeZoom (1.0, 0, 25), 1.0, 1e-9)
				   && near (wheeledAmplitudeZoom (10.0, 0, 25), 10.0, 1e-9),
			   "a zero-direction amplitude step keeps the clamped value");

		const std::vector<float> history = makeAlternating (300, 0.25, 0.2, 5);
		TraceState state;
		TraceOptions options;
		options.trigger = TriggerMode::off;
		options.normalise = false;
		options.amplitudeZoom = 2.0;

		const Trace zoomed = computeTrace (history.data(), 300, 300, 100, 0.0, state, options);
		check (near (zoomed.scale, 2.0, 1e-9),
			   "fixed-scale mode multiplies by the per-tile amplitude zoom");
		check (near (traceValue (zoomed, 0.45f, true), 0.4, 1e-5),
			   "a 2x zoom doubles the drawn sample and still clamps to the tile");

		options.amplitudeZoom = 100.0;
		state = TraceState {};
		const Trace capped = computeTrace (history.data(), 300, 300, 100, 0.0, state, options);
		check (near (capped.scale, (double) settings::scope::defaultMaxAmplitudeZoom, 1e-9),
			   "computeTrace clamps an oversized amplitude zoom to the 32x default ceiling");

		options.maxAmplitudeZoom = 8.0;
		options.amplitudeZoom = 10.0;
		state = TraceState {};
		const Trace customCapped = computeTrace (history.data(), 300, 300, 100, 0.0, state, options);
		check (near (customCapped.scale, 8.0, 1e-9),
			   "and honours a smaller maxAmplitudeZoom from the setting");
		options.maxAmplitudeZoom = (double) settings::scope::defaultMaxAmplitudeZoom;

		options.amplitudeZoom = 0.01;
		state = TraceState {};
		const Trace floored = computeTrace (history.data(), 300, 300, 100, 0.0, state, options);
		check (near (floored.scale, kMinAmplitudeZoom, 1e-9),
			   "and an undersized one to 0.25x");

		options.normalise = true;
		options.amplitudeZoom = 2.0;
		state = TraceState {};
		const Trace normalisedWithZoom = computeTrace (history.data(), 300, 300, 100, 0.0, state, options);
		options.amplitudeZoom = 1.0;
		state = TraceState {};
		const Trace normalisedPlain = computeTrace (history.data(), 300, 300, 100, 0.0, state, options);
		check (near (normalisedWithZoom.scale, normalisedPlain.scale, 1e-9)
				   && near (normalisedWithZoom.scale, 0.86 / 0.2, 1e-3),
			   "normalisation ignores the per-tile amplitude zoom entirely");
	}

	// --- colour slots ----------------------------------------------------------------------

	void testColorSlot (void)
	{
		using chips::ChannelFamily;
		using playback::ColorMode;

		check (channelColorSlot (ColorMode::family, ChannelFamily::pulse, 5, 7) == 0,
			   "family mode maps pulse to slot 0");
		check (channelColorSlot (ColorMode::family, ChannelFamily::triangle, 5, 7) == 1,
			   "triangle to slot 1");
		check (channelColorSlot (ColorMode::family, ChannelFamily::saw, 5, 7) == 2, "saw to slot 2");
		check (channelColorSlot (ColorMode::family, ChannelFamily::noise, 5, 7) == 3, "noise to slot 3");
		check (channelColorSlot (ColorMode::family, ChannelFamily::fm, 5, 7) == 4, "FM to slot 4");
		check (channelColorSlot (ColorMode::family, ChannelFamily::wavetable, 5, 7) == 5,
			   "wavetable to slot 5");
		check (channelColorSlot (ColorMode::family, ChannelFamily::pcm, 5, 7) == 6, "PCM to slot 6");
		check (channelColorSlot (ColorMode::family, ChannelFamily::none, 8, 9) == -1,
			   "an unknown family has no slot (the panel uses secondary text)");

		check (channelColorSlot (ColorMode::single, ChannelFamily::fm, 3, 9) == 0,
			   "single mode always uses slot 0");

		check (channelColorSlot (ColorMode::chip, ChannelFamily::fm, 0, 9) == 0
				   && channelColorSlot (ColorMode::chip, ChannelFamily::fm, 31, 9) == 31,
			   "chip mode keeps chip card entry indices 0..31");
		check (channelColorSlot (ColorMode::chip, ChannelFamily::fm, 32, 9) == 0
				   && channelColorSlot (ColorMode::chip, ChannelFamily::fm, 33, 9) == 1,
			   "chip indices past 32 wrap around");
		check (channelColorSlot (ColorMode::chip, ChannelFamily::fm, -1, 9) == 0,
			   "an unknown chip index falls back to slot 0");

		check (channelColorSlot (ColorMode::track, ChannelFamily::fm, 0, 0) == 0
				   && channelColorSlot (ColorMode::track, ChannelFamily::fm, 0, 31) == 31,
			   "track mode uses the track index up to 31");
		check (channelColorSlot (ColorMode::track, ChannelFamily::fm, 0, 32) == 0
				   && channelColorSlot (ColorMode::track, ChannelFamily::fm, 0, 35) == 3,
			   "track indices past 32 wrap around");
		check (channelColorSlot (ColorMode::track, ChannelFamily::fm, 0, -1) == 0,
			   "a negative track index falls back to slot 0");

		// The keyboard row rule: a live kind wins over the track's; an unknown (not yet
		// sounded) row falls back to the track's kind; both unknown has no family colour.
		using chips::ChannelKind;
		check (channelColorSlotForChannel (ColorMode::family, ChannelKind::nesPulse,
										   ChannelKind::nesTriangle, 3, 7) == 0,
			   "a known live kind picks its family slot over the track's kind");
		check (channelColorSlotForChannel (ColorMode::family, ChannelKind::unknown,
										   ChannelKind::nesTriangle, 3, 7) == 1,
			   "an unknown live kind falls back to the track's kind");
		check (channelColorSlotForChannel (ColorMode::family, ChannelKind::unknown,
										   ChannelKind::unknown, 3, 7) == -1,
			   "both kinds unknown leaves the row without a family colour");
		check (channelColorSlotForChannel (ColorMode::chip, ChannelKind::unknown,
										   ChannelKind::unknown, 5, 7) == 5
				   && channelColorSlotForChannel (ColorMode::chip, ChannelKind::unknown,
												  ChannelKind::unknown, -1, 7) == 0,
			   "an unknown kind still takes the chip slot (or slot 0 when the chip is unknown)");
		check (channelColorSlotForChannel (ColorMode::track, ChannelKind::unknown,
										   ChannelKind::unknown, -1, 7) == 7
				   && channelColorSlotForChannel (ColorMode::single, ChannelKind::unknown,
												  ChannelKind::unknown, -1, 7) == 0,
			   "track and single modes ignore the channel kind");
	}

	// --- engine integration through the fake tone backend ----------------------------------

	void renderBlocks (toybox::PlaybackEngine& engine, int blocks, int blockSize)
	{
		std::vector<float> left ((size_t) blockSize, 0.0f);
		std::vector<float> right ((size_t) blockSize, 0.0f);
		toybox::playback::OutputBusBuffers buses[1] = { { left.data(), right.data() } };

		for (int block = 0; block < blocks; ++block)
		{
			engine.render (buses, 1, blockSize);
		}
	}

	double rmsOf (const std::vector<float>& samples)
	{
		double sum = 0.0;

		for (const float value : samples)
		{
			sum += (double) value * (double) value;
		}

		return samples.empty() ? 0.0 : std::sqrt (sum / (double) samples.size());
	}

	void testEngineCapture (void)
	{
		constexpr double sampleRate = 48000.0;
		constexpr int blockSize = 256;
		constexpr int blocks = 40;					// 10240 samples
		constexpr int readCount = 4800;				// 100 ms
		const double toneRms = 0.25 / std::sqrt (2.0);

		const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
							  .getChildFile ("toybox_scope_test.fake");
		file.replaceWithText ("fake song");

		toybox::PlaybackEngine engine;
		engine.prepare (sampleRate, blockSize);

		juce::String error;
		check (engine.loadFile (file, error), "the fake song loads for the scope test");
		check (engine.hasTrackScopes(), "the mixer build gives the scope one ring per track");
		check (engine.getTrackScopeCapacity()
				   >= (std::size_t) (3 * windowSamplesFor (sampleRate, settings::scope::maxWindowMs)
									 + blockSize),
			   "the ring holds three maximum windows plus one audio block");
		check (engine.getTracks().size() == 3 && engine.getChips().size() == 2,
			   "the fake song has three tracks over two chips");

		std::vector<float> buffer (readCount, 0.0f);
		uint64_t endSample = 0;

		check (engine.readTrackScope (0, buffer.data(), readCount, &endSample) == 0,
			   "no samples are visible before capture is wanted");

		const uint32_t generationBefore = engine.getTrackScopeGeneration();
		engine.setTrackScopeWanted (true);
		check (engine.getTrackScopeGeneration() != generationBefore,
			   "turning capture on bumps the generation");
		check (engine.isTrackScopeWanted(), "the wanted flag is readable");

		renderBlocks (engine, blocks, blockSize);

		for (int track = 0; track < 3; ++track)
		{
			std::fill (buffer.begin(), buffer.end(), 0.0f);
			const int got = engine.readTrackScope ((size_t) track, buffer.data(), readCount, &endSample);
			const int crossings = countRisingCrossings (buffer.data(), got);
			const int expectedCrossings = 22 * (track + 1);		// 220 / 440 / 660 Hz over 100 ms
			const double rms = rmsOf (buffer);

			std::printf ("    track %d: got %d, rms %.4f, rising crossings %d (expected %d)\n",
						 track, got, rms, crossings, expectedCrossings);
			check (got == readCount && endSample == (uint64_t) (blocks * blockSize),
				   "readTrackScope returns the newest samples and the absolute write count");
			check (near (rms, toneRms, 0.006), "each track ring holds its own tone at unity gain");
			check (std::abs (crossings - expectedCrossings) <= 1,
				   "each track ring carries only that track's frequency");
		}

		check (engine.readTrackScope (3, buffer.data(), readCount) == 0,
			   "an out-of-range track index reads nothing");

		// Audibility (D14): one rule for the mix, MIDI and the mute/solo tile display.
		check (engine.isTrackAudible (0) && engine.isTrackAudible (1) && engine.isTrackAudible (2),
			   "every track is audible without mute or solo");
		check (! engine.isTrackAudible (3), "an out-of-range track is not audible");
		engine.setTrackMute (1, true);
		check (engine.isTrackAudible (0) && ! engine.isTrackAudible (1) && engine.isTrackAudible (2),
			   "muting a track makes only that track inaudible");
		engine.setTrackSolo (2, true);
		check (! engine.isTrackAudible (0) && ! engine.isTrackAudible (1) && engine.isTrackAudible (2),
			   "a solo excludes the other tracks while keeping the soloed one audible");
		engine.setTrackSolo (0, true);
		check (engine.isTrackAudible (0) && ! engine.isTrackAudible (1) && engine.isTrackAudible (2),
			   "with two tracks soloed both stay audible");
		engine.setTrackSolo (0, false);
		engine.setTrackSolo (2, false);
		engine.setTrackMute (1, false);
		check (engine.isTrackAudible (0) && engine.isTrackAudible (1) && engine.isTrackAudible (2),
			   "clearing solo and mute makes every track audible again");

		// Gain and mute: the capture sits after gain and mute/solo (D2).
		engine.setTrackMute (1, true);
		engine.setTrackMute (2, true);
		engine.setTrackGain (0, 0.5f);
		engine.setPositionSeconds (0.0);
		renderBlocks (engine, blocks, blockSize);

		check (engine.readTrackScope (0, buffer.data(), readCount) == readCount,
			   "the ring refills after a seek");
		check (near (rmsOf (buffer), toneRms * 0.5, 0.004), "gain 0.5 halves the captured track");
		std::fill (buffer.begin(), buffer.end(), 1.0f);
		engine.readTrackScope (1, buffer.data(), readCount);
		check (rmsOf (buffer) < 1e-9, "a muted track captures silence, not its old waveform");

		// Solo: only the soloed track is audible in its ring.
		for (size_t t = 0; t < engine.getTracks().size(); ++t)
		{
			engine.setTrackMute (t, false);
		}
		engine.setTrackGain (0, 1.0f);
		engine.setTrackSolo (1, true);
		engine.setPositionSeconds (0.0);
		renderBlocks (engine, blocks, blockSize);

		engine.readTrackScope (0, buffer.data(), readCount);
		check (rmsOf (buffer) < 1e-9, "a track silenced by someone else's solo captures silence");
		engine.readTrackScope (1, buffer.data(), readCount);
		check (near (rmsOf (buffer), toneRms, 0.006), "the soloed track captures its tone");
		engine.setTrackSolo (1, false);

		// Pan is applied after the capture point: hard left leaves the curve unchanged.
		engine.setTrackPan (0, -1.0f);
		engine.setPositionSeconds (0.0);
		renderBlocks (engine, blocks, blockSize);
		engine.readTrackScope (0, buffer.data(), readCount);
		check (near (rmsOf (buffer), toneRms, 0.006), "pan does not change the captured curve");
		engine.setTrackPan (0, 0.0f);

		// Wanted off stops writing; wanting it on again clears the rings.
		uint64_t endBeforeDisable = 0;
		engine.readTrackScope (0, buffer.data(), readCount, &endBeforeDisable);
		engine.setTrackScopeWanted (false);
		const uint32_t generationDisabled = engine.getTrackScopeGeneration();
		renderBlocks (engine, 4, blockSize);
		uint64_t endAfterDisable = 0;
		engine.readTrackScope (0, buffer.data(), readCount, &endAfterDisable);
		check (endAfterDisable == endBeforeDisable,
			   "with capture off the rings do not advance while the song plays");

		engine.setTrackScopeWanted (true);
		check (engine.getTrackScopeGeneration() != generationDisabled,
			   "turning capture back on bumps the generation");
		check (engine.readTrackScope (0, buffer.data(), readCount) == 0,
			   "turning capture back on hides samples from the previous visit");

		// Seek clears the rings; the next blocks fill them again.
		renderBlocks (engine, 4, blockSize);
		const uint32_t generationBeforeSeek = engine.getTrackScopeGeneration();
		engine.setPositionSeconds (0.1);
		check (engine.getTrackScopeGeneration() != generationBeforeSeek,
			   "a seek bumps the scope generation");
		check (engine.readTrackScope (0, buffer.data(), readCount) == 0,
			   "a seek clears the rings");

		// Stopping clears the rings too, so a stopped transport shows flat lines.
		engine.play();
		renderBlocks (engine, 4, blockSize);
		const uint32_t generationBeforeStop = engine.getTrackScopeGeneration();
		engine.stop();
		check (engine.getTrackScopeGeneration() != generationBeforeStop,
			   "stopping bumps the scope generation");
		check (engine.readTrackScope (0, buffer.data(), readCount) == 0,
			   "stopping clears the rings");

		// Mixer off has no per-track capture; switching it back restores the rings.
		const uint32_t generationBeforeMixerOff = engine.getTrackScopeGeneration();
		engine.setMixerEnabled (false);
		check (! engine.hasTrackScopes(), "mixer off means no per-track scopes");
		check (engine.getTrackScopeGeneration() != generationBeforeMixerOff,
			   "the mode switch bumps the generation");
		check (engine.getTrackScopeCapacity() == 0 && engine.readTrackScope (0, buffer.data(), readCount) == 0,
			   "and no rings are built in plain player mode");

		engine.setMixerEnabled (true);
		check (engine.hasTrackScopes(), "switching the mixer back on rebuilds the rings");

		// A sample-rate or block-size change rebuilds the rings at the new capacity.
		const uint32_t generationBeforeRate = engine.getTrackScopeGeneration();
		engine.prepare (96000.0, 1024);
		check (engine.getTrackScopeGeneration() != generationBeforeRate,
			   "prepare() with a new rate rebuilds the scope rings");
		check (engine.getTrackScopeCapacity() == ringCapacityFor (96000.0, 1024),
			   "the rebuilt rings are sized for the new rate and block");

		check (engine.getStarvedBlocks() == 0, "per-track capture never starves an audio block");

		file.deleteFile();
	}
}

void runTrackScopeTests (void)
{
	std::printf ("[scope] per-track scope: ring, triggers, display pipeline and capture\n");
	testWindowAndRingCapacity();
	testRing();
	testTriggerDetection();
	testComputeTrace();
	testWheelStepsAndAmplitudeZoom();
	testColorSlot();
	testEngineCapture();
}
