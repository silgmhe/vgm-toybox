#include "S98CommandReader.h"

#include <cstring>

namespace toybox::formats::s98
{
namespace
{
	uint32_t readLe32 (const uint8_t* p)
	{
		return (uint32_t) p[0]
			   | ((uint32_t) p[1] << 8)
			   | ((uint32_t) p[2] << 16)
			   | ((uint32_t) p[3] << 24);
	}

	/** The v0/v1 fallback device: one OPNA at the clock libvgm assumes (s98player.cpp:241-249). */
	S98DeviceHeader defaultDevice (void)
	{
		S98DeviceHeader device;
		device.devType = 4;		// OPNA
		device.clock = 7987200;
		return device;
	}
}

S98CommandReader::S98CommandReader (const void* data, std::size_t imageSize)
{
	bytes = static_cast<const uint8_t*> (data);
	size = imageSize;
	valid = readHeader();
	if (valid)
	{
		position = streamOffset;
	}
}

bool S98CommandReader::readHeader (void)
{
	if (bytes == nullptr || size < 0x20 || std::memcmp (bytes, "S98", 3) != 0)
	{
		return false;
	}

	const char versionChar = (char) bytes[3];
	if (versionChar < '0' || versionChar > '3')
	{
		return false;
	}

	formatVersion = (uint8_t) (versionChar - '0');
	timingNumerator = readLe32 (bytes + 0x04);
	timingDenominator = readLe32 (bytes + 0x08);
	const uint32_t dataOffset = readLe32 (bytes + 0x14);

	// Version 0 clears both timing fields and version 1 clears only the denominator, then zero
	// means the format defaults; copying that order keeps the effective clock identical to libvgm's.
	if (formatVersion == 0)
	{
		timingNumerator = 0;
		timingDenominator = 0;
	}
	else if (formatVersion == 1)
	{
		timingDenominator = 0;
	}

	if (timingNumerator == 0)
	{
		timingNumerator = 10;
	}
	if (timingDenominator == 0)
	{
		timingDenominator = 1000;
	}

	// The command stream has to start inside the image; a header that names a position past the
	// file (or inside itself) is damaged, not an empty song.
	if (dataOffset < 0x20 || dataOffset > size)
	{
		return false;
	}

	streamOffset = (std::size_t) dataOffset;

	deviceHeaders.clear();

	if (formatVersion <= 1)
	{
		deviceHeaders.push_back (defaultDevice());
	}
	else if (formatVersion == 2)
	{
		// A v2 device table is a list of 16-byte entries terminated by type 0. It must end inside
		// the header region; without that check a missing terminator would read the command
		// stream as device records.
		std::size_t pos = 0x20;
		for (;;)
		{
			if (pos + 16 > dataOffset)
			{
				return false;
			}

			S98DeviceHeader device;
			device.devType = readLe32 (bytes + pos);
			device.clock = readLe32 (bytes + pos + 4);
			if (device.devType == 0)
			{
				break;
			}

			deviceHeaders.push_back (device);
			pos += 16;
		}
	}
	else
	{
		const uint32_t count = readLe32 (bytes + 0x1C);
		if ((uint64_t) count * 16 > (uint64_t) (dataOffset - 0x20))
		{
			return false;
		}

		for (uint32_t i = 0; i < count; ++i)
		{
			const std::size_t pos = 0x20 + (std::size_t) i * 16;
			S98DeviceHeader device;
			device.devType = readLe32 (bytes + pos);
			device.clock = readLe32 (bytes + pos + 4);
			device.pan = readLe32 (bytes + pos + 8);
			deviceHeaders.push_back (device);
		}
	}

	// libvgm inserts the default device whenever the table came out empty, whatever the version.
	if (deviceHeaders.empty())
	{
		deviceHeaders.push_back (defaultDevice());
	}

	return true;
}

bool S98CommandReader::readVarInt (uint32_t& value)
{
	value = 0;
	unsigned shift = 0;

	for (;;)
	{
		if (position >= size || shift >= 32)
		{
			return false;
		}

		const uint8_t byte = bytes[position++];
		const uint64_t part = (uint64_t) (byte & 0x7F) << shift;
		if (part > (uint64_t) UINT32_MAX - value)
		{
			return false;
		}

		value |= (uint32_t) part;

		if ((byte & 0x80) == 0)
		{
			return true;
		}

		shift += 7;
	}
}

bool S98CommandReader::next (S98Command& command)
{
	if (! valid || ended)
	{
		return false;
	}

	while (position < size)
	{
		const uint8_t raw = bytes[position++];

		if (raw == 0xFF)
		{
			if (currentTick == UINT32_MAX)
			{
				valid = false;
				return false;
			}

			++currentTick;
			continue;
		}

		if (raw == 0xFE)
		{
			uint32_t wait = 0;
			if (! readVarInt (wait))
			{
				valid = false;
				return false;
			}

			const uint64_t nextTick = (uint64_t) currentTick + 2u + (uint64_t) wait;
			if (nextTick > UINT32_MAX)
			{
				valid = false;
				return false;
			}

			currentTick = (uint32_t) nextTick;
			continue;
		}

		if (raw == 0xFD)
		{
			ended = true;
			command = S98Command {};
			command.kind = S98Command::Kind::end;
			command.tick = currentTick;
			command.streamOrder = nextOrder;
			return true;
		}

		if (position + 2 > size)
		{
			valid = false;
			return false;		// a write missing its register/value bytes is a truncated stream
		}

		command = S98Command {};
		command.kind = S98Command::Kind::registerWrite;
		command.device = (uint8_t) (raw >> 1);
		command.port = (uint8_t) (raw & 1);
		command.reg = bytes[position];
		command.data = bytes[position + 1];
		command.tick = currentTick;
		command.streamOrder = nextOrder++;
		position += 2;
		return true;
	}

	// EOF on a command boundary: libvgm's DoCommand treats this as an early end with a warning.
	// Accepting it as a clean end matches what the playback core will play.
	ended = true;
	return false;
}

} // namespace toybox::formats::s98
