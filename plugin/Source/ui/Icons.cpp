#include "Icons.h"

#include <array>
#include <cmath>

namespace toybox::ui
{

namespace
{
	/** Appends the lower half of an ellipse, from its left end to its right end.

		Written as two cubics rather than through Path::addCentredArc because the direction that
		helper sweeps is easy to get backwards, and a drum whose body curves the wrong way is not
		a drum. Kappa is the standard circle-to-bezier constant.
	*/
	void addLowerHalfEllipse (juce::Path& path, float centreX, float centreY,
							  float radiusX, float radiusY)
	{
		constexpr float kappa = 0.5523f;

		path.cubicTo (centreX - radiusX, centreY + radiusY * kappa,
					  centreX - radiusX * kappa, centreY + radiusY,
					  centreX, centreY + radiusY);
		path.cubicTo (centreX + radiusX * kappa, centreY + radiusY,
					  centreX + radiusX, centreY + radiusY * kappa,
					  centreX + radiusX, centreY);
	}
} // namespace

void drawRepeatGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	g.setColour (colour);

	juce::Path ring;
	ring.addRoundedRectangle (iconArea.getX(), iconArea.getY(), iconArea.getWidth(), iconArea.getHeight(),
							  iconArea.getWidth() * 0.34f);
	g.strokePath (ring, juce::PathStrokeType (juce::jmax (1.1f, iconArea.getWidth() * 0.12f),
											  juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

	const float head = iconArea.getWidth() * 0.36f;
	juce::Path heads;
	heads.addTriangle (iconArea.getRight() - head, iconArea.getY() - head * 0.5f,
					   iconArea.getRight() - head, iconArea.getY() + head * 0.5f,
					   iconArea.getRight(), iconArea.getY());
	heads.addTriangle (iconArea.getX() + head, iconArea.getBottom() - head * 0.5f,
					   iconArea.getX() + head, iconArea.getBottom() + head * 0.5f,
					   iconArea.getX(), iconArea.getBottom());
	g.fillPath (heads);
}

void drawPlayStartGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	g.setColour (colour);

	const float barWidth = juce::jmax (1.2f, iconArea.getWidth() * 0.18f);
	g.fillRoundedRectangle (iconArea.removeFromLeft (barWidth), barWidth * 0.5f);

	iconArea.removeFromLeft (iconArea.getWidth() * 0.16f);
	juce::Path head;
	head.addTriangle (iconArea.getX(), iconArea.getY(),
					  iconArea.getX(), iconArea.getBottom(),
					  iconArea.getRight(), iconArea.getCentreY());
	g.fillPath (head);
}

namespace
{
	/** The three heights the fan-in/fan-out glyphs connect (top, middle, bottom lane). */
	std::array<float, 3> laneCentres (juce::Rectangle<float> iconArea, float lineWidth)
	{
		return { iconArea.getY() + lineWidth * 0.5f,
				 iconArea.getCentreY(),
				 iconArea.getBottom() - lineWidth * 0.5f };
	}
}

void drawSpreadOutputsGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	// one source bus on the left, fanning out into three output buses
	g.setColour (colour);

	const float lineWidth = juce::jmax (1.2f, iconArea.getWidth() * 0.11f);
	const float sourceX = iconArea.getX();
	const float splitX = iconArea.getX() + iconArea.getWidth() * 0.42f;
	const float headLength = lineWidth * 2.6f;
	const float endX = iconArea.getRight() - headLength * 0.9f;
	const float centreY = iconArea.getCentreY();
	const auto lanes = laneCentres (iconArea, lineWidth);

	// the source (a vertical bar hugging the left edge)
	g.fillRoundedRectangle (sourceX, iconArea.getY(), lineWidth, iconArea.getHeight(), lineWidth * 0.5f);

	juce::Path fan;

	for (float y : lanes)
	{
		fan.startNewSubPath (sourceX + lineWidth, centreY);
		fan.lineTo (splitX, y);
		fan.lineTo (endX, y);
	}

