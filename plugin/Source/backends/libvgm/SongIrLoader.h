#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include "midi/SongIr.h"

namespace toybox::backends::libvgm
{

/** Loads the parsed form of the image a libvgm player opened, or null when no loader knows it.

	`playerType` is libvgm's player type (FCC_VGM, FCC_S98, FCC_DRO, ...) read back from the
	player the probe started. That is one decision shared with playback: a second magic-byte sniff
	here could disagree with the engine that actually plays the file. A format libvgm plays but
	this table does not name yet (GYM) returns null, which leaves the display and MIDI empty rather
	than guessing at its command stream.

	Adding a libvgm format is one row in the table in SongIrLoader.cpp and one ISongLoader
	implementation under formats/. */
std::shared_ptr<const midi::SongIr> loadSongIr (uint32_t playerType, const void* data,
												std::size_t size);

} // namespace toybox::backends::libvgm
