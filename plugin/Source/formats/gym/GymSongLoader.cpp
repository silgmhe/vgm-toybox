#include "GymSongLoader.h"

#include <cstdint>
#include <utility>
#include <vector>

#include "GymCommandReader.h"

namespace toybox::formats::gym
{
namespace
{
	using midi::ChipKind;

	/** GYM frames are 1/60 s (`GYMPlayer::_tickFreq`, gymplayer.cpp:36) and the analysis grid is
		the VGM sample rate: 44100 / 60 = 735 exactly, so a frame keeps its exact timestamp with no
		rounding (design D1). */
	constexpr double kTickRate = 44100.0;
	constexpr uint32_t kSamplesPerFrame = 735;

	constexpr uint32_t kYmSlot = 0;
	constexpr uint32_t kPsgSlot = 1;

	/** One frame's writes before they are expanded into SongIr entries. */
	struct FrameBuffer
	{
		struct ChipWrite
		{
			uint32_t deviceId = 0;
			uint8_t port = 0;
			uint8_t reg = 0;
			uint8_t value = 0;
		};

		bool active = false;
		uint32_t frame = 0;
		std::vector<ChipWrite> chipWrites;	// non-PCM writes, in GYMPlayer's write order
		std::vector<uint8_t> pcmBytes;		// port 0 register 0x2A bytes, in file order
	};
}

bool GymSongLoader::load (const void* data, std::size_t size, midi::SongIr& out, std::string& error)
{
	out = midi::SongIr {};

	GymCommandReader reader (data, size);
	if (! reader.isValid())
	{
		error = reader.error();
		return false;
	}

	midi::SongIr parsed;
	parsed.tickRate = kTickRate;
	parsed.chips.push_back (midi::ChipSlot { ChipKind::ym2612, 0, 0, 0 });
	parsed.chips.push_back (midi::ChipSlot { ChipKind::sn76489, 0, 0, 0 });

	uint32_t nextOrder = 0;
	bool dacEnabled = false;
	FrameBuffer pending;

	// GYMPlayer's frequency-latch state (gymplayer.cpp:1023-1071), kept per port in `freqRegs` and
	// shared between channels of one latch group in `latchState` exactly as the player keeps it.
	uint8_t freqRegs[0x20] = {};
	uint8_t latchState[2] = {};

	const auto emit = [&parsed, &nextOrder] (uint32_t deviceId, uint8_t port, uint8_t reg,
											 uint8_t value, uint32_t sampleTime, bool fromStream)
	{
		chips::RegisterWrite write;
		write.deviceId = deviceId;
		write.port = port;
		write.reg = reg;
		write.value = value;
		write.sampleTime = sampleTime;
		write.streamOrder = nextOrder++;
		write.fromStream = fromStream;
		parsed.writes.push_back (write);
	};

	const auto flushFrame = [&pending, &dacEnabled, &emit] (bool trailing)
	{
		if (! pending.active)
		{
			return;
		}

		const uint32_t base = pending.frame * kSamplesPerFrame;

		// 1. The frame's non-PCM writes at its boundary, in the player's write order. The chip sees
		//    all of them before Render streams the PCM, so the last 0x2B of the frame decides
		//    whether this frame's bytes are audible (GYMPlayer::ParseFile, gymplayer.cpp:962-972).
		for (const auto& chipWrite : pending.chipWrites)
		{
			if (chipWrite.deviceId == kYmSlot && chipWrite.port == 0 && chipWrite.reg == 0x2B)
			{
				dacEnabled = (chipWrite.value & 0x80) != 0;
			}

			emit (chipWrite.deviceId, chipWrite.port, chipWrite.reg, chipWrite.value, base, false);
		}

		const std::size_t count = pending.pcmBytes.size();
		if (count == 0)
		{
			return;
		}

		if (trailing)
		{
			// Commands after the last wait sit at frame == totalTicks; libvgm ends the song in the
			// same ParseFile before rendering that frame, so these bytes are not part of any
			// streamed sample. Keep them as ordinary writes so the decoder timeline stays complete.
			for (const uint8_t byte : pending.pcmBytes)
			{
				emit (kYmSlot, 0, 0x2A, byte, base, false);
			}
			return;
		}

		// 2. The frame's 0x2A bytes, spread over its 735 samples the way GYMPlayer::Render does:
		//    pcmIdx = off * N / pcmSmplLen and a write whenever it changes (gymplayer.cpp:912-936).
		std::size_t lastIndex = (std::size_t) -1;
		for (uint32_t offset = 0; offset < kSamplesPerFrame; ++offset)
		{
			const std::size_t index
				= (std::size_t) (((uint64_t) offset * (uint64_t) count) / kSamplesPerFrame);
			if (index == lastIndex)
			{
				continue;
			}

			lastIndex = index;

			// For count > 735 the formula skips some byte indices; GYMPlayer never sends them
			// either, so they are left out rather than shifted to another timestamp.
			if (index >= count)
			{
				continue;
			}

			emit (kYmSlot, 0, 0x2A, pending.pcmBytes[index], base + offset, dacEnabled);
		}
	};

	const auto adoptFrame = [&pending, &flushFrame] (uint32_t frame)
	{
		if (pending.active && pending.frame == frame)
		{
			return;
		}

		if (pending.active)
		{
			flushFrame (false);
			pending = FrameBuffer {};
		}

		pending.active = true;
		pending.frame = frame;
	};

	const auto appendYmWrite = [&pending, &freqRegs, &latchState] (const GymCommand& command,
																	bool haveFollowing,
																	const GymCommand& following)
	{
		const uint8_t port = command.port;
		const uint8_t reg = command.reg;
		const uint8_t data = command.data;

		if (port == 0 && reg == 0x2A)
		{
			pending.pcmBytes.push_back (data);
			return;
		}

		const auto push = [&pending] (uint8_t writePort, uint8_t writeReg, uint8_t writeValue)
		{
			pending.chipWrites.push_back (FrameBuffer::ChipWrite {
				kYmSlot, writePort, writeReg, writeValue });
		};

		// Only 0xA0-0xAF takes part in GYMPlayer's frequency-latch completion.
		if ((reg & 0xF0) != 0xA0)
		{
			push (port, reg, data);
			return;
		}

		const uint8_t cacheReg = (uint8_t) (((port & 1) << 4) | (reg & 0x0F));
		freqRegs[cacheReg] = data;

		const bool isHigh = (reg & 0x04) != 0;
		const uint8_t latchId = (uint8_t) ((reg & 0x08) >> 3);

		if (isHigh)
		{
			// GYMPlayer checks the raw next command bytes and skips the companion only when the
			// very next command is the matching low write (gymplayer.cpp:1039-1044).
			bool needPatch = true;
			if (haveFollowing && following.kind == GymCommand::Kind::ymWrite
				&& following.port == port && following.reg == (uint8_t) (reg ^ 0x04))
			{
				needPatch = false;
			}

			push (port, reg, data);
			latchState[latchId] = data;

			if (needPatch)
			{
				push (port, (uint8_t) (reg ^ 0x04), freqRegs[cacheReg ^ 0x04]);
			}
			return;
		}

		const uint8_t partner = freqRegs[cacheReg ^ 0x04];
		if (latchState[latchId] != partner)
		{
			push (port, (uint8_t) (reg ^ 0x04), partner);
			latchState[latchId] = partner;
		}

		push (port, reg, data);
	};

	GymCommand current;
	bool haveCurrent = reader.next (current);

	while (haveCurrent)
	{
		// The frequency completion needs the next raw command even while processing this one. A
		// lookahead is read only for YM writes; every other kind leaves it unread.
		GymCommand following;
		bool haveFollowing = false;
		if (current.kind == GymCommand::Kind::ymWrite)
		{
			haveFollowing = reader.next (following);
		}

		if (current.kind == GymCommand::Kind::ymWrite || current.kind == GymCommand::Kind::psgWrite)
		{
			adoptFrame (current.frame);

			if (current.kind == GymCommand::Kind::ymWrite)
			{
				appendYmWrite (current, haveFollowing, following);
			}
			else
			{
				// SN76489 writes are one self-contained byte; the decoder reads `reg`, so mirror
				// the VGM 0x50 representation: reg = value = the byte.
				pending.chipWrites.push_back (FrameBuffer::ChipWrite {
					kPsgSlot, 0, current.data, current.data });
			}
		}

		if (haveFollowing)
		{
			current = following;
			haveCurrent = true;
		}
		else
		{
			haveCurrent = reader.next (current);
		}
	}

	if (! reader.isValid())
	{
		error = reader.error();
		out = midi::SongIr {};
		return false;
	}

	const uint32_t totalFrames = reader.waitFrames();
	if (pending.active)
	{
		flushFrame (pending.frame == totalFrames);
	}

	parsed.totalTicks = totalFrames * kSamplesPerFrame;
	out = std::move (parsed);
	return true;
}

} // namespace toybox::formats::gym
