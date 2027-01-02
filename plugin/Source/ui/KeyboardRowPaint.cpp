#include "KeyboardRowPaint.h"

#include "ButtonPaint.h"
#include "ChannelGlyphs.h"
#include "KeyboardLayout.h"
#include "i18n/LanguageManager.h"
#include "SoftShadow.h"
#include "Theme.h"
#include "playback/WaveShape.h"

namespace toybox::ui::keyboard
{

namespace
{
	/** The window the waveform is drawn in: a shade off the card, a hairline, and a soft shading
		along the top edge. Enough to read as something seen through glass, and cheap - nothing is
		blurred, because the surface behind it is a flat colour. */
	constexpr float kWindowRadius = 4.0f;
	constexpr float kWindowShadeDepth = 7.0f;
	constexpr float kWindowShadeAlpha = 0.12f;

	/** Inside that window the cycle is inset so the line does not touch the frame. */
	constexpr int kCycleInsetX = 4;
	constexpr int kCycleInsetY = 3;

	/** A level under this is silence rather than a quiet note. */
	constexpr float kSilenceLevel = 0.001f;

	/** The row's card: the material the mixer strips use, with the same gaussian shadow. */
	constexpr int kTileShadowBlur = 6;
	constexpr int kTileShadowOffsetY = 2;
	constexpr float kTileTintAlpha = 0.32f;
	constexpr float kTileBorderAlpha = 0.6f;

