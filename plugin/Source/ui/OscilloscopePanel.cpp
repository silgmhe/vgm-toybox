#include "OscilloscopePanel.h"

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

	/** Inside a tile: 9 px labels, a 16 px label row, then a 3 px gap to the 28 px plot top. */
	constexpr int kTileLabelInset = 9;
	constexpr int kTileLabelTop = 7;
	constexpr int kTileLabelHeight = 16;
	constexpr int kTilePlotInset = 10;
	constexpr int kTilePlotTop = 28;

	constexpr float kTileCornerRadius = 8.0f;
	constexpr float kTileLabelFontSize = 11.5f;
	constexpr float kTilePlotThickness = 2.0f;
	constexpr float kFlatLineAlpha = 0.86f;

	juce::Colour tileBottomColour (void)
	{
		// The tile reads as recessed: its background runs from scopeTile towards the grid colour
		// by about a quarter, which is the gradient the prototype's CSS drew.
		return theme::scopeTile().interpolatedWith (theme::scopeGrid(), 0.25f);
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
			return owner.tiles[(size_t) index].tooltip;
		}

		return {};
	}

	void mouseMove (const juce::MouseEvent& event) override
	{
		owner.setHoveredTile (owner.tileIndexAt (event.getPosition()));
	}

	void mouseExit (const juce::MouseEvent&) override
	{
		owner.setHoveredTile (-1);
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

void OscilloscopePanel::rebuildTiles (const std::vector<playback::TrackInfo>& tracks, bool fallbackMode,
									  playback::scope::ColorMode colorMode)
{
	tiles.clear();
	traceStates.clear();
	fallbackState = {};
	hoveredTile = -1;

	if (fallbackMode)
	{
		Tile tile;
		tile.mix = true;
		tile.name = i18n::tr ("visualiser.scopeMixLabel");
		tile.tooltip = tile.name;
		tiles.push_back (std::move (tile));
		return;
	}

	tiles.reserve (tracks.size());

	for (size_t i = 0; i < tracks.size(); ++i)
	{
		const auto& info = tracks[i];
		Tile tile;
		tile.trackIndex = (int) i;
		tile.name = info.name;
		tile.groupName = info.groupName;
		tile.family = chips::familyOf (info.channelKind);
		tile.chipIndex = info.chipIndex;
		tile.colorSlot = playback::scope::colorSlot (colorMode, tile.family, tile.chipIndex, tile.trackIndex);
		tile.tooltip = tile.groupName.isNotEmpty()
						   ? tile.name + " (" + tile.groupName + ")"
						   : tile.name;
		tiles.push_back (std::move (tile));
	}

	traceStates.resize (tracks.size());
}

void OscilloscopePanel::refresh (void)
{
	const auto& store = settings::SettingsStore::getInstance();
	columnsSetting = store.getScopeColumns();
	const int windowMs = store.getScopeWindowMs();
	const auto triggerMode = store.getScopeTrigger();
	const auto colorMode = store.getScopeColorMode();
	const bool removeDc = store.getScopeRemoveDc();
	const bool normalise = store.getScopeNormalise();

	appliedTrigger = triggerMode;
	appliedRemoveDc = removeDc;
	appliedNormalise = normalise;

	const auto& tracks = engine.getTracks();
	const bool loaded = engine.isLoaded();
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
			rebuildTiles (tracks, false, colorMode);
		}
		else if (mode == Mode::fallback)
		{
			rebuildTiles ({}, true, colorMode);
		}
		else
		{
			rebuildTiles ({}, false, colorMode);		// clears tiles and trace states
		}
	}
	else if (mode == Mode::tracks)
	{
		// Colour mode can change without a song event; re-derive the slot, keep the traces.
		for (auto& tile : tiles)
		{
			tile.colorSlot = playback::scope::colorSlot (colorMode, tile.family, tile.chipIndex, tile.trackIndex);
		}
	}

	if (mode == Mode::empty)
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
		return;
	}

	const double nowMs = juce::Time::getMillisecondCounterHiRes();
	double dt = (lastRefreshMs > 0.0) ? (nowMs - lastRefreshMs) / 1000.0 : 0.0;
	lastRefreshMs = nowMs;

	// A paused song keeps the last frame still: the ring does not advance, and a zero dt freezes
	// the normaliser's peak decay too.
	if (! engine.isPlaying())
	{
		dt = 0.0;
	}

	dt = juce::jmax (0.0, dt);

	const int wantedWindow = playback::scope::windowSamplesFor (cachedSampleRate, windowMs);

	if (wantedWindow != windowSamples)
	{
		windowSamples = wantedWindow;
		history.assign ((size_t) (3 * windowSamples), 0.0f);
	}

	const int historyRequest = 3 * windowSamples;

	if ((int) history.size() < historyRequest)
	{
		history.assign ((size_t) historyRequest, 0.0f);
	}

	playback::scope::TraceOptions options;
	options.trigger = triggerMode;
	options.removeDc = removeDc;
	options.normalise = normalise;

	if (mode == Mode::fallback)
	{
		if (! tiles.empty())
		{
			Tile& tile = tiles.front();
			const int count = engine.readScope (history.data(), historyRequest);

			// readScope() does not report an absolute sample count to hold a trigger against, so
			// the combined card aligns every frame on its own (the peak smoother still carries).
			fallbackState.hasTrigger = false;
			tile.trace = playback::scope::computeTrace (history.data(), count, (uint64_t) count,
														windowSamples, dt, fallbackState, options);
			fillPoints (tile, removeDc);
		}
	}
	else if (mode == Mode::tracks)
	{
		for (size_t i = 0; i < tiles.size() && i < traceStates.size(); ++i)
		{
			Tile& tile = tiles[i];
			uint64_t endSample = 0;
			const int count = engine.readTrackScope (i, history.data(), historyRequest, &endSample);
			tile.trace = playback::scope::computeTrace (history.data(), count, endSample,
														windowSamples, dt, traceStates[i], options);
			fillPoints (tile, removeDc);
		}
	}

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

