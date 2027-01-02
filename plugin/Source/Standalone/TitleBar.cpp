#include "TitleBar.h"

namespace toybox::standalone
{

TitleBarStyle titleBarStyleFor (const ui::theme::Palette& palette, ui::theme::Id id)
{
	return TitleBarStyle { id == ui::theme::Id::dark, palette.windowTop,
						   palette.primaryText, palette.border };
}

std::uint32_t colorRefFor (juce::Colour colour)
{
	// COLORREF is 0x00BBGGRR; a JUCE colour is ARGB. Swapping red and blue still compiles and
	// still yields a plausible colour, which is why the unit test pins exact values.
	return (std::uint32_t) colour.getRed ()
		 | ((std::uint32_t) colour.getGreen () << 8)
		 | ((std::uint32_t) colour.getBlue () << 16);
}

} // namespace toybox::standalone
