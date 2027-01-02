#include "PluginEditor.h"

#include "Standalone/StandaloneHooks.h"
#include "i18n/LanguageManager.h"
#include "settings/SettingsStore.h"
#include "ui/Format.h"
#include "ui/SoftShadow.h"
#include "ui/Theme.h"

#include <atomic>

using namespace toybox;
using namespace toybox::ui;

#include "playback/BackendRegistry.h"

namespace
{
	// The UI repaints on demand, so the refresh rate is exactly what the GPU pays for: on
	// Windows every repaint makes the desktop compositor touch the window area again. 15 Hz
	// while a song plays (meters and the seek bar move) is smooth enough, and when nothing
	// moves the timer only refreshes state at a low rate - there is nothing to repaint then.
	constexpr int kPlayingRefreshHz = 15;
	constexpr int kIdleRefreshHz = 10;

	// --- paint accounting ------------------------------------------------------------------

	/** How often the diagnostic in the status line refreshes itself. */
	constexpr double kPaintReportSeconds = 5.0;

	// What the stored mode means as a palette. "Follow system" is asked at the moment it is needed,
	// so it keeps meaning "whichever the desktop is on now" (ui/Theme.h) - and the mapping lives
	// here rather than in Theme because the stored mode is a settings type, which the theme must
	// not have to know about.
	theme::Id paletteFor (toybox::settings::SettingsStore::ThemeMode mode)
	{
		switch (mode)
		{
		case toybox::settings::SettingsStore::ThemeMode::light:
			return theme::Id::light;
		case toybox::settings::SettingsStore::ThemeMode::dark:
			return theme::Id::dark;
		case toybox::settings::SettingsStore::ThemeMode::followSystem:
			break;
		}

		return theme::systemTheme();
	}
}

