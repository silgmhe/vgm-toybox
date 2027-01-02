#include "SettingsOverlay.h"

#include "FontChooserDialog.h"
#include "KeyboardLayout.h"
#include "Theme.h"
#include "Standalone/StandaloneHooks.h"
#include "UiFont.h"
#include "playback/MidiSequence.h"
#include "settings/NumericSettings.h"
#include "settings/SettingsDefaults.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace toybox::ui
{

namespace
{
	// The panel, and how it divides: a title strip, a sidebar next to the pages, a footer with the
	// one way out that is always in the same place.
	// The height is a floor rather than a fixed size: the panel shrinks with the window (see
	// panelBounds), and the General page needs the fifth row - the tray switch - to fit at the
	// window's own minimum height.
	// Grown from 640 by 500 when both pages gained a row: General has five switches and the path
	// block, and Keyboard carries five settings of its own. At the smaller height the footer
	// buttons were pushed into each other. Grown again to 620 when the oscilloscope page reached
	// ten rows (two wheel-step sliders and the muted-display choice), and to 660 when the
	// maximum amplitude zoom became the eleventh row.
	constexpr int kPanelWidth = 720;
	constexpr int kPanelHeight = 660;
	constexpr int kPanelPadding = 18;
	constexpr int kTitleHeight = 22;
	constexpr int kTitleGap = 12;
	constexpr int kSidebarWidth = 150;
	constexpr int kSidebarGap = 14;
	constexpr int kFooterGap = 12;
	constexpr int kFooterHeight = 32;		// a button face is 28: the bounds are face + 2*inset
	constexpr int kHeadingHeight = 46;
	// The Language explanation is a full translated sentence and does not fit on one line at
	// the page width. Its heading reserves a second line instead of letting JUCE squash the
	// glyphs horizontally; the page has the room, the General page does not.
	constexpr int kTwoLineHeadingHeight = 64;

	/** Colours for a slider's value box.

		The box is a Label the slider creates from its own LookAndFeel colours when setTextBoxStyle()
		runs, and it keeps that copy for good. If the look and feel was built before the theme was
		known, the copy is white - white text on a white card, invisible until a theme switch
		rebuilds it. That is the reported symptom exactly: numbers missing on a light theme until
		someone switches away and back, and visible when the box is being edited because the editor
		draws with its own colours.

		Only one page used to do this, so only that page was safe. Every page with a value box does
		it now, at construction and again whenever the look and feel changes.
	*/
	void colourSliderTextBox (juce::Slider& slider)
	{
		slider.setColour (juce::Slider::textBoxTextColourId, theme::primaryText());
		slider.setColour (juce::Slider::textBoxBackgroundColourId, theme::card());
		slider.setColour (juce::Slider::textBoxOutlineColourId, theme::border());
		slider.setColour (juce::Slider::textBoxHighlightColourId, theme::accent().withAlpha (0.25f));
	}

	/** Every slider under `parent`, coloured. Recursive because the pages nest their rows. */
	void colourSlidersIn (juce::Component& parent)
	{
		for (auto* child : parent.getChildren ())
		{
			if (auto* slider = dynamic_cast<juce::Slider*> (child))
			{
				colourSliderTextBox (*slider);
			}

			colourSlidersIn (*child);
		}
	}

	/** How tall `text` needs to be at `width`, so a hint can be given the lines it needs.

		A fixed height is right for one sentence in one language and wrong elsewhere: the MIDI page's
		root hint is three lines in Chinese and four in English at this width, and thirty-two pixels
		took two and ended the rest in an ellipsis.
	*/
	int wrappedHeight (const juce::String& text, const juce::Font& font, int width)
	{
		juce::AttributedString block;
		block.setFont (font);
		block.setJustification (juce::Justification::topLeft);
		block.append (text);

		juce::TextLayout layout;
		layout.createLayout (block, (float) juce::jmax (1, width));

		return (int) std::ceil (layout.getHeight ());
	}
	constexpr int kThemeChoiceGroup = 1;	// one radio group per page, so any number will do

	/** The heading both pages start with: what the page is, then what it does. */
	void paintHeading (juce::Graphics& g, const juce::String& title, const juce::String& explanation,
					   juce::Rectangle<int> bounds, int headingHeight = kHeadingHeight,
					   int maximumLines = 1)
	{
		auto area = bounds.reduced (kPanelPadding, 0).removeFromTop (headingHeight);
		auto titleArea = area.removeFromTop (24);

		g.setColour (theme::primaryText());
		g.setFont (juce::Font (juce::FontOptions (16.0f, juce::Font::bold)));
		g.drawText (title, titleArea, juce::Justification::centredLeft, false);

		g.setColour (theme::secondaryText());
		g.setFont (juce::Font (juce::FontOptions (12.5f)));
		// A fitted text with no narrowing at all: if a translation ever outgrows even the
		// reserved lines, the type is scaled down evenly rather than pressed together. 0.85 was
		// the old floor and it bought a line at the cost of visibly thinner glyphs - which is the
		// same trade, just smaller.
		g.drawFittedText (explanation, area, juce::Justification::centredLeft, maximumLines, 1.0f);
	}

	/** Where the controls go: under the heading, both pages starting at the same place. */
	juce::Rectangle<int> pageContent (juce::Rectangle<int> bounds, int headingHeight = kHeadingHeight)
	{
		auto area = bounds.reduced (kPanelPadding, 0);
		area.removeFromTop (headingHeight);
		return area;
	}

	/**
		One row of the sidebar.

		`page` is the page it shows, and -1 for the root: the root is a heading rather than a choice,
		and `TreeViewItem::canBeSelected()` is the switch that says so. It is never drawn at all
		(see `setRootItemVisible` below) - it exists to hold the rows; adding a page is one row
		here, one `addSubItem`, one `pages.addView` and one PageIndex entry.
	*/
	class CategoryItem : public juce::TreeViewItem
	{
	public:
		CategoryItem (const juce::String& itemId, const juce::String& nameKey, int pageIndex,
					  std::function<void (int)> onPicked)
			: id (itemId), titleKey (nameKey), page (pageIndex), picked (std::move (onPicked))
		{
			refreshLabel ();
		}

		/** The row's text, asked for again rather than stored: the key is what the row knows, and
			the language it is showing can change under it. */
		void refreshLabel (void) { setLabel (i18n::tr (titleKey)); }

		bool canBeSelected (void) const override { return page >= 0; }
		bool mightContainSubItems (void) override { return page < 0; }
		int getItemHeight (void) const override { return 26; }
		juce::String getUniqueName (void) const override { return "settings.category." + id; }
		int getPageIndex (void) const { return page; }

		/** The id this row was registered under, which is the one `settings/<id>` in a test script
			reaches for. A `TreeViewItem` is not a Component, so there is no component id to click -
			this is what takes its place. */
		const juce::String& getItemId (void) const { return id; }

		void setLabel (const juce::String& newName)
		{
			name = newName;
			repaintItem();
		}

		void paintItem (juce::Graphics& g, int width, int height) override
		{
			const bool isPage = page >= 0;
			const bool chosen = isPage && isSelected();

			g.setColour (isPage ? (chosen ? theme::accent() : theme::primaryText())
								: theme::secondaryText());
			g.setFont (juce::Font (juce::FontOptions (isPage ? 13.5f : 12.0f,
														isPage && chosen ? juce::Font::bold
																		 : juce::Font::plain)));
			g.drawText (name, juce::Rectangle<int> (0, 0, width, height).reduced (10, 0),
						juce::Justification::centredLeft, true);
		}

		void itemSelectionChanged (bool nowSelected) override
		{
			if (nowSelected && picked != nullptr)
			{
				picked (page);
			}
		}

	private:
		juce::String id;
		juce::String titleKey;		// the i18n key, not the text: see refreshLabel()
		juce::String name;
		int page;
		std::function<void (int)> picked;
	};

}

//==============================================================================
// Appearance

AppearanceSettingsPage::AppearanceSettingsPage (void)
{
	themeSectionLabel.setComponentID ("settings.appearance.theme");
	fontSectionLabel.setComponentID ("settings.appearance.font");
	lightButton.setComponentID ("settings.theme.light");
	darkButton.setComponentID ("settings.theme.dark");
	followButton.setComponentID ("settings.theme.followSystem");
	currentLabel.setComponentID ("settings.theme.current");
	fontValue.setComponentID ("settings.appearance.font.value");
	chooseFontButton.setComponentID ("settings.appearance.font.choose");
	fontHint.setComponentID ("settings.appearance.font.hint");
	restartLabel.setComponentID ("settings.appearance.font.restart");

	// Light and Dark are radio buttons: JUCE keeps a group exclusive by itself, and clicking the
	// one that is already on does nothing - which is what the store does with that click too, so
	// the two agree about it without either of them having to tell the other.
	lightButton.setClickingTogglesState (true);
	darkButton.setClickingTogglesState (true);
	lightButton.setRadioGroupId (kThemeChoiceGroup);
	darkButton.setRadioGroupId (kThemeChoiceGroup);
	lightButton.onClick = [this] { select (toybox::settings::SettingsStore::ThemeMode::light); };
	darkButton.onClick = [this] { select (toybox::settings::SettingsStore::ThemeMode::dark); };

	// The checkbox is the third choice again - the same stored value the Theme menu's last item
	// carries - so turning it off has to leave a mode behind: the palette that is in force at that
	// moment, which is the one the user is looking at.
	followButton.onClick = [this]
	{
		using Mode = toybox::settings::SettingsStore::ThemeMode;

		select (followButton.getToggleState() ? Mode::followSystem
											  : (theme::systemTheme() == theme::Id::dark ? Mode::dark
																						 : Mode::light));
	};

	themeSectionLabel.setFont (juce::Font (juce::FontOptions (12.5f, juce::Font::bold)));
	fontSectionLabel.setFont (juce::Font (juce::FontOptions (12.5f, juce::Font::bold)));
	themeSectionLabel.setJustificationType (juce::Justification::centredLeft);
	fontSectionLabel.setJustificationType (juce::Justification::centredLeft);

	currentLabel.setFont (juce::Font (juce::FontOptions (12.5f)));
	currentLabel.setJustificationType (juce::Justification::centredLeft);

	fontValue.setFont (juce::Font (juce::FontOptions (13.0f)));
	fontValue.setJustificationType (juce::Justification::centredLeft);

	fontHint.setFont (juce::Font (juce::FontOptions (12.5f)));
	fontHint.setJustificationType (juce::Justification::topLeft);
	fontHint.setMinimumHorizontalScale (1.0f);

	restartLabel.setFont (juce::Font (juce::FontOptions (12.0f)));
	restartLabel.setJustificationType (juce::Justification::centredLeft);

	chooseFontButton.onClick = [this] { chooseFont(); };

	addAndMakeVisible (themeSectionLabel);
	addAndMakeVisible (fontSectionLabel);
	addAndMakeVisible (lightButton);
	addAndMakeVisible (darkButton);
	addAndMakeVisible (followButton);
	addAndMakeVisible (currentLabel);
	addAndMakeVisible (fontValue);
	addAndMakeVisible (chooseFontButton);
	addAndMakeVisible (fontHint);
	addAndMakeVisible (restartLabel);

	refreshLanguage();
	lookAndFeelChanged();
}

void AppearanceSettingsPage::refreshLanguage (void)
{
	themeSectionLabel.setText (i18n::tr ("settings.theme"), juce::dontSendNotification);
	fontSectionLabel.setText (i18n::tr ("settings.appearance.font"), juce::dontSendNotification);
	lightButton.setButtonText (i18n::tr ("settings.theme.light"));
	darkButton.setButtonText (i18n::tr ("settings.theme.dark"));
	followButton.setButtonText (i18n::tr ("settings.theme.followSystem"));
	chooseFontButton.setButtonText (i18n::tr ("settings.appearance.font.choose"));
	fontHint.setText (i18n::tr ("settings.appearance.font.hint"), juce::dontSendNotification);
	restartLabel.setText (i18n::tr ("settings.appearance.font.restart"), juce::dontSendNotification);
	refresh();
	repaint();
}

void AppearanceSettingsPage::select (toybox::settings::SettingsStore::ThemeMode mode)
{
	toybox::settings::SettingsStore::getInstance().setThemeMode (mode);

	// The refresh is here and not in a change listener because a click on the option that is
	// already on changes nothing in the store (SettingsStore.cpp:106-109) - it broadcasts nothing,
	// and the page still has to be left showing what is stored rather than what was clicked.
	refresh();
}

void AppearanceSettingsPage::chooseFont (void)
{
	auto& store = toybox::settings::SettingsStore::getInstance();

	auto dialog = std::make_unique<FontChooserDialog> (store.getFontMode(), store.getFontFamily());

	juce::Component::SafePointer<AppearanceSettingsPage> safeThis (this);

	dialog->onAccept = [safeThis] (toybox::settings::SettingsStore::FontMode mode,
								   const juce::String& family)
	{
		if (safeThis == nullptr)
		{
			return;
		}

		toybox::settings::SettingsStore::getInstance().setFontSelection (mode, family);
		safeThis->refresh();
	};

	juce::DialogWindow::LaunchOptions options;
	options.content.setOwned (dialog.release());
	options.dialogTitle = i18n::tr ("settings.appearance.font.dialogTitle");
	options.dialogBackgroundColour = theme::card();
	options.componentToCentreAround = this;
	options.escapeKeyTriggersCloseButton = true;
	options.useNativeTitleBar = true;
	options.resizable = false;

	// create() + enterModalState() is what launchAsync() does, split so the standalone can apply
	// the palette to the native title bar before the dialog is first shown. Plugins leave the
	// hook empty and keep the system title bar.
	auto* window = options.create ();

	if (auto& table = toybox::standalone::hooks(); table.applyWindowTitleBar != nullptr)
	{
		table.applyWindowTitleBar (*window);
	}

	window->enterModalState (true, nullptr, true);
}

void AppearanceSettingsPage::refresh (void)
{
	auto& store = toybox::settings::SettingsStore::getInstance();
	const auto mode = store.getThemeMode();

	lightButton.setToggleState (mode == toybox::settings::SettingsStore::ThemeMode::light,
								juce::dontSendNotification);
	darkButton.setToggleState (mode == toybox::settings::SettingsStore::ThemeMode::dark,
							   juce::dontSendNotification);
	followButton.setToggleState (mode == toybox::settings::SettingsStore::ThemeMode::followSystem,
								 juce::dontSendNotification);

	// Only while following: the line says what that choice means right now, and on a platform that
	// cannot answer it says Light - which is the documented fallback, not a broken switch
	// (docs/desgin/settings-and-theme-design.md section 8). The row is reserved either way, so the
	// page does not jump as the checkbox is clicked.
	const bool following = mode == toybox::settings::SettingsStore::ThemeMode::followSystem;
	currentLabel.setText (describeFollowSystem(), juce::dontSendNotification);
	currentLabel.setVisible (following);

	const auto fontMode = store.getFontMode();
	const auto family = store.getFontFamily();
	const auto resolved = fonts::resolvedFamily (fontMode, family);
	const bool customMissing = fontMode == toybox::settings::SettingsStore::FontMode::custom
		&& family.isNotEmpty()
		&& ! fonts::isInstalled (family);

	if (customMissing)
	{
		fontValue.setText (i18n::tr ("settings.appearance.font.missing", family),
						   juce::dontSendNotification);
	}
	else if (fontMode == toybox::settings::SettingsStore::FontMode::custom)
	{
		fontValue.setText (resolved, juce::dontSendNotification);
	}
	else
	{
		fontValue.setText (i18n::tr ("settings.appearance.font.systemValue"),
						   juce::dontSendNotification);
	}
}

juce::String AppearanceSettingsPage::describeFollowSystem (void) const
{
	const auto effective = theme::systemTheme() == theme::Id::dark
		? i18n::tr ("settings.theme.dark")
		: i18n::tr ("settings.theme.light");
	return i18n::tr ("settings.theme.following", effective);
}

void AppearanceSettingsPage::paint (juce::Graphics& g)
{
	paintHeading (g, i18n::tr ("settings.appearance"),
				  i18n::tr ("settings.appearance.explanation"), getLocalBounds());
}

void AppearanceSettingsPage::resized (void)
{
	auto area = pageContent (getLocalBounds());

	themeSectionLabel.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto choices = area.removeFromTop (kFooterHeight);
	lightButton.setBounds (choices.removeFromLeft (96));
	choices.removeFromLeft (theme::rowGap);
	darkButton.setBounds (choices.removeFromLeft (96));

	area.removeFromTop (theme::cardGap + 2);
	followButton.setBounds (area.removeFromTop (24).removeFromLeft (220));

	area.removeFromTop (4);
	currentLabel.setBounds (area.removeFromTop (18));

	area.removeFromTop (theme::cardGap + 6);

	fontSectionLabel.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto fontRow = area.removeFromTop (kFooterHeight);
	chooseFontButton.setBounds (fontRow.removeFromRight (104));
	fontRow.removeFromRight (8);
	fontValue.setBounds (fontRow);

	area.removeFromTop (6);
	fontHint.setBounds (area.removeFromTop (34));
	area.removeFromTop (4);
	restartLabel.setBounds (area.removeFromTop (18));
}

void AppearanceSettingsPage::lookAndFeelChanged (void)
{
	// The one colour this page sets on a control it owns: the options and the checkbox take the
	// LookAndFeel's own (card face, accent while on, primary text), which is the point of them
	// being LNF-coloured at all - see PluginEditor::lookAndFeelChanged.
	themeSectionLabel.setColour (juce::Label::textColourId, theme::secondaryText());
	fontSectionLabel.setColour (juce::Label::textColourId, theme::secondaryText());
	currentLabel.setColour (juce::Label::textColourId, theme::secondaryText());
	fontValue.setColour (juce::Label::textColourId, theme::primaryText());
	fontHint.setColour (juce::Label::textColourId, theme::secondaryText());
	restartLabel.setColour (juce::Label::textColourId, theme::secondaryText());
}

//==============================================================================
// General

GeneralSettingsPage::GeneralSettingsPage (void)
{
	// The standalone's "double-click a song" behaviour (Source/Standalone/StandaloneApp.cpp). On
	// Windows it is a real choice, so it is a switch; on macOS the Finder hands the document to the
	// running application whatever this says, so the row states the fact instead of pretending to
	// offer a second option; on Linux there is no hand-over to configure at all.
	//
	// Both shapes carry the same ID on purpose: the row is a choice on Windows and a statement of
	// fact on macOS, and a script asking "is the reuse row here?" should not have to know which.
   #if JUCE_WINDOWS
	reuseWindowButton.setComponentID ("settings.general.reuseWindow");
	reuseWindowButton.onClick = [this]
	{
		toybox::settings::SettingsStore::getInstance().setReuseWindow (reuseWindowButton.getToggleState());
		refresh();
	};
	addAndMakeVisible (reuseWindowButton);
   #elif JUCE_MAC
	reuseWindowNote.setComponentID ("settings.general.reuseWindow");
	reuseWindowNote.setFont (juce::Font (juce::FontOptions (13.0f)));
	addAndMakeVisible (reuseWindowNote);
   #endif

   #if JUCE_WINDOWS || JUCE_MAC
	reuseWindowHint.setComponentID ("settings.general.reuseWindowHint");
	reuseWindowHint.setFont (juce::Font (juce::FontOptions (12.0f)));
	reuseWindowHint.setJustificationType (juce::Justification::topLeft);
	reuseWindowHint.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (reuseWindowHint);
   #endif

	// Not standalone-only: the status line is in both builds, and so is the question this answers.
	paintStatsButton.setComponentID ("settings.general.paintStats");
	paintStatsButton.onClick = [this]
	{
		toybox::settings::SettingsStore::getInstance().setPaintStats (paintStatsButton.getToggleState());
		refresh();
	};
	addAndMakeVisible (paintStatsButton);

	// The standalone reopens the song it had loaded when it last quit (restoreLastSongIfNeeded()
	// in Source/PluginEditor.cpp; the value lives in SettingsStore). A plugin takes its song from
	// the host's project, so it never gets this row: there is no "last time the app was open".
	if (toybox::standalone::available())
	{
		restoreLastSongButton.setComponentID ("settings.general.restoreLastSong");
		restoreLastSongButton.onClick = [this]
		{
			toybox::settings::SettingsStore::getInstance().setRestoreLastSong (
				restoreLastSongButton.getToggleState());
			refresh();
		};
		addAndMakeVisible (restoreLastSongButton);

		restoreLastSongHint.setComponentID ("settings.general.restoreLastSongHint");
		restoreLastSongHint.setFont (juce::Font (juce::FontOptions (12.0f)));
		restoreLastSongHint.setJustificationType (juce::Justification::topLeft);
		restoreLastSongHint.setMinimumHorizontalScale (1.0f);
		addAndMakeVisible (restoreLastSongHint);

		closeToTrayButton.setComponentID ("settings.general.closeToTray");
		closeToTrayButton.onClick = [this]
		{
			toybox::settings::SettingsStore::getInstance().setCloseToTray (
				closeToTrayButton.getToggleState());
			refresh();
		};
		addAndMakeVisible (closeToTrayButton);

		closeToTrayHint.setComponentID ("settings.general.closeToTrayHint");
		closeToTrayHint.setFont (juce::Font (juce::FontOptions (12.0f)));
		closeToTrayHint.setJustificationType (juce::Justification::topLeft);
		closeToTrayHint.setMinimumHorizontalScale (1.0f);
		addAndMakeVisible (closeToTrayHint);

	   #if JUCE_LINUX
		// The one platform where the icon is not part of the desktop: a session without a
		// notification area accepts the call and shows nothing. Red and bold because that is a
		// way to lose the window, not a preference.
		closeToTrayWarning.setComponentID ("settings.general.closeToTrayWarning");
		closeToTrayWarning.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
		closeToTrayWarning.setJustificationType (juce::Justification::topLeft);
		closeToTrayWarning.setMinimumHorizontalScale (1.0f);
		addAndMakeVisible (closeToTrayWarning);
	   #endif
	}

	fileCaption.setComponentID ("settings.general.pathCaption");
	fileCaption.setFont (juce::Font (juce::FontOptions (12.5f)));

	pathLabel.setComponentID ("settings.general.path");
	pathLabel.setFont (juce::Font (juce::FontOptions (13.0f)));
	pathLabel.setJustificationType (juce::Justification::centredLeft);
	// A path is longer than any panel this window will ever have, and it is the one label here
	// whose whole content matters, so it shrinks instead of being cut off with an ellipsis.
	pathLabel.setMinimumHorizontalScale (1.0f);

	openFolderButton.setComponentID ("settings.general.openFolder");
	openFolderButton.onClick = []
	{
		// The folder, not the file: it is what someone looking for "where is this stored" wants,
		// and it works before the first write, when there is no file to reveal yet.
		auto folder = toybox::settings::SettingsStore::settingsDirectory();
		folder.createDirectory();
		folder.revealToUser();
	};

	resetButton.setComponentID ("settings.general.reset");
	resetButton.onClick = [this]
	{
		// One call, and the store tells every window about it - the palette of the window this
		// panel sits in is one of the things that changes back under it.
		toybox::settings::SettingsStore::getInstance().resetToDefaults();
		refresh();
	};

	errorLabel.setComponentID ("settings.general.error");
	errorLabel.setFont (juce::Font (juce::FontOptions (12.5f)));
	errorLabel.setJustificationType (juce::Justification::centredLeft);

	addAndMakeVisible (fileCaption);
	addAndMakeVisible (pathLabel);
	addAndMakeVisible (openFolderButton);
	addAndMakeVisible (resetButton);
	addAndMakeVisible (errorLabel);

	refreshLanguage();
	lookAndFeelChanged();
}

void GeneralSettingsPage::refreshLanguage (void)
{
   #if JUCE_WINDOWS
	reuseWindowButton.setButtonText (i18n::tr ("settings.general.reuseWindow"));
	reuseWindowButton.setTooltip (i18n::tr ("settings.general.reuseWindowTooltip"));
	reuseWindowHint.setText (i18n::tr ("settings.general.reuseWindowHint"), juce::dontSendNotification);
   #elif JUCE_MAC
	reuseWindowNote.setText (i18n::tr ("settings.general.reuseWindowAlways"),
							 juce::dontSendNotification);
	reuseWindowHint.setText (i18n::tr ("settings.general.reuseWindowMacHint"),
							 juce::dontSendNotification);
   #endif

	paintStatsButton.setButtonText (i18n::tr ("settings.general.paintStats"));
	paintStatsButton.setTooltip (i18n::tr ("settings.general.paintStatsTooltip"));

	if (toybox::standalone::available())
	{
		restoreLastSongButton.setButtonText (i18n::tr ("settings.general.restoreLastSong"));
		restoreLastSongButton.setTooltip (i18n::tr ("settings.general.restoreLastSongTooltip"));
		restoreLastSongHint.setText (i18n::tr ("settings.general.restoreLastSongHint"),
									 juce::dontSendNotification);

		closeToTrayButton.setButtonText (i18n::tr ("settings.general.closeToTray"));
		closeToTrayButton.setTooltip (i18n::tr ("settings.general.closeToTrayTooltip"));
		closeToTrayHint.setText (i18n::tr ("settings.general.closeToTrayHint"),
								 juce::dontSendNotification);

	   #if JUCE_LINUX
		closeToTrayWarning.setText (i18n::tr ("settings.general.closeToTrayWarning"),
									juce::dontSendNotification);
	   #endif
	}

	fileCaption.setText (i18n::tr ("settings.general.settingsFile"), juce::dontSendNotification);
	openFolderButton.setButtonText (i18n::tr ("settings.general.openFolder"));
	resetButton.setButtonText (i18n::tr ("settings.general.restoreDefaults"));

	refresh();
	repaint();
}

void GeneralSettingsPage::refresh (void)
{
	auto& store = toybox::settings::SettingsStore::getInstance();

	paintStatsButton.setToggleState (store.getPaintStats(), juce::dontSendNotification);

   #if JUCE_WINDOWS
	// Stored, not read back from anything else: a second launch reads the file before any window
	// exists, so the file is the only authority (SettingsStore.h says why).
	reuseWindowButton.setToggleState (store.getReuseWindow(), juce::dontSendNotification);
   #endif

	if (toybox::standalone::available())
	{
		restoreLastSongButton.setToggleState (store.getRestoreLastSong(),
											  juce::dontSendNotification);
		closeToTrayButton.setToggleState (store.getCloseToTray(), juce::dontSendNotification);
	}

	pathLabel.setText (toybox::settings::SettingsStore::settingsFile().getFullPathName(),
					   juce::dontSendNotification);

	// The store writes every change as it happens, so this is the answer to the last write it
	// attempted: a host that forbids the file, a read-only profile. It is said on one quiet line
	// and the window carries on - losing a preference is not a reason to fail (section 4).
	const auto error = store.lastError();
	errorLabel.setText (error, juce::dontSendNotification);
	errorLabel.setVisible (error.isNotEmpty());
}

void GeneralSettingsPage::paint (juce::Graphics& g)
{
	paintHeading (g, i18n::tr ("settings.general"),
				  i18n::tr ("settings.general.explanation"), getLocalBounds());
}

void GeneralSettingsPage::resized (void)
{
	auto area = pageContent (getLocalBounds());

   #if JUCE_WINDOWS
	reuseWindowButton.setBounds (area.removeFromTop (24));
	reuseWindowHint.setBounds (area.removeFromTop (34));
	area.removeFromTop (theme::cardGap);
   #elif JUCE_MAC
	reuseWindowNote.setBounds (area.removeFromTop (20));
	reuseWindowHint.setBounds (area.removeFromTop (34));
	area.removeFromTop (theme::cardGap);
   #endif

	if (toybox::standalone::available())
	{
		restoreLastSongButton.setBounds (area.removeFromTop (24));
		restoreLastSongHint.setBounds (area.removeFromTop (34));
		area.removeFromTop (theme::cardGap);

		closeToTrayButton.setBounds (area.removeFromTop (24));
		closeToTrayHint.setBounds (area.removeFromTop (34));
		area.removeFromTop (theme::cardGap);

	   #if JUCE_LINUX
		closeToTrayWarning.setBounds (area.removeFromTop (34));
		area.removeFromTop (theme::cardGap);
	   #endif
	}

	paintStatsButton.setBounds (area.removeFromTop (24));
	area.removeFromTop (theme::cardGap);

	fileCaption.setBounds (area.removeFromTop (16));
	pathLabel.setBounds (area.removeFromTop (20));

	// Tighter than the gaps above: the switch rows need the height, and the path and its
	// buttons still read as one block at this distance.
	area.removeFromTop (theme::cardGap);
	auto buttons = area.removeFromTop (kFooterHeight);
	openFolderButton.setBounds (buttons.removeFromLeft (112));
	buttons.removeFromLeft (theme::rowGap);
	resetButton.setBounds (buttons.removeFromLeft (146));

	area.removeFromTop (theme::cardGap);
	errorLabel.setBounds (area.removeFromTop (18));
}

void GeneralSettingsPage::lookAndFeelChanged (void)
{
	// The caption is an explanation and the error line is a warning; the path itself is read, so
	// it takes the LookAndFeel's primary text colour and needs nothing said about it here. The
	// reuse note is a read value like the path; its hint is the explanation.
	fileCaption.setColour (juce::Label::textColourId, theme::secondaryText());
	reuseWindowHint.setColour (juce::Label::textColourId, theme::secondaryText());
	reuseWindowNote.setColour (juce::Label::textColourId, theme::primaryText());
	restoreLastSongHint.setColour (juce::Label::textColourId, theme::secondaryText());
	closeToTrayHint.setColour (juce::Label::textColourId, theme::secondaryText());
	closeToTrayWarning.setColour (juce::Label::textColourId, theme::error());
	errorLabel.setColour (juce::Label::textColourId, theme::error());
}

//==============================================================================
// Audio

NesSettingsPage::NesSettingsPage (void)
{
	caption.setFont (juce::Font (juce::FontOptions (12.5f)));
	caption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (caption);

	secondsSlider.setComponentID ("settings.nes.duration");
	secondsSlider.setSliderStyle (juce::Slider::LinearHorizontal);
	secondsSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 68, 22);
	colourSliderTextBox (secondsSlider);
	secondsSlider.setRange ((double) toybox::settings::nsf::minDurationSeconds,
						   (double) toybox::settings::nsf::maxDurationSeconds,
						   (double) toybox::settings::nsf::durationStepSeconds);
	secondsSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setNsfDurationSeconds ((int) std::lround (secondsSlider.getValue ()));
		refresh ();
	};
	addAndMakeVisible (secondsSlider);

	gainCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	gainCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (gainCaption);

	gainSlider.setComponentID ("settings.nes.outputGain");
	gainSlider.setSliderStyle (juce::Slider::LinearHorizontal);
	gainSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 68, 22);
	colourSliderTextBox (gainSlider);
	gainSlider.setRange ((double) toybox::settings::nsf::minOutputGainDb,
						(double) toybox::settings::nsf::maxOutputGainDb,
						(double) toybox::settings::nsf::outputGainStepDb);
	gainSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setNsfOutputGainDb ((int) std::lround (gainSlider.getValue ()));
		refresh ();
	};
	addAndMakeVisible (gainSlider);

	mixerSwitch.setComponentID ("settings.nes.nonlinearMixer");
	mixerSwitch.onClick = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setNsfNonlinearMixer (mixerSwitch.getToggleState ());
		refresh ();
	};
	addAndMakeVisible (mixerSwitch);

	mixerHint.setFont (juce::Font (juce::FontOptions (12.5f)));
	mixerHint.setJustificationType (juce::Justification::topLeft);
	mixerHint.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (mixerHint);

	hint.setFont (juce::Font (juce::FontOptions (12.5f)));
	hint.setJustificationType (juce::Justification::topLeft);
	hint.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (hint);

	refreshLanguage ();
	lookAndFeelChanged ();
}

