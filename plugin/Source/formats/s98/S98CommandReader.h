#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace toybox::formats::s98
{

/** One device entry from an S98 v2 or v3 header. `pan` exists only in v3 and is parsed for
	completeness; libvgm's player does not use it when it starts the device either. */
struct S98DeviceHeader
{
	uint32_t devType = 0;
	uint32_t clock = 0;
	uint32_t pan = 0;
};

/** One register write from an S98 stream at its absolute tick.

	`device` is the S98 header index, not the project's ChipSlot index: which device that names is
	the loader's business, where the device table is mapped to ChipKind. */
struct S98Command
{
	enum class Kind
	{
		registerWrite,	// device/port/reg/data carry the write
		end				// 0xFD - no data follows
	};

	Kind kind = Kind::end;
	uint8_t device = 0;
	uint8_t port = 0;
	uint8_t reg = 0;
	uint8_t data = 0;
	uint32_t tick = 0;			// absolute tick this write happens on
	uint32_t streamOrder = 0;	// one per write, in stream order
};

/** Walks one S98 image (versions 0-3): header, device table and command stream.

	This is the format layer, like VgmCommandReader for VGM. It copies the parsing rules from
	libs/libvgm/player/s98player.cpp rather than the prose spec, because the playback core is the
	reference the analysis has to agree with:

	- version 0 and 1 carry no device table and default to one OPNA at 7987200 Hz (s98player.cpp:203-249);
	- version 2's table starts at 0x20 and ends at device type 0; version 3 counts its entries at 0x1C;
	- tickMult/tickDiv default to 10/1000 when zero after the version-specific blanking (s98player.cpp:251-254);
	- 0xFF advances one tick, 0xFE advances a varint plus two, 0xFD ends the stream; every other byte
	  is a three-byte device write whose low bit is the port (s98player.cpp:1346-1382).

	The reader reports writes and the end marker; it skips the wait bytes itself and exposes the
	clock through timeTicks(), which after next() returns false is the same total CalcSongLength()
	counts. Destination chips and the DCSG register special case are the loader's job. */
class S98CommandReader
{
public:
	explicit S98CommandReader (const void* data, std::size_t size);

	/** False for a non-S98 image, an unsupported version or a damaged/truncated stream. */
	bool isValid (void) const { return valid; }

	uint8_t version (void) const { return formatVersion; }
	uint32_t tickMult (void) const { return timingNumerator; }
	uint32_t tickDiv (void) const { return timingDenominator; }
	const std::vector<S98DeviceHeader>& devices (void) const { return deviceHeaders; }

	/** Ticks elapsed after everything read so far. */
	uint32_t timeTicks (void) const { return currentTick; }

	/** Next register write or the end marker. False at the end of the stream, clean or damaged. */
	bool next (S98Command& command);

private:
	bool readHeader (void);
	bool readVarInt (uint32_t& value);

	const uint8_t* bytes = nullptr;
	std::size_t size = 0;
	std::size_t streamOffset = 0;
	std::size_t position = 0;

	bool valid = false;
	bool ended = false;
	uint8_t formatVersion = 0;
	uint32_t timingNumerator = 10;
	uint32_t timingDenominator = 1000;
	uint32_t currentTick = 0;
	uint32_t nextOrder = 0;
	std::vector<S98DeviceHeader> deviceHeaders;
};

} // namespace toybox::formats::s98