ToyboxAudioProcessorEditor::ToyboxAudioProcessorEditor (ToyboxAudioProcessor& p)
	: AudioProcessorEditor (&p),
	  processor (p),
	  engine (p.getEngine())
{
	// Before anything below: a control that colours itself while it is being constructed (a label,
	// a button, a whole page) reads theme:: there and then, so the stored palette has to be in
	// force first or that control would keep the light one for its lifetime.
	i18n::LanguageManager::getInstance().initialise();
	applyPalette();

	setLookAndFeel (&lookAndFeel);

	// TooltipWindow makes itself opaque, but a tooltip only paints a rounded card. The square
	// corner pixels were therefore left black: always in the plugin and sometimes in standalone.
	// The custom tooltip LookAndFeel needs those pixels transparent for the soft shadow. Its
	// transparent margin must also ignore the mouse, or a tooltip opened below the cursor would
	// cover the control that asked for it.
	tooltipWindow.setOpaque (false);
	tooltipWindow.setInterceptsMouseClicks (false, false);

	// --- the application menu ---
	// Close and Exit belong to the standalone build only: inside a host this window is not the
	// application, and quitting would take the DAW down with it (see ui/MainMenu.h).
	menu.standalone = (processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone);

	// The window's commands own both halves of an accelerator: the key and what it runs
	// (ui/EditorCommands.h). The menu asks this table for the key it draws and renders it with
	// describe(); keyPressed() asks the same table which command claims the key - so an
	// accelerator cannot be shown but dead, or work but be shown wrong (review M-3/M-4).
	commands.add ("file.open", juce::KeyPress ('o', juce::ModifierKeys::commandModifier, 0),
				  [this] { openFileChooser(); });
	commands.add ("options.settings", juce::KeyPress (',', juce::ModifierKeys::commandModifier, 0),
				  [this] { showSettings(); });
	menu.commands = &commands;

	// The menu entries route through the same table rather than carrying a second body: one
	// command, one action, however it is reached.
	menu.onOpenSong = [this] { commands.perform ("file.open"); };
	menu.onExportSamples = [this] { exportSamples (); };
	menu.onCloseSong = [this] { closeSong(); };
	menu.onQuit = [] { juce::JUCEApplicationBase::quit(); };
	menu.onAbout = [this] { showAbout(); };
	menu.onSettings = [this] { commands.perform ("options.settings"); };

	// The menu's colours are the LookAndFeel's own (PopupMenu ids, see ToyboxLookAndFeel::refresh()):
	// its paint routines look them up there, so there is nothing to set here.
	addAndMakeVisible (menuBar);

	// IDs for the harness: it addresses controls by name instead of guessing at bounds
	// (docs/desgin/testing-architecture.md §3.1).
	menuBar.setComponentID ("editor.menubar");

	// **The top row is gone.** An open button and a status line shared it; the button was the
	// largest thing on screen and the menu already carries File > Open (Ctrl+O), which is the way a
	// DAW user reaches for anyway. Files also arrive by being dropped on the window, and the empty
	// state says so. The status line moved onto the transport card, beside the controls it
	// describes. What that buys is the whole row - 36 px plus the 10 px gap under it - given to the
	// cards, which is the part of the window a user actually reads.

	// --- the pages ---
	// The window owns no cards any more: ui/PlayView.h is the playback page and
	// ui/VisualiserView.h the visualisation one, and everything below the top row belongs to
	// whichever of them is on screen. The View menu is built from the stack, so a new page shows
	// up there without a line of menu code.
	auto* playPage = new PlayView (engine, processor.wrapperType != juce::AudioProcessor::wrapperType_Standalone);
	playView = playPage;

	// A song switch that could not be built lands on the status line a failed load already uses.
	playPage->onEngineError = [this] (const juce::String& message)
	{
		loadInFlight = false;
		loadingName.clear();
		lastError = message;
		updateStatusLine();
	};

	playPage->onExportReport = [this] (const toybox::ui::ExportReport& report)
	{
		showExportReport (report);
	};

	playPage->onSampleDragFailed = [this] { showDragFailure (); };

	// The oscilloscope card's gear button opens Settings on the oscilloscope page. Forwarded as a
	// callback because the card does not know the settings overlay.
	playPage->onOpenScopeSettings = [this] { showSettingsPage ("oscilloscope"); };

	playPage->onExportOptions = [this]
	{
		const auto& store = settings::SettingsStore::getInstance ();

		ExportOptions options;
		options.looped = store.getExportLooped ();
		options.seconds = store.getExportSeconds ();
		options.bits = store.getExportBits ();

		exportOptionsOverlay.setOptions (options);
		exportOptionsOverlay.setBounds (getLocalBounds ());
		exportOptionsOverlay.setVisible (true);
		exportOptionsOverlay.toFront (false);
		exportOptionsOverlay.grabKeyboardFocus ();
	};

	exportOptionsOverlay.onConfirm = [this] (const toybox::ui::ExportOptions& options)
	{
		// Remembered so the next export is one click: the mode rarely changes between songs, and
		// the length almost never does.
		auto& store = settings::SettingsStore::getInstance ();
		store.setExportLooped (options.looped);
		store.setExportSeconds (options.seconds);
		store.setExportBits (options.bits);

		exportOptionsOverlay.setVisible (false);

		if (playView != nullptr)
		{
			playView->beginExport (options);
		}
	};
	viewStack.addView (playPage);

	// Whatever the user was looking at last time; the design's default is the mixer.
	playPage->setContentView (contentViewAt (settings::SettingsStore::getInstance ().getContentViewIndex ()));
	addAndMakeVisible (viewStack);

	rebuildViewMenu ();

	// The pages are told what the engine holds right now: an editor can be created while a song is
	// already loaded (a host reopening its window), and the chip card belongs to that song.
	viewStack.songChanged();
	songLoadedAtLastRefresh = engine.isLoaded();

	// full-size overlay, hidden until a file is dragged over the editor
	addChildComponent (dropHint);

	// Help > About, drawn inside the window on purpose - ui/AboutOverlay.h has the story of what
	// a dialog of its own did to this application
	addChildComponent (aboutOverlay);
	aboutOverlay.onClose = [this] { aboutOverlay.setVisible (false); };

	// What an export did. A child of the window rather than of the keyboard card, so the
	// whole interface dims behind it - the same as Settings, and for the same reason: a
	// message that darkens one card reads as part of that card and leaves everything else
	// looking live while it is blocked.
	addChildComponent (exportOverlay);
	exportOverlay.onClose = [this] { exportOverlay.setVisible (false); };

	addChildComponent (exportOptionsOverlay);
	exportOptionsOverlay.onCancel = [this] { exportOptionsOverlay.setVisible (false); };

	// A wavetable drag that could not write its file. A child of the window for the same reason
	// the two above are: one card dimming would read as part of that card.
	addChildComponent (messageOverlay);
	messageOverlay.onDismiss = [this] { messageOverlay.setVisible (false); };

	// Options > Settings, the same shape as the About box and for the same reason. The two are
	// never up together (showSettings/showAbout hide the other one), so the order they are added
	// in only decides which one an editor with both visible - which cannot happen - would be under.
	addChildComponent (settingsOverlay);
	settingsOverlay.onClose = [this] { settingsOverlay.setVisible (false); };
	// The sample-root switch changes the note numbers, so it needs the song loaded again; doing that
	// here keeps the settings page free of any knowledge of the engine.
	settingsOverlay.onSampleRootChanged = [this] { reloadCurrentSong(); };
	// Same reload, different setting: whether a silent track gets an emulation is decided while
	// players are created, so the song that is open has to be built again for the switch to reach
	// it. The reload keeps the position, so the switch costs nothing but a moment.
	settingsOverlay.onSkipSilentTracksChanged = [this] { reloadCurrentSong(); };

	updateStatusLine();

	setResizable (true, true);
	// only a minimum size: the layout stretches, so the window can be resized freely and even
	// be maximised - the mixer card takes whatever the middle has to offer
	setResizeLimits (660, 520, 32768, 32768);
	setSize (820, 650);		// room for the cards down to the mixer without scrolling the window

	// The standalone window only offers minimise/close; add the maximise button so it can fill
	// the screen. Hosts manage their own windows, so this happens for the standalone wrapper
	// only (the editor copes with any size either way).
	if (processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
	{
		if (auto* window = dynamic_cast<juce::DocumentWindow*> (getTopLevelComponent()))
		{
			window->setTitleBarButtonsRequired (juce::DocumentWindow::minimiseButton
												| juce::DocumentWindow::maximiseButton
												| juce::DocumentWindow::closeButton, false);
		}
	}

	// Launched with a song - Explorer's "Open with", a command line, a desktop shortcut? Load it
	// and start playing: that is the point of handing a file to this build (and, with the
	// registration script that ships in dist/, of associating the formats with it).
	startupSong = processor.getStartupFile();
	openStartupSong();

	refreshHz = kIdleRefreshHz;
	startTimerHz (refreshHz);

	// How a theme change reaches this window, whoever made it: whichever control changes the
	// stored value, the store broadcasts, and changeListenerCallback() puts the palette into force
	// again. Nothing else can reach into this editor.
	toybox::settings::SettingsStore::getInstance().addChangeListener (this);

	// "Follow system" must also react when the desktop switches light/dark while the app runs,
	// not only when a stored setting changes. darkModeSettingChanged() re-applies the palette, and
	// the title bar follows through the paletteApplied hook in applyPalette().
	juce::Desktop::getInstance().addDarkModeSettingListener (this);
}

ToyboxAudioProcessorEditor::~ToyboxAudioProcessorEditor()
{
	juce::Desktop::getInstance().removeDarkModeSettingListener (this);

	// the store outlives the editor (it is a singleton), so the listener has to go
	toybox::settings::SettingsStore::getInstance().removeChangeListener (this);

	stopTimer();
	setLookAndFeel (nullptr);
}

//==============================================================================
// theme

void ToyboxAudioProcessorEditor::applyPalette (void)
{
	theme::setTheme (paletteFor (toybox::settings::SettingsStore::getInstance().getThemeMode()));
	lookAndFeel.refresh();

	// The standalone window is not a child of this editor, so its native title bar could not
	// otherwise learn that the palette changed. Every theme path ends here: the constructor, a
	// stored theme change, and the desktop switching light/dark while following the system.
	// Plugins leave the hook empty - the host owns their window.
	if (auto& table = toybox::standalone::hooks(); table.paletteApplied != nullptr)
	{
		table.paletteApplied();
	}
}

void ToyboxAudioProcessorEditor::darkModeSettingChanged (void)
{
	if (toybox::settings::SettingsStore::getInstance().getThemeMode()
		!= toybox::settings::SettingsStore::ThemeMode::followSystem)
	{
		return;
	}

	if (theme::systemTheme() == theme::current())
	{
		return;
	}

	// The palette part of a stored theme change. Language and menu contents did not change, so
	// the rest of changeListenerCallback() would only repeat work; the status line owns a colour
	// set through setColour(), so it is refreshed explicitly alongside the tree walk.
	applyPalette();
	sendLookAndFeelChange();
	updateStatusLine();
	repaint();
}

void ToyboxAudioProcessorEditor::rebuildViewMenu (void)
{
	// **The View menu lists what the content area can show**, not the window's pages: there is one page,
	// and switching replaces the rectangle above the transport. Built from the registry, in its order -
	// the labels a user reads, the ids a script invokes and the index a shortcut uses all come from one
	// table.
	menu.viewNames.clear ();
	menu.viewIds.clear ();

	for (const auto& info : contentViews ())
	{
		menu.viewNames.add (i18n::tr (info.labelKey));
		menu.viewIds.add (info.id);
	}

	// The tick asks the page what it is showing each time the menu is built, so it follows any switch -
	// this menu, Ctrl+1..3, or a change made from code.
	menu.getCurrentView = [this]
	{
		return playView != nullptr ? contentViewIndex (playView->getContentView ()) : 0;
	};

	menu.onSelectView = [this] (int index)
	{
		if (playView != nullptr)
		{
			playView->setContentView (contentViewAt (index));
			settings::SettingsStore::getInstance ().setContentViewIndex (index);
		}
	};

	menu.menuItemsChanged ();
}

void ToyboxAudioProcessorEditor::changeListenerCallback (juce::ChangeBroadcaster* source)
{
	if (source != &toybox::settings::SettingsStore::getInstance())
	{
		return;
	}

	applyPalette();

	// The same broadcast carries a language change: re-read the stored selection (a no-op when
	// the theme was what changed) and let every control that owns text re-apply it.
	i18n::LanguageManager::getInstance().applyStoredSelection();

	// no open button to re-letter: its label was "editor.open", and the File menu's own entry is
	// translated where it is built

	// **The same build the constructor runs.** This used to assign `viewStack.getViewNames()`, which
	// names the window's *pages* (one, "Play") rather than the content views the menu lists - so a
	// language switch left the menu with a single entry until the window was reopened.
	rebuildViewMenu();

	viewStack.refreshLanguage();
	dropHint.refreshLanguage();
	aboutOverlay.refreshLanguage();
	exportOverlay.refreshLanguage();
	exportOptionsOverlay.refreshLanguage();
	settingsOverlay.refreshLanguage();

	// Both halves are needed and neither implies the other: the broadcast re-reads every colour
	// that was set through setColour() - JUCE walks the whole component tree for us, and every
	// control that colours itself does it in its own lookAndFeelChanged() - while the repaint
	// covers what is looked up while painting. The status line is re-lettered by the next timer
	// tick as well, which puts its error/secondary colour back.
	sendLookAndFeelChange();
	updateStatusLine();
	repaint();
}

void ToyboxAudioProcessorEditor::lookAndFeelChanged (void)
{
	// Everything this window colours itself, and nothing else: setColour() stores a copy, so it
	// has to be applied again whenever the palette changes. This is the hook JUCE calls for it,
	// both when the LookAndFeel is set (the constructor does that) and when it is broadcast.
	// Nothing of the window's own takes its colour here any more: the open button is gone and the
	// status line is the transport card's, which colours itself. Kept as the seam where a future
	// window-level control would go, and because the palette broadcast has to keep landing somewhere.
}

//==============================================================================
// painting / layout

juce::String ToyboxAudioProcessorEditor::takePaintReport (bool enabled)
{
	// The switch is the caller's: when it is off paint() does not increment the counters at all,
	// so there is nothing to report and nothing to reset.
	if (! enabled)
	{
		return {};
	}

	const double now = juce::Time::getMillisecondCounterHiRes ();

	if (now - lastPaintReportMs.load (std::memory_order_relaxed) < kPaintReportSeconds * 1000.0)
	{
		return {};
	}

	lastPaintReportMs.store (now, std::memory_order_relaxed);

	const auto count = editorPaints.exchange (0);
	const auto pixels = paintedPixels.exchange (0);

	auto line = juce::String (count) + " paints / " + juce::String (kPaintReportSeconds, 0) + " s";

	if (count > 0)
	{
		// In megapixels, to one decimal: small enough to read in a status line.
		const double averageMegapixels = ((double) pixels / (double) count) / 1000000.0;
		line << ", avg " << juce::String (averageMegapixels, 1) << " Mpx";
	}

	juce::Logger::writeToLog ("VGMToybox paint stats: " + line);

	return line;
}

void ToyboxAudioProcessorEditor::paint (juce::Graphics& g)
{
	if (paintStats)
	{
		editorPaints.fetch_add (1, std::memory_order_relaxed);

		const auto clip = g.getClipBounds ();
		paintedPixels.fetch_add ((long long) juce::jmax (0, clip.getWidth ())
									 * (long long) juce::jmax (0, clip.getHeight ()),
								 std::memory_order_relaxed);
	}

	// A faint vertical gradient gives the window some depth - rendered once into an image rather
	// than interpolated across the dirty area on every refresh. See the note on `backdrop` in the
	// header for why that difference shows up at 4K and not at 1500 by 900.
	const auto top = theme::windowTop();
	const auto bottom = theme::windowBottom();

	// Both ends of the gradient are in the key, because the image holds both. Keying on the top
	// alone would be right as long as every palette change moves both - which is true today and is
	// a property of the palettes, not of this code.
	if (! backdrop.isValid ()
		|| backdropWidth != getWidth ()
		|| backdropHeight != getHeight ()
		|| backdropTop != top.getARGB ()
		|| backdropBottom != bottom.getARGB ())
	{
		backdrop = juce::Image (juce::Image::ARGB, juce::jmax (1, getWidth ()),
								juce::jmax (1, getHeight ()), true);

		{
			juce::Graphics target (backdrop);
			target.setGradientFill (juce::ColourGradient (top, 0.0f, 0.0f,
														  bottom, 0.0f,
														  (float) getHeight (), false));
			target.fillRect (target.getClipBounds ());
		}

		backdropWidth = getWidth ();
		backdropHeight = getHeight ();
		backdropTop = top.getARGB ();
		backdropBottom = bottom.getARGB ();
	}

	// drawImageAt, not drawImage: no resampling, one to one, and the clip still applies so only
	// the dirty area is composited.
	g.drawImageAt (backdrop, 0, 0);

	// The page's card shadows are painted here, not by the page: a shadow reaches outside the card
	// it belongs to, and a page's bounds end where its cards do - painted there, every shadow was
	// cut off along the cards' edges, a straight line that showed most at the bottom corners. The
	// page still says where its shadows go (View::paintCardShadows); the window has the room.
	if (auto* page = viewStack.getCurrentView())
	{
		juce::Graphics::ScopedSaveState save (g);
		g.addTransform (juce::AffineTransform::translation ((float) (viewStack.getX() + page->getX()),
															(float) (viewStack.getY() + page->getY())));

		page->paintCardShadows (g);
	}

	// Nothing of the window's own is painted below the menu bar any more: every card shadows itself
	// through the page it belongs to.
}

void ToyboxAudioProcessorEditor::resized (void)
{
	auto area = getLocalBounds();
	menuBar.setBounds (area.removeFromTop (theme::menuBarHeight));
	area = area.reduced (theme::margin);

	// The cards start directly under the menu bar: there is no top row any more (see the
	// constructor), so the page gets everything below the margin.
	viewStack.setBounds (area);

	dropHint.setBounds (getLocalBounds());

	if (aboutOverlay.isVisible())
	{
		aboutOverlay.setBounds (getLocalBounds());
	}

	if (exportOverlay.isVisible())
	{
		exportOverlay.setBounds (getLocalBounds());
	}

	if (messageOverlay.isVisible())
	{
		messageOverlay.setBounds (getLocalBounds());
	}

	if (exportOptionsOverlay.isVisible())
	{
		exportOptionsOverlay.setBounds (getLocalBounds());
	}

	if (settingsOverlay.isVisible())
	{
		settingsOverlay.setBounds (getLocalBounds());
	}

	// The card shadows are painted by paint(), outside the card bounds - a relayout has
	// to clear the ring around a card that moved, appeared or changed size.
	repaint();
}

//==============================================================================
// keyboard / drag & drop

bool ToyboxAudioProcessorEditor::keyPressed (const juce::KeyPress& key)
{
	// escape dismisses whichever overlay is up, like any other dialog - the settings window first,
	// since it is the one that can be over the About box and not the other way round. It comes
	// before the commands: a key pressed over an overlay belongs to the overlay.
	if (key == juce::KeyPress::escapeKey)
	{
		if (settingsOverlay.isVisible())
		{
			settingsOverlay.setVisible (false);
			return true;
		}

		if (aboutOverlay.isVisible())
		{
			aboutOverlay.setVisible (false);
			return true;
		}
	}

	// The commands own the accelerators the menus show (ui/EditorCommands.h): the menu renders
	// the key from this table, so what is shown and what is matched here cannot drift apart.
	if (commands.handleKey (key))
	{
		return true;
	}

	// Ctrl+1..3 picks a content view, in the order the View menu lists them. The key comes from
	// pageKey(), the same call the menu describes it with - and it has to do what the menu does,
	// or the accelerator works and the item it stands for does not.
	if (const int wanted = ui::EditorCommands::pageForKey (key); wanted >= 0)
	{
		if (playView != nullptr && wanted < contentViewCount ()
			&& contentViewAt (wanted) != playView->getContentView ())
		{
			playView->setContentView (contentViewAt (wanted));
			settings::SettingsStore::getInstance ().setContentViewIndex (wanted);
			return true;
		}

		return false;
	}

	// The transport keys belong to the playback page and any keys of its own to another page: a key
	// reaches the window only when the focused control did not want it, so this forwards instead
	// of duplicating what a page already knows how to do.
	return viewStack.handleKey (key);
}

bool ToyboxAudioProcessorEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
	for (const auto& path : files)
	{
		if (playback::BackendRegistry::getInstance().isSupportedFile (juce::File (path)))
		{
			return true;
		}
	}
	return false;
}