	/** A waveform's ink: the channel colour, dimmed when the channel is quiet, lifted to the
		graphic floor while active so a dark or pale palette slot still reads as a trace. */
	juce::Colour waveColour (const playback::ChannelState& channel, juce::Colour channelColour)
	{
		if (! channel.active)
		{
			return channelColour.withAlpha (kInactiveWaveAlpha);
		}

		return theme::readableColor (channelColour, waveBackground (),
									 theme::kGraphicContrastFloor, kActiveFillAlpha)
			.withAlpha (kActiveFillAlpha);
	}
}

void paintGroupHeader (juce::Graphics& g, const Row& row, int channelCount)
{
	const int count = juce::jlimit (0, 32, channelCount);

	const auto area = row.area;

	g.setColour (theme::secondaryText ().withAlpha (0.28f));
	g.fillRoundedRectangle (area.toFloat (), theme::buttonRadius);

	g.setColour (theme::primaryText ());
	g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
	g.drawText (row.title, area.reduced (10, 0), juce::Justification::centredLeft, false);

	g.setColour (theme::secondaryText ());
	g.setFont (juce::Font (juce::FontOptions (11.0f)));
	g.drawText (juce::String (count) + " ch", area.reduced (10, 0),
				juce::Justification::centredRight, false);
}

void paintChannelRow (juce::Graphics& g,
					  const Row& row,
					  const playback::ChannelState& channel,
					  bool muted,
					  bool soloed,
					  int octaveShift,
					  RowHover hover,
					  bool waveHovered,
					  juce::Colour channelColour,
					  const KeyPainter& paintKeys,
					  RowPaintCache& cache)
{
	const bool audible = channel.active && channel.volume > kSilenceLevel;

	// A tile per row, with its shadow drawn through the same helper the cards use - a real
	// gaussian blur, not a second rectangle pretending to be one. The shadow stays inside the
	// row's own height, so nothing gets cut off.
	//
	// Through the cache, though: this row is repainted thirty times a second and its shadow is a
	// function of its rectangle and the palette, never of the audio. Twenty-six real blurs per
	// frame is what the GPU report was about.
	const auto tile = row.area.reduced (0, 2).toFloat ();

	drawCachedShadow (g, cache.tileShadow, tile, theme::buttonRadius, theme::cardKeyShadow (),
					  kTileShadowBlur, juce::Point<int> (0, kTileShadowOffsetY));

	g.setColour (theme::track ().withAlpha (kTileTintAlpha));
	g.fillRoundedRectangle (tile, theme::buttonRadius);
	g.setColour (theme::cardBorder ().withAlpha (kTileBorderAlpha));
	g.drawRoundedRectangle (tile.reduced (0.5f), theme::buttonRadius, 1.0f);

	const auto ink = audible ? theme::primaryText () : theme::secondaryText ();

	g.setColour (ink);
	g.setFont (juce::Font (juce::FontOptions (12.0f)));

	// The type mark sits against the name, the same pairing the mixer strips use - the name is the
	// anchor and the mark hangs off its left, so the two read as one label. Smaller than the mixer's
	// 16 px because these rows are shorter and the name has to keep its room.
	auto nameArea = row.name;

	if (channel.channelKind != chips::ChannelKind::unknown)
	{
		constexpr int kMarkSize = 14;
		constexpr int kMarkGap = 4;

		const auto mark = nameArea.removeFromLeft (kMarkSize);

		// **Not `ink`.** That follows the row's state - a silent channel's name is secondary grey -
		// and a 1 px line in secondary grey on a light card is invisible, which read as "this row
		// has no mark" for every channel that was not sounding. The mark keeps one colour of its
		// own, the same one the mixer strips use.
		drawChannelGlyph (g, chips::familyOf (channel.channelKind),
						  { (float) mark.getX (), (float) mark.getCentreY () - (float) kMarkSize * 0.5f,
							(float) kMarkSize, (float) kMarkSize },
						  theme::primaryText ().withAlpha (0.75f));

		nameArea.removeFromLeft (kMarkGap);
	}

	g.drawText (juce::String (channel.name), nameArea, juce::Justification::centredLeft, false);

	paintToggle (g, row.mute, "M", muted, true, hover.mute);
	paintToggle (g, row.solo, "S", soloed, false, hover.solo);

	// The note, or a dash when the channel has no pitch to speak of.
	//
	// **Drawn while the walk is still running, in the quiet colour.** A DPCM note is named after the
	// sample slot the scan assigns it, and that number does not exist until the walk over the song
	// finishes - which is tens of seconds on a five-minute song, because it executes the driver for
	// the whole length. This cell used to say "analysing" for that entire time, and a row holding
	// one word for half a minute reads as stuck rather than busy.
	//
	// What the row does have before the scan lands is the sample's own pitch, taken from the
	// address and rate it was started at. That is not a guess: it is the frequency the bytes are
	// read at. Only the *name* is provisional - the slot - so the note is drawn in the secondary
	// colour until the numbering arrives, and switches to the primary one after.
	g.setColour (channel.note >= 0 && ! channel.analysing ? theme::primaryText ()
														  : theme::secondaryText ());
	g.setFont (juce::Font (juce::FontOptions (12.5f, juce::Font::bold)));
	g.drawText (midiNoteName (channel.note, octaveShift), row.note,
				juce::Justification::centred, false);

	paintWave (g, row.wave, channel, cache.wave, waveHovered, channelColour);

	if (paintKeys != nullptr)
	{
		// A lit key means "this note is sounding", the same thing the waveform's colour means and
		// the same thing `audible` above decides. Passing the note alone kept the key lit after the
		// sound had stopped, because a decoder's pitch registers go on holding their last value -
		// most visibly on a drum, whose note comes from the song's sample table rather than from a
		// register that ever clears.
		paintKeys (g, row.keys, audible ? channel.note : -1, channelColour);
	}

	paintMeter (g, row.meter, channel, channelColour);
}

void paintToggle (juce::Graphics& g, juce::Rectangle<int> area,
				  const char* letter, bool on, bool mute, bool hovered)
{
	if (on)
	{
		drawButtonGlow (g, area, mute ? theme::muteGlow () : theme::soloGlow (),
						theme::compactGlowBlur);
	}

	ButtonFace face;
	face.level = on ? ButtonLevel::filled : ButtonLevel::material;
	face.toggled = on;
	face.hovered = hovered;
	face.fill = mute ? theme::mute () : theme::solo ();

	drawButtonFace (g, area.toFloat (), face);

	g.setColour (on ? (mute ? theme::onAccent () : theme::primaryText ()) : theme::secondaryText ());
	g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
	g.drawText (letter, area, juce::Justification::centred, false);
}

namespace
{
	/** How many points a row draws, whatever the cycle's own length is.

		A stored table is at most 256, so this only bites on samples: a DPCM hit is up to 32648
		points and the window is about a hundred and twenty pixels wide, where that many segments
		overlap into a smear. The file keeps every point - this decides only what a row can show.
	*/
	constexpr std::size_t kDisplayPoints = 128;

