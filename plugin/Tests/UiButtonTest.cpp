/*
	The button paint test - it renders button faces into images and checks the invariants
	docs/desgin/ui-button-design.md promises.

	The light theme draws white faces on white cards, so "does this button float?" cannot be
	answered by asking an API for a colour: the answer only exists in the pixels (the shadow, the
	hairline, the accent ring). That is also why this is a test of its own - "the shadow
	disappeared" is obvious in an image and invisible in a build log.

	Checks: the card background, the hairline edge, the rounded corner, the shadow below the face,
	that pressing shrinks that shadow, that a toggled face is filled with the accent colour, that a
	disabled face reads as inactive, that focus draws the accent ring, that a toggled prominent
	button gets the card-painted glow (and that the repaint area the card is told to use covers
	it), and that a real IconButton paints its own shadow inside its own bounds.

	It also covers the mixer's MIDI marks, which are the one place in this UI where a wrong shape
	is invisible in the build log and obvious to the user: the three glyphs have to be distinct,
	they have to stay inside the area they are given, the keyboard has to be top-heavy (its black
	keys) and the sample left-heavy (its attack) - and the selector's popup has to carry the MIDI
	mark on every channel entry, not just on the first.

	It links ui/ButtonPaint.h, ui/IconButton.cpp and ui/Icons.cpp - no engine, no libvgm.

	Run: <build dir>/plugin/vgm_ui_test
*/

#include <cmath>
#include <cstdio>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Standalone/TitleBar.h"
#include "ui/ButtonPaint.h"
#include "ui/ChannelGlyphs.h"
#include "ui/ChannelNameLayout.h"
#include "ui/ComboPopup.h"
#include "ui/ContentSlot.h"
#include "ui/KeyboardLayout.h"
#include "ui/KeyboardRowPaint.h"
#include "ui/IconButton.h"
#include "ui/Icons.h"
#include "ui/MeterPeak.h"
#include "ui/MidiMenu.h"
#include "ui/MixerStripColour.h"
#include "ui/RotaryArc.h"
#include "ui/ScopeLayout.h"
#include "ui/SyncedComboBox.h"
#include "ui/Theme.h"
#include "ui/ToyboxLookAndFeel.h"

#include "TestSettings.h"
#include "TestSupport.h"

namespace
{
	using namespace toybox::ui;

	// --- the test image: a card with room around the control for its shadow and focus ring ------

	constexpr int kImageWidth = 72;
	constexpr int kImageHeight = 56;
	constexpr int kControlX = 20;
	constexpr int kControlY = 10;
	constexpr int kControlSize = 34;			// what the transport buttons use

	// The face is the control inset by the shadow room (buttonFaceShape), so these follow from
	// the constants above - and would follow a change of buttonShadowInset, which is the point.
	constexpr int kFaceLeft = kControlX + 2;
	constexpr int kFaceTop = kControlY + 2;
	constexpr int kFaceSize = kControlSize - 4;
	constexpr int kFaceCentreX = kFaceLeft + kFaceSize / 2;
	constexpr int kFaceCentreY = kFaceTop + kFaceSize / 2;
	constexpr int kBelowFaceY = kFaceTop + kFaceSize;		// the first row under the face
	constexpr int kBackgroundX = 3;
	constexpr int kBackgroundY = 52;

	juce::Rectangle<float> controlBounds (void)
	{
		return { (float) kControlX, (float) kControlY, (float) kControlSize, (float) kControlSize };
	}

	float brightnessAt (const juce::Image& image, int x, int y)
	{
		return image.getPixelAt (x, y).getPerceivedBrightness ();
	}

	juce::Image renderFace (const ButtonFace& face)
	{
		juce::Image image (juce::Image::ARGB, kImageWidth, kImageHeight, true);
		juce::Graphics g (image);
		g.fillAll (theme::card());
		drawButtonFace (g, controlBounds(), face);
		return image;
	}

	void checkTheFace (void)
	{
		std::printf ("[1] the face of a button\n");

		const auto normal = renderFace (ButtonFace {});
		const float background = brightnessAt (normal, kBackgroundX, kBackgroundY);
		const float hairline = brightnessAt (normal, kFaceCentreX, kFaceTop);

		check (background > 0.98f, "the card behind the button is white");
		check (hairline < background - 0.03f, "the face has a hairline along its edge");
		check (brightnessAt (normal, kFaceLeft, kFaceTop) > hairline + 0.02f,
			   "and a rounded corner - the hairline stops before the corner");
		check (brightnessAt (normal, kFaceCentreX, kBelowFaceY) < background - 0.01f,
			   "the face floats: there is a shadow under it");

		ButtonFace pressed;
		pressed.pressed = true;
		const auto pressedImage = renderFace (pressed);
		std::printf ("    under the face: normal %.4f, pressed %.4f\n",
					 brightnessAt (normal, kFaceCentreX, kBelowFaceY),
					 brightnessAt (pressedImage, kFaceCentreX, kBelowFaceY));
		check (brightnessAt (pressedImage, kFaceCentreX, kBelowFaceY)
				   > brightnessAt (normal, kFaceCentreX, kBelowFaceY),
			   "pressing shrinks the shadow instead of only darkening the fill");
	}

	void checkTheOtherStates (void)
	{
		std::printf ("[2] filled, disabled and focused faces\n");

		const auto normal = renderFace (ButtonFace {});

		ButtonFace filled;
		filled.level = ButtonLevel::filled;
		filled.toggled = true;
		filled.fill = theme::accent();
		const auto filledImage = renderFace (filled);
		const auto filledCentre = filledImage.getPixelAt (kFaceCentreX, kFaceCentreY);
		// relative, because Colour's accessors are on their own scale (0..1 or 0..255 depending on
		// the JUCE version) - a grey pixel has no blue-over-red at all, the accent has plenty
		check ((filledCentre.getBlue() - filledCentre.getRed()) > 0.5f * filledCentre.getBlue(),
			   "a toggled face is filled with the accent colour");

		ButtonFace disabled;
		disabled.enabled = false;
		const auto disabledImage = renderFace (disabled);
		std::printf ("    face centre: enabled %.4f, disabled %.4f\n",
					 brightnessAt (normal, kFaceCentreX, kFaceCentreY),
					 brightnessAt (disabledImage, kFaceCentreX, kFaceCentreY));
		check (brightnessAt (disabledImage, kFaceCentreX, kFaceCentreY)
				   < brightnessAt (normal, kFaceCentreX, kFaceCentreY) - 0.02f,
			   "a disabled face reads as inactive on a white card");

		ButtonFace focused;
		focused.hasFocus = true;
		const auto focusedImage = renderFace (focused);
		const auto ring = focusedImage.getPixelAt (kFaceCentreX, kFaceTop - 1);
		std::printf ("    focus ring: blue %.1f, red %.1f\n", (double) ring.getBlue(), (double) ring.getRed());
		check ((ring.getBlue() - ring.getRed()) > 0.15f * ring.getBlue(),
			   "focus draws the accent ring around the face");
	}