void ToyboxAudioProcessorEditor::fileDragEnter (const juce::StringArray&, int, int)
{
	dropHint.setVisible (true);
	dropHint.toFront (false);
}

void ToyboxAudioProcessorEditor::fileDragExit (const juce::StringArray&)
{
	dropHint.setVisible (false);
}

void ToyboxAudioProcessorEditor::filesDropped (const juce::StringArray& files, int, int)
{
	dropHint.setVisible (false);

	for (const auto& path : files)
	{
		if (playback::BackendRegistry::getInstance().isSupportedFile (juce::File (path)))
		{
			loadFile (juce::File (path));
			break;
		}
	}
}

//==============================================================================
// file loading

void ToyboxAudioProcessorEditor::openFileChooser (void)
{
	const juce::File startDir = engine.getFile().existsAsFile() ? engine.getFile().getParentDirectory()
																: juce::File::getSpecialLocation (juce::File::userMusicDirectory);
	// the caption and the filter come from the registry: adding a backend adds it to the dialog
	const auto& registry = playback::BackendRegistry::getInstance();
	fileChooser = std::make_unique<juce::FileChooser> (formatOpenPrompt(),
													   startDir,
													   registry.getFileWildcard());
	fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
							  [this] (const juce::FileChooser& chooser)
							  {
								  const juce::File result = chooser.getResult();
								  if (result.existsAsFile())
								  {
									  loadFile (result);
								  }
							  });
}