	g.strokePath (fan, juce::PathStrokeType (lineWidth, juce::PathStrokeType::curved,
											 juce::PathStrokeType::rounded));

	for (float y : lanes)
	{
		juce::Path arrow;
		arrow.addTriangle (endX, y - headLength * 0.5f,
						   endX, y + headLength * 0.5f,
						   endX + headLength * 0.9f, y);
		g.fillPath (arrow);
	}
}

void drawMergeToMasterGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	// three tracks on the left converging into the one master bus on the right
	g.setColour (colour);

	const float lineWidth = juce::jmax (1.2f, iconArea.getWidth() * 0.11f);
	const float headLength = lineWidth * 2.6f;
	const float startX = iconArea.getX() + headLength * 0.2f;
	const float mergeX = iconArea.getX() + iconArea.getWidth() * 0.58f;
	const float busX = iconArea.getRight() - lineWidth;
	const float centreY = iconArea.getCentreY();
	const auto lanes = laneCentres (iconArea, lineWidth);

	juce::Path merge;

	for (float y : lanes)
	{
		merge.startNewSubPath (startX, y);
		merge.lineTo (mergeX, centreY);
		merge.lineTo (busX, centreY);
	}

	g.strokePath (merge, juce::PathStrokeType (lineWidth, juce::PathStrokeType::curved,
											   juce::PathStrokeType::rounded));

	// the destination (the master bus, a vertical bar hugging the right edge)
	g.fillRoundedRectangle (busX, iconArea.getY(), lineWidth, iconArea.getHeight(), lineWidth * 0.5f);
}

void drawSlidersGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	g.setColour (colour);

	const float lineWidth = juce::jmax (1.0f, iconArea.getWidth() * 0.10f);
	const float knobWidth = juce::jmax (3.0f, iconArea.getWidth() * 0.36f);
	const float knobHeight = juce::jmax (2.5f, iconArea.getHeight() * 0.20f);
	const float knobCentres[] = { 0.30f, 0.68f, 0.46f };

	for (int i = 0; i < 3; ++i)
	{
		const float x = iconArea.getX() + iconArea.getWidth() * (0.20f + 0.30f * (float) i);

		// the fader rail
		g.fillRoundedRectangle (x - lineWidth * 0.5f, iconArea.getY(),
								lineWidth, iconArea.getHeight(), lineWidth * 0.5f);
		// the knob, wide enough to read as one at this size
		const float knobY = iconArea.getY() + knobCentres[i] * (iconArea.getHeight() - knobHeight);
		g.fillRoundedRectangle (x - knobWidth * 0.5f, knobY, knobWidth, knobHeight, knobHeight * 0.35f);
	}
}

void drawMelodyGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	g.setColour (colour);

	// Three white keys with two black ones: the fewest that still reads as a keyboard at 15 px.
	// Four white keys would need the black keys narrower than the gaps between them, and a key that
	// is barely wider than a separator turns the whole mark into a barcode.
	const float width = iconArea.getWidth();
	const float height = iconArea.getHeight();
	const float lineWidth = juce::jmax (1.0f, width * 0.075f);
	const float left = iconArea.getX() + width * 0.03f;
	const float right = iconArea.getRight() - width * 0.03f;
	const float top = iconArea.getY() + height * 0.14f;
	const float bottom = iconArea.getY() + height * 0.86f;
	const int whiteKeys = 3;

	juce::Path body;
	body.addRoundedRectangle (left, top, right - left, bottom - top, width * 0.10f);
	g.strokePath (body, juce::PathStrokeType (lineWidth, juce::PathStrokeType::curved,
											  juce::PathStrokeType::rounded));

	// The white-key separators run the full height of the body and the black keys are painted over
	// them: their visible part then starts exactly where a black key ends, with no gap in between,
	// which is how a keyboard seen from above looks. Two smaller things the size forces:
	//   - the separator is snapped to a pixel column (`floor (x) + 0.5f`) and drawn with the frame's
	//     pen; a one-pixel line that lands across two columns comes out as two half-lit greys, which
	//     at 15 px is no line at all;
	//   - the key is wider than the line, so it hides the line completely along its own height
	//     instead of letting a lighter stripe show through.
	const float separatorWidth = lineWidth;
	const float blackWidth = width * 0.20f;
	const float blackHeight = (bottom - top) * 0.44f;
	for (int gap = 1; gap < whiteKeys; ++gap)
	{
		const float rawX = left + (right - left) * (float) gap / (float) whiteKeys;
		const float x = std::floor (rawX) + 0.5f;
		g.drawLine (x, top, x, bottom, separatorWidth);
		g.fillRect (x - blackWidth * 0.5f, top, blackWidth, blackHeight);
	}
}

void drawDrumGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	// The same geometry as the 16 x 16 SVG this was meant to be, built here instead: JUCE's SVG
	// reader produced nothing for it. Design coordinates are kept so the numbers still match the
	// artwork, and the whole path is scaled at the end rather than each value.
	constexpr float kDesign = 16.0f;
	constexpr float kLeft = 3.0f;
	constexpr float kRight = 13.0f;
	constexpr float kHeadY = 4.6f;
	constexpr float kBodyBottom = 10.0f;
	constexpr float kRadiusX = 5.0f;
	constexpr float kRadiusY = 1.4f;
	constexpr float kHoopY = 6.3f;
	constexpr float kFootY = 14.2f;

	const float scale = juce::jmin (iconArea.getWidth (), iconArea.getHeight ()) / kDesign;

	if (scale <= 0.0f)
	{
		return;
	}

	juce::Path path;

	// Body: straight sides, ending in the lower half of the same ellipse as the head.
	path.startNewSubPath (kLeft, kHeadY);
	path.lineTo (kLeft, kBodyBottom);
	addLowerHalfEllipse (path, (kLeft + kRight) * 0.5f, kBodyBottom, kRadiusX, kRadiusY);
	path.lineTo (kRight, kHeadY);

	// Head.
	path.addEllipse (kLeft, kHeadY - kRadiusY, kRight - kLeft, kRadiusY * 2.0f);

	// Upper hoop.
	path.startNewSubPath (kLeft, kHoopY);
	addLowerHalfEllipse (path, (kLeft + kRight) * 0.5f, kHoopY, kRadiusX, kRadiusY * 0.5f);

	// Two legs. This is what separates a drum from a database icon: a cylinder on its own says
	// storage, and what says snare is that it stands on something.
	path.startNewSubPath (kLeft + 0.6f, kBodyBottom + 0.6f);
	path.lineTo (kLeft - 0.7f, kFootY);

	path.startNewSubPath (kRight - 0.6f, kBodyBottom + 0.6f);
	path.lineTo (kRight + 0.7f, kFootY);

	path.applyTransform (juce::AffineTransform::scale (scale)
							 .translated (iconArea.getCentreX () - kDesign * 0.5f * scale,
										  iconArea.getCentreY () - kDesign * 0.5f * scale));

	// Strokes, not fills: one ink colour then serves both palettes, and line art holds up at the
	// ten pixels a strip badge allows where a filled silhouette turns into a blob.
	g.setColour (colour);
	g.strokePath (path, juce::PathStrokeType (juce::jmax (1.0f, 1.35f * scale),
											  juce::PathStrokeType::curved,
											  juce::PathStrokeType::rounded));
}

void drawSampleGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	g.setColour (colour);

	// A sample, not a note: one full-height attack and the burst that follows it, decaying. A
	// symmetric wave would read as "audio"; the flat tail is what says "one sample fired".
	const float width = iconArea.getWidth();
	const float height = iconArea.getHeight();
	const float lineWidth = juce::jmax (1.1f, width * 0.085f);
	const float centreY = iconArea.getCentreY();
	const float attackX = iconArea.getX() + width * 0.16f;
	const float right = iconArea.getRight() - width * 0.03f;

	g.drawLine (attackX, iconArea.getY() + height * 0.06f, attackX,
				iconArea.getBottom() - height * 0.06f, lineWidth);

	juce::Path wave;
	const int steps = 48;
	for (int step = 0; step <= steps; ++step)
	{
		const float t = (float) step / (float) steps;
		const float x = attackX + (right - attackX) * t;
		const float amplitude = height * 0.50f * std::exp (-2.0f * t) + height * 0.02f;
		const float y = centreY - amplitude * std::sin (t * juce::MathConstants<float>::pi * 3.0f);
		if (step == 0)
		{
			wave.startNewSubPath (x, y);
		}
		else
		{
			wave.lineTo (x, y);
		}
	}

	g.strokePath (wave, juce::PathStrokeType (lineWidth, juce::PathStrokeType::curved,
											  juce::PathStrokeType::rounded));
}

void drawMidiGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	g.setColour (colour);

	// The DIN connector the mark stands for: the ring, five contacts across the top half and the
	// alignment notch at the bottom. Two shapes, both filled - at menu size the dots are the part
	// that makes it read as MIDI rather than as a plain circle.
	const float width = iconArea.getWidth();
	const float height = iconArea.getHeight();
	const float lineWidth = juce::jmax (1.0f, width * 0.075f);
	const float radius = juce::jmin (width, height) * 0.42f;
	const float centreX = iconArea.getCentreX();
	const float centreY = iconArea.getCentreY();

	juce::Path ring;
	ring.addEllipse (centreX - radius, centreY - radius, radius * 2.0f, radius * 2.0f);
	g.strokePath (ring, juce::PathStrokeType (lineWidth, juce::PathStrokeType::curved,
											  juce::PathStrokeType::rounded));

	// 180, 135, 90, 45, 0 degrees: the contacts, left to right across the top half. The DIN has
	// five; below about twelve pixels five dots merge into a line, so three are drawn instead -
	// the ring and the notch are what still make it read as a connector at that size.
	const float fiveAngles[] = { 180.0f, 135.0f, 90.0f, 45.0f, 0.0f };
	const float threeAngles[] = { 180.0f, 90.0f, 0.0f };

	const bool roomForFive = juce::jmin (width, height) >= 12.0f;
	const int contactCount = roomForFive ? 5 : 3;
	const float* contactAngles = roomForFive ? fiveAngles : threeAngles;

	const float contactRadius = juce::jmax (0.7f, radius * 0.19f);
	juce::Path contacts;

	for (int i = 0; i < contactCount; ++i)
	{
		const float radians = juce::degreesToRadians (contactAngles[i]);
		const float x = centreX + std::cos (radians) * radius * 0.58f;
		const float y = centreY - std::sin (radians) * radius * 0.58f;
		contacts.addEllipse (x - contactRadius, y - contactRadius, contactRadius * 2.0f,
							 contactRadius * 2.0f);
	}
	g.fillPath (contacts);

	// The alignment notch: the one detail that says "DIN connector" rather than "circle with dots".
	// Its height has a floor of its own - at badge size radius * 0.24 is under a pixel, and a notch
	// that cannot be seen leaves a ring that could be anything.
	g.fillRect (centreX - radius * 0.36f, centreY + radius * 0.66f, radius * 0.72f,
				juce::jmax (1.2f, radius * 0.24f));
}

namespace
{
	/** How much of the box the overlay takes. The mark is the subject and gets the whole face; the
		overlay is a subscript on its bottom-right corner. */
	constexpr float kOverlayShare = 0.48f;

	/** The corner the overlay sits in - the bottom-right `kOverlayShare` of the box. */
	juce::Rectangle<float> overlayAreaOf (juce::Rectangle<float> iconArea)
	{
		const float size = iconArea.getWidth() * kOverlayShare;
		return iconArea.removeFromRight (size).removeFromBottom (size);
	}