void NesSettingsPage::refreshLanguage (void)
{
	caption.setText (i18n::tr ("settings.nes.duration"), juce::dontSendNotification);
	gainCaption.setText (i18n::tr ("settings.nes.outputGain"), juce::dontSendNotification);
	gainSlider.setTextValueSuffix (" dB");
	secondsSlider.setTextValueSuffix (" " + i18n::tr ("settings.nes.seconds"));
	mixerSwitch.setButtonText (i18n::tr ("settings.nes.nonlinearMixer"));
	mixerHint.setText (i18n::tr ("settings.nes.nonlinearMixerHint"), juce::dontSendNotification);
	hint.setText (i18n::tr ("settings.nes.durationHint"), juce::dontSendNotification);
	refresh ();
	repaint ();
}

void NesSettingsPage::refresh (void)
{
	secondsSlider.setValue ((double) toybox::settings::SettingsStore::getInstance ()
								.getNsfDurationSeconds (), juce::dontSendNotification);
	gainSlider.setValue ((double) toybox::settings::SettingsStore::getInstance ()
						 .getNsfOutputGainDb (), juce::dontSendNotification);
	mixerSwitch.setToggleState (toybox::settings::SettingsStore::getInstance ()
									.getNsfNonlinearMixer (), juce::dontSendNotification);
}

