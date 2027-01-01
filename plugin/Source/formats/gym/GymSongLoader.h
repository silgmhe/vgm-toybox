#pragma once

#include <cstddef>
#include <string>

#include "midi/SongIr.h"

namespace toybox::formats::gym
{

/** Reads a GYM image into the format-neutral SongIr.

	Only the two devices GYMPlayer always creates are emitted: YM2612 (slot 0) and SN76489
	(slot 1), with `clockHz = 0` left for the runtime's `PLR_DEV_INFO` (gymplayer.cpp:682-714).
	GYM has no data blocks, no sample RAM and no `0xE0` seeks, so `roms`, `ramCopies` and
	`dacSeeks` stay empty.

	**Time base is 44100 Hz, not GYM's native 60 Hz.** One frame is 1/60 s and 44100 / 60 = 735
	ticks exactly, so every VGM-era downstream contract holds unchanged: the DAC row's sliding
	rate window (`OpnDecoder::kDacRateGap`), `dac::Sampler`'s 512-sample pause, the note poll step
	and the gate lengths are all specified in 44.1 kHz ticks (design D1). Every non-PCM write lands
	on its frame boundary `frame * 735`; the frame's `0x2A` bytes are spread over those 735 ticks
	the way `GYMPlayer::Render` streams them (gymplayer.cpp:912-936).

	Two GYMPlayer quirks are mirrored so analysis agrees with playback:

	- `0xA0-0xAF` frequency writes get the latch-completing companion writes of
	  `GYMPlayer::DoCommand` (gymplayer.cpp:1023-1071), including the one-command lookahead;
	- a `0x2A` byte is marked `fromStream = true` only when the frame's last port-0 `0x2B` write
	  has bit 7 set: `ParseFile` applies every register write of the frame before `Render` streams
	  its PCM, and YM2612 cores gate DAC output on that bit (fmopn.c:4697-4699). Bytes written while
	  the DAC is off stay ordinary writes for the decoder, but contribute no sample to the bank.

	`totalTicks` is the number of `0x00` waits times 735, the same duration libvgm reports. A
	trailing frame after the last wait (absent from real corpus files) keeps its non-PCM writes at
	`totalTicks` and its PCM bytes as non-stream writes at `totalTicks`: libvgm sets its END flag in
	that ParseFile and renders at most one sample before breaking (gymplayer.cpp:952-956,
	:1139-1140), so a trailing frame never streams a whole frame of PCM and yields no sample. Loop
	points and GYMX tags stay with libvgm's player and `SongInfo`; this loader does not duplicate
	them. */
class GymSongLoader final : public midi::ISongLoader
{
public:
	bool load (const void* data, std::size_t size, midi::SongIr& out, std::string& error) override;
};

} // namespace toybox::formats::gym
