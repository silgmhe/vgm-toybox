#include "MixerPanel.h"

#include <algorithm>

#include "ButtonPaint.h"
#include "GroupFrame.h"
#include "MixerStripColour.h"
#include "SoftShadow.h"
#include "Theme.h"

#include "chips/ChipTypes.h"
#include "i18n/LanguageManager.h"
#include "playback/ChannelColors.h"
#include "settings/SettingsStore.h"

namespace toybox::ui
{
namespace
{
	// The header row is as tall as the buttons in it. Each button carries its own shadow room, so
	// this is the face (22, as before they were given a shadow) plus 2 * buttonShadowInset - see
	// docs/desgin/ui-button-design.md §8.
	constexpr int kHeaderButtonSize = 30;		// the same size as the keyboard's mute and solo, so the
										// two views really do share one set of buttons

	// **The three audio switches are one cluster, and they say so with a frame.** DC blocking and the
	// two routing shortcuts are all "how the mix leaves the plugin"; the mixer toggle beside them is
	// not (it is whether there is a mix at all), so it stays outside. The frame is the DAW SYNC
	// cluster's (GroupFrame.h) - same dashes, same nameplate straddling the top edge - because two
	// groupings in one editor should not look like two different ideas.
	constexpr int kAudioFrameSidePadding = 8;	// left and right, inside the frame
	constexpr int kAudioFramePadding = 6;		// above and below the buttons
	constexpr int kAudioFrameHeight = kHeaderButtonSize + 2 * kAudioFramePadding;

	// **The gap between the two framed clusters, measured button-to-button.** Both frames reach
	// kAudioFrameSidePadding past their buttons, so an 8 px button gap would leave the frames
	// overlapping by exactly 8 - which is what it looked like. The visible gap between the dashes
	// is the 8 at the end; the rest is the two frames' own reaching.
	constexpr int kHeaderGroupGap = 2 * kAudioFrameSidePadding + 8;

	// The header has to be taller than the buttons by the nameplate's overhang, or the "AUDIO"
	// legend would be painted over the card's top edge. Everything below the header moves down by
	// the same amount, which is why getCardInnerArea() is given this and not kHeaderButtonSize.
	constexpr int kCardHeaderHeight = kAudioFrameHeight + groupFrame::nameplateOverhang;
	constexpr int kGroupHeaderHeight = 16;		// painted above each row of strips
	constexpr int kStripWidth = 88;				// meter + graduations + fader, see ChannelStrip
	constexpr int kStripGap = 6;
	constexpr int kGroupGap = 10;
	constexpr int kScrollBarWidth = 12;			// the card's own, at the far right of the mixer
	constexpr float kMeterDecay = 0.82f;		// per refresh tick while playing (~0.3 s falloff)
	constexpr float kMeterStopDecay = 0.55f;	// while the transport is stopped they drop fast

	/** Peak decay for the meters: rise instantly, fall smoothly and settle exactly at zero, so
		the strips stop repainting (they skip a frame when the level does not move). */
	float decayPeak (float peak, float previous, float decay)
	{
		const float decayed = juce::jmax (peak, previous * decay);
		return (decayed < 0.0005f) ? 0.0f : decayed;	// -66 dB is silence on a meter
	}