void NesSettingsPage::paint (juce::Graphics& g)
{
	paintHeading (g, i18n::tr ("settings.nes"), i18n::tr ("settings.nes.explanation"),
				  getLocalBounds(), kTwoLineHeadingHeight, 2);
}

void NesSettingsPage::resized (void)
{
	auto area = pageContent (getLocalBounds(), kTwoLineHeadingHeight);

	caption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto row = area.removeFromTop (kFooterHeight);
	secondsSlider.setBounds (row.removeFromLeft (juce::jmin (300, row.getWidth ())));

	area.removeFromTop (10);
	gainCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto gainRow = area.removeFromTop (kFooterHeight);
	gainSlider.setBounds (gainRow.removeFromLeft (juce::jmin (300, gainRow.getWidth ())));

	area.removeFromTop (14);
	mixerSwitch.setBounds (area.removeFromTop (24));
	area.removeFromTop (4);

	// **Measured rather than budgeted** - the same lesson the MIDI page's hint records. A fixed
	// height that fits the English text squeezes the Chinese one, and a squeezed Label draws its
	// text smaller rather than admitting it did not fit.
	mixerHint.setBounds (area.removeFromTop (
		juce::jmax (18, wrappedHeight (mixerHint.getText (), mixerHint.getFont (), area.getWidth ()))));

	area.removeFromTop (8);
	hint.setBounds (area.removeFromTop (72));
}

void NesSettingsPage::lookAndFeelChanged (void)
{
	// The captions and the switch keep the LookAndFeel's primary text; the two explanation
	// paragraphs are hints, so they take the secondary text colour like the other pages' hints.
	mixerHint.setColour (juce::Label::textColourId, theme::secondaryText());
	hint.setColour (juce::Label::textColourId, theme::secondaryText());
	repaint ();
}

//==============================================================================
// VGM

VgmSettingsPage::VgmSettingsPage (void)
{
	skipSwitch.setComponentID ("settings.vgm.skipSilentTracks");
	skipSwitch.onClick = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setVgmSkipSilentTracks (skipSwitch.getToggleState ());
		refresh ();

		// The backend reads this while it creates players, so the answer only reaches the song
		// that is already open by loading it again.
		if (onSkipSilentTracksChanged != nullptr)
		{
			onSkipSilentTracksChanged ();
		}
	};
	addAndMakeVisible (skipSwitch);

	skipHint.setFont (juce::Font (juce::FontOptions (12.5f)));
	skipHint.setJustificationType (juce::Justification::topLeft);
	skipHint.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (skipHint);

	refreshLanguage ();
	lookAndFeelChanged ();
}

void VgmSettingsPage::refreshLanguage (void)
{
	skipSwitch.setButtonText (i18n::tr ("settings.vgm.skipSilentTracks"));
	skipHint.setText (i18n::tr ("settings.vgm.skipSilentTracksHint"), juce::dontSendNotification);
	refresh ();
	repaint ();
}

void VgmSettingsPage::refresh (void)
{
	skipSwitch.setToggleState (toybox::settings::SettingsStore::getInstance ()
									.getVgmSkipSilentTracks (), juce::dontSendNotification);
}

void VgmSettingsPage::paint (juce::Graphics& g)
{
	paintHeading (g, i18n::tr ("settings.vgm"), i18n::tr ("settings.vgm.explanation"),
				  getLocalBounds(), kTwoLineHeadingHeight, 2);
}

void VgmSettingsPage::resized (void)
{
	auto area = pageContent (getLocalBounds(), kTwoLineHeadingHeight);

	skipSwitch.setBounds (area.removeFromTop (24));
	area.removeFromTop (6);

	// **Measured rather than budgeted.** 160 was this hint's budget, and the screenshot showed what
	// a budget does: the English text fitted in eight lines, and the Chinese - the same paragraph in
	// a script with fewer glyphs per line - was drawn smaller so that its longer run of lines would
	// still fit. A Label that cannot fit shrinks its text instead of saying so.
	skipHint.setBounds (area.removeFromTop (
		juce::jmax (18, wrappedHeight (skipHint.getText (), skipHint.getFont (), area.getWidth ()))));
}

void VgmSettingsPage::lookAndFeelChanged (void)
{
	// The switch keeps the LookAndFeel's primary text; the paragraph is a hint (secondary).
	skipHint.setColour (juce::Label::textColourId, theme::secondaryText());
	repaint ();
}

//==============================================================================
// Export

ExportSettingsPage::ExportSettingsPage (void)
{
	cleanupSwitch.setComponentID ("settings.export.cleanup");
	cleanupSwitch.onClick = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setDragCleanupEnabled (cleanupSwitch.getToggleState ());
		refresh ();
	};
	addAndMakeVisible (cleanupSwitch);

	retentionCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	retentionCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (retentionCaption);

	retentionSlider.setComponentID ("settings.export.retention");
	retentionSlider.setSliderStyle (juce::Slider::LinearHorizontal);
	retentionSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 68, 22);
	colourSliderTextBox (retentionSlider);
	retentionSlider.setRange ((double) toybox::settings::exporting::minRetentionHours,
							  (double) toybox::settings::exporting::maxRetentionHours, 1.0);
	retentionSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setDragRetentionHours ((int) std::lround (retentionSlider.getValue ()));
		refresh ();
	};
	addAndMakeVisible (retentionSlider);

	sampleCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	sampleCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (sampleCaption);

	sampleSlider.setComponentID ("settings.export.sampleLength");
	sampleSlider.setSliderStyle (juce::Slider::LinearHorizontal);
	sampleSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 76, 22);
	colourSliderTextBox (sampleSlider);
	sampleSlider.setRange ((double) toybox::settings::exporting::minSampleSeconds,
						  (double) toybox::settings::exporting::maxSampleSeconds, 1.0);
	sampleSlider.textFromValueFunction = [] (double value)
	{
		if (value < 0.5)
		{
			return i18n::tr ("settings.export.samplesUnlimited");
		}

		return juce::String ((int) std::lround (value)) + " s";
	};
	sampleSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setExportSampleSeconds ((int) std::lround (sampleSlider.getValue ()));
	};
	addAndMakeVisible (sampleSlider);

	sampleHint.setFont (juce::Font (juce::FontOptions (12.5f)));
	sampleHint.setJustificationType (juce::Justification::topLeft);
	sampleHint.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (sampleHint);

	rateCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	rateCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (rateCaption);

	// **The one setting that changes what an exported wav sounds like in another application.**
	// Its items are rebuilt in `refreshLanguage` rather than added here, and the numbers are
	// literals there: the item ids are positional, so this table and that list must stay in step.
	rateBox.setComponentID ("settings.export.sampleRate");
	rateBox.onChange = [this]
	{
		// The order `refreshLanguage` fills the box with: host, 44.1, 48, 96, the chip's own.
		static constexpr int kValues[] = { toybox::settings::exporting::sampleRateHost, 44100, 48000,
										   96000, toybox::settings::exporting::sampleRateChip };
		const auto index = rateBox.getSelectedItemIndex ();

		if (index >= 0 && index < (int) (sizeof (kValues) / sizeof (kValues[0])))
		{
			toybox::settings::SettingsStore::getInstance ().setExportSampleRate (kValues[index]);
		}
	};
	addAndMakeVisible (rateBox);

	rateHint.setFont (juce::Font (juce::FontOptions (12.5f)));
	rateHint.setJustificationType (juce::Justification::topLeft);
	rateHint.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (rateHint);

	hint.setFont (juce::Font (juce::FontOptions (12.5f)));
	hint.setJustificationType (juce::Justification::topLeft);
	hint.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (hint);

	refreshLanguage ();
	lookAndFeelChanged ();
	refresh ();
}

void ExportSettingsPage::refreshLanguage (void)
{
	cleanupSwitch.setButtonText (i18n::tr ("settings.export.cleanup"));
	retentionCaption.setText (i18n::tr ("settings.export.retention"), juce::dontSendNotification);
	hint.setText (i18n::tr ("settings.export.hint"), juce::dontSendNotification);
	sampleCaption.setText (i18n::tr ("settings.export.sampleLength"), juce::dontSendNotification);
	sampleHint.setText (i18n::tr ("settings.export.sampleLengthHint"), juce::dontSendNotification);
	sampleSlider.updateText ();

	rateCaption.setText (i18n::tr ("settings.export.sampleRate"), juce::dontSendNotification);
	rateHint.setText (i18n::tr ("settings.export.sampleRateHint"), juce::dontSendNotification);

	// Rebuilt rather than retitled: the numbers read the same in every language, and the two
	// named entries are the only ones a translator touches.
	rateBox.clear (juce::dontSendNotification);
	rateBox.addItem (i18n::tr ("settings.export.sampleRateHost"), 1);
	rateBox.addItem ("44 100 Hz", 2);
	rateBox.addItem ("48 000 Hz", 3);
	rateBox.addItem ("96 000 Hz", 4);
	rateBox.addItem (i18n::tr ("settings.export.sampleRateChip"), 5);

	selectExportRateItem ();
	repaint ();
}

