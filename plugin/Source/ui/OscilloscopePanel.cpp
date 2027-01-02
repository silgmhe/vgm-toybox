#include "OscilloscopePanel.h"

#include "ButtonPaint.h"
#include "ChannelButtonMetrics.h"
#include "ChannelGlyphs.h"
#include "Theme.h"
#include "i18n/LanguageManager.h"
#include "playback/PlaybackEngine.h"
#include "settings/SettingsStore.h"

#include <algorithm>
#include <cmath>

namespace toybox::ui
{

namespace
{
	constexpr int kPaddingX = theme::cardPadding;	// 12, matching the other cards
	constexpr int kPaddingY = 8;
	constexpr int kHeaderHeight = 28;
	constexpr int kHeaderGap = 6;
	constexpr int kSettingsButtonSize = 28;
	constexpr int kNoticeHeight = 28;
	constexpr int kNoticeGap = 8;
	constexpr int kNoticeTextInset = 10;
	constexpr int kTitleButtonGap = 8;

	constexpr float kBorderInset = 0.5f;
	constexpr float kBorderThickness = 1.0f;
	constexpr float kNoticeCornerRadius = 6.0f;
	constexpr float kTitleFontSize = 13.0f;
	constexpr float kEmptyStateFontSize = 12.5f;
	constexpr float kNoticeFontSize = 11.0f;

	/** Inside a tile: a 22 px M/S row at the top right, then a 14 px centred readout row, then
		the plot. The title + buttons fit the top 28 px (22 px buttons from y=4), the readout sits
		just below (y=27..41), and the plot starts at 44 so neither can overlap it. At the minimum
		108 px tile height the plot still has 54 px. */
	constexpr int kTileLabelInset = 9;
	constexpr int kTileLabelTop = 7;
	constexpr int kTileLabelHeight = 16;
	constexpr int kTileButtonTop = 4;
	constexpr int kTileButtonLabelGap = 6;
	constexpr int kTileReadoutTop = 27;
	constexpr int kTileReadoutHeight = 14;
	constexpr int kTilePlotInset = 10;
	constexpr int kTilePlotTop = 44;

	constexpr float kTileCornerRadius = 8.0f;
	constexpr float kTileLabelFontSize = 11.5f;
	constexpr float kTileReadoutFontSize = 10.0f;
	constexpr float kTilePlotThickness = 2.0f;
	constexpr float kFlatLineAlpha = 0.86f;

	constexpr int kTileIconSize = 15;
	constexpr int kTileIconGap = 5;
	constexpr int kTileGroupGap = 4;
	constexpr int kTileGroupMinWidth = 12;

	/** Width a track tile reserves on its right for M/S plus the gap before the labels. */
	constexpr int kTileButtonPairWidth = compactButtonHeight * 2 + compactButtonGap + kTileButtonLabelGap;

	juce::Colour tileBottomColour (void)
	{
		// The tile reads as recessed: its background runs from scopeTile towards the grid colour
		// by about a quarter, which is the gradient the prototype's CSS drew.
		return theme::scopeTile().interpolatedWith (theme::scopeGrid(), 0.25f);
	}

