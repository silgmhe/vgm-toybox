#pragma once

#include <cstdint>
#include <vector>

namespace toybox::backends::libvgm
{

/** **The MoonSound's 2 MB sample ROM, compiled in.**

	An OPL4 rip writes its own samples and leaves the machine's YRW801 ROM to the player; the VGM
	pack says so in its notes. The audio player and the wavetable decoder need the same bytes, so
	they come from one place: the binary data target `VGMToyboxYrw801` (`assets/rom/yrw801.rom`).

	The reference is stable for the program's lifetime. The ROM is third-party material; embedding
	it in a distributed binary is the caller's licensing decision, not something this wrapper can
	make for them.
*/
const std::vector<uint8_t>& yrw801Rom (void);

} // namespace toybox::backends::libvgm
