// OPN family (YM2612 / YM2203 / YM2608 / YM2610): FM, ADPCM-A/B and Delta-T.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "chips/OpnAdpcmB.h"
#include "chips/OpnDecoder.h"

namespace
{
	using namespace toybox::chip_test;

	// --- YM2612 -------------------------------------------------------------------------------

	constexpr uint32_t kYmClock = 7670453;		// the Mega Drive's master clock

	/** Channel 1 at A4: fnum 0x21D, block 4 on a 7.67 MHz chip is 439.7 Hz. */
	void startFmNote (Stream& stream, uint32_t time, uint8_t algorithm,
					  uint8_t op1Level, uint8_t op4Level)
	{
		// In 0x40-0x4F the low two bits pick the channel and bits 2-3 the operator, so
		// channel 0's operators sit at 0x40 (op 1) and 0x4C (op 4); 0x43 is channel 3's
		// special-mode slot and the chip ignores it - writing operator 4 there left the
		// carrier at the silent default and the note vanished.
		stream.at (time, 0x40, op1Level);		// channel 0, operator 1 total level
		stream.at (time, 0x4C, op4Level);		// channel 0, operator 4 total level
		stream.at (time, 0xA0, 0x1D);
		stream.at (time, 0xA4, 0x22);			// block 4, fnum high 2
		stream.at (time, 0xB0, algorithm);
		stream.at (time, 0x28, 0xF0);			// key on channel 1, all four operators
	}

	void testFmNote (void)
	{
		Stream stream;
		startFmNote (stream, 0, 0x00, 0x7F, 0x00);
		stream.at (44100, 0x28, 0x00);			// key off channel 1

		const auto notes = runChip<toybox::chips::OpnDecoder> (stream, 88200, kYmClock);

		check (notes.size() == 1, "one FM key-on is one note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "fnum 0x21D at block 4 decodes to A4");
		check (notes[0].startSample == 0, "the note starts with the key-on");
		check (distance (notes[0].endSample, 44100) <= 64, "key off ends the note");
		check (notes[0].logicalChannel == 0, "the first FM channel is channel 0");
		check (notes[0].velocity == 127, "a carrier at total level 0 is full velocity");
	}

	void testFmSilentCarrier (void)
	{
		Stream stream;
		startFmNote (stream, 0, 0x00, 0x00, 0x7F);	// the only carrier is silenced

		const auto notes = runChip<toybox::chips::OpnDecoder> (stream, 44100, kYmClock);

		check (notes.empty(), "a patch whose carrier is at maximum attenuation is not a note");
	}

	void testFmAlgorithmDecidesTheCarrier (void)
	{
		// Same total levels in both streams: operator 1 audible, operator 4 silenced. Algorithm 0
		// routes only operator 4 to the output, algorithm 7 sums all four.
		Stream silent;
		startFmNote (silent, 0, 0x00, 0x00, 0x7F);
		Stream audible;
		startFmNote (audible, 0, 0x07, 0x00, 0x7F);

		check (runChip<toybox::chips::OpnDecoder> (silent, 44100, kYmClock).empty(),
			   "algorithm 0 ignores the silent operator 4");
		check (runChip<toybox::chips::OpnDecoder> (audible, 44100, kYmClock).size() == 1,
			   "algorithm 7 outputs operator 1");
	}

	void testFmBlockIsAnOctave (void)
	{
		Stream stream;
		startFmNote (stream, 0, 0x00, 0x7F, 0x00);
		stream.at (22050, 0xA4, 0x2A);			// block 5, same f-number

		const auto notes = runChip<toybox::chips::OpnDecoder> (stream, 44100, kYmClock);

		check (notes.size() == 2, "a block change starts a second note");
		if (notes.size() == 2)
		{
			check (absoluteNote (notes[1]) == 81, "one block up is one octave up");
		}
	}

	/** Vibrato and slides rewrite the f-number without re-keying: the note stays, its pitch moves. */
	void testFmPitchBendFollowsTheFnumber (void)
	{
		Stream stream;
		startFmNote (stream, 0, 0x00, 0x7F, 0x00);
		stream.at (22050, 0xA0, 0x20);			// fnum 0x21D -> 0x220, about 10 cents up
		stream.at (44100, 0x28, 0x00);

		toybox::chips::OpnDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { kYmClock, 44100.0 });
		const auto performance = toybox::chips::extractPerformance (decoder, stream.writes, 66150, 44100.0);

		check (performance.notes.size() == 1, "a small f-number change does not re-trigger the note");
		check (performance.bends.size() >= 2, "the pitch change arrives as a bend");
		if (! performance.bends.empty())
		{
			const int cents = performance.bends.back().cents;
			check (std::abs ((int) performance.bends.front().cents) <= 2,
				   "a note starts on its own pitch, not on the previous note's bend");
			check (cents >= 5 && cents <= 20, "the bend follows the f-number in cents");
		}
	}

	void testFmSecondPortIsASeparateChannel (void)
	{
		Stream stream;
		startFmNote (stream, 0, 0x00, 0x7F, 0x00);	// channel 1
		stream.at (0, 1, 0x4C, 0x00);				// channel 4, operator 4
		stream.at (0, 1, 0xA0, 0x1D);
		stream.at (0, 1, 0xA4, 0x22);
		stream.at (0, 1, 0xB0, 0x00);
		stream.at (0, 0x28, 0xF4);					// key on channel 4, port select bit

		const auto notes = runChip<toybox::chips::OpnDecoder> (stream, 22050, kYmClock);

		check (notes.size() == 2, "both ports sound at once");
		check (notes.size() == 2 && notes[0].logicalChannel == 0 && notes[1].logicalChannel == 3,
			   "port 1 channels are their own tracks");
	}