	void checkTheGlow (void)
	{
		std::printf ("[3] the glow of a toggled prominent button\n");

		juce::Image image (juce::Image::ARGB, kImageWidth, kImageHeight, true);
		{
			juce::Graphics g (image);
			g.fillAll (theme::card());
			drawButtonGlow (g, controlBounds().toNearestInt());
		}

		const auto glow = image.getPixelAt (kFaceCentreX, kBelowFaceY + 2);
		const auto without = renderFace (ButtonFace {}).getPixelAt (kFaceCentreX, kBelowFaceY + 2);
		const double glowTint = glow.getBlue() - glow.getRed();
		const double plainTint = without.getBlue() - without.getRed();
		std::printf ("    below the button: accent tint %.1f (with glow) / %.1f (without)\n",
					 glowTint, plainTint);
		check (glowTint > plainTint + 0.1f * glow.getBlue(),
			   "the card paints an accent glow behind a toggled button");
		check (buttonGlowBounds (controlBounds().toNearestInt()).contains (kFaceCentreX, kBelowFaceY + 2),
			   "and the area the card is told to repaint covers it");
	}

	void checkTheCompactGlow (void)
	{
		std::printf ("[3b] the compact glow of a narrow lane\n");

		// The mixer's M/S buttons sit 6 px from their strip's edge. Render both blur sizes into a
		// lane of exactly that size and look at the pixel just inside its edge: the glow has to be
		// gone there, or the strip's bounds cut it into a glowing rectangle around the button -
		// which is what a 12 px blur did before the compact one existed.
		const auto lane = controlBounds().toNearestInt().expanded (6);
		const float white = theme::card().getPerceivedBrightness();

		// The pixels are read *after* the Graphics has been destroyed: while it is alive the
		// renderer has not flushed yet and every sample comes back transparent black.
		const auto brightnessAtLaneEdge = [&lane] (int blur)
		{
			juce::Image image (juce::Image::ARGB, lane.getWidth(), lane.getHeight(), true);
			{
				juce::Graphics g (image);
				g.fillAll (theme::card());
				drawButtonGlow (g, controlBounds().toNearestInt().translated (-lane.getX(), -lane.getY()),
								theme::muteGlow(), blur);
			}
			return image.getPixelAt (lane.getWidth() / 2, lane.getHeight() - 1).getPerceivedBrightness();
		};

		const float compactEdge = brightnessAtLaneEdge (theme::compactGlowBlur);
		const float wideEdge = brightnessAtLaneEdge (theme::accentGlowBlur);
		std::printf ("    at the lane's edge: compact %.4f, wide %.4f (the white card is %.4f)\n",
					 compactEdge, wideEdge, white);
		check ((white - compactEdge) < 0.4f * (white - wideEdge),
			   "the compact glow has faded out by the lane's edge (the wide one has not)");
	}

	void checkTheWidget (void)
	{
		std::printf ("[4] a real IconButton\n");

		IconButton button { "play", "Play", IconButton::Icon::play };
		button.setBounds (0, 0, kControlSize, kControlSize);

		juce::Image image (juce::Image::ARGB, kControlSize, kControlSize, true);
		{
			juce::Graphics g (image);
			g.fillAll (theme::card());
			button.paintEntireComponent (g, true);
		}

		const float topLeft = brightnessAt (image, 1, 1);
		const float bottomRow = brightnessAt (image, kControlSize / 2, kControlSize - 1);
		std::printf ("    IconButton: top-left %.4f, bottom row %.4f\n", topLeft, bottomRow);
		check (bottomRow < topLeft - 0.01f, "an IconButton paints its own shadow inside its bounds");
	}

	// --- the mixer's MIDI marks ---------------------------------------------------------------

	using Glyph = void (*) (juce::Graphics&, juce::Rectangle<float>, juce::Colour);

	constexpr int kGlyphImage = 32;
	constexpr int kGlyphInset = 8;		// a 16x16 mark in the middle of a white page
	constexpr int kGlyphSize = 16;
	// Anything darker than this counts as ink. Not 0.5: a one-pixel line at badge size is often
	// drawn half on one pixel and half on the next, and both halves have to count.
	constexpr float kInkedBrightness = 0.75f;

	juce::Image renderGlyph (Glyph glyph)
	{
		juce::Image image (juce::Image::ARGB, kGlyphImage, kGlyphImage, true);
		{
			juce::Graphics g (image);
			g.fillAll (juce::Colours::white);
			glyph (g, juce::Rectangle<float> ((float) kGlyphInset, (float) kGlyphInset,
											  (float) kGlyphSize, (float) kGlyphSize),
				   juce::Colours::black);
		}
		return image;
	}

	int inkIn (const juce::Image& image, juce::Rectangle<int> area)
	{
		int ink = 0;
		for (int y = area.getY(); y < area.getBottom(); ++y)
		{
			for (int x = area.getX(); x < area.getRight(); ++x)
			{
				if (image.getPixelAt (x, y).getPerceivedBrightness() < kInkedBrightness)
				{
					++ink;
				}
			}
		}
		return ink;
	}

	/** The number of separate ink runs along one row: a keyboard row crosses its frame and its
		white-key separators, and a glyph without separators simply has fewer. */
	int inkRuns (const juce::Image& image, int y, juce::Rectangle<int> area)
	{
		int runs = 0;
		bool inRun = false;
		for (int x = area.getX(); x < area.getRight(); ++x)
		{
			const bool ink = image.getPixelAt (x, y).getPerceivedBrightness() < kInkedBrightness;
			if (ink && ! inRun)
			{
				++runs;
			}
			inRun = ink;
		}
		return runs;
	}

	juce::Rectangle<int> inkBounds (const juce::Image& image)
	{
		int left = image.getWidth();
		int top = image.getHeight();
		int right = -1;
		int bottom = -1;
		for (int y = 0; y < image.getHeight(); ++y)
		{
			for (int x = 0; x < image.getWidth(); ++x)
			{
				if (image.getPixelAt (x, y).getPerceivedBrightness() < kInkedBrightness)
				{
					left = juce::jmin (left, x);
					top = juce::jmin (top, y);
					right = juce::jmax (right, x);
					bottom = juce::jmax (bottom, y);
				}
			}
		}
		return juce::Rectangle<int>::leftTopRightBottom (left, top, right + 1, bottom + 1);
	}

