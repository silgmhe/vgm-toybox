#include "ScopeLayout.h"

#include <algorithm>

namespace toybox::ui
{

ScopeGrid computeScopeGrid (int width, int height, int trackCount, int columnOverride)
{
	ScopeGrid grid;

	if (trackCount <= 0)
	{
		return grid;
	}

	const int gap = kScopeGridGap;
	const int maxColumns = std::min (trackCount, settings::scope::maxColumns);
	const int safeWidth = std::max (width, kScopeMinTileWidth);
	int columns = 1;

	if (columnOverride > 0)
	{
		columns = std::clamp (columnOverride, 1, maxColumns);
	}
	else
	{
		const int fit = std::clamp ((safeWidth + gap) / (kScopeMinTileWidth + gap), 1, maxColumns);
		const int rowsForFit = (trackCount + fit - 1) / fit;
		columns = (trackCount + rowsForFit - 1) / rowsForFit;
	}

	const int rows = (trackCount + columns - 1) / columns;
	const int neededHeight = rows * kScopeMinTileHeight + (rows - 1) * gap;
	const int tileHeight = (height >= neededHeight)
							   ? (height - (rows - 1) * gap) / rows
							   : kScopeMinTileHeight;
	const int tileWidth = std::max (1, (std::max (width, 0) - (columns - 1) * gap) / columns);

	grid.columns = columns;
	grid.rows = rows;
	grid.tileWidth = tileWidth;
	grid.tileHeight = tileHeight;
	grid.contentHeight = rows * tileHeight + (rows - 1) * gap;
	grid.cells.reserve ((std::size_t) trackCount);

	for (int i = 0; i < trackCount; ++i)
	{
		const int row = i / columns;
		const int column = i % columns;
		grid.cells.push_back (ScopeCell { column * (tileWidth + gap), row * (tileHeight + gap),
										  tileWidth, tileHeight });
	}

	return grid;
}

} // namespace toybox::ui
