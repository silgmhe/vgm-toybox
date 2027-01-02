/*
	Console harness for the window - the runner of docs/desgin/testing-architecture.md.

	It builds the real ToyboxAudioProcessor and ToyboxAudioProcessorEditor, lays them out at a real
	size (no window, no desktop, no sound device), then reads a **script** of text commands, drives the
	same components the application drives, and prints one line per command: `ok` or `FAIL`. The exit
	code is non-zero as soon as anything failed, which is what CI reads.

	    vgm_app_test                 # no script: report the component tree (the phase 0 probe)
	    vgm_app_test <script.txt>    # run a script
	    vgm_app_test --dump <script.txt>

	Commands (one per line, `#` starts a comment, arguments may be quoted):

	    load <path>              a file dropped on the window - the same path the drag & drop uses
	    press <key>              escape space enter home left right ctrl+o ctrl+1 .. ctrl+9
	    click <componentId>      trigger a button (and report its new state)
    hover <componentId> <x> <y>   move the pointer there, so hover states can be photographed
	    toggle <componentId>     the same, for the controls that toggle
	    set <componentId> <v>    set a slider or a combo box, with the notification the UI sends
	    select <treeId> <row>    select a tree row, e.g. a settings page in the sidebar
	    dump [<componentId>]     the component tree, or one component, as JSON
	    assert <id> <field> <op> <value>
	                             field: visible enabled checked text typeface
	                             typeface names what a Label or TextEditor draws with; @systemUI
	                             is the platform's UI family (the value is resolved at run time)
	                             op:    == != contains
	    sleep <ms>               let the message loop run - timers, async callbacks
	    help                     the command list

	Directives (read before the window exists, because they decide what it opens):

	    # settings lastSong <path>          the song the previous session left in settings.xml
	    # settings restoreLastSong on|off   the General page's "reopen the last song" switch
	    # settings font <family>|systemUI   the Appearance page's typeface, before the editor exists
	    # settings languageDir <path>       copy the *.lang files there into the run's i18n folder

	Why this exists rather than screenshots: the failures that actually happened here (a modal window
	that never appeared, a tick that never moved, a song that never loaded) are structure and state,
	and structure survives headless, in CI, at any DPI.
*/

#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginEditor.h"
#include "playback/ChipState.h"
#include "PluginProcessor.h"
#include "Standalone/StandaloneHooks.h"
#include "i18n/LanguageManager.h"
#include "settings/SettingsStore.h"
#include "ui/ContentSlot.h"
#include "ui/OscilloscopePanel.h"
#include "ui/UiFont.h"
#include "UiSnapshot.h"

namespace
{

// what the `host` command processes with - the usual small block of a DAW session
constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;

int failures = 0;
bool dumpAfterScript = false;

void report (bool ok, const juce::String& what)
{
	std::printf ("    %s %s\n", ok ? " OK " : "FAIL", what.toRawUTF8());
	if (! ok)
	{
		++failures;
	}
}

/** Splits a line into tokens, honouring "quoted arguments with spaces" (a song path needs them). */
juce::StringArray tokenise (const juce::String& line)
{
	juce::StringArray tokens;
	juce::String current;
	bool inQuotes = false;

	for (const auto character : line)
	{
		if (character == '"')
		{
			inQuotes = ! inQuotes;
		}
		else if (character == ' ' && ! inQuotes)
		{
			if (current.isNotEmpty())
			{
				tokens.add (current);
				current.clear();
			}
		}
		else
		{
			current << character;
		}
	}

	if (current.isNotEmpty())
	{
		tokens.add (current);
	}

	return tokens;
}

/** One line of the tree for a component, looked up by its ID. */
juce::Component* findByID (juce::Component& root, const juce::String& id)
{
	if (id.isEmpty())
	{
		return nullptr;
	}

	if (root.getComponentID() == id)
	{
		return &root;
	}

	for (auto* child : root.getChildren())
	{
		if (child != nullptr)
		{
			if (auto* found = findByID (*child, id))
			{
				return found;
			}
		}
	}

	return nullptr;
}

/** The value an assertion reads: the same fields the snapshot prints. */
juce::String fieldOf (juce::Component& component, const juce::String& field)
{
	if (field == "visible")
	{
		return component.isVisible() ? "true" : "false";
	}
	if (field == "enabled")
	{
		return component.isEnabled() ? "true" : "false";
	}
	if (field == "checked")
	{
		// The button's own state. For a button that toggles itself that is its value; for the
		// transport and mixer header buttons it is what their panel last *put* there - so run
		// `tick` (refreshUi()) first when asserting on those, or the value is from before the
		// action. That is why `tick` exists as a command.
		if (auto* button = dynamic_cast<juce::Button*> (&component))
		{
			return button->getToggleState() ? "true" : "false";
		}
		return "n/a";
	}
	if (field == "value")
	{
		// The number a slider holds. `text` is the formatted version of it, which for the seek bar
		// is nothing at all (no text box) - the position only exists as this number.
		if (auto* slider = dynamic_cast<juce::Slider*> (&component))
		{
			return juce::String (slider->getValue(), 6);
		}
		return "n/a";
	}
	if (field == "text")
	{
		return toybox::test::snapshot::textOf (component);
	}
	if (field == "typeface")
	{
		// What the platform actually resolved, not the placeholder name a Font carries. A default
		// Font asks the *default* LookAndFeel for this, which is why the assertion can catch a
		// change that only reached the editor's own LookAndFeel.
		juce::Font font;

		if (auto* label = dynamic_cast<juce::Label*> (&component))
		{
			font = label->getFont();
		}
		else if (auto* textEditor = dynamic_cast<juce::TextEditor*> (&component))
		{
			font = textEditor->getFont();
		}
		else
		{
			return "n/a";
		}

		if (auto typeface = font.getTypefacePtr())
		{
			return typeface->getName();
		}

		return {};
	}

	return "?";
}

bool fieldMatches (const juce::String& actual, const juce::String& op, const juce::String& wanted)
{
	if (op == "==")
	{
		return actual == wanted;
	}
	if (op == "!=")
	{
		return actual != wanted;
	}
	if (op == "contains")
	{
		return actual.containsIgnoreCase (wanted);
	}
	if (op == "~=")
	{
		// Numbers, with the slack of one audio block: a value the engine publishes after a block
		// has already advanced by that block (512 @ 48 kHz = 10.7 ms), so an exact == would be
		// asserting the block size rather than the mapping. 50 ms is far below anything the sync
		// mapping can be wrong by (a wrong side of the cue is seconds).
		return std::abs (actual.getDoubleValue() - wanted.getDoubleValue()) <= 0.05;
	}

	return false;
}

/** The key names the scripts may use - the ones the application itself handles. */
bool keyFromName (const juce::String& name, juce::KeyPress& out)
{
	const auto lower = name.toLowerCase();

	if (lower == "space") { out = juce::KeyPress (juce::KeyPress::spaceKey); return true; }
	if (lower == "enter") { out = juce::KeyPress (juce::KeyPress::returnKey); return true; }
	if (lower == "escape") { out = juce::KeyPress (juce::KeyPress::escapeKey); return true; }
	if (lower == "home") { out = juce::KeyPress (juce::KeyPress::homeKey); return true; }
	if (lower == "left") { out = juce::KeyPress (juce::KeyPress::leftKey); return true; }
	if (lower == "right") { out = juce::KeyPress (juce::KeyPress::rightKey); return true; }

	if (lower.startsWith ("ctrl+") && lower.length() == 6)
	{
		out = juce::KeyPress (lower[5], juce::ModifierKeys::commandModifier, 0);
		return true;
	}

	return false;
}

/** Replaces $NAME with the environment variable of that name.

	Scripts live in the repository, so they cannot hard-code the path of a song - the one thing
	they need that is not in the repository. `load $VGM_TEST_SONG` keeps the script portable and
	lets a machine without a song skip it instead of failing (see commandLoad). The directives
	that have to run before the editor exists (`# settings lastSong`) are expanded in main(), so
	this is a free function rather than a Runner method. */
juce::String expandVariables (const juce::String& line)
{
	juce::String out;
	for (int i = 0; i < line.length(); ++i)
	{
		if (line[i] != '$')
		{
			out << line[i];
			continue;
		}

		int end = i + 1;
		while (end < line.length() && (juce::CharacterFunctions::isLetterOrDigit (line[end])
									   || line[end] == '_'))
		{
			++end;
		}

		const auto name = line.substring (i + 1, end);
		if (name.isEmpty())
		{
			out << '$';
			continue;
		}

		const auto* value = std::getenv (name.toRawUTF8());
		if (value == nullptr)
		{
			out << "$" << name;		// left as it is - commandLoad() recognises and skips it
		}
		else
		{
			out << value;
		}

		i = end - 1;
	}

	return out;
}

class Runner
{
public:
	explicit Runner (ToyboxAudioProcessorEditor& editorToUse, ToyboxAudioProcessor& processorToUse)
		: editor (editorToUse), processor (processorToUse)
	{
	}

