#pragma once

#include "View.h"
#include "ViewStack.h"
#include "i18n/LanguageManager.h"
#include "settings/SettingsStore.h"

#include <vector>

namespace toybox::ui
{

/**
	**A label that wraps at its width and keeps the font it was given.**

	`juce::Label` draws through `drawFittedText`, which shrinks the type to fit whatever height the
	layout allowed - so a hint long enough to need eight lines came out visibly smaller than the text
	above it, and the screenshot showed it. This lays the same string out with `TextLayout`, which
	wraps and never scales; the height it wants is `wrappedHeight()` of the same string, which is why
	the two belong together.

	Used by the pages whose explanation is a paragraph rather than a sentence.
*/
class WrappedLabel : public juce::Label
{
public:
	void paint (juce::Graphics& g) override
	{
		juce::AttributedString block;
		block.setJustification (getJustificationType ());

		// Append with the font and colour in the same call. `setFont()`/`setColour()` on an empty
		// AttributedString apply to an empty range, so the appended text kept JUCE's default
		// black - readable in the light theme, invisible in the dark one.
		block.append (getText (), getFont (), findColour (juce::Label::textColourId));

		juce::TextLayout layout;
		layout.createLayout (block, (float) juce::jmax (1, getWidth ()));
		layout.draw (g, getLocalBounds ().toFloat ());
	}
};

/** How one row of a settings page is laid out. `combo`/`slider`/`labelledToggle` use the stacked
	page layout (caption above, control below); `toggle` and `comboWithHint` are the two-column
	Oscilloscope page's inline switch and combo-with-hint rows. */
enum class SettingsRowKind
{
	combo,
	slider,
	toggle,
	comboWithHint,
	labelledToggle
};

/** **One row of a settings page**, described once. The table of rows drives `resized()` and
	`refreshLanguage()`, so adding a row is one entry plus its control members instead of an item
	in several lists that could fall out of step (code-quality.md §4). `resized()` chooses the
	layout from the page (stacked or two-column); a positive `controlMaxWidth` overrides the
	kind's default width, which lives beside the layout helpers in the .cpp with the other
	metrics. Per-row hints belong to the two-column layout; stacked pages use their own trailing
	hint. */
struct SettingsRow
{
	SettingsRowKind kind = SettingsRowKind::combo;
	juce::Label* caption = nullptr;				// null for an inline toggle (the button carries it)
	juce::Component* control = nullptr;
	juce::Label* hint = nullptr;
	juce::Button* button = nullptr;				// inline toggle rows only
	juce::SettableTooltipClient* tooltipTarget = nullptr;
	const char* captionKey = nullptr;			// null when the page supplies the caption itself
	const char* hintKey = nullptr;
	const char* tooltipKey = nullptr;
	int controlMaxWidth = 0;					// 0 = the layout's default for the kind
};

/**
	The Appearance page: the palette and the typeface the whole application draws with.

	Light and Dark are two views of one stored value, and the store is the value - so this page,
	the Theme menu and the palette actually in force cannot disagree: all three ask
	`settings/SettingsStore.h`. The two options are radio buttons (JUCE keeps a radio group
	exclusive by itself), "Follow system" is the third choice drawn as the checkbox the menu item
	describes, and clicking an option turns the checkbox off - which is exactly what clicking Light
	or Dark in the menu does (docs/desgin/settings-and-theme-design.md sections 6 and 7).

	While the checkbox is on, the line under it says which palette that *is* at the moment: a
	platform that cannot answer then shows "Light" instead of a switch that looks broken
	(section 8).

	The font row stores a family for the next editor. JUCE caches the typeface inside each Font
	when it is first used, so changing the default in place would leave every existing label on
	the old face; the page therefore asks for the window to be reopened instead of pretending the
	change is live.
*/
class AppearanceSettingsPage : public View
{
public:
	AppearanceSettingsPage (void);

	juce::String getViewId (void) const override { return "settings-appearance"; }
	juce::String getViewName (void) const override { return i18n::tr ("settings.appearance"); }

