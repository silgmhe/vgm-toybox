#pragma once

#include <cmath>

#include <juce_core/juce_core.h>

#include "MeterScale.h"

namespace toybox::ui::meter
{

/** One bar's peak-hold state: the highest level it has reached and how much of the hold time is
	left before the line starts to fall (see docs/desgin/2027-01-02-mixer-meters-and-colours.md D1/D2).

	Pure data, no clock: the caller passes the real elapsed milliseconds, so the line's height
	does not depend on how often the mixer refreshes.
*/
struct PeakHold
{
	float heldLinear = 0.0f;		// 0 = no line
	float holdRemainingMs = 0.0f;	// 0 = free to fall
	float lastBarLevel = 0.0f;		// the bar at the previous advance (or at the reset)
	bool cleared = false;			// a reset wait: stay at zero until the bar rises again
};

/** The state a meter enters when the user clears its line: held at zero, and trusting only a bar
	that rises above `barLevel` as a new peak afterwards. The decaying bar left over from the old
	sound must not re-seed the line (design doc §4.3). */
inline PeakHold clearPeakHold (float barLevel)
{
	PeakHold state;
	state.lastBarLevel = juce::jmax (0.0f, barLevel);
	state.cleared = true;
	return state;
}

/** The line's height: thinner than the bar so it reads as a mark, not as a second level. */
inline constexpr float peakLineThickness = 1.5f;

/** The line is drawn semi-transparent so it stays secondary to the level bars it marks (D4). */
inline constexpr float peakLineAlpha = 0.68f;

/** How far the held position must exceed the bar's position before the line is drawn: at the
	bar's top the two coincide and a line there would read as part of the bar (D1). */
inline constexpr float peakLineEpsilon = 0.0005f;

/** Whether a bar's peak-hold line is drawn: it has a held level and sits above the bar's top.
	The painter and the harness's `mixerLine` query both call this, so "is the line visible"
	has one answer. */
inline bool peakLineShown (float heldLevel, float barLevel)
{
	return heldLevel > 0.0f
		&& levelToPosition (heldLevel) > levelToPosition (barLevel) + peakLineEpsilon;
}

/** Whether a held level is above 0 dBFS - the threshold for the warning colour. */
inline bool isOverZeroDb (float linearLevel)
{
	return linearLevel > 1.0f;
}

/** Advances one bar's peak hold by `elapsedMs` of real time.

	`currentLevel` is the bar's level for this tick (already decayed by MixerPanel). A new peak
	raises the line and restarts the hold; otherwise the hold time is spent first and only the
	part of the interval after it makes the line fall at `fallDbPerSec`. The line never falls
	below the bar, and it settles at exactly zero once it reaches `minDb` so the mixer can stop
	repainting. While `cleared` the line stays at zero and only a bar that rises above the level
	at the reset counts as a new peak - the decaying bar is not one.
*/
inline PeakHold advancePeakHold (PeakHold state, float currentLevel, float elapsedMs,
								 int holdMs, float fallDbPerSec)
{
	currentLevel = juce::jmax (0.0f, currentLevel);
	elapsedMs = juce::jmax (0.0f, elapsedMs);

	const float previousBar = state.lastBarLevel;
	state.lastBarLevel = currentLevel;

	if (state.cleared)
	{
		if (currentLevel > previousBar && currentLevel > 0.0f)
		{
			state.cleared = false;
			state.heldLinear = currentLevel;
			state.holdRemainingMs = (float) juce::jmax (0, holdMs);
		}
		else
		{
			state.heldLinear = 0.0f;
			state.holdRemainingMs = 0.0f;
		}

		return state;
	}

	if (currentLevel > state.heldLinear)
	{
		state.heldLinear = currentLevel;
		state.holdRemainingMs = (float) juce::jmax (0, holdMs);
		return state;
	}

	float fallMs = elapsedMs;

	if (state.holdRemainingMs > 0.0f && fallMs > 0.0f)
	{
		const float used = juce::jmin (state.holdRemainingMs, fallMs);
		state.holdRemainingMs -= used;
		fallMs -= used;
	}

	if (fallMs > 0.0f && state.heldLinear > 0.0f)
	{
		float heldDb = 20.0f * std::log10 (state.heldLinear);
		heldDb -= juce::jmax (0.0f, fallDbPerSec) * fallMs * 0.001f;
		state.heldLinear = (heldDb <= minDb) ? 0.0f : std::pow (10.0f, heldDb / 20.0f);
	}

	if (state.heldLinear < currentLevel)
	{
		state.heldLinear = currentLevel;
	}

	return state;
}

} // namespace toybox::ui::meter