void ToyboxAudioProcessorEditor::showExportReport (const toybox::ui::ExportReport& report)
{
	// Only one overlay at a time: an export report while Settings is up would sit behind it.
	settingsOverlay.setVisible (false);
	aboutOverlay.setVisible (false);

	exportOverlay.setReport (report);
	exportOverlay.setBounds (getLocalBounds ());
	exportOverlay.setVisible (true);
	exportOverlay.toFront (false);
	exportOverlay.grabKeyboardFocus ();		// so escape works without clicking first
}

void ToyboxAudioProcessorEditor::showDragFailure (void)
{
	// Same rule as the export report: one overlay at a time, or this would sit behind Settings.
	settingsOverlay.setVisible (false);
	aboutOverlay.setVisible (false);
	exportOverlay.setVisible (false);

	messageOverlay.setMessage ({ toybox::i18n::tr ("visualiser.dragFailed.title"),
									toybox::i18n::tr ("visualiser.dragFailed.body"),
									juce::String () });
	messageOverlay.setBounds (getLocalBounds ());
	messageOverlay.setVisible (true);
	messageOverlay.toFront (false);
	messageOverlay.grabKeyboardFocus ();
}

juce::File ToyboxAudioProcessorEditor::exportFolder (const juce::File& chosen)
{
	// **The song's title, not the archive's name with an extension.** "01 Title.vgz" exports into
	// "01 Title/", which is what a person filing the result expects to see; the file name is the
	// title for every archive in this collection, and a loader that has no title falls back to
	// "song" rather than to the chosen folder itself.
	const auto title = processor.getEngine ().getFile ().getFileNameWithoutExtension ();
	const auto name = title.isNotEmpty () ? title : juce::String ("song");

	return chosen.getChildFile (juce::File::createLegalFileName (name));
}

