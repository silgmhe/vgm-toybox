#include "TitleBar.h"

#include <windows.h>
#include <dwmapi.h>

namespace toybox::standalone
{
namespace
{
	// DWMWINDOWATTRIBUTE values, kept as numbers with names so the build does not depend on a
	// Windows 11 SDK and an old SDK cannot silently pick the wrong member.
	constexpr DWORD kDarkModeAttribute = 20;			// DWMWA_USE_IMMERSIVE_DARK_MODE
	constexpr DWORD kDarkModeLegacyAttribute = 19;		// same attribute on Windows 10 1809-1903
	constexpr DWORD kBorderColorAttribute = 34;			// DWMWA_BORDER_COLOR (Windows 11 22000+)
	constexpr DWORD kCaptionColorAttribute = 35;		// DWMWA_CAPTION_COLOR (Windows 11 22000+)
	constexpr DWORD kTextColorAttribute = 36;			// DWMWA_TEXT_COLOR (Windows 11 22000+)
	constexpr DWORD kColorDefault = 0xFFFFFFFFu;		// DWMWA_COLOR_DEFAULT

	bool highContrastEnabled (void)
	{
		HIGHCONTRASTW info {};
		info.cbSize = sizeof (info);

		return SystemParametersInfoW (SPI_GETHIGHCONTRAST, sizeof (info), &info, 0) != FALSE
			   && (info.dwFlags & HCF_HIGHCONTRASTON) != 0;
	}

	HRESULT setBoolAttribute (HWND hwnd, DWORD attribute, BOOL value)
	{
		return DwmSetWindowAttribute (hwnd, static_cast<DWMWINDOWATTRIBUTE> (attribute),
									  &value, sizeof (value));
	}

	HRESULT setColorAttribute (HWND hwnd, DWORD attribute, COLORREF value)
	{
		return DwmSetWindowAttribute (hwnd, static_cast<DWMWINDOWATTRIBUTE> (attribute),
									  &value, sizeof (value));
	}

	void setDarkMode (HWND hwnd, bool dark)
	{
		const BOOL value = dark ? TRUE : FALSE;

		if (FAILED (setBoolAttribute (hwnd, kDarkModeAttribute, value)))
		{
			// Windows 10 1809-1903 knows the attribute as 19 (build 18985 moved it to 20;
			// Microsoft documents only Windows 11 22000+). Systems older than 1809 fail both
			// calls and keep the system's default light caption, which is the old behaviour.
			setBoolAttribute (hwnd, kDarkModeLegacyAttribute, value);
		}
	}

	void refreshFrame (HWND hwnd)
	{
		// DWM does not always repaint the non-client area after an attribute changes. Recalculate
		// the frame once without moving, resizing, restacking or activating the window.
		SetWindowPos (hwnd, nullptr, 0, 0, 0, 0,
					  SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
	}
}

void applyTitleBarStyle (juce::Component& window, const TitleBarStyle& style)
{
	auto* hwnd = static_cast<HWND> (window.getWindowHandle ());

	if (hwnd == nullptr)
	{
		return;
	}

	if (highContrastEnabled ())
	{
		// A high contrast theme draws its own caption; hand the title bar back to the system.
		setColorAttribute (hwnd, kBorderColorAttribute, kColorDefault);
		setColorAttribute (hwnd, kCaptionColorAttribute, kColorDefault);
		setColorAttribute (hwnd, kTextColorAttribute, kColorDefault);
		setDarkMode (hwnd, false);
		refreshFrame (hwnd);
		return;
	}

	setDarkMode (hwnd, style.darkChrome);

	// Windows 11 build 22000+ only: Windows 10 fails these calls and keeps the system caption for
	// the dark/light mode above, so the failure is deliberately ignored.
	setColorAttribute (hwnd, kCaptionColorAttribute, static_cast<COLORREF> (colorRefFor (style.caption)));
	setColorAttribute (hwnd, kTextColorAttribute, static_cast<COLORREF> (colorRefFor (style.text)));
	setColorAttribute (hwnd, kBorderColorAttribute, static_cast<COLORREF> (colorRefFor (style.border)));

	refreshFrame (hwnd);
}

} // namespace toybox::standalone
