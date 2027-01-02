#include "ChannelStrip.h"

#include <cmath>

#include "ButtonPaint.h"
#include "ChannelButtonMetrics.h"
#include "ChannelGlyphs.h"
#include "ChannelNameLayout.h"
#include "Icons.h"
#include "MeterPeak.h"
#include "MeterScale.h"
#include "MidiMenu.h"
#include "Theme.h"
#include "ToyboxLookAndFeel.h"

#include "i18n/LanguageManager.h"

namespace toybox::ui
{
namespace
{
	constexpr int kNameHeight = 22;	// 20 px type mark + 2 px of air (was 13, name only)
	constexpr int kKnobHeight = 30;
	// the output selector sits at the very bottom (26 = its 22 px face plus the shadow room the
	// combo box reserves, ButtonPaint.h)
	constexpr int kOutputHeight = 26;
	constexpr int kOutputGap = 6;
	constexpr int kMidiHeight = 26;
	constexpr int kMidiGap = 4;
	constexpr int kMidiBadgeWidth = 17;		// a keyboard needs the width, a pulse did not
	constexpr int kMidiBadgeGap = 1;
	constexpr int kColumnGap = 3;
	constexpr int kMeterWidth = 15;		// two 6 px bars with a 3 px gap
	constexpr int kMeterGap = 3;
	constexpr int kScaleWidth = 16;		// graduation line + its tiny label
}

void MidiCapabilityBadge::setCapability (playback::MidiCapability newCapability)
{
	if (capability == newCapability)
	{
		return;
	}

	capability = newCapability;
	repaint();
}

void MidiCapabilityBadge::paint (juce::Graphics& g)
{
	// The ID is per strip (mixer.midi.<index>.badge, see ChannelStrip::setup): a badge that all
	// strips shared would only ever be reachable as the first strip's one. The glyph is drawn in a
	// square inside the badge: the row is taller than the badge is wide, and a stretched keyboard
	// reads as a grid rather than as a keyboard.
	const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
	const float side = juce::jmin (bounds.getWidth(), bounds.getHeight());
	const auto area = bounds.withSizeKeepingCentre (side, side);
	switch (capability)
	{
	case playback::MidiCapability::melodic:
		drawMelodyGlyph (g, area, theme::secondaryText());
		break;
	case playback::MidiCapability::discrete:
		// A fixed set of notes: the noise channel's sixteen periods, a DPCM sample's slots. Both
		// are percussion in practice, and a drum says that faster than a keyboard with a burst
		// underneath it did at this size.
		drawDrumGlyph (g, area, theme::secondaryText());
		break;
	case playback::MidiCapability::oneShot:
		drawSampleGlyph (g, area, theme::secondaryText());
		break;
	case playback::MidiCapability::unavailable:
	default:
		break;
	}
}

ChannelStrip::ChannelStrip (void)
{
	// the slider colours come from the theme (accent track, light handle)
	gainSlider.setNormalisableRange (meter::gainRange());	// dB-linear travel, linear gain value
	gainSlider.setDoubleClickReturnValue (true, 1.0);
	gainSlider.onValueChange = [this]
	{
		if (onGainChanged != nullptr)
		{
			onGainChanged ((float) gainSlider.getValue());
		}
	};

	panKnob.setRange (-1.0, 1.0, 0.01);
	panKnob.setDoubleClickReturnValue (true, 0.0);
	panKnob.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f,
								 juce::MathConstants<float>::pi * 2.75f, true);
	// The pan knob's arc grows out of the centre (FL Studio's pan control): no arc at 0, left
	// arc for negative pan, right arc for positive. Other knobs keep the start-to-pointer arc.
	panKnob.getProperties().set (ToyboxLookAndFeel::rotaryArcFromCentreProperty, true);
	panKnob.onValueChange = [this]
	{
		if (onPanChanged != nullptr)
		{
			onPanChanged ((float) panKnob.getValue());
		}
	};

	// DAW convention: mute is red, solo is amber
	muteButton.setClickingTogglesState (true);
	muteButton.onClick = [this]
	{
		if (onMuteChanged != nullptr)
		{
			onMuteChanged (muteButton.getToggleState());
		}
	};