	/** Re-reads the stored mode and font into the controls. No window timer drives this stack,
		so this runs when the page comes up, after every click here and after the font picker
		accepts a family. */
	void refresh (void) override;

	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void refreshLanguage (void) override;

private:
	/** Stores `mode`, then puts the controls back in step with it. The refresh is here rather than
		in a change listener because the store does nothing when the mode is the one it already has
		(by design, section 4) - a click on the option that was already on changes no state, so it
		broadcasts nothing, and the page has to be right anyway. */
	void select (toybox::settings::SettingsStore::ThemeMode mode);

	/** Opens the system-font list; the chosen family is stored for the next editor. */
	void chooseFont (void);

	/** What "follow system" resolves to at this moment, e.g. "Follow system (now: Dark)". */
	juce::String describeFollowSystem (void) const;

	juce::Label themeSectionLabel;
	juce::Label fontSectionLabel;
	juce::TextButton lightButton;
	juce::TextButton darkButton;
	juce::ToggleButton followButton;
	juce::Label currentLabel;	// the line under the checkbox, only while it is on
	juce::Label fontValue;
	juce::TextButton chooseFontButton;
	juce::Label fontHint;
	juce::Label restartLabel;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AppearanceSettingsPage)
};

//==============================================================================

/**
	The General page: how the standalone starts, where the settings live, and how to put them back.

	The path and the error are answers the store already has - the one it read at startup, and the
	error of the last write it attempted - so this page owns no state of its own (section 6).
*/
class GeneralSettingsPage : public View
{
public:
	GeneralSettingsPage (void);

	juce::String getViewId (void) const override { return "settings-general"; }
	juce::String getViewName (void) const override { return i18n::tr ("settings.general"); }

	/** Re-reads the file path and whatever the store last failed at. */
	void refresh (void) override;

	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void refreshLanguage (void) override;

private:
	// "Reuse the running window": a switch on Windows, a statement on macOS (the system opens a
	// document in the running application, so there is nothing to switch), and neither on Linux
	// (no hand-over exists there - see Source/Standalone/StandaloneApp.cpp). All three are
	// declared; only the one this platform can offer is added to the page.
	juce::ToggleButton reuseWindowButton;
	juce::Label reuseWindowNote;
	juce::Label reuseWindowHint;

	// "Reopen the last song at startup": the standalone has a last session, a plugin does not, so
	// the pair is only added when toybox::standalone::available() is true (see the constructor).
	juce::ToggleButton restoreLastSongButton;
	juce::Label restoreLastSongHint;

	// "Keep running in the system tray": also standalone-only - a plugin has no window whose
	// close button it could intercept. The warning is Linux-only, because only Linux desktops
	// may have no notification area at all to put the icon in.
	juce::ToggleButton closeToTrayButton;
	juce::Label closeToTrayHint;
	juce::Label closeToTrayWarning;

	// "Show paint statistics": a diagnostic rather than a preference, and it lives here so the
	// next time the GPU reading looks wrong the answer is one click away instead of one branch
	// away - see SettingsStore::getPaintStats().
	juce::ToggleButton paintStatsButton;

	// The refresh rate lives on the Keyboard page, not here: it is a property of that view.

	juce::Label fileCaption;	// "Settings file"
	juce::Label pathLabel;		// the path itself, read-only
	juce::TextButton openFolderButton;
	juce::TextButton resetButton;
	juce::Label errorLabel;		// one line, and only while the store has something to report

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GeneralSettingsPage)
};

//==============================================================================

/** A small round "?" that carries its explanation as a tooltip.

	It sits right after the label it belongs to and reads as part of that label, so it draws nothing
	but a hairline circle and the glyph - no button chrome, no focus ring. It is a `Button` rather
	than a `TextButton` precisely because the LookAndFeel's button drawing would be the wrong shape:
	this has to be a circle at every size.
*/
class CircleHelpButton final : public juce::Button
{
public:
	CircleHelpButton()
		: juce::Button ("?")
	{
		setMouseCursor (juce::MouseCursor::PointingHandCursor);
		setWantsKeyboardFocus (false);
	}

	void paintButton (juce::Graphics& g, bool isMouseOver, bool isButtonDown) override;

	/** The circle is 16 px across whatever height the row gives. */
	int getPreferredSize (void) const { return 16; }
};

