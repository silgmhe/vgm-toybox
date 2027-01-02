#pragma once

#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "SyncedComboBox.h"
#include "playback/OutputRouting.h"
#include "playback/SongBackend.h"

namespace toybox::ui
{

/** The badge next to the MIDI selector: what kind of MIDI this channel speaks.

	A keyboard for a melodic channel (its notes carry the chip's pitch), a sample waveform for a
	one-shot channel (the note is a trigger), nothing at all for a channel that cannot send MIDI -
	the selector says "not available" there, and a second mark would only repeat it. The tooltip
	is the whole message. */
class MidiCapabilityBadge final : public juce::Component,
								  public juce::SettableTooltipClient
{
public:
	void setCapability (playback::MidiCapability newCapability);
	void paint (juce::Graphics& g) override;

private:
	playback::MidiCapability capability = playback::MidiCapability::unavailable;
};

/**
	One mixer channel strip in the usual DAW layout: the track name on top, the pan knob below
	it, a vertical level meter with its dB graduations next to the vertical gain fader and - on
	track strips - the mute (red) and solo (amber) buttons at the bottom. The master strip
	reuses the same class with the knob and the buttons hidden.

	Both the meter height and the fader travel follow the dB scale of `MeterScale.h`, so the cap
	lines up with the tick marks and with the level the channel produces.

	The strip never reads the engine - MixerPanel feeds it through setValues() and forwards the
	user's changes through the callbacks, so it does not know where the values come from.
*/
class ChannelStrip : public juce::Component
{
public:
	/** Height the strip lays itself out for (MixerPanel uses it for its own layout). */
	static constexpr int preferredHeight = 234;

	/** One entry of the output selector: the internal master bus or a real output bus. */
	struct OutputOption
	{
		playback::OutputTarget target = playback::kMasterOutput;
		juce::String name;
		bool connected = true;
	};

	/** One channel's meter state for a tick: the decayed bar levels and the peak-hold lines.
		Grouped so the four values cannot be passed in the wrong order (design doc D12). The bars
		are named `bar*`, not `peak*`: the peak-hold line is what this feature calls the held peak. */
	struct MeterLevels
	{
		float barLeft = 0.0f;
		float barRight = 0.0f;
		float holdLeft = 0.0f;		// 0 = no line
		float holdRight = 0.0f;
	};

	ChannelStrip (void);

	/** Names the strip and picks the layout (track strip or master strip).

		`trackIndex` only feeds the component IDs the window scripts address: one selector per
		strip means the ID has to carry the index, or a script could only ever reach the first
		track (the master keeps `mixer.master.midi`, it exists once).
	*/
	void setup (const juce::String& stripName, bool isMasterStrip, int trackIndex = -1);

	/** **What this channel makes its sound with**, drawn as a mark left of the name.

		The name alone is not enough to tell a C140 drum from an SCC wavetable - and for chips whose
		driver names nothing the name is `Ch 3`, which says nothing at all. `unknown` (the
		whole-device row, or a backend that cannot answer) draws no mark and the name centres as it
		did before.
	*/
	void setChannelKind (chips::ChannelKind kind);

	/** Updates every control without firing the callbacks; the meters are already decayed. */
	void setValues (float gain, float pan, bool muted, bool soloed, const MeterLevels& levels, float dim);

	/** **The track strip's channel colour** - the pan knob's arc and the fader's fill (design
		doc D6/D8). The caller has already applied the readability floor, so the strip only
		stores and shows the colour; an equal colour is ignored so the per-tick refresh does not
		repaint the controls. The master strip never calls this and keeps the accent. */
	void setStripColour (juce::Colour colour);

	/** Fills the output selector - the panel builds the list, the strip only shows it. */
	void setOutputOptions (const std::vector<OutputOption>& options, playback::OutputTarget selected);

	/** Greys out the routing selectors while the mixer is off (the routing is inactive then). */
	void setMixerActive (bool active);