void OscilloscopePanel::setHoveredTile (int index)
{
	if (index == hoveredTile)
	{
		return;
	}

	hoveredTile = index;

	if (canvas != nullptr)
	{
		canvas->repaint();
	}
}

void OscilloscopePanel::paint (juce::Graphics& g)
{
	auto area = getLocalBounds().reduced (kPaddingX, kPaddingY);
	auto header = area.removeFromTop (kHeaderHeight);

	g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
	g.setColour (theme::primaryText());
	g.drawText (i18n::tr ("view.oscilloscope"),
				header.withTrimmedRight (kSettingsButtonSize + 8),
				juce::Justification::centredLeft, true);

	area.removeFromTop (kHeaderGap);

	if (mode == Mode::empty)
	{
		g.setColour (theme::secondaryText());
		g.setFont (juce::Font (juce::FontOptions (12.5f)));
		g.drawText (i18n::tr (emptyIsNoTracks ? "visualiser.scopeNoTracks" : "visualiser.scopeNoSong"),
					area, juce::Justification::centred, true);
		return;
	}

	if (mode == Mode::fallback)
	{
		auto notice = area.removeFromTop (kNoticeHeight);
		area.removeFromTop (kNoticeGap);

		g.setColour (theme::scopeTile());
		g.fillRoundedRectangle (notice.toFloat(), 6.0f);
		g.setColour (theme::scopeGrid());
		g.drawRoundedRectangle (notice.toFloat().reduced (0.5f), 6.0f, 1.0f);

		g.setColour (theme::secondaryText());
		g.setFont (juce::Font (juce::FontOptions (11.0f)));
		g.drawText (i18n::tr ("visualiser.scopeMixerOff"), notice.reduced (10, 0),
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

	const auto tileArea = area.toFloat();

	// Recessed background: a subtle vertical gradient from the tile colour towards the grid line.
	{
		juce::ColourGradient gradient (theme::scopeTile(), tileArea.getCentreX(), tileArea.getY(),
									   tileBottomColour(), tileArea.getCentreX(), tileArea.getBottom(),
									   false);
		g.setGradientFill (gradient);
		g.fillRoundedRectangle (tileArea, kTileCornerRadius);
	}

	g.setColour (hovered ? theme::accent() : theme::scopeGrid());
	g.drawRoundedRectangle (tileArea.reduced (0.5f), kTileCornerRadius, 1.0f);

	// --- the label row: icon + name (primary) + "(group)" (secondary, ellipsised) ---------------
	{
		auto labelArea = area.withTrimmedLeft (kTileLabelInset)
							 .withTrimmedRight (kTileLabelInset)
							 .withTrimmedTop (kTileLabelTop)
							 .withHeight (kTileLabelHeight);
		auto textArea = labelArea;

		if (tile.family != chips::ChannelFamily::none)
		{
			const int iconSize = 15;
			const auto iconArea = textArea.removeFromLeft (iconSize)
									  .withSizeKeepingCentre (iconSize, iconSize);
			drawChannelGlyph (g, tile.family, iconArea.toFloat(), theme::secondaryText());
			textArea.removeFromLeft (5);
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

			if (tile.groupName.isNotEmpty() && textArea.getWidth() > 12)
			{
				textArea.removeFromLeft (4);
				g.setFont (groupFont);
				g.setColour (theme::secondaryText());
				g.drawText ("(" + tile.groupName + ")", textArea,
							juce::Justification::centredLeft, true);
			}
		}
	}

	// --- the plot area ---------------------------------------------------------------------------
	auto plot = area.withTrimmedLeft (kTilePlotInset)
					.withTrimmedRight (kTilePlotInset)
					.withTrimmedBottom (kTilePlotInset)
					.withTrimmedTop (kTilePlotTop);

	if (plot.getHeight() < 4 || plot.getWidth() < 8)
	{
		return;
	}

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