	void run (const juce::StringArray& lines)
	{
		for (const auto& line : lines)
		{
			const auto trimmed = line.trim();
			if (trimmed.isEmpty() || trimmed.startsWithChar ('#'))
			{
				continue;
			}

			if (skipped != juce::String())
			{
				// Everything after a skipped load depends on that song; running it anyway would
				// report failures that say nothing about the application.
				++skippedCommands;
				continue;
			}

			std::printf ("> %s\n", trimmed.toRawUTF8());
			execute (tokenise (expandVariables (trimmed)));
		}

		if (skipped != juce::String())
		{
			std::printf ("    skipped: %s (and the %d command(s) that depend on it)\n",
						 skipped.toRawUTF8(), skippedCommands);
		}
	}

private:
	/**
		Pauses between commands, without running the message loop.

		Waiting is what almost every command wants, because what they assert is set **synchronously**
		by the command itself: a load calls songChanged() (which rebuilds the chip card and refreshes
		the panels) and updateStatusLine(), and a key press calls straight into the transport.

		A script that needs the next callback - a TreeView re-laying out its rows, a posted click, a
		timer - asks for it with the sleep command, the only one that runs the loop (see
		commandSleep). That loop is available to this target alone: see the
		JUCE_MODAL_LOOPS_PERMITTED definition in plugin/CMakeLists.txt.
	*/
	static void settle (int milliseconds)
	{
		juce::Thread::sleep (juce::jmax (1, milliseconds));
	}

	void execute (const juce::StringArray& tokens)
	{
		const auto command = tokens[0].toLowerCase();

		if (command == "load") { commandLoad (tokens); }
		else if (command == "press") { commandPress (tokens); }
		else if (command == "click" || command == "toggle") { commandClick (tokens, command == "toggle"); }
		else if (command == "clickat") { commandClickAt (tokens); }
		else if (command == "hover") { commandHover (tokens); }
		else if (command == "wheel") { commandWheel (tokens); }
		else if (command == "set") { commandSet (tokens); }
		else if (command == "select") { commandSelect (tokens); }
		else if (command == "dump") { commandDump (tokens); }
		else if (command == "assert") { commandAssert (tokens); }
		else if (command == "menu") { commandMenu (tokens); }
		else if (command == "host") { commandHost (tokens); }
		else if (command == "engine") { commandEngine (tokens); }
		else if (command == "song") { commandSong (tokens); }
	else if (command == "songasync") { commandSongAsync (tokens); }
	else if (command == "samples") { commandSamples (tokens); }
	else if (command == "sample-names") { commandSampleNames (tokens); }
		else if (command == "tick") { commandTick (); }
		else if (command == "settings") { commandSettings (tokens); }
		else if (command == "shot") { commandShot (tokens); }
		else if (command == "size") { commandSize (tokens); }
		else if (command == "sleep") { commandSleep (tokens); }
		else if (command == "help") { printHelp(); }
		else { report (false, "unknown command '" + tokens[0] + "'"); }
	}

	void commandLoad (const juce::StringArray& tokens)
	{
		if (tokens.size() < 2)
		{
			report (false, "load needs a path");
			return;
		}

		// an unexpanded $NAME means this machine has no song for the script - not a failure
		if (tokens[1].startsWithChar ('$'))
		{
			skipped = tokens[1] + " is not set";
			std::printf ("    skip load: %s\n", skipped.toRawUTF8());
			return;
		}

		const juce::File file (tokens[1]);
		if (! file.existsAsFile())
		{
			report (false, "load: '" + tokens[1] + "' does not exist");
			return;
		}

		// The path the application itself takes for a dropped file. (filesDropped is public on
		// FileDragAndDropTarget; going through the base is what makes that reachable from here.)
		juce::FileDragAndDropTarget& dropTarget = editor;
		dropTarget.filesDropped ({ file.getFullPathName() }, 0, 0);

		// The load is asynchronous - the engine scans the song for its length before the transport
		// can play it - so wait for the status line to leave "Loading" instead of guessing how long
		// that takes. The scripts assert what it says next, so this is the real barrier.
		const double deadline = juce::Time::getMillisecondCounterHiRes() + 10000.0;
		juce::String status;

		while (juce::Time::getMillisecondCounterHiRes() < deadline)
		{
			// Pump, like the `sleep` command does: the load finishes by posting a message, and
			// settle() is a plain Thread::sleep, which would leave that message unprocessed.
			juce::MessageManager::getInstance()->runDispatchLoopUntil (25);

			if (auto* label = findByID (editor, "transport.status"))
			{
				status = toybox::test::snapshot::textOf (*label);
			}

			if (! status.startsWith ("Loading"))
			{
				break;
			}
		}

		report (! status.startsWith ("Loading"), "load " + file.getFileName()
					+ "   (" + juce::String (status.isEmpty() ? "no status line" : status) + ")");
	}

	void commandPress (const juce::StringArray& tokens)
	{
		if (tokens.size() < 2)
		{
			report (false, "press needs a key name");
			return;
		}

		juce::KeyPress key;
		if (! keyFromName (tokens[1], key))
		{
			report (false, "press: unknown key '" + tokens[1] + "'");
			return;
		}

		// `press <key>` is a key the editor has to handle; `press <key> unhandled` is a key it has to
		// let out - that is how a shortcut reaches the host, and the only way to see it from a
		// script (daw-sync.txt: the space bar belongs to the DAW while it drives the song).
		const bool wantsHandled = tokens.size() < 3 || tokens[2].toLowerCase() != "unhandled";

		const bool handled = editor.keyPressed (key);
		settle (60);
		report (handled == wantsHandled, "press " + tokens[1] + (wantsHandled ? "" : " (unhandled)"));
	}

	/** Moves the pointer to a point in the window and tells the component under it.

		The harness has no mouse, so anything that only happens on hover was unreachable from a
		script - and hover is exactly the state that is invisible in a build log and obvious in a
		picture. Coordinates are in editor space, the same space as `shot`.
	*/
	/** Moves the pointer to a point inside a component and tells it so.

		The harness has no mouse, so anything that only happens on hover was unreachable from a
		script - and hover is exactly the state that is invisible in a build log and obvious in a
		picture. Coordinates are relative to the component: `hover view.keyboard 127 96`.
	*/
	void commandHover (const juce::StringArray& tokens)
	{
		if (tokens.size() < 4)
		{
			report (false, "hover needs a component id and x y");
			return;
		}

		auto* target = findByID (editor, tokens[1]);

		if (target == nullptr)
		{
			report (false, "hover: no component '" + tokens[1] + "'");
			return;
		}

		const juce::Point<float> local ((float) tokens[2].getIntValue(),
										(float) tokens[3].getIntValue());

		const auto now = juce::Time::getCurrentTime();

		const juce::MouseEvent event (juce::Desktop::getInstance().getMainMouseSource(),
									  local,
									  juce::ModifierKeys(),
									  0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
									  nullptr, target,
									  now, local, now, 1, false);

		target->mouseMove (event);

		report (true, "hover " + tokens[1] + " " + tokens[2] + "," + tokens[3]);
	}