	void checkTheMidiGlyphs (void)
	{
		std::printf ("[5] the MIDI marks\n");

		const auto melody = renderGlyph (drawMelodyGlyph);
		const auto sample = renderGlyph (drawSampleGlyph);
		const auto midi = renderGlyph (drawMidiGlyph);

		const auto area = juce::Rectangle<int> (kGlyphInset, kGlyphInset, kGlyphSize, kGlyphSize);
		const int melodyInk = inkIn (melody, area);
		const int sampleInk = inkIn (sample, area);
		const int midiInk = inkIn (midi, area);
		std::printf ("    ink: keyboard %d, sample %d, MIDI %d\n", melodyInk, sampleInk, midiInk);

		check (melodyInk > 15 && sampleInk > 15 && midiInk > 15, "every mark paints something");
		check (melodyInk != sampleInk && sampleInk != midiInk && melodyInk != midiInk,
			   "the three marks are three different drawings");

		const auto drawn = area.expanded (1);
		check (drawn.contains (inkBounds (melody)) && drawn.contains (inkBounds (sample))
				   && drawn.contains (inkBounds (midi)),
			   "and none of them paints outside the area it was given");

		// A keyboard is heavier at the top: the black keys hang from the top edge. A sample is
		// heavier on the left: the attack and the loudest part of the burst. If either glyph were
		// replaced by "some lines", these are the two checks that would notice.
		const auto melodyTop = area.withHeight (kGlyphSize / 2);
		const auto melodyBottom = area.withTop (area.getY() + kGlyphSize / 2);
		const int melodyTopInk = inkIn (melody, melodyTop);
		const int melodyBottomInk = inkIn (melody, melodyBottom);

		const auto sampleLeft = area.withWidth (kGlyphSize / 2);
		const auto sampleRight = area.withLeft (area.getX() + kGlyphSize / 2);
		const int sampleLeftInk = inkIn (sample, sampleLeft);
		const int sampleRightInk = inkIn (sample, sampleRight);

		std::printf ("    keyboard top %d / bottom %d, sample left %d / right %d\n",
					 melodyTopInk, melodyBottomInk, sampleLeftInk, sampleRightInk);
		check (melodyTopInk > melodyBottomInk, "the keyboard puts its black keys on top");
		check (sampleLeftInk > sampleRightInk, "the sample decays to the right");

		// The white keys have to be separated, not just framed: a row across the lower half of the
		// keyboard crosses the two frame edges and the separators between the white keys. Without
		// them the mark reads as a frame with two tabs, which is what the first version looked like.
		// 0.70 of the height: inside the keyboard body, below the black keys (they end at 0.46) and
		// above the bottom frame edge (0.86) - a row on the frame would be one long run.
		const int bodyRow = area.getY() + (int) std::lround ((float) kGlyphSize * 0.70f);
		const int runs = inkRuns (melody, bodyRow, area);
		const auto lowerMiddle = juce::Rectangle<int> (area.getX() + 2, bodyRow, kGlyphSize - 4, 3);
		std::printf ("    keyboard row %d: %d ink runs, %d inked pixels between the frame edges\n",
					 bodyRow, runs, inkIn (melody, lowerMiddle));
		check (runs >= 4, "the keyboard separates its white keys");
		check (inkIn (melody, lowerMiddle) > 0, "and the separators are inside the frame, not at the edge");

		// The MIDI mark is a ring with contacts, not a disc: the middle stays empty.
		const auto centre = juce::Rectangle<int> (area.getCentreX() - 2, area.getCentreY() - 2, 4, 4);
		check (inkIn (midi, centre) < 4, "the MIDI mark is a connector ring, not a filled blob");
	}

	void checkTheMidiMenu (void)
	{
		std::printf ("[6] the MIDI selector popup\n");

		const auto icon = midiGlyphImage (56, juce::Colours::black);
		check (icon.isValid() && icon.getWidth() == 56 && icon.getHeight() == 56,
			   "the popup icon rasterises at the size it is asked for");

		juce::StringArray channels;
		for (int channel = 1; channel <= 16; ++channel)
		{
			channels.add ("Ch." + juce::String (channel));
		}

		const auto menu = makeMidiChannelMenu ("Off", channels, 3, icon);

		struct Entry
		{
			int id = 0;
			juce::String text;
			bool hasIcon = false;
			bool ticked = false;
		};

		std::vector<Entry> entries;
		for (juce::PopupMenu::MenuItemIterator iterator (menu); iterator.next();)
		{
			const auto& item = iterator.getItem();
			// Item::image is a Drawable (an Image passed to addItem is wrapped in one), so the
			// question is "does this entry carry an icon at all", not "is the image valid".
			entries.push_back (Entry { item.itemID, item.text, item.image != nullptr, item.isTicked });
		}

		std::printf ("    %d entries: \"%s\" ... \"%s\"\n", (int) entries.size(),
					 entries.empty() ? "" : entries.front().text.toRawUTF8(),
					 entries.empty() ? "" : entries.back().text.toRawUTF8());

		check (entries.size() == 17, "Off plus sixteen channels");
		if (entries.size() != 17)
		{
			return;
		}

		check (entries.front().id == 1 && entries.front().text == "Off" && ! entries.front().hasIcon,
			   "Off is a plain entry: there is no MIDI channel behind it");
		check (entries[1].id == 2 && entries[1].text == "Ch.1", "then Ch.1");
		check (entries[16].id == 17 && entries[16].text == "Ch.16",
			   "through Ch.16, with the ids rising one per entry");

		int withIcon = 0;
		int ticked = 0;
		for (const auto& entry : entries)
		{
			withIcon += entry.hasIcon ? 1 : 0;
			ticked += entry.ticked ? 1 : 0;
		}

		check (withIcon == 16, "every channel entry carries the MIDI mark");
		check (ticked == 1 && entries[2].ticked, "and only the selected channel is ticked");
	}
}

