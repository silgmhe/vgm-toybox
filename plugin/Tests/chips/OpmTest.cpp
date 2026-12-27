// OPM (YM2151): pitch table, key-on mask and the patch register stride.

#include <cstdint>

#include "ChipDecoderTestSupport.h"

#include "chips/OpmDecoder.h"

namespace
{
	using namespace toybox::chip_test;

	/** OPM pitch is KC, not an f-number: block 4 with note code 10 is A4 at the reference
		clock, and a zero operator mask in 0x08 is the key-off. */
	void testOpmPitchAndKey (void)
	{
		Stream stream;
		stream.at (0, 0x28, 0x4A);			// block 4, note code 10
		stream.at (0, 0x08, 0x78);			// all four operators of channel 0
		stream.at (22050, 0x08, 0x00);		// key off

		toybox::chips::OpmDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100, 44100.0);

		check (notes.size() == 1, "one OPM key-on in, one note out");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "KC 0x4A decodes to A4 at the reference clock");
		check (notes[0].logicalChannel == 0, "OPM channel 0 is its own track");
		check (distance (notes[0].endSample, 22050) <= 64, "a zero operator mask ends the note");
	}

	/** The KC pitch is laid out for 3.579545 MHz; a chip running at twice that plays an octave
		higher for the same register value. */
	void testOpmClockScaling (void)
	{
		Stream stream;
		stream.at (0, 0x28, 0x4A);
		stream.at (0, 0x08, 0x78);

		toybox::chips::OpmDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 7159090, 44100.0 });
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 22050, 44100.0);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 81,
			   "a doubled OPM clock lifts the same KC by an octave");
	}

	/** **The OPM's patch is six banks of four operators at the chip's own addresses.**

		The check that matters is the stride: `0x40 + bank*0x20 + op*8 + ch`. The OPN's is
		`0x40 + op*4 + ch`, and an encoder that reused it would put channel 4's patch over channel 0's -
		silently, because both are legal addresses.

		Written after the OPM's first working render, whose `peak` was verified by hand and by nothing
		else. If the stride breaks, this fails before a waveform has to be listened to.
	*/
	void testOpmPatchUsesTheChipsOwnStride (void)
	{
		using namespace toybox::chips;

		OpmDecoder decoder;
		decoder.reset (ChipConfig { 3579545u, 44100.0, 0u });

		// Two recognisable writes: op 0's DT1/MUL and op 3's total level, channel 0.
		RegisterWrite mul;
		mul.reg = 0x40;		// 0x40 + op0*8 + ch0
		mul.value = 0x05;
		decoder.write (mul);

		RegisterWrite level;
		level.reg = (uint8_t) (0x60 + 3 * 8 + 0);	// op3, ch0 -> 0x78
		level.value = 0x20;
		decoder.write (level);

		VoicePatch patch;
		check (decoder.capturePatch (0, patch), "the OPM can serialise its voice");
		check (patch.model == ChipModel::ym2151, "and it names its model");
		check (patch.regs.size () == 25, "25 pairs: six banks of four operators, plus control");

		bool foundMul = false;
		bool foundLevel = false;

		for (const auto& reg : patch.regs)
		{
			if (reg.first == 0x40)
			{
				foundMul = reg.second == 0x05;
			}

			if (reg.first == 0x78)
			{
				foundLevel = reg.second == 0x20;
			}
		}

		check (foundMul, "op 0's DT1/MUL is at 0x40 and holds what was written");

		// **The stride.** 0x78 is `0x60 + 3*8 + 0`; with the OPN's stride of four it would be 0x6C,
		// and an encoder using that would write channel 4's patch over channel 0's.
		check (foundLevel, "op 3's total level is at 0x78 - the stride is eight, not four");
	}
}

void runOpmTests (void)
{
	testOpmPatchUsesTheChipsOwnStride ();
	testOpmPitchAndKey ();
	testOpmClockScaling ();
}
