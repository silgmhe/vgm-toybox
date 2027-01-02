#include "NumericSettings.h"

#include "SettingsDefaults.h"

#include "playback/MidiSequence.h"

#include <cstring>

namespace toybox::settings
{

const std::vector<NumericSetting>& numericSettings (void)
{
	// The keys are the ones already in settings.xml: they are written out rather than derived from
	// the names, because renaming one silently resets everybody's preference.
	//
	// The bounds are the ones the rest of the program uses - the MIDI bend range comes from the
	// sequencer that has to obey it, the note-off delay from the keyboard page's own header - so
	// there is no second copy of a range to drift.
	static const std::vector<NumericSetting> table
	{
		{ "midi.pitchBendRange", "settings.midi.range", "settings.midi.rangeHint",
		  midi::minPitchBendRange, midi::maxPitchBendRange, 1,
		  midi::pitchBendRange, "" },

		{ "keyboard.noteHoldMs", "settings.keyboard.noteHold", "",
		  keyboard::minNoteHoldMs, keyboard::maxNoteHoldMs, keyboard::noteHoldStepMs,
		  keyboard::defaultNoteHoldMs, " ms" },

		// The keyboard/mixer redraw rate. Renamed from `ui.refreshHz` when the oscilloscope got a
		// rate of its own: one key names one view's preference.
		{ "keyboard.refreshHz", "settings.keyboard.refreshHz", "settings.keyboard.refreshHzTooltip",
		  keyboard::minRefreshHz, keyboard::maxRefreshHz, 1,
		  keyboard::defaultRefreshHz, " Hz" },

		// The two stages of a rendered FM note. Milliseconds rather than seconds so they sit in
		// this table with the others instead of needing one of their own.
		{ "fm.sustainMs", "settings.fm.sustainLength", "",
		  fm::minSustainMs, fm::maxSustainMs, fm::sustainStepMs,
		  fm::defaultSustainMs, " ms" },

		{ "fm.releaseMs", "settings.fm.releaseLength", "",
		  fm::minReleaseMs, fm::maxReleaseMs, fm::releaseStepMs,
		  fm::defaultReleaseMs, " ms" },

		// The note an export renders at when the user pins one. A piano's range, because the
		// control exists to pick a playable note rather than to sweep the register.
		{ "fm.note", "settings.fm.note", "",
		  fm::minFixedNote, fm::maxFixedNote, 1,
		  fm::defaultFixedNote, "" },

		// The oscilloscope's window and redraw rate. The labels carry their units through the
		// suffix, so the page's value boxes read "33 ms" / "30 Hz" without a second formatting rule.
		{ "scope.windowMs", "settings.oscilloscope.windowMs", "",
		  scope::minWindowMs, scope::maxWindowMs, scope::windowStepMs,
		  scope::defaultWindowMs, " ms" },

		// How far one wheel notch moves a single tile's window or visual amplitude (D17).
		{ "scope.windowWheelStep",
		  "settings.oscilloscope.windowWheelStep", "settings.oscilloscope.windowWheelStepTooltip",
		  scope::minWheelStepPercent, scope::maxWheelStepPercent, scope::wheelStepPercentStep,
		  scope::defaultWheelStepPercent, " %" },

		{ "scope.refreshHz", "settings.oscilloscope.refreshHz", "settings.oscilloscope.refreshHzTooltip",
		  scope::minRefreshHz, scope::maxRefreshHz, scope::refreshStepHz,
		  scope::defaultRefreshHz, " Hz" },

		{ "scope.amplitudeWheelStep",
		  "settings.oscilloscope.amplitudeWheelStep", "settings.oscilloscope.amplitudeWheelStepTooltip",
		  scope::minWheelStepPercent, scope::maxWheelStepPercent, scope::wheelStepPercentStep,
		  scope::defaultWheelStepPercent, " %" },

		// The highest multiplier Alt+wheel can reach on one tile (D18). The suffix is UTF-8
		// U+00D7, matching the "1.25×" in the tile readout.
		{ "scope.maxAmplitudeZoom",
		  "settings.oscilloscope.maxAmplitudeZoom", "settings.oscilloscope.maxAmplitudeZoomTooltip",
		  scope::minMaxAmplitudeZoom, scope::maxMaxAmplitudeZoom, scope::maxAmplitudeZoomStep,
		  scope::defaultMaxAmplitudeZoom, "\xC3\x97" },

		// The mixer's peak-hold line: how long it stops at a new peak, then how fast it falls.
		{ "mixer.peakHoldMs", "settings.mixer.peakHold", "settings.mixer.peakHoldTooltip",
		  mixer::minPeakHoldMs, mixer::maxPeakHoldMs, mixer::peakHoldStepMs,
		  mixer::defaultPeakHoldMs, " ms" },

		{ "mixer.peakFallDbPerSec", "settings.mixer.peakFall", "settings.mixer.peakFallTooltip",
		  mixer::minPeakFallDbPerSec, mixer::maxPeakFallDbPerSec, mixer::peakFallStepDbPerSec,
		  mixer::defaultPeakFallDbPerSec, " dB/s" },
	};

	return table;
}

const NumericSetting* numericSetting (const char* key)
{
	for (const auto& setting : numericSettings ())
	{
		if (std::strcmp (setting.key, key) == 0)
		{
			return &setting;
		}
	}

	return nullptr;
}

} // namespace toybox::settings