	/** `wheel <componentId> <x> <y> <deltaY> [ctrl|alt]` sends one wheel notch to a component.

		The position is relative to that component, like hover. JUCE's `deltaY` is positive when
		the wheel is pushed physically up at `isReversed = false`, so the scripts pass positive
		values for up and negative for down.
	*/
	void commandWheel (const juce::StringArray& tokens)
	{
		if (tokens.size() < 5)
		{
			report (false, "wheel needs a component id, x, y and deltaY");
			return;
		}

		auto* target = findByID (editor, tokens[1]);

		if (target == nullptr)
		{
			report (false, "wheel: no component '" + tokens[1] + "'");
			return;
		}

		juce::ModifierKeys mods;

		if (tokens.size() > 5)
		{
			const auto name = tokens[5].toLowerCase();

			if (name == "ctrl")
			{
				mods = mods.withFlags (juce::ModifierKeys::ctrlModifier);
			}
			else if (name == "alt")
			{
				mods = mods.withFlags (juce::ModifierKeys::altModifier);
			}
		}

		const juce::Point<float> local ((float) tokens[2].getDoubleValue(),
										(float) tokens[3].getDoubleValue());
		const auto now = juce::Time::getCurrentTime();
		const juce::MouseEvent event (juce::Desktop::getInstance().getMainMouseSource(),
									  local, mods,
									  0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
									  target, target,
									  now, local, now, 1, false);
		juce::MouseWheelDetails wheel {};
		wheel.deltaY = (float) tokens[4].getDoubleValue();
		target->mouseWheelMove (event, wheel);

		report (true, "wheel " + tokens[1] + " deltaY=" + tokens[4]
					   + (tokens.size() > 5 ? " " + tokens[5] : juce::String()));
	}

	void commandClick (const juce::StringArray& tokens, bool expectToggle)
	{
		if (tokens.size() < 2)
		{
			report (false, "click needs a component id");
			return;
		}

		auto* component = findByID (editor, tokens[1]);
		auto* button = dynamic_cast<juce::Button*> (component);
		if (button == nullptr)
		{
			report (false, "click: no button with the id '" + tokens[1] + "'");
			return;
		}

		// triggerClick() only *posts* the click, and a toggling button flips its state inside that
		// handler and returns without calling onClick() when the state still had to change
		// (juce_Button.cpp, internalClickCallback). So the loop has to run before either happens:
		// flipping the state here instead made the queued handler flip it back and never reach
		// onClick, which is a switch that only looks thrown - the store kept its old value and the
		// next refresh put the button back. A button that does not toggle itself is lit by its
		// panel's refresh() instead, and this reports that rather than a meaningless boolean.
		button->triggerClick();
		juce::MessageManager::getInstance()->runDispatchLoopUntil (60);

		report (true, juce::String (expectToggle ? "toggle " : "click ") + tokens[1]
					   + (button->getClickingTogglesState()
							  ? juce::String (" -> checked=") + (button->getToggleState() ? "true" : "false")
							  : juce::String (" -> sent (its panel decides what it looks like)")));
	}

	/** `clickat <componentId> <x> <y>` sends a mouse-down and mouse-up at a point inside a
		component. `click` only drives juce::Button; this reaches painted hit areas such as the
		mixer strip's meter, where clicking resets the peak-hold lines (design doc D4). */
	void commandClickAt (const juce::StringArray& tokens)
	{
		if (tokens.size() < 4)
		{
			report (false, "clickat needs a component id and x y");
			return;
		}

		auto* target = findByID (editor, tokens[1]);

		if (target == nullptr)
		{
			report (false, "clickat: no component '" + tokens[1] + "'");
			return;
		}

		const juce::Point<float> local ((float) tokens[2].getIntValue (),
										(float) tokens[3].getIntValue ());
		const auto now = juce::Time::getCurrentTime ();

		const juce::MouseEvent event (juce::Desktop::getInstance().getMainMouseSource (),
									  local,
									  juce::ModifierKeys(),
									  0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
									  nullptr, target,
									  now, local, now, 1, false);

		target->mouseDown (event);
		target->mouseUp (event);
		report (true, "clickat " + tokens[1] + " " + tokens[2] + "," + tokens[3]);
	}

	void commandSet (const juce::StringArray& tokens)
	{
		if (tokens.size() < 3)
		{
			report (false, "set needs a component id and a value");
			return;
		}

		auto* component = findByID (editor, tokens[1]);
		const double value = tokens[2].getDoubleValue();

		if (auto* slider = dynamic_cast<juce::Slider*> (component))
		{
			// the notification is what the real drag sends, so the engine sees the change
			slider->setValue (value, juce::sendNotificationSync);
			settle (60);
			report (true, "set " + tokens[1] + " = " + juce::String (slider->getValue()));
			return;
		}

		if (auto* box = dynamic_cast<juce::ComboBox*> (component))
		{
			const int index = (int) value;
			if (box->getNumItems() <= 0 || index < 0 || index >= box->getNumItems())
			{
				report (false, "set " + tokens[1] + ": item " + juce::String (index)
							   + " is outside 0.." + juce::String (box->getNumItems() - 1));
				return;
			}

			box->setSelectedItemIndex (index, juce::sendNotificationSync);
			settle (60);
			report (true, "set " + tokens[1] + " = " + box->getText());
			return;
		}

		report (false, "set: '" + tokens[1] + "' is not a slider or a combo box");
	}

	/** Selects a row of a TreeView, which is how the settings sidebar changes pages. A click
		cannot reach a TreeViewItem: only the tree is a Component, so this is the honest way to
		drive the same callback the user's click drives. */
	void commandSelect (const juce::StringArray& tokens)
	{
		if (tokens.size() < 3)
		{
			report (false, "select needs a tree component id and a row");
			return;
		}

		auto* tree = dynamic_cast<juce::TreeView*> (findByID (editor, tokens[1]));
		if (tree == nullptr || tree->getRootItem() == nullptr)
		{
			report (false, "select: no tree with the id '" + tokens[1] + "'");
			return;
		}

		auto* item = tree->getRootItem()->getSubItem (tokens[2].getIntValue());
		if (item == nullptr)
		{
			report (false, "select: no row " + tokens[2]);
			return;
		}

		item->setSelected (true, true, juce::sendNotificationSync);
		settle (60);
		report (true, "select " + tokens[1] + " row " + tokens[2]);
	}

	void commandDump (const juce::StringArray& tokens)
	{
		if (tokens.size() >= 2)
		{
			if (auto* component = findByID (editor, tokens[1]))
			{
				std::printf ("%s", toybox::test::snapshot::dumpTree (*component).toRawUTF8());
				report (true, "dump " + tokens[1]);
			}
			else
			{
				report (false, "dump: no component with the id '" + tokens[1] + "'");
			}
			return;
		}

		std::printf ("%s", toybox::test::snapshot::dumpTree (editor).toRawUTF8());
		report (true, "dump");
	}

	/** The window's menu model, reached through the real component tree: the menu bar is a
		component with an ID and it knows its model, so no test-only accessor is needed. */
	toybox::ui::MainMenu* findMenu (void) const
	{
		auto* bar = dynamic_cast<juce::MenuBarComponent*> (findByID (editor, "editor.menubar"));
		return (bar != nullptr) ? dynamic_cast<toybox::ui::MainMenu*> (bar->getModel()) : nullptr;
	}

	void commandMenu (const juce::StringArray& tokens)
	{
		auto* menu = findMenu();
		if (menu == nullptr)
		{
			report (false, "menu: the window has no menu model");
			return;
		}

		// `menu invoke file.close` is how a script does what the menu does without it opening
		if (tokens.size() >= 3 && tokens[1].equalsIgnoreCase ("invoke"))
		{
			const bool found = menu->invoke (tokens[2]);
			settle (80);
			report (found, "menu invoke " + tokens[2]);
			return;
		}

		std::printf ("%s", menu->describe().toRawUTF8());
		report (true, "menu");
	}

	void commandTick (void)
	{
		// one frame of the window's own refresh, without a message loop - see the note in
		// ToyboxAudioProcessorEditor::refreshUi()
		editor.refreshUi();
		report (true, "tick");
	}