	void testFmDacTakesOverChannelSix (void)
	{
		Stream stream;
		stream.at (0, 1, 0x4E, 0x00);				// channel 6, operator 4 total level
		stream.at (0, 1, 0xA2, 0x1D);
		stream.at (0, 1, 0xA6, 0x22);
		stream.at (0, 1, 0xB2, 0x00);
		stream.at (0, 0x28, 0xF6);					// key on channel 6

		const auto withoutDac = runChip<toybox::chips::OpnDecoder> (stream, 22050, kYmClock);

		stream.at (0, 0x2B, 0x80);					// DAC enable
		const auto withDac = runChip<toybox::chips::OpnDecoder> (stream, 22050, kYmClock);

		check (withoutDac.size() == 1 && withoutDac[0].logicalChannel == 5,
			   "channel 6 is an FM channel while the DAC is off");
		check (withDac.empty(), "the DAC replaces channel 6 instead of adding notes");
	}

	/** **The DAC row draws a stream, not a sample it can point at.**

		The YM2612's sixth channel takes one byte at a time at `0x2A` and has no ROM, so unlike every
		other sampled chip here there is nothing to name: the row shows the recent past. The rate is
		the spacing of the writes, because that is how the driver expresses a sample's pitch, and a
		rate taken from the song's length would report the pauses as if they were part of the stream
		(`02 Green Hill Zone`: 447 541 bytes, a 3.2-tick mean, 13.8 kHz - not the 8.5 kHz the whole
		52.9 s would suggest).
	*/
	void testYm2612DacWindow (void)
	{
		using toybox::chips::OpnDecoder;
		using toybox::chips::RegisterWrite;

		OpnDecoder decoder (OpnDecoder::Variant::ym2612);
		decoder.reset (toybox::chips::ChipConfig { kYmClock, 44100.0 });

		const auto write = [&decoder] (uint32_t time, uint8_t reg, uint8_t value)
		{
			RegisterWrite w;
			w.sampleTime = time;
			w.port = 0;
			w.reg = reg;
			w.value = value;
			decoder.write (w);
		};

		write (0, 0x2B, 0x80);			// DAC on

		// 64 bytes, five ticks apart, from 0x80 upwards: the first level is zero, so a window that
		// dropped the 0x80 bytes would start at 1/128 instead.
		for (int i = 0; i < 64; ++i)
		{
			write ((uint32_t) i * 5, 0x2A, (uint8_t) (0x80 + i));
		}

		const auto state = decoder.channelState (6);

		check (state.present && state.wave != nullptr && state.wave->size () == 64,
			   "the DAC row draws the bytes the driver wrote, 0x80 included");
		check (state.wave != nullptr && (*state.wave)[0] == 0.0f
				   && std::abs ((*state.wave)[1] - 1.0f / 128.0f) < 1e-6f,
			   "and they are unsigned bytes around 0x80");
		check (state.sampleRate > 8800.0f && state.sampleRate < 8840.0f,
			   "the rate is the spacing of the writes - 44100 / 5 here");

		// A window, not a log: a longer stream keeps the most recent 4096 bytes.
		for (int i = 0; i < 5000; ++i)
		{
			write (320 + (uint32_t) i * 5, 0x2A, (uint8_t) i);
		}

		const auto later = decoder.channelState (6);
		check (later.wave != nullptr && later.wave->size () == 4096,
			   "and it holds the most recent half second, not the whole song");
	}

	/** A three-channel OPN (YM2203) has no second port: register 0x28 with the port-select bit
		set addresses channel 3 of a six-channel OPN, which this chip does not have, while the
		low two bits still select one of its three. */
	void testOpnThreeChannels (void)
	{
		Stream stream;
		stream.at (0, 0x42, 0x00);					// channel 3 (index 2), operator 1
		stream.at (0, 0x4E, 0x00);					// channel 3 (index 2), operator 4
		stream.at (0, 0xA2, 0x1D);
		stream.at (0, 0xA6, 0x22);
		stream.at (0, 0xB2, 0x00);
		stream.at (0, 0x28, 0xF6);					// local channel 2, port bit set

		toybox::chips::OpnDecoder decoder (toybox::chips::OpnDecoder::Variant::ym2203);
		decoder.reset (toybox::chips::ChipConfig { kYmClock, 44100.0 });
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 22050, 44100.0);