	/** The readout row in canvas coordinates: full inner width, 14 px high, hit-tested as one
		strip so the hover hint is easy to reach (D16). */
	juce::Rectangle<int> tileReadoutArea (juce::Rectangle<int> tileArea)
	{
		return { tileArea.getX() + kTileLabelInset, tileArea.getY() + kTileReadoutTop,
				 juce::jmax (0, tileArea.getWidth() - 2 * kTileLabelInset), kTileReadoutHeight };
	}
}

//==============================================================================
/** The scrolled area that paints the tiles and owns hover/tooltips. */
class OscilloscopePanel::Canvas : public juce::Component,
								  public juce::TooltipClient
{
public:
	explicit Canvas (OscilloscopePanel& ownerToUse)
		: owner (ownerToUse)
	{
		setOpaque (false);
		setComponentID ("oscilloscope.canvas");
	}

	void paint (juce::Graphics& g) override
	{
		owner.paintTiles (g, getLocalBounds());
	}

	juce::String getTooltip (void) override
	{
		const int index = owner.hoveredTile;

		if (index >= 0 && index < (int) owner.tiles.size())
		{
			if (owner.hoveredReadout)
			{
				return i18n::tr ("visualiser.scopeReadoutHint");
			}

			return owner.tiles[(size_t) index].tooltip;
		}

		return {};
	}

	void mouseMove (const juce::MouseEvent& event) override
	{
		owner.updateHover (event.getPosition());
	}

	void mouseExit (const juce::MouseEvent&) override
	{
		owner.clearHover();
	}

	void mouseWheelMove (const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
	{
		if (owner.handleWheel (event.getPosition(), wheel, event.mods))
		{
			return;
		}

		// Plain wheel: pass it up to the viewport so the tile list still scrolls.
		juce::Component::mouseWheelMove (event, wheel);
	}

private:
	OscilloscopePanel& owner;

	JUCE_DECLARE_NON_COPYABLE (Canvas)
};

//==============================================================================
OscilloscopePanel::OscilloscopePanel (toybox::PlaybackEngine& engineToUse)
	: engine (engineToUse)
{
	setComponentID ("view.oscilloscope");
	setOpaque (false);

	settingsButton.setComponentID ("oscilloscope.settings");
	settingsButton.onClick = [this]
	{
		if (onOpenSettings != nullptr)
		{
			onOpenSettings();
		}
	};
	addAndMakeVisible (settingsButton);

	canvas = std::make_unique<Canvas> (*this);

	// Vertical scrolling only; the bar is the theme's (ToyboxLookAndFeel sets the ScrollBar
	// colour ids once, like the mixer's bar).
	viewport.setScrollBarsShown (true, false);
	viewport.setViewedComponent (canvas.get(), false);
	addChildComponent (viewport);

	refreshLanguage();
}

OscilloscopePanel::~OscilloscopePanel (void)
{
	// The viewport must let go of the canvas before the canvas member is destroyed.
	viewport.setViewedComponent (nullptr, false);
}

void OscilloscopePanel::styleTileButton (juce::TextButton& button, bool mute) const
{
	// Same language as the mixer strip's M/S pair: mute red, solo amber, primary text on the
	// amber face, and the neutral material face's label in the secondary colour when off.
	button.setColour (juce::TextButton::buttonOnColourId, mute ? theme::mute() : theme::solo());
	button.setColour (juce::TextButton::textColourOnId,
					  mute ? theme::onAccent() : theme::primaryText());
	button.setColour (juce::TextButton::textColourOffId, theme::secondaryText());
}

void OscilloscopePanel::lookAndFeelChanged (void)
{
	for (auto& tile : tiles)
	{
		if (tile.muteButton != nullptr)
		{
			styleTileButton (*tile.muteButton, true);
		}

		if (tile.soloButton != nullptr)
		{
			styleTileButton (*tile.soloButton, false);
		}
	}

	if (canvas != nullptr)
	{
		canvas->repaint();
	}

	repaint();
}

void OscilloscopePanel::rebuildTiles (const std::vector<playback::TrackInfo>& tracks, bool fallbackMode,
									  playback::scope::ColorMode colorMode)
{
	tiles.clear();
	traceStates.clear();
	fallbackState = {};
	hoveredTile = -1;
	hoveredReadout = false;
	layoutCount = -1;		// force layoutCanvas() to place the new tiles/buttons

	if (fallbackMode)
	{
		Tile tile;
		tile.mix = true;
		tile.trace.flat = true;
		tile.name = i18n::tr ("visualiser.scopeMixLabel");
		tile.tooltip = tile.name;
		tiles.push_back (std::move (tile));
		return;
	}

	tiles.reserve (tracks.size());

	for (size_t i = 0; i < tracks.size(); ++i)
	{
		const auto& info = tracks[i];
		const int trackIndex = (int) i;
		Tile tile;
		tile.trackIndex = trackIndex;
		tile.name = info.name;
		tile.groupName = info.groupName;
		tile.family = chips::familyOf (info.channelKind);
		tile.chipIndex = info.chipIndex;
		tile.colorSlot = playback::scope::colorSlot (colorMode, tile.family, tile.chipIndex, trackIndex);
		tile.tooltip = tile.groupName.isNotEmpty()
						   ? tile.name + " (" + tile.groupName + ")"
						   : tile.name;
		tile.trace.flat = true;

		const auto makeToggle = [this, trackIndex] (const char* label, bool mute)
		{
			auto button = std::make_unique<juce::TextButton> (label);
			button->setComponentID ("oscilloscope.track." + juce::String (trackIndex)
									+ (mute ? ".mute" : ".solo"));
			button->setTooltip (i18n::tr (mute ? "mixer.muteTooltip" : "mixer.soloTooltip"));
			// The engine owns the state; refresh() mirrors it into the button. Not toggling the
			// button itself avoids a second copy that could disagree with the mixer card.
			button->setClickingTogglesState (false);
			button->onClick = [this, trackIndex, mute]
			{
				const size_t index = (size_t) trackIndex;

				if (mute)
				{
					engine.setTrackMute (index, ! engine.isTrackMuted (index));
				}
				else
				{
					engine.setTrackSolo (index, ! engine.isTrackSoloed (index));
				}

				refresh();
			};
			styleTileButton (*button, mute);
			return button;
		};

		tile.muteButton = makeToggle ("M", true);
		tile.soloButton = makeToggle ("S", false);
		canvas->addAndMakeVisible (*tile.muteButton);
		canvas->addAndMakeVisible (*tile.soloButton);
		tiles.push_back (std::move (tile));
	}

	traceStates.resize (tracks.size());
}

void OscilloscopePanel::applySettings (void)
{
	const auto& store = settings::SettingsStore::getInstance();
	columnsSetting = store.getScopeColumns();
	appliedWindowMs = store.getScopeWindowMs();
	appliedTrigger = store.getScopeTrigger();
	appliedColorMode = store.getScopeColorMode();
	appliedRemoveDc = store.getScopeRemoveDc();
	appliedNormalise = store.getScopeNormalise();
	appliedMutedDisplay = store.getScopeMutedDisplay();
	appliedMaxAmplitudeZoom = (double) store.getScopeMaxAmplitudeZoom();
}

void OscilloscopePanel::syncTilesWithEngine (const std::vector<playback::TrackInfo>& tracks,
											 bool loaded)
{
	const bool hasTracks = loaded && ! tracks.empty();
	const bool fallback = hasTracks && (! engine.hasTrackScopes() || ! engine.isMixerEnabled());
	const Mode wantedMode = ! hasTracks ? Mode::empty : (fallback ? Mode::fallback : Mode::tracks);
	const int wantedCount = wantedMode == Mode::tracks
								? (int) tracks.size()
								: (wantedMode == Mode::fallback ? 1 : 0);

	const uint32_t generation = engine.getTrackScopeGeneration();
	const bool needsRebuild = (wantedMode != mode) || ((int) tiles.size() != wantedCount)
							  || (generation != lastGeneration);

	if (needsRebuild)
	{
		lastGeneration = generation;
		cachedSampleRate = engine.outputSampleRate();
		mode = wantedMode;
		emptyIsNoTracks = loaded;

		if (mode == Mode::tracks)
		{
			rebuildTiles (tracks, false, appliedColorMode);
		}
		else if (mode == Mode::fallback)
		{
			rebuildTiles ({}, true, appliedColorMode);
		}
		else
		{
			rebuildTiles ({}, false, appliedColorMode);		// clears tiles and trace states
		}
	}
	else if (mode == Mode::tracks)
	{
		// Colour mode can change without a song event; re-derive the slot, keep the traces.
		for (auto& tile : tiles)
		{
			tile.colorSlot = playback::scope::colorSlot (appliedColorMode, tile.family, tile.chipIndex,
														  tile.trackIndex);
		}
	}

	// Per-tile overrides live beside the tiles, not inside them: a generation bump (seek, stop,
	// rebuild) recreates tiles but must keep each track's chosen window/zoom (D15).
	if (mode != Mode::empty && trackViews.size() != tracks.size())
	{
		trackViews.resize (tracks.size());
	}
}

double OscilloscopePanel::frameSeconds (void)
{
	const double nowMs = juce::Time::getMillisecondCounterHiRes();
	double dt = (lastRefreshMs > 0.0) ? (nowMs - lastRefreshMs) / 1000.0 : 0.0;
	lastRefreshMs = nowMs;

	// A paused song keeps the last frame still: the ring does not advance, and a zero dt freezes
	// the normaliser's peak decay too.
	if (! engine.isPlaying())
	{
		dt = 0.0;
	}

	return juce::jmax (0.0, dt);
}

void OscilloscopePanel::prepareHistory (void)
{
	windowSamples = playback::scope::windowSamplesFor (cachedSampleRate, appliedWindowMs);

	int neededHistory = 3 * windowSamples;

	if (mode == Mode::tracks)
	{
		for (const auto& tile : tiles)
		{
			if (tile.mix || tile.trackIndex < 0)
			{
				continue;
			}

			const int samples = playback::scope::windowSamplesFor (
				cachedSampleRate, effectiveWindowMs (tile.trackIndex));
			neededHistory = juce::jmax (neededHistory, 3 * samples);
		}
	}

	if ((int) history.size() < neededHistory)
	{
		history.assign ((size_t) neededHistory, 0.0f);
	}
}

void OscilloscopePanel::refreshFallbackTile (double dt,
											 const playback::scope::TraceOptions& options)
{
	if (tiles.empty())
	{
		return;
	}

	Tile& tile = tiles.front();
	const int historyRequest = 3 * windowSamples;
	const int count = engine.readScope (history.data(), historyRequest);

	// readScope() does not report an absolute sample count to hold a trigger against, so
	// the combined card aligns every frame on its own (the peak smoother still carries).
	fallbackState.hasTrigger = false;
	tile.trace = playback::scope::computeTrace (history.data(), count, (uint64_t) count,
												windowSamples, dt, fallbackState, options);
	fillPoints (tile, appliedRemoveDc);
}

void OscilloscopePanel::syncMuteSoloButtons (Tile& tile, size_t trackIndex)
{
	if (tile.muteButton != nullptr)
	{
		const bool muted = engine.isTrackMuted (trackIndex);

		if (tile.muteButton->getToggleState() != muted)
		{
			tile.muteButton->setToggleState (muted, juce::dontSendNotification);
		}
	}

	if (tile.soloButton != nullptr)
	{
		const bool soloed = engine.isTrackSoloed (trackIndex);

		if (tile.soloButton->getToggleState() != soloed)
		{
			tile.soloButton->setToggleState (soloed, juce::dontSendNotification);
		}
	}
}

void OscilloscopePanel::refreshTrackTile (size_t tileIndex, double dt,
										  const playback::scope::TraceOptions& options)
{
	Tile& tile = tiles[tileIndex];
	const int trackIndex = tile.trackIndex;
	const size_t track = (size_t) trackIndex;

	syncMuteSoloButtons (tile, track);
	tile.readout = readoutText (tile);

	if (! engine.isTrackAudible (track))
	{
		if (appliedMutedDisplay == playback::scope::MutedDisplayMode::zero)
		{
			// Display-only override (D14): the ring still receives zeros, but the tile
			// reads as silent at once, even while paused or frozen.
			tile.trace = playback::scope::Trace {};
			tile.trace.flat = true;
			tile.points.clear();
		}

		// freeze: keep the last audible trace/points and do not advance this track's
		// trigger or peak state while it is muted/excluded.
		return;
	}

	const int trackWindowSamples = playback::scope::windowSamplesFor (
		cachedSampleRate, effectiveWindowMs (trackIndex));
	const int historyRequest = 3 * trackWindowSamples;
	uint64_t endSample = 0;
	const int count = engine.readTrackScope (track, history.data(), historyRequest, &endSample);

	playback::scope::TraceOptions tileOptions = options;
	tileOptions.amplitudeZoom = effectiveAmplitudeZoom (trackIndex);
	tile.trace = playback::scope::computeTrace (history.data(), count, endSample,
												trackWindowSamples, dt, traceStates[tileIndex], tileOptions);
	fillPoints (tile, appliedRemoveDc);
}

void OscilloscopePanel::finishFrame (void)
{
	const bool modeChanged = (mode != lastMode);
	lastMode = mode;

	if (modeChanged)
	{
		resized();
	}
	else
	{
		layoutCanvasIfNeeded();
	}

	repaint();
}

void OscilloscopePanel::refresh (void)
{
	applySettings();

	const auto& tracks = engine.getTracks();
	syncTilesWithEngine (tracks, engine.isLoaded());

	if (mode == Mode::empty)
	{
		finishFrame();
		return;
	}

	const double dt = frameSeconds();
	prepareHistory();

	playback::scope::TraceOptions options;
	options.trigger = appliedTrigger;
	options.removeDc = appliedRemoveDc;
	options.normalise = appliedNormalise;
	options.maxAmplitudeZoom = appliedMaxAmplitudeZoom;

	if (mode == Mode::fallback)
	{
		refreshFallbackTile (dt, options);
	}
	else
	{
		for (size_t i = 0; i < tiles.size() && i < traceStates.size(); ++i)
		{
			refreshTrackTile (i, dt, options);
		}
	}

	finishFrame();
}

void OscilloscopePanel::fillPoints (Tile& tile, bool removeDc)
{
	const auto& trace = tile.trace;

	if (trace.flat || trace.count <= 0 || trace.startIndex < 0
		|| trace.startIndex + trace.count > (int) history.size())
	{
		tile.points.clear();
		return;
	}

	tile.points.resize ((size_t) trace.count);

	for (int k = 0; k < trace.count; ++k)
	{
		tile.points[(size_t) k] = playback::scope::traceValue (trace, history[(size_t) (trace.startIndex + k)],
															   removeDc);
	}
}

void OscilloscopePanel::refreshLanguage (void)
{
	const auto tooltip = i18n::tr ("oscilloscope.settingsTooltip");
	settingsButton.setName (tooltip);
	settingsButton.setTooltip (tooltip);

	if (mode == Mode::fallback && ! tiles.empty())
	{
		tiles.front().name = i18n::tr ("visualiser.scopeMixLabel");
		tiles.front().tooltip = tiles.front().name;
	}

	for (auto& tile : tiles)
	{
		tile.readout = readoutText (tile);

		if (tile.muteButton != nullptr)
		{
			tile.muteButton->setTooltip (i18n::tr ("mixer.muteTooltip"));
		}

		if (tile.soloButton != nullptr)
		{
			tile.soloButton->setTooltip (i18n::tr ("mixer.soloTooltip"));
		}
	}

	if (canvas != nullptr)
	{
		canvas->repaint();
	}

	repaint();
}

void OscilloscopePanel::songChanged (void)
{
	// Force the next refresh() to rebuild everything from the engine.
	mode = Mode::empty;
	lastMode = Mode::empty;
	lastGeneration = 0;
	windowSamples = 0;
	history.clear();
	layoutCount = -1;
	layoutColumns = -1;
	layoutWidth = -1;
	layoutHeight = -1;
	hoveredTile = -1;
	hoveredReadout = false;
	// A new song starts from the settings values: per-tile window/amplitude tweaks are
	// runtime-only and explicitly reset on a song change (D15).
	trackViews.clear();
	rebuildTiles ({}, false, playback::scope::ColorMode::family);

	refresh();
}

int OscilloscopePanel::trackCardCount (void) const
{
	return (int) tiles.size();
}

bool OscilloscopePanel::isFallback (void) const
{
	return mode == Mode::fallback;
}

int OscilloscopePanel::columnCount (void) const
{
	return mode == Mode::empty ? 0 : grid.columns;
}

int OscilloscopePanel::colourSlotForTrack (int trackIndex) const
{
	for (const auto& tile : tiles)
	{
		if (! tile.mix && tile.trackIndex == trackIndex)
		{
			return tile.colorSlot;
		}
	}

	return -1;
}

juce::String OscilloscopePanel::triggerName (void) const
{
	return settings::SettingsStore::toString (appliedTrigger);
}

juce::String OscilloscopePanel::mutedDisplayName (void) const
{
	return settings::SettingsStore::toString (appliedMutedDisplay);
}

int OscilloscopePanel::muteSoloButtonCount (void) const
{
	int count = 0;

	for (const auto& tile : tiles)
	{
		if (tile.muteButton != nullptr)
		{
			++count;
		}

		if (tile.soloButton != nullptr)
		{
			++count;
		}
	}

	return count;
}

juce::String OscilloscopePanel::emptyStateKey (void) const
{
	if (mode != Mode::empty)
	{
		return {};
	}

	return emptyIsNoTracks ? "visualiser.scopeNoTracks" : "visualiser.scopeNoSong";
}

bool OscilloscopePanel::isCardFlat (int cardIndex) const
{
	if (cardIndex < 0 || cardIndex >= (int) tiles.size())
	{
		return true;
	}

	return tiles[(size_t) cardIndex].trace.flat;
}

int OscilloscopePanel::effectiveWindowMs (int trackIndex) const
{
	if (trackIndex >= 0 && trackIndex < (int) trackViews.size()
		&& trackViews[(size_t) trackIndex].windowMsOverride > 0)
	{
		return trackViews[(size_t) trackIndex].windowMsOverride;
	}

	return appliedWindowMs;
}

double OscilloscopePanel::effectiveAmplitudeZoom (int trackIndex) const
{
	if (trackIndex >= 0 && trackIndex < (int) trackViews.size())
	{
		return juce::jlimit (playback::scope::kMinAmplitudeZoom,
							 juce::jmax (playback::scope::kMinAmplitudeZoom, appliedMaxAmplitudeZoom),
							 trackViews[(size_t) trackIndex].amplitudeZoom);
	}

	return 1.0;
}

int OscilloscopePanel::tileWindowMs (int trackIndex) const
{
	if (mode != Mode::tracks || trackIndex < 0 || trackIndex >= (int) trackViews.size())
	{
		return 0;
	}

	return effectiveWindowMs (trackIndex);
}

double OscilloscopePanel::tileAmplitudeZoom (int trackIndex) const
{
	if (mode != Mode::tracks || trackIndex < 0 || trackIndex >= (int) trackViews.size())
	{
		return 1.0;
	}

	return effectiveAmplitudeZoom (trackIndex);
}

juce::String OscilloscopePanel::readoutText (const Tile& tile) const
{
	if (tile.mix || tile.trackIndex < 0)
	{
		return {};
	}

	const juce::String dot = juce::String::charToString ((juce::juce_wchar) 0x00B7);
	const juce::String times = juce::String::charToString ((juce::juce_wchar) 0x00D7);

	const juce::String amplitude = appliedNormalise
									   ? i18n::tr ("visualiser.scopeNormalised")
									   : juce::String::formatted ("%.2f", effectiveAmplitudeZoom (tile.trackIndex))
											 + times;

	return juce::String (effectiveWindowMs (tile.trackIndex)) + " ms " + dot + " " + amplitude;
}

juce::String OscilloscopePanel::readoutTextForTrack (int trackIndex) const
{
	for (const auto& tile : tiles)
	{
		if (! tile.mix && tile.trackIndex == trackIndex)
		{
			return tile.readout;
		}
	}

	return {};
}

juce::String OscilloscopePanel::tooltipText (void) const
{
	return canvas != nullptr ? canvas->getTooltip() : juce::String();
}

void OscilloscopePanel::resized (void)
{
	auto area = getLocalBounds().reduced (kPaddingX, kPaddingY);
	auto header = area.removeFromTop (kHeaderHeight);
	settingsButton.setBounds (header.removeFromRight (kSettingsButtonSize)
								  .withSizeKeepingCentre (kSettingsButtonSize, kSettingsButtonSize));
	area.removeFromTop (kHeaderGap);

	if (mode == Mode::fallback)
	{
		area.removeFromTop (kNoticeHeight + kNoticeGap);
	}

	viewport.setBounds (area);
	layoutCanvas();
}

void OscilloscopePanel::layoutCanvas (void)
{
	layoutCount = (int) tiles.size();
	layoutColumns = columnsSetting;
	layoutWidth = viewport.getWidth();
	layoutHeight = viewport.getHeight();

	if (mode == Mode::empty || tiles.empty() || layoutWidth <= 0 || layoutHeight <= 0)
	{
		grid = ScopeGrid {};
		viewport.setVisible (false);

		if (canvas != nullptr)
		{
			canvas->setBounds ({});
		}

		return;
	}

	viewport.setVisible (true);

	int usableWidth = layoutWidth;
	grid = computeScopeGrid (usableWidth, layoutHeight, (int) tiles.size(), columnsSetting);

	// When the grid is taller than the viewport a vertical scrollbar appears inside it; reserve
	// its width and lay the tiles out again so the right-hand column does not slide under it.
	const int scrollBarWidth = viewport.getScrollBarThickness();

	if (grid.contentHeight > layoutHeight && usableWidth > scrollBarWidth + kScopeMinTileWidth)
	{
		usableWidth -= scrollBarWidth;
		grid = computeScopeGrid (usableWidth, layoutHeight, (int) tiles.size(), columnsSetting);
	}

	if (canvas != nullptr)
	{
		canvas->setBounds (0, 0, usableWidth, juce::jmax (grid.contentHeight, layoutHeight));
		canvas->repaint();
	}

	layoutTileButtons();
}

void OscilloscopePanel::layoutTileButtons (void)
{
	const int count = juce::jmin ((int) tiles.size(), (int) grid.cells.size());
	const int buttonSize = compactButtonHeight;

	for (int i = 0; i < count; ++i)
	{
		Tile& tile = tiles[(size_t) i];

		if (tile.mix || tile.muteButton == nullptr || tile.soloButton == nullptr)
		{
			continue;
		}

		const juce::Rectangle<int> cell = tileCellArea (i);
		const int right = cell.getRight() - kTileLabelInset;
		const int top = cell.getY() + kTileButtonTop;
		const juce::Rectangle<int> soloArea (right - buttonSize, top, buttonSize, buttonSize);
		const juce::Rectangle<int> muteArea (soloArea.getX() - compactButtonGap - buttonSize,
											 top, buttonSize, buttonSize);

		tile.muteButton->setBounds (muteArea);
		tile.soloButton->setBounds (soloArea);
	}
}

void OscilloscopePanel::layoutCanvasIfNeeded (void)
{
	if (layoutCount == (int) tiles.size() && layoutColumns == columnsSetting
		&& layoutWidth == viewport.getWidth() && layoutHeight == viewport.getHeight())
	{
		return;
	}

	layoutCanvas();
}

int OscilloscopePanel::tileIndexAt (juce::Point<int> canvasPosition) const
{
	const int count = juce::jmin ((int) tiles.size(), (int) grid.cells.size());

	for (int i = 0; i < count; ++i)
	{
		const auto& cell = grid.cells[(size_t) i];

		if (juce::Rectangle<int> (cell.x, cell.y, cell.width, cell.height).contains (canvasPosition))
		{
			return i;
		}
	}

	return -1;
}

juce::Rectangle<int> OscilloscopePanel::tileCellArea (int tileIndex) const
{
	if (tileIndex < 0 || tileIndex >= (int) grid.cells.size())
	{
		return {};
	}

	const auto& cell = grid.cells[(size_t) tileIndex];
	return { cell.x, cell.y, cell.width, cell.height };
}

void OscilloscopePanel::updateHover (juce::Point<int> canvasPosition)
{
	const int index = tileIndexAt (canvasPosition);
	const bool overReadout = index >= 0 && index < (int) tiles.size() && ! tiles[(size_t) index].mix
							 && tileReadoutArea (tileCellArea (index)).contains (canvasPosition);
	const bool tileChanged = (index != hoveredTile);

	if (! tileChanged && overReadout == hoveredReadout)
	{
		return;
	}

	hoveredTile = index;
	hoveredReadout = overReadout;

	if (tileChanged && canvas != nullptr)
	{
		canvas->repaint();
	}
}

void OscilloscopePanel::clearHover (void)
{
	if (hoveredTile == -1 && ! hoveredReadout)
	{
		return;
	}

	hoveredTile = -1;
	hoveredReadout = false;

	if (canvas != nullptr)
	{
		canvas->repaint();
	}
}

bool OscilloscopePanel::handleWheel (juce::Point<int> canvasPosition, const juce::MouseWheelDetails& wheel,
									 const juce::ModifierKeys& mods)
{
	const bool ctrl = mods.isCtrlDown();
	const bool alt = mods.isAltDown();

	if ((! ctrl && ! alt) || wheel.isInertial || std::abs (wheel.deltaY) < 0.01f)
	{
		return false;
	}

	const int tileIndex = tileIndexAt (canvasPosition);

	if (tileIndex < 0 || tileIndex >= (int) tiles.size())
	{
		return false;
	}

	Tile& tile = tiles[(size_t) tileIndex];

	if (tile.mix || tile.trackIndex < 0 || tile.trackIndex >= (int) trackViews.size())
	{
		return false;
	}

	// JUCE reports deltaY with the OS scroll direction appended via isReversed; "physically up"
	// is what the user means by wheel up, regardless of natural scrolling (D15).
	const bool physicallyUp = wheel.isReversed ? wheel.deltaY < 0.0f : wheel.deltaY > 0.0f;
	const int direction = physicallyUp ? 1 : -1;
	TrackViewState& view = trackViews[(size_t) tile.trackIndex];
	const auto& store = settings::SettingsStore::getInstance();

	if (ctrl)
	{
		const int current = view.windowMsOverride > 0 ? view.windowMsOverride : store.getScopeWindowMs();
		view.windowMsOverride = playback::scope::wheeledWindowMs (current, direction,
																  store.getScopeWindowWheelStep());
		refresh();
		return true;
	}

	// Alt+wheel: inactive while normalise is on, but consumed so nothing else reacts (D15).
	if (appliedNormalise)
	{
		return true;
	}

	view.amplitudeZoom = playback::scope::wheeledAmplitudeZoom (
		view.amplitudeZoom, direction, store.getScopeAmplitudeWheelStep(),
		(double) store.getScopeMaxAmplitudeZoom());
	refresh();
	return true;
}

void OscilloscopePanel::paint (juce::Graphics& g)
{
	auto area = getLocalBounds().reduced (kPaddingX, kPaddingY);
	auto header = area.removeFromTop (kHeaderHeight);

	g.setFont (juce::Font (juce::FontOptions (kTitleFontSize, juce::Font::bold)));
	g.setColour (theme::primaryText());
	g.drawText (i18n::tr ("view.oscilloscope"),
				header.withTrimmedRight (kSettingsButtonSize + kTitleButtonGap),
				juce::Justification::centredLeft, true);

	area.removeFromTop (kHeaderGap);

	if (mode == Mode::empty)
	{
		g.setColour (theme::secondaryText());
		g.setFont (juce::Font (juce::FontOptions (kEmptyStateFontSize)));
		g.drawText (i18n::tr (emptyIsNoTracks ? "visualiser.scopeNoTracks" : "visualiser.scopeNoSong"),
					area, juce::Justification::centred, true);
		return;
	}

	if (mode == Mode::fallback)
	{
		auto notice = area.removeFromTop (kNoticeHeight);
		area.removeFromTop (kNoticeGap);

		g.setColour (theme::scopeTile());
		g.fillRoundedRectangle (notice.toFloat(), kNoticeCornerRadius);
		g.setColour (theme::scopeGrid());
		g.drawRoundedRectangle (notice.toFloat().reduced (kBorderInset), kNoticeCornerRadius,
								kBorderThickness);

		g.setColour (theme::secondaryText());
		g.setFont (juce::Font (juce::FontOptions (kNoticeFontSize)));
		g.drawText (i18n::tr ("visualiser.scopeMixerOff"), notice.reduced (kNoticeTextInset, 0),
					juce::Justification::centredLeft, true);
	}
}

void OscilloscopePanel::paintTiles (juce::Graphics& g, juce::Rectangle<int> area)
{
	const int count = juce::jmin ((int) tiles.size(), (int) grid.cells.size());

	for (int i = 0; i < count; ++i)
	{
		const auto& cell = grid.cells[(size_t) i];
		const juce::Rectangle<int> tileArea (area.getX() + cell.x, area.getY() + cell.y,
											 cell.width, cell.height);
		paintTile (g, tiles[(size_t) i], tileArea, i == hoveredTile);
	}
}

void OscilloscopePanel::paintTile (juce::Graphics& g, const Tile& tile,
								   juce::Rectangle<int> area, bool hovered)
{
	if (area.getWidth() < 8 || area.getHeight() < 8)
	{
		return;
	}

	paintTileBackground (g, area.toFloat(), hovered);
	paintTileGlow (g, tile);
	paintTileLabel (g, tile, area);
	paintTileReadout (g, tile, area);

	// --- the plot area ---------------------------------------------------------------------------
	auto plot = area.withTrimmedLeft (kTilePlotInset)
					.withTrimmedRight (kTilePlotInset)
					.withTrimmedBottom (kTilePlotInset)
					.withTrimmedTop (kTilePlotTop);

	if (plot.getHeight() < 4 || plot.getWidth() < 8)
	{
		return;
	}

	paintTileTrace (g, tile, plot);
}

void OscilloscopePanel::paintTileBackground (juce::Graphics& g, const juce::Rectangle<float>& tileArea,
											 bool hovered)
{
	// Recessed background: a subtle vertical gradient from the tile colour towards the grid line.
	juce::ColourGradient gradient (theme::scopeTile(), tileArea.getCentreX(), tileArea.getY(),
								   tileBottomColour(), tileArea.getCentreX(), tileArea.getBottom(),
								   false);
	g.setGradientFill (gradient);
	g.fillRoundedRectangle (tileArea, kTileCornerRadius);

	g.setColour (hovered ? theme::accent() : theme::scopeGrid());
	g.drawRoundedRectangle (tileArea.reduced (kBorderInset), kTileCornerRadius, kBorderThickness);
}

void OscilloscopePanel::paintTileGlow (juce::Graphics& g, const Tile& tile)
{
	// A toggled M/S button glows; the glow reaches past the button's own bounds, so the container
	// paints it before the child buttons draw themselves (ButtonPaint.h).
	if (tile.muteButton != nullptr && tile.muteButton->getToggleState())
	{
		drawButtonGlow (g, tile.muteButton->getBounds(), theme::muteGlow(), theme::compactGlowBlur);
	}

	if (tile.soloButton != nullptr && tile.soloButton->getToggleState())
	{
		drawButtonGlow (g, tile.soloButton->getBounds(), theme::soloGlow(), theme::compactGlowBlur);
	}
}

void OscilloscopePanel::paintTileLabel (juce::Graphics& g, const Tile& tile, juce::Rectangle<int> area)
{
	// The label row: icon + name (primary) + "(group)" (secondary, ellipsised).
	auto labelArea = area.withTrimmedLeft (kTileLabelInset)
						 .withTrimmedRight (kTileLabelInset + (tile.mix ? 0 : kTileButtonPairWidth))
						 .withTrimmedTop (kTileLabelTop)
						 .withHeight (kTileLabelHeight);
	auto textArea = labelArea;

	if (tile.family != chips::ChannelFamily::none)
	{
		const auto iconArea = textArea.removeFromLeft (kTileIconSize)
								  .withSizeKeepingCentre (kTileIconSize, kTileIconSize);
		drawChannelGlyph (g, tile.family, iconArea.toFloat(), theme::secondaryText());
		textArea.removeFromLeft (kTileIconGap);
	}

	const juce::Font nameFont { juce::FontOptions (kTileLabelFontSize, juce::Font::bold) };
	const juce::Font groupFont { juce::FontOptions (kTileLabelFontSize) };

	if (textArea.getWidth() > 0)
	{
		const float nameWidth = nameFont.getStringWidthFloat (tile.name);
		const int drawnNameWidth = juce::jmin (textArea.getWidth(),
											   (int) std::ceil (nameWidth) + 1);
		g.setFont (nameFont);
		g.setColour (theme::primaryText());
		g.drawText (tile.name, textArea.removeFromLeft (drawnNameWidth),
					juce::Justification::centredLeft, true);

		if (tile.groupName.isNotEmpty() && textArea.getWidth() > kTileGroupMinWidth)
		{
			textArea.removeFromLeft (kTileGroupGap);
			g.setFont (groupFont);
			g.setColour (theme::secondaryText());
			g.drawText ("(" + tile.groupName + ")", textArea,
						juce::Justification::centredLeft, true);
		}
	}
}

void OscilloscopePanel::paintTileReadout (juce::Graphics& g, const Tile& tile, juce::Rectangle<int> area)
{
	// The constant readout: effective window and amplitude (D16). The text was built in refresh().
	if (tile.mix)
	{
		return;
	}

	const auto readoutArea = tileReadoutArea (area);

	if (readoutArea.getWidth() <= 0 || readoutArea.getHeight() <= 0)
	{
		return;
	}

	g.setFont (juce::Font (juce::FontOptions (kTileReadoutFontSize)));
	g.setColour (theme::secondaryText());
	g.drawText (tile.readout, readoutArea, juce::Justification::centred, true);
}

void OscilloscopePanel::paintTileTrace (juce::Graphics& g, const Tile& tile, juce::Rectangle<int> plot)
{
	const float plotLeft = (float) plot.getX();
	const float plotRight = (float) plot.getRight();
	const float centreY = (float) plot.getCentreY();
	const float halfHeight = (float) plot.getHeight() * 0.5f;

	// Centre reference line.
	g.setColour (theme::scopeGrid());
	g.fillRect (juce::Rectangle<float> (plotLeft, centreY - 0.5f, plotRight - plotLeft, 1.0f));

	const juce::Colour waveColour = tile.mix
										? theme::accent()
										: (tile.colorSlot >= 0 ? theme::scopeColor (tile.colorSlot)
															   : theme::secondaryText());

	if (tile.trace.flat || tile.points.empty())
	{
		const float y = centreY - juce::jlimit (-1.0f, 1.0f, tile.trace.flatY) * halfHeight;
		g.setColour (waveColour.withMultipliedAlpha (kFlatLineAlpha));
		g.drawLine (plotLeft, y, plotRight, y, kTilePlotThickness);
		return;
	}

	// At most two vertices per pixel column: the window can hold thousands of samples, and a path
	// with every one of them costs more than the curve it draws.
	const int sampleCount = (int) tile.points.size();
	const int steps = juce::jmax (1, juce::jmin (sampleCount - 1, juce::jmax (2, plot.getWidth() * 2)));
	juce::Path path;

	for (int i = 0; i <= steps; ++i)
	{
		const float position = (float) (sampleCount - 1) * (float) i / (float) steps;
		const int i0 = (int) position;
		const int i1 = juce::jmin (sampleCount - 1, i0 + 1);
		const float fraction = position - (float) i0;
		const float value = tile.points[(size_t) i0]
							+ (tile.points[(size_t) i1] - tile.points[(size_t) i0]) * fraction;
		const float x = plotLeft + (plotRight - plotLeft) * (float) i / (float) steps;
		const float y = centreY - juce::jlimit (-1.0f, 1.0f, value) * halfHeight;

		if (i == 0)
		{
			path.startNewSubPath (x, y);
		}
		else
		{
			path.lineTo (x, y);
		}
	}

	g.setColour (waveColour);
	g.strokePath (path, juce::PathStrokeType (kTilePlotThickness, juce::PathStrokeType::curved,
											  juce::PathStrokeType::rounded));
}

} // namespace toybox::ui