/**
	**The selector race, without a window.**

	Every selector in the editor is mirrored from the engine by the editor's refresh timer. The bug
	was that this mirror ran between a pick and the delivery of its queued notification, wrote back
	the value the engine still held, and the user's choice vanished - "the dropdown sometimes does
	nothing".

	`SyncedComboBox` fixes it with two rules, and both are asserted here. The clock is injected, so a
	grace window is stepped over rather than slept through, and no popup (a window) is needed.
*/
/**
	**The three arrangements of a strip's name row**, as numbers instead of pixels.

	The review's H-2: while this lived in `paint()` the only way to know which shape a name took was
	to render a window and look, and the row was rewritten five times before it settled. The cases
	below are the ones that actually bit - the boundary where the mark stops fitting, and
	`ADPCM-A 1` at nine characters.

	The arithmetic that decides it: the mark's left edge is `centreX - textWidth/2 - gap - size`, so
	with a 76 px row and a 20 px mark-plus-gap it reaches the row's edge at `textWidth == 36`. That
	number is what the boundary case below pins down.
*/
void checkChannelNameLayout (void)
{
	using namespace toybox::ui;

	const juce::Rectangle<float> row { 0.0f, 0.0f, 76.0f, 22.0f };
	const auto near = [] (float a, float b) { return std::abs (a - b) < 0.01f; };

	// No mark: the name centres across the whole row, nothing shrinks.
	{
		const auto layout = channelName::layOut (row, 30.0f, false);

		check (layout.mark.isEmpty (), "a row with no kind draws no mark");
		check (layout.text == row, "and the name keeps the whole row");
		check (layout.justification == juce::Justification::centred, "centred, as before");
		check (! layout.shrink, "nothing to shrink");
	}

	// A short name: the mark hugs it, and the *name* stays where the eye expects it.
	{
		const auto layout = channelName::layOut (row, 30.0f, true);

		check (near (layout.mark.getWidth (), (float) channelName::kMarkSize),
			   "a name that fits gets the full-size mark");
		check (near (layout.text.getX (), row.getCentreX () - 15.0f),
			   "the name starts where its measured width says");
		check (near (layout.mark.getRight () + (float) channelName::kMarkGap, layout.text.getX ()),
			   "the mark's right edge is one gap from the first letter");
		check (layout.justification == juce::Justification::centredLeft,
			   "drawn from the measured box, not centred again");
		check (! layout.shrink, "nothing to shrink");
	}

	// `ADPCM-A 1`: 55 px of text in 76 px of row leaves no room beside it.
	{
		const auto layout = channelName::layOut (row, 55.0f, true);

		check (near (layout.mark.getWidth (), (float) channelName::kTightMark),
			   "a long name gets the smaller mark");
		check (layout.shrink, "and the name is allowed to shrink");
		check (near (layout.text.getX (),
					 row.getX () + (float) channelName::kTightMark + (float) channelName::kTightGap),
			   "the name starts after the tighter mark and gap");
	}

	// The boundary: the mark's left edge lands exactly on the row's.
	{
		const float fits = row.getWidth ()
						   - 2.0f * ((float) channelName::kMarkGap + (float) channelName::kMarkSize);
		const auto layout = channelName::layOut (row, fits, true);

		check (near (layout.mark.getX (), row.getX ()), "the exact fit keeps the full-size mark");
		check (! layout.shrink, "and does not shrink");
	}

	// One pixel past it: the smaller mark takes over.
	{
		const float fits = row.getWidth ()
						   - 2.0f * ((float) channelName::kMarkGap + (float) channelName::kMarkSize);
		const auto layout = channelName::layOut (row, fits + 1.0f, true);

		check (layout.shrink, "one pixel wider falls back");
		check (near (layout.mark.getWidth (), (float) channelName::kTightMark), "to the smaller mark");
	}
}

/**
	**The seven marks, from the 41 kinds.** Two pairs must never merge: a C140 drum is a recording and
	an SCC table is a cycle. Until this existed the only check was "load a song that uses that chip
	and look at the strips", which is exactly what `code-quality.md` §7.5 says a mapping should not
	need.
*/
void checkChannelGlyphMapping (void)
{
	using toybox::ui::ChannelGlyph;
	using toybox::chips::ChannelKind;

	check (toybox::chips::familyOf (ChannelKind::c140Pcm) == ChannelGlyph::pcm, "a C140 drum is a recording");
	check (toybox::chips::familyOf (ChannelKind::sccWave) == ChannelGlyph::wavetable, "an SCC table is a cycle");
	check (toybox::chips::familyOf (ChannelKind::nesDmc) == ChannelGlyph::pcm, "the DMC counts as sampled");
	check (toybox::chips::familyOf (ChannelKind::vrc7Fm) == ChannelGlyph::fm, "the VRC7 is FM");
	check (toybox::chips::familyOf (ChannelKind::aySquare) == ChannelGlyph::pulse, "an AY tone is a square");
	check (toybox::chips::familyOf (ChannelKind::n163Wave) == ChannelGlyph::wavetable, "N163 is a wavetable");
}

/**
	**The seven channel glyphs, at the two sizes they are actually drawn.**

	Not an assertion: it writes `shots/channel-glyphs.png` so the shapes can be looked at. "Does a
	triangle read differently from a saw at 13 px" is not a question a `check()` can answer, and
	the answer changes what the icons should be - so it is a picture, both on the dark and the light
	palette, rather than a boolean.
*/
void renderChannelGlyphSheet (void)
{
	const ChannelGlyph glyphs[] = { ChannelGlyph::pulse, ChannelGlyph::triangle, ChannelGlyph::saw,
									ChannelGlyph::noise, ChannelGlyph::fm, ChannelGlyph::wavetable,
									ChannelGlyph::pcm };
	const char* names[] = { "Pulse", "Triangle", "Saw", "Noise", "FM", "Wavetable", "PCM" };

	const int width = 7 * 130 + 40;
	const int height = 380;

	juce::Image image (juce::Image::ARGB, width, height, true);

	// The braces matter: a software Graphics flushes into its image when it is destroyed, and
	// writing the PNG before that writes a transparent page.
	{
		juce::Graphics g (image);

		g.setColour (juce::Colour (0xff1b1d21));
		g.fillRect (0, 0, width, 250);
		g.setColour (juce::Colour (0xfff2f3f5));
		g.fillRect (0, 250, width, height - 250);

		const auto inkDark = juce::Colour (0xff9aa3ad);
		const auto inkLight = juce::Colour (0xff5a636d);

		const float sizes[] = { 14.0f, 18.0f, 24.0f };

		for (int i = 0; i < 7; ++i)
		{
			const float x = 30.0f + 130.0f * (float) i;

			// 40 px: what the shape is
			drawChannelGlyph (g, glyphs[i], { x, 26.0f, 40.0f, 40.0f }, inkDark);

			// the three sizes beside a name - the row that decides it
			float y = 86.0f;

			for (const float size : sizes)
			{
				drawChannelGlyph (g, glyphs[i], { x, y + (16.0f - size) * 0.5f, size, size }, inkDark);
				g.setColour (inkDark);
				g.setFont (juce::Font (juce::FontOptions (12.5f)));
				g.drawText (names[i], juce::Rectangle<float> (x + size + 5.0f, y - 1.0f, 100.0f, 18.0f),
							juce::Justification::centredLeft, false);
				y += 25.0f;
			}

			// and the 14 px pair on the light palette
			drawChannelGlyph (g, glyphs[i], { x, 267.0f, 14.0f, 14.0f }, inkLight);
			g.setColour (inkLight);
			g.setFont (juce::Font (juce::FontOptions (12.5f)));
			g.drawText (names[i], juce::Rectangle<float> (x + 23.0f, 295.0f, 100.0f, 22.0f),
						juce::Justification::centredLeft, false);
		}
	}

	const auto file = juce::File::getCurrentWorkingDirectory().getChildFile ("shots/channel-glyphs.png");
	file.getParentDirectory().createDirectory();
	file.deleteFile();

	juce::FileOutputStream stream (file);
	juce::PNGImageFormat png;
	png.writeImageToStream (image, stream);

	std::printf ("  wrote %s\n", file.getFullPathName().toRawUTF8());
}