	/** Greys out the MIDI selector alone.

		The master needs this: its gain and its output selector stay live with the mixer switched
		off (the master path is then the only path), but no MIDI is generated at all in that mode.
	*/
	void setMidiActive (bool active);

	/** Sets the MIDI channel and the capability that decides whether the row is usable. */
	void setMidiState (int channel, playback::MidiCapability capability);

	/** Re-applies tooltips and the "(not connected)" suffix after a language change. */
	void refreshLanguage (void);

	/** The name painted at the top - used to translate the master strip in place. */
	void setStripName (const juce::String& name);

	/** The target the selector currently shows - the panel uses it to avoid needless rebuilds. */
	playback::OutputTarget getShownOutput (void) const { return shownOutput; }

	std::function<void (float)> onGainChanged;
	std::function<void (float)> onPanChanged;
	std::function<void (bool)> onMuteChanged;
	std::function<void (bool)> onSoloChanged;
	std::function<void (playback::OutputTarget)> onOutputChanged;
	std::function<void (int)> onMidiChannelChanged;
	/** The user clicked this strip's meter: clear its peak-hold lines (D4). The panel owns the
		hold state, so the strip only reports the click. */
	std::function<void (void)> onPeakHoldReset;

	void paint (juce::Graphics& g) override;
	void resized (void) override;
	void mouseDown (const juce::MouseEvent& event) override;

	/** Re-applies the muted/solo colours (see PluginEditor::lookAndFeelChanged for why this is
		needed at all). */
	void lookAndFeelChanged (void) override;

private:
	void drawMeter (juce::Graphics& g) const;
	void drawScale (juce::Graphics& g) const;
	void applyStripColour (void);
	void updateOutputTooltip (void);
	void rebuildMidiItems (void);
	void updateMidiTooltip (void);

	juce::TextButton muteButton { "M" };
	juce::TextButton soloButton { "S" };
	// Both selectors are SyncedComboBox: the panel's timer mirrors the engine into them, and a pick
	// has to survive that mirroring (SyncedComboBox.h explains the race it exists for).
	SyncedComboBox outputBox;		// Master / Out 1/2 / Out 3/4 ... at the bottom of the strip
	SyncedComboBox midiBox;			// Off / Ch.1-Ch.16, below the output selector
	MidiCapabilityBadge capabilityBadge;
	juce::Slider gainSlider { juce::Slider::LinearVertical, juce::Slider::NoTextBox };
	juce::Slider panKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };

	std::vector<OutputOption> outputOptions;	// parallel to the combo box's item ids
	// -2 is never a valid target (the engine clamps everything else to the master bus), so it
	// tells "the selector has not been filled yet" apart from "it shows the master bus"
	playback::OutputTarget shownOutput = -2;
	playback::MidiCapability midiCapability = playback::MidiCapability::unavailable;
	int shownMidiChannel = 0;
	bool mixerActive = true;
	bool midiActive = true;		// usually mixerActive - the master keeps the two apart (see setMidiActive)
	juce::String stripName;
	chips::ChannelKind channelKind = chips::ChannelKind::unknown;	// drawn left of the name
	int trackIndex = -1;	// only used to build the component IDs (see setup())
	juce::Rectangle<int> nameBounds;
	juce::Rectangle<int> meterBounds;
	juce::Rectangle<int> scaleBounds;
	bool master = false;
	juce::Colour stripColour;		// track strips only; hasStripColour says whether it was set
	bool hasStripColour = false;
	float peakL = 0.0f;
	float peakR = 0.0f;
	float holdL = 0.0f;
	float holdR = 0.0f;
	// what the meter area currently shows - the refresh only repaints when this changes
	float drawnPeakL = -1.0f;
	float drawnPeakR = -1.0f;
	float drawnHoldL = -1.0f;
	float drawnHoldR = -1.0f;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChannelStrip)
};

} // namespace toybox::ui