	soloButton.setClickingTogglesState (true);

	// both buttons exist now, so their colours can be applied - and re-applied whenever the
	// palette changes
	lookAndFeelChanged();
	soloButton.onClick = [this]
	{
		if (onSoloChanged != nullptr)
		{
			onSoloChanged (soloButton.getToggleState());
		}
	};

	// the output selector: single choice (Master = send to the internal master bus, or a real
	// output bus = direct out), filled by MixerPanel through setOutputOptions()
	outputBox.onChange = [this]
	{
		updateOutputTooltip();

		const int index = outputBox.getSelectedId() - 1;
		if (index >= 0 && index < (int) outputOptions.size() && onOutputChanged != nullptr)
		{
			onOutputChanged (outputOptions[(size_t) index].target);
		}
	};

	// The closed selector is very narrow: "Out 11/12" cannot be drawn full size in it, so it
	// shows "11/12". The popup and the tooltip keep the full name (see ToyboxLookAndFeel).
	outputBox.getProperties().set (ToyboxLookAndFeel::compactComboTextProperty, true);
	addAndMakeVisible (outputBox);

	// MIDI channel: Off + 1..16, below the audio output selector. The panel fills the selected
	// value and the capability; the strip only reports the user's choice.
	midiBox.onChange = [this]
	{
		updateMidiTooltip();
		const int channel = midiBox.getSelectedId() - 1;

		if (channel >= 0 && onMidiChannelChanged != nullptr)
		{
			onMidiChannelChanged (channel);
		}
	};
	midiBox.getProperties().set (ToyboxLookAndFeel::compactComboTextProperty, true);
	addAndMakeVisible (midiBox);

	// The MIDI menu puts the DIN mark in front of every channel, which `ComboBox::addItem` has no way
	// to express (it stores text only). Built on demand from the box's own items, so the item ids,
	// the tick on the current channel and the `set ...` path the window scripts use stay the box's.
	midiBox.makeMenu = [this] (int selectedItemId)
	{
		juce::StringArray channels;

		for (int index = 1; index < midiBox.getNumItems (); ++index)
		{
			channels.add (midiBox.getItemText (index));
		}

		return makeMidiChannelMenu (midiBox.getItemText (0), channels, selectedItemId,
									midiGlyphImage (56, findColour (juce::PopupMenu::textColourId)));
	};

	addChildComponent (capabilityBadge);

	addAndMakeVisible (gainSlider);
	addAndMakeVisible (panKnob);
	addAndMakeVisible (muteButton);
	addAndMakeVisible (soloButton);
}

void ChannelStrip::setup (const juce::String& name, bool isMasterStrip, int trackIndexToUse)
{
	stripName = name;
	master = isMasterStrip;
	trackIndex = trackIndexToUse;

	// The strip itself is addressable by scripts (the master's id is set by MixerPanel): a
	// clickat lands on the meter and must reach the same mouseDown the window sends.
	if (! master)
	{
		setComponentID ("mixer.track." + juce::String (trackIndex));
	}

	// The window scripts drive the two sliders the same way they drive the selectors: per strip,
	// so a script can pan one track left and another right without touching the rest.
	gainSlider.setComponentID (master ? "mixer.master.gain" : "mixer.gain." + juce::String (trackIndex));
	panKnob.setComponentID (master ? "mixer.master.pan" : "mixer.pan." + juce::String (trackIndex));

	// The window scripts drive the selector through this ID; the master has its own so a test can
	// reach either kind of strip without relying on tree order.
	outputBox.setComponentID (master ? "mixer.master.output" : "mixer.output");

	// M/S carry their track index for the same reason as the MIDI selector: the oscilloscope's
	// tile buttons share this state, and a script asserts both sides against one engine fact.
	muteButton.setComponentID (master ? "mixer.master.mute"
									  : "mixer.track." + juce::String (trackIndex) + ".mute");
	soloButton.setComponentID (master ? "mixer.master.solo"
									  : "mixer.track." + juce::String (trackIndex) + ".solo");

	// The MIDI selector is per track, so its ID carries the track index: a script has to be able
	// to assert on the one-shot channel (a noise track, say) and not only on the first strip.
	const juce::String midiID = master ? "mixer.master.midi"
									   : "mixer.midi." + juce::String (trackIndex);
	midiBox.setComponentID (midiID);
	capabilityBadge.setComponentID (master ? "mixer.master.badge" : midiID + ".badge");

	panKnob.setVisible (! master);
	soloButton.setVisible (! master);

	// the master strip has no solo, but its mute silences what the master bus contributes to
	// its own target bus (tracks sent to real buses keep playing - see setMasterMuted)
	muteButton.setVisible (true);
	refreshLanguage();

	resized();
	repaint();
}