void checkTheSyncedCombo (void)
{
	juce::uint32 now = 1000;

	SyncedComboBox box;
	box.clock = [&now] { return now; };

	for (int id = 1; id <= 3; ++id)
	{
		box.addItem ("item " + juce::String (id), id);
	}

	box.forceTo (1);
	check (box.getSelectedId() == 1, "forceTo writes the selection");

	// The pick: the box shows the new entry at once, the way the popup callback applies it.
	box.noteUserPick (3);
	check (box.getSelectedId() == 3, "a pick shows immediately");

	// The refresh that used to undo it, arriving in the same instant.
	box.syncTo (1);
	check (box.getSelectedId() == 3, "a refresh right after a pick leaves the pick alone");

	// Once the pick has landed, the mirror is what keeps the box true to the engine again.
	now += SyncedComboBox::pickGraceMs;
	box.syncTo (2);
	check (box.getSelectedId() == 2, "after the grace window the engine's value wins again");

	// An engine that produces its value asynchronously (a song switch builds in the background)
	// vetoes the mirror outright - no grace window is long enough.
	box.noteUserPick (1);
	box.holdOff = [] { return true; };
	now += SyncedComboBox::pickGraceMs * 4;
	box.syncTo (3);
	check (box.getSelectedId() == 1, "holdOff keeps the mirror off the box");

	box.holdOff = nullptr;
	box.syncTo (3);
	check (box.getSelectedId() == 3, "and releasing it lets the mirror through");
}

/**
	**A note survives its own name.** The settings page prints with `midiNoteName` and parses with
	`midiNoteFromName`; if the two disagree by an octave the slider would show C4 and store C3, which
	is the kind of mismatch nobody notices until a sample sounds wrong.

	`octaveShift` is the keyboard setting - which octave is called 4 - so the round trip is checked at
	every shift the setting allows, not only at the default.
*/
void checkNoteNames (void)
{
	for (int shift = 0; shift <= 3; ++shift)
	{
		// One check per shift rather than one per note: 352 passing lines would bury the ones that
		// matter, and a round trip is a single property, not a per-note fact.
		bool roundTrips = true;

		for (int note = 21; note <= 108 && roundTrips; ++note)
		{
			roundTrips = toybox::ui::midiNoteFromName (toybox::ui::midiNoteName (note, shift), shift)
						 == note;
		}

		check (roundTrips, "every note survives its own name");
	}

	// **60 is C5 here, not C4.** The default `middleCOctave` is 5, so `octaveShiftForMiddleC` returns
	// 0 and the printed octave is `note / 12`; a shift of one moves it to C4. The round trip above is
	// what guarantees this pairing - these lines only pin the default so a change to the setting's
	// default does not pass unnoticed.
	check (toybox::ui::midiNoteFromName ("C5", 0) == 60, "60 is C5 with no shift");
	check (toybox::ui::midiNoteFromName ("C4", 1) == 60, "and C4 with a shift of one");
	check (toybox::ui::midiNoteFromName ("Db5", 0) == 61, "a flat names the same key as its sharp");
	check (toybox::ui::midiNoteFromName ("c5", 0) == 60, "case is not part of a name");
	check (toybox::ui::midiNoteFromName ("nonsense", 0) == -1, "and nonsense is refused, not guessed");
}

/**
	**The oscilloscope grid's arithmetic.** Two properties matter and neither shows up in a build
	log: balanced columns (12 tracks become 4 x 3, not 5 + 5 + 2) and a content height that turns
	into scrolling when the tiles cannot fit. Pure integers, so the cases are callable directly.
*/
void checkScopeLayout (void)
{
	using namespace toybox::ui;

	// A wide panel with 12 tracks: balanced 4 columns x 3 rows filling the height.
	{
		const auto grid = computeScopeGrid (1200, 400, 12);
		check (grid.columns == 4 && grid.rows == 3,
			   "12 tracks on a wide panel lay out 4 columns x 3 rows");
		check ((int) grid.cells.size() == 12, "every track gets one cell");
		check (grid.tileHeight == (400 - 2 * kScopeGridGap) / 3 && grid.contentHeight == 400,
			   "the tiles fill the height when there is room");
		check (grid.tileWidth == (1200 - 3 * kScopeGridGap) / 4,
			   "tile width splits the row with the grid gaps");
		check (grid.cells[0].x == 0 && grid.cells[0].y == 0, "the first tile sits at the top-left");
		check (grid.cells[1].x == grid.tileWidth + kScopeGridGap && grid.cells[1].y == 0,
			   "the next tile sits beside it with one gap");
		check (grid.cells[4].x == 0 && grid.cells[4].y == grid.tileHeight + kScopeGridGap,
			   "the fifth tile starts the second row");
		check (grid.cells[11].x == 3 * (grid.tileWidth + kScopeGridGap)
				   && grid.cells[11].y == 2 * (grid.tileHeight + kScopeGridGap),
			   "the last tile lands in the fourth column of the third row");
	}

	// 19 tracks on the same wide but short panel: 5 x 4 with the minimum height and scrolling.
	{
		const auto grid = computeScopeGrid (1200, 400, 19);
		check (grid.columns == 5 && grid.rows == 4, "19 tracks lay out 5 columns x 4 rows");
		check ((int) grid.cells.size() == 19, "and every track keeps a cell");
		check (grid.tileHeight == kScopeMinTileHeight,
			   "a short panel keeps the minimum tile height");
		check (grid.contentHeight == 4 * kScopeMinTileHeight + 3 * kScopeGridGap
				   && grid.contentHeight > 400,
			   "the content grows taller than the panel, which is what makes it scroll");
	}

	// Narrow panels fall back to fewer columns.
	{
		const auto grid = computeScopeGrid (500, 900, 12);
		check (grid.columns == 2 && grid.rows == 6,
			   "a narrow panel balances 12 tracks as 2 columns x 6 rows");
	}

	{
		const auto grid = computeScopeGrid (150, 900, 4);
		check (grid.columns == 1 && grid.rows == 4,
			   "below one tile's width the grid falls back to one column");
	}

	// An explicit column count (the settings page's scope.columns) overrides the automatic one.
	{
		const auto one = computeScopeGrid (1200, 800, 12, 1);
		check (one.columns == 1 && one.rows == 12, "override 1 stacks every track in one column");

		const auto five = computeScopeGrid (1200, 800, 12, 5);
		check (five.columns == 5 && five.rows == 3,
			   "override 5 keeps five columns even when the last row is short");

		const auto clamped = computeScopeGrid (1200, 800, 3, 5);
		check (clamped.columns == 3 && clamped.rows == 1,
			   "an override past the track count is clamped to the track count");

		const auto maxClamped = computeScopeGrid (1200, 800, 12, 9);
		check (maxClamped.columns == toybox::settings::scope::maxColumns,
			   "an override above the settings maximum is clamped to it");
	}

	// No tracks: an empty grid, not a one-cell placeholder.
	{
		const auto empty = computeScopeGrid (1200, 400, 0);
		check (empty.columns == 0 && empty.rows == 0 && empty.cells.empty()
				   && empty.contentHeight == 0,
			   "no tracks produce an empty grid");
	}
}

/** **The 32 shared channel colours** are one palette per theme (rule §7): both themes carry 32
	distinct, opaque colours, and `channelColor()` wraps in both directions so callers never clamp. */
