#include "Theme.h"

#include <algorithm>
#include <cmath>
#include <tuple>

#include "playback/ChannelColors.h"

namespace toybox::ui::theme
{

// `playback::channelColorSlot()` wraps its result modulo kChannelColorCount; the palette array
// has to be at least that long or two slots would silently share a colour. One assertion keeps
// the two declarations from drifting.
static_assert (toybox::playback::kChannelColorCount
				   == (int) std::tuple_size<decltype (Palette::channelColors)>::value,
			   "Palette::channelColors must hold kChannelColorCount entries");

/** The light palette. Every one of these was a literal in the getters in Theme.h before there was
	a second palette, and the values are unchanged on purpose: the light look is the one the
	existing screenshots, the pixel test (Tests/UiButtonTest.cpp) and the design doc
	(docs/desgin/ui-button-design.md) describe, so a new mechanism must not move a single pixel.
*/
static const Palette kLight
{
	/* window            */ juce::Colour (0xfff2f2f7),
	/* windowTop         */ juce::Colour (0xfff9f9fc),
	/* windowBottom      */ juce::Colour (0xffecedf2),
	/* card              */ juce::Colour (0xffffffff),
	/* accent            */ juce::Colour (0xff0a84ff),
	/* onAccent          */ juce::Colour (0xffffffff),
	/* primaryText       */ juce::Colour (0xff1d1d1f),
	/* secondaryText     */ juce::Colour (0xff74747a),
	/* border            */ juce::Colour (0xffd7d7dd),
	/* cardBorder        */ juce::Colour (0xffe6e6ec),
	/* track             */ juce::Colour (0xffdcdce2),
	/* error             */ juce::Colour (0xffd70015),
	/* mute              */ juce::Colour (0xffe5484d),
	/* solo              */ juce::Colour (0xfff5c518),
	/* meterLow          */ juce::Colour (0xff34c759),
	/* meterMid          */ juce::Colour (0xffffcc00),
	/* meterHigh         */ juce::Colour (0xffff3b30),
	/* cardAmbientShadow */ juce::Colour (0x14000000),
	/* cardKeyShadow     */ juce::Colour (0x11000000),
	/* accentGlow        */ juce::Colour (0x4d0a84ff),
	/* controlShadow     */ juce::Colour (0x38000000),
	/* buttonMaterial    */ juce::Colour (0xffffffff),
	/* buttonHairline    */ juce::Colour (0xffd0d0d8),
	/* buttonShadow      */ juce::Colour (0x26000000),
	/* focusRing         */ juce::Colour (0x660a84ff),
	/* controlFaceTop    */ juce::Colour (0xffffffff),
	/* controlFaceBottom */ juce::Colour (0xffe6e6ec),
	/* controlEdge       */ juce::Colour (0xffc5c5cb),
	/* controlGroove     */ juce::Colour (0xff8e8e96),
	/* groupFrame        */ juce::Colour (0xffc9c9d2),
	/* tooltipBackground */ juce::Colour (0xf7ffffff),
	/* keyBed            */ juce::Colour (0xffd9d9e2),
	/* keyWhite          */ juce::Colour (0xffffffff),
	/* keyBlack          */ juce::Colour (0xff4b4b54),
	/* edgeFade          */ juce::Colour (0x33000000),
	/* scrollBarThumb    */ juce::Colour (0xff0a84ff),
	/* scrollBarTrack    */ juce::Colour (0xffe9e9ef),
	/* shadowTint        */ juce::Colour (0xff000000),
	/* scrim             */ juce::Colour (0x59000000),
	/* scopeTile         */ juce::Colour (0xfff3f4f8),
	/* scopeGrid         */ juce::Colour (0xffdde0e8),
	/* channelColors     */ std::array<juce::Colour, 32>
	{
		juce::Colour (0xff1d6fe8), juce::Colour (0xff1e9a62), juce::Colour (0xff9a7b00), juce::Colour (0xffd23f57),
		juce::Colour (0xff7a57e8), juce::Colour (0xff0e8a9e), juce::Colour (0xffc25b1a), juce::Colour (0xff833e21),
		juce::Colour (0xff1d9a67), juce::Colour (0xff9529a3), juce::Colour (0xff76891a), juce::Colour (0xff255f93),
		juce::Colour (0xffab2142), juce::Colour (0xff218326), juce::Colour (0xff481d9a), juce::Colour (0xffa37629),
		juce::Colour (0xff1a8981), juce::Colour (0xff93257b), juce::Colour (0xff65ab21), juce::Colour (0xff213483),
		juce::Colour (0xff9a291d), juce::Colour (0xff29a358), juce::Colour (0xff651a89), juce::Colour (0xff938f25),
		juce::Colour (0xff2187ab), juce::Colour (0xff83214c), juce::Colour (0xff319a1d), juce::Colour (0xff3929a3),
		juce::Colour (0xff894a1a), juce::Colour (0xff259374), juce::Colour (0xffab21aa), juce::Colour (0xff658321),
	},
};

/** The dark palette, after One Dark.

	Two things are not a straight translation of the light one:

	- the depth direction. In light a card is white on a light grey window, so "raised" means
	  "brighter". Here the window is #21252b and the card #2c313a, and every part of the window
	  gradient stays below the card, otherwise a card on the upper half of the window would
	  disappear into it. The shadows get more alpha for the same reason: a shadow only reads
	  against something lighter than itself.
	- a lighter accent. One Dark's blue (#61afef) is made to be *text* on a dark background, so
	  white text on a fill of it would be barely readable - `onAccent` is the near-black the
	  window is made of instead, which is the same trick the light palette uses in reverse.

	The mixer keeps the DAW convention (red mute, amber solo, green/amber/red meter), only
	desaturated towards the One Dark tones. docs/desgin/settings-and-theme-design.md §5 has the
	table this came from, §13 the two values that changed away from it.
*/
static const Palette kDark
{
	/* window            */ juce::Colour (0xff21252b),
	/* windowTop         */ juce::Colour (0xff262a32),
	/* windowBottom      */ juce::Colour (0xff1a1e24),
	/* card              */ juce::Colour (0xff2c313a),
	/* accent            */ juce::Colour (0xff61afef),
	/* onAccent          */ juce::Colour (0xff1b1f26),
	/* primaryText       */ juce::Colour (0xffabb2bf),
	/* secondaryText     */ juce::Colour (0xff7f848e),
	/* border            */ juce::Colour (0xff181a1f),
	/* cardBorder        */ juce::Colour (0xff3e4451),
	/* track             */ juce::Colour (0xff3e4451),
	/* error             */ juce::Colour (0xffe06c75),
	/* mute              */ juce::Colour (0xffe06c75),
	/* solo              */ juce::Colour (0xffe5c07b),
	/* meterLow          */ juce::Colour (0xff98c379),
	/* meterMid          */ juce::Colour (0xffe5c07b),
	/* meterHigh         */ juce::Colour (0xffe06c75),
	/* cardAmbientShadow */ juce::Colour (0x33000000),
	/* cardKeyShadow     */ juce::Colour (0x26000000),
	/* accentGlow        */ juce::Colour (0x4d61afef),
	/* controlShadow     */ juce::Colour (0x4d000000),
	/* buttonMaterial    */ juce::Colour (0xff353b45),
	/* buttonHairline    */ juce::Colour (0xff4b5263),
	/* buttonShadow      */ juce::Colour (0x40000000),
	/* focusRing         */ juce::Colour (0x6661afef),
	/* controlFaceTop    */ juce::Colour (0xff4b5263),
	/* controlFaceBottom */ juce::Colour (0xff373d47),
	/* controlEdge       */ juce::Colour (0xff20242b),
	/* controlGroove     */ juce::Colour (0xff20242b),
	/* groupFrame        */ juce::Colour (0xff454b57),
	/* tooltipBackground */ juce::Colour (0xf72c313a),
	/* keyBed            */ juce::Colour (0xff1f242c),
	/* keyWhite          */ juce::Colour (0xff39404b),
	/* keyBlack          */ juce::Colour (0xff737b89),
	/* edgeFade          */ juce::Colour (0x66000000),
	/* scrollBarThumb    */ juce::Colour (0xff61afef),
	/* scrollBarTrack    */ juce::Colour (0xff343a44),
	/* shadowTint        */ juce::Colour (0xff000000),
	/* scrim             */ juce::Colour (0x59000000),
	/* scopeTile         */ juce::Colour (0xff252a33),
	/* scopeGrid         */ juce::Colour (0xff161a21),
	/* channelColors     */ std::array<juce::Colour, 32>
	{
		juce::Colour (0xff61afef), juce::Colour (0xff98c379), juce::Colour (0xffe5c07b), juce::Colour (0xffe06c75),
		juce::Colour (0xffc678dd), juce::Colour (0xff56b6c2), juce::Colour (0xffd19a66), juce::Colour (0xffde9e54),
		juce::Colour (0xff5fe7cf), juce::Colour (0xffe576d8), juce::Colour (0xffa7e44e), juce::Colour (0xff658ae2),
		juce::Colour (0xffea7172), juce::Colour (0xff54de7b), juce::Colour (0xffae5fe7), juce::Colour (0xffe5d676),
		juce::Colour (0xff4ecce4), juce::Colour (0xffe265a9), juce::Colour (0xff90ea71), juce::Colour (0xff5854de),
		juce::Colour (0xffe78c5f), juce::Colour (0xff76e5bb), juce::Colour (0xffd74ee4), juce::Colour (0xffc8e265),
		juce::Colour (0xff71aeea), juce::Colour (0xffde5471), juce::Colour (0xff5fe76a), juce::Colour (0xff9f76e5),
		juce::Colour (0xffe4b14e), juce::Colour (0xff65e2dc), juce::Colour (0xffea71cc), juce::Colour (0xff94de54),
	},
};

/** Message thread only (see setTheme), so this needs no lock: nothing else reads it. */
static Id currentTheme = Id::light;

const Palette& palette (void)
{
	return (currentTheme == Id::dark) ? kDark : kLight;
}

Id current (void)
{
	return currentTheme;
}

void setTheme (Id id)
{
	currentTheme = id;
}

Id systemTheme (void)
{
	return juce::Desktop::getInstance().isDarkModeActive() ? Id::dark : Id::light;
}

double contrastRatio (juce::Colour a, juce::Colour b)
{
	const auto luminance = [] (juce::Colour colour)
	{
		const auto linear = [] (float component)
		{
			return component <= 0.04045f ? component / 12.92f
										 : std::pow ((component + 0.055f) / 1.055f, 2.4f);
		};

		return 0.2126 * linear (colour.getFloatRed())
			 + 0.7152 * linear (colour.getFloatGreen())
			 + 0.0722 * linear (colour.getFloatBlue());
	};

	const double first = luminance (a);
	const double second = luminance (b);
	return (std::max (first, second) + 0.05) / (std::min (first, second) + 0.05);
}

juce::Colour readableColor (juce::Colour base, juce::Colour background,
							double minRatio, float alpha)
{
	const float clampedAlpha = juce::jlimit (0.0f, 1.0f, alpha);

	const auto composite = [clampedAlpha, background] (juce::Colour colour)
	{
		return background.overlaidWith (colour.withAlpha (clampedAlpha));
	};

	if (contrastRatio (composite (base), background) >= minRatio)
	{
		return base;
	}

	// Both themes put a dark and a light ink in the palette; the one that contrasts more with
	// this surface is the reachable target for both light key caps and dark ones.
	const juce::Colour inks[] = { primaryText(), onAccent() };
	juce::Colour target = inks[0];
	double best = contrastRatio (composite (inks[0]), background);

	for (const auto& ink : inks)
	{
		const double ratio = contrastRatio (composite (ink), background);

		if (ratio > best)
		{
			best = ratio;
			target = ink;
		}
	}

	if (best < minRatio)
	{
		return target;
	}

	double low = 0.0;
	double high = 1.0;

	for (int step = 0; step < 24; ++step)
	{
		const double middle = (low + high) * 0.5;
		const auto candidate = base.interpolatedWith (target, (float) middle);

		if (contrastRatio (composite (candidate), background) >= minRatio)
		{
			high = middle;
		}
		else
		{
			low = middle;
		}
	}

	return base.interpolatedWith (target, (float) high);
}

juce::Colour meterPeakColour (bool overZeroDb)
{
	if (! overZeroDb)
	{
		return primaryText();
	}

	return readableColor (meterHigh(), track(), kGraphicContrastFloor);
}

} // namespace toybox::ui::theme
