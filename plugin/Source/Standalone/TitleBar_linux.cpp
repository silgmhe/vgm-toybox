#include "TitleBar.h"

namespace toybox::standalone
{

void applyTitleBarStyle (juce::Component&, const TitleBarStyle&)
{
	// Window decorations on Linux belong to the window manager or compositor, and neither
	// X11/EWMH nor XDG gives a client a portable way to colour them (research doc
	// 2027-01-02-titlebar-theme.md §3.3). A no-op keeps the call site identical on all three
	// platforms; the title bar follows the desktop's own theme.
}

} // namespace toybox::standalone
