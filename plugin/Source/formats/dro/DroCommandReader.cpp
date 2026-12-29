#include "DroCommandReader.h"

#include <cstring>
#include <limits>

namespace toybox::formats::dro
{
namespace
{
	uint16_t readLe16 (const uint8_t* p)
	{
		return (uint16_t) (((uint16_t) p[1] << 8) | (uint16_t) p[0]);
	}

	uint32_t readLe32 (const uint8_t* p)
	{
		return (uint32_t) p[0]
			   | ((uint32_t) p[1] << 8)
			   | ((uint32_t) p[2] << 16)
			   | ((uint32_t) p[3] << 24);
	}

	/** Maps the file's hardware byte onto the three devices, with libvgm's version-dependent
		meaning and its v2 DualOPL2 promotion (`droplayer.cpp:158-162`, `:189-232`). */
	Hardware hardwareFor (uint16_t versionMajor, uint8_t rawHardware, bool initTouchedOpl3,
						  uint8_t opl3Enable)
	{
		if (versionMajor < 2)
		{
			// v0/v1 files swap the two values relative to v2: 1 is OPL3, 2 is DualOPL2. Anything
			// outside the three known values falls through to the player's `default` (OPL3).
			if (rawHardware == 0)
			{
				return Hardware::opl2;
			}

			if (rawHardware == 2)
			{
				return Hardware::dualOpl2;
			}

			return Hardware::opl3;
		}

		if (rawHardware == 0)
		{
			return Hardware::opl2;
		}

		if (rawHardware == 1)
		{
			// DOSBox 0.73 wrote DualOPL2 for many OPL3 files; DROPlayer's default DETECT mode
			// promotes it only when the initialization block actually enabled OPL3 (0x105 bit 0).
			return (initTouchedOpl3 && (opl3Enable & 0x01u) != 0) ? Hardware::opl3
																  : Hardware::dualOpl2;
		}

		return Hardware::opl3;
	}
}

DroCommandReader::DroCommandReader (const void* data, std::size_t imageSize)
{
	// Same order as DROPlayer::PlayerCanLoadFile: size first, then the signature
	// (droplayer.cpp:86-93), so a short file and a non-DRO file say different things.
	if (data == nullptr || imageSize < 0x10)
	{
		failure = "truncated DRO header";
		return;
	}

	if (std::memcmp (data, "DBRAWOPL", 8) != 0)
	{
		failure = "not a DRO stream";
		return;
	}

	bytes = static_cast<const uint8_t*> (data);
	size = imageSize;

	if (! readHeader () || ! scanInitBlock ())
	{
		return;
	}

	position = dataOffset;
	valid = true;
}

bool DroCommandReader::fail (const char* reason)
{
	failure = reason;
	valid = false;
	return false;
}

bool DroCommandReader::addTicks (uint32_t delta)
{
	if (delta > std::numeric_limits<uint32_t>::max () - currentTick)
	{
		return fail ("DRO timing exceeds a 32-bit tick count");
	}

	currentTick += delta;
	return true;
}

bool DroCommandReader::readHeader (void)
{
	const uint32_t versionWord = readLe32 (bytes + 0x08);

	// libvgm decides the version from this one word: v0 left length where the versions go,
	// v1 stores minor/major, and v2 stores major/minor (droplayer.cpp:111-130).
	if ((versionWord & 0xFF00FF00u) != 0)
	{
		major = 0;
		minor = 0;
	}
	else if ((versionWord & 0x0000FFFFu) == 0)
	{
		minor = readLe16 (bytes + 0x08);
		major = readLe16 (bytes + 0x0A);
	}
	else
	{
		major = readLe16 (bytes + 0x08);
		minor = readLe16 (bytes + 0x0A);
	}

	if (major > 2)
	{
		return fail ("unsupported DRO version");
	}

	switch (major)
	{
	case 0:
		if (size < 0x11)
		{
			return fail ("truncated DRO v0 header");
		}

		fileHardware = bytes[0x10];
		dataOffset = 0x11;
		break;

	case 1:
		if (size < 0x18)
		{
			return fail ("truncated DRO v1 header");
		}

		{
			const uint32_t rawHardware = readLe32 (bytes + 0x14);
			fileHardware = (rawHardware <= 0xFFu) ? (uint8_t) rawHardware : 0xFF;
		}
		dataOffset = 0x18;
		break;

	case 2:
	default:
		if (size < 0x1A)
		{
			return fail ("truncated DRO v2 header");
		}

		fileHardware = bytes[0x14];

		// 0x15 format, 0x16 compression and 0x0C data size are read by libvgm's loader but never
		// used by the player; the stream is always read as interleaved pairs until EOF (see
		// DROPlayer::DoCommand_v2). Keep the same behaviour rather than inventing a rejection
		// the player does not make.
		delayShort = bytes[0x17];
		delayLong = bytes[0x18];
		{
			const uint32_t declaredCount = bytes[0x19];

			// libvgm computes dataOfs from the raw count before clamping the lookup table to
			// 0x80 entries (droplayer.cpp:177-182). Mirror that ordering.
			dataOffset = 0x1Au + declaredCount;
			if (dataOffset > size)
			{
				return fail ("DRO register map exceeds the image");
			}

			registerCount = declaredCount > 0x80u ? 0x80u : declaredCount;
			registerMap.assign (bytes + 0x1A, bytes + 0x1A + registerCount);
		}
		break;
	}

	resolvedHardware = hardwareFor (major, fileHardware, false, 0x00);
	return true;
}

bool DroCommandReader::scanInitBlock (void)
{
	std::size_t pos = dataOffset;

	if (major < 2)
	{
		uint8_t scanSelector = 0;
		uint32_t lastRegister = 0;

		// First pass: the increasing register dump at the start of a v0/v1 file. It stops where
		// the register number goes backwards (droplayer.cpp:256-281).
		while (pos < size)
		{
			const uint8_t command = bytes[pos];
			if (command == 0x02 || command == 0x03)
			{
				scanSelector = (uint8_t) (command & 0x01);
				++pos;
				continue;
			}

			const uint32_t reg = ((uint32_t) scanSelector << 8) | command;
			if (reg < lastRegister)
			{
				break;
			}

			if (pos + 1 >= size)
			{
				return fail ("truncated DRO initialization block");
			}

			lastRegister = reg;
			pos += 2;
		}

		// Second pass: the remaining initialization commands, up to the first delay or a real
		// escape (droplayer.cpp:282-304).
		while (pos < size)
		{
			const uint8_t command = bytes[pos];
			if (command == 0x00 || command == 0x01)
			{
				break;
			}

			if (command == 0x02 || command == 0x03)
			{
				scanSelector = (uint8_t) (command & 0x01);
				++pos;
				continue;
			}

			if (command == 0x04)
			{
				if (pos + 1 >= size)
				{
					return fail ("truncated DRO initialization block");
				}

				if (bytes[pos + 1] < 0x08)
				{
					break;
				}
			}
			else if (pos + 1 >= size)
			{
				return fail ("truncated DRO initialization block");
			}

			pos += 2;
		}

		initBlockEnd = pos;
		return true;
	}

	// v2: only the initialization block matters for the DualOPL2-to-OPL3 fix. It ends at the
	// first delay code or an out-of-range map index (droplayer.cpp:306-324).
	bool touchedOpl3 = false;
	uint8_t opl3Enable = 0;

	while (pos < size)
	{
		const uint8_t command = bytes[pos];
		if (command == delayShort || command == delayLong)
		{
			break;
		}

		const uint32_t mapIndex = command & 0x7Fu;
		if (mapIndex >= registerCount)
		{
			break;
		}

		if (pos + 1 >= size)
		{
			return fail ("truncated DRO initialization block");
		}

		const uint32_t reg = ((uint32_t) (command & 0x80u) << 1) | registerMap[mapIndex];
		if (reg == 0x105)
		{
			touchedOpl3 = true;
			opl3Enable = bytes[pos + 1];
		}

		pos += 2;
	}

	// readHeader resolved the header's raw value first; redo the mapping now that the
	// initialization block's 0x105 state is known (only v2 DualOPL2 consults it).
	resolvedHardware = hardwareFor (major, fileHardware, touchedOpl3, opl3Enable);

	return true;
}

bool DroCommandReader::next (DroCommand& command)
{
	if (! valid || ended)
	{
		return false;
	}

	return (major < 2) ? nextV1 (command) : nextV2 (command);
}

bool DroCommandReader::nextV1 (DroCommand& command)
{
	while (position < size)
	{
		uint8_t cmd = bytes[position++];

		if (cmd == 0x00)
		{
			if (position >= size)
			{
				return fail ("truncated DRO delay");
			}

			if (! addTicks (1u + bytes[position++]))
			{
				return false;
			}

			continue;
		}

		if (cmd == 0x01 && position >= initBlockEnd)
		{
			// A v1 0x01 is a two-byte delay unless the two bytes have the shape of an unescaped
			// register write, which is how DOSBox's own writers sometimes emit register 1
			// (droplayer.cpp:999-1002). Inside the initialization block it is always a write.
			if (position + 2 > size)
			{
				return fail ("truncated DRO delay");
			}

			const uint8_t low = bytes[position];
			const uint8_t high = bytes[position + 1];
			const bool unescapedWrite
				= (low & (uint8_t) ~0x20u) == 0 && (high == 0x08 || high >= 0x20);

			if (! unescapedWrite)
			{
				const uint32_t delta = 1u + (uint32_t) low + ((uint32_t) high << 8);
				if (! addTicks (delta))
				{
					return false;
				}

				position += 2;
				continue;
			}
		}
		else if (cmd == 0x02 || cmd == 0x03)
		{
			selector = (uint8_t) (cmd & 0x01);
			continue;
		}
		else if (cmd == 0x04)
		{
			if (position >= size)
			{
				return fail ("truncated DRO write");
			}

			// Only a following byte below 0x08 is an escaped register number, and only outside
			// the initialization block; elsewhere 0x04 is a direct write to register 4
			// (droplayer.cpp:1015-1025).
			if (bytes[position] < 0x08 && position >= initBlockEnd)
			{
				cmd = bytes[position++];
			}
		}

		if (position >= size)
		{
			return fail ("truncated DRO write");
		}

		command.selector = selector;
		command.reg = cmd;
		command.data = bytes[position++];
		command.tick = currentTick;
		command.streamOrder = nextOrder++;
		return true;
	}

	ended = true;
	return false;
}

bool DroCommandReader::nextV2 (DroCommand& command)
{
	while (position < size)
	{
		if (size - position < 2)
		{
			return fail ("truncated DRO command");
		}

		const uint8_t first = bytes[position];
		const uint8_t data = bytes[position + 1];
		position += 2;

		// Delay codes are tested before the map: a map may contain 0x00/0x01 as register values
		// without those values becoming delay commands (droplayer.cpp:1050-1059).
		if (first == delayShort)
		{
			if (! addTicks (1u + data))
			{
				return false;
			}

			continue;
		}

		if (first == delayLong)
		{
			if (! addTicks (((uint32_t) data + 1u) << 8))
			{
				return false;
			}

			continue;
		}

		const uint8_t port = (uint8_t) ((first & 0x80u) >> 7);
		const uint8_t mapIndex = (uint8_t) (first & 0x7Fu);
		if (mapIndex >= registerCount)
		{
			continue;		// libvgm ignores a map index past regCmdCnt
		}

		command.selector = port;
		command.reg = registerMap[mapIndex];
		command.data = data;
		command.tick = currentTick;
		command.streamOrder = nextOrder++;
		return true;
	}

	ended = true;
	return false;
}

} // namespace toybox::formats::dro