void ChannelStrip::setChannelKind (chips::ChannelKind kind)
{
	if (channelKind == kind)
	{
		return;
	}

	channelKind = kind;
	repaint (nameBounds);
}

void ChannelStrip::setStripName (const juce::String& name)
{
	stripName = name;
	repaint (nameBounds);
}

void ChannelStrip::refreshLanguage (void)
{
	muteButton.setTooltip (master ? i18n::tr ("mixer.masterMuteTooltip")
								  : i18n::tr ("mixer.muteTooltip"));
	soloButton.setTooltip (i18n::tr ("mixer.soloTooltip"));
	gainSlider.setTooltip (master ? i18n::tr ("mixer.masterGainTooltip")
								  : i18n::tr ("mixer.gainTooltip"));
	panKnob.setTooltip (i18n::tr ("mixer.panTooltip"));
	rebuildMidiItems();

	// Re-add the entries so "(not connected)" changes language too. The displayed target is kept:
	// a language switch must not reroute a track.
	const auto selected = shownOutput;
	outputBox.clear (juce::dontSendNotification);

	for (std::size_t i = 0; i < outputOptions.size(); ++i)
	{
		const auto& option = outputOptions[i];
		outputBox.addItem (option.connected ? option.name
											: i18n::tr ("mixer.notConnected", option.name),
						   (int) i + 1);

		if (option.target == selected)
		{
			outputBox.forceTo ((int) i + 1);
		}
	}

	updateOutputTooltip();
}

void ChannelStrip::setValues (float gain, float pan, bool muted, bool soloed,
							  const MeterLevels& levels, float dim)
{
	gainSlider.setValue (gain, juce::dontSendNotification);
	panKnob.setValue (pan, juce::dontSendNotification);

	// A flip of M or S changes the glow the strip paints behind that button (see paint()), so it
	// has to repaint that area - and only then, the regular refresh must stay cheap.
	const bool muteFlipped = (muteButton.getToggleState() != muted);
	const bool soloFlipped = (soloButton.getToggleState() != soloed);
	muteButton.setToggleState (muted, juce::dontSendNotification);
	soloButton.setToggleState (soloed, juce::dontSendNotification);

	if (muteFlipped)
	{
		repaint (buttonGlowBounds (muteButton.getBounds(), theme::compactGlowBlur));
	}
	if (soloFlipped)
	{
		repaint (buttonGlowBounds (soloButton.getBounds(), theme::compactGlowBlur));
	}

	peakL = levels.barLeft;
	peakR = levels.barRight;
	holdL = levels.holdLeft;
	holdR = levels.holdRight;

	setAlpha (dim);		// dims the strip (and its controls) while its chip is muted

	// Only the meter area is repainted, and only when it actually moved: repainting the strip
	// would drag its child controls into every frame, and each of those draws a blurred
	// shadow - that is what makes the difference between a quiet mixer and a busy GPU. A line
	// crossing 0 dBFS repaints too, because its colour changes (D4).
	const bool meterMoved = (std::abs (peakL - drawnPeakL) > 0.001f
							 || std::abs (peakR - drawnPeakR) > 0.001f
							 || std::abs (holdL - drawnHoldL) > 0.001f
							 || std::abs (holdR - drawnHoldR) > 0.001f
							 || meter::isOverZeroDb (holdL) != meter::isOverZeroDb (drawnHoldL)
							 || meter::isOverZeroDb (holdR) != meter::isOverZeroDb (drawnHoldR));
	if (meterMoved)
	{
		drawnPeakL = peakL;
		drawnPeakR = peakR;
		drawnHoldL = holdL;
		drawnHoldR = holdR;
		repaint (meterBounds.isEmpty() ? getLocalBounds() : meterBounds.expanded (1));
	}
}