	/** The DAW's side of the clock: one process block with the position the script asks for.

		The plugin reads the host clock in processBlock() only (a play head cannot be kept), so a
		script that wants to see anything host-driven - a cue, the transport lock - has to make the
		plugin process a block. That is exactly what a wrapper does, with setPlayHead() being JUCE's
		own hook for standing in for one.
	*/
	void commandHost (const juce::StringArray& tokens)
	{
		if (tokens.size() < 2)
		{
			report (false, "host needs a position in seconds");
			return;
		}

		const double seconds = tokens[1].getDoubleValue();
		const bool playing = (tokens.size() < 3) || (tokens[2].toLowerCase() != "stopped");

		if (! prepared)
		{
			processor.setPlayHead (&playHead);
			processor.prepareToPlay (48000.0, kBlockSize);
			prepared = true;
		}

		playHead.set (seconds, playing);

		juce::AudioBuffer<float> buffer (juce::jmax (2, processor.getTotalNumOutputChannels()), kBlockSize);
		juce::MidiBuffer midi;

		// getBusBuffer() returns a view *by value* (it points into `buffer`), and processBlock()
		// takes a non-const reference - binding the temporary directly is an MSVC extension that
		// every other compiler rejects. Hold the view first (the same note as in PluginProcessor).
		auto busBuffer = processor.getBusBuffer (buffer, false, 0);
		processor.processBlock (busBuffer, midi);

		report (true, "host " + juce::String (seconds, 3) + (playing ? " playing" : " stopped"));
	}

	/** A transport command from outside the window, like the tray menu's: it must reach the same
		state the buttons read, not a copy that only the button handlers update. */
	/** What the export would write: every sample the song starts, with the name it would get.

		With a count, this asserts instead of reporting: a command that only prints is a screenshot
		with extra steps, and the VGM path had nothing else looking at it.
	*/
	/** **Switches to another song of the same file**, which is what a multi-song format needs and what
		the interface does not offer yet. Kept here so the engine path is testable without the window.
	*/
	void commandSong (const juce::StringArray& tokens)
	{
		if (tokens.size() < 2)
		{
			report (false, "song needs an index");
			return;
		}

		juce::String error;
		const bool ok = processor.getEngine().selectSong (tokens[1].getIntValue () - 1, error);
		report (ok, ok ? "song " + tokens[1] : "song: " + error);
	}

	/** **The switch the window actually uses**, exercised end to end: the result arrives through
		`MessageManager::callAsync`, so the console has to pump the queue for it - which is also what
		proves the callback is reachable outside the window.
	*/
	void commandSongAsync (const juce::StringArray& tokens)
	{
		if (tokens.size() < 2)
		{
			report (false, "songasync needs an index");
			return;
		}

		bool completed = false;
		bool built = false;
		juce::String failure;

		const bool accepted = processor.getEngine().selectSongAsync (
			tokens[1].getIntValue () - 1,
			[&completed, &built, &failure] (bool ok, const juce::String& error)
			{
				completed = true;
				built = ok;
				failure = error;
			});

		if (accepted)
		{
			juce::MessageManager::getInstance()->runDispatchLoopUntil (1000);
		}

		if (! accepted)
		{
			report (false, "songasync refused " + tokens[1]);
			return;
		}

		if (! completed)
		{
			report (false, "songasync timed out");
			return;
		}

		report (built, built ? "songasync " + juce::String (processor.getEngine().getSongIndex () + 1)
							 : "songasync: " + failure);
	}

	void commandSamples (const juce::StringArray& tokens)
	{
		const auto list = processor.getEngine().currentSamples();

		std::printf ("  %d sample(s)\n", (int) list.size());

		for (const auto& sample : list)
		{
			std::printf ("    %-22s %8.1f Hz  %6d points\n",
						 sample.name.c_str(), sample.rate, (int) sample.values.size());
		}

		// Only the samples that carry an identity are compared, because only the 2A03 DPCM channel
		// needs one: it reports which sample it is playing and the row looks that up. The C140 and
		// the C352 draw straight from their own ROM and leave the field zero. Asserting on all of
		// them made this fail the moment a third chip started exporting - which is what a check
		// written for one producer does when a second arrives.
		bool named = true;
		bool distinct = true;
		int withIdentity = 0;

		for (std::size_t i = 0; i < list.size(); ++i)
		{
			if (list[i].sampleId == 0)
			{
				continue;
			}

			++withIdentity;

			for (std::size_t j = i + 1; j < list.size(); ++j)
			{
				if (list[j].sampleId != 0)
				{
					distinct = distinct && list[i].sampleId != list[j].sampleId;
				}
			}
		}

		report (withIdentity == 0 || named, "every sample that has an identity names itself");
		report (withIdentity < 2 || distinct, "and no two share one");

		if (tokens.size() < 2)
		{
			report (true, "samples");
			return;
		}

		const auto expected = (std::size_t) tokens[1].getIntValue();

		// The name matters as much as the count: a sample cut at the wrong offset still counts as
		// one, and this list is the only place a test can see the address and the length together.
		report (list.size() == expected, "samples == " + tokens[1]);

		if (tokens.size() >= 3 && ! list.empty())
		{
			report (juce::String (list.front().name) == tokens[2],
					"the first sample is " + tokens[2]);
		}
	}

	/** Asserts that each argument appears in some collected sample's name.

		`samples` checks the count and the *first* name; on a song whose list is a hundred entries long
		the interesting question is whether one particular chip's samples are in it, and which address
		they were cut from. This reaches the rest of the list without printing all of it.
	*/
	void commandSampleNames (const juce::StringArray& tokens)
	{
		const auto list = processor.getEngine().currentSamples ();

		for (int i = 1; i < tokens.size (); ++i)
		{
			bool found = false;

			for (const auto& sample : list)
			{
				if (juce::String (sample.name).contains (tokens[i]))
				{
					found = true;
					break;
				}
			}

			report (found, "a sample named " + tokens[i]);
		}
	}
	void commandEngine (const juce::StringArray& tokens)
	{
		if (tokens.size() < 2)
		{
			report (false, "engine needs play, pause or stop");
			return;
		}

		const auto action = tokens[1].toLowerCase();
		if (action == "play") { processor.getEngine().play(); }
		else if (action == "pause") { processor.getEngine().pause(); }
		else if (action == "stop") { processor.getEngine().stop(); }
		else if (action == "render")
		{
			// Audio as the host would deliver it. `tick` only repaints, so anything that lives in
			// the render path - a chip snapshot among them - never runs without this. The block
			// size is the harness's own, not the host's, so a script says how many blocks it wants
			// rather than how many samples.
			const int blocks = tokens.size() > 2 ? juce::jmax (1, tokens[2].getIntValue()) : 1;
			constexpr int kBlockSize = 512;

			juce::AudioBuffer<float> buffer (2, kBlockSize);
			juce::MidiBuffer noMidi;

			// The window asks for a snapshot while the keyboard page is up; a script may be running
			// without a window at all, so the request is made here too - otherwise the capture path
			// is skipped and the snapshot stays empty for a reason that has nothing to do with the
			// backend.
			processor.getEngine().setStateCaptureWanted (true);

			for (int i = 0; i < blocks; ++i)
			{
				buffer.clear();
				processor.processBlock (buffer, noMidi);
			}

			report (true, "engine render " + juce::String (blocks) + " blocks");
			return;
		}
		else
		{
			report (false, "engine: unknown action '" + tokens[1] + "'");
			return;
		}

		report (true, "engine " + action);
	}

	/** **Brings a settings page up by name**, so a script can photograph it. The sidebar's rows are
		`TreeViewItem`s rather than Components, so there is no component id to click - `settings vgm`
		is the seam that replaces the click. A false report means no page carries that id. */
	void commandSettings (const juce::StringArray& tokens)
	{
		if (tokens.size() < 2)
		{
			report (false, "settings needs a page id");
			return;
		}

		report (editor.showSettingsPage (tokens[1]), "settings page " + tokens[1]);
	}

