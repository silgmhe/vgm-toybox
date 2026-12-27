#pragma once

#include <cstddef>
#include <string>

#include "midi/SongIr.h"

namespace toybox::formats::s98
{

/** Which project chip an S98 device type names, or `unknown` for a type libvgm's player skips.

	The table mirrors `S98_DEV_LIST` in libs/libvgm/player/s98player.cpp:29-52. It lives here
	rather than being shared with libvgm because libvgm's copy is file-local; the loader tests
	hold every supported type to this mapping so the two cannot drift apart silently. Both
	PSG spellings (YM2149 and AY-3-8910) map to the same ChipKind, which is also why their
	instances share one counter - libvgm counts instances by the mapped device id. */
midi::ChipKind chipKindForS98Device (uint32_t s98DeviceType);

/** Reads an S98/S98 v2/S98 v3 image into the format-neutral SongIr.

	Only the register stream is translated. S98 has no data-block command, so `roms`,
	`ramCopies` and `dacSeeks` stay empty. Device clocks are left zero for the runtime to fill
	in from `PLR_DEV_INFO`, as VgmSongLoader does: libvgm adjusts an AY8910's clock for the
	AY type before it reaches the device. */
class S98SongLoader final : public midi::ISongLoader
{
public:
	bool load (const void* data, std::size_t size, midi::SongIr& out, std::string& error) override;
};

} // namespace toybox::formats::s98