void checkScopePalette (void)
{
	using namespace toybox::ui;

	for (const auto id : { theme::Id::light, theme::Id::dark })
	{
		theme::setTheme (id);
		const auto& palette = theme::palette();
		check (palette.channelColors.size() == 32, "the theme carries 32 channel colours");

		bool distinct = true;
		bool opaque = true;

		for (size_t i = 0; i < palette.channelColors.size(); ++i)
		{
			opaque = opaque && palette.channelColors[i].getAlpha() == 255;

			for (size_t j = i + 1; j < palette.channelColors.size(); ++j)
			{
				distinct = distinct && palette.channelColors[i] != palette.channelColors[j];
			}
		}

		check (distinct, "the 32 channel colours are distinct");
		check (opaque, "and fully opaque");
		check (theme::channelColor (0) == theme::channelColor (32)
				   && theme::channelColor (-1) == theme::channelColor (31),
			   "channelColor wraps in both directions");
		check (theme::scopeTile() != theme::card(),
			   "scopeTile is its own role, one shade deeper than the card");
	}

	theme::setTheme (theme::Id::light);
}

/** **The keyboard's readability floor** (design doc D5): every one of the 32 shared colours,
	in both themes, must reach the text floor as key-label ink and the graphic floor as a fill on
	each surface it is drawn on - and colours that already reach the floor must be returned
	unchanged. The surfaces and alphas come from the painters themselves (KeyboardRowPaint.h,
	Theme.h), so a changed backdrop or alpha cannot pass against a stale copy. */
void checkChannelContrast (void)
{
	using namespace toybox::ui;

	const auto shown = [] (juce::Colour base, float alpha, juce::Colour background)
	{
		return background.overlaidWith (base.withAlpha (alpha));
	};

	check (std::abs (theme::contrastRatio (juce::Colours::white, juce::Colours::black) - 21.0) < 0.01,
		   "contrastRatio gives 21:1 for white on black");
	check (std::abs (theme::contrastRatio (theme::card(), theme::card()) - 1.0) < 1e-9,
		   "and 1:1 for a colour against itself");

	for (const auto id : { theme::Id::light, theme::Id::dark })
	{
		theme::setTheme (id);

		const juce::Colour keyWhite = theme::keyWhite();
		const juce::Colour track = theme::track();
		const juce::Colour card = theme::card();
		const juce::Colour waveBg = keyboard::waveBackground();
		bool themeKept = false;

		for (int i = 0; i < 32; ++i)
		{
			const juce::Colour base = theme::channelColor (i);

			const auto checkFloor = [&] (juce::Colour raw, juce::Colour background, double floor,
										 float alpha, const char* label)
			{
				const juce::Colour fixed = theme::readableColor (raw, background, floor, alpha);
				const double ratio = theme::contrastRatio (shown (fixed, alpha, background), background);

				check (ratio >= floor - 1e-6,
					   label);

				if (theme::contrastRatio (shown (raw, alpha, background), background) >= floor)
				{
					check (fixed == raw,
						   "a channel colour that already meets the floor is left unchanged");
					themeKept = true;
				}
			};

			checkFloor (base, keyWhite, theme::kTextContrastFloor, 1.0f,
						"key label text reaches the text floor on keyWhite");
			checkFloor (base, keyWhite, theme::kGraphicContrastFloor, 1.0f,
						"lit white and black keys reach the graphic floor against keyWhite");
			checkFloor (base, track, theme::kGraphicContrastFloor, keyboard::kActiveFillAlpha,
						"meter fill reaches the graphic floor on the track slot");
			checkFloor (base, card, theme::kGraphicContrastFloor, 1.0f,
						"wave hover ring reaches the graphic floor on the card");
			checkFloor (base, waveBg, theme::kGraphicContrastFloor, keyboard::kActiveFillAlpha,
						"active waveform reaches the graphic floor in its window");
			checkFloor (base, keyWhite, theme::kGraphicContrastFloor, keyboard::kActiveFillAlpha,
						"off-range arrow reaches the graphic floor on the keys");
		}

		check (themeKept, "at least one colour already met a floor and was left unchanged");

		// A floor no colour can reach (above WCAG's 21:1 maximum) returns the palette ink with
		// the most contrast on this surface rather than a half-blended colour.
		const auto inkContrast = [card] (juce::Colour ink)
		{
			return theme::contrastRatio (ink, card);
		};
		const juce::Colour expectedInk
			= inkContrast (theme::primaryText()) >= inkContrast (theme::onAccent())
				  ? theme::primaryText()
				  : theme::onAccent();
		check (theme::readableColor (theme::channelColor (0), card, 100.0) == expectedInk,
			   "an unreachable floor returns the higher-contrast palette ink");

		// `alpha` is clamped to 0..1 before it is composited.
		check (theme::readableColor (theme::channelColor (0), card, theme::kGraphicContrastFloor, 5.0f)
				   == theme::readableColor (theme::channelColor (0), card, theme::kGraphicContrastFloor, 1.0f)
			   && theme::readableColor (theme::channelColor (0), card, theme::kGraphicContrastFloor, -1.0f)
					  == theme::readableColor (theme::channelColor (0), card, theme::kGraphicContrastFloor, 0.0f),
			   "alpha is clamped to 0..1 before compositing");
	}

	// Regression: pressed black keys used to darken the channel colour and contrast it against
	// keyBlack (the lighter face in dark). Mid-bright palette colours became near-background
	// blocks; on the keyWhite backdrop the same colours stay themselves.
	theme::setTheme (theme::Id::dark);
	check (theme::readableColor (theme::channelColor (3), theme::keyWhite(),
								 theme::kGraphicContrastFloor)
			   == theme::channelColor (3)
			   && theme::readableColor (theme::channelColor (4), theme::keyWhite(),
										theme::kGraphicContrastFloor)
					  == theme::channelColor (4),
		   "dark-theme pressed black keys keep their bright channel colours");
	theme::setTheme (theme::Id::light);
}

/** **The mixer's peak-hold state machine** (design doc §4.1): a new peak raises the line and
	restarts the hold; after the hold the line falls at the configured dB/s regardless of how
	often the mixer ticks; the line never drops under the bar or below zero. */
