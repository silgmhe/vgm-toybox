#pragma once

#include <memory>

#include "IChipDecoder.h"

namespace toybox::chips
{

/** **The YMF278B's wavetable half: twenty-four sampled voices, ports 2-5.**

	The OPL4 is two chips in one package. This decoder is the half that owns the 24 PCM voices; the
	FM half is a linked YMF262 and is not decoded here (see `ChipPlans`). libvgm reports that split
	the same way: the YMF278B device declares 24 channels and links a YMF262 behind it
	(`ymf278b.c:168-183`).

	Each voice is ten registers (`ymf278b.c`, `ymf278b_C_w`): the wave number, the two f-number
	bytes with block, total level, pan and the key-on bit, then five envelope bytes. The VGM command
	`0xD0` carries the register file port in its first operand - 0 and 1 are the FM half's two
	banks, 2 is this one.

	**The registers give a playback step, not a pitch.** `calcStep` turns FN/OCT into a fixed-point
	advance through the sample; what is heard is the sample's own cycle divided into that rate. The
	decoder therefore measures the cycle from the ROM (`estimateCycleLength`, shared with the C352)
	and reports `rate / cycle`, never the raw rate - the C352's rate-as-pitch mistake put a whole
	song at C9 and is the reason Pitch.h has that helper.

	Register writes outside this half (`port != 2`) are ignored; the OPL3 decoder never sees them,
	which is what keeps a wavetable register from being read as an OPL3 operator.
*/
class Ymf278bDecoder final : public IChipDecoder
{
public:
	Ymf278bDecoder();
	~Ymf278bDecoder() override;

	/** **Two memories: the 0x84 ROM and the 0x87 RAM.** MoonSound has a 2 MB YRW801 ROM at 0 and
		a 640 KB sample RAM behind it; a song may upload either or both. The ROM is 4 MB addressable
		on the chip, the RAM is a separate device that starts where the ROM ends. */
	static constexpr ChipRequirements kRequirements {
		28636350u, true, 0x84, 1u << 22, false, false,
		0x87, 640u * 1024u
	};

	void reset (const ChipConfig& config) override;
	void write (const RegisterWrite& write) override;
	void advance (uint32_t sampleTime) override;

	int channelCount() const override { return 24; }
	ChannelState channelState (int channel) const override;
	const NoteTable& noteTable (int channel) const override;
	ChannelKind channelKind (int channel) const override;

	/** A sample with no measurable period is a one-shot: the row takes the C4 drum trigger. */
	bool isDrum (int channel) const override;

	void attachMemory (const ChipMemory& memory) override;
	void attachSecondaryMemory (const ChipMemory& memory) override;

private:
	struct Impl;
	std::unique_ptr<Impl> impl;
};

} // namespace toybox::chips