/**
	The MIDI page: what the plugin sends to the instrument, and what the instrument must be set to.

	Pitch bend is the one part of the MIDI output whose meaning is not in the message itself: the
	14-bit value spans whatever range the receiver uses, and neither the host nor the file says what
	that is. So the range is a preference here - default +/- 12 semitones, the wide range most
	software synths ship with - and the engine both encodes with it and declares it as RPN 0 when
	playback starts, so an instrument that honours RPN follows the page.

	Turning bends off is the escape hatch: every note then keeps the nearest semitone and no bend
	message goes out at all. That is what an instrument that ignores RPN and cannot be matched to a
	range needs, and it is also the honest setting for a MIDI monitor that should show plain notes.
*/
class MidiSettingsPage : public View
{
public:
	MidiSettingsPage (void);

	/** Called after the sample-root switch is stored. The note numbers themselves change with it, so
		the window has to load the song again - the overlay forwards this to its own callback, which
		the editor answers by reloading at the current position. */
	std::function<void()> onSampleRootChanged;

	juce::String getViewId (void) const override { return "settings-midi"; }
	juce::String getViewName (void) const override { return i18n::tr ("settings.midi"); }

	/** Re-reads the two stored values into the controls. */
	void refresh (void) override;

	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void refreshLanguage (void) override;

private:
	juce::ToggleButton bendButton;
	juce::Label bendHint;
	juce::Label rangeCaption;
	juce::Slider rangeSlider;
	juce::Label rangeHint;

	/** The sample-root preference: whether a sampled note carries the root measured out of its
		sample (design doc section 15). Default off.

		Two kinds of text, in two places: the *why* (a paragraph) lives in the tooltip behind the
		circle, while *which chips it is for* stays visible as a line under the toggle. The
		recommendation is what someone glancing at the page needs; the reasoning is what someone who
		hesitates opens. */
	juce::ToggleButton rootButton;

	/** The round "?" right after the toggle's text, carrying `settings.midi.sampleRootHint`. */
	CircleHelpButton rootHelp;

	/** The one visible line: which chips this setting is recommended for. */
	juce::Label rootHint;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidiSettingsPage)
};

//==============================================================================

/**
	The Audio page: the device the standalone is playing through, and the dialog that changes it.

	Only the standalone application has an audio device of its own - a plugin is handed the host's -
	so `toybox::standalone::available()` decides whether this page exists at all
	(Source/Standalone/StandaloneHooks.h). In a VST3 or AAX build the overlay never creates it and
	the sidebar has no Audio row.

	The dialog behind the button is JUCE's own - the item the Options menu of JUCE's title bar
	carried before the window became the system's (StandaloneApp.cpp). The other three items on that
	menu save and load the plugin's state, which this application deliberately leaves empty, so
	they are not here: a button that writes an empty file is worse than no button.
*/
/**
	The NES page: how long a song is taken to be.

	An NSF header carries no length and its driver never ends - it loops until it is stopped - so
	a timeline has to come from somewhere. It comes from here: a number the user can see and change,
	three minutes by default, which is what the seek bar, the duration and the end of the song are
	built on.
*/
class NesSettingsPage : public View
{
public:
	NesSettingsPage (void);

	juce::String getViewId (void) const override { return "settings-nes"; }
	juce::String getViewName (void) const override { return i18n::tr ("settings.nes"); }

	void refresh (void) override;
	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void refreshLanguage (void) override;

private:
	juce::Label caption;
	juce::Slider secondsSlider;
	juce::Label gainCaption;
	juce::Slider gainSlider;
	juce::ToggleButton mixerSwitch;
	WrappedLabel mixerHint;
	juce::Label hint;
};

/**
	What the libvgm backend does with a channel the song never writes to.

	A page rather than a row on General because the switch is about memory, and the memory is only
	saved by a guess: the backend reads the song's note list at load time and gives no emulation to
	a track that never appears in it. A note list is not a write log, so the guess can be wrong -
	and when it was, a track went silent with the mixer and the keyboard page both still showing it.
	This page exists so that a user who meets the same thing can stop it themselves.
*/
class VgmSettingsPage : public View
{
public:
	VgmSettingsPage (void);

	juce::String getViewId (void) const override { return "settings-vgm"; }
	juce::String getViewName (void) const override { return i18n::tr ("settings.vgm"); }

	void refresh (void) override;
	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void refreshLanguage (void) override;

