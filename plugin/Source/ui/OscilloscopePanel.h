#pragma once

#include "IconButton.h"
#include "ScopeLayout.h"
#include "playback/TrackScope.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace toybox { class PlaybackEngine; }

namespace toybox::playback { struct TrackInfo; }

namespace toybox::ui
{

/**
	The Oscilloscope page: one tile per mixer track, each drawing that track's live mono
	waveform (design doc `docs/desgin/2027-01-01-oscilloscope-panel.md`).

	The panel owns no audio state. `ContentSlot` turns per-track capture on while this page is
	visible and calls `refresh()` at the oscilloscope's own refresh rate; every sample drawn comes
	from `PlaybackEngine::readTrackScope()` (or, with the mixer off, `readScope()` for the single
	combined waveform in the fallback card). The trigger, DC removal and normalisation arithmetic
	lives in `playback::scope` so it is tested without a window; this class only lays tiles out,
	feeds the scratch buffer and strokes paths.

	The header carries one control: the gear button (`oscilloscope.settings`) that opens the
	settings panel on its Oscilloscope page. The mixer switch and the audio DC blocker deliberately
	do not appear here - they belong to the mixer card and to the engine (D11/D12).
*/
class OscilloscopePanel : public juce::Component
{
public:
	explicit OscilloscopePanel (toybox::PlaybackEngine& engineToUse);
	~OscilloscopePanel (void) override;

	/** Opens Settings on the oscilloscope page; the editor wires this to `showSettingsPage()`. */
	std::function<void ()> onOpenSettings;

	/** Captures one frame of display data. Called by ContentSlot from both clocks (timer and
		the headless harness's refresh path). Message thread. */
	void refresh (void);

	void refreshLanguage (void);
	/** A different song was installed: drop every cached tile and trace state. */
	void songChanged (void);

	void paint (juce::Graphics& g) override;
	void resized (void) override;

	/** How many waveform cards the page is showing: the track count while per-track capture is
		available, 1 for the combined-card fallback, 0 when no song/track is shown. */
	int trackCardCount (void) const;
	/** True while the page is showing the single combined waveform (mixer off or no per-track
		capture from the backend). */
	bool isFallback (void) const;
	/** Columns in the current layout, or 0 in the empty state. */
	int columnCount (void) const;

	/** What the last refresh() applied, for the harness: the panel reads these from the settings
		store, so asserting them proves the settings page's changes reached the drawing rather
		than only the file. */
	int displayWindowSamples (void) const { return windowSamples; }
	/** The colour slot (0..31, or -1) of one track's tile, or -1 when that track has no tile. */
	int colourSlotForTrack (int trackIndex) const;
	juce::String triggerName (void) const;
	bool removesDc (void) const { return appliedRemoveDc; }
	bool normalises (void) const { return appliedNormalise; }
	/** The i18n key of the empty-state message being drawn, or empty while cards are shown. */
	juce::String emptyStateKey (void) const;
	/** Whether one card's last frame was drawn as a flat line (silent, stopped or DC-only). */
	bool isCardFlat (int cardIndex) const;

private:
	class Canvas;

	enum class Mode { empty, tracks, fallback };

	/** Everything one tile draws: its label/icon/colour and the current frame's trace. */
	struct Tile
	{
		int trackIndex = -1;
		bool mix = false;
		chips::ChannelFamily family = chips::ChannelFamily::none;
		int chipIndex = -1;
		int colorSlot = -1;
		juce::String name;
		juce::String groupName;
		juce::String tooltip;
		playback::scope::Trace trace;
		std::vector<float> points;		// normalised (-1..1) samples for the current window
	};

	void rebuildTiles (const std::vector<playback::TrackInfo>& tracks, bool fallbackMode,
					   playback::scope::ColorMode colorMode);
	/** Fills `tile.points` from the current `history` buffer using the trace's window. */
	void fillPoints (Tile& tile, bool removeDc);
	/** Computes the grid and resizes the scrolled canvas to it. */
	void layoutCanvas (void);
	/** Calls layoutCanvas() only when the track count, columns setting or viewport size moved. */
	void layoutCanvasIfNeeded (void);
	void paintTiles (juce::Graphics& g, juce::Rectangle<int> area);
	void paintTile (juce::Graphics& g, const Tile& tile, juce::Rectangle<int> area, bool hovered);
	int tileIndexAt (juce::Point<int> canvasPosition) const;
	void setHoveredTile (int index);

	toybox::PlaybackEngine& engine;
	IconButton settingsButton { "oscilloscope-settings", "Oscilloscope settings",
								IconButton::Icon::settings };

	std::unique_ptr<Canvas> canvas;
	juce::Viewport viewport;

	Mode mode = Mode::empty;
	Mode lastMode = Mode::empty;
	bool emptyIsNoTracks = false;

	// The display options the last refresh() fed to the pure pipeline (see the harness queries).
	playback::scope::TriggerMode appliedTrigger = playback::scope::TriggerMode::peak;
	bool appliedRemoveDc = true;
	bool appliedNormalise = true;

	std::vector<Tile> tiles;
	std::vector<playback::scope::TraceState> traceStates;
	playback::scope::TraceState fallbackState;
	std::vector<float> history;			// scratch for readTrackScope() / readScope(), 3W long
	ScopeGrid grid;

	int windowSamples = 0;
	int columnsSetting = 0;
	/** Sample rate of the current build, read only when the generation changes (outputSampleRate()
		takes the engine lock, so polling it every frame would stall the UI against the audio
		thread). Every rate change rebuilds the players and so bumps the generation. */
	double cachedSampleRate = 44100.0;
	uint32_t lastGeneration = 0;
	double lastRefreshMs = 0.0;
	int hoveredTile = -1;

	// What layoutCanvas() was last computed for (see layoutCanvasIfNeeded()).
	int layoutCount = -1;
	int layoutColumns = -1;
	int layoutWidth = -1;
	int layoutHeight = -1;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OscilloscopePanel)
};

} // namespace toybox::ui
