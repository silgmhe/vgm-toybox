#include "Yrw801Rom.h"

#include "Yrw801Data.h"

namespace toybox::backends::libvgm
{

const std::vector<uint8_t>& yrw801Rom (void)
{
	// One copy for every decoder and the audio callback. The binary data is already immutable;
	// this merely gives the C++ layer an iterator-friendly view of it.
	static const std::vector<uint8_t> rom (
		reinterpret_cast<const uint8_t*> (Yrw801Data::yrw801_rom),
		reinterpret_cast<const uint8_t*> (Yrw801Data::yrw801_rom) + Yrw801Data::yrw801_romSize);

	return rom;
}

} // namespace toybox::backends::libvgm