void ChannelStrip::setStripColour (juce::Colour colour)
{
	if (hasStripColour && stripColour == colour)
	{
		return;
	}

	stripColour = colour;
	hasStripColour = true;
	applyStripColour();
}

void ChannelStrip::applyStripColour (void)
{
	if (! hasStripColour)
	{
		return;
	}

	// One colour for the two things that say which track this is: the pan arc and the fader's
	// filled travel (D6). The knob face, fader cap, meter and buttons stay neutral.
	panKnob.setColour (juce::Slider::trackColourId, stripColour);
	gainSlider.setColour (juce::Slider::trackColourId, stripColour);
}

void ChannelStrip::setOutputOptions (const std::vector<OutputOption>& options, playback::OutputTarget selected)
{
	if (options.empty())
	{
		return;		// never empty the selector: an empty list would leave it unusable
	}

	outputOptions = options;
	shownOutput = selected;

	outputBox.clear (juce::dontSendNotification);

	bool selectedSomething = false;
	for (size_t i = 0; i < outputOptions.size(); ++i)
	{
		const OutputOption& option = outputOptions[i];
		const int itemId = (int) i + 1;

		// a bus the host has not connected is still selectable - the track routed to it is
		// silent, and the label says why (docs/desgin/multitrack-output-design.md, R6/E)
		outputBox.addItem (option.connected ? option.name
											: i18n::tr ("mixer.notConnected", option.name),
						   itemId);

		if (option.target == selected)
		{
			outputBox.forceTo (itemId);
			selectedSomething = true;
		}
	}

	if (! selectedSomething && outputBox.getNumItems() > 0)
	{
		outputBox.forceTo (1);
	}

	updateOutputTooltip();
}

void ChannelStrip::updateOutputTooltip (void)
{
	auto tooltip = master ? i18n::tr ("mixer.masterOutputTooltip")
						  : i18n::tr ("mixer.outputTooltip");

	// The closed selector shows the compact form; the tooltip is where the full name stays
	// readable. getText() is the full item text, not what drawLabel paints.
	const auto selected = outputBox.getText();
	if (selected.isNotEmpty())
	{
		tooltip << "\n" << selected;
	}

	outputBox.setTooltip (tooltip);
}

void ChannelStrip::rebuildMidiItems (void)
{
	const int selected = juce::jlimit (0, 16, shownMidiChannel);

	midiBox.clear (juce::dontSendNotification);

	if (midiCapability == playback::MidiCapability::unavailable)
	{
		midiBox.addItem (i18n::tr ("mixer.midiUnavailable"), 1);
		midiBox.forceTo (1);
	}
	else
	{
		midiBox.addItem (i18n::tr ("mixer.midiOff"), 1);
		for (int channel = 1; channel <= 16; ++channel)
		{
			// "Ch.4", not "4": a bare number in a mixer could be an audio channel or a program
			// change just as well.
			midiBox.addItem (i18n::tr ("mixer.midiChannel", juce::String (channel)), channel + 1);
		}

		midiBox.forceTo (selected + 1);
	}

	updateMidiTooltip();
}

