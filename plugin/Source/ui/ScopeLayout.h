#pragma once

#include <vector>

#include "settings/SettingsDefaults.h"

namespace toybox::ui
{

/** One tile's rectangle inside the oscilloscope canvas (pixels, origin top-left). */
struct ScopeCell
{
	int x = 0;
	int y = 0;
	int width = 0;
	int height = 0;
};

/** Where `computeScopeGrid()` puts the tiles: the balanced column count, the row height and every
	cell's rectangle. When `contentHeight` exceeds the height it was given the page scrolls
	vertically - the function itself only reports the number. */
struct ScopeGrid
{
	int columns = 0;
	int rows = 0;
	int tileWidth = 0;
	int tileHeight = 0;
	int contentHeight = 0;
	std::vector<ScopeCell> cells;
};

/** Layout metrics of the oscilloscope grid. Pure constants because `vgm_ui_test` asserts the
	arithmetic without a window. */
constexpr int kScopeGridGap = 8;
constexpr int kScopeMinTileWidth = 220;
constexpr int kScopeMinTileHeight = 108;

/** **Where each track's tile goes** (design doc §4.3) - a pure function so the layout is tested by
	assertion rather than by looking at a screenshot.

	- `columnOverride` 0 asks for the balanced automatic layout: the widest column count that still
	  gives every tile `kScopeMinTileWidth` (capped at `settings::scope::maxColumns`), then rows are
	  derived from that and the columns are reduced so the last row is as full as possible
	  (12 tracks on a wide panel -> 4 columns x 3 rows, 19 -> 5 x 4).
	- An override of 1..5 fixes the column count (clamped to the track count).
	- Tile width fills the available width equally; tile height fills the available height equally
	  down to `kScopeMinTileHeight`, below which the height is left at the minimum and the content
	  grows taller than `height` (the viewport scrolls).
	- Zero tracks produce an empty grid.
*/
ScopeGrid computeScopeGrid (int width, int height, int trackCount, int columnOverride = 0);

} // namespace toybox::ui
