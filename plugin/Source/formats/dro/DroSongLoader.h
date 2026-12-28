#pragma once

#include <cstddef>
#include <string>

#include "midi/SongIr.h"

namespace toybox::formats::dro
{

/** Reads a DOSBox Raw OPL image into the format-neutral SongIr.

	Only the register stream is translated. DRO has no data-block command and its chips
	(OPL2 / DualOPL2 / OPL3) have no sample memory, so `roms`, `ramCopies` and `dacSeeks` stay
	empty. Device clocks are left zero for the runtime to fill from `PLR_DEV_INFO`, as the VGM
	and S98 loaders do.

	`tickRate` is 1000 Hz: DRO's tick is one millisecond (`DROPlayer::_tickFreq`, and
	`GetSongInfo` reports tickRateMul=1 / tickRateDiv=1000). `totalTicks` is the parsed stream's
	end, not the header's advisory length in milliseconds: real files disagree, and libvgm plays
	to EOF. */
class DroSongLoader final : public midi::ISongLoader
{
public:
	bool load (const void* data, std::size_t size, midi::SongIr& out, std::string& error) override;
};

} // namespace toybox::formats::dro
