#pragma once

#include <cstdint>

#include <juce_gui_basics/juce_gui_basics.h>

#include "ui/Theme.h"

namespace toybox::standalone
{

/** The native title bar's colours for one palette (docs/desgin/2027-01-02-titlebar-theme.md §4.1).
	Kept platform-neutral so `titleBarStyleFor()` and `colorRefFor()` are ordinary functions the
	unit test can call without a window. */
struct TitleBarStyle
{
	bool darkChrome = false;
	juce::Colour caption;
	juce::Colour text;
	juce::Colour border;
};

/** The title bar follows the palette in force: `windowTop` as the caption so it meets the content
	gradient's top edge, `primaryText` for the title and `border` for the frame. `darkChrome` is
	the palette id, not a luminance guess: Windows' dark-mode flag and macOS's appearance name
	need the theme, and the two palettes are what define it. */
TitleBarStyle titleBarStyleFor (const ui::theme::Palette& palette, ui::theme::Id id);

/** Converts a colour to the Windows `COLORREF` byte order (`0x00BBGGRR`). Alpha is dropped: DWM
	caption colours are opaque. Portable so the byte order is asserted in a unit test on every
	platform, not only where `<windows.h>` is available. */
std::uint32_t colorRefFor (juce::Colour colour);

/** Applies `style` to a window that already has a native peer; no-op when it has none.
	Defined once per platform in TitleBar_windows.cpp, TitleBar_mac.mm or TitleBar_linux.cpp.
	Message thread only, like every window API it calls. */
void applyTitleBarStyle (juce::Component& window, const TitleBarStyle& style);

} // namespace toybox::standalone
