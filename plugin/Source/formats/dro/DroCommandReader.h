#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace toybox::formats::dro
{

/** **The OPL hardware a DRO image names**, after libvgm's v0/v1 value swap and its v2 DualOPL2
	fix-up. These are the only three devices a DRO header can produce: 1 x YM3812, 2 x YM3812, or
	1 x YMF262 (`libs/libvgm/player/droplayer.cpp:214-232`). */
enum class Hardware
{
	opl2,
	dualOpl2,
	opl3
};

/** One register write from a DRO stream at its absolute tick.

	`selector` is DRO's own 0/1 selection (chip for the OPL2 family, register bank for the OPL3),
	not a project device or port id: how it maps onto `SongIr::chips` is `DroSongLoader`'s
	business, the same way S98's device index is `S98SongLoader`'s. */
struct DroCommand
{
	uint8_t selector = 0;
	uint8_t reg = 0;
	uint8_t data = 0;
	uint32_t tick = 0;			// absolute; one tick is one millisecond
	uint32_t streamOrder = 0;	// one per emitted write, in stream order
};

/** Walks one DOSBox Raw OPL image (versions 0, 1 and 2).

	This is the format layer, like `S98CommandReader`: it copies the parsing rules from
	`libs/libvgm/player/droplayer.cpp` rather than the prose spec or `droplayer.hpp`'s header
	comments, because the player is the reference the analysis has to agree with. The header
	comments in `droplayer.hpp` do not match the code or real files (v0/v1/v2 field offsets);
	see docs/research/2026-12-28-dro-visualisation.md section 2.1.

	What it mirrors, with the source line it comes from:
	- version detection from the u32 at 0x08 (`droplayer.cpp:111-132`), not an explicit field;
	- v0 (`0x08` length / `0x0C` data size / `0x10` hw, stream at `0x11`), v1 (`0x08` minor /
	  `0x0A` major, `0x0C` length / `0x10` size / `0x14` hw, stream at `0x18`) and v2
	  (`0x08` major / `0x0A` minor, `0x0C` pairs, `0x10` ms, `0x14` hw, `0x15..0x19` format /
	  compression / delay codes / map count, map at `0x1A`, stream at `0x1A + count`)
	  (`droplayer.cpp:138-185`);
	- v0/v1 hw byte `0` is OPL2, `1` OPL3 and `2` DualOPL2, while v2 is `0` OPL2 / `1` DualOPL2 /
	  `2` OPL3, and unknown values fall to OPL3 (`droplayer.cpp:217-232`);
	- v2 DualOPL2 is promoted to OPL3 when the initialization block writes 0x105 with bit 0 set
	  (`droplayer.cpp:189-212`, `:306-324`);
	- v0/v1 missing-escape rules during the initialization block and the two unescaped
	  `0x01` patterns after it (`droplayer.cpp:240-305`, `:975-1032`);
	- v2 delay codes before map lookup, invalid map indexes ignored (`droplayer.cpp:1034-1069`);
	- the stream ends at the image's end, not at the header's data size, and nothing follows the
	  commands (`droplayer.cpp:977-980`, `:1036-1039`).

	Where libvgm reads past a truncated image, this reader rejects it instead: `isValid()` turns
	false and `error()` names the reason. Valid files are parsed identically. */
class DroCommandReader
{
public:
	explicit DroCommandReader (const void* data, std::size_t imageSize);

	/** False for a non-DRO image, an unsupported version, or a damaged/truncated stream. */
	bool isValid (void) const { return valid; }
	const std::string& error (void) const { return failure; }

	uint16_t versionMajor (void) const { return major; }
	uint16_t versionMinor (void) const { return minor; }
	Hardware hardware (void) const { return resolvedHardware; }

	/** Ticks elapsed after everything read so far; one tick is one millisecond. */
	uint32_t timeTicks (void) const { return currentTick; }

	/** Next register write. False at the end of the stream, clean or damaged. */
	bool next (DroCommand& command);

private:
	bool fail (const char* reason);
	bool readHeader (void);
	bool scanInitBlock (void);
	bool addTicks (uint32_t delta);
	bool nextV1 (DroCommand& command);
	bool nextV2 (DroCommand& command);

	const uint8_t* bytes = nullptr;
	std::size_t size = 0;
	std::size_t position = 0;
	std::size_t initBlockEnd = 0;
	bool valid = false;
	bool ended = false;
	std::string failure;

	uint16_t major = 0;
	uint16_t minor = 0;
	uint8_t fileHardware = 0;
	uint32_t dataOffset = 0;
	uint32_t currentTick = 0;
	uint32_t nextOrder = 0;

	/** v0/v1 selectors (0x02/0x03); initialised to 0 like DROPlayer::Reset. */
	uint8_t selector = 0;

	/** v2 delay codes and register map, in the file's own numbering. */
	uint8_t delayShort = 0;
	uint8_t delayLong = 0;
	uint32_t registerCount = 0;
	std::vector<uint8_t> registerMap;

	Hardware resolvedHardware = Hardware::opl2;
};

} // namespace toybox::formats::dro