void ExportSettingsPage::refresh (void)
{
	auto& store = toybox::settings::SettingsStore::getInstance ();

	cleanupSwitch.setToggleState (store.getDragCleanupEnabled (), juce::dontSendNotification);
	retentionSlider.setValue ((double) store.getDragRetentionHours (), juce::dontSendNotification);

	// The retention means nothing while the switch is off, and a live-looking control next to a
	// feature that does nothing invites the question of why changing it changes nothing.
	retentionSlider.setEnabled (store.getDragCleanupEnabled ());
	sampleSlider.setValue ((double) store.getExportSampleSeconds (), juce::dontSendNotification);

	selectExportRateItem ();
}

void ExportSettingsPage::selectExportRateItem (void)
{
	const int rate = toybox::settings::SettingsStore::getInstance ().getExportSampleRate ();
	const int id = (rate == toybox::settings::exporting::sampleRateChip) ? 5
				 : (rate == 44100) ? 2
				 : (rate == 48000) ? 3
				 : (rate == 96000) ? 4
								   : 1;

	rateBox.setSelectedId (id, juce::dontSendNotification);
}

void ExportSettingsPage::paint (juce::Graphics& g)
{
	paintHeading (g, i18n::tr ("settings.export"),
				  i18n::tr ("settings.export.explanation"), getLocalBounds ());
}

void ExportSettingsPage::resized (void)
{
	auto area = pageContent (getLocalBounds ());

	cleanupSwitch.setBounds (area.removeFromTop (24));
	area.removeFromTop (12);

	retentionCaption.setBounds (area.removeFromTop (18));
	retentionSlider.setBounds (area.removeFromTop (24).withWidth (juce::jmin (360, area.getWidth ())));
	area.removeFromTop (12);

	hint.setBounds (area.removeFromTop (56));
	area.removeFromTop (10);
	sampleCaption.setBounds (area.removeFromTop (18));
	sampleSlider.setBounds (area.removeFromTop (24).withWidth (juce::jmin (360, area.getWidth ())));
	area.removeFromTop (6);
	sampleHint.setBounds (area.removeFromTop (56));
	area.removeFromTop (10);
	rateCaption.setBounds (area.removeFromTop (18));
	rateBox.setBounds (area.removeFromTop (24).withWidth (juce::jmin (360, area.getWidth ())));
	area.removeFromTop (6);
	rateHint.setBounds (area.removeFromTop (56));
}

void ExportSettingsPage::lookAndFeelChanged (void)
{
	// The switch and the slider take the LookAndFeel's own colours (card face, accent while on,
	// primary text), which is the point of them - see AppearanceSettingsPage for the same note.
	colourSliderTextBox (retentionSlider);
	colourSliderTextBox (sampleSlider);
}

namespace
{
	// One table for the channel colour modes shared by the Keyboard and Oscilloscope pages: the
	// item list, the onChange reverse lookup, refresh()'s selection and refreshLanguage()'s text
	// update all read this one description (design doc 2027-01-02 D8).
	struct ColorItem { int id; const char* labelKey; toybox::playback::ColorMode mode; };
	const ColorItem kColorItems[]
	{
		{ 1, "settings.colorMode.family", toybox::playback::ColorMode::family },
		{ 2, "settings.colorMode.chip",   toybox::playback::ColorMode::chip },
		{ 3, "settings.colorMode.single", toybox::playback::ColorMode::single },
		{ 4, "settings.colorMode.track",  toybox::playback::ColorMode::track },
	};

	template <typename Item, typename Enum>
	int itemIdForMode (const Item* items, int count, Enum mode)
	{
		for (int i = 0; i < count; ++i)
		{
			if (items[i].mode == mode)
			{
				return items[i].id;
			}
		}

		return items[0].id;
	}

	template <typename Item, typename Enum>
	Enum modeForItemId (const Item* items, int count, int id)
	{
		for (int i = 0; i < count; ++i)
		{
			if (items[i].id == id)
			{
				return items[i].mode;
			}
		}

		return items[0].mode;
	}

	template <typename Item, typename Enum, int N, typename Callback>
	void setUpEnumCombo (juce::ComboBox& box, const char* componentId, const Item (&items)[N],
						 Callback onSelected)
	{
		box.setComponentID (componentId);

		for (const auto& item : items)
		{
			box.addItem (i18n::tr (item.labelKey), item.id);
		}

		const Item* itemsPtr = items;
		box.onChange = [&box, itemsPtr, onSelected]
		{
			onSelected (modeForItemId<Item, Enum> (itemsPtr, N, box.getSelectedId()));
		};
	}

	template <typename Item, int N, typename Enum>
	void selectEnumCombo (juce::ComboBox& box, const Item (&items)[N], Enum mode)
	{
		box.setSelectedId (itemIdForMode (items, N, mode), juce::dontSendNotification);
	}

	template <typename Item, int N>
	void relabelEnumCombo (juce::ComboBox& box, const Item (&items)[N])
	{
		for (const auto& item : items)
		{
			box.changeItemText (item.id, i18n::tr (item.labelKey));
		}
	}

	/** **Sets up a horizontal numeric slider from the numeric settings table**: component id,
		style, bounds, step and unit suffix, plus the text parsers that keep the previous value
		when the box is cleared. The caller wires onValueChange to the store, since each page
		knows its own setter (design doc 2027-01-02-mixer §7). */
	void setUpNumericSlider (juce::Component& owner, juce::Slider& slider, const char* componentId,
							 const char* settingKey, int fallbackMinimum, int fallbackMaximum,
							 const char* fallbackSuffix)
	{
		slider.setComponentID (componentId);
		slider.setSliderStyle (juce::Slider::LinearHorizontal);
		slider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 76, 22);
		colourSliderTextBox (slider);

		int minimum = fallbackMinimum;
		int maximum = fallbackMaximum;
		juce::String suffix = juce::String::fromUTF8 (fallbackSuffix);

		if (const auto* setting = toybox::settings::numericSetting (settingKey))
		{
			minimum = setting->minimum;
			maximum = setting->maximum;
			suffix = juce::String::fromUTF8 (setting->suffix);
			slider.setRange ((double) setting->minimum, (double) setting->maximum, (double) setting->step);
		}
		else
		{
			slider.setRange ((double) minimum, (double) maximum, 1.0);
		}

		// The suffix comes from the one table that states the unit, and the number is rounded so
		// a step of 1 never shows "33.000000" in the box.
		slider.textFromValueFunction = [suffix] (double value)
		{
			return juce::String ((int) std::lround (value)) + suffix;
		};
		slider.valueFromTextFunction = [&slider] (const juce::String& text)
		{
			const auto digits = text.retainCharacters ("0123456789");

			return digits.isEmpty () ? slider.getValue () : digits.getDoubleValue ();
		};
		owner.addAndMakeVisible (slider);
	}
}

KeyboardSettingsPage::KeyboardSettingsPage (void)
{
	caption.setFont (juce::Font (juce::FontOptions (12.5f)));
	caption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (caption);

	startCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	startCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (startCaption);

	// 1 is "follow the song"; the rest are the notes a player is likely to want fixed.
	startNote.setComponentID ("settings.keyboard.startNote");
	startNote.addItem (i18n::tr ("settings.keyboard.startAuto"), 1);
	// Non-empty placeholders on purpose: JUCE's ComboBox::addItem drops empty strings, so adding
	// them blank left the combo with only "Auto" and no way to pick a fixed start. The real names
	// follow the middle-C setting and are written by refresh() before this page is shown.
	startNote.addItem ("C", 2);
	startNote.addItem ("C", 3);
	startNote.addItem ("C", 4);
	startNote.onChange = [this]
	{
		static const int notes[] = { -1, 24, 36, 48 };
		const int index = juce::jlimit (0, 3, startNote.getSelectedId () - 1);

		toybox::settings::SettingsStore::getInstance ().setKeyboardStartNote (notes[index]);
	};
	addAndMakeVisible (startNote);

	holdCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	holdCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (holdCaption);

	middleCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	middleCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (middleCaption);

	middleC.setComponentID ("settings.keyboard.middleC");
	for (int octave = toybox::settings::keyboard::minMiddleCOctave;
		 octave <= toybox::settings::keyboard::maxMiddleCOctave; ++octave)
	{
		middleC.addItem ("C" + juce::String (octave), octave);
	}
	middleC.onChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ().setKeyboardMiddleCOctave (middleC.getSelectedId ());
	};
	addAndMakeVisible (middleC);

	colorCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	colorCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (colorCaption);

	// The keyboard has its own colour mode; the four items and their labels come from the table
	// shared with the oscilloscope page (D6/D8).
	setUpEnumCombo<ColorItem, toybox::playback::ColorMode> (colorBox, "settings.keyboard.colorMode",
		kColorItems, [this] (toybox::playback::ColorMode mode)
		{
			toybox::settings::SettingsStore::getInstance ().setKeyboardColorMode (mode);
		});
	addAndMakeVisible (colorBox);

	holdSlider.setComponentID ("settings.keyboard.noteHold");
	holdSlider.setSliderStyle (juce::Slider::LinearHorizontal);
	holdSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 76, 22);
	colourSliderTextBox (holdSlider);
	if (const auto* hold = toybox::settings::numericSetting ("keyboard.noteHoldMs"))
	{
		holdSlider.setRange ((double) hold->minimum, (double) hold->maximum, (double) hold->step);
		holdSlider.setTextValueSuffix (hold->suffix);
	}
	holdSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setKeyboardNoteHoldMs ((int) std::lround (holdSlider.getValue ()));
	};
	addAndMakeVisible (holdSlider);

	rangeHints.setComponentID ("settings.keyboard.rangeHints");
	rangeHints.onClick = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setKeyboardRangeHints (rangeHints.getToggleState ());
	};
	addAndMakeVisible (rangeHints);

	// The refresh rate belongs on this page rather than in General: it is a property of this view,
	// and it is the only setting here that trades picture against cost. The text is written out
	// rather than left to the slider: with a step of 1 the automatic formatting still printed
	// 30.000000, and setNumDecimalPlacesToDisplay did not change it.
	refreshCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	refreshCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (refreshCaption);

	refreshSlider.setComponentID ("settings.keyboard.refreshHz");
	refreshSlider.setSliderStyle (juce::Slider::LinearHorizontal);
	refreshSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 76, 22);
	colourSliderTextBox (refreshSlider);

	// The range, step and unit suffix come from the numeric settings table, the same descriptor
	// the store reads and writes through (keyboard.refreshHz).
	const auto* refreshSetting = toybox::settings::numericSetting ("keyboard.refreshHz");
	refreshSlider.setRange ((double) toybox::settings::keyboard::minRefreshHz,
							(double) toybox::settings::keyboard::maxRefreshHz, 1.0);

	if (refreshSetting != nullptr)
	{
		refreshSlider.setRange ((double) refreshSetting->minimum, (double) refreshSetting->maximum,
								(double) refreshSetting->step);
	}

	const juce::String refreshSuffix = refreshSetting != nullptr
										  ? juce::String::fromUTF8 (refreshSetting->suffix)
										  : juce::String (" Hz");
	refreshSlider.textFromValueFunction = [refreshSuffix] (double value)
	{
		return juce::String ((int) std::lround (value)) + refreshSuffix;
	};
	// A box with no digits in it - typed over, or cleared on the way to a new number - keeps the
	// value it had. Reading it as zero would be silently clamped up to the minimum, which looks
	// like the slider jumping to 10 for no reason.
	refreshSlider.valueFromTextFunction = [this] (const juce::String& text)
	{
		const auto digits = text.retainCharacters ("0123456789");

		return digits.isEmpty () ? refreshSlider.getValue () : digits.getDoubleValue ();
	};
	refreshSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setKeyboardRefreshHz ((int) std::lround (refreshSlider.getValue ()));
	};
	addAndMakeVisible (refreshSlider);

	hint.setFont (juce::Font (juce::FontOptions (12.5f)));
	hint.setJustificationType (juce::Justification::topLeft);
	addAndMakeVisible (hint);

	refreshLanguage ();
	refresh ();
}

void KeyboardSettingsPage::refresh (void)
{
	const int stored = toybox::settings::SettingsStore::getInstance ().getKeyboardStartNote ();
	const int id = stored < 0 ? 1 : (stored <= 24 ? 2 : (stored <= 36 ? 3 : 4));

	startNote.setSelectedId (id, juce::dontSendNotification);

	middleC.setSelectedId (toybox::settings::SettingsStore::getInstance ().getKeyboardMiddleCOctave (),
						   juce::dontSendNotification);

	{
		// The same table the keyboard draws from: two copies would eventually disagree about what
		// the note the setting stores is called.
		const int shift = octaveShiftForMiddleC (
			toybox::settings::SettingsStore::getInstance ().getKeyboardMiddleCOctave ());

		for (int i = 0; i < 3; ++i)
		{
			startNote.changeItemText (2 + i, midiNoteName (24 + i * 12, shift));
		}
	}

	holdSlider.setValue ((double) toybox::settings::SettingsStore::getInstance ().getKeyboardNoteHoldMs (),
						 juce::dontSendNotification);

	rangeHints.setToggleState (toybox::settings::SettingsStore::getInstance ().getKeyboardRangeHints (),
							   juce::dontSendNotification);

	selectEnumCombo (colorBox, kColorItems,
					 toybox::settings::SettingsStore::getInstance ().getKeyboardColorMode ());

	refreshSlider.setValue ((double) toybox::settings::SettingsStore::getInstance ().getKeyboardRefreshHz (),
							juce::dontSendNotification);
}

void KeyboardSettingsPage::paint (juce::Graphics& g)
{
	paintHeading (g, i18n::tr ("settings.keyboard"), i18n::tr ("settings.keyboard.explanation"),
				  getLocalBounds(), kTwoLineHeadingHeight, 2);
}

void KeyboardSettingsPage::resized (void)
{
	auto area = pageContent (getLocalBounds(), kTwoLineHeadingHeight);

	startCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto startRow = area.removeFromTop (kFooterHeight);
	startNote.setBounds (startRow.removeFromLeft (juce::jmin (160, startRow.getWidth ())));

	area.removeFromTop (12);
	caption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto rangeRow = area.removeFromTop (kFooterHeight);
	rangeHints.setBounds (rangeRow.removeFromLeft (juce::jmin (320, rangeRow.getWidth ())));

	area.removeFromTop (12);
	holdCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto holdRow = area.removeFromTop (kFooterHeight);
	holdSlider.setBounds (holdRow.removeFromLeft (juce::jmin (320, holdRow.getWidth ())));

	area.removeFromTop (12);
	middleCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto middleRow = area.removeFromTop (kFooterHeight);
	middleC.setBounds (middleRow.removeFromLeft (juce::jmin (120, middleRow.getWidth ())));

	area.removeFromTop (12);
	colorCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto colorRow = area.removeFromTop (kFooterHeight);
	colorBox.setBounds (colorRow.removeFromLeft (juce::jmin (200, colorRow.getWidth ())));

	area.removeFromTop (12);
	refreshCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto refreshRow = area.removeFromTop (kFooterHeight);
	refreshSlider.setBounds (refreshRow.removeFromLeft (juce::jmin (320, refreshRow.getWidth ())));

	area.removeFromTop (6);
	hint.setBounds (area.removeFromTop (72));
}