void ChannelStrip::updateMidiTooltip (void)
{
	auto tooltip = master ? i18n::tr ("mixer.masterMidiTooltip")
						  : i18n::tr ("mixer.midiTooltip");

	if (midiCapability == playback::MidiCapability::unavailable)
	{
		tooltip = i18n::tr ("mixer.midiUnavailableTooltip");
	}
	else if (midiCapability == playback::MidiCapability::oneShot)
	{
		tooltip << "\n" << i18n::tr ("mixer.midiOneShotTooltip");
	}

	const auto selected = midiBox.getText();
	if (selected.isNotEmpty() && midiCapability != playback::MidiCapability::unavailable)
	{
		tooltip << "\n" << selected;
	}

	midiBox.setTooltip (tooltip);

	// The badge repeats the selector's second line on its own, so hovering it is enough - which is
	// the only way to learn that a keyboard means "the pitch is real" and a waveform "it is not".
	capabilityBadge.setTooltip (midiCapability == playback::MidiCapability::oneShot
									? i18n::tr ("mixer.midiOneShotTooltip")
								: midiCapability == playback::MidiCapability::discrete
									? i18n::tr ("mixer.midiDiscreteTooltip")
									: i18n::tr ("mixer.midiMelodyTooltip"));
}

void ChannelStrip::setMidiState (int channel, playback::MidiCapability capability)
{
	const int selected = juce::jlimit (0, 16, channel);
	const bool rebuild = (capability != midiCapability);
	midiCapability = capability;
	shownMidiChannel = selected;

	if (rebuild)
	{
		rebuildMidiItems();
	}
	else if (midiCapability != playback::MidiCapability::unavailable
			 && midiBox.getSelectedId() != selected + 1)
	{
		// the box disagree, so a log entry here right after a pick means the engine never took the
		// value the user chose.

		midiBox.syncTo (selected + 1);
		updateMidiTooltip();
	}

	midiBox.setEnabled (midiActive && midiCapability != playback::MidiCapability::unavailable);
	capabilityBadge.setCapability (midiCapability);
	capabilityBadge.setVisible (! master && midiCapability != playback::MidiCapability::unavailable);
	capabilityBadge.setAlpha (midiActive ? 1.0f : 0.45f);
}

void ChannelStrip::setMixerActive (bool active)
{
	// the routing is inactive while the mixer is off: the selectors stay visible (the values are
	// kept) but greyed out
	mixerActive = active;
	outputBox.setEnabled (active);
	setMidiActive (active);
}

void ChannelStrip::setMidiActive (bool active)
{
	midiActive = active;
	midiBox.setEnabled (active && midiCapability != playback::MidiCapability::unavailable);
	capabilityBadge.setAlpha (active ? 1.0f : 0.45f);
}

void ChannelStrip::resized (void)
{
	auto inner = getLocalBounds().reduced (6, 6);
	nameBounds = inner.removeFromTop (kNameHeight);
	inner.removeFromTop (3);

	// The MIDI selector is the bottom row; the audio output selector sits directly above it, then
	// the M/S row (or the master's reserved space for it), so the fader and graduations stay
	// aligned between strips.
	auto midiRow = inner.removeFromBottom (kMidiHeight);
	if (master)
	{
		midiBox.setBounds (midiRow);
		capabilityBadge.setBounds ({});
	}
	else
	{
		capabilityBadge.setBounds (midiRow.removeFromRight (kMidiBadgeWidth));
		midiRow.removeFromRight (kMidiBadgeGap);
		midiBox.setBounds (midiRow);
	}
	inner.removeFromBottom (kMidiGap);

	outputBox.setBounds (inner.removeFromBottom (kOutputHeight));
	inner.removeFromBottom (kOutputGap);

	if (master)
	{
		// The master strip has no knob and no buttons, but it keeps their space: its fader and
		// graduations then line up with the track strips instead of being twice as long.
		inner.removeFromTop (kKnobHeight + 4);
	}
	else
	{
		panKnob.setBounds (inner.removeFromTop (kKnobHeight));
		inner.removeFromTop (4);
	}

	if (! master)
	{
		// M and S split the strip width, like the buttons of a hardware console
		auto buttons = inner.removeFromBottom (channelButtonHeight);
		const int buttonWidth = (buttons.getWidth() - channelButtonGap) / 2;
		muteButton.setBounds (buttons.removeFromLeft (buttonWidth));
		buttons.removeFromLeft (channelButtonGap);
		soloButton.setBounds (buttons.removeFromLeft (buttonWidth));
		inner.removeFromBottom (6);
	}
	else
	{
		// The master strip has no solo, but its mute (it silences what the master bus
		// contributes) sits exactly where the tracks' M/S row is, so the fader and graduations
		// stay aligned between strips.
		auto buttons = inner.removeFromBottom (channelButtonHeight);
		const int buttonWidth = (buttons.getWidth() - channelButtonGap) / 2;
		muteButton.setBounds (buttons.removeFromLeft (buttonWidth));
		inner.removeFromBottom (6);
	}

	// meter | graduations | fader, all three sharing the remaining height
	meterBounds = inner.removeFromLeft (kMeterWidth);
	inner.removeFromLeft (kColumnGap);
	scaleBounds = inner.removeFromLeft (kScaleWidth);
	inner.removeFromLeft (kColumnGap);
	gainSlider.setBounds (inner);
}