	/** **Called when the switch moves, because nothing takes effect until the song is loaded
		again.** The decision is read while players are created, so the window reloads the current
		song at the position it was at - the same answer the MIDI page's sample-root switch uses. */
	std::function<void()> onSkipSilentTracksChanged;

private:
	juce::ToggleButton skipSwitch;
	WrappedLabel skipHint;
};

/**
	What the export leaves behind.

	One group so far: the cache of wavetables dragged out of the keyboard page. Off by default and
	the default is the point - deleting a file somebody made is worse than keeping a few megabytes,
	and a wavetable dragged out but not yet imported is exactly what a cleaner eats first.

	Its own page rather than another row on General: this is about exporting, and the next export
	preference that arrives should land here instead of making General longer.
*/
class ExportSettingsPage : public View
{
public:
	ExportSettingsPage (void);

	juce::String getViewId (void) const override { return "settings-export"; }
	juce::String getViewName (void) const override { return i18n::tr ("settings.export"); }

	void refresh (void) override;
	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void refreshLanguage (void) override;

private:
	juce::ToggleButton cleanupSwitch;
	juce::Label retentionCaption;
	juce::Slider retentionSlider;
	juce::Label hint;

	/** The per-sample length limit, applied by the writer to every chip's samples. */
	juce::Label sampleCaption;
	juce::Slider sampleSlider;
	juce::Label sampleHint;

	/** **Where the exported wavs are timed.** The host's rate keeps an 8-bit DAC's staircase; the
		chip's own rate keeps the truth and lets the DAW resample it. See `sampleRateHost`. */
	juce::Label rateCaption;
	juce::ComboBox rateBox;
	juce::Label rateHint;

	/** Puts the box on whatever the store says, without notifying back into the store. */
	void selectExportRateItem (void);
};

/**
	What the keyboard draws.

	The octave count follows the window width and is not a setting - a keyboard that does not fit
	is not a preference. What is a preference is the arrow: some players read it as information
	("that note was higher than the keys"), others as clutter next to a keyboard they are not
	reading that closely.
*/
class KeyboardSettingsPage : public View
{
public:
	KeyboardSettingsPage (void);

	juce::String getViewId (void) const override { return "settings-keyboard"; }
	juce::String getViewName (void) const override { return i18n::tr ("settings.keyboard"); }

	void refresh (void) override;
	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void refreshLanguage (void) override;

private:
	// The rows in on-screen order; resized() and refreshLanguage() read this one table.
	std::vector<SettingsRow> rows;

	juce::Label caption;
	juce::Label startCaption;
	juce::ComboBox startNote;
	juce::ToggleButton rangeHints;
	juce::Label holdCaption;
	juce::Slider holdSlider;
	juce::Label middleCaption;
	juce::ComboBox middleC;
	juce::Label colorCaption;
	juce::ComboBox colorBox;
	juce::Label refreshCaption;
	juce::Slider refreshSlider;
	juce::Label hint;
};

/** **The Mixer page** (design doc `2027-01-02-mixer-meters-and-colours.md` §7): the track
	strips' channel colour mode and the level meter's peak-hold line - hold time and fall
	speed. The default colour mode is the shared one (`track`); the peak-hold lines default to
	1000 ms / 24 dB/s. All three are application-level preferences, like the other views'.
*/
class MixerSettingsPage : public View
{
public:
	MixerSettingsPage (void);

	juce::String getViewId (void) const override { return "settings-mixer"; }
	juce::String getViewName (void) const override { return i18n::tr ("settings.mixer"); }

	void refresh (void) override;
	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void refreshLanguage (void) override;

private:
	// The rows in on-screen order; resized() and refreshLanguage() read this one table.
	std::vector<SettingsRow> rows;

	juce::Label colorCaption;
	juce::ComboBox colorBox;
	juce::Label peakHoldCaption;
	juce::Slider peakHoldSlider;
	juce::Label peakFallCaption;
	juce::Slider peakFallSlider;
	WrappedLabel hint;
};