void ToyboxAudioProcessorEditor::exportSamples (void)
{
	// Taken here rather than inside the chooser's callback: the audio thread is still starting
	// samples, and a later copy would be a different list from the one the count describes.
	//
	// **One menu, two kinds of file, two writers.** The list a song hands over is recordings and
	// wavetable cycles together; each is written the way its destination reads it - a recording at
	// the project's rate (so the steps survive), a cycle as one period with the marker. Two nested
	// menus were tried and dropped: only a handful of chips produce cycles, and a user who wants
	// them is already in this export.
	//
	// **The label still says "PCM samples", and that is a known, deliberate gap.** A chip with no
	// stored table (NES APU, AY, the FM parts) contributes no cycles, so a user who reads the menu
	// as "samples only" and then sees no wavetables for such a song has nothing to be surprised
	// about - but a user who expects wavetables from a wavetable chip will not learn from this
	// dialog that they were written alongside. Renaming the entry to "Samples and Wavetables" and
	// splitting the report into two counts was designed and then dropped on 2026-11-13: the report
	// already names the folder, both kinds land there, and the wording churn would touch every
	// translation for a gain nobody has asked for yet. The decision and the trigger to revisit it
	// are in `docs/memo/2026-11-13-the-export-that-writes-two-kinds.md` - read that before
	// "fixing" the label.
	const auto all = processor.getEngine().currentSamples();
	const auto records = toybox::playback::recordsOnly (all);
	const auto cycles = toybox::playback::cyclesOnly (all);

	toybox::ui::ExportReport found;
	found.samples = true;
	found.channelsSeen = (int) (records.size() + cycles.size());

	if (records.empty() && cycles.empty())
	{
		showExportReport (found);
		return;
	}

	sampleChooser = std::make_unique<juce::FileChooser> (toybox::i18n::tr ("export.samples.title"),
														 juce::File::getSpecialLocation (juce::File::userMusicDirectory),
														 juce::String());

	sampleChooser->launchAsync (juce::FileBrowserComponent::openMode
									| juce::FileBrowserComponent::canSelectDirectories,
								[this, records, cycles] (const juce::FileChooser& chooser)
								{
									const auto folder = chooser.getResult();

									if (folder == juce::File())
									{
										return;
									}

									const auto target = exportFolder (folder);

									toybox::ui::ExportReport done;
									done.samples = true;
									done.channelsSeen = (int) (records.size() + cycles.size());
									done.folder = target;

									if (! target.createDirectory().wasOk())
									{
										done.failed = done.channelsSeen;
										showExportReport (done);
										return;
									}

									// **The rate the project runs at, not the chip's.** A file at the
									// chip's own 8..23 kHz is resampled on import, and that resampling
									// filters away the steps an 8-bit DAC is made of. The setting
									// resolves to the host's rate by default; see `heldAt`.
									done.written = toybox::playback::writeSamples (
										records, target.getFullPathName().toStdString(),
										(double) toybox::settings::SettingsStore::getInstance ()
											.getExportSampleSeconds (),
										&done.truncated,
										toybox::settings::SettingsStore::getInstance ()
											.getExportSampleRateHz (processor.getSampleRate ()));

									// The keyboard page's own rules for the tables: one period, at
									// the depth the chip produced, since these levels already are it.
									if (! cycles.empty())
									{
										const auto tables = toybox::playback::writeCycleSamples (
											cycles, target.getFullPathName().toStdString(),
											toybox::playback::ExportMode::single, 2.0,
											toybox::playback::kNativeBits);

										done.written += tables.written;
										done.skippedSample += tables.skippedSample;
									}

									// Everything that was handed over is either written, skipped
									// with a reason, or failed - the three numbers have to add up
									// to `channelsSeen`, or the report is lying about one of them.
									done.failed = done.channelsSeen - done.written - done.skippedSample;

									showExportReport (done);
								});
}