void ChannelStrip::lookAndFeelChanged (void)
{
	// DAW convention: mute is red, solo is amber - the container paints the same colours as a glow
	// around a toggled button (theme::muteGlow()/soloGlow() in paint()).
	muteButton.setColour (juce::TextButton::buttonOnColourId, theme::mute());
	muteButton.setColour (juce::TextButton::textColourOnId, theme::onAccent());
	// solo amber is light in both palettes, so its "on" text stays the primary text colour instead
	// of flipping to onAccent (white in the light palette, near-black in the dark one)
	soloButton.setColour (juce::TextButton::buttonOnColourId, theme::solo());
	soloButton.setColour (juce::TextButton::textColourOnId, theme::primaryText());

	// A palette change resets slider colours to the LookAndFeel's accent; a track strip has to
	// put its own colour back (the panel also re-resolves it on the next tick).
	applyStripColour();
}

void ChannelStrip::mouseDown (const juce::MouseEvent& event)
{
	// Clicking the meter clears this channel's peak-hold lines (D4); the panel owns the state.
	if (meterBounds.contains (event.getPosition()) && onPeakHoldReset != nullptr)
	{
		onPeakHoldReset();
	}
}

void ChannelStrip::paint (juce::Graphics& g)
{
	const auto area = getLocalBounds().toFloat();
	g.setColour (theme::track().withAlpha (0.30f));
	g.fillRoundedRectangle (area, theme::buttonRadius);
	g.setColour (theme::cardBorder());
	g.drawRoundedRectangle (area.reduced (0.5f), theme::buttonRadius, 1.0f);

	// A toggled M/S button is a prominent (L2) control: its coloured glow is painted by the
	// container, because the blur reaches further than the 2 px a button keeps for its own shadow
	// (docs/desgin/ui-button-design.md §4.3). It is the tighter glow: the buttons sit six pixels from the
	// strip's edge, so a 12 px one would be cut off there and read as a rectangle around the
	// button instead of a halo.
	if (muteButton.getToggleState())
	{
		drawButtonGlow (g, muteButton.getBounds(), theme::muteGlow(), theme::compactGlowBlur);
	}
	if (soloButton.getToggleState())
	{
		drawButtonGlow (g, soloButton.getBounds(), theme::soloGlow(), theme::compactGlowBlur);
	}

	g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
	g.setColour (theme::primaryText());

	// **The name is centred; the mark hangs off its left side.** Which of the three arrangements
	// applies is decided by channelName::layOut - a pure function, because while this lived here
	// the only way to know was to render a window and look, and the row was rewritten five times.
	const bool hasMark = channelKind != chips::ChannelKind::unknown;
	float textWidth = 0.0f;

	if (hasMark)
	{
		const auto font = juce::Font (juce::FontOptions (10.5f, juce::Font::bold));

		juce::GlyphArrangement arrangement;
		arrangement.addLineOfText (font, stripName, 0.0f, 0.0f);
		textWidth = arrangement.getBoundingBox (0, -1, true).getWidth ();
	}

	const auto nameLayout = channelName::layOut (nameBounds.toFloat (), textWidth, hasMark);

	if (hasMark)
	{
		drawChannelGlyph (g, chips::familyOf (channelKind), nameLayout.mark,
						  theme::primaryText ().withAlpha (0.75f));
	}

	g.drawText (stripName, nameLayout.text, nameLayout.justification, nameLayout.shrink);

	drawMeter (g);
	drawScale (g);
}

