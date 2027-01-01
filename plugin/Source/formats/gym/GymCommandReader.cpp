#include "GymCommandReader.h"

#include <algorithm>
#include <cstring>
#include <limits>

#include <zlib.h>

namespace toybox::formats::gym
{
namespace
{
	constexpr std::size_t kGymxHeaderSize = 0x1AC;
	constexpr std::size_t kGymxUncompressedSizeOffset = 0x1A8;

	/** How much of a headerless stream libvgm's `CheckRawGYMFile` actually sees: `PlayerCanLoadFile`
		reads only `0x200` bytes first (gymplayer.cpp:95-96) and `DataLoader_GetSize` returns the
		bytes loaded so far (`DataLoader.c:32-34`, `:77-82`). */
	constexpr std::size_t kRawHeuristicWindow = 0x200;

	/** Same ceiling as `LibvgmVgz.cpp`'s decompressed image cap: a small compressed GYM must not be
		able to ask for gigabytes. */
	constexpr uint32_t kMaxPayloadBytes = 64u * 1024u * 1024u;

	uint32_t readLe32 (const uint8_t* p)
	{
		return (uint32_t) p[0]
			   | ((uint32_t) p[1] << 8)
			   | ((uint32_t) p[2] << 16)
			   | ((uint32_t) p[3] << 24);
	}
}

GymCommandReader::GymCommandReader (const void* data, std::size_t imageSize)
{
	if (data == nullptr || imageSize < 4)
	{
		fail ("truncated GYM header");
		return;
	}

	const auto* raw = static_cast<const uint8_t*> (data);

	if (std::memcmp (raw, "GYMX", 4) == 0)
	{
		if (imageSize < kGymxHeaderSize)
		{
			fail ("truncated GYMX header");
			return;
		}

		const uint32_t uncompressedSize = readLe32 (raw + kGymxUncompressedSizeOffset);
		if (uncompressedSize == 0)
		{
			bytes = raw + kGymxHeaderSize;
			streamSize = imageSize - kGymxHeaderSize;
		}
		else
		{
			if (! inflatePayload (raw + kGymxHeaderSize, imageSize - kGymxHeaderSize, uncompressedSize))
			{
				return;
			}

			bytes = owned.data();
			streamSize = owned.size();
		}

		valid = true;
		return;
	}

	// No header: libvgm only opens such a file when `CheckRawGYMFile` accepts its command stream,
	// and `PlayerCanLoadFile` never shows it more than the first `0x200` bytes (see
	// `kRawHeuristicWindow`); check the same window so a raw file libvgm plays is parsed too.
	if (! checkRawStream (raw, (std::min) (imageSize, kRawHeuristicWindow)))
	{
		fail ("not a GYM stream");
		return;
	}

	bytes = raw;
	streamSize = imageSize;
	valid = true;
}

bool GymCommandReader::fail (const char* reason)
{
	valid = false;
	failure = reason;
	return false;
}

bool GymCommandReader::inflatePayload (const uint8_t* compressed, std::size_t compressedSize,
									   uint32_t uncompressedSize)
{
	if (uncompressedSize > kMaxPayloadBytes)
	{
		return fail ("GYM payload is too large");
	}

	if (compressedSize > (std::size_t) (std::numeric_limits<uInt>::max ()))
	{
		return fail ("GYM payload is too large");
	}

	// One byte of slack so a stream that wants to produce more than `uncomprSize` fills the extra
	// byte and is rejected as a mismatch instead of looking complete when the output was clipped.
	owned.assign ((std::size_t) uncompressedSize + 1, 0);

	z_stream stream {};
	stream.next_in = const_cast<Bytef*> (compressed);
	stream.avail_in = (uInt) compressedSize;
	stream.next_out = owned.data();
	stream.avail_out = (uInt) owned.size();

	int ret = inflateInit2 (&stream, 15 + 32);		// auto-detect zlib or gzip wrapper, like libvgm
	if (ret != Z_OK)
	{
		owned.clear();
		return fail ("GYM data decompression failed");
	}

	do
	{
		ret = inflate (&stream, Z_NO_FLUSH);
	} while (ret == Z_OK && stream.avail_out > 0);

	const std::size_t produced = owned.size() - (std::size_t) stream.avail_out;
	inflateEnd (&stream);

	if (ret != Z_STREAM_END || produced != (std::size_t) uncompressedSize)
	{
		owned.clear();
		return fail ("GYM data decompression failed");
	}

	owned.resize ((std::size_t) uncompressedSize);
	return true;
}

bool GymCommandReader::checkRawStream (const uint8_t* data, std::size_t dataLen) const
{
	// Transcribed from GYMPlayer::CheckRawGYMFile (gymplayer.cpp:106-177), including its
	// "truncated argument breaks the switch" behaviour: every index is still bounded by the loop.
	std::size_t pos = 0;
	while (pos < dataLen && data[pos] == 0x00)
	{
		++pos;
	}

	if (pos >= dataLen)
	{
		return false;		// only 00s - not a command stream
	}

	bool expectPsgData = false;

	while (pos < dataLen)
	{
		const uint8_t cmd = data[pos++];

		switch (cmd)
		{
		case 0x00:		// wait 1 frame
			expectPsgData = false;
			break;

		case 0x01:		// YM2612 port 0
		case 0x02:		// YM2612 port 1
			if (pos + 2 > dataLen)
			{
				break;
			}

			{
				const uint8_t reg = data[pos];

				// Valid YM2612 registers are port 0: 0x21..0xB7, port 1: 0x30..0xB7
				// (CheckRawGYMFile:137-145).
				if (reg >= 0xB8)
				{
					return false;
				}
				if (cmd == 0x01 && reg < 0x21)
				{
					return false;
				}
				if (cmd == 0x02 && reg < 0x30)
				{
					return false;
				}

				pos += 2;
			}
			break;

		case 0x03:		// SEGA PSG
			if (pos + 1 > dataLen)
			{
				break;
			}

			{
				const uint8_t byte = data[pos];

				if ((byte & 0x80) != 0)
				{
					// Bit 7 set = command byte. A frequency latch (bit 4 clear, below 0xE0) is
					// usually followed by a data byte 0x00..0x3F; volume/noise commands are not.
					expectPsgData = ((byte & 0x10) == 0 && byte < 0xE0);
				}
				else if (expectPsgData && byte < 0x40)
				{
					expectPsgData = false;
				}
				else
				{
					return false;
				}

				pos += 1;
			}
			break;

		default:
			return false;
		}
	}

	return true;
}

bool GymCommandReader::next (GymCommand& command)
{
	if (! valid || ended)
	{
		return false;
	}

	for (;;)
	{
		if (position >= streamSize)
		{
			ended = true;
			return false;
		}

		const uint8_t raw = bytes[position++];

		switch (raw)
		{
		case 0x00:
			command = GymCommand {};
			command.kind = GymCommand::Kind::wait;
			command.frame = frames;
			++frames;
			return true;

		case 0x01:
		case 0x02:
			if (streamSize - position < 2)
			{
				return fail ("truncated GYM command");
			}

			command = GymCommand {};
			command.kind = GymCommand::Kind::ymWrite;
			command.port = (uint8_t) (raw - 0x01);
			command.reg = bytes[position];
			command.data = bytes[position + 1];
			command.frame = frames;
			position += 2;
			return true;

		case 0x03:
			if (streamSize - position < 1)
			{
				return fail ("truncated GYM command");
			}

			command = GymCommand {};
			command.kind = GymCommand::Kind::psgWrite;
			command.data = bytes[position];
			command.frame = frames;
			++position;
			return true;

		default:
			command = GymCommand {};
			command.kind = GymCommand::Kind::ignored;
			command.data = raw;
			command.frame = frames;
			return true;
		}
	}
}

} // namespace toybox::formats::gym