void ToyboxAudioProcessorEditor::loadFile (const juce::File& file, bool startPlaying)
{
	// The read and the build run on the engine's worker (review M-1): this window keeps drawing,
	// and the song that is playing keeps playing, until the new one is ready to be swapped in.
	// The status line says "Loading <name>" while that happens.
	startupHandled = true;		// this load is the startup one, or a manual one that replaces it
	loadInFlight = true;
	loadingName = file.getFileName();
	lastError.clear();			// a new attempt clears the old failure, or it would hide "Loading"
	updateStatusLine();

	// The callback comes back on the message thread, but the window may be gone by then: a
	// SafePointer stops a closed editor from being touched (the song still loads).
	juce::Component::SafePointer<ToyboxAudioProcessorEditor> safe (this);
	engine.loadFileAsync (file, [safe, file, path = loadingName]
		(bool ok, const juce::String& error)
	{
		if (safe == nullptr)
		{
			return;
		}

		safe->loadInFlight = false;
		safe->loadingName.clear();

		if (ok)
		{
			safe->lastError.clear();
			// a project that did not restore has just been superseded by this song - its message
			// is about a state that is no longer there
			safe->processor.clearStateMessage();
			safe->songLoadedAtLastRefresh = true;

			// A reload for the pitch setting puts the transport back where it was. It is done
			// here, and not before the load, because the new sequence only exists now.
			if (safe->pendingSeekSeconds >= 0.0)
			{
				safe->engine.setPositionSeconds (safe->pendingSeekSeconds);
				safe->pendingSeekSeconds = -1.0;

				if (safe->pendingResume)
				{
					safe->engine.play();
				}
				safe->pendingResume = false;
			}

			// The remembered song is written here, at the moment the load succeeds, and not at
			// shutdown: a crash or a killed process still leaves something to reopen. A plugin
			// session must never overwrite what the standalone would open next.
			if (safe->processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
			{
				toybox::settings::SettingsStore::getInstance().setLastSong (file);
			}
		}
		else
		{
			safe->lastError = path.isNotEmpty() ? (path + ": " + error) : error;
		}

		safe->viewStack.songChanged();	// every page rebuilds whatever it shows about the song
		safe->updateStatusLine();
		safe->resized();				// a page may have changed height (cards can appear)
	}, startPlaying);
}

void ToyboxAudioProcessorEditor::reloadCurrentSong (void)
{
	// **Two settings arrive here, for the same reason: neither can be re-sent to a running song.**
	// The sample-root switch decides whether a sampled note carries its measured root, and that is
	// baked into the note numbers when the sequence is built. The VGM page's skip switch decides
	// which tracks get an emulation, and that is decided while the players are created.
	//
	// **Rebuilt from the image already in memory**, not by reading the file again: the file may have
	// been dropped from a temporary folder, or moved, and turning the switch *off* used to do nothing
	// when it no longer existed - the old, transposed sequence stayed. `selectSongAsync` runs the same
	// build a load does, from the bytes the engine holds, on the worker.
	if (! engine.isLoaded())
	{
		return;
	}

	const double position = engine.getPositionSeconds();
	const bool wasPlaying = engine.isPlaying();
	const int song = engine.getSongIndex();

	juce::Component::SafePointer<ToyboxAudioProcessorEditor> safe (this);

	const bool accepted = engine.selectSongAsync (song, [safe, position, wasPlaying]
		(bool ok, const juce::String& error)
		{
			if (safe == nullptr)
			{
				return;
			}

			if (! ok)
			{
				safe->lastError = error;
				safe->updateStatusLine();
				return;
			}

			// The same position the listener was at, and the same transport state.
			safe->engine.setPositionSeconds (position);

			if (wasPlaying)
			{
				safe->engine.play();
			}
		});

	if (! accepted)
	{
		lastError = "Could not rebuild the song for the new pitch setting.";
		updateStatusLine();
	}
}

void ToyboxAudioProcessorEditor::closeSong (void)
{
	// A load that is still building must not install itself into the song that is being closed:
	// unloadFile() bumps the engine's generation, so the pending result is dropped without a
	// callback, and the "loading" state ends here.
	loadInFlight = false;
	loadingName.clear();
	engine.unloadFile();

	// the same the other way round: the cards that only exist with a song loaded hide themselves,
	// the chips go away and the status line says what is open now (nothing)
	songLoadedAtLastRefresh = false;
	viewStack.songChanged();
	updateStatusLine();
	resized();

	// Closing is the user saying "not this one": the next launch starts empty instead of opening
	// the song that was just dismissed. Only the standalone remembers anything to forget.
	if (processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
	{
		toybox::settings::SettingsStore::getInstance().clearLastSong();
	}
}

void ToyboxAudioProcessorEditor::showAbout (void)
{
	// one overlay at a time: they cover the same area, and stacking them would only hide this one
	settingsOverlay.setVisible (false);

	aboutOverlay.setBounds (getLocalBounds());
	aboutOverlay.setVisible (true);
	aboutOverlay.toFront (false);
	aboutOverlay.grabKeyboardFocus();	// so escape works without clicking first
}

void ToyboxAudioProcessorEditor::showSettings (void)
{
	// The stored values can have changed while this was hidden - that is what the Theme menu does
	// - and the pages only ever show what is stored, so the panel is put right before it comes up.
	// The store broadcasts to every window, and this is the one that has to catch up: it is the
	// only one that was not drawn while the menu was being used.
	settingsOverlay.refreshFromStore();

	aboutOverlay.setVisible (false);

	settingsOverlay.setBounds (getLocalBounds());
	settingsOverlay.setVisible (true);
	settingsOverlay.toFront (false);
	settingsOverlay.grabKeyboardFocus();	// so escape works without clicking first
	}

	bool ToyboxAudioProcessorEditor::showSettingsPage (const juce::String& pageId)
	{
		// `showSettings` brings the panel up on whichever page was last used; the caller asked for a
		// particular one, so the page is chosen afterwards. `refreshFromStore` runs inside it and
		// does not move the stack, so this order is what makes the request win.
		showSettings ();

		return settingsOverlay.showPage (pageId);
	}

void ToyboxAudioProcessorEditor::openStartupSong (void)
{
	if (startupHandled)
	{
		return;
	}

	if (! startupSong.existsAsFile())
	{
		startupHandled = true;		// nothing was handed to us, or it was not a song
		return;
	}

	// loadFile() starts the worker and sets startupHandled; the audio device may still be coming
	// up while that runs, and prepare() rebuilds the players at the device's rate when it does.
	// A successful load becomes the song the next launch reopens (loadFile() does that), which is
	// why this call is not different from a manual one.
	loadFile (startupSong);
}

void ToyboxAudioProcessorEditor::restoreLastSongIfNeeded (void)
{
	if (restoreAttempted)
	{
		return;
	}

	restoreAttempted = true;

	// "The last time the application was open" exists only in the standalone: a plugin's song
	// belongs to the host's project, and opening a file behind the host's back would be a bug.
	if (processor.wrapperType != juce::AudioProcessor::wrapperType_Standalone)
	{
		return;
	}

	// Something already asked for a song: the command line (the call above), a second instance
	// handing one over, a drop that beat the first tick, or a host that re-created the window with
	// a song still loaded. An explicit request wins; the restore is only the fallback.
	if (startupSong.existsAsFile() || loadInFlight || engine.isLoaded())
	{
		return;
	}

	auto& store = toybox::settings::SettingsStore::getInstance();
	if (! store.getRestoreLastSong())
	{
		return;
	}

	const auto remembered = store.getLastSong();
	if (! remembered.existsAsFile())
	{
		// Silent: the switch can be on while the file has been deleted, renamed, or left on a drive
		// that is not mounted. Nothing was asked for explicitly, so there is nothing to report.
		return;
	}

	// No autoplay: the window came back, not the playback. The fraction of a second it would take
	// to start and stop again would be the loudest thing about a feature meant to be invisible.
	loadFile (remembered, false);
}

//==============================================================================
// periodic refresh

void ToyboxAudioProcessorEditor::timerCallback (void)
{
	// (the open button used to hide itself on the visualisation page, which has no transport to act
	// on; there is no button to hide any more - File > Open is there on every page)

	// A song handed over by a second launch of the application (or, on macOS, by the Finder opening
	// a document in the running window). It goes through loadFile() like a drop does, so the two
	// paths cannot drift apart; the processor held it because the message can arrive before this
	// window exists (a document event can come in during launch).
	if (const auto handedOver = processor.takeSongFromAnotherInstance(); handedOver.existsAsFile())
	{
		loadFile (handedOver);
	}

	// Still opening the song the application was started with? openStartupSong() only starts the
	// worker (review M-1); the result arrives as a callback, so there is nothing to retry here.
	if (! startupHandled)
	{
		openStartupSong();
	}

	// After the hand-over above, never before it: on macOS the document a double-click opened is
	// delivered after this window exists, and restoring first would play the last song for a frame
	// and then replace it.
	restoreLastSongIfNeeded();

	// only a running transport animates the meters and the seek bar - that is when the higher
	// rate is worth anything
	const int wantedHz = engine.isPlaying() ? kPlayingRefreshHz : kIdleRefreshHz;
	if (wantedHz != refreshHz)
	{
		refreshHz = wantedHz;
		startTimerHz (refreshHz);
	}

	refreshUi();

	// The diagnostic - see SettingsStore::getPaintStats(). Read on the tick rather than per paint
	// so a change in the settings page takes effect within a tenth of a second, and so the switch
	// costs one property read per tick instead of one per repaint.
	paintStats = settings::SettingsStore::getInstance().getPaintStats();

	if (auto report = takePaintReport(paintStats); report.isNotEmpty())
	{
		paintReport = report;
	}
	else if (! paintStats)
	{
		paintReport.clear();
	}
}

int ToyboxAudioProcessorEditor::visibleChannelRowCount (void) const
{
	const auto* view = viewStack.getCurrentView ();
	return view != nullptr ? view->channelRowCount () : -1;
}

bool ToyboxAudioProcessorEditor::isSongLoaded (void) const
{
	return engine.isLoaded ();
}

void ToyboxAudioProcessorEditor::refreshUi (void)
{
	// A song can appear (or go away) without anything in this window being clicked: the host
	// restores a project into an instance whose editor is already open. The pages that only
	// exist with a song have to be rebuilt for that, not just refreshed.
	const bool loaded = engine.isLoaded();
	if (loaded != songLoadedAtLastRefresh)
	{
		songLoadedAtLastRefresh = loaded;
		viewStack.songChanged();
		resized();
	}

	// The engine counts blocks that had to render short because the lock was held too long (a
	// state save, a load install). A stutter caused that way is invisible from the outside, so
	// say it once per window when the count moves - a log line is what makes it diagnosable
	// (review L-4).
	const int starved = engine.getStarvedBlocks();
	if (starved > reportedStarvedBlocks)
	{
		reportedStarvedBlocks = starved;
		juce::Logger::writeToLog ("VGMToybox: " + juce::String (starved)
								  + " block(s) starved so far - the engine lock was held too long");
	}

	viewStack.refresh();
	updateStatusLine();
}

void ToyboxAudioProcessorEditor::updateStatusLine (void)
{
	// A load is being built on the worker (review M-1): that is the only thing the line has to
	// say until it finishes. loadFile() cleared the previous failure, so an old error cannot
	// hide it - and on success or failure the callback comes back through here.
	if (loadInFlight)
	{
		updateTransportStatus (i18n::tr ("status.loading", loadingName));
		return;
	}

	// **A failure is no longer a line of text.** It used to be written into the same right-aligned
	// label that shows the play position, which meant an error and "playing 0:07 / 5:00" competed
	// for one strip of pixels and neither could be read properly. It goes to the message box
	// instead - once, with a title - and the line keeps saying what the transport is doing.
	//
	// The processor's message is the other kind of failure: what a project that did not restore
	// left behind (review §6 H-1).
	const juce::String stateMessage = processor.getStateMessage();
	const juce::String problem = lastError.isNotEmpty() ? lastError : stateMessage;

	if (problem.isNotEmpty())
	{
		showMessage (i18n::tr ("status.problem.title"), problem);
	}
	else
	{
		errorShown.clear();		// a new attempt earns a fresh box
	}

	juce::String status;
	if (! engine.isLoaded())
	{
		status = i18n::tr ("status.noFile");
	}
	else if (engine.isFinished())
	{
		status = i18n::tr ("status.finished");
	}
	else if (engine.isPlaying())
	{
		status = i18n::tr ("status.playing");
	}
	else
	{
		status = i18n::tr ("status.paused");
	}

	if (engine.isLoaded())
	{
		status << "   " << formatTime (engine.getPositionSeconds())
			   << " / " << formatTime (engine.getDurationSeconds());
	}

	// The diagnostic, when its switch is on: how often this window repainted and over how much
	// area. Updated every few seconds, so showing it repaints about as often as a clock.
	if (paintReport.isNotEmpty())
	{
		status << "   [" << paintReport << "]";
	}

	updateTransportStatus (status);
}

void ToyboxAudioProcessorEditor::updateTransportStatus (const juce::String& text)
{
	// The line lives on the transport card now. Guarded because updateStatusLine() can run before
	// the page exists (the constructor calls it once) - and a status with no transport to show it
	// on is not an error worth a crash.
	if (playView != nullptr)
	{
		playView->setStatus (text, false);
	}
}

void ToyboxAudioProcessorEditor::showMessage (const juce::String& title, const juce::String& body)
{
	// **Once per error.** updateStatusLine() runs ten times a second; without this comparison a
	// failed load would re-open the box on every tick and the user could never dismiss it.
	if (body == errorShown)
	{
		return;
	}

	errorShown = body;

	messageOverlay.setMessage ({ title, body, juce::String () });
	messageOverlay.setBounds (getLocalBounds ());
	messageOverlay.setVisible (true);
	messageOverlay.toFront (false);
}