	/** A pad in the button's own colour under the overlay.

		The overlay is drawn *on top of* the DIN mark, and both are thin lines in one colour: without
		a pad the two read as a tangle rather than as two layers. The pad is the face the button
		already has, so it disappears - except for the instant a press darkens that face, where a
		slightly lighter square shows. That was judged better than giving up the layering.
	*/
	void drawOverlayPad (juce::Graphics& g, juce::Rectangle<float> overlayArea, juce::Colour backdrop)
	{
		// Just enough to separate the two layers: a pad that reaches past the overlay's own bounds
		// cuts a visible square out of the ring, which reads as damage rather than as a layer.
		g.setColour (backdrop);
		g.fillRoundedRectangle (overlayArea.expanded (0.6f), 3.0f);
	}

	/** The standard "not this" mark: a ring with the diagonal through it. */
	void drawProhibitedGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
	{
		g.setColour (colour);

		const float lineWidth = juce::jmax (1.0f, juce::jmin (iconArea.getWidth(),
															 iconArea.getHeight()) * 0.13f);
		const float radius = juce::jmin (iconArea.getWidth(), iconArea.getHeight()) * 0.46f;
		const float centreX = iconArea.getCentreX();
		const float centreY = iconArea.getCentreY();

		juce::Path ring;
		ring.addEllipse (centreX - radius, centreY - radius, radius * 2.0f, radius * 2.0f);
		g.strokePath (ring, juce::PathStrokeType (lineWidth, juce::PathStrokeType::curved,
												  juce::PathStrokeType::rounded));

		juce::Path slash;
		slash.startNewSubPath (centreX - radius * 0.70f, centreY + radius * 0.70f);
		slash.lineTo (centreX + radius * 0.70f, centreY - radius * 0.70f);
		g.strokePath (slash, juce::PathStrokeType (lineWidth, juce::PathStrokeType::curved,
												   juce::PathStrokeType::rounded));
	}

	/** The mark, filling most of the box - at this size it keeps all five contacts. */
	void drawMidiMarkUnder (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
	{
		drawMidiGlyph (g, iconArea.reduced (iconArea.getWidth() * 0.10f), colour);
	}
}

void drawMidiSequentialGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea,
							  juce::Colour colour, juce::Colour backdrop)
{
	// The mark underneath says *which protocol*; the fan-out on top says what happens to the signal.
	// Same order as the reference: the mark is the subject, the arrows are the overlay.
	drawMidiMarkUnder (g, iconArea, colour);

	const auto overlay = overlayAreaOf (iconArea);
	drawOverlayPad (g, overlay, backdrop);
	drawSpreadOutputsGlyph (g, overlay, colour);
}

void drawMidiAllToOneGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea,
							juce::Colour colour, juce::Colour backdrop)
{
	drawMidiMarkUnder (g, iconArea, colour);

	const auto overlay = overlayAreaOf (iconArea);
	drawOverlayPad (g, overlay, backdrop);
	drawMergeToMasterGlyph (g, overlay, colour);
}

void drawMidiOffGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea,
					   juce::Colour colour, juce::Colour backdrop)
{
	drawMidiMarkUnder (g, iconArea, colour);

	const auto overlay = overlayAreaOf (iconArea);
	drawOverlayPad (g, overlay, backdrop);
	drawProhibitedGlyph (g, overlay, colour);
}

juce::Image midiGlyphImage (int pixels, juce::Colour colour)
{
	juce::Image image (juce::Image::ARGB, juce::jmax (8, pixels), juce::jmax (8, pixels), true);
	juce::Graphics g (image);
	drawMidiGlyph (g, juce::Rectangle<float> ((float) image.getWidth(), (float) image.getHeight()),
				   colour);
	return image;
}

void drawSyncGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	// Two interlocking links, drawn as two pills overlapping in the middle: a real chain is drawn
	// on the diagonal, which at 16 px turns into an unreadable blob - two pills still read as
	// "linked" at this size.
	g.setColour (colour);

	const float thickness = juce::jmax (1.1f, iconArea.getWidth() * 0.12f);
	const float pillWidth = iconArea.getWidth() * 0.60f;
	const float pillHeight = iconArea.getHeight() * 0.48f;
	const float top = iconArea.getCentreY() - pillHeight * 0.5f;

	const auto left = juce::Rectangle<float> (iconArea.getX(), top, pillWidth, pillHeight)
						  .reduced (thickness * 0.5f);
	const auto right = juce::Rectangle<float> (iconArea.getRight() - pillWidth, top, pillWidth, pillHeight)
						   .reduced (thickness * 0.5f);

	g.drawRoundedRectangle (left, left.getHeight() * 0.5f, thickness);
	g.drawRoundedRectangle (right, right.getHeight() * 0.5f, thickness);
}

void drawCueGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	// A flag on a pole - the marker a DAW puts on the timeline. Only two shapes, so it stays
	// sharp at 16 px, and it cannot be confused with the loop glyph next to it.
	g.setColour (colour);

	const float thickness = juce::jmax (1.2f, iconArea.getWidth() * 0.12f);
	const float poleX = iconArea.getX() + thickness * 0.5f;

	g.fillRoundedRectangle (poleX - thickness * 0.5f, iconArea.getY(), thickness, iconArea.getHeight(),
							thickness * 0.5f);

	const float pennantTop = iconArea.getY() + iconArea.getHeight() * 0.06f;
	const float pennantBottom = iconArea.getY() + iconArea.getHeight() * 0.46f;

	juce::Path pennant;
	pennant.addTriangle (poleX + thickness * 0.5f, pennantTop,
						 iconArea.getRight(), (pennantTop + pennantBottom) * 0.5f,
						 poleX + thickness * 0.5f, pennantBottom);
	g.fillPath (pennant);
}

void drawDcBlockGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	// The response of a one-pole high pass: nothing at zero, a rise, then flat.
	juce::Path path;

	path.startNewSubPath (iconArea.getX (), iconArea.getBottom ());
	path.lineTo (iconArea.getX () + iconArea.getWidth () * 0.42f, iconArea.getY ());
	path.lineTo (iconArea.getRight (), iconArea.getY ());

	g.setColour (colour);
	g.strokePath (path, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved,
											  juce::PathStrokeType::rounded));

	// The axis it is a response against.
	g.setColour (colour.withAlpha (0.45f));
	g.fillRect (juce::Rectangle<float> (iconArea.getX (), iconArea.getBottom () - 0.8f,
										iconArea.getWidth (), 0.8f));
}

namespace
{
	/** **The reference gear silhouette**, from `assets/icon/settings-svgrepo-com.svg`: an
		eight-tooth band around a central ring, filled rather than drawn as strokes.

		The SVG's viewBox is 478.703 units wide. Each contour is stored as half a tooth in viewBox
		units relative to the centre: from the tooth's centre on the +x axis to the adjacent valley
		centre at 22.5 degrees. `addSettingsGearContour()` mirrors and rotates that half eight
		times, so the profile stays symmetric at every size and the table repeats no points.
	*/
	constexpr float kSettingsViewBox = 478.703f;
	constexpr float kSettingsGearBand = 26.8f;
	constexpr float kSettingsRingOuter = 103.3f;
	constexpr float kSettingsRingInner = 76.3f;

	struct SettingsGearPoint
	{
		float x;
		float y;
	};

	constexpr SettingsGearPoint kSettingsGearOuter[]
	{
		{ 239.35f, 0.00f }, { 239.35f, 21.05f }, { 238.61f, 27.66f }, { 236.50f, 33.76f },
		{ 233.16f, 39.20f }, { 228.25f, 44.18f }, { 222.83f, 47.63f }, { 216.63f, 49.85f },
		{ 181.05f, 55.85f }, { 175.09f, 72.41f },
	};

