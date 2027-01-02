#pragma once

#include <juce_graphics/juce_graphics.h>

#include "Theme.h"

namespace toybox::ui
{

/** **The colour one mixer track strip draws with**, from a palette slot resolved by
	`playback::channelColorSlot()` (-1 = no family colour, which falls back to the theme's
	secondary text, like the keyboard and oscilloscope). The readability floor is applied once
	against the track surface so the pan arc and the fader fill share one value; the panel and
	the contrast test both call this, so the test asserts the production mapping rather than
	re-deriving it (design doc D6-D8). */
inline juce::Colour mixerStripColourForSlot (int slot)
{
	const juce::Colour raw = slot < 0 ? theme::secondaryText() : theme::channelColor (slot);
	return theme::readableColor (raw, theme::track(), theme::kGraphicContrastFloor);
}

} // namespace toybox::ui
