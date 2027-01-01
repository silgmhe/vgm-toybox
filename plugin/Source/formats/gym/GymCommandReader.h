#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace toybox::formats::gym
{

/** One command from a GYM command stream, at its absolute 60 Hz frame.

	`frame` is the number of `0x00` wait commands before this command, which is how the format
	counts time: one frame is 1/60 s (`GYMPlayer::_tickFreq`, gymplayer.cpp:36). The converter to
	sample ticks (735 per frame at 44100 Hz) is `GymSongLoader`'s job.

	Unknown command bytes are reported as `ignored` rather than skipped: libvgm logs a warning and
	consumes exactly one byte for them (gymplayer.cpp:1092-1094), and a real corpus file carries
	two (`Stage Clear.gym`). Keeping them as commands also lets the loader's frequency-latch
	lookahead see the raw next command exactly as `GYMPlayer::DoCommand` does. */
struct GymCommand
{
	enum class Kind
	{
		wait,		// 0x00: one frame passes
		ymWrite,	// 0x01 (port 0) / 0x02 (port 1): reg + data
		psgWrite,	// 0x03: one SN76489 byte in data
		ignored		// an unknown command byte: libvgm consumes it and does nothing
	};

	Kind kind = Kind::wait;
	uint8_t port = 0;		// ymWrite: 0 (0x01) or 1 (0x02)
	uint8_t reg = 0;		// ymWrite
	uint8_t data = 0;		// ymWrite value; psgWrite byte
	uint32_t frame = 0;		// absolute frame index (number of waits before this command)
};

/** Walks one GYM image (GYMX with optional zlib stream, or a raw command stream).

	This is the format layer, like `S98CommandReader` and `DroCommandReader`: it copies the parsing
	rules from `libs/libvgm/player/gymplayer.cpp` instead of the prose spec, because libvgm's
	`GYMPlayer` is the reference the analysis has to agree with:

	- only two containers are accepted: a `"GYMX"` header (0x1AC bytes, gymplayer.cpp:187-202) or a
	  raw command stream whose first 0x200 bytes pass `CheckRawGYMFile` (`PlayerCanLoadFile` reads
	  only that window before calling the heuristic, gymplayer.cpp:90-96, :106-177); a `"GYM\\0"`
	  magic header is not a container libvgm opens either;
	- GYMX may carry a zlib stream when `uncomprSize` (le32 at 0x1A8) is non-zero
	  (gymplayer.cpp:211-216, :224-256); the header comment calling the value "1 = zlib compressed"
	  is wrong, the code treats it as the decompressed payload size;
	- commands are one frame wait (`0x00`), two YM2612 port writes (`0x01`/`0x02` + reg + data), one
	  SN76489 byte (`0x03` + byte), or an unknown byte libvgm ignores (gymplayer.cpp:974-1098);
	- loopFrame and the text tags are deliberately not parsed here: the loop belongs to libvgm's
	  player and the tags reach `SongInfo` through libvgm's `GetTags()`, so the loader must not
	  keep a second copy.

	Where libvgm reads past a truncated image (`DoCommand` has no bounds checks, :995-996 and
	:1081-1082) or continues with partial zlib output (:243-255), this reader rejects the image:
	`isValid()` turns false and `error()` names the reason. Valid files are parsed identically. */
class GymCommandReader
{
public:
	explicit GymCommandReader (const void* data, std::size_t imageSize);

	/** False for a non-GYM image, a short GYMX header, a failed inflate or a truncated command. */
	bool isValid (void) const { return valid; }
	const std::string& error (void) const { return failure; }

	/** Number of `0x00` waits read so far; after the stream is drained this is libvgm's
		`GetTotalTicks()` (frames). */
	uint32_t waitFrames (void) const { return frames; }

	/** Next command. False at the end of the stream, clean or damaged (check isValid()). */
	bool next (GymCommand& command);

private:
	bool fail (const char* reason);
	bool inflatePayload (const uint8_t* compressed, std::size_t compressedSize,
						 uint32_t uncompressedSize);
	bool checkRawStream (const uint8_t* stream, std::size_t streamLen) const;

	const uint8_t* bytes = nullptr;
	std::size_t streamSize = 0;
	std::size_t position = 0;
	std::vector<uint8_t> owned;		// decompressed payload, when GYMX was compressed
	bool valid = false;
	bool ended = false;
	std::string failure;
	uint32_t frames = 0;
};

} // namespace toybox::formats::gym