	bool deviceIsMuted (const std::vector<toybox::ChipEntry>& chips, toybox::playback::DeviceId deviceId)
	{
		for (const auto& chip : chips)
		{
			if (chip.deviceId == deviceId)
			{
				return chip.muted;
			}
		}
		return false;
	}
}

MixerPanel::MixerPanel (toybox::PlaybackEngine& engineToUse)
	: engine (engineToUse)
{
	mixerToggle.onClick = [this]
	{
		engine.setMixerEnabled (! mixerToggle.getToggleState());
		refresh();
	};
	mixerToggle.setComponentID ("mixer.enable");
	addAndMakeVisible (mixerToggle);
	addAndMakeVisible (dcBlockButton);

	// Named so the harness can reach it: the glow of a toggled button is painted by the card, and
	// whether the repaint reached far enough is only visible in a screenshot.
	dcBlockButton.setComponentID ("mixer.dcBlock");
	dcBlockButton.setClickingTogglesState (true);
	dcBlockButton.onClick = [this]
	{
		engine.setDcBlockEnabled (dcBlockButton.getToggleState ());
		dcBlockButton.setTooltip (i18n::tr (dcBlockButton.getToggleState ()
											? "mixer.dcBlockOn" : "mixer.dcBlockOff"));

		// The glow is painted by the card, behind this button and reaching past its bounds.
		// Repainting only the button left the new glow clipped to the button's own rectangle -
		// a square halo on two sides, which is what a clipped one looks like.
		repaint (buttonGlowBounds (dcBlockButton.getBounds ()));
	};

	masterStrip.setup (i18n::tr ("mixer.master"), true);
	// the master fader is the mixer's own master gain - a stage of its own, in front of the
	// transport card's output volume (neither control drives the other)
	masterStrip.onGainChanged = [this] (float gain) { engine.setMixerMasterGain (gain); };
	// the master strip's M silences the master bus (tracks sent to real buses keep playing) and
	// its selector picks the bus the master mix goes to - never the master itself
	masterStrip.onMuteChanged = [this] (bool muted) { engine.setMasterMuted (muted); };
	masterStrip.onOutputChanged = [this] (playback::OutputTarget target) { engine.setMasterOutput (target); };
	masterStrip.onMidiChannelChanged = [this] (int channel) { engine.setMasterMidiChannel (channel); };
	masterStrip.onPeakHoldReset = [this]
	{
		masterHoldLeft = meter::clearPeakHold (masterPeakL);
		masterHoldRight = meter::clearPeakHold (masterPeakR);
		refreshValues();
	};
	masterStrip.setMidiState (engine.getMasterMidiChannel(), playback::MidiCapability::melodic);

	// The master sits in a clip of its own: it is pinned to the right of the scrolling rows, but it
	// scrolls with them, so something has to cut it off at the card's edge.
	masterStrip.setComponentID ("mixer.master");	// for the window scripts (AppHarnessTest)
	addAndMakeVisible (masterClip);
	masterClip.addAndMakeVisible (masterStrip);

	// the two routing shortcuts in the card header
	spreadOutputsButton.onClick = [this] { spreadTrackOutputs(); };
	addAndMakeVisible (spreadOutputsButton);

	mergeToMasterButton.onClick = [this] { sendTrackOutputsToMaster(); };
	addAndMakeVisible (mergeToMasterButton);

	// **The MIDI choices are one choice.** Setting the scheme re-channels the song already loaded
	// (PlaybackEngine::setDefaultMidiChanneling), so the strips' selectors follow immediately -
	// a button that only changed the *next* load would look broken every time it was pressed.
	const auto chooseMidi = [this] (playback::DefaultMidiChanneling mode)
	{
		engine.setDefaultMidiChanneling (mode);
		refresh();
	};

	midiSequentialButton.onClick = [chooseMidi]
	{
		chooseMidi (playback::DefaultMidiChanneling::sequential);
	};
	midiAllToOneButton.onClick = [chooseMidi]
	{
		chooseMidi (playback::DefaultMidiChanneling::allToChannelOne);
	};
	midiOffButton.onClick = [chooseMidi]
	{
		chooseMidi (playback::DefaultMidiChanneling::off);
	};

	for (auto* button : { &midiSequentialButton, &midiAllToOneButton, &midiOffButton })
	{
		addAndMakeVisible (button);
	}

	addAndMakeVisible (viewport);
	viewport.setViewedComponent (&holder, false);

	// The vertical scrollbar is the card's own, not the viewport's: the viewport's would sit
	// between the strips and the master, which reads as "this scrolls the strips" while it also
	// drags the master along. This one is placed at the far right of the card and drives both.
	viewport.setScrollBarsShown (false, true, true, true);
	verticalBar.setAutoHide (false);
	verticalBar.addListener (this);
	addAndMakeVisible (verticalBar);

	refreshLanguage();
	refresh();	// hides the card while nothing is loaded
}

void MixerPanel::refreshLanguage (void)
{
	mixerToggle.setName (i18n::tr ("mixer.toggleName"));
	mixerToggle.setTooltip (i18n::tr ("mixer.toggleTooltip"));
	spreadOutputsButton.setName (i18n::tr ("mixer.spreadName"));
	spreadOutputsButton.setTooltip (i18n::tr ("mixer.spreadTooltip"));
	mergeToMasterButton.setName (i18n::tr ("mixer.mergeName"));
	mergeToMasterButton.setTooltip (i18n::tr ("mixer.mergeTooltip"));

	midiSequentialButton.setName (i18n::tr ("mixer.midiSequentialName"));
	midiSequentialButton.setTooltip (i18n::tr ("mixer.midiSequentialTooltip"));
	midiAllToOneButton.setName (i18n::tr ("mixer.midiAllToOneName"));
	midiAllToOneButton.setTooltip (i18n::tr ("mixer.midiAllToOneTooltip"));
	midiOffButton.setName (i18n::tr ("mixer.midiOffName"));
	midiOffButton.setTooltip (i18n::tr ("mixer.midiOffTooltip"));

	masterStrip.setStripName (i18n::tr ("mixer.master"));
	masterStrip.refreshLanguage();

	for (auto* strip : strips)
	{
		strip->refreshLanguage();
	}

	repaint();
}

void MixerPanel::rebuildStrips (void)
{
	strips.clear();
	holder.groupHeaders.clear();

	const auto& tracks = engine.getTracks();
	for (size_t i = 0; i < tracks.size(); ++i)
	{
		auto* strip = new ChannelStrip();
		strip->setup (tracks[i].name, false, (int) i);
		strip->setChannelKind (tracks[i].channelKind);

		const size_t index = i;
		strip->onGainChanged = [this, index] (float gain) { engine.setTrackGain (index, gain); };
		strip->onPanChanged = [this, index] (float pan) { engine.setTrackPan (index, pan); };
		strip->onMuteChanged = [this, index] (bool muted) { engine.setTrackMute (index, muted); };
		strip->onSoloChanged = [this, index] (bool soloed) { engine.setTrackSolo (index, soloed); };
		strip->onOutputChanged = [this, index] (playback::OutputTarget target) { engine.setTrackOutput (index, target); };
		strip->onMidiChannelChanged = [this, index] (int channel) { engine.setTrackMidiChannel (index, channel); };
		strip->onPeakHoldReset = [this, index]
		{
			if (index >= holdLeft.size())
			{
				return;
			}

			holdLeft[index] = meter::clearPeakHold (meterLeft[index]);
			holdRight[index] = meter::clearPeakHold (meterRight[index]);
			refreshValues();
		};
		// A backend without a sequence offers no MIDI, whatever a track's voice could do: the
		// capability describes the voice, this describes what the song can send.
		strip->setMidiState (engine.getTrackMidiChannel (i),
							 engine.canEmitMidi () ? tracks[i].midiCapability
												   : playback::MidiCapability::unavailable);

		strips.add (strip);
		holder.addAndMakeVisible (strip);
	}

	meterLeft.assign (tracks.size(), 0.0f);
	meterRight.assign (tracks.size(), 0.0f);
	holdLeft.assign (tracks.size(), {});
	holdRight.assign (tracks.size(), {});
	trackSlots.assign (tracks.size(), -1);
	masterHoldLeft = {};
	masterHoldRight = {};
	lastMeterTimeMs = 0.0;

	// Only ever hides itself. The content slot decides whether the mixer is on screen at all, and
	// a panel that could show itself would draw over whichever view the user picked - which is
	// exactly what happened the first time this ran: the chip panel and the mixer were both up.
	if (tracks.empty ())
	{
		setVisible (false);
	}
	layoutStrips();
	repaint();
}

void MixerPanel::refresh (void)
{
	if (dcBlockButton.getToggleState () != engine.isDcBlockEnabled ())
	{
		dcBlockButton.setToggleState (engine.isDcBlockEnabled (), juce::dontSendNotification);
		repaint (buttonGlowBounds (dcBlockButton.getBounds ()));
	}

	// Which strips exist changes only with the song, so that part is a check rather than work: the
	// path the timer calls 10-15 times a second stays value-only, because anything else would cost
	// more than the meters it is there to show.
	syncStructure();

	if (engine.getTracks().empty())
	{
		return;
	}

	refreshValues();
}

void MixerPanel::syncStructure (void)
{
	const juce::String file = engine.getFile().getFullPathName();

	if (file != loadedFile || (int) engine.getTracks().size() != loadedTrackCount)
	{
		loadedFile = file;
		loadedTrackCount = (int) engine.getTracks().size();
		rebuildStrips();
	}
}

void MixerPanel::refreshValues (void)
{
	const auto& tracks = engine.getTracks();

	// The header buttons follow the engine. A flip has to repaint the area around the button as
	// well, because the accent glow the card paints (paintCardContent()) reaches past the button
	// bounds.
	if (mixerToggle.getToggleState() != engine.isMixerEnabled())
	{
		mixerToggle.setToggleState (engine.isMixerEnabled(), juce::dontSendNotification);
		repaint (buttonGlowBounds (mixerToggle.getBounds()));
	}

	// the routing shortcuts are only meaningful while the mixer routes per track (with the mixer
	// off every track ends up on the master path anyway - R8)
	const bool canRoute = engine.isMixerEnabled() && ! engine.getTracks().empty();
	spreadOutputsButton.setEnabled (canRoute);
	mergeToMasterButton.setEnabled (canRoute);

	// They behave like a radio pair for the current *default*: the active scheme lights up, so
	// a glance tells which routing a newly loaded song will start with. Both get the same glow
	// as the mixer toggle - it used to be missing here (docs/desgin/ui-button-design.md §2).
	const bool spreadDefault = (engine.getDefaultRouting() == playback::DefaultRouting::spreadAcrossBuses);
	if (spreadOutputsButton.getToggleState() != spreadDefault)
	{
		spreadOutputsButton.setToggleState (spreadDefault, juce::dontSendNotification);
		repaint (buttonGlowBounds (spreadOutputsButton.getBounds()));
	}
	if (mergeToMasterButton.getToggleState() == spreadDefault)
	{
		mergeToMasterButton.setToggleState (! spreadDefault, juce::dontSendNotification);
		repaint (buttonGlowBounds (mergeToMasterButton.getBounds()));
	}

	// The MIDI choices are one radio group for the same reason the routing pair is: exactly one
	// scheme is in force, and the lit face is the one a newly loaded song would start with.
	const auto midiMode = engine.getDefaultMidiChanneling();

	const bool midiSequential = (midiMode == playback::DefaultMidiChanneling::sequential);
	const bool midiAllToOne = (midiMode == playback::DefaultMidiChanneling::allToChannelOne);
	const bool midiOff = (midiMode == playback::DefaultMidiChanneling::off);

	if (midiSequentialButton.getToggleState() != midiSequential)
	{
		midiSequentialButton.setToggleState (midiSequential, juce::dontSendNotification);
		repaint (buttonGlowBounds (midiSequentialButton.getBounds()));
	}
	if (midiAllToOneButton.getToggleState() != midiAllToOne)
	{
		midiAllToOneButton.setToggleState (midiAllToOne, juce::dontSendNotification);
		repaint (buttonGlowBounds (midiAllToOneButton.getBounds()));
	}
	if (midiOffButton.getToggleState() != midiOff)
	{
		midiOffButton.setToggleState (midiOff, juce::dontSendNotification);
		repaint (buttonGlowBounds (midiOffButton.getBounds()));
	}

	// A stopped (or paused) transport means silence, whatever the last rendered block left
	// behind, and the meters drop quickly - they must never freeze at the last level.
	const bool playing = engine.isPlaying();
	const float decay = playing ? kMeterDecay : kMeterStopDecay;

	// The peak-hold lines (design doc D2/D12): settings are read per tick like the keyboard's
	// colour, so a change applies immediately; time is real milliseconds, so the height does not
	// depend on the refresh rate.
	const auto& store = toybox::settings::SettingsStore::getInstance();
	const auto colorMode = store.getMixerColorMode();
	const int holdMs = store.getMixerPeakHoldMs();
	const float fallDbPerSec = (float) store.getMixerPeakFallDbPerSec();

	const double nowMs = juce::Time::getMillisecondCounterHiRes();
	const float elapsedMs = lastMeterTimeMs > 0.0
								? (float) juce::jmax (0.0, nowMs - lastMeterTimeMs)
								: 0.0f;
	lastMeterTimeMs = nowMs;

	if (! playing)
	{
		// Pause and stop clear the lines to zero outright, like the click (D4).
		std::fill (holdLeft.begin(), holdLeft.end(), meter::PeakHold {});
		std::fill (holdRight.begin(), holdRight.end(), meter::PeakHold {});
		masterHoldLeft = {};
		masterHoldRight = {};
	}

	// --- the output selectors -----------------------------------------------------------------
	// The item list is rebuilt only when it can have changed (the host's bus layout) or when a
	// strip shows something else than the engine - rebuilding 65 combo items per strip on every
	// tick would be pointless work.
	uint64_t connectivity = 0;
	for (int bus = 0; bus < playback::kOutputBusCount; ++bus)
	{
		if (engine.isOutputBusConnected (bus))
		{
			connectivity |= (uint64_t) 1 << bus;
		}
	}

	const bool routesChanged = (connectivity != lastOutputConnectivity);
	lastOutputConnectivity = connectivity;

	// A strip needs its list rebuilt when the host layout changed *or* when it shows a different
	// target than the engine (the user just picked one). Both cases fill the lists - handing an
	// empty list to the selector would leave it without items.
	bool selectionChanged = false;
	for (size_t i = 0; i < tracks.size() && i < (size_t) strips.size(); ++i)
	{
		selectionChanged = selectionChanged
						   || strips[(int) i]->getShownOutput() != engine.getTrackOutput (i);
	}
	selectionChanged = selectionChanged || masterStrip.getShownOutput() != engine.getMasterOutput();

	std::vector<ChannelStrip::OutputOption> trackOutputs;
	std::vector<ChannelStrip::OutputOption> masterOutputs;

	if (routesChanged || selectionChanged)
	{
		ChannelStrip::OutputOption masterOption;
		masterOption.target = playback::kMasterOutput;
		masterOption.name = i18n::tr ("mixer.masterBus");
		trackOutputs.push_back (masterOption);		// a track may send to the master bus …

		for (int bus = 0; bus < playback::kOutputBusCount; ++bus)
		{
			ChannelStrip::OutputOption option;
			option.target = bus;
			option.name = playback::outputBusName (bus);
			option.connected = engine.isOutputBusConnected (bus);

			trackOutputs.push_back (option);		// … or go straight to a real bus
			masterOutputs.push_back (option);		// the master has no "Master" entry (R3)
		}
	}

	const bool mixerActive = engine.isMixerEnabled();
	const auto& chips = engine.getChips();

	for (size_t i = 0; i < tracks.size() && i < (size_t) strips.size(); ++i)
	{
		meterLeft[i] = decayPeak (playing ? engine.getTrackPeak (i, 0) : 0.0f, meterLeft[i], decay);
		meterRight[i] = decayPeak (playing ? engine.getTrackPeak (i, 1) : 0.0f, meterRight[i], decay);

		if (playing)
		{
			holdLeft[i] = meter::advancePeakHold (holdLeft[i], meterLeft[i], elapsedMs, holdMs,
												  fallDbPerSec);
			holdRight[i] = meter::advancePeakHold (holdRight[i], meterRight[i], elapsedMs, holdMs,
												   fallDbPerSec);
		}

		// The strip's channel colour (D6/D7/D8): one slot from the shared mapper, one readability
		// correction against the track surface, shared by the pan arc and the fader fill. Resolved
		// per tick like the keyboard's row colour so a settings change applies on the next frame;
		// setStripColour() ignores an equal colour, and readableColor() only searches when a
		// colour falls below the floor, so no cache can go stale for a few microseconds a tick.
		const int slot = playback::channelColorSlot (colorMode,
													 chips::familyOf (tracks[i].channelKind),
													 tracks[i].chipIndex, (int) i);
		if (i < trackSlots.size())
		{
			trackSlots[i] = slot;
		}

		strips[(int) i]->setStripColour (mixerStripColourForSlot (slot));

		ChannelStrip::MeterLevels levels;
		levels.barLeft = meterLeft[i];
		levels.barRight = meterRight[i];
		levels.holdLeft = holdLeft[i].heldLinear;
		levels.holdRight = holdRight[i].heldLinear;

		strips[(int) i]->setValues (engine.getTrackGain (i), engine.getTrackPan (i),
									engine.isTrackMuted (i), engine.isTrackSoloed (i),
									levels,
									deviceIsMuted (chips, tracks[i].deviceId) ? 0.45f : 1.0f);
		strips[(int) i]->setMidiState (engine.getTrackMidiChannel (i),
									   engine.canEmitMidi () ? tracks[i].midiCapability
															 : playback::MidiCapability::unavailable);

		if (routesChanged || strips[(int) i]->getShownOutput() != engine.getTrackOutput (i))
		{
			strips[(int) i]->setOutputOptions (trackOutputs, engine.getTrackOutput (i));
		}
		strips[(int) i]->setMixerActive (mixerActive);
	}

	masterPeakL = decayPeak (playing ? engine.getOutputPeak (0) : 0.0f, masterPeakL, decay);
	masterPeakR = decayPeak (playing ? engine.getOutputPeak (1) : 0.0f, masterPeakR, decay);

	if (playing)
	{
		masterHoldLeft = meter::advancePeakHold (masterHoldLeft, masterPeakL, elapsedMs, holdMs,
												 fallDbPerSec);
		masterHoldRight = meter::advancePeakHold (masterHoldRight, masterPeakR, elapsedMs, holdMs,
												  fallDbPerSec);
	}

	ChannelStrip::MeterLevels masterLevels;
	masterLevels.barLeft = masterPeakL;
	masterLevels.barRight = masterPeakR;
	masterLevels.holdLeft = masterHoldLeft.heldLinear;
	masterLevels.holdRight = masterHoldRight.heldLinear;

	// the master strip is never dimmed: its gain is applied in both modes and its output
	// selector works with the mixer on and off (switched off it is the only path)
	masterStrip.setValues (engine.getMixerMasterGain(), 0.0f, engine.isMasterMuted(), false,
						   masterLevels, 1.0f);
	masterStrip.setMidiState (engine.getMasterMidiChannel(), playback::MidiCapability::melodic);

	if (routesChanged || masterStrip.getShownOutput() != engine.getMasterOutput())
	{
		masterStrip.setOutputOptions (masterOutputs, engine.getMasterOutput());
	}
	masterStrip.setMixerActive (true);
	// ... but its MIDI row is not: with the mixer off no track is rendered separately, and the
	// engine sends no MIDI at all in that mode (PlaybackEngine::emitMidiForBlock), so a live
	// selector there would promise something that does not happen
	masterStrip.setMidiActive (mixerActive);
}

void MixerPanel::spreadTrackOutputs (void)
{
	// the engine applies the scheme to the loaded song *and* remembers it for the next one
	engine.setDefaultRouting (playback::DefaultRouting::spreadAcrossBuses);
	refresh();		// the strips' selectors follow right away
}

void MixerPanel::sendTrackOutputsToMaster (void)
{
	engine.setDefaultRouting (playback::DefaultRouting::master);
	refresh();
}

void MixerPanel::resized (void)
{
	if (getLocalBounds().isEmpty())
	{
		return;		// the editor had no room for the card - keep the children as they are
	}

	headerBounds = getCardHeaderArea (kCardHeaderHeight);
	auto inner = getCardInnerArea (kCardHeaderHeight);
	inner.removeFromTop (4);

	// The header's right edge. The row hangs off the bottom of the header, leaving the nameplate's
	// overhang as a strip above it, and the audio frame is the right-hand block of that row.
	auto remaining = headerBounds.withTrimmedTop (groupFrame::nameplateOverhang);

	// The mixer toggle is not part of the audio cluster: it says whether there is a mix at all, not
	// how the mix leaves. It keeps its place at the very right, outside the dashes.
	mixerToggle.setBounds (remaining.removeFromRight (kHeaderButtonSize)
									.reduced (0, kAudioFramePadding));
	// The audio frame reaches kAudioFrameSidePadding past its buttons, so this gap has to carry
	// that as well or the frame's right edge lands on the toggle's left edge.
	remaining.removeFromRight (kAudioFrameSidePadding + 8);

	// One block for the three that are framed, so the frame and its buttons come from the same
	// rectangle and cannot drift apart.
	auto audioBlock = remaining.removeFromRight (3 * kHeaderButtonSize + 2 * 8);
	audioGroupBounds = audioBlock.expanded (kAudioFrameSidePadding, 0);

	auto audioButtons = audioBlock.reduced (0, kAudioFramePadding);

	spreadOutputsButton.setBounds (audioButtons.removeFromRight (kHeaderButtonSize));
	audioButtons.removeFromRight (8);
	mergeToMasterButton.setBounds (audioButtons.removeFromRight (kHeaderButtonSize));
	audioButtons.removeFromRight (8);
	dcBlockButton.setBounds (audioButtons.removeFromRight (kHeaderButtonSize));

	// The MIDI cluster sits to the left of the audio one - both answer "how does the mix leave",
	// and the one nearer the mixer toggle is the one about the mix itself.
	remaining.removeFromRight (kHeaderGroupGap);

	auto midiBlock = remaining.removeFromRight (3 * kHeaderButtonSize + 2 * 8);
	midiGroupBounds = midiBlock.expanded (kAudioFrameSidePadding, 0);

	auto midiButtons = midiBlock.reduced (0, kAudioFramePadding);

	midiOffButton.setBounds (midiButtons.removeFromRight (kHeaderButtonSize));
	midiButtons.removeFromRight (8);
	midiAllToOneButton.setBounds (midiButtons.removeFromRight (kHeaderButtonSize));
	midiButtons.removeFromRight (8);
	midiSequentialButton.setBounds (midiButtons.removeFromRight (kHeaderButtonSize));

	// From the right: the card's scrollbar, then the master, then the scrolling rows. The bar is
	// outside everything it scrolls - one bar for the whole mixer, at the card's edge.
	verticalBar.setBounds (inner.removeFromRight (kScrollBarWidth)
								.withTrimmedTop (kGroupHeaderHeight + 2));

	// the master strip is pinned at the right of the scrollable rows - layoutMaster() places the
	// strip, because it follows the content height and the scroll position. The clip starts level
	// with the first row's strips (a row header sits above them in the scrolling column).
	inner.removeFromRight (4);
	masterColumn = inner.removeFromRight (kStripWidth);
	masterClip.setBounds (masterColumn.withTrimmedTop (kGroupHeaderHeight + 2));

	inner.removeFromRight (8);
	viewport.setBounds (inner);

	layoutStrips();
}

void MixerPanel::scrollBarMoved (juce::ScrollBar*, double newRangeStart)
{
	if (updatingScrollBar)
	{
		return;
	}

	// the rows move; the master follows in visibleAreaChanged()
	viewport.setViewPosition (viewport.getViewPositionX(),
							  juce::jmax (0, juce::roundToInt (newRangeStart)));
}

void MixerPanel::syncScrollBar (int contentHeight)
{
	// the viewport's own scrollbars are not part of what the content can be seen through
	const int visible = juce::jmax (1, viewport.getMaximumVisibleHeight());
	verticalBar.setVisible (contentHeight > visible);

	// Writing the range back into the bar notifies this panel, which would push the viewport again
	// from inside its own scroll - the guard is what keeps the two from chasing each other.
	const juce::ScopedValueSetter<bool> guard (updatingScrollBar, true);

	verticalBar.setRangeLimits (0.0, juce::jmax (1, contentHeight));
	verticalBar.setCurrentRange (viewport.getViewPositionY(), juce::jmax (1, visible));
}

void MixerPanel::StripViewport::visibleAreaChanged (const juce::Rectangle<int>&)
{
	// the master is not inside the viewport, so scrolling the rows has to drag it along - and the
	// card's scrollbar is not either, so it has to be told where the rows went
	owner.layoutMaster();
	owner.syncScrollBar (owner.holder.getHeight());
}

void MixerPanel::MasterClip::mouseWheelMove (const juce::MouseEvent& event,
											 const juce::MouseWheelDetails& wheel)
{
	viewport.mouseWheelMove (event.getEventRelativeTo (&viewport), wheel);
}

void MixerPanel::layoutStrips (void)
{
	const auto& tracks = engine.getTracks();
	holder.groupHeaders.clear();

	// the tracks of one device form a group (a row of strips)
	std::vector<std::pair<size_t, size_t>> groups;
	for (size_t index = 0; index < tracks.size() && index < (size_t) strips.size(); )
	{
		const int deviceIndex = tracks[index].deviceIndex;
		size_t end = index;
		while (end < tracks.size() && tracks[end].deviceIndex == deviceIndex)
		{
			++end;
		}
		groups.emplace_back (index, end);
		index = end;
	}

	const int visibleWidth = juce::jmax (0, viewport.getWidth() - viewport.getScrollBarThickness());
	const int visibleHeight = juce::jmax (0, viewport.getHeight() - viewport.getScrollBarThickness());

	// The strips grow with the card, so a large (or maximised) window gets long faders; a small
	// card keeps the minimum and scrolls instead.
	const int fixedPerGroup = kGroupHeaderHeight + 2 + kGroupGap;
	const int stripHeight = groups.empty()
							  ? ChannelStrip::preferredHeight
							  : juce::jmax (ChannelStrip::preferredHeight,
											(visibleHeight - (int) groups.size() * fixedPerGroup) / (int) groups.size());

	int y = 0;
	int contentWidth = 0;
	for (const auto& group : groups)
	{
		const int stripCount = (int) (group.second - group.first);
		const int groupWidth = stripCount * (kStripWidth + kStripGap) - kStripGap;

		holder.groupHeaders.push_back ({ tracks[group.first].groupName,
										 juce::Rectangle<int> (0, y, groupWidth, kGroupHeaderHeight) });
		y += kGroupHeaderHeight + 2;

		int x = 0;
		for (size_t i = group.first; i < group.second; ++i)
		{
			strips[(int) i]->setBounds (x, y, kStripWidth, stripHeight);
			x += kStripWidth + kStripGap;
		}
		contentWidth = juce::jmax (contentWidth, x - kStripGap);
		y += stripHeight + kGroupGap;
	}

	holder.setSize (juce::jmax (contentWidth, visibleWidth), juce::jmax (y, visibleHeight));

	// y counts the gap that follows the last row, which is not content
	contentHeight = juce::jmax (0, y - kGroupGap);
	layoutMaster();
	syncScrollBar (holder.getHeight());
}

void MixerPanel::layoutMaster (void)
{
	// The master is measured against the rows, not against the card: its bottom edge has to land on
	// the last row's bottom edge, or it hangs below the console like a piece that was left over.
	// What it must never do is shrink below a strip's height - then it keeps that and scrolls with
	// the rows, which is what the clip is for.
	const int contentTop = kGroupHeaderHeight + 2;	// level with the first row's strips
	const int available = masterClip.getHeight();
	const int height = juce::jmax (ChannelStrip::preferredHeight, contentHeight - contentTop);

	// Scroll only when it does not fit: a master that ends inside the clip must sit still while the
	// rows scroll under it, or its bottom edge would drift away from theirs.
	const int scroll = (height > available) ? viewport.getViewPositionY() : 0;

	masterStrip.setBounds (0, -scroll, masterClip.getWidth(), height);
}

void MixerPanel::paintCardContent (juce::Graphics& g)
{
	// The header buttons glow in the accent colour while they are on. The card paints them (and
	// therefore behind the buttons): the glow reaches further than the shadow room a button keeps
	// inside its own bounds (ButtonPaint.h).
	//
	// headerToggles is the row. This used to be a second list written out here, and the DC
	// blocker was added to one and not the other - lit, with nothing around it.
	for (auto* button : headerToggles)
	{
		if (button->getToggleState())
		{
			drawButtonGlow (g, button->getBounds());
		}
	}

	// **The audio cluster's frame and its legend.** Same idiom as the DAW SYNC group: the frame never
	// changes colour - whether a switch inside it is on is said by that switch's own face and glow,
	// not by the box - and the nameplate is the one thing up there, cut into the dashes.
	groupFrame::draw (g, audioGroupBounds.toFloat (), theme::cardRadius - 2.0f, theme::groupFrame ());
	groupFrame::drawNameplate (g, i18n::tr ("mixer.audioNameplate"), audioGroupBounds,
							   theme::secondaryText (), theme::card ());

	groupFrame::draw (g, midiGroupBounds.toFloat (), theme::cardRadius - 2.0f, theme::groupFrame ());
	groupFrame::drawNameplate (g, i18n::tr ("mixer.midiNameplate"), midiGroupBounds,
							   theme::secondaryText (), theme::card ());

	// No legend on the right any more. It said "MUTE / SOLO / GAIN / PAN", which described the
	// strip controls beside it - and by the time it read that, the row above held four toggles,
	// one of which is a DC blocker and none of which is gain or pan. Every button carries its own
	// tooltip, so the line that had to be kept in step with the row is simply gone.
	// The title is centred on the button row, not on the taller header the frame needs.
	paintCardHeaderRow (g, headerBounds.withTrimmedTop (groupFrame::nameplateOverhang),
						i18n::tr ("mixer.title"), {});
}

void MixerPanel::StripHolder::paint (juce::Graphics& g)
{
	g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
	g.setColour (theme::secondaryText());
	for (const auto& header : groupHeaders)
	{
		g.drawText (header.first, header.second, juce::Justification::centredLeft, true);
	}
}

int MixerPanel::colourSlotForTrack (int trackIndex) const
{
	if (trackIndex < 0 || (size_t) trackIndex >= trackSlots.size())
	{
		return -2;
	}

	return trackSlots[(size_t) trackIndex];
}

float MixerPanel::peakHoldFor (int trackIndex) const
{
	if (trackIndex == -1)
	{
		return juce::jmax (masterHoldLeft.heldLinear, masterHoldRight.heldLinear);
	}

	if (trackIndex < 0 || (size_t) trackIndex >= holdLeft.size())
	{
		return 0.0f;
	}

	return juce::jmax (holdLeft[(size_t) trackIndex].heldLinear,
					   holdRight[(size_t) trackIndex].heldLinear);
}

bool MixerPanel::peakLineShownFor (int trackIndex) const
{
	if (trackIndex == -1)
	{
		return meter::peakLineShown (masterHoldLeft.heldLinear, masterPeakL)
			|| meter::peakLineShown (masterHoldRight.heldLinear, masterPeakR);
	}

	if (trackIndex < 0 || (size_t) trackIndex >= holdLeft.size()
		|| (size_t) trackIndex >= meterLeft.size())
	{
		return false;
	}

	const size_t i = (size_t) trackIndex;
	return meter::peakLineShown (holdLeft[i].heldLinear, meterLeft[i])
		|| meter::peakLineShown (holdRight[i].heldLinear, meterRight[i]);
}

} // namespace toybox::ui
