#include "KeyboardLayout.h"

namespace toybox::ui
{

int octaveShiftForMiddleC (int middleCOctave)
{
	return 5 - juce::jlimit (2, 5, middleCOctave);
}

juce::String midiNoteName (int note, int octaveShift)
{
	static const char* const names[] = { "C", "C#", "D", "D#", "E", "F",
										 "F#", "G", "G#", "A", "A#", "B" };

	if (note < 0)
	{
		return "-";
	}

	return juce::String (names[note % 12]) + juce::String (note / 12 - octaveShift);
}

int midiNoteFromName (const juce::String& name, int octaveShift)
{
	static const char* const sharps[] = { "C", "C#", "D", "D#", "E", "F",
										  "F#", "G", "G#", "A", "A#", "B" };
	static const char* const flats[] = { "C", "DB", "D", "EB", "E", "F",
										 "GB", "G", "AB", "A", "BB", "B" };

	// Upper case throughout: `db4` and `DB4` are the same note, and nobody types the case on purpose.
	const auto text = name.trim ().toUpperCase ();

	if (text.isEmpty ())
	{
		return -1;
	}

	// The octave is the trailing run of digits, with room for a minus sign - a keyboard starts at A0,
	// but the parser should not be the thing that decides that.
	int split = text.length ();

	while (split > 0 && (text[split - 1] >= '0' && text[split - 1] <= '9'))
	{
		--split;
	}

	if (split > 0 && text[split - 1] == '-')
	{
		--split;
	}

	if (split == 0 || split == text.length ())
	{
		return -1;		// no note, or no octave
	}

	const auto notePart = text.substring (0, split);
	const int octave = text.substring (split).getIntValue ();

	for (int index = 0; index < 12; ++index)
	{
		if (notePart == sharps[index] || notePart == flats[index])
		{
			return (octave + octaveShift) * 12 + index;
		}
	}

	return -1;
}

namespace keyboard
{

int octaveFloor (int note)
{
	return note - ((note % 12) + 12) % 12;
}

int noteForWhite (int base, int k)
{
	static const int offsets[7] = { 0, 2, 4, 5, 7, 9, 11 };
	return base + (k / 7) * 12 + offsets[k % 7];
}

namespace
{
	/** Two octaves, however narrow the window gets. */
	constexpr int minWhiteKeys = 14;

	/** Below this a key is a smudge rather than a key; the count gives way instead. */
	constexpr float minKeyWidth = 10.0f;

	int whiteKeysFor (int widthPixels)
	{
		return juce::jmax (minWhiteKeys, juce::roundToInt ((float) widthPixels / (float) whiteKeyWidth));
	}
}

int octavesFor (int widthPixels)
{
	return juce::jmax (2, whiteKeysFor (widthPixels) / 7);
}

int baseNoteFor (int widthPixels, const KeyboardRangeRequest& request)
{
	if (request.startNoteSetting >= 0)
	{
		return request.startNoteSetting;
	}

	if (request.manualBase >= 0)
	{
		return request.manualBase;
	}

	if (request.observedMin < 0)
	{
		return 36;		// C2 until the song has played something
	}

	const int octavesVisible = octavesFor (widthPixels);
	const int low = octaveFloor (request.observedMin);

	if (request.observedMax - low < octavesVisible * 12)
	{
		return juce::jlimit (firstMusicalNote, lastMusicalNote - 12, low);
	}

	// The music is wider than the window. Centre on its median so both edges run out at
	// roughly the same time, rather than pinning the lowest note and losing the top half.
	const int mid = (request.observedMin + request.observedMax) / 2;

	return juce::jlimit (firstMusicalNote, lastMusicalNote - octavesVisible * 12,
						 octaveFloor (mid) - (octavesVisible / 2) * 12);
}

KeyboardWindow windowForBase (int widthPixels, int base)
{
	jassert (base >= firstMusicalNote && base <= lastMusicalNote && base % 12 == 0);

	KeyboardWindow window;

	const int wanted = whiteKeysFor (widthPixels);

	window.keyWidth = juce::jmax (minKeyWidth, (float) widthPixels / (float) wanted);
	window.whiteKeys = wanted;
	window.base = base;

	// Nothing above the top of the range can light, so the keys stop there; the block is then
	// centred by the caller, because a keyboard that ended early and hugged the left edge looked
	// like it had been cut.
	//
	// The octave formula overcounts the last, partial octave - it always adds seven - so the count
	// is then trimmed until the last key is a note that exists. Without this a window could
	// describe C9, which the panel silently skipped at draw time: the invariant belongs here,
	// where it can be asserted, rather than in a `continue` inside a paint loop.
	const int whiteByRange = ((lastMusicalNote - window.base) / 12) * 7 + 7;
	window.whiteKeys = juce::jmin (window.whiteKeys, whiteByRange);

	while (window.whiteKeys > 1 && noteForWhite (window.base, window.whiteKeys - 1) > lastMusicalNote)
	{
		--window.whiteKeys;
	}

	window.lastNote = noteForWhite (window.base, window.whiteKeys - 1);

	return window;
}

KeyboardWindow windowFor (int widthPixels, const KeyboardRangeRequest& request)
{
	return windowForBase (widthPixels, baseNoteFor (widthPixels, request));
}

bool canShift (const KeyboardWindow& window, int direction)
{
	if (direction > 0)
	{
		const int candidate = window.base + 12;

		if (candidate > lastMusicalNote)
		{
			return false;
		}

		const int whiteByRange = ((lastMusicalNote - candidate) / 12) * 7 + 7;
		return whiteByRange >= window.whiteKeys;
	}

	return window.base - 12 >= firstMusicalNote;
}

} // namespace keyboard

} // namespace toybox::ui
