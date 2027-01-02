#import <Cocoa/Cocoa.h>

#include "TitleBar.h"

namespace toybox::standalone
{

void applyTitleBarStyle (juce::Component& window, const TitleBarStyle& style)
{
	NSView* view = (__bridge NSView*) window.getWindowHandle ();
	NSWindow* nsWindow = view != nil ? [view window] : nil;

	if (nsWindow == nil)
	{
		return;
	}

	// Window-level: JUCE forces its content view to Aqua (juce_NSViewComponentPeer_mac.mm:265),
	// so only the system-drawn frame - title bar, title text and traffic lights - follows the
	// theme while the Toybox UI keeps painting its own colours. Aqua/DarkAqua are macOS 10.14+,
	// below this project's 10.15 floor (README.md).
	NSString* appearanceName = style.darkChrome ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua;
	[nsWindow setAppearance: [NSAppearance appearanceNamed: appearanceName]];
}

} // namespace toybox::standalone