void KeyboardSettingsPage::lookAndFeelChanged (void)
{
	repaint ();
}

void KeyboardSettingsPage::refreshLanguage (void)
{
	startCaption.setText (i18n::tr ("settings.keyboard.startNote"), juce::dontSendNotification);
	startNote.changeItemText (1, i18n::tr ("settings.keyboard.startAuto"));
	if (const auto* hold = toybox::settings::numericSetting ("keyboard.noteHoldMs"))
	{
		holdCaption.setText (i18n::tr (hold->labelKey), juce::dontSendNotification);
	}
	middleCaption.setText (i18n::tr ("settings.keyboard.middleC"), juce::dontSendNotification);
	colorCaption.setText (i18n::tr ("settings.keyboard.colorMode"), juce::dontSendNotification);
	relabelEnumCombo (colorBox, kColorItems);
	colorBox.setTooltip (i18n::tr ("settings.keyboard.colorModeTooltip"));
	caption.setText (i18n::tr ("settings.keyboard.rangeHints"), juce::dontSendNotification);
	rangeHints.setButtonText (i18n::tr ("settings.keyboard.rangeHintsOn"));
	hint.setText (i18n::tr ("settings.keyboard.rangeHintsHint"), juce::dontSendNotification);

	// changeItemText only updates the popup items; refresh() re-selects the closed box.
	refresh ();

	refreshCaption.setText (i18n::tr ("settings.keyboard.refreshHz"), juce::dontSendNotification);
	refreshSlider.setTooltip (i18n::tr ("settings.keyboard.refreshHzTooltip"));
	repaint ();
}

//==============================================================================
// The mixer page

MixerSettingsPage::MixerSettingsPage (void)
{
	colorCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	colorCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (colorCaption);

	// The same four modes and labels as the keyboard and oscilloscope pages (shared table).
	setUpEnumCombo<ColorItem, toybox::playback::ColorMode> (colorBox, "settings.mixer.colorMode",
		kColorItems, [this] (toybox::playback::ColorMode mode)
		{
			toybox::settings::SettingsStore::getInstance ().setMixerColorMode (mode);
		});
	addAndMakeVisible (colorBox);

	peakHoldCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	peakHoldCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (peakHoldCaption);

	setUpNumericSlider (*this, peakHoldSlider, "settings.mixer.peakHoldMs", "mixer.peakHoldMs",
						toybox::settings::mixer::minPeakHoldMs,
						toybox::settings::mixer::maxPeakHoldMs, " ms");
	peakHoldSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setMixerPeakHoldMs ((int) std::lround (peakHoldSlider.getValue ()));
	};

	peakFallCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	peakFallCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (peakFallCaption);

	setUpNumericSlider (*this, peakFallSlider, "settings.mixer.peakFallDbPerSec",
						"mixer.peakFallDbPerSec",
						toybox::settings::mixer::minPeakFallDbPerSec,
						toybox::settings::mixer::maxPeakFallDbPerSec, " dB/s");
	peakFallSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setMixerPeakFallDbPerSec ((int) std::lround (peakFallSlider.getValue ()));
	};

	hint.setFont (juce::Font (juce::FontOptions (12.5f)));
	hint.setJustificationType (juce::Justification::topLeft);
	hint.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (hint);

	refreshLanguage ();
	refresh ();
}

void MixerSettingsPage::refresh (void)
{
	const auto& store = toybox::settings::SettingsStore::getInstance ();

	selectEnumCombo (colorBox, kColorItems, store.getMixerColorMode ());
	peakHoldSlider.setValue ((double) store.getMixerPeakHoldMs (), juce::dontSendNotification);
	peakFallSlider.setValue ((double) store.getMixerPeakFallDbPerSec (), juce::dontSendNotification);
}

void MixerSettingsPage::paint (juce::Graphics& g)
{
	paintHeading (g, i18n::tr ("settings.mixer"), i18n::tr ("settings.mixer.explanation"),
				  getLocalBounds (), kTwoLineHeadingHeight, 2);
}

void MixerSettingsPage::resized (void)
{
	auto area = pageContent (getLocalBounds (), kTwoLineHeadingHeight);

	colorCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto colorRow = area.removeFromTop (kFooterHeight);
	colorBox.setBounds (colorRow.removeFromLeft (juce::jmin (200, colorRow.getWidth ())));

	area.removeFromTop (12);
	peakHoldCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto peakHoldRow = area.removeFromTop (kFooterHeight);
	peakHoldSlider.setBounds (peakHoldRow.removeFromLeft (juce::jmin (320, peakHoldRow.getWidth ())));

	area.removeFromTop (12);
	peakFallCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto peakFallRow = area.removeFromTop (kFooterHeight);
	peakFallSlider.setBounds (peakFallRow.removeFromLeft (juce::jmin (320, peakFallRow.getWidth ())));

	area.removeFromTop (6);
	hint.setBounds (area.removeFromTop (
		juce::jmax (18, wrappedHeight (hint.getText (), hint.getFont (), area.getWidth ()))));
}

void MixerSettingsPage::lookAndFeelChanged (void)
{
	// WrappedLabel paints with findColour(); the paragraph sits in the secondary ink, like the
	// other pages' hints (and is re-read here so a theme switch picks the new palette).
	hint.setColour (juce::Label::textColourId, theme::secondaryText());
	repaint ();
}

void MixerSettingsPage::refreshLanguage (void)
{
	colorCaption.setText (i18n::tr ("settings.mixer.colorMode"), juce::dontSendNotification);
	relabelEnumCombo (colorBox, kColorItems);
	colorBox.setTooltip (i18n::tr ("settings.mixer.colorModeTooltip"));

	peakHoldCaption.setText (i18n::tr ("settings.mixer.peakHold"), juce::dontSendNotification);
	peakHoldSlider.setTooltip (i18n::tr ("settings.mixer.peakHoldTooltip"));
	peakFallCaption.setText (i18n::tr ("settings.mixer.peakFall"), juce::dontSendNotification);
	peakFallSlider.setTooltip (i18n::tr ("settings.mixer.peakFallTooltip"));

	hint.setText (i18n::tr ("settings.mixer.hint"), juce::dontSendNotification);
	refresh ();

	// The wrapped hint's height follows its translated text; refreshLanguage() is called after a
	// language change while the page may still hold the previous language's bounds.
	if (getWidth() > 0)
	{
		resized();
	}

	repaint ();
}

//==============================================================================
// The oscilloscope page

namespace
{
	// One table per combo: the item id, its label key and the enum value it stores. The box's
	// item list, the onChange reverse lookup, refresh()'s selection and refreshLanguage()'s text
	// update all read this one description, so adding or reordering an item cannot desync them.
	// The column box uses id = columns + 1 (id 1 = automatic) from settings::scope::maxColumns.
	constexpr int kColumnsAutoItemId = 1;

	struct TriggerItem { int id; const char* labelKey; toybox::playback::scope::TriggerMode mode; };
	const TriggerItem kTriggerItems[]
	{
		{ 1, "settings.oscilloscope.trigger.peak",   toybox::playback::scope::TriggerMode::peak },
		{ 2, "settings.oscilloscope.trigger.rising", toybox::playback::scope::TriggerMode::rising },
		{ 3, "settings.oscilloscope.trigger.off",    toybox::playback::scope::TriggerMode::off },
	};

	struct MutedDisplayItem { int id; const char* labelKey; toybox::playback::scope::MutedDisplayMode mode; };
	const MutedDisplayItem kMutedDisplayItems[]
	{
		{ 1, "settings.oscilloscope.mutedDisplay.zero",   toybox::playback::scope::MutedDisplayMode::zero },
		{ 2, "settings.oscilloscope.mutedDisplay.freeze", toybox::playback::scope::MutedDisplayMode::freeze },
	};
}

OscilloscopeSettingsPage::OscilloscopeSettingsPage (void)
{
	rows = {
		Row { RowKind::combo, &columnsCaption, &columnsBox, nullptr, nullptr, nullptr,
			  "settings.oscilloscope.columns", nullptr, nullptr },
		Row { RowKind::slider, &windowCaption, &windowSlider, nullptr, nullptr, nullptr,
			  "settings.oscilloscope.windowMs", nullptr, nullptr },
		Row { RowKind::slider, &windowWheelCaption, &windowWheelSlider, nullptr, nullptr,
			  &windowWheelSlider, "settings.oscilloscope.windowWheelStep", nullptr,
			  "settings.oscilloscope.windowWheelStepTooltip" },
		Row { RowKind::combo, &triggerCaption, &triggerBox, nullptr, nullptr, nullptr,
			  "settings.oscilloscope.trigger", nullptr, nullptr },
		Row { RowKind::combo, &colorCaption, &colorBox, nullptr, nullptr, nullptr,
			  "settings.oscilloscope.colorMode", nullptr, nullptr },
		Row { RowKind::slider, &refreshCaption, &refreshSlider, nullptr, nullptr, &refreshSlider,
			  "settings.oscilloscope.refreshHz", nullptr, "settings.oscilloscope.refreshHzTooltip" },
		Row { RowKind::toggle, nullptr, &removeDcButton, &removeDcHint, &removeDcButton, nullptr,
			  "settings.oscilloscope.removeDc", "settings.oscilloscope.removeDcHint", nullptr },
		Row { RowKind::toggle, nullptr, &normaliseButton, &normaliseHint, &normaliseButton, nullptr,
			  "settings.oscilloscope.normalise", "settings.oscilloscope.normaliseHint", nullptr },
		Row { RowKind::slider, &amplitudeWheelCaption, &amplitudeWheelSlider, nullptr, nullptr,
			  &amplitudeWheelSlider, "settings.oscilloscope.amplitudeWheelStep", nullptr,
			  "settings.oscilloscope.amplitudeWheelStepTooltip" },
		Row { RowKind::slider, &maxAmplitudeZoomCaption, &maxAmplitudeZoomSlider, nullptr, nullptr,
			  &maxAmplitudeZoomSlider, "settings.oscilloscope.maxAmplitudeZoom", nullptr,
			  "settings.oscilloscope.maxAmplitudeZoomTooltip" },
		Row { RowKind::comboWithHint, &mutedDisplayCaption, &mutedDisplayBox, &mutedDisplayHint,
			  nullptr, &mutedDisplayBox, "settings.oscilloscope.mutedDisplay",
			  "settings.oscilloscope.mutedDisplayHint", "settings.oscilloscope.mutedDisplayHint" },
	};

	for (const auto& row : rows)
	{
		if (row.caption != nullptr)
		{
			row.caption->setFont (juce::Font (juce::FontOptions (12.5f)));
			row.caption->setJustificationType (juce::Justification::centredLeft);
			addAndMakeVisible (*row.caption);
		}

		if (row.hint != nullptr)
		{
			row.hint->setComponentID (row.hintKey);
			row.hint->setFont (juce::Font (juce::FontOptions (11.0f)));
			row.hint->setJustificationType (juce::Justification::topLeft);
			row.hint->setMinimumHorizontalScale (1.0f);
			addAndMakeVisible (*row.hint);
		}
	}

	columnsBox.setComponentID ("settings.oscilloscope.columns");
	columnsBox.addItem (i18n::tr ("settings.oscilloscope.columnsAuto"), kColumnsAutoItemId);

	for (int columns = 1; columns <= toybox::settings::scope::maxColumns; ++columns)
	{
		columnsBox.addItem (juce::String (columns), columns + 1);
	}

	columnsBox.onChange = [this]
	{
		const int id = columnsBox.getSelectedId();
		toybox::settings::SettingsStore::getInstance ()
			.setScopeColumns (id <= kColumnsAutoItemId ? 0 : id - 1);
	};
	addAndMakeVisible (columnsBox);

	setUpNumericSlider (*this, windowSlider, "settings.oscilloscope.windowMs", "scope.windowMs",
				 toybox::settings::scope::minWindowMs, toybox::settings::scope::maxWindowMs, " ms");
	windowSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setScopeWindowMs ((int) std::lround (windowSlider.getValue()));
	};

	setUpNumericSlider (*this, windowWheelSlider, "settings.oscilloscope.windowWheelStep",
				 "scope.windowWheelStep",
				 toybox::settings::scope::minWheelStepPercent,
				 toybox::settings::scope::maxWheelStepPercent, " %");
	windowWheelSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setScopeWindowWheelStep ((int) std::lround (windowWheelSlider.getValue()));
	};

	setUpEnumCombo<TriggerItem, toybox::playback::scope::TriggerMode> (triggerBox,
		"settings.oscilloscope.trigger", kTriggerItems,
		[this] (toybox::playback::scope::TriggerMode mode)
		{
			toybox::settings::SettingsStore::getInstance ().setScopeTrigger (mode);
		});
	addAndMakeVisible (triggerBox);

	setUpEnumCombo<ColorItem, toybox::playback::ColorMode> (colorBox,
		"settings.oscilloscope.colorMode", kColorItems,
		[this] (toybox::playback::ColorMode mode)
		{
			toybox::settings::SettingsStore::getInstance ().setScopeColorMode (mode);
		});
	addAndMakeVisible (colorBox);

	setUpNumericSlider (*this, refreshSlider, "settings.oscilloscope.refreshHz", "scope.refreshHz",
				 toybox::settings::scope::minRefreshHz, toybox::settings::scope::maxRefreshHz, " Hz");
	refreshSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setScopeRefreshHz ((int) std::lround (refreshSlider.getValue()));
	};

	removeDcButton.setComponentID ("settings.oscilloscope.removeDc");
	removeDcButton.onClick = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setScopeRemoveDc (removeDcButton.getToggleState());
	};
	addAndMakeVisible (removeDcButton);

	normaliseButton.setComponentID ("settings.oscilloscope.normalise");
	normaliseButton.onClick = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setScopeNormalise (normaliseButton.getToggleState());
	};
	addAndMakeVisible (normaliseButton);

	setUpNumericSlider (*this, amplitudeWheelSlider, "settings.oscilloscope.amplitudeWheelStep",
				 "scope.amplitudeWheelStep",
				 toybox::settings::scope::minWheelStepPercent,
				 toybox::settings::scope::maxWheelStepPercent, " %");
	amplitudeWheelSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setScopeAmplitudeWheelStep ((int) std::lround (amplitudeWheelSlider.getValue()));
	};

	// The fallback suffix is UTF-8 U+00D7 (matching the tile readout's "1.25×"); the table above
	// supplies it in practice, this only covers a missing table entry.
	setUpNumericSlider (*this, maxAmplitudeZoomSlider, "settings.oscilloscope.maxAmplitudeZoom",
				 "scope.maxAmplitudeZoom",
				 toybox::settings::scope::minMaxAmplitudeZoom,
				 toybox::settings::scope::maxMaxAmplitudeZoom, "\xC3\x97");
	maxAmplitudeZoomSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setScopeMaxAmplitudeZoom ((int) std::lround (maxAmplitudeZoomSlider.getValue ()));
	};

	setUpEnumCombo<MutedDisplayItem, toybox::playback::scope::MutedDisplayMode> (mutedDisplayBox,
		"settings.oscilloscope.mutedDisplay", kMutedDisplayItems,
		[this] (toybox::playback::scope::MutedDisplayMode mode)
		{
			toybox::settings::SettingsStore::getInstance ().setScopeMutedDisplay (mode);
		});
	addAndMakeVisible (mutedDisplayBox);

	refreshLanguage();
	refresh();
}

