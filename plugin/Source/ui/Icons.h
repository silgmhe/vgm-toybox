#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace toybox::ui
{

/** The "repeat" glyph (a ring with an arrow head on the top and the bottom edge).

	Shared between IconButton (the loop toggle), the loop point marker above the position
	slider and the drop hint area. */
void drawRepeatGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** The "play from here" glyph (a bar followed by a right-pointing triangle) of the playback
	start cursor above the position slider. */
void drawPlayStartGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** The "mixer" glyph (three vertical faders with their knobs at different heights) of the
	mixer card's on/off toggle. */
void drawSlidersGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** The "spread outputs" glyph: one bus on the left fanning out into several output buses. */
void drawSpreadOutputsGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** The "send to master" glyph: several tracks on the left converging into one bus on the right. */
void drawMergeToMasterGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** The "remove DC" glyph: a flat line that curves up and levels off - the shape of a high pass,
	which is what the button switches on. */
void drawDcBlockGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** The "linked to the host" glyph: two interlocking chain links, of the DAW sync toggle. */
void drawSyncGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** The "cue marker" glyph: a flag on a pole - the cue point the song starts at. */
void drawCueGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** The "settings" glyph: a gear with eight rounded teeth and a central ring, following the
	reference silhouette in `assets/icon/settings-svgrepo-com.svg`. Drawn for the oscilloscope
	card's only header button, which opens the settings panel on the oscilloscope page. */
void drawSettingsGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** The "melodic channel" glyph: a small piano keyboard (four white keys, two black ones).

	Used next to MIDI channels whose notes carry the pitch the chip plays, as opposed to the
	sample glyph below. */
void drawMelodyGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** The "one-shot" glyph: a sample waveform - one attack, then a decaying burst.

	Used next to MIDI channels that only send a fixed trigger note (ADPCM, DAC, noise): the
	shape says "a sample is playing", not "a pitch is playing". */
void drawSampleGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** A drum: the sample voices answer with a note but they are percussion, and the keyboard-and-
	burst pair this replaced was unreadable at the ten pixels a strip badge allows. */
void drawDrumGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** The MIDI mark: the DIN ring, its five contacts and the alignment notch. */
void drawMidiGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour);

/** The MIDI mark as an image, for popup menu items (juce::PopupMenu takes an image, not a
	Graphics call). `pixels` is the raster size: pass four times the drawn size, the menu scales
	it into its icon column. */
juce::Image midiGlyphImage (int pixels, juce::Colour colour);

/** The three MIDI channeling schemes, as the mixer card's buttons draw them.

	Each is **the DIN mark with an overlay on its bottom-right corner**: the mark says which protocol,
	the overlay says what happens to the signal (the audio cluster's fan-out, its merge, or the
	prohibited ring). The overlay is drawn on top, so `backdrop` - the button's own face colour - is
	padded underneath it; without that, two sets of thin lines in one colour read as a tangle.
*/
void drawMidiSequentialGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour,
							  juce::Colour backdrop);
void drawMidiAllToOneGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour,
							juce::Colour backdrop);
void drawMidiOffGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour,
					   juce::Colour backdrop);

} // namespace toybox::ui