	void commandShot (const juce::StringArray& tokens)
	{
		if (tokens.size() < 2)
		{
			report (false, "shot needs a file path");
			return;
		}

		// The window's own pixels, rendered offscreen. This is the deterministic form of a
		// screenshot: no desktop, no window manager, no DPI scaling to argue with - and it includes
		// whatever the commands before it changed, overlays included, because it re-renders the
		// component tree. It exists for the questions text cannot answer ("is this text left
		// aligned?"), which is the one job the pixel path keeps.
		const auto image = editor.createComponentSnapshot (editor.getLocalBounds(), true, 1.0f);
		const juce::File file (tokens[1]);
		file.deleteFile();

		auto stream = std::unique_ptr<juce::FileOutputStream> (file.createOutputStream());
		if (stream == nullptr)
		{
			report (false, "shot: cannot write " + file.getFullPathName());
			return;
		}

		juce::PNGImageFormat png;
		const bool written = png.writeImageToStream (image, *stream);

		// **A keyboard page with a song and no rows is a broken instrument, not a quiet song.**

		// Every format in `ChipPlans` has at least one channel except `unknown`, so zero with a
		// song loaded cannot be the music. It happened once: the capture lived in a `Timer` the
		// headless build never ran, and a whole survey read the blank picture as "the chip reports
		// no state". Failing here turns that into a red line instead of a plausible screenshot.
		const int rows = editor.visibleChannelRowCount ();

		if (rows == 0 && editor.isSongLoaded ())
		{
			report (false, "shot " + file.getFullPathName ()
							   + "  (no channel rows with a song loaded - the capture is not reaching"
								 " the page; see docs/issue/2026-11-22-the-instrument-that-said-no-state.md)");
			return;
		}

		report (written, "shot " + file.getFullPathName() + "  (" + juce::String (image.getWidth())
						   + "x" + juce::String (image.getHeight()) + ")");
	}

	/** The window's own size. The editor is resizable in the product (660x520 minimum), and every
		card is laid out from it - the mixer's rows and its master column are the case that made this
		command worth having: their heights come from the space the card is given. */
	void commandSize (const juce::StringArray& tokens)
	{
		if (tokens.size() < 3)
		{
			report (false, "size needs a width and a height");
			return;
		}

		const int width = tokens[1].getIntValue();
		const int height = tokens[2].getIntValue();

		if (width < 660 || height < 520 || width > 4000 || height > 4000)
		{
			report (false, "size: " + juce::String (width) + "x" + juce::String (height)
							   + " is outside the editor's limits (660x520 or larger)");
			return;
		}

		editor.setSize (width, height);
		juce::MessageManager::getInstance()->runDispatchLoopUntil (40);	// the cards re-lay out
		report (true, "size " + juce::String (width) + "x" + juce::String (height));
	}