void OscilloscopeSettingsPage::refresh (void)
{
	const auto& store = toybox::settings::SettingsStore::getInstance();

	columnsBox.setSelectedId (store.getScopeColumns() <= 0 ? kColumnsAutoItemId : store.getScopeColumns() + 1,
							  juce::dontSendNotification);
	windowSlider.setValue ((double) store.getScopeWindowMs(), juce::dontSendNotification);
	windowWheelSlider.setValue ((double) store.getScopeWindowWheelStep(), juce::dontSendNotification);
	selectEnumCombo (triggerBox, kTriggerItems, store.getScopeTrigger());
	selectEnumCombo (colorBox, kColorItems, store.getScopeColorMode());
	refreshSlider.setValue ((double) store.getScopeRefreshHz(), juce::dontSendNotification);
	removeDcButton.setToggleState (store.getScopeRemoveDc(), juce::dontSendNotification);
	normaliseButton.setToggleState (store.getScopeNormalise(), juce::dontSendNotification);
	amplitudeWheelSlider.setValue ((double) store.getScopeAmplitudeWheelStep(), juce::dontSendNotification);
	maxAmplitudeZoomSlider.setValue ((double) store.getScopeMaxAmplitudeZoom(), juce::dontSendNotification);
	selectEnumCombo (mutedDisplayBox, kMutedDisplayItems, store.getScopeMutedDisplay());
}

void OscilloscopeSettingsPage::paint (juce::Graphics& g)
{
	paintHeading (g, i18n::tr ("settings.oscilloscope"), i18n::tr ("settings.oscilloscope.explanation"),
				  getLocalBounds(), kTwoLineHeadingHeight, 2);
}

void OscilloscopeSettingsPage::resized (void)
{
	// Two columns: the caption on the left, the control on the right. Eleven rows fit one page
	// this way (the panel grew to 660 px with them) where the keyword-above layout of the other
	// pages would overflow the panel.
	constexpr int kLabelWidth = 190;
	constexpr int kRowHeight = 30;
	constexpr int kRowGap = 6;
	auto area = pageContent (getLocalBounds(), kTwoLineHeadingHeight);
	const int controlWidth = juce::jmax (80, area.getWidth() - kLabelWidth);

	const auto placeCaption = [] (juce::Label& caption, juce::Rectangle<int>& line, int labelWidth)
	{
		auto labelArea = line.removeFromLeft (labelWidth);
		caption.setBounds (labelArea.withSizeKeepingCentre (labelArea.getWidth(), 18));
	};

	const auto placeHint = [&] (juce::Label& hint, juce::Rectangle<int>& line, int labelWidth)
	{
		auto hintArea = line.removeFromTop (juce::jmax (16, wrappedHeight (hint.getText(),
																		   hint.getFont(), controlWidth)));
		hintArea.removeFromLeft (labelWidth);
		hint.setBounds (hintArea);
	};

	for (const auto& row : rows)
	{
		switch (row.kind)
		{
			case RowKind::combo:
			case RowKind::slider:
			{
				auto line = area.removeFromTop (kRowHeight);
				placeCaption (*row.caption, line, kLabelWidth);
				const int maxWidth = row.kind == RowKind::combo ? 200 : 320;
				auto control = line.removeFromLeft (juce::jmin (maxWidth, line.getWidth()));
				row.control->setBounds (control.withSizeKeepingCentre (control.getWidth(), 26));
				area.removeFromTop (kRowGap);
				break;
			}

			case RowKind::toggle:
			{
				auto line = area.removeFromTop (22);
				line.removeFromLeft (kLabelWidth);
				auto control = line.removeFromLeft (juce::jmin (280, line.getWidth()));
				row.control->setBounds (control);
				placeHint (*row.hint, area, kLabelWidth);
				area.removeFromTop (kRowGap);
				break;
			}

			case RowKind::comboWithHint:
			{
				auto line = area.removeFromTop (kRowHeight);
				placeCaption (*row.caption, line, kLabelWidth);
				auto control = line.removeFromLeft (juce::jmin (200, line.getWidth()));
				row.control->setBounds (control.withSizeKeepingCentre (control.getWidth(), 26));
				area.removeFromTop (2);
				placeHint (*row.hint, area, kLabelWidth);
				break;
			}
		}
	}
}

void OscilloscopeSettingsPage::lookAndFeelChanged (void)
{
	repaint ();
}

void OscilloscopeSettingsPage::refreshLanguage (void)
{
	for (const auto& row : rows)
	{
		if (row.caption != nullptr)
		{
			row.caption->setText (i18n::tr (row.captionKey), juce::dontSendNotification);
		}
		else if (row.button != nullptr)
		{
			row.button->setButtonText (i18n::tr (row.captionKey));
		}

		if (row.hint != nullptr)
		{
			row.hint->setText (i18n::tr (row.hintKey), juce::dontSendNotification);
		}

		if (row.tooltipKey != nullptr && row.tooltipTarget != nullptr)
		{
			row.tooltipTarget->setTooltip (i18n::tr (row.tooltipKey));
		}
	}

	columnsBox.changeItemText (kColumnsAutoItemId, i18n::tr ("settings.oscilloscope.columnsAuto"));
	relabelEnumCombo (triggerBox, kTriggerItems);
	relabelEnumCombo (colorBox, kColorItems);
	relabelEnumCombo (mutedDisplayBox, kMutedDisplayItems);

	// ComboBox::changeItemText updates the popup items only; setSelectedId() is what re-reads
	// the selected item's text into the closed box (refresh() calls it for every box).
	refresh();

	if (getWidth() > 0)
	{
		resized();		// the wrapped hint heights depend on their translated text
	}

	repaint ();
}

FmSettingsPage::FmSettingsPage (void)
{
	for (auto* caption : { &sustainCaption, &releaseCaption, &noteCaption })
	{
		caption->setFont (juce::Font (juce::FontOptions (12.5f)));
		caption->setJustificationType (juce::Justification::centredLeft);
		addAndMakeVisible (*caption);
	}

	auto setUpSlider = [this] (juce::Slider& slider, const char* componentId,
							   const char* settingKey, void (toybox::settings::SettingsStore::*setter) (int))
	{
		slider.setComponentID (componentId);
		slider.setSliderStyle (juce::Slider::LinearHorizontal);
		slider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 76, 22);
		colourSliderTextBox (slider);

		if (const auto* setting = toybox::settings::numericSetting (settingKey))
		{
			slider.setRange ((double) setting->minimum, (double) setting->maximum,
							 (double) setting->step);
			slider.setTextValueSuffix (setting->suffix);
		}

		slider.onValueChange = [this, &slider, setter]
		{
			(toybox::settings::SettingsStore::getInstance ().*setter) ((int) std::lround (slider.getValue ()));
		};

		addAndMakeVisible (slider);
	};

	setUpSlider (sustainSlider, "settings.fm.sustain", "fm.sustainMs",
				 &toybox::settings::SettingsStore::setFmSustainMs);
	setUpSlider (releaseSlider, "settings.fm.release", "fm.releaseMs",
				 &toybox::settings::SettingsStore::setFmReleaseMs);

	// **The pitch every FM shape is rendered at.** Fixed rather than following the playing note - a
	// timbre that slides would re-render every frame - so it has to be pickable somewhere, and this
	// is the page that owns the other two numbers in the same calculation.
	setUpSlider (noteSlider, "settings.fm.note", "fm.note",
				 &toybox::settings::SettingsStore::setFmFixedNote);

	// **A pitch reads as a note name, in both directions.** "60" is a number a MIDI driver prints;
	// "C4" is what a person reads, and what they will type. The octave shift comes from the keyboard
	// setting, because which octave is called 4 is a preference this project already has - a
	// conversion that ignored it would show C4 and parse it as a different note.
	noteSlider.textFromValueFunction = [] (double value)
	{
		const int shift = octaveShiftForMiddleC (
			toybox::settings::SettingsStore::getInstance ().getKeyboardMiddleCOctave ());

		return midiNoteName ((int) std::lround (value), shift);
	};

	noteSlider.valueFromTextFunction = [this] (const juce::String& text)
	{
		const int shift = octaveShiftForMiddleC (
			toybox::settings::SettingsStore::getInstance ().getKeyboardMiddleCOctave ());

		const int note = midiNoteFromName (text, shift);

		// -1 means "not a note": keep what the slider had rather than snapping to the bottom, which
		// is what returning the parsed value would do.
		return note >= 0 ? (double) note : noteSlider.getValue ();
	};

	noteSlider.updateText ();

	normaliseButton.setComponentID ("settings.fm.normalise");
	normaliseButton.onClick = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setFmNormalise (normaliseButton.getToggleState ());
	};
	addAndMakeVisible (normaliseButton);

	exportPitchButton.setComponentID ("settings.fm.exportAtPlayedPitch");
	exportPitchButton.onClick = [this]
	{
		toybox::settings::SettingsStore::getInstance ()
			.setFmExportAtPlayedPitch (exportPitchButton.getToggleState ());
	};
	addAndMakeVisible (exportPitchButton);

	refreshLanguage ();
	refresh ();
}

void FmSettingsPage::refresh (void)
{
	const auto& store = toybox::settings::SettingsStore::getInstance ();

	sustainSlider.setValue ((double) store.getFmSustainMs (), juce::dontSendNotification);
	releaseSlider.setValue ((double) store.getFmReleaseMs (), juce::dontSendNotification);
	noteSlider.setValue ((double) store.getFmFixedNote (), juce::dontSendNotification);
	normaliseButton.setToggleState (store.getFmNormalise (), juce::dontSendNotification);
	exportPitchButton.setToggleState (store.getFmExportAtPlayedPitch (),
									  juce::dontSendNotification);
}

void FmSettingsPage::paint (juce::Graphics& g)
{
	paintHeading (g, i18n::tr ("settings.fm"), i18n::tr ("settings.fm.explanation"),
				  getLocalBounds (), kTwoLineHeadingHeight, 2);
}

void FmSettingsPage::resized (void)
{
	auto area = pageContent (getLocalBounds (), kTwoLineHeadingHeight);

	sustainCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);
	sustainSlider.setBounds (area.removeFromTop (kFooterHeight));
	area.removeFromTop (14);

	releaseCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);
	releaseSlider.setBounds (area.removeFromTop (kFooterHeight));
	area.removeFromTop (14);

	noteCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);
	noteSlider.setBounds (area.removeFromTop (kFooterHeight));
	area.removeFromTop (14);

	normaliseButton.setBounds (area.removeFromTop (22));
	exportPitchButton.setBounds (area.removeFromTop (22));
}

void FmSettingsPage::lookAndFeelChanged (void)
{
	repaint ();
}

void FmSettingsPage::refreshLanguage (void)
{
	if (const auto* setting = toybox::settings::numericSetting ("fm.sustainMs"))
	{
		sustainCaption.setText (i18n::tr (setting->labelKey), juce::dontSendNotification);
	}

	if (const auto* setting = toybox::settings::numericSetting ("fm.releaseMs"))
	{
		releaseCaption.setText (i18n::tr (setting->labelKey), juce::dontSendNotification);
	}

	if (const auto* setting = toybox::settings::numericSetting ("fm.note"))
	{
		noteCaption.setText (i18n::tr (setting->labelKey), juce::dontSendNotification);
	}

	normaliseButton.setButtonText (i18n::tr ("settings.fm.normalise"));
	exportPitchButton.setButtonText (i18n::tr ("settings.fm.exportAtPlayedPitch"));
}

AudioSettingsPage::AudioSettingsPage (void)
{
	deviceLabel.setComponentID ("settings.audio.device");
	deviceLabel.setFont (juce::Font (juce::FontOptions (13.0f)));
	deviceLabel.setJustificationType (juce::Justification::centredLeft);
	// A driver names a device as long as it likes ("Speakers (Realtek(R) Audio)"), and this is the
	// one line on the page worth reading, so it shrinks rather than being cut off.
	deviceLabel.setMinimumHorizontalScale (1.0f);

	settingsButton.setComponentID ("settings.audio.open");
	settingsButton.onClick = []
	{
		if (auto& table = toybox::standalone::hooks(); table.showAudioSettings != nullptr)
		{
			table.showAudioSettings();
		}
	};

	hintLabel.setComponentID ("settings.audio.hint");
	hintLabel.setFont (juce::Font (juce::FontOptions (12.0f)));
	hintLabel.setJustificationType (juce::Justification::topLeft);
	hintLabel.setMinimumHorizontalScale (1.0f);

	addAndMakeVisible (deviceLabel);
	addAndMakeVisible (settingsButton);
	addAndMakeVisible (hintLabel);

	refreshLanguage();
	lookAndFeelChanged();

	// The dialog is modal and says nothing when it closes, so the line is re-read while this page
	// exists: that is how the new device shows up, and headphones plugged in are noticed too. Two
	// string comparisons a second, and only while the panel is on screen.
	startTimer (500);
}

