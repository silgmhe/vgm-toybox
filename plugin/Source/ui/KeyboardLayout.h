#pragma once

#include <juce_core/juce_core.h>

namespace toybox::ui
{

// --- naming ---------------------------------------------------------------------------------
// MIDI 60 is called C3, C4 or C5 depending on who you ask, and the settings page has the answer.
// These two functions are the only place that decides, so a lit key, the note column, an octave
// label and the settings page's own combo cannot disagree.

/** 5 minus the octave number the user gave middle C: C4 gives 1 (the international convention,
	C3 gives 2 (FL Studio and Yamaha, which is where this project starts). */
int octaveShiftForMiddleC (int middleCOctave);

/** "C#3", "G8", "C-2" - or "-" for a channel that is not sounding. */
juce::String midiNoteName (int note, int octaveShift);

/** **The note a name means**, the inverse of `midiNoteName` - or -1 if it is not a name at all.

	Accepts sharps and flats (`C#4`, `Db4`) because a keyboard player reads both, and takes the same
	`octaveShift` as the forward direction: which octave is called 4 is a setting, and a conversion
	that ignored it would name one note and parse another.

	The parser is deliberately the other half of the printer rather than a general MIDI-name library:
	`midiNoteName` writes `name + (note / 12 - shift)`, and this reads exactly that back.
*/
int midiNoteFromName (const juce::String& name, int octaveShift);

// --- the keyboard's arithmetic ---------------------------------------------------------------
namespace keyboard
{

/** The whole MIDI range. What those notes are called is the section above; the range is fixed. */
constexpr int firstMusicalNote = 0;
constexpr int lastMusicalNote = 127;

/** Nominal width of a white key. The real width is derived from how many fit the column. */
constexpr int whiteKeyWidth = 20;

/** Rounds down to the C at or below `note`; works below zero, which C-2 needs. */
int octaveFloor (int note);

/** The note of the k-th white key counted from `base`, which is itself a C. */
int noteForWhite (int base, int k);

/** **The visible window onto the fixed 128-note instrument.**

	The keyboard is one fixed instrument from MIDI 0 to 127; what a row shows is a contiguous
	window of it, shared by every row so the same note sits at the same x everywhere. A value
	rather than panel state so the window can be computed once, compared for change and painted
	without side effects (docs/issue/2027-01-02-the-keyboard-that-tore-when-its-range-moved.md).
*/
struct KeyboardWindow
{
	int base = 36;						// lowest note drawn (always a C)
	int whiteKeys = 28;
	float keyWidth = (float) whiteKeyWidth;
	int lastNote = 83;

	/** Exact on purpose: the fields are derived from the same integer inputs, so two equal
		requests compute bit-identical floats. */
	bool operator== (const KeyboardWindow& other) const
	{
		return base == other.base && whiteKeys == other.whiteKeys
			&& keyWidth == other.keyWidth && lastNote == other.lastNote;
	}

	bool operator!= (const KeyboardWindow& other) const { return ! (*this == other); }
};

/** How many octaves a column of `widthPixels` is worth, before the musical range clamps it. */
int octavesFor (int widthPixels);

/** The inputs that decide where the visible window starts, in priority order.

	`startNoteSetting >= 0` (the settings page named a note) wins over `manualBase >= 0` (the user
	panned this song), which wins over the song's own observed range; with no input at all the
	window starts at C2 (36).
*/
struct KeyboardRangeRequest
{
	int startNoteSetting = -1;
	int manualBase = -1;
	int observedMin = -1;
	int observedMax = -1;
};

/** The octave-aligned note a column of `widthPixels` starts at for `request`, before the top of
	the MIDI range trims the window. */
int baseNoteFor (int widthPixels, const KeyboardRangeRequest& request);

/** The window a column of `widthPixels` shows when it starts at `base`.

	`base` must be an octave-aligned note in `firstMusicalNote..lastMusicalNote` (asserted); the
	panel's callers keep it so through KeyboardRangeRequest, and the test loops every octave from
	C-2 to C8. The count of keys is rounded to the nearest, and the width derived from it, so the
	keyboard fills the column at every window width instead of changing a whole key at a time.
	Nothing above `lastMusicalNote` is ever drawn: the key count is clamped to the notes that
	exist, so every white key in `0..whiteKeys-1` is at most `lastNote`.
*/
KeyboardWindow windowForBase (int widthPixels, int base);

/** The window the keyboard shows for `request`: the single answer both the painter and the
	header read. */
KeyboardWindow windowFor (int widthPixels, const KeyboardRangeRequest& request);

/** Whether the window can move by an octave without losing keys off the far end.

	A shift that runs the block into the top of the range makes it shorter, which is why the right
	arrow used to move the window and shrink the keyboard at the same time.
*/
bool canShift (const KeyboardWindow& window, int direction);

} // namespace keyboard

} // namespace toybox::ui