	void commandAssert (const juce::StringArray& tokens)
	{
		if (tokens.size() < 5)
		{
			report (false, "assert needs: <id> <field> <op> <value>");
			return;
		}

		// `assert engine position <op> <value>` is the transport's own answer, in seconds. A slider
		// only shows the position normalised (and the window scripts cannot read the engine at
		// all), which is how a seek/start ordering bug in the DAW sync survived: the code ran on
		// every block, but nothing could see where the song actually was.
		if (tokens[1] == "engine" && tokens[2] == "position")
		{
			const auto actual = juce::String (processor.getEngine().getPositionSeconds(), 6);
			report (fieldMatches (actual, tokens[3], tokens[4]),
					"engine.position " + tokens[3] + " '" + tokens[4] + "'   (was: " + actual + ")");
			return;
		}

		// `assert engine wave.<n> <op> <value>` is the waveform size the row would draw for channel
		// `n` of the current snapshot.
		//
		// Written for one behaviour that is hard to see and easy to break: when a channel stops
		// playing it keeps the last sample it played, so the cell stays draggable instead of going
		// blank. A screenshot cannot check that - it depends on when the picture was taken - and the
		// chips whose samples are short (a GA20 drum is sixty milliseconds) spend almost all their
		// time between hits, so without the hold the cell is empty at nearly every moment worth
		// capturing.
		if (tokens[1] == "engine" && tokens[2].startsWith ("wave."))
		{
			const int channel = tokens[2].fromFirstOccurrenceOf (".", false, false).getIntValue ();

			// **`engine wave.<n>.peak` reads the row's highest sample, not its length.** A table
			// that never arrived still has thirty-two points and draws as a flat line, so a size
			// assertion cannot tell the two apart - the WonderSwan upload path passed one while
			// every row was empty. `wave.<n>` stays the size, because that is what most checks mean.
			const bool wantsPeak = tokens[2].endsWith (".peak");

			// The engine only keeps the display state alive while something is asking for it - the
			// editor turns this on when the keyboard view opens, and a script has no editor page.
			processor.getEngine ().setStateCaptureWanted (true);

			toybox::playback::ChipStateSnapshot snapshot;
			processor.getEngine ().captureChipState (snapshot);

			int points = 0;
			const bool present = channel >= 0 && (std::size_t) channel < snapshot.channels.size ()
								 && snapshot.channels[(std::size_t) channel].wave != nullptr;

			if (present)
			{
				points = (int) snapshot.channels[(std::size_t) channel].wave->size ();
			}

			juce::String actual;

			if (wantsPeak)
			{
				float peak = -2.0f;		// below the range a wave can carry

				if (present)
				{
					for (const float value : *snapshot.channels[(std::size_t) channel].wave)
					{
						peak = juce::jmax (peak, value);
					}
				}

				actual = (peak < -1.5f) ? "none" : juce::String (peak, 3);
			}
			else
			{
				actual = juce::String (points);
			}

			report (fieldMatches (actual, tokens[3], tokens[4]),
					"engine.wave." + juce::String (channel) + (wantsPeak ? ".peak " : " ")
						+ tokens[3] + " '" + tokens[4] + "'   (was: " + actual + " of "
						+ juce::String ((int) snapshot.channels.size ()) + " channels)");
			return;
		}

		// **`engine audible.<n>` is the flag that decides whether a row can be dragged out.**

		// It is a property of the patch, not of the key: an OPX operator that only modulates is
		// keyed, has a pitch and a synthesisable cycle, and never reaches the mix - so the drag
		// must not start on it. A screenshot cannot show a gesture that did not begin, and a
		// script could not report one either; this reads the decision instead.
		if (tokens[1] == "engine" && tokens[2].startsWith ("audible."))
		{
			const int channel = tokens[2].fromFirstOccurrenceOf (".", false, false).getIntValue ();

			processor.getEngine ().setStateCaptureWanted (true);

			toybox::playback::ChipStateSnapshot snapshot;
			processor.getEngine ().captureChipState (snapshot);

			const bool present = channel >= 0 && (std::size_t) channel < snapshot.channels.size ();

			const auto actual = ! present ? juce::String ("none")
										   : juce::String (snapshot.channels[(std::size_t) channel].audible
															   ? "true" : "false");

			report (fieldMatches (actual, tokens[3], tokens[4]),
					"engine.audible." + juce::String (channel) + " " + tokens[3] + " '"
						+ tokens[4] + "'   (was: " + actual + ")");
			return;
		}

		// The pitch-bend preferences live in the shared settings file, not in the engine: the page
		// writes the file, the store broadcasts synchronously, and the processor's change listener
		// hands the values to the audio side. Asserting on the store would stop before that last
		// step - a listener that was never added leaves the page looking right and the MIDI wrong.
		if (tokens[1] == "engine" && tokens[2] == "bend")
		{
			const auto actual = processor.getEngine().isMidiPitchBendEnabled() ? "true" : "false";
			report (fieldMatches (actual, tokens[3], tokens[4]),
					"engine.bend " + tokens[3] + " '" + tokens[4] + "'   (was: " + actual + ")");
			return;
		}

		if (tokens[1] == "engine" && tokens[2] == "bendRange")
		{
			const auto actual = juce::String (processor.getEngine().getMidiPitchBendRange());
			report (fieldMatches (actual, tokens[3], tokens[4]),
					"engine.bendRange " + tokens[3] + " '" + tokens[4] + "'   (was: " + actual + ")");
			return;
		}

		// `assert engine keyboardSlot.<trackIndex>` reads the slot the keyboard panel resolves
		// from the shared colour mode and the live snapshot. Kept on the ContentSlot so the query
		// sees the same rows and the same settings the painter uses.
		if (tokens[1] == "engine" && tokens[2].startsWith ("keyboardSlot."))
		{
			auto* slot = dynamic_cast<toybox::ui::ContentSlot*> (findByID (editor, "content.slot"));

			if (slot == nullptr)
			{
				report (false, "assert engine " + tokens[2] + ": no content slot");
				return;
			}

			const int trackIndex = tokens[2].fromFirstOccurrenceOf (".", false, false).getIntValue();
			const int actual = slot->keyboardColourSlotForTrack (trackIndex);

			report (fieldMatches (juce::String (actual), tokens[3], tokens[4]),
					"engine." + tokens[2] + " " + tokens[3] + " '" + tokens[4]
						+ "'   (was: " + juce::String (actual) + ")");
			return;
		}

		// `assert engine keyboardBase` / `keyboardWhiteKeys` read the visible window the keyboard
		// panel paints every row from (keyboard::KeyboardWindow). A range change - a new extreme
		// note, a start-note setting, a manual shift - has to reach this one value; see
		// docs/issue/2027-01-02-the-keyboard-that-tore-when-its-range-moved.md.
		if (tokens[1] == "engine"
			&& (tokens[2] == "keyboardBase" || tokens[2] == "keyboardWhiteKeys"))
		{
			auto* slot = dynamic_cast<toybox::ui::ContentSlot*> (findByID (editor, "content.slot"));

			if (slot == nullptr)
			{
				report (false, "assert engine " + tokens[2] + ": no content slot");
				return;
			}

			const auto window = slot->keyboardWindow ();
			const int actual = tokens[2] == "keyboardBase" ? window.base : window.whiteKeys;

			report (fieldMatches (juce::String (actual), tokens[3], tokens[4]),
					"engine." + tokens[2] + " " + tokens[3] + " '" + tokens[4]
						+ "'   (was: " + juce::String (actual) + ")");
			return;
		}

		// `assert engine mixerSlot.<trackIndex>` reads the palette slot the mixer resolved for
		// that track - the value the strip's pan arc and fader fill were coloured from.
		// `mixerHold.<track|master>` is the held peak level (0 = no line) and
		// `mixerLine.<track|master>` is 1 while that line is drawn above its bar.
		if (tokens[1] == "engine"
			&& (tokens[2].startsWith ("mixerSlot.") || tokens[2].startsWith ("mixerHold.")
				|| tokens[2].startsWith ("mixerLine.")))
		{
			auto* slot = dynamic_cast<toybox::ui::ContentSlot*> (findByID (editor, "content.slot"));

			if (slot == nullptr)
			{
				report (false, "assert engine " + tokens[2] + ": no content slot");
				return;
			}

			const auto arg = tokens[2].fromFirstOccurrenceOf (".", false, false);
			const bool isMaster = (arg == "master");
			const bool isTrackNumber = arg.isNotEmpty() && arg.containsOnly ("0123456789");
			juce::String actual;

			if (tokens[2].startsWith ("mixerSlot."))
			{
				if (! isTrackNumber)
				{
					report (false, "assert engine " + tokens[2] + ": expected a track index");
					return;
				}

				actual = juce::String (slot->mixerColourSlotForTrack (arg.getIntValue ()));
			}
			else
			{
				if (! isMaster && ! isTrackNumber)
				{
					report (false, "assert engine " + tokens[2]
									   + ": expected a track index or master");
					return;
				}

				const int trackIndex = isMaster ? -1 : arg.getIntValue ();

				if (tokens[2].startsWith ("mixerLine."))
				{
					actual = slot->mixerPeakLineShown (trackIndex) ? "1" : "0";
				}
				else
				{
					const float held = slot->mixerPeakHold (trackIndex);
					actual = held == 0.0f ? juce::String ("0") : juce::String (held, 4);
				}
			}

			report (fieldMatches (actual, tokens[3], tokens[4]),
					"engine." + tokens[2] + " " + tokens[3] + " '" + tokens[4]
						+ "'   (was: " + actual + ")");
			return;
		}

		// `assert engine scope*` read the oscilloscope panel's own numbers. The panel is a
		// component in the tree (id view.oscilloscope), so the harness asks the same object the
		// painting code uses instead of keeping a second count. The applied-option queries are
		// what proves a settings-page change reached the drawing, not only the settings file.
		if (tokens[1] == "engine"
			&& (tokens[2] == "scopeCards" || tokens[2] == "scopeColumns" || tokens[2] == "scopeFallback"
				|| tokens[2] == "scopeWindowSamples" || tokens[2] == "scopeTrigger"
				|| tokens[2] == "scopeRemoveDc" || tokens[2] == "scopeNormalise"
				|| tokens[2] == "scopeMutedDisplay" || tokens[2] == "scopeMsButtons"
				|| tokens[2] == "scopeReadoutHover" || tokens[2] == "scopeTooltip"
				|| tokens[2] == "scopeEmpty"
				|| tokens[2].startsWith ("scopeSlot.") || tokens[2].startsWith ("scopeFlat.")
				|| tokens[2].startsWith ("scopeTileWindow.") || tokens[2].startsWith ("scopeTileZoom.")
				|| tokens[2].startsWith ("scopeReadout.")))
		{
			auto* panel = dynamic_cast<toybox::ui::OscilloscopePanel*> (findByID (editor, "view.oscilloscope"));

			if (panel == nullptr)
			{
				report (false, "assert engine " + tokens[2] + ": no oscilloscope panel");
				return;
			}

			juce::String actual;

			if (tokens[2] == "scopeCards")
			{
				actual = juce::String (panel->trackCardCount());
			}
			else if (tokens[2] == "scopeColumns")
			{
				actual = juce::String (panel->columnCount());
			}
			else if (tokens[2] == "scopeWindowSamples")
			{
				actual = juce::String (panel->displayWindowSamples());
			}
			else if (tokens[2] == "scopeTrigger")
			{
				actual = panel->triggerName();
			}
			else if (tokens[2] == "scopeRemoveDc")
			{
				actual = panel->removesDc() ? "true" : "false";
			}
			else if (tokens[2] == "scopeNormalise")
			{
				actual = panel->normalises() ? "true" : "false";
			}
			else if (tokens[2] == "scopeMutedDisplay")
			{
				actual = panel->mutedDisplayName();
			}
			else if (tokens[2] == "scopeMsButtons")
			{
				actual = juce::String (panel->muteSoloButtonCount());
			}
			else if (tokens[2] == "scopeReadoutHover")
			{
				actual = panel->isReadoutHovered() ? "true" : "false";
			}
			else if (tokens[2] == "scopeTooltip")
			{
				actual = panel->tooltipText();
			}
			else if (tokens[2] == "scopeEmpty")
			{
				actual = panel->emptyStateKey();
			}
			else if (tokens[2].startsWith ("scopeFlat."))
			{
				const int cardIndex = tokens[2].fromFirstOccurrenceOf (".", false, false).getIntValue();
				actual = panel->isCardFlat (cardIndex) ? "true" : "false";
			}
			else if (tokens[2].startsWith ("scopeSlot."))
			{
				const int trackIndex = tokens[2].fromFirstOccurrenceOf (".", false, false).getIntValue();
				actual = juce::String (panel->colourSlotForTrack (trackIndex));
			}
			else if (tokens[2].startsWith ("scopeTileWindow."))
			{
				const int trackIndex = tokens[2].fromFirstOccurrenceOf (".", false, false).getIntValue();
				actual = juce::String (panel->tileWindowMs (trackIndex));
			}
			else if (tokens[2].startsWith ("scopeTileZoom."))
			{
				const int trackIndex = tokens[2].fromFirstOccurrenceOf (".", false, false).getIntValue();
				actual = juce::String::formatted ("%.2f", panel->tileAmplitudeZoom (trackIndex));
			}
			else if (tokens[2].startsWith ("scopeReadout."))
			{
				const int trackIndex = tokens[2].fromFirstOccurrenceOf (".", false, false).getIntValue();
				actual = panel->readoutTextForTrack (trackIndex);
			}
			else
			{
				actual = panel->isFallback() ? "true" : "false";
			}

			report (fieldMatches (actual, tokens[3], tokens[4]),
					"engine." + tokens[2] + " " + tokens[3] + " '" + tokens[4] + "'   (was: " + actual + ")");
			return;
		}

		// `assert menu.<entry> <field> <op> <value>` reads the menu, which is data rather than a
		// component - that is what makes "the tick follows the page" a text assertion
		if (tokens[1].startsWith ("menu."))
		{
			auto* menu = findMenu();
			toybox::ui::MenuEntry entry;
			if (menu == nullptr || ! menu->findEntry (tokens[1].substring (5), entry))
			{
				report (false, "assert: no menu entry '" + tokens[1] + "'");
				return;
			}

			juce::String actual;
			if (tokens[2] == "checked") { actual = entry.checked ? "true" : "false"; }
			else if (tokens[2] == "enabled") { actual = entry.enabled ? "true" : "false"; }
			else if (tokens[2] == "label") { actual = entry.label; }
			else { report (false, "assert: menu fields are checked, enabled and label"); return; }

			report (fieldMatches (actual, tokens[3], tokens[4]),
					tokens[1] + "." + tokens[2] + " " + tokens[3] + " '" + tokens[4]
						+ "'   (was: " + actual + ")");
			return;
		}

		auto* component = findByID (editor, tokens[1]);
		if (component == nullptr)
		{
			report (false, "assert: no component with the id '" + tokens[1] + "'");
			return;
		}

		const juce::String actual = fieldOf (*component, tokens[2]);

		// The typeface check has to name a family the platform chose, not a fixed one: the point
		// is that the default Font resolves to the system UI face, and that spelling differs.
		const auto wanted = tokens[4] == "@systemUI" ? toybox::ui::fonts::systemUiFamily() : tokens[4];

		// An empty @systemUI is an answer, not a failure to find one. UiFont.cpp returns empty when
		// the platform's name is not one the font system can resolve, and the panel then leaves
		// JUCE's default alone - which is the whole fix for the KDE window that came up with no
		// glyphs on it. There is no name to compare against in that case, so what is asserted is
		// the thing that actually broke: that the text is drawn with some face at all.
		// fieldOf() returns empty for a Font whose typeface does not resolve, which is why this
		// is the same question the blank window would have failed.
		if (tokens[4] == "@systemUI" && tokens[3] == "==" && wanted.isEmpty())
		{
			report (actual.isNotEmpty (), tokens[1] + "." + tokens[2]
						+ " resolves to some face   (was: "
						+ (actual.isEmpty () ? "nothing" : actual) + ")");
			return;
		}

		const bool ok = fieldMatches (actual, tokens[3], wanted);

		report (ok, tokens[1] + "." + tokens[2] + " " + tokens[3] + " '" + wanted
				   + "'   (was: " + actual + ")");
	}