void AudioSettingsPage::refresh (void)
{
	juce::String line;

	if (auto& table = toybox::standalone::hooks(); table.describeAudioDevice != nullptr)
	{
		line = table.describeAudioDevice();
	}

	if (line.isEmpty())
	{
		line = i18n::tr ("settings.audio.noDevice");
	}

	if (line == shownLine)
	{
		return;
	}

	shownLine = line;
	deviceLabel.setText (line, juce::dontSendNotification);
}

void AudioSettingsPage::timerCallback (void)
{
	if (isShowing())
	{
		refresh();
	}
}

void AudioSettingsPage::refreshLanguage (void)
{
	settingsButton.setButtonText (i18n::tr ("settings.audio.open"));
	hintLabel.setText (i18n::tr ("settings.audio.hint"), juce::dontSendNotification);
	shownLine.clear();		// force refresh() to re-apply the placeholder if it is showing
	refresh();
	repaint();
}

void AudioSettingsPage::paint (juce::Graphics& g)
{
	paintHeading (g, i18n::tr ("settings.audio"),
				  i18n::tr ("settings.audio.explanation"), getLocalBounds());
}

void AudioSettingsPage::resized (void)
{
	auto area = pageContent (getLocalBounds());

	deviceLabel.setBounds (area.removeFromTop (22));
	area.removeFromTop (theme::cardGap + 6);
	settingsButton.setBounds (area.removeFromTop (kFooterHeight).removeFromLeft (196));
	area.removeFromTop (theme::cardGap + 6);
	hintLabel.setBounds (area.removeFromTop (44));
}

void AudioSettingsPage::lookAndFeelChanged (void)
{
	// The device line is a read value like the settings path on the General page, so it takes the
	// LookAndFeel's primary text colour; the hint is the explanation.
	hintLabel.setColour (juce::Label::textColourId, theme::secondaryText());
}

//==============================================================================
// Language

LanguageSettingsPage::LanguageSettingsPage (void)
{
	languageBox.setComponentID ("settings.language.select");
	languageBox.setTooltip (i18n::tr ("settings.language.selectTooltip"));
	languageBox.onChange = [this]
	{
		const int index = languageBox.getSelectedId() - 1;

		if (index < 0 || index >= (int) shownLanguages.size())
		{
			return;
		}

		if (! i18n::LanguageManager::getInstance().selectById (shownLanguages[(std::size_t) index].id))
		{
			refresh();
		}
	};
	addAndMakeVisible (languageBox);

	sourceLabel.setComponentID ("settings.language.source");
	sourceLabel.setFont (juce::Font (juce::FontOptions (13.0f)));
	sourceLabel.setJustificationType (juce::Justification::centredLeft);
	sourceLabel.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (sourceLabel);

	detailLabel.setComponentID ("settings.language.detail");
	detailLabel.setFont (juce::Font (juce::FontOptions (12.0f)));
	detailLabel.setJustificationType (juce::Justification::centredLeft);
	detailLabel.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (detailLabel);

	warningsLabel.setComponentID ("settings.language.warnings");
	warningsLabel.setFont (juce::Font (juce::FontOptions (12.0f)));
	warningsLabel.setJustificationType (juce::Justification::topLeft);
	warningsLabel.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (warningsLabel);

	openFolderButton.setComponentID ("settings.language.openFolder");
	openFolderButton.onClick = [this] { openFolder(); };
	addAndMakeVisible (openFolderButton);

	rescanButton.setComponentID ("settings.language.rescan");
	rescanButton.onClick = [this] { rescan(); };
	addAndMakeVisible (rescanButton);

	refreshLanguage();
	lookAndFeelChanged();
}

void LanguageSettingsPage::refreshLanguage (void)
{
	openFolderButton.setButtonText (i18n::tr ("settings.language.openFolder"));
	rescanButton.setButtonText (i18n::tr ("settings.language.rescan"));
	languageBox.setTooltip (i18n::tr ("settings.language.selectTooltip"));

	refresh();
	repaint();
}

void LanguageSettingsPage::refresh (void)
{
	rebuildList();

	auto& manager = i18n::LanguageManager::getInstance();
	const auto currentId = manager.getCurrentId();
	const auto current = std::find_if (shownLanguages.begin(), shownLanguages.end(),
									   [&currentId] (const i18n::LanguageInfo& info)
									   {
										   return info.id == currentId;
									   });

	if (current != shownLanguages.end() && ! current->builtIn)
	{
		sourceLabel.setText (i18n::tr ("settings.language.sourceFile",
									   current->file.getFullPathName()),
							 juce::dontSendNotification);
	}
	else
	{
		sourceLabel.setText (i18n::tr ("settings.language.sourceBuiltin", manager.getCurrentName()),
							 juce::dontSendNotification);
	}

	detailLabel.setText (i18n::tr ("settings.language.detail", manager.getCurrentLanguageTag(),
								   juce::String (manager.getCurrentMissingKeyCount())),
						 juce::dontSendNotification);

	juce::StringArray lines;

	if (manager.getSelectionWarning().isNotEmpty())
	{
		lines.add (manager.getSelectionWarning());
	}

	lines.addArray (manager.getWarnings());
	warningsLabel.setText (lines.joinIntoString ("\n"), juce::dontSendNotification);
}

void LanguageSettingsPage::rebuildList (void)
{
	auto& manager = i18n::LanguageManager::getInstance();
	shownLanguages = manager.getAvailable();

	const auto currentId = manager.getCurrentId();
	languageBox.clear (juce::dontSendNotification);

	int selected = 0;

	for (std::size_t i = 0; i < shownLanguages.size(); ++i)
	{
		const auto& info = shownLanguages[i];
		languageBox.addItem (manager.getDisplayName (info), (int) i + 1);

		if (info.id == currentId)
		{
			selected = (int) i + 1;
		}
	}

	languageBox.setSelectedId (selected, juce::dontSendNotification);
}

void LanguageSettingsPage::rescan (void)
{
	i18n::LanguageManager::getInstance().rescan();
	refresh();

	// A file that was just added or fixed is not necessarily the selected one, but the pack in
	// force may still have changed; the store's broadcast is what re-reads every open window.
	toybox::settings::SettingsStore::getInstance().notifyChanged();
}

void LanguageSettingsPage::openFolder (void)
{
	// Creating it here is the point: a user who never made a translation should not have to
	// guess the folder's name before the button works.
	const auto directory = i18n::LanguageManager::externalDirectory();

	if (directory.createDirectory())
	{
		directory.revealToUser();
	}
}

void LanguageSettingsPage::paint (juce::Graphics& g)
{
	paintHeading (g, i18n::tr ("settings.language"),
				  i18n::tr ("settings.language.explanation"), getLocalBounds(),
				  kTwoLineHeadingHeight, 2);
}

void LanguageSettingsPage::resized (void)
{
	auto area = pageContent (getLocalBounds(), kTwoLineHeadingHeight);

	languageBox.setBounds (area.removeFromTop (28).removeFromLeft (300));
	area.removeFromTop (theme::cardGap + 2);
	sourceLabel.setBounds (area.removeFromTop (20));
	detailLabel.setBounds (area.removeFromTop (20));
	area.removeFromTop (4);
	warningsLabel.setBounds (area.removeFromTop (52));

	area.removeFromTop (theme::cardGap);
	auto buttons = area.removeFromTop (kFooterHeight);
	openFolderButton.setBounds (buttons.removeFromLeft (130));
	buttons.removeFromLeft (8);
	rescanButton.setBounds (buttons.removeFromLeft (104));
}

void LanguageSettingsPage::lookAndFeelChanged (void)
{
	sourceLabel.setColour (juce::Label::textColourId, theme::primaryText());
	detailLabel.setColour (juce::Label::textColourId, theme::secondaryText());
	warningsLabel.setColour (juce::Label::textColourId, theme::secondaryText());
}

//==============================================================================
// The MIDI page

void CircleHelpButton::paintButton (juce::Graphics& g, bool isMouseOver, bool isButtonDown)
{
	// A hairline circle and a glyph: no button chrome, because the "?" has to read as the tail of
	// the label it follows rather than as a control of its own.
	const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
	const juce::Colour colour = (isMouseOver || isButtonDown) ? theme::accent() : theme::secondaryText();

	g.setColour (colour.withAlpha (isMouseOver || isButtonDown ? 0.30f : 0.16f));
	g.fillEllipse (bounds);
	g.setColour (colour);
	g.drawEllipse (bounds, 1.0f);

	g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
	g.drawFittedText ("?", getLocalBounds(), juce::Justification::centred, 1, 1.0f);
}

MidiSettingsPage::MidiSettingsPage (void)
{
	bendButton.setComponentID ("settings.midi.bend");
	bendButton.onClick = [this]
	{
		toybox::settings::SettingsStore::getInstance()
			.setMidiPitchBendEnabled (bendButton.getToggleState());
		refresh();
	};
	addAndMakeVisible (bendButton);

	bendHint.setFont (juce::Font (juce::FontOptions (12.5f)));
	bendHint.setJustificationType (juce::Justification::topLeft);
	bendHint.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (bendHint);

	rangeCaption.setFont (juce::Font (juce::FontOptions (12.5f)));
	rangeCaption.setJustificationType (juce::Justification::centredLeft);
	addAndMakeVisible (rangeCaption);

	rangeSlider.setComponentID ("settings.midi.range");
	rangeSlider.setSliderStyle (juce::Slider::LinearHorizontal);
	rangeSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 68, 22);
	colourSliderTextBox (rangeSlider);
	rangeSlider.setRange ((double) settings::midi::minPitchBendRange,
						  (double) settings::midi::maxPitchBendRange, 1.0);
	rangeSlider.onValueChange = [this]
	{
		toybox::settings::SettingsStore::getInstance()
			.setMidiPitchBendRange ((int) std::lround (rangeSlider.getValue()));
		refresh();
	};
	addAndMakeVisible (rangeSlider);

	rangeHint.setFont (juce::Font (juce::FontOptions (12.5f)));
	rangeHint.setJustificationType (juce::Justification::topLeft);
	rangeHint.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (rangeHint);

	rootButton.setComponentID ("settings.midi.sampleRoot");
	rootButton.onClick = [this]
	{
		toybox::settings::SettingsStore::getInstance()
			.setTransposeBySampleRoot (rootButton.getToggleState());
		refresh();

		// The stored value only decides the *next* build, and the note numbers are part of that
		// build: the window reloads the song at the position it was at, which is the only way the
		// switch can take effect without the user reopening anything.
		if (onSampleRootChanged != nullptr)
		{
			onSampleRootChanged();
		}
	};
	addAndMakeVisible (rootButton);

	// Two kinds of text: the recommendation stays visible under the toggle (one short line), the
	// reasoning goes into this circle's tooltip.
	rootHelp.setComponentID ("settings.midi.sampleRootHelp");
	addAndMakeVisible (rootHelp);

	rootHint.setFont (juce::Font (juce::FontOptions (12.5f)));
	rootHint.setJustificationType (juce::Justification::topLeft);
	rootHint.setMinimumHorizontalScale (1.0f);
	addAndMakeVisible (rootHint);

	refreshLanguage();
	lookAndFeelChanged();
}

void MidiSettingsPage::refreshLanguage (void)
{
	bendButton.setButtonText (i18n::tr ("settings.midi.bend"));
	bendHint.setText (i18n::tr ("settings.midi.bendHint"), juce::dontSendNotification);
	rangeCaption.setText (i18n::tr ("settings.midi.range"), juce::dontSendNotification);
	rangeSlider.setTextValueSuffix (" " + i18n::tr ("settings.midi.semitones"));
	rangeHint.setText (i18n::tr ("settings.midi.rangeHint"), juce::dontSendNotification);
	rootButton.setButtonText (i18n::tr ("settings.midi.sampleRoot"));
	// The tooltip explains only *why* the switch exists; *which chips it is for* is the line under
	// the toggle, because that is the part someone scanning the page needs.
	rootHelp.setTooltip (i18n::tr ("settings.midi.sampleRootHint"));
	rootHint.setText (i18n::tr ("settings.midi.sampleRootRecommended"), juce::dontSendNotification);
	refresh();
	repaint();
}

void MidiSettingsPage::refresh (void)
{
	auto& store = toybox::settings::SettingsStore::getInstance();
	const bool enabled = store.getMidiPitchBendEnabled();

	bendButton.setToggleState (enabled, juce::dontSendNotification);
	rangeSlider.setValue ((double) store.getMidiPitchBendRange(), juce::dontSendNotification);
	rootButton.setToggleState (store.getTransposeBySampleRoot(), juce::dontSendNotification);

	// With bends off the range is not used by anything, so it is shown greyed rather than hidden:
	// the row keeps its place, and the value is still there when the switch goes back on.
	rangeSlider.setEnabled (enabled);
	rangeCaption.setAlpha (enabled ? 1.0f : 0.5f);
	rangeHint.setAlpha (enabled ? 1.0f : 0.5f);
}

void MidiSettingsPage::paint (juce::Graphics& g)
{
	paintHeading (g, i18n::tr ("settings.midi"),
				  i18n::tr ("settings.midi.explanation"), getLocalBounds(), kTwoLineHeadingHeight, 2);
}