void ChannelStrip::drawMeter (juce::Graphics& g) const
{
	if (meterBounds.isEmpty())
	{
		return;
	}

	// The gradient is anchored to the full bar, so a partially filled bar already shows the
	// colours of the level it reaches: green at the bottom, amber around -6 dB, red from 0 dB up.
	juce::ColourGradient gradient (theme::meterLow(),
								   (float) meterBounds.getCentreX(), (float) meterBounds.getBottom(),
								   theme::meterHigh(),
								   (float) meterBounds.getCentreX(), (float) meterBounds.getY(), false);
	gradient.addColour (meter::dbToPosition (-18.0f), theme::meterLow());
	gradient.addColour (meter::dbToPosition (-6.0f), theme::meterMid());
	gradient.addColour (meter::dbToPosition (0.0f), theme::meterHigh());

	const auto drawBar = [&g, &gradient] (juce::Rectangle<int> bar, float level, float hold)
	{
		g.setColour (theme::track());
		g.fillRoundedRectangle (bar.toFloat(), 1.5f);

		// the height follows the dB scale, so quiet material keeps a usable resolution
		const float filled = (float) bar.getHeight() * meter::levelToPosition (level);
		if (filled >= 1.0f)
		{
			g.setGradientFill (gradient);
			g.fillRoundedRectangle (bar.toFloat().withTop ((float) bar.getBottom() - filled), 1.5f);
		}

		// The peak-hold line rides above the bar (D1/D4): hidden while it coincides with the bar,
		// thin and semi-transparent so it stays behind the bars' visual weight. Its base colour
		// clears the graphic floor on the trough; the warning switches above 0 dBFS.
		const float heldPosition = meter::levelToPosition (hold);
		if (meter::peakLineShown (hold, level))
		{
			const float thickness = meter::peakLineThickness;
			const float y = (float) bar.getBottom() - heldPosition * (float) bar.getHeight();
			const float top = juce::jlimit ((float) bar.getY() + 1.0f,
											(float) bar.getBottom() - 2.0f, y - thickness * 0.5f);
			g.setColour (theme::meterPeakColour (meter::isOverZeroDb (hold))
							 .withAlpha (meter::peakLineAlpha));
			g.fillRoundedRectangle ((float) bar.getX(), top, (float) bar.getWidth(), thickness,
									thickness * 0.5f);
		}
	};

	auto bars = meterBounds;
	const int barWidth = juce::jmax (2, (bars.getWidth() - kMeterGap) / 2);
	drawBar (bars.removeFromLeft (barWidth), peakL, holdL);
	bars.removeFromLeft (kMeterGap);
	drawBar (bars.removeFromLeft (barWidth), peakR, holdR);
}

void ChannelStrip::drawScale (juce::Graphics& g) const
{
	if (scaleBounds.isEmpty())
	{
		return;
	}

	for (int i = 0; i < meter::tickCount; ++i)
	{
		const float position = meter::dbToPosition (meter::tickDbs[i]);
		const float y = (float) scaleBounds.getBottom() - position * (float) scaleBounds.getHeight();
		const bool isZeroDb = (meter::tickDbs[i] == 0.0f);

		// 0 dB is the one graduation that matters most - it gets a darker tick and label
		g.setColour (isZeroDb ? theme::primaryText().withAlpha (0.6f)
							  : theme::secondaryText().withAlpha (0.45f));
		g.fillRect ((float) scaleBounds.getX(), y - 0.5f, 5.0f, 1.0f);

		g.setColour (isZeroDb ? theme::primaryText() : theme::secondaryText());
		g.setFont (juce::Font (juce::FontOptions (7.5f, isZeroDb ? juce::Font::bold : juce::Font::plain)));
		g.drawText (juce::String (meter::tickLabels[i]),
					scaleBounds.withTrimmedLeft (6).withHeight (9).withY (juce::roundToInt (y) - 4),
					juce::Justification::centred, false);
	}
}

} // namespace toybox::ui