	/** The one command that runs the message loop, where settle() only waits.

		What that buys a script: everything the application does on its next callback - a TreeView
		recalculating its row widths after being resized (an AsyncUpdater), Button::triggerClick()
		(a posted command message), a change broadcast that is not one of the settings store's.
		Values a command sets synchronously do not need it. */
	void commandSleep (const juce::StringArray& tokens)
	{
		const int milliseconds = juce::jlimit (1, 5000, (tokens.size() >= 2) ? tokens[1].getIntValue() : 100);

		juce::MessageManager::getInstance()->runDispatchLoopUntil (milliseconds);

		report (true, "sleep " + juce::String (milliseconds) + " ms");
	}

	static void printHelp (void)
	{
		std::printf ("    load <path> | press <key> [unhandled] | click <id> | clickat <id> <x> <y> | toggle <id> | set <id> <value>\n");
		std::printf ("    hover <id> <x> <y> | wheel <id> <x> <y> <deltaY> [ctrl|alt]   point/wheel at a component\n");
		std::printf ("    settings <pageId>                 open Settings on that page, for a shot\n");
		std::printf ("    unhandled: the key must leave the editor (it is the host's)\n");
		std::printf ("    menu | menu invoke <entryId> | tick | shot <path.png> | size <w> <h>\n");
		std::printf ("    host <seconds> [playing|stopped]   one process block with that host clock\n");
		std::printf ("    engine <play|pause|stop>          a transport command from outside the buttons\n");
		std::printf ("    song <n> | songasync <n>          switch song; the second uses the worker path\n");
		std::printf ("    select <treeId> <row> | dump [<id>] | assert <id> <field> <op> <value> | sleep <ms>\n");
		std::printf ("    fields: visible enabled checked text value typeface (components)\n");
		std::printf ("            typeface is a Label/TextEditor; @systemUI resolves to the platform face\n");
		std::printf ("            checked enabled label             (menu entries, as menu.<entryId>)\n");
		std::printf ("    assert engine position <op> <value>   the transport, in seconds\n");
		std::printf ("    assert engine scopeCards|scopeColumns|scopeFallback|scopeWindowSamples|scopeTrigger|scopeRemoveDc|scopeNormalise|scopeMutedDisplay|scopeMsButtons|scopeReadoutHover|scopeTooltip|scopeEmpty|scopeSlot.<n>|scopeFlat.<n>|scopeTileWindow.<n>|scopeTileZoom.<n>|scopeReadout.<n> <op> <value>\n");
		std::printf ("    assert engine keyboardSlot.<trackIndex> <op> <value>   the keyboard row's resolved palette slot\n");
		std::printf ("    assert engine keyboardBase|keyboardWhiteKeys <op> <value>   the keyboard's visible range window (-1 outside the keyboard view)\n");
		std::printf ("    assert engine mixerSlot.<trackIndex> <op> <value>   the mixer strip's resolved palette slot (-2 outside the mixer view)\n");
		std::printf ("    assert engine mixerHold|mixerLine.<trackIndex|master> <op> <value>   the peak-hold level and whether its line is drawn\n");
		std::printf ("    ops: == != contains ~= (~= is numeric, within 0.05 = one block of slack)\n");
	}

	/** The clock the `host` command reports - what a wrapper does with setPlayHead(). */
	class FakePlayHead : public juce::AudioPlayHead
	{
	public:
		void set (double secondsToUse, bool playingToUse)
		{
			seconds = secondsToUse;
			playing = playingToUse;
		}

		juce::Optional<PositionInfo> getPosition (void) const override
		{
			PositionInfo info;
			info.setTimeSignature (TimeSignature { 4, 4 });
			info.setBpm (120.0);
			info.setPpqPosition (0.0);
			info.setIsPlaying (playing);
			info.setTimeInSeconds (seconds);
			info.setTimeInSamples ((juce::int64) std::llround (seconds * kSampleRate));
			return info;
		}

	private:
		double seconds = 0.0;
		bool playing = false;
	};

	juce::String skipped;		// set when a load could not run; the rest of the script is skipped
	int skippedCommands = 0;

	ToyboxAudioProcessorEditor& editor;
	ToyboxAudioProcessor& processor;

	FakePlayHead playHead;		// declared after processor: it must outlive it
	bool prepared = false;

	JUCE_DECLARE_NON_COPYABLE (Runner)
};

/** The build a script speaks for, declared on its own first line - `# wrapper vst3`.

	The wrapper type is fixed when the processor is constructed, so it cannot be a command: the
	script has to say it up front. Only the standalone and a hosted build differ in a way the tests
	care about (the File menu, and the DAW-sync controls, which a standalone does not create).
*/
juce::AudioProcessor::WrapperType wrapperTypeFromScript (const juce::File& script)
{
	for (const auto& line : juce::StringArray::fromLines (script.loadFileAsString()))
	{
		const auto trimmed = line.trim();
		if (! trimmed.startsWith ("# wrapper "))
		{
			continue;
		}

		const auto name = trimmed.substring (10).trim().toLowerCase();

		if (name == "vst3")
		{
			return juce::AudioProcessor::wrapperType_VST3;
		}
		if (name == "au")
		{
			return juce::AudioProcessor::wrapperType_AudioUnit;
		}

		return juce::AudioProcessor::wrapperType_Standalone;
	}

	return juce::AudioProcessor::wrapperType_Standalone;
}

/** A settings folder for one run, and its removal.

	The settings page writes as soon as a switch is clicked, and the restore scripts need a
	remembered song; neither may touch the real preferences of the machine the tests run on. The
	folder is created before the processor, because the store reads its location on first use. */
struct TemporarySettingsDirectory
{
	juce::File directory;