void checkPeakHold (void)
{
	using namespace toybox::ui::meter;

	check (std::abs (peakLineThickness - 1.5f) < 1e-6f
			   && std::abs (peakLineAlpha - 0.68f) < 1e-6f,
		   "the peak line is 1.5 px at 0.68 alpha (design D4)");

	check (! isOverZeroDb (1.0f) && isOverZeroDb (1.0001f) && ! isOverZeroDb (0.0f),
		   "the warning threshold is strictly above 0 dBFS");

	PeakHold state = advancePeakHold ({}, 0.5f, 20.0f, 1000, 24.0f);
	check (std::abs (state.heldLinear - 0.5f) < 1e-6f
			   && std::abs (state.holdRemainingMs - 1000.0f) < 1e-3f,
		   "a new peak raises the held level and starts the hold");

	PeakHold during = advancePeakHold (state, 0.3f, 500.0f, 1000, 24.0f);
	check (std::abs (during.heldLinear - 0.5f) < 1e-6f,
		   "the line does not move while the hold runs");

	PeakHold after = advancePeakHold (during, 0.0f, 500.0f, 1000, 24.0f);
	PeakHold fallen = advancePeakHold (after, 0.0f, 1000.0f, 1000, 24.0f);
	const float expected = 0.5f * std::pow (10.0f, -24.0f / 20.0f);
	check (std::abs (20.0f * std::log10 (fallen.heldLinear / expected)) < 0.05f,
		   "after the hold the line falls fallDbPerSec per second");

	// One 200 ms step and ten 20 ms steps must land on the same height: the hold is counted in
	// real time, not ticks, so the mixer refresh rate cannot change where the line is.
	const PeakHold big = advancePeakHold ({ 0.5f, 0.0f }, 0.1f, 200.0f, 0, 24.0f);
	PeakHold small { 0.5f, 0.0f };

	for (int step = 0; step < 10; ++step)
	{
		small = advancePeakHold (small, 0.1f, 20.0f, 0, 24.0f);
	}

	check (std::abs (20.0f * std::log10 (big.heldLinear / small.heldLinear)) < 0.05f,
		   "the peak line is step-size independent");

	// The part of a step that falls inside the hold is spent on the hold, not the fall.
	const PeakHold crossing = advancePeakHold ({ 0.5f, 500.0f }, 0.1f, 1000.0f, 1000, 24.0f);
	const float expectedCrossing = 0.5f * std::pow (10.0f, -24.0f * 0.5f / 20.0f);
	check (std::abs (20.0f * std::log10 (crossing.heldLinear / expectedCrossing)) < 0.05f,
		   "only the time past the hold makes the line fall");

	// A new, higher peak during the hold restarts the hold at the new level.
	const PeakHold replaced = advancePeakHold (state, 0.8f, 100.0f, 1000, 24.0f);
	check (std::abs (replaced.heldLinear - 0.8f) < 1e-6f
			   && std::abs (replaced.holdRemainingMs - 1000.0f) < 1e-3f,
		   "a higher peak replaces the old one and restarts the hold");

	// A bar that rises under the line pulls the line up to it: the line never sits inside the bar.
	const PeakHold lifted = advancePeakHold ({ 0.5f, 0.0f }, 0.9f, 10.0f, 1000, 24.0f);
	check (std::abs (lifted.heldLinear - 0.9f) < 1e-6f, "the line never falls below the bar");

	// Falling past the bottom of the scale clears the line to exactly zero.
	const PeakHold cleared = advancePeakHold ({ 0.001f, 0.0f }, 0.0f, 1000.0f, 0, 24.0f);
	check (cleared.heldLinear == 0.0f && cleared.holdRemainingMs == 0.0f,
		   "the line settles at zero past the bottom of the scale");

	// A click clears the line to zero; a decaying bar is not a new peak, and only a rise above
	// the level at the reset arms the line again (design §4.3).
	const PeakHold reset = clearPeakHold (0.4f);
	const PeakHold decaying = advancePeakHold (reset, 0.35f, 40.0f, 1000, 24.0f);
	check (decaying.heldLinear == 0.0f && decaying.holdRemainingMs == 0.0f && decaying.cleared
			   && ! peakLineShown (decaying.heldLinear, 0.35f),
		   "a cleared line stays hidden while the bar decays");
	const PeakHold flat = advancePeakHold (decaying, 0.35f, 40.0f, 1000, 24.0f);
	check (flat.heldLinear == 0.0f && flat.cleared,
		   "a flat bar does not arm a cleared line");
	const PeakHold rearmed = advancePeakHold (flat, 0.5f, 20.0f, 1000, 24.0f);
	check (! rearmed.cleared && std::abs (rearmed.heldLinear - 0.5f) < 1e-6f
			   && std::abs (rearmed.holdRemainingMs - 1000.0f) < 1e-3f,
		   "a bar rising above the reset level starts a new peak");
}

/** **The pan knob's centre-start arc** (design doc §6): no arc at centre, growing from the top in
	whichever direction the knob turned; the old start-to-pointer arc without the flag. */
void checkRotaryArc (void)
{
	using namespace toybox::ui;

	const float start = juce::MathConstants<float>::pi * 1.25f;
	const float end = juce::MathConstants<float>::pi * 2.75f;
	const float centre = (start + end) * 0.5f;

	const auto atCentre = rotaryArcSpan (0.5f, start, end, true);
	check (atCentre.from == atCentre.to, "a centred pan draws no arc");

	const auto left = rotaryArcSpan (0.25f, start, end, true);
	check (left.from < left.to && std::abs (left.to - centre) < 1e-5f
			   && std::abs (left.from - (start + 0.25f * (end - start))) < 1e-5f,
		   "turning left extends the arc from the centre down to the pointer");

	const auto right = rotaryArcSpan (0.75f, start, end, true);
	check (right.from < right.to && std::abs (right.from - centre) < 1e-5f
			   && std::abs (right.to - (start + 0.75f * (end - start))) < 1e-5f,
		   "turning right extends the arc from the centre up to the pointer");

	const auto fullLeft = rotaryArcSpan (0.0f, start, end, true);
	check (std::abs (fullLeft.from - start) < 1e-5f && std::abs (fullLeft.to - centre) < 1e-5f,
		   "the left end spans start..centre");

	const auto fullRight = rotaryArcSpan (1.0f, start, end, true);
	check (std::abs (fullRight.from - centre) < 1e-5f && std::abs (fullRight.to - end) < 1e-5f,
		   "the right end spans centre..end");

	const auto plain = rotaryArcSpan (0.5f, start, end, false);
	check (std::abs (plain.from - start) < 1e-5f && std::abs (plain.to - centre) < 1e-5f,
		   "without the centre property the arc still runs from the start of the travel");
}

/** **The mixer's channel colour and peak-line contrast** (design doc §5.3): every one of the 32
	shared colours reaches the graphic floor on the track surface the strips sit on, colours that
	already meet it are unchanged, and the peak line's base colour reaches the floor on `track()`
	in both themes (normal `primaryText`, warning `meterHigh` adjusted where it falls short). */
void checkMixerContrast (void)
{
	using namespace toybox::ui;

	for (const auto id : { theme::Id::light, theme::Id::dark })
	{
		theme::setTheme (id);

		const juce::Colour track = theme::track();
		bool keptOriginal = false;

		for (int slot = 0; slot < 32; ++slot)
		{
			const juce::Colour raw = theme::channelColor (slot);
			const juce::Colour strip = mixerStripColourForSlot (slot);

			check (theme::contrastRatio (strip, track) >= theme::kGraphicContrastFloor - 1e-6,
				   "every mixer strip colour reaches the graphic floor on the track surface");

			if (theme::contrastRatio (raw, track) >= theme::kGraphicContrastFloor)
			{
				check (strip == raw,
					   "a strip colour that already meets the floor is left unchanged");
				keptOriginal = true;
			}
		}

		check (keptOriginal, "at least one strip colour already met the floor without adjustment");

		// The no-family fallback takes the same path: secondary text, lifted to the floor.
		const juce::Colour fallback = mixerStripColourForSlot (-1);
		check (theme::contrastRatio (fallback, track) >= theme::kGraphicContrastFloor - 1e-6,
			   "the mixer's no-family fallback colour reaches the graphic floor");

		const juce::Colour normal = theme::meterPeakColour (false);
		const juce::Colour warning = theme::meterPeakColour (true);
		check (normal == theme::primaryText()
				   && theme::contrastRatio (normal, track) >= theme::kGraphicContrastFloor - 1e-6,
			   "the normal peak line is primaryText and clears the floor on the track surface");
		check (theme::contrastRatio (warning, track) >= theme::kGraphicContrastFloor - 1e-6,
			   "the above-0-dB warning peak line clears the floor on the track surface");

		if (theme::contrastRatio (theme::meterHigh(), track) >= theme::kGraphicContrastFloor)
		{
			check (warning == theme::meterHigh(),
				   "a warning colour that already meets the floor is used as is");
		}
		else
		{
			check (warning != theme::meterHigh(),
				   "a warning colour below the floor is adjusted to reach it");
		}
	}

	theme::setTheme (theme::Id::light);
}