/** **What the oscilloscope draws and how often it redraws** (design doc §4.10).

	Every control here is a display preference of the oscilloscope page; none touches the audio
	path or the mixer. "Remove DC offset" is the display's per-window mean removal, not the mixer
	card's audio DC blocker, and "Normalise amplitude" only scales the drawing. It also owns the
	two per-notch wheel-step percentages and what muted/solo-excluded tiles draw. The mixer switch
	and the audio DC blocker deliberately stay on the mixer card (D12).
*/
class OscilloscopeSettingsPage : public View
{
public:
	OscilloscopeSettingsPage (void);

	juce::String getViewId (void) const override { return "settings-oscilloscope"; }
	juce::String getViewName (void) const override { return i18n::tr ("settings.oscilloscope"); }

	void refresh (void) override;
	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void refreshLanguage (void) override;

private:
	std::vector<SettingsRow> rows;

	juce::Label columnsCaption;
	juce::ComboBox columnsBox;
	juce::Label windowCaption;
	juce::Slider windowSlider;
	juce::Label windowWheelCaption;
	juce::Slider windowWheelSlider;
	juce::Label triggerCaption;
	juce::ComboBox triggerBox;
	juce::Label colorCaption;
	juce::ComboBox colorBox;
	juce::Label refreshCaption;
	juce::Slider refreshSlider;
	juce::ToggleButton removeDcButton;
	juce::Label removeDcHint;
	juce::ToggleButton normaliseButton;
	juce::Label normaliseHint;
	juce::Label amplitudeWheelCaption;
	juce::Slider amplitudeWheelSlider;
	juce::Label maxAmplitudeZoomCaption;
	juce::Slider maxAmplitudeZoomSlider;
	juce::Label mutedDisplayCaption;
	juce::ComboBox mutedDisplayBox;
	juce::Label mutedDisplayHint;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OscilloscopeSettingsPage)
};

/** **How an FM note is rendered for the waveform window and for an export.**

	Two lengths, because they answer different questions: the sustain is how long the sound is held
	before the key comes up - the chip's "S" is a level it decays through, so there is no duration to
	read - and the release is how much tail to keep, where the register does say something but its
	range reaches four minutes at RR = 1.

	No controls here for the pinned export pitch: that belongs in the export dialog, where the person
	choosing it is already deciding what the file should be.
*/
class FmSettingsPage : public View
{
public:
	FmSettingsPage (void);

	juce::String getViewId (void) const override { return "settings-fm"; }
	juce::String getViewName (void) const override { return i18n::tr ("settings.fm"); }

	void refresh (void) override;
	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void refreshLanguage (void) override;

private:
	juce::Label sustainCaption;
	juce::Slider sustainSlider;
	juce::Label releaseCaption;
	juce::Slider releaseSlider;
	juce::Label noteCaption;
	juce::Slider noteSlider;
	juce::ToggleButton normaliseButton;

	/** Whether an export follows each row's own pitch. Off uses `noteSlider`'s, which is what the
		panel always draws at. */
	juce::ToggleButton exportPitchButton;
};

class AudioSettingsPage : public View,
						  private juce::Timer
{
public:
	AudioSettingsPage (void);

	juce::String getViewId (void) const override { return "settings-audio"; }
	juce::String getViewName (void) const override { return i18n::tr ("settings.audio"); }

	/** Re-reads the device line. */
	void refresh (void) override;

	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void refreshLanguage (void) override;

private:
	void timerCallback (void) override;

	juce::Label deviceLabel;	// one line: the device, its rate, buffer and output count
	juce::TextButton settingsButton;

	juce::Label hintLabel;

	juce::String shownLine;		// what deviceLabel already says, so most ticks do nothing

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioSettingsPage)
};

//==============================================================================

/**
	The built-in languages and every user file in the settings directory's `i18n` folder.

	The list is rebuilt on open and after Rescan. Each file is its own entry even when its `id:`
	matches a built-in language - that is what lets `简体中文 (built-in)` and two different user
	files called `简体中文 (A)` / `简体中文 (B)` appear side by side. Selecting an entry writes the
	pack id and its language tag; the settings store then tells every open editor to re-read its
	text. Missing keys are reported here but do not block selection: the manager falls back to the
	built-in pack for the same language, then English.
*/
class LanguageSettingsPage : public View
{
public:
	LanguageSettingsPage (void);

	juce::String getViewId (void) const override { return "settings-language"; }
	juce::String getViewName (void) const override { return i18n::tr ("settings.language"); }