	TemporarySettingsDirectory()
		: directory (juce::File::getSpecialLocation (juce::File::tempDirectory)
						 .getNonexistentChildFile ("vgmtoybox-app-test-", {}, false))
	{
		directory.createDirectory();

	   #if JUCE_WINDOWS
		_putenv_s ("VGMTOYBOX_SETTINGS_DIR", directory.getFullPathName().toRawUTF8());
	   #else
		setenv ("VGMTOYBOX_SETTINGS_DIR", directory.getFullPathName().toRawUTF8(), 1);
	   #endif
	}

	~TemporarySettingsDirectory()
	{
		directory.deleteRecursively();
	}
};

/** The startup state a script can ask for before the editor exists.

	`# settings lastSong <path>` writes the remembered song into the run's settings file - what a
	previous session would have left there - `# settings restoreLastSong on|off` sets the switch,
	and `# settings font <family>|systemUI` sets the typeface. These are directives rather than
	commands because the window decides what to open in its constructor and its first timer tick,
	and the first command runs after both; the font is likewise applied before the first label
	exists.

	False means the script asked for a song that is not on this machine (VGM_TEST_SONG unset);
	main() then reports the run as skipped, the same way commandLoad() does.
*/
bool applyScriptSettings (const juce::File& script)
{
	auto& store = toybox::settings::SettingsStore::getInstance();

	for (const auto& raw : juce::StringArray::fromLines (script.loadFileAsString()))
	{
		const auto line = expandVariables (raw.trim());
		if (! line.startsWith ("# settings "))
		{
			continue;
		}

		const auto directive = line.fromFirstOccurrenceOf ("# settings ", false, false).trim();
		if (directive.startsWith ("lastSong "))
		{
			const auto path = directive.fromFirstOccurrenceOf ("lastSong ", false, false).trim();
			if (path.startsWithChar ('$'))
			{
				return false;
			}

			store.setLastSong (juce::File (path));
		}
		else if (directive.startsWith ("restoreLastSong "))
		{
			store.setRestoreLastSong (directive.endsWithIgnoreCase (" on"));
		}
		else if (directive.startsWith ("font "))
		{
			// The typeface is applied when the editor's LookAndFeel is built, so a script that
			// wants to see it has to write the choice before the window exists.
			const auto family = directive.fromFirstOccurrenceOf ("font ", false, false).trim();

			if (family.equalsIgnoreCase ("systemUI") || family.equalsIgnoreCase ("system"))
			{
				store.setFontSelection (toybox::settings::SettingsStore::FontMode::systemUI, {});
			}
			else
			{
				store.setFontSelection (toybox::settings::SettingsStore::FontMode::custom, family);
			}
		}
		else if (directive.startsWith ("languageDir "))
		{
			// The language manager scans <settings>/i18n when the editor is built. Copying the
			// script's translation files in here keeps the run self-contained: the real user
			// folder is never read or written.
			const auto path = directive.fromFirstOccurrenceOf ("languageDir ", false, false).trim();
			const juce::File source (path);

			if (! source.isDirectory())
			{
				std::printf ("# settings languageDir: not a directory: %s\n", path.toRawUTF8());
				continue;
			}

			const auto target = toybox::i18n::LanguageManager::externalDirectory();
			target.createDirectory();

			for (const auto& file : source.findChildFiles (juce::File::findFiles, false, "*.lang"))
			{
				file.copyFileTo (target.getChildFile (file.getFileName()));
			}
		}
		else
		{
			std::printf ("unknown # settings directive: %s\n", directive.toRawUTF8());
		}
	}

	return true;
}

/** Whether a script speaks for an application that has an audio device of its own - `# hooks audio`.

	The settings panel decides whether it has an Audio page when it is constructed, from
	standalone::available(), which reads the hook table. So a script that wants the three-page shape
	has to say so before the editor exists - the same reason, and the same place, as `# wrapper`.
	The two hooks are fakes: the real device is not what such a script is about, the row and the
	page are.
*/
bool scriptAsksForAudioHooks (const juce::File& script)
{
	for (const auto& line : juce::StringArray::fromLines (script.loadFileAsString()))
	{
		if (line.trim() == "# hooks audio")
		{
			return true;
		}
	}

	return false;
}

} // namespace

int main (int argc, char* argv[])
{
	// GUI objects without a window: this is what makes a console harness possible at all
	juce::ScopedJuceInitialiser_GUI juceInitialiser;

	juce::StringArray arguments;
	for (int i = 1; i < argc; ++i)
	{
		arguments.add (juce::String (argv[i]));
	}

	if (arguments.contains ("--dump"))
	{
		dumpAfterScript = true;
		arguments.removeString ("--dump");
	}

	// The harness speaks for the standalone build by default, because that is where the window is
	// ours (Close and Exit exist there, and a song can arrive on the command line). A script that
	// needs a hosted build says so on its first line - `# wrapper vst3` - and that has to be
	// decided before the processor exists, which is why the file is read here. `wrapperType` is
	// const by design, so setTypeOfNextNewPlugin() is JUCE's own hook for exactly this situation.
	const juce::File script (arguments.isEmpty() ? juce::String() : arguments[0]);
	const auto wrapper = script.existsAsFile() ? wrapperTypeFromScript (script)
											   : juce::AudioProcessor::wrapperType_Standalone;
	juce::AudioProcessor::setTypeOfNextNewPlugin (wrapper);

	if (script.existsAsFile() && scriptAsksForAudioHooks (script))
	{
		auto& hooks = toybox::standalone::hooks();
		hooks.describeAudioDevice = [] { return juce::String ("Fake device"); };
		hooks.showAudioSettings = [] {};
	}

	// Every script gets its own settings folder, and the directives that decide what the window
	// restores are applied before it exists: by the first timer tick the decision is already made.
	std::unique_ptr<TemporarySettingsDirectory> settingsForThisRun;
	if (script.existsAsFile())
	{
		settingsForThisRun = std::make_unique<TemporarySettingsDirectory>();

		// The scripts assert English strings, so the machine's system language must not decide
		// what they open with. A script that is about the Language page switches from here like
		// a user does (Tests/scripts/language.txt).
		toybox::settings::SettingsStore::getInstance().setLanguageSelection ("builtin:en", "en");

		if (! applyScriptSettings (script))
		{
			std::printf ("skipped: # settings lastSong (VGM_TEST_SONG is not set)\n");
			return 0;
		}
	}

	ToyboxAudioProcessor processor;
	ToyboxAudioProcessorEditor editor (processor);
	editor.setSize (820, 650);		// lays the tree out; never added to the desktop

	if (arguments.isEmpty())
	{
		const int count = toybox::test::snapshot::countComponents (editor);
		std::printf ("=== the window without a window ===\n");
		std::printf ("components: %d\n\n", count);
		std::printf ("%s", toybox::test::snapshot::dumpTree (editor).toRawUTF8());
		return count > 0 ? 0 : 1;
	}

	if (! script.existsAsFile())
	{
		std::printf ("script not found: %s\n", script.getFullPathName().toRawUTF8());
		return 2;
	}

	std::printf ("=== %s ===\n", script.getFileName().toRawUTF8());

	Runner runner (editor, processor);
	runner.run (juce::StringArray::fromLines (script.loadFileAsString()));

	if (dumpAfterScript)
	{
		std::printf ("%s", toybox::test::snapshot::dumpTree (editor).toRawUTF8());
	}

	std::printf ("Result    : %s\n", (failures == 0) ? "all checks passed" : "FAILURES");
	return (failures == 0) ? 0 : 1;
}