	constexpr SettingsGearPoint kSettingsGearInner[]
	{
		{ 212.60f, 0.00f }, { 212.55f, 21.05f }, { 211.97f, 22.72f }, { 210.53f, 23.62f },
		{ 168.10f, 30.69f }, { 163.14f, 32.70f }, { 160.29f, 35.23f }, { 158.26f, 38.47f },
		{ 154.32f, 51.46f }, { 150.35f, 62.10f },
	};

	/** One closed gear contour: for each tooth the half-profile out to the valley, then its
		mirror about the next tooth's axis back to that tooth's centre. */
	template <size_t N>
	void addSettingsGearContour (juce::Path& path, const SettingsGearPoint (&half)[N],
								 juce::Point<float> centre, float scale)
	{
		constexpr float toothStep = juce::MathConstants<float>::twoPi / 8.0f;
		bool started = false;

		const auto addPoint = [&path, centre, scale, &started] (float angle,
																const SettingsGearPoint& point,
																bool mirror)
		{
			const float x = point.x;
			const float y = mirror ? -point.y : point.y;
			const float cos = std::cos (angle);
			const float sin = std::sin (angle);
			const juce::Point<float> placed (centre.x + (x * cos - y * sin) * scale,
											 centre.y + (x * sin + y * cos) * scale);

			if (! started)
			{
				path.startNewSubPath (placed);
				started = true;
			}
			else
			{
				path.lineTo (placed);
			}
		};

		for (int tooth = 0; tooth < 8; ++tooth)
		{
			const float base = (float) tooth * toothStep;

			for (size_t i = 0; i < N; ++i)
			{
				addPoint (base, half[i], false);
			}

			for (size_t i = N - 1; i > 1; --i)
			{
				addPoint (base + toothStep, half[i - 1], true);
			}
		}

		path.closeSubPath();
	}
}

void drawSettingsGlyph (juce::Graphics& g, juce::Rectangle<float> iconArea, juce::Colour colour)
{
	// **Filled, not stroked like the old ring-and-spokes mark**: the reference gear is a solid
	// silhouette whose eight rounded teeth and central ring read at the button's ~13 px glyph.
	// Filling even-odd lets the inner gear contour cut the band's hole and the two ring circles
	// form the annulus in one path.
	const float side = juce::jmin (iconArea.getWidth(), iconArea.getHeight());
	const float scale = side / kSettingsViewBox;
	const juce::Point<float> centre (iconArea.getCentreX(), iconArea.getCentreY());

	juce::Path gear;
	addSettingsGearContour (gear, kSettingsGearOuter, centre, scale);
	addSettingsGearContour (gear, kSettingsGearInner, centre, scale);

	const float ringOuter = kSettingsRingOuter * scale;
	const float ringInner = kSettingsRingInner * scale;
	gear.addEllipse (centre.x - ringOuter, centre.y - ringOuter, ringOuter * 2.0f, ringOuter * 2.0f);
	gear.addEllipse (centre.x - ringInner, centre.y - ringInner, ringInner * 2.0f, ringInner * 2.0f);
	gear.setUsingNonZeroWinding (false);

	g.setColour (colour);
	g.fillPath (gear);

	// The SVG's band is 26.8/478.7 of the icon - under 1 px at a ~13 px glyph. A hairline stroke
	// brings it back to the 1 px floor the channel glyphs use without changing the outline above
	// roughly 20 px.
	const float extra = juce::jmax (0.0f, 1.0f - kSettingsGearBand * scale);

	if (extra > 0.0f)
	{
		g.strokePath (gear, juce::PathStrokeType (extra, juce::PathStrokeType::curved,
												  juce::PathStrokeType::rounded));
	}
}

} // namespace toybox::ui