/** **Every ComboBox popup row follows one height rule** (`ComboPopup.h`): 6 px shorter than the
	control with an 18 px floor. The settings selector heights are 28 (Language), 26 (Keyboard,
	Mixer, Oscilloscope) and 24 (Export); the helper also keeps the old 32/30 boundary covered. */
void checkComboPopupHeight (void)
{
	check (comboPopupItemHeight (32) == 26, "a 32 px ComboBox opens 26 px popup rows");
	check (comboPopupItemHeight (30) == 24, "a 30 px ComboBox opens 24 px popup rows");
	check (comboPopupItemHeight (28) == 22, "a 28 px ComboBox opens 22 px popup rows");
	check (comboPopupItemHeight (26) == 20, "a 26 px ComboBox opens 20 px popup rows");
	check (comboPopupItemHeight (24) == 18, "a 24 px ComboBox opens 18 px popup rows");
	check (comboPopupItemHeight (22) == 18 && comboPopupItemHeight (16) == 18,
		   "the popup row height has an 18 px floor");

	// The rule has to reach a plain ComboBox through the LookAndFeel, not merely exist as a
	// helper: the Settings pages' popups come from getOptionsForComboBoxPopupMenu(). Asserting
	// the returned Options' standard item height catches a lost override or a return to deriving
	// it from the closed label (which is box height - 2 in this LookAndFeel).
	ToyboxLookAndFeel lookAndFeel;
	juce::ComboBox box;
	juce::Label label;

	for (const int height : { 28, 26, 24 })
	{
		box.setBounds (0, 0, 200, height);
		label.setBounds (1, 1, 170, height - 2);

		const auto options = lookAndFeel.getOptionsForComboBoxPopupMenu (box, label);
		check (options.getStandardItemHeight() == comboPopupItemHeight (height),
			   "the LookAndFeel gives a " + juce::String (height)
				   + " px ComboBox the compact popup row height");
	}
}

/** **The redraw rate follows the view** (D10): the oscilloscope reads `scope.refreshHz`, the mixer
	and the keyboard share `keyboard.refreshHz`. Split out of `ContentSlot` so the selection is
	asserted without a Timer or a message loop. */
void checkViewRefreshRate (void)
{
	using toybox::ui::ContentView;

	check (toybox::ui::refreshHzForView (ContentView::oscilloscope, 15, 30) == 30,
		   "the oscilloscope selects its own refresh rate");
	check (toybox::ui::refreshHzForView (ContentView::mixer, 15, 30) == 15
			   && toybox::ui::refreshHzForView (ContentView::keyboard, 15, 30) == 15,
		   "the mixer and the keyboard share the keyboard refresh rate");
}

/** **The native title bar follows the palette** (design doc `2027-01-02-titlebar-theme.md` §4.1):
	`windowTop` as the caption so it meets the content gradient's top edge, `primaryText` as the
	title text, `border` as the frame, and the dark-chrome flag equal to the theme. The text has
	to clear WCAG AA on the caption, and Windows' COLORREF byte order is pinned because swapping
	red and blue still produces a plausible-looking colour. */
void checkTitleBarStyle (void)
{
	using namespace toybox::ui;

	double lightContrast = 0.0;
	double darkContrast = 0.0;

	for (const auto id : { theme::Id::light, theme::Id::dark })
	{
		theme::setTheme (id);
		const auto& palette = theme::palette();
		const auto style = toybox::standalone::titleBarStyleFor (palette, id);

		check (style.darkChrome == (id == theme::Id::dark),
			   "the title bar asks for dark chrome exactly in the dark theme");
		check (style.caption == palette.windowTop,
			   "the caption uses windowTop so it meets the content's top edge");
		check (style.text == palette.primaryText && style.border == palette.border,
			   "the title text and frame use primaryText and border");

		const double ratio = theme::contrastRatio (style.text, style.caption);
		check (ratio >= 4.5, "the title text clears 4.5:1 on the caption in both themes");

		if (id == theme::Id::light)
		{
			lightContrast = ratio;
		}
		else
		{
			darkContrast = ratio;
		}
	}

	check (std::abs (lightContrast - 16.02) < 0.01 && std::abs (darkContrast - 6.75) < 0.01,
		   "the title text contrast matches the design's values (16.02 / 6.75)");

	check (toybox::standalone::colorRefFor (juce::Colour (0xff262a32)) == 0x00322A26u
			   && toybox::standalone::colorRefFor (juce::Colour (0xfff9f9fc)) == 0x00FCF9F9u
			   && toybox::standalone::colorRefFor (juce::Colour (0xff1d1d1f)) == 0x001F1D1Du,
		   "colorRefFor writes Windows' 0x00BBGGRR byte order");
	check (toybox::standalone::colorRefFor (juce::Colour (0x801d1d1f)) == 0x001F1D1Du,
		   "colorRefFor drops alpha, because DWM caption colours are opaque");

	theme::setTheme (theme::Id::light);
}

int main()
{
	const juce::ScopedJuceInitialiser_GUI init;

	std::printf ("VGMToybox button paint test\n");

	// Isolated settings - see TestSettings.h.
	const toybox::test::ScopedSettingsDirectory settings;
	checkTheFace();
	checkTheOtherStates();
	checkTheGlow();
	checkTheCompactGlow();
	checkTheWidget();
	checkTheMidiGlyphs();
	checkTheMidiMenu();
	checkTheSyncedCombo();
	checkChannelNameLayout();
	checkChannelGlyphMapping();
	checkNoteNames();
	checkScopeLayout();
	checkScopePalette();
	checkChannelContrast();
	checkPeakHold();
	checkRotaryArc();
	checkMixerContrast();
	checkComboPopupHeight();
	checkViewRefreshRate();
	checkTitleBarStyle();
	renderChannelGlyphSheet();

	std::printf ("Result    : %s\n", (toybox::test::failures() == 0) ? "all checks passed" : "FAILURES");
	return (toybox::test::failures() == 0) ? 0 : 1;
}