	void refresh (void) override;
	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void refreshLanguage (void) override;

private:
	void rebuildList (void);
	void rescan (void);
	void openFolder (void);

	juce::ComboBox languageBox;
	juce::Label sourceLabel;
	juce::Label detailLabel;
	juce::Label warningsLabel;
	juce::TextButton openFolderButton;
	juce::TextButton rescanButton;

	std::vector<i18n::LanguageInfo> shownLanguages;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LanguageSettingsPage)
};

//==============================================================================

/**
	The settings window.

	Drawn inside the window rather than in one of its own, like the About box - ui/AboutOverlay.h
	has the story of what a second window cost this application. Same shape, same reasons: a scrim
	over everything, a centred panel, a click outside it or escape dismisses it, and no editor
	class of its own.

	The sidebar is a TreeView with the root hidden: the pages are its children, so a new settings
	page is a page class, one `addSubItem`, one `pages.addView` and one entry in PageIndex - the
	index the item carries and the order the stack holds have to agree, and the constructor asserts
	that they do (section 6). The pages are the window's own page container
	(ui/ViewStack.h) - the same object the play/mixer/visualiser pages use, so a page here is
	written exactly like a page there.

	Audio is the one page that is not always there: it needs an audio device of its own, which only
	the standalone application has (AudioSettingsPage above).
*/
class SettingsOverlay : public juce::Component
{
public:
	SettingsOverlay (void);
	~SettingsOverlay (void) override = default;

	/** Called when the panel is dismissed - the window hides the overlay. */
	std::function<void()> onClose;

	/** Called when the MIDI page's sample-root switch changes, because that setting changes the note
		numbers and only a reload can apply it. The window reloads the current song at the position
		it was at, so the switch takes effect without asking the user to reopen anything. */
	std::function<void()> onSampleRootChanged;

	/** Called when the VGM page's skip switch changes. Same reason as the line above: the answer is
		applied while players are created, so only a reload can change it. */
	std::function<void()> onSkipSilentTracksChanged;

	/** **Brings up the page registered under `pageId`** ("vgm", "nes", …), and says whether one
		matched. The rows in the sidebar are `TreeViewItem`s rather than Components, so a test script
		has no component id to click; this is the seam that lets a screenshot be taken of any page.

		Returns false when no page carries that id - which is also how a script notices that a page
		was renamed or dropped. */
	bool showPage (const juce::String& pageId);

	/** Brings every page in step with the store and marks the page that is up in the sidebar. The
		window calls this every time the overlay comes up, because the stored values can have been
		changed by the Theme menu while this was hidden. */
	void refreshFromStore (void);

	/** Rebuilds the sidebar's labels and asks every page to re-apply its text. Called by the
		editor after the language store broadcasts. */
	void refreshLanguage (void);

	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void lookAndFeelChanged (void) override;
	void mouseDown (const juce::MouseEvent& event) override;
	bool keyPressed (const juce::KeyPress& key) override;

private:
	// One place decides where each part of the panel is, because two callers need to agree about
	// it: resized() puts a control there, paint() draws the surface it sits on.
	juce::Rectangle<int> panelBounds (void) const;

	/** The panel without the title strip - what the sidebar, the pages and the footer divide up. */
	juce::Rectangle<int> bodyBounds (void) const;

	/** The sidebar, inset by nothing: the tree is put inside it with a small margin. */
	juce::Rectangle<int> sidebarBounds (void) const;

	/** The pages, to the right of the sidebar. */
	juce::Rectangle<int> pageAreaBounds (void) const;

	/** The strip along the bottom that holds the Close button. */
	juce::Rectangle<int> footerBounds (void) const;

	void dismiss (void);

	/** The sidebar's items. The root is a heading, not a page, so it cannot be selected; the
		sub-items are the pages (two, or three when the Audio page exists) and own nothing - see
		ui/AboutOverlay.h for the same reasoning about a Component subclass that is deliberately
		tiny. */
	std::unique_ptr<juce::TreeViewItem> rootItem;

	juce::TreeView tree;	// after the items: the tree has to go first (it does not own them)

	ViewStack pages;

	juce::TextButton closeButton;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SettingsOverlay)
};

} // namespace toybox::ui