	/** Builds one cycle's line in coordinates local to its window - origin at the top left, no
		knowledge of where the window is on screen.

		That distinction is the whole point. When this took a rectangle it wrote absolute positions
		into the path, and the cache key was the window's size - so scrolling the list moved the
		window, the size stayed the same, the cache was still thought good, and the line was stroked
		at the row's previous height. Two lines per row, one of them forty pixels below the other.
	*/
	/** One column wide per pixel, filled between its quietest and loudest point.

		A filled column is how a sampler draws a sample: the ribbon is the range the sound swung
		through in that pixel, so a decay narrows and a sustain stays wide. Drawn as a line through
		the peaks instead, the same data reads as a thin squiggle and the size is lost.
	*/
	void buildFilledPath (juce::Path& path, int width, int height,
						 const std::vector<playback::waveform::Column>& columns)
	{
		path.clear ();

		const auto count = (int) columns.size ();

		if (count == 0)
		{
			return;
		}

		const float half = (float) height * 0.5f - 2.0f;
		const float span = (float) width / (float) count;

		const auto yOf = [height, half] (float level)
		{
			return (float) height * 0.5f - juce::jlimit (-1.0f, 1.0f, level) * half;
		};

		// The upper edge, left to right.
		for (int i = 0; i < count; ++i)
		{
			const float x = span * (float) i;

			if (i == 0)
			{
				path.startNewSubPath (x, yOf (columns[(std::size_t) i].max));
			}
			else
			{
				path.lineTo (x, yOf (columns[(std::size_t) i].max));
			}
		}

		// And the lower edge back, so the fill closes on itself. A column whose two values are the
		// same - one point of a stored table, or a sample that did not move - has no height to fill,
		// so it is given a pixel: the row would otherwise show nothing where the wave is flat.
		for (int i = count - 1; i >= 0; --i)
		{
			const float top = yOf (columns[(std::size_t) i].max);
			const float bottom = (std::max) (yOf (columns[(std::size_t) i].min), top + 1.0f);

			path.lineTo (span * (float) i, bottom);
		}

		path.closeSubPath ();
	}

	/** Fills the ribbon a recorded sample traced, rather than drawing its outline.

		The path arrives closed - an upper edge and a lower one - because a sample has a range in
		every pixel and not a single value. Stroking it would draw the outline of the ribbon, which is
		a thin line with a fill-shaped hole in it.
	*/
	void fillCycle (juce::Graphics& g, const juce::Path& path, juce::Rectangle<int> area)
	{
		juce::Graphics::ScopedSaveState saved (g);
		g.addTransform (juce::AffineTransform::translation ((float) area.getX (), (float) area.getY ()));
		g.fillPath (path);
	}

	/** Draws a synthesised cycle as steps, one horizontal span per point.

		A generated waveform holds a value for a whole sample period and then jumps - the 2A03's pulse
		output really is a staircase, not a line through its corners. Joining the corners would draw a
		shape the chip never produces, and the difference is visible: a triangle wave read as steps
		has flat tops where the real one has them, and read as a line it has none.

		Kept separate from `buildFilledPath` because the two answer different questions: a recorded
		sample has a range inside each pixel and is filled, a synthesised one has a single value and
		is stepped.
	*/
	void buildStepPath (juce::Path& path, int width, int height, const std::vector<float>& cycle)
	{
		path.clear ();

		const auto count = (int) cycle.size ();

		if (count == 0)
		{
			return;
		}

		const float half = (float) height * 0.5f - 2.0f;
		const float span = (float) width / (float) count;

		for (int i = 0; i < count; ++i)
		{
			const float level = juce::jlimit (-1.0f, 1.0f, cycle[(std::size_t) i]);
			const float y = (float) height * 0.5f - level * half;
			const float x0 = span * (float) i;

			if (i == 0)
			{
				path.startNewSubPath (x0, y);
			}
			else
			{
				path.lineTo (x0, y);
			}

			// The horizontal span is what makes it a step rather than a corner.
			path.lineTo (x0 + span, y);
		}
	}

	/** Strokes a stepped cycle where `area` says it belongs. */
	void strokeCycle (juce::Graphics& g, const juce::Path& path, juce::Rectangle<int> area)
	{
		juce::Graphics::ScopedSaveState saved (g);
		g.addTransform (juce::AffineTransform::translation ((float) area.getX (), (float) area.getY ()));
		g.strokePath (path, juce::PathStrokeType (1.0f));
	}