		check (notes.size() == 1 && notes[0].logicalChannel == 2,
			   "a YM2203 key-on stays inside its three channels");
		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "the YM2203 shares the OPN f-number relation");
	}

	/** **Each variant's flat channel list, checked against the families it declares.**

		The families used to be separated by arithmetic - `fmCount + 6` for the ADPCM-A block and the
		same expression for the Delta-T row - which is only right while every variant with samples has
		exactly six FM voices. A three-voice OPN would have pointed the Delta-T row at a channel that
		does not exist and indexed `adpcmARegs[6]` past the array. These assertions state the table once
		from the outside: the count per variant, and one sentinel per family.
	*/
	void testOpnChannelFamilies (void)
	{
		using toybox::chips::OpnDecoder;

		const float drumRate = (float) (kYmClock / 432.0);

		{
			OpnDecoder ym2612 (OpnDecoder::Variant::ym2612);
			ym2612.reset (toybox::chips::ChipConfig { kYmClock, 44100.0 });

			check (ym2612.channelCount() == 7, "the YM2612 lists six FM voices and its DAC");
			check (ym2612.channelState (6).present && ! ym2612.channelState (6).fmKnown,
				   "the seventh row is the DAC, not an FM voice");
		}

		{
			OpnDecoder ym2610 (OpnDecoder::Variant::ym2610);
			ym2610.reset (toybox::chips::ChipConfig { kYmClock, 44100.0 });

			check (ym2610.channelCount() == 13,
				   "an OPNB lists six FM, six ADPCM-A and the Delta-T row");
			check (! ym2610.channelState (6).fmKnown, "channel six is not an FM voice on an OPNB");
			check (std::abs (ym2610.channelState (6).sampleRate - drumRate) < 1.0f,
				   "the first ADPCM-A row carries the drum rate");
			check (std::abs (ym2610.channelState (11).sampleRate - drumRate) < 1.0f,
				   "the sixth ADPCM-A row is still ADPCM-A");
			check (ym2610.channelState (12).sampleRate == 0.0f,
				   "the Delta-T row is not an ADPCM-A row");
		}

		{
			OpnDecoder ym2203 (OpnDecoder::Variant::ym2203);
			ym2203.reset (toybox::chips::ChipConfig { kYmClock, 44100.0 });

			check (ym2203.channelCount() == 3, "a three-voice OPN lists three rows");
			check (! ym2203.channelState (3).present, "and no sample row past them");
		}
	}

	/** **Delta-T gets a shape once its ROM arrives, and only then.**

		The image reaches the decoder through `attachSecondaryMemory` (VGM `0x83` on the OPNB, `0x81` on
		the OPNA) - before this the row was a note with nothing to draw, because only the ADPCM-A bank
		was ever handed over. The assertions below are the two halves of that: a decoded wave with the
		Delta-T clamp, and an empty row when no ROM was given.
	*/
	void testOpnAdpcmBShape (void)
	{
		using toybox::chips::ChipMemory;
		using toybox::chips::OpnDecoder;
		using toybox::chips::RegisterWrite;

		// A page of nibbles that alternate sign, so the accumulator moves and the shape is not flat.
		std::vector<uint8_t> rom (0x1000, 0x8Fu);

		const auto playOnce = [] (OpnDecoder& decoder)
		{
			std::vector<RegisterWrite> writes;
			const auto at = [&writes] (uint32_t time, uint8_t reg, uint8_t value)
			{
				RegisterWrite write;
				write.sampleTime = time;
				write.port = 0;			// Delta-T lives at 0x10..0x1F on the OPNB's first port
				write.reg = reg;
				write.value = value;
				writes.push_back (write);
			};

			at (0, 0x12, 0x00);			// start address 0
			at (0, 0x13, 0x00);
			at (0, 0x14, 0x01);			// end address 1 (page) - a little over 256 bytes
			at (0, 0x15, 0x00);
			at (0, 0x19, 0x00);			// DELTA-N 0x4000: the rate a real driver writes
			at (0, 0x1A, 0x40);
			at (0, 0x10, 0x80);			// start

			for (const auto& write : writes)
			{
				decoder.write (write);
			}
		};

		{
			OpnDecoder decoder (OpnDecoder::Variant::ym2610);
			decoder.reset (toybox::chips::ChipConfig { kYmClock, 44100.0 });

			ChipMemory attached;
			attached.bytes = &rom;
			attached.type = 0x83;		// the OPNB's Delta-T block
			decoder.attachSecondaryMemory (attached);

			playOnce (decoder);

			const auto state = decoder.channelState (12);
			check (state.present && state.wave != nullptr,
				   "the Delta-T row draws a shape once its ROM is attached");
			// start 0, end page 1: the chip reads (1 << 8) + 0xFF + 1 - 0 bytes, two values each.
			check (state.wave != nullptr && state.wave->size () == 1024,
				   "the shape is two values per byte of the range it names, last byte included");
			check (state.sampleRate > 0.0f, "and it states the rate DELTA-N asks for");

			// **The exporter decodes these bytes with the same function.** If it ever stops, the
			// file and the picture disagree at the first loud nibble, and only a listener with both
			// in front of him would notice; compare the whole shape instead.
			std::vector<float> decoded;
			toybox::chips::opn::deltaT::decode (rom.data (), 512, decoded);

			bool same = state.wave != nullptr && state.wave->size () == decoded.size ();

			for (std::size_t i = 0; same && i < decoded.size (); ++i)
			{
				same = std::abs ((*state.wave)[i] - decoded[i]) < 1e-6f;
			}

			check (same, "and the exporter's decoder produces the same levels as the panel");

			// **The shape is decoded once per range.** `channelState()` used to rebuild it on every
			// call, and the note extractor asks once per register write: on `07 Stage 2` that decoded
			// the same kilobytes ten thousand times and made loading take three and a half seconds.
			// Identity, not equality, is what says the cache is doing its job.
			check (decoder.channelState (12).wave == state.wave,
				   "and the same range is not decoded twice");
		}

		{
			OpnDecoder decoder (OpnDecoder::Variant::ym2610);
			decoder.reset (toybox::chips::ChipConfig { kYmClock, 44100.0 });

			playOnce (decoder);

			const auto state = decoder.channelState (12);
			check (state.present && state.wave == nullptr,
				   "without a ROM the row stays a note with nothing to draw");
		}
	}

	/** **A Delta-T ROM has to come from the Delta-T block.**

		The decoder cannot tell the blocks apart by their contents - both are nibble streams - so the type
		is the only thing that separates them, and a builder that guesses `0x82` for every variant measures
		an OPNB's pitch from the ADPCM-A bytes. These assertions state the table from outside: which block
		each variant uses, that the ADPCM-A image is not accepted as Delta-T on an OPNB, and that the OPNA
		- whose two families share one part - does fall back to it.
	*/
	void testOpnDeltaTBlockChoice (void)
	{
		using toybox::chips::ChipMemory;
		using toybox::chips::OpnDecoder;

		const auto opnb = OpnDecoder::sampleBlocksFor (OpnDecoder::Variant::ym2610);
		check (opnb.deltaT == 0x83 && opnb.deltaTFallback == 0,
			   "an OPNB takes Delta-T from 0x83 and has nothing to fall back to");

		const auto opna = OpnDecoder::sampleBlocksFor (OpnDecoder::Variant::ym2608);
		check (opna.deltaT == 0x81 && opna.deltaTFallback == 0x82,
			   "an OPNA takes 0x81, and the shared ADPCM-A block when that is all the song has");

		const auto ym2612 = OpnDecoder::sampleBlocksFor (OpnDecoder::Variant::ym2612);
		check (ym2612.deltaT == 0 && ym2612.deltaTFallback == 0,
			   "a YM2612 has no Delta-T block at all");

		std::vector<uint8_t> rom (0x1000, 0x8Fu);

		// **The two boards put Delta-T in different windows**: the OPNB at port 0 / 0x10..0x1F, the OPNA
		// at port 1 / 0x00..0x0F. A test that writes one layout to both would pass while proving
		// nothing, which is how the MIDI builder's fixed block type survived this long.
		const auto playedOnce = [] (OpnDecoder& decoder, int port, uint8_t base)
		{
			std::vector<toybox::chips::RegisterWrite> writes;
			const auto at = [&writes, port, base] (uint8_t offset, uint8_t value)
			{
				toybox::chips::RegisterWrite write;
				write.sampleTime = 0;
				write.port = port;
				write.reg = (uint8_t) (base + offset);
				write.value = value;
				writes.push_back (write);
			};

			at (0x02, 0x00);			// start address 0
			at (0x03, 0x00);
			at (0x04, 0x01);			// end address, one page
			at (0x05, 0x00);
			at (0x09, 0x00);			// DELTA-N 0x4000
			at (0x0A, 0x40);
			at (0x00, 0x80);			// start

			for (const auto& write : writes)
			{
				decoder.write (write);
			}
		};

		{
			OpnDecoder decoder (OpnDecoder::Variant::ym2610);
			decoder.reset (toybox::chips::ChipConfig { kYmClock, 44100.0 });

			ChipMemory adpcmA;
			adpcmA.bytes = &rom;
			adpcmA.type = 0x82;			// the ADPCM-A block, offered as Delta-T by the old builder
			decoder.attachMemory (adpcmA);

			playedOnce (decoder, 0, 0x10);

			check (decoder.channelState (12).wave == nullptr,
				   "an OPNB does not take the ADPCM-A block as its Delta-T ROM");

			// **What the MIDI setting has to work with.** Without a cycle there is no root, so the
			// "transpose by the sample's root" option has nothing to move the note by - which is what
			// the old fixed 0x82 image left it with on an OPNB.
			check (decoder.channelState (12).rootCents == 0,
				   "and no root comes with it, so the setting cannot correct the note");
		}

		{
			OpnDecoder decoder (OpnDecoder::Variant::ym2608);
			decoder.reset (toybox::chips::ChipConfig { kYmClock, 44100.0 });

			ChipMemory adpcmA;
			adpcmA.bytes = &rom;
			adpcmA.type = 0x82;
			decoder.attachMemory (adpcmA);

			playedOnce (decoder, 1, 0x00);

			check (decoder.channelState (12).wave != nullptr,
				   "but an OPNA reads the same part for both families");
		}
	}

	/** ADPCM-A and ADPCM-B are one-shots: the control bit starts them, the chip ends them. The
		decoder reports a pulse on the drum channel, not a held note. */
	void testOpnaAdpcmOneShots (void)
	{
		Stream stream;
		stream.at (0, 0, 0x10, 0x04);				// ADPCM-A channel 2 start (bit 2)
		stream.at (22050, 0, 0x10, 0x00);			// key off every ADPCM-A channel
		// DELTA-N first: it is ADPCM-B's pitch register, and a start with it at zero is silence
		stream.at (22050, 1, 0x09, 0x95);			// DELTA-N 8341, the scale a real driver uses
		stream.at (22050, 1, 0x0A, 0x20);
		stream.at (22050, 1, 0x0B, 0xFF);			// level
		stream.at (22050, 1, 0x00, 0x80);			// ADPCM-B start

		toybox::chips::OpnDecoder decoder (toybox::chips::OpnDecoder::Variant::ym2608);
		decoder.reset (toybox::chips::ChipConfig { 7987200, 44100.0 });
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100, 44100.0);

		std::size_t adpcmA = 0;
		std::size_t adpcmB = 0;
		for (const auto& note : notes)
		{
			if (note.logicalChannel == 8)
			{
				++adpcmA;
			}
			if (note.logicalChannel == 12)
			{
				++adpcmB;
			}
		}

		check (adpcmA == 1, "an ADPCM-A start bit is one note on channels 6..11");
		check (adpcmB == 1, "an ADPCM-B start bit is one note on channel 12");
	}

	/** A tonal DELTA-T sample for the ADPCM-B tests: eight nibbles of +1 then eight of -1, which
		the decoder integrates into a triangle whose period is exactly 16 nibbles. */
	std::vector<uint8_t> makeAdpcmBTone (std::size_t size, std::size_t offset)
	{
		const uint8_t cycle[8] = { 0x00, 0x00, 0x00, 0x00, 0x88, 0x88, 0x88, 0x88 };

		std::vector<uint8_t> rom (size, 0);
		for (std::size_t i = 0; i + offset < size; ++i)
		{
			rom[offset + i] = cycle[i % 8];
		}
		return rom;
	}

	/** ADPCM-B is the one sampled voice on the OPN with a pitch register: DELTA-N. Its ROM holds
		4-bit deltas, so the sample's cycle only exists after decoding - and then the note follows
		DELTA-N, which is the "ADPCM-B root" the design doc asks for. */
	void testOpnAdpcmBPitch (void)
	{
		Stream stream;
		stream.at (0, 0, 0x12, 0x10);			// start 0x10 << 8 = 0x1000 (256-byte pages)
		stream.at (0, 0, 0x13, 0x00);
		stream.at (0, 0, 0x14, 0x11);			// end 0x11 << 8 | 0xFF = 0x11FF
		stream.at (0, 0, 0x15, 0x00);
		stream.at (0, 0, 0x19, 0x95);			// DELTA-N 8341: (clock/144)/65536 x 8341
		stream.at (0, 0, 0x1A, 0x20);			// = 7,073 nibbles a second, so A4 over 16 nibbles
		stream.at (0, 0, 0x1B, 0xFF);			// level, full scale
		stream.at (0, 0, 0x10, 0x80);			// start, no repeat

		toybox::chips::OpnDecoder decoder (toybox::chips::OpnDecoder::Variant::ym2610);
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		decoder.setAdpcmBRom (makeAdpcmBTone (0x4000, 0x1000));

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100, 44100.0);

		check (notes.size() == 1, "an ADPCM-B start with a tonal sample is one note");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].logicalChannel == 12, "ADPCM-B is channel 12");
		check (absoluteNote (notes[0]) == 69, "a 16-nibble cycle at 7080 nibbles a second is A4");
		check (notes[0].channelKind == toybox::chips::ChannelKind::opnAdpcmB,
			   "and its family says the pitch is real");
		check (! notes[0].isDrum, "so it is not a trigger");
	}

	/** DELTA-N is the pitch: the same sample at twice the register is an octave up. */
	void testOpnAdpcmBDeltaIsThePitch (void)
	{
		Stream stream;
		stream.at (0, 0, 0x12, 0x10);
		stream.at (0, 0, 0x13, 0x00);
		stream.at (0, 0, 0x14, 0x11);
		stream.at (0, 0, 0x15, 0x00);
		stream.at (0, 0, 0x19, 0x2A);			// twice the DELTA-N: 16682
		stream.at (0, 0, 0x1A, 0x41);
		stream.at (0, 0, 0x1B, 0xFF);
		stream.at (0, 0, 0x10, 0x80);

		toybox::chips::OpnDecoder decoder (toybox::chips::OpnDecoder::Variant::ym2610);
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		decoder.setAdpcmBRom (makeAdpcmBTone (0x4000, 0x1000));

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100, 44100.0);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 81,
			   "twice DELTA-N is an octave up: A5 from the same sample");
	}

	/** The scale a real Neo Geo set uses: DELTA-N in the tens of thousands, not the two digits the
		first synthetic tests picked.

		This is the regression that kept every ADPCM-B track silent on real songs. The rate is
		`delta * (clock/144) / 65536`, so DELTA-N 38696 is 32,795 nibbles a second - but the note
		table once computed `delta * clock / 32768`, 288 times faster, which put the note past the top
		of the MIDI range. `noteFor` then returned -1 and the extractor dropped the channel, so the
		audio played and MIDI showed nothing. A note at all - let alone 84 - is the assertion that
		matters; without it the whole channel disappears. */
	void testOpnAdpcmBRealDeltaScale (void)
	{
		Stream stream;
		stream.at (0, 0, 0x12, 0x10);
		stream.at (0, 0, 0x13, 0x00);
		stream.at (0, 0, 0x14, 0x11);
		stream.at (0, 0, 0x15, 0x00);
		stream.at (0, 0, 0x19, 0x28);			// DELTA-N 38696, the figure Neo Geo drivers write
		stream.at (0, 0, 0x1A, 0x97);
		stream.at (0, 0, 0x1B, 0xFF);
		stream.at (0, 0, 0x10, 0x80);

		toybox::chips::OpnDecoder decoder (toybox::chips::OpnDecoder::Variant::ym2610);
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		decoder.setAdpcmBRom (makeAdpcmBTone (0x4000, 0x1000));

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100, 44100.0);

		check (notes.size() == 1, "an ADPCM-B voice at a real DELTA-N still produces a note");
		if (notes.empty())
		{
			return;
		}

		check (! notes[0].isDrum, "and it is melodic - DELTA-N is a pitch register");
		check (notes[0].note == 84, "38696 is 32,795 nibbles a second: +2443 cents, so C6");
	}

	/** Level 0 is how the drivers end the voice (the Neo Geo stage theme writes it before every new
		start), so it closes the note rather than leaving it hanging. */
	void testOpnAdpcmBLevelEndsTheNote (void)
	{
		Stream stream;
		stream.at (0, 0, 0x12, 0x10);
		stream.at (0, 0, 0x13, 0x00);
		stream.at (0, 0, 0x14, 0x11);
		stream.at (0, 0, 0x15, 0x00);
		stream.at (0, 0, 0x19, 0x95);			// DELTA-N 8341, a real driver's scale
		stream.at (0, 0, 0x1A, 0x20);
		stream.at (0, 0, 0x1B, 0xFF);
		stream.at (0, 0, 0x10, 0x80);
		stream.at (20000, 0, 0x1B, 0x00);		// silence

		toybox::chips::OpnDecoder decoder (toybox::chips::OpnDecoder::Variant::ym2610);
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		decoder.setAdpcmBRom (makeAdpcmBTone (0x4000, 0x1000));

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100, 44100.0);

		check (notes.size() == 1 && distance (notes[0].endSample, 20000) <= 64,
			   "level 0 ends the ADPCM-B note");
	}

	/** A sample with no period stays the C4 trigger: the drums share this voice. */
	void testOpnAdpcmBPercussion (void)
	{
		std::vector<uint8_t> rom (0x4000, 0);
		uint32_t seed = 24681357u;
		for (std::size_t i = 0; i < 512; ++i)
		{
			seed = seed * 1103515245u + 12345u;
			rom[0x1000 + i] = (uint8_t) (seed >> 16);
		}

		Stream stream;
		stream.at (0, 0, 0x12, 0x10);
		stream.at (0, 0, 0x13, 0x00);
		stream.at (0, 0, 0x14, 0x11);
		stream.at (0, 0, 0x15, 0x00);
		stream.at (0, 0, 0x19, 0x95);			// DELTA-N 8341, a real driver's scale
		stream.at (0, 0, 0x1A, 0x20);
		stream.at (0, 0, 0x1B, 0xFF);
		stream.at (0, 0, 0x10, 0x80);

		toybox::chips::OpnDecoder decoder (toybox::chips::OpnDecoder::Variant::ym2610);
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		decoder.setAdpcmBRom (rom);

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100, 44100.0);

		// DELTA-N is a pitch register, so a set with no measurable period still has a note - it only
		// loses the root correction that would place the octave (the reference implementation maps
		// the rate alone, `searchYM2608Adpcm`). Treating it as a trigger was the old behaviour.
		check (notes.size() == 1 && ! notes[0].isDrum && notes[0].rootCents == 0,
			   "an ADPCM-B sample with no period keeps its DELTA-N pitch and loses only the root");
		check (notes.size() == 1 && notes[0].note == 58,
			   "and that pitch is the register's: DELTA-N 8341 is -208 cents, so A#3");
	}

	/** The OPNA addresses 32-byte pages where the OPNB uses 256: the same 0x1000 sample is start
		register 0x80 on a YM2608 and 0x10 on a YM2610. */
	void testOpnAdpcmBAddressShift (void)
	{
		Stream stream;
		stream.at (0, 1, 0x01, 0x01);			// control2: ROM mode, page shift 5 (not the DRAM default 2)
		stream.at (0, 1, 0x02, 0x80);			// start 0x80 << 5 = 0x1000
		stream.at (0, 1, 0x03, 0x00);
		stream.at (0, 1, 0x04, 0x91);			// end
		stream.at (0, 1, 0x05, 0x00);
		stream.at (0, 1, 0x09, 0xA2);			// DELTA-N 8354: the OPNA clock's own A4 scale
		stream.at (0, 1, 0x0A, 0x20);
		stream.at (0, 1, 0x0B, 0xFF);
		stream.at (0, 1, 0x00, 0x80);

		toybox::chips::OpnDecoder decoder (toybox::chips::OpnDecoder::Variant::ym2608);
		decoder.reset (toybox::chips::ChipConfig { 7987200, 44100.0 });
		decoder.setAdpcmBRom (makeAdpcmBTone (0x4000, 0x1000));

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100, 44100.0);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "the OPNA reaches the same sample 32 bytes at a time: still A4 at its clock");
	}

	/** **The OPNA Delta-T memory** is a 256 KB RAM the driver fills through the data port, not a
		VGM block. S98's OPNA rips use control 0x68, select x1 DRAM (page shift 2), write bytes to
		port 1 register 0x08, then key on with 0xA0. The rhythm ROM attached by the replayer is a
		separate ADPCM-A memory and must not cover these uploaded bytes. */
	void testOpnaDeltaTPortUpload (void)
	{
		using namespace toybox::chips;

		Stream upload;
		upload.at (0, 1, 0x00, 0x68);		// control: external write (REC + MEMDATA)
		upload.at (0, 1, 0x01, 0x00);		// control2: DRAM x1 -> shift 5 - 3 = 2
		upload.at (0, 1, 0x02, 0x01);		// start page 1 -> byte 4
		upload.at (0, 1, 0x03, 0x00);
		upload.at (0, 1, 0x04, 0x04);		// end page 4 -> (4 << 2) | 3 = 19
		upload.at (0, 1, 0x05, 0x00);

		const uint8_t payload[12] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
									  0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC };

		for (const uint8_t byte : payload)
		{
			upload.at (0, 1, 0x08, byte);
		}

		upload.at (0, 1, 0x09, 0x00);		// DELTA-N 0x4000
		upload.at (0, 1, 0x0A, 0x40);
		upload.at (0, 1, 0x0B, 0xFF);
		upload.at (0, 1, 0x00, 0xA0);		// start external-memory playback

		std::vector<uint8_t> rhythm (0x2000, 0x5A);
		ChipMemory rhythmTag;
		rhythmTag.bytes = &rhythm;
		rhythmTag.type = OpnDecoder::kRhythmRomType;

		{
			OpnDecoder decoder (OpnDecoder::Variant::ym2608);
			decoder.reset (ChipConfig { 7987200, 100.0 });
			decoder.attachMemory (rhythmTag);

			Stream keyOnly;
			keyOnly.at (0, 1, 0x02, 0x01);
			keyOnly.at (0, 1, 0x03, 0x00);
			keyOnly.at (0, 1, 0x04, 0x04);
			keyOnly.at (0, 1, 0x05, 0x00);
			keyOnly.at (0, 1, 0x09, 0x00);
			keyOnly.at (0, 1, 0x0A, 0x40);
			keyOnly.at (0, 1, 0x0B, 0xFF);
			keyOnly.at (0, 1, 0x00, 0xA0);

			for (const auto& write : keyOnly.writes)
			{
				decoder.write (write);
			}

			check (decoder.channelState (12).wave == nullptr,
				   "the rhythm ROM attached with its own tag does not become a Delta-T sample");
		}

		OpnDecoder decoder (OpnDecoder::Variant::ym2608);
		decoder.reset (ChipConfig { 7987200, 100.0 });
		decoder.attachMemory (rhythmTag);

		for (const auto& write : upload.writes)
		{
			decoder.write (write);
		}

		const auto state = decoder.channelState (12);
		check (state.present && state.gate, "the uploaded OPNA Delta-T sample keys on");
		check (state.wave != nullptr, "and its uploaded bytes reach the panel");

		if (state.wave == nullptr)
		{
			return;
		}

		// start 4 .. end 19 is 16 bytes, sixteen levels: twelve uploaded bytes then four zeros.
		std::vector<uint8_t> range (16, 0);
		for (int i = 0; i < 12; ++i)
		{
			range[(std::size_t) i] = payload[i];
		}

		std::vector<float> expected;
		toybox::chips::opn::deltaT::decode (range.data (), range.size (), expected);

		check (state.wave->size () == expected.size (),
			   "the wave is exactly the latched page range, decoded at two levels a byte");
		const float expectedRate = (float) (0x4000 * 7987200.0 / (144.0 * 65536.0));
		check (std::abs (state.sampleRate - expectedRate) < 1.0f,
			   "and it reports the Delta-T units-per-second rate for the keyed DELTA-N");

		bool same = state.wave->size () == expected.size ();
		for (std::size_t i = 0; same && i < expected.size (); ++i)
		{
			same = std::abs ((*state.wave)[i] - expected[i]) < 1e-6f;
		}

		check (same, "the decoded levels match the uploaded bytes and the x1 DRAM page shift");
	}

	/** **The time base is a unit, not an audio rate.** S98 v1 declares 100 Hz, where a fixed
		64-tick poll step is 640 ms and an 80 ms gate written as 3528 ticks is 35 s. The polling
		grid and both one-shot gates must follow ChipConfig::timeBaseHz, while 44.1 kHz keeps the
		exact old tick counts. */
	void testTimeBaseDrivesPollingAndGates (void)
	{
		using namespace toybox::chips;

		{
			Stream stream;
			startFmNote (stream, 0, 0x00, 0x7F, 0x00);
			stream.at (2, 0x28, 0x00);			// key off 20 ms later, at tick 2

			OpnDecoder decoder;
			decoder.reset (ChipConfig { kYmClock, 100.0 });
			const auto performance
				= extractPerformance (decoder, stream.writes, 10, 100.0);

			check (performance.notes.size() == 1, "a 100 Hz stream still finds its note");
			if (! performance.notes.empty())
			{
				check (performance.notes[0].endSample == 2,
					   "the polling grid follows 100 Hz, so a key-off at tick 2 is not missed");
			}
		}

		{
			OpnDecoder decoder (OpnDecoder::Variant::ym2608);
			decoder.reset (ChipConfig { 7987200, 100.0 });

			RegisterWrite rhythm;
			rhythm.reg = 0x10;
			rhythm.value = 0x01;
			decoder.write (rhythm);

			decoder.advance (7);
			check (decoder.channelState (6).gate, "the 80 ms rhythm gate is open at 70 ms");
			decoder.advance (8);
			check (! decoder.channelState (6).gate, "and closes at 80 ms, not after 35 s");
		}

		{
			OpnDecoder decoder (OpnDecoder::Variant::ym2608);
			decoder.reset (ChipConfig { 7987200, 44100.0 });

			RegisterWrite rhythm;
			rhythm.reg = 0x10;
			rhythm.value = 0x01;
			decoder.write (rhythm);

			decoder.advance (3527);
			check (decoder.channelState (6).gate, "at 44.1 kHz the gate is still the old 3528 ticks");
			decoder.advance (3528);
			check (! decoder.channelState (6).gate, "and closes on the same tick as before");
		}

		{
			OpnDecoder decoder (OpnDecoder::Variant::ym2612);
			decoder.reset (ChipConfig { kYmClock, 100.0 });

			RegisterWrite enable;
			enable.reg = 0x2B;
			enable.value = 0x80;
			decoder.write (enable);

			RegisterWrite byte;
			byte.reg = 0x2A;
			byte.value = 0x40;
			decoder.write (byte);

			decoder.advance (4);
			check (decoder.channelState (6).gate, "the 50 ms DAC gate is open at 40 ms");
			decoder.advance (5);
			check (! decoder.channelState (6).gate, "and closes at 50 ms");
		}
	}

	/** The non-B YM2610 has only channels 1, 2, 4 and 5 wired up; the B revision has all six.
		The same register stream must therefore sound one note on the first and two on the second. */
	void testOpnbFourChannelVariant (void)
	{
		Stream stream;
		for (int pair = 0; pair < 2; ++pair)
		{
			const uint8_t base = (uint8_t) (pair == 0 ? 0x40 : 0x41);
			const uint8_t op4 = (uint8_t) (pair == 0 ? 0x4C : 0x4D);
			const uint8_t low = (uint8_t) (pair == 0 ? 0xA0 : 0xA1);
			const uint8_t high = (uint8_t) (pair == 0 ? 0xA4 : 0xA5);
			const uint8_t algorithm = (uint8_t) (pair == 0 ? 0xB0 : 0xB1);
			stream.at (0, base, 0x00);
			stream.at (0, op4, 0x00);
			stream.at (0, low, 0x1D);
			stream.at (0, high, 0x22);
			stream.at (0, algorithm, 0x00);
		}
		stream.at (0, 0x28, 0xF0);					// channel 1
		stream.at (0, 0x28, 0xF1);					// channel 2

		toybox::chips::OpnDecoder fourChannel (toybox::chips::OpnDecoder::Variant::ym2610);
		fourChannel.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		const auto four = toybox::chips::extractNotes (fourChannel, stream.writes, 22050, 44100.0);

		toybox::chips::OpnDecoder sixChannel (toybox::chips::OpnDecoder::Variant::ym2610b);
		sixChannel.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		const auto six = toybox::chips::extractNotes (sixChannel, stream.writes, 22050, 44100.0);

		// **libvgm emulates the YM2610B for both ids.** The plain part wires four FM voices, but the
		// core models the six-voice revision and this music was written for it, so the decoder keeps
		// all six: marking two absent took their rows away while the mixer kept a fader for each.
		check (four.size() == 2, "the OPNB keys both channels, whichever revision");
		check (six.size() == 2, "the B revision keys both channels");
	}

	/** **The OPNA's rhythm rows need a ROM no song carries**, and their byte range comes from the
		core's own table rather than from registers.

		`82 Ruins.vgz` showed six ADPCM-A rows empty while the mixer played the drums: the chip's 8 KB
		bank lives inside the part, and the six addresses live in `YM2608_ADPCM_ROM_addr`. This drives
		that path without a file - a silenced bank is enough, because the row only has to be cut at the
		right offsets.

		Bass drum is `0x0000..0x01bf`, so the range is 448 bytes and the row 896 samples. The stray
		`<< 1` this table once carried would have produced 1792, starting at the wrong byte.
	*/
	void testOpnaRhythmRowIsCutFromItsRom (void)
	{
		using namespace toybox::chips;

		OpnDecoder decoder (OpnDecoder::Variant::ym2608);
		decoder.reset (ChipConfig { 8000000u, 44100.0, 2u });

		// Silence, but real bytes: the decoder has to hold a bank before it will cut anything.
		std::vector<uint8_t> rom (0x2000, 0x00);

		ChipMemory memory;
		memory.bytes = &rom;
		decoder.attachMemory (memory);

		RegisterWrite keyOn;
		keyOn.reg = 0x10;		// port 0, the rhythm key-on register
		keyOn.value = 0x01;		// start the first voice
		keyOn.port = 0;
		keyOn.sampleTime = 0;
		decoder.write (keyOn);

		decoder.advance (64u);

		// Six FM rows come first, so ADPCM-A 1 is channel 6.
		const auto state = decoder.channelState (6);

		check (state.wave != nullptr, "the first rhythm row has a waveform");
		check (state.wave != nullptr && ! state.wave->empty (), "and it is not empty");

		if (state.wave != nullptr)
		{
			check (state.wave->size () == 896,
				   "the bass drum spans 0x0000-0x01bf: 448 bytes, 896 samples");
		}
	}
}

void runOpnTests (void)
{
	testFmNote ();
	testOpnaRhythmRowIsCutFromItsRom ();
	testOpnaDeltaTPortUpload ();
	testTimeBaseDrivesPollingAndGates ();
	testFmSilentCarrier ();
	testFmAlgorithmDecidesTheCarrier ();
	testFmBlockIsAnOctave ();
	testFmPitchBendFollowsTheFnumber ();
	testFmSecondPortIsASeparateChannel ();
	testFmDacTakesOverChannelSix ();
	testYm2612DacWindow ();
	testOpnThreeChannels ();
	testOpnChannelFamilies ();
	testOpnAdpcmBShape ();
	testOpnDeltaTBlockChoice ();
	testOpnaAdpcmOneShots ();
	testOpnAdpcmBPitch ();
	testOpnAdpcmBDeltaIsThePitch ();
	testOpnAdpcmBRealDeltaScale ();
	testOpnAdpcmBLevelEndsTheNote ();
	testOpnAdpcmBPercussion ();
	testOpnAdpcmBAddressShift ();
	testOpnbFourChannelVariant ();
}