void MidiSettingsPage::resized (void)
{
	auto area = pageContent (getLocalBounds(), kTwoLineHeadingHeight);

	bendButton.setBounds (area.removeFromTop (24).removeFromLeft (300));
	area.removeFromTop (4);
	bendHint.setBounds (area.removeFromTop (34));

	area.removeFromTop (theme::cardGap + 4);

	rangeCaption.setBounds (area.removeFromTop (18));
	area.removeFromTop (4);

	auto rangeRow = area.removeFromTop (kFooterHeight);
	rangeSlider.setBounds (rangeRow.removeFromLeft (juce::jmin (300, rangeRow.getWidth())));

	area.removeFromTop (6);
	rangeHint.setBounds (area.removeFromTop (52));

	area.removeFromTop (theme::cardGap + 4);

	auto rootRow = area.removeFromTop (24);

	// The circle has to sit right after the toggle's own text, so its x comes from the text width
	// rather than from a fixed 300 px box: the box would leave the "?" stranded in the middle of
	// the row. The toggle draws its 20 px check box plus a 6 px gap before the text.
	const juce::Font toggleFont (juce::FontOptions (14.0f));
	const int toggleWidth = 20 + 6
		+ (int) std::ceil (toggleFont.getStringWidthFloat (rootButton.getButtonText()));
	rootButton.setBounds (rootRow.removeFromLeft (juce::jmin (rootRow.getWidth(), toggleWidth)));
	rootRow.removeFromLeft (4);
	rootHelp.setBounds (rootRow.removeFromLeft (16).withSizeKeepingCentre (16, 16));

	area.removeFromTop (2);

	// Measured rather than budgeted. Thirty-two pixels was "room for two lines", and this hint is
	// three lines in Chinese: the third was replaced by an ellipsis, which is a worse outcome than
	// the two lines the budget was for.
	rootHint.setBounds (area.removeFromTop (juce::jmax (18, wrappedHeight (rootHint.getText (),
																			 rootHint.getFont (),
																			 area.getWidth ()))));
}

void MidiSettingsPage::lookAndFeelChanged (void)
{
	bendHint.setColour (juce::Label::textColourId, theme::secondaryText());
	rangeCaption.setColour (juce::Label::textColourId, theme::secondaryText());
	rangeHint.setColour (juce::Label::textColourId, theme::secondaryText());

	// This is the page that first met the problem: its number field drew an empty box because the
	// slider's label had copied white text from a look and feel built before the theme was known.
	// The fix stayed local to this page for a while, which is why the keyboard page's two fields
	// kept doing it. colourSliderTextBox() is shared now.
	colourSliderTextBox (rangeSlider);

	rootHint.setColour (juce::Label::textColourId, theme::secondaryText());
	}

//==============================================================================
// The pages, in the order the sidebar and the stack hold them

namespace
{
	/** One settings page, described once.

		Adding a page used to be seven edits: the index enum, a member pointer, the `new`, the
		`addView`, the sidebar row, a case in the language switch and a line in the refresh loop.
		Two of those were forgotten the last time one was added - the sidebar label of two pages
		stopped following the interface language, and nothing noticed, because nothing checks a
		label.

		Here a page is one row, and the row's position in this table is its index. The three orders
		that used to have to agree cannot disagree any more: they are this table.
	*/
	/** A page made the one way all of them are made.

		A function rather than eight lambdas because the bodies would be identical, and returning an
		owning pointer rather than a raw one so that the row's answer has an owner from the moment it
		exists - the stack takes it over a few lines later, and between those two points there used
		to be a window where a raw pointer was nobody's.
	*/
	template <typename PageType>
	std::unique_ptr<View> makePage (void)
	{
		return std::unique_ptr<View> (new PageType ());
	}

	struct PageSpec
	{
		const char* id;			// the tree item's identity, and the component id's suffix
		const char* titleKey;	// the i18n key, and the only place a page's name is written
		std::unique_ptr<View> (*make) (void);
		bool standaloneOnly;	// a plugin build has no audio device to choose between
	};

	const PageSpec kPages[] =
	{
		{ "appearance", "settings.appearance", &makePage<AppearanceSettingsPage>, false },
		{ "general",    "settings.general",    &makePage<GeneralSettingsPage>,    false },
		{ "language",   "settings.language",   &makePage<LanguageSettingsPage>,   false },
		{ "midi",       "settings.midi",       &makePage<MidiSettingsPage>,       false },
		{ "nes",        "settings.nes",        &makePage<NesSettingsPage>,        false },
		{ "vgm",        "settings.vgm",        &makePage<VgmSettingsPage>,        false },
		{ "keyboard",   "settings.keyboard",   &makePage<KeyboardSettingsPage>,   false },
		{ "oscilloscope", "settings.oscilloscope", &makePage<OscilloscopeSettingsPage>, false },
		{ "mixer",      "settings.mixer",      &makePage<MixerSettingsPage>,      false },
		{ "fm", "settings.fm", &makePage<FmSettingsPage>, false },
		{ "export",     "settings.export",     &makePage<ExportSettingsPage>,     false },
		{ "audio",      "settings.audio",      &makePage<AudioSettingsPage>,      true  },
	};

	constexpr int kPageCount = (int) (sizeof (kPages) / sizeof (kPages[0]));
}

//==============================================================================
// The overlay

SettingsOverlay::SettingsOverlay (void)
{
	setComponentID ("settings");

	// The sidebar. The root is not drawn: its children are the pages, and a root that is visible
	// would be one more thing to click and to collapse - "the root cannot be selected" is then not
	// even a rule to enforce, the row is simply not there.
	tree.setComponentID ("settings.tree");
	tree.setRootItemVisible (false);
	// and no markers either: without them the rows lose their indent as well, which is what a flat
	// list of a few pages wants
	tree.setOpenCloseButtonsVisible (false);

	rootItem = std::make_unique<CategoryItem> ("root", "settings", -1, nullptr);

	// One pass for all three: the table knows the order, and every page is made, stacked and
	// labelled from the same row. A plugin build has no audio device to choose between, so a page
	// marked standalone-only simply is not there - and because the index a row carries is the
	// stack's own, skipping one cannot shift the pages after it.
	const bool hasAudio = toybox::standalone::available ();

	for (int i = 0; i < kPageCount; ++i)
	{
		const auto& spec = kPages[i];

		if (spec.standaloneOnly && ! hasAudio)
		{
			continue;
		}

		auto view = spec.make ();
		view->setComponentID (juce::String ("settings.page.") + spec.id);

		// The one page that answers back: its sample-root switch changes the note numbers, so the
		// answer has to come back here rather than stay inside the page. Forwarded rather than
		// handled - only the window owns an engine, and reloading a song at the position it was at
		// is what makes the switch take effect.
		//
		// Recognised by type because that is what it is, not by a column in the table: wiring needs
		// `this`, and the table is static. Done before the handover, while the pointer is still
		// ours - after it, reaching the page again would mean asking the stack.
		if (auto* midi = dynamic_cast<MidiSettingsPage*> (view.get ()))
		{
			midi->onSampleRootChanged = [this]
			{
				if (onSampleRootChanged != nullptr)
				{
					onSampleRootChanged();
				}
			};
		}

		if (auto* vgm = dynamic_cast<VgmSettingsPage*> (view.get ()))
		{
			vgm->onSkipSilentTracksChanged = [this]
			{
				if (onSkipSilentTracksChanged != nullptr)
				{
					onSkipSilentTracksChanged();
				}
			};
		}

		// The handover, at one visible point: before this line the local owns it, after it the
		// stack does. There is no moment in between when it belongs to nobody.
		pages.addView (view.release ());

		rootItem->addSubItem (new CategoryItem (spec.id, spec.titleKey, pages.getNumViews () - 1,
											   [this] (int page) { pages.setCurrentView (page); }));
	}

	tree.setRootItem (rootItem.get());
	addAndMakeVisible (tree);

	addAndMakeVisible (pages);

	closeButton.setComponentID ("settings.close");
	closeButton.onClick = [this] { dismiss(); };
	addAndMakeVisible (closeButton);

	// the store, not the constructor argument: the pages read their own values, and only show
	// what a `setThemeMode()` would have written
	refreshLanguage();
	refreshFromStore();
	lookAndFeelChanged();
}

void SettingsOverlay::refreshLanguage (void)
{
	closeButton.setButtonText (i18n::tr ("common.close"));

	if (auto* root = dynamic_cast<CategoryItem*> (rootItem.get()))
	{
		root->refreshLabel ();
	}

	// Every row, each asking for its own label. The switch that stood here listed the pages by
	// index and was missing two of them, so those two stopped following the interface language -
	// and nothing said so, because a wrong label is not an error to anything but a reader.
	for (int i = 0; i < rootItem->getNumSubItems(); ++i)
	{
		if (auto* row = dynamic_cast<CategoryItem*> (rootItem->getSubItem (i)))
		{
			row->refreshLabel ();
		}
	}

	pages.refreshLanguage();
	repaint();
}

bool SettingsOverlay::showPage (const juce::String& pageId)
{
	auto* root = dynamic_cast<CategoryItem*> (rootItem.get ());

	if (root == nullptr)
	{
		return false;
	}

	for (int i = 0; i < root->getNumSubItems (); ++i)
	{
		auto* row = dynamic_cast<CategoryItem*> (root->getSubItem (i));

		if (row != nullptr && row->getItemId () == pageId)
		{
			// Through the stack rather than the tree: `page` is the index the row was given when
			// its page was added, and the stack is what owns them. The row is also marked
			// selected: the sidebar must show the page the request landed on, and refreshFromStore
			// only did that for the page the overlay already had.
			pages.setCurrentView (row->getPageIndex ());
			row->setSelected (true, true, juce::dontSendNotification);
			return true;
		}
	}

	return false;
}

void SettingsOverlay::refreshFromStore (void)
{
	for (int i = 0; i < pages.getNumViews(); ++i)
	{
		pages.getView (i)->refresh ();
	}

	// The sidebar shows which page is up. Set here rather than only from a click in the tree,
	// because the pages stay where they were left - and an overlay that comes up with nothing
	// marked in its sidebar looks broken.
	if (auto* item = rootItem->getSubItem (pages.getCurrentViewIndex()))
	{
		item->setSelected (true, true, juce::dontSendNotification);
	}
}

void SettingsOverlay::dismiss (void)
{
	if (onClose != nullptr)
	{
		onClose();
	}
}

juce::Rectangle<int> SettingsOverlay::panelBounds (void) const
{
	const int width = juce::jmax (380, juce::jmin (kPanelWidth, getWidth() - 40));
	const int height = juce::jmax (300, juce::jmin (kPanelHeight, getHeight() - 40));
	return getLocalBounds().withSizeKeepingCentre (width, height);
}

juce::Rectangle<int> SettingsOverlay::bodyBounds (void) const
{
	auto body = panelBounds().reduced (kPanelPadding, kPanelPadding);
	body.removeFromBottom (kFooterHeight + kFooterGap);
	body.removeFromTop (kTitleHeight + kTitleGap);
	return body;
}

juce::Rectangle<int> SettingsOverlay::sidebarBounds (void) const
{
	return bodyBounds().removeFromLeft (kSidebarWidth);
}

juce::Rectangle<int> SettingsOverlay::pageAreaBounds (void) const
{
	auto area = bodyBounds();
	area.removeFromLeft (kSidebarWidth + kSidebarGap);
	return area;
}

juce::Rectangle<int> SettingsOverlay::footerBounds (void) const
{
	return panelBounds().reduced (kPanelPadding, kPanelPadding).removeFromBottom (kFooterHeight);
}

void SettingsOverlay::paint (juce::Graphics& g)
{
	// The scrim, exactly as over the About box: it dims the window, and the area around the panel
	// is the "go back" one that mouseDown() below acts on.
	g.fillAll (theme::scrim ());

	const auto panel = panelBounds().toFloat();
	g.setColour (theme::card());
	g.fillRoundedRectangle (panel, theme::cardRadius);
	g.setColour (theme::cardBorder());
	g.drawRoundedRectangle (panel.reduced (0.5f), theme::cardRadius, 1.0f);

	auto inner = panelBounds().reduced (kPanelPadding, kPanelPadding);
	auto title = inner.removeFromTop (kTitleHeight);
	g.setColour (theme::primaryText());
	g.setFont (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)));
	g.drawText (i18n::tr ("settings"), title, juce::Justification::centredLeft, false);

	// The sidebar is a card of its own, and the one inside the panel is recessed rather than
	// raised: it is the window colour, which is the surface *below* a card in both palettes.
	const auto sidebar = sidebarBounds();
	g.setColour (theme::window());
	g.fillRoundedRectangle (sidebar.toFloat(), theme::buttonRadius);
	g.setColour (theme::cardBorder());
	g.drawRoundedRectangle (sidebar.toFloat().reduced (0.5f), theme::buttonRadius, 1.0f);
}

void SettingsOverlay::resized (void)
{
	// the rows sit inside the rounded card paint() draws
	tree.setBounds (sidebarBounds().reduced (5, 6));
	pages.setBounds (pageAreaBounds());
	closeButton.setBounds (footerBounds().removeFromRight (92));
}

void SettingsOverlay::lookAndFeelChanged (void)
{
	// The tree is the only control here that paints itself from colour IDs of its own, and
	// setColour() stores a copy - so this is where a theme change reaches it. The pages re-apply
	// their own colours in their own lookAndFeelChanged(), and everything else is painted with
	// theme:: colours at paint time.
	tree.setColour (juce::TreeView::backgroundColourId, juce::Colours::transparentBlack);
	tree.setColour (juce::TreeView::linesColourId, theme::cardBorder());
	tree.setColour (juce::TreeView::selectedItemBackgroundColourId, theme::accent().withAlpha (0.16f));
	// the row fills would paint over the sidebar card behind them
	tree.setColour (juce::TreeView::oddItemsColourId, juce::Colours::transparentBlack);
	tree.setColour (juce::TreeView::evenItemsColourId, juce::Colours::transparentBlack);

	// And the value boxes, for the same reason: each one holds a copy of the colours its slider
	// read when it was built. Walking them all here means a page added later is covered without
	// anyone remembering to colour its fields.
	colourSlidersIn (*this);
}

void SettingsOverlay::mouseDown (const juce::MouseEvent& event)
{
	// a click on the panel is the panel's business; one on the scrim around it goes back
	if (! panelBounds().contains (event.getPosition()))
	{
		dismiss();
	}
}

bool SettingsOverlay::keyPressed (const juce::KeyPress& key)
{
	// Escape and nothing else: Ctrl+, belongs to the window (PluginEditor::keyPressed), which owns
	// opening this - the same split as the About box.
	if (key == juce::KeyPress::escapeKey)
	{
		dismiss();
		return true;
	}

	return false;
}

} // namespace toybox::ui