	void paintNoCycle (juce::Graphics& g, juce::Rectangle<int> area)
	{
		g.setColour (theme::secondaryText ());
		g.setFont (juce::Font (juce::FontOptions (10.5f)));
		g.drawText ("-", area, juce::Justification::centred, false);
	}
}

void paintWave (juce::Graphics& g, juce::Rectangle<int> area,
				const playback::ChannelState& channel, WavePathCache& cache, bool hovered,
				juce::Colour channelColour)
{
	const auto window = area.toFloat ();

	g.setColour (waveBackground ());
	g.fillRoundedRectangle (window, kWindowRadius);

	{
		juce::Graphics::ScopedSaveState clip (g);
		g.reduceClipRegion (window.toNearestInt ());

		juce::ColourGradient shade (theme::shadowTint ().withAlpha (kWindowShadeAlpha),
									window.getX (), window.getY (),
									juce::Colours::transparentBlack,
									window.getX (), window.getY () + kWindowShadeDepth, false);
		g.setGradientFill (shade);
		g.fillRoundedRectangle (window, kWindowRadius);
	}

	// Two strokes rather than a blur: a ring outside the window in the channel colour at low alpha,
	// then the hairline in the readable channel colour itself. It reads as a glow at this size and
	// costs nothing per frame - a SoftShadow tile per row would be an image to build and blit for
	// a hover state.
	if (hovered)
	{
		const auto ring = theme::readableColor (channelColour, theme::card (),
												theme::kGraphicContrastFloor);

		g.setColour (ring.withAlpha (kHaloAlpha));
		g.drawRoundedRectangle (window.expanded (1.5f), kWindowRadius + 1.5f, 2.5f);

		g.setColour (ring);
		g.drawRoundedRectangle (window.reduced (0.5f), kWindowRadius, 1.5f);
	}
	else
	{
		g.setColour (theme::cardBorder ().withAlpha (0.7f));
		g.drawRoundedRectangle (window.reduced (0.5f), kWindowRadius, 1.0f);
	}

	area = area.reduced (kCycleInsetX, kCycleInsetY);

	// **A row that cannot be heard says so.** On the YMF271 a row is a slot, and an operator an
	// algorithm routes into another one has a pitch and a key but no sound of its own: soloing it
	// is silence. That is correct, and without a word in the cell it reads as a broken row.
	//
	// **Only an operator cell says it.** A PCM slot is a voice too; between its hits it has no
	// shape to draw, and calling that "MOD" would describe a sample as a modulator.
	//
	// **`MOD` is a role tag, not a word**, which is why it is a literal and not a language key: it
	// sits beside `FM 1` and `1-1` in the same cell family, and those are chip vocabulary that
	// nobody translates. The plate labels that *are* prose (`AUDIO`, `MASTER`) live in `en.lang`.
	if (! channel.audible && channel.channelKind == chips::ChannelKind::fm
		&& (channel.noteWaveform == nullptr || channel.noteWaveform->empty ()))
	{
		g.setColour (theme::secondaryText ().withAlpha (0.7f));
		g.setFont (juce::Font (juce::FontOptions (11.0f)));
		g.drawText ("MOD", area, juce::Justification::centred, false);
		return;
	}

	// A cycle the snapshot carries is the core's own and changes as it plays, so it is drawn as
	// given. The one derived from the registers is a function of three values and the window's
	// size - and it was being rebuilt thirty times a second anyway: a vector copy, a fresh
	// juce::Path and a stroke, for a line that had not moved.
	// **A computed note draws the way a recording does** - one column per slice, filled - because
	// it has the thing a cycle does not: a beginning and an end. FM channels used to fall through
	// to the synthetic cycle at the bottom of this function and show one period on loop, so the
	// envelope - the whole point of the shape - was never visible.
	const bool wholeNote = channel.noteWaveform != nullptr && ! channel.noteWaveform->empty ();

	if (wholeNote || ! channel.waveValues ().empty ())
	{
		const auto& values = wholeNote ? *channel.noteWaveform : channel.waveValues ();

		if (values.size () < 2)
		{
			paintNoCycle (g, area);
			return;
		}

		juce::Path path;

		g.setColour (waveColour (channel, channelColour));

		// Two shapes, and it takes two questions to choose between them.
		//
		// `sampleRate` is the first: it is set by the chips that play recorded bytes and by no
		// wavetable chip, and the export uses it for the same distinction. That much says "this is
		// a recording" - but it is not enough on its own, and believing it was is how an N163 table
		// came out as a fine diagonal line: a table is also a `wave`, sixty-four points of one, and
		// filling it left every column with no height to give.
		//
		// So the second question is whether the points fit the row one per column. A table's do,
		// and each point is the level the hardware holds until the next - a staircase. A recording
		// has thousands, so a column stands for a slice, carries its range, and is filled: the
		// sample's shape from attack to decay.
		//
		// Neither question alone covers both cases, which is why both are asked.
		const bool recorded = channel.sampleRate > 0.0f || wholeNote;

		if (recorded && values.size () > kDisplayPoints)
		{
			buildFilledPath (path, area.getWidth (), area.getHeight (),
							 playback::waveform::decimateForDisplay (values, kDisplayPoints));
			fillCycle (g, path, area);
		}
		else
		{
			buildStepPath (path, area.getWidth (), area.getHeight (), values);
			strokeCycle (g, path, area);
		}

		return;
	}

	// waveKind is the sentinel: -1 means nothing has been built for this row yet, which is not the
	// same as "built, and there was nothing to build" - that case has valid == false with the
	// parameters recorded, and only needs the dash repainted.
	const bool stale = cache.waveKind < 0
					|| cache.waveKind != channel.waveKind
					|| cache.dutyStep != dutySteps (channel.duty)
					|| cache.shapeParameter != channel.shapeParameter
					|| cache.width != area.getWidth ()
					|| cache.height != area.getHeight ();

	if (stale)
	{
		const auto cycle = playback::waveform::cycleFor (channel.waveKind, channel.duty, channel.shapeParameter);

		cache.valid = false;

		if (cycle.size () >= 2)
		{
			// A generated wave is a value per sample period and then a jump, so it is drawn as steps.
			// Filling it would be a ribbon the size of one pixel, and joining the corners would draw
			// a slope where the chip holds flat - both say something untrue about the shape.
			buildStepPath (cache.path, area.getWidth (), area.getHeight (), cycle);
			cache.valid = true;
		}
		else
		{
			cache.path.clear ();
		}

		cache.waveKind = channel.waveKind;
		cache.dutyStep = dutySteps (channel.duty);
		cache.shapeParameter = channel.shapeParameter;
		cache.width = area.getWidth ();
		cache.height = area.getHeight ();
	}

	if (! cache.valid)
	{
		paintNoCycle (g, area);
		return;
	}

	g.setColour (waveColour (channel, channelColour));

	// A stepped path is an outline, so it is stroked; the filled ribbon above is the other case.
	strokeCycle (g, cache.path, area);
}

void paintMeter (juce::Graphics& g, juce::Rectangle<int> area,
				 const playback::ChannelState& channel, juce::Colour channelColour)
{
	// Two pixels, not eight: the meter's rect is twenty tall, and reducing it by eight on each
	// side left a zero-height strip that drew nothing at all.
	auto track = area.reduced (0, 2);

	g.setColour (theme::track ());
	g.fillRoundedRectangle (track.toFloat (), 2.0f);

	// The note's own level - velocity, not loudness. This is a different quantity from the
	// mixer's meters, which show what is coming out of the speakers and turn amber and red as it
	// approaches full scale. A pulse played at full volume is the normal case here, not a
	// warning, so it gets the row's channel colour (lifted to the 3:1 floor against the track)
	// and no threshold.
	const float level = juce::jlimit (0.0f, 1.0f, channel.volume);

	if (level > kSilenceLevel)
	{
		const auto fill = theme::readableColor (channelColour, theme::track (),
												theme::kGraphicContrastFloor, kActiveFillAlpha);
		g.setColour (fill.withAlpha (kActiveFillAlpha));
		g.fillRoundedRectangle (track.toFloat ().withWidth ((float) track.getWidth () * level), 2.0f);
	}
}

} // namespace toybox::ui::keyboard
