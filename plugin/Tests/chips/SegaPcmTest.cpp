// Sega sampled chips: GA20, Sega PCM and MultiPCM (they share the square sample helper).

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "chips/Ga20Decoder.h"
#include "chips/MultiPcmDecoder.h"
#include "chips/SegaPcmDecoder.h"

namespace
{
	using namespace toybox::chip_test;

	// --- GA20: four voices, a 16-byte address unit and a sample that ends on 0x00 ------------------

	std::vector<NoteEvent> runGa20 (const Stream& stream, uint32_t totalSamples,
								   const std::vector<uint8_t>& rom)
	{
		toybox::chips::Ga20Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });
		decoder.setRom (rom);
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** `0xBF <register> <value>`, register = channel * 8 + n. */
	void ga20Write (Stream& stream, uint32_t time, uint8_t reg, uint8_t value)
	{
		RegisterWrite write;
		write.reg = reg;
		write.value = value;
		write.sampleTime = time;
		stream.writes.push_back (write);
	}

	/** Start, rate, volume - and the control bit that keys the voice on. */
	void startGa20Voice (Stream& stream, uint32_t time, int channel, uint32_t start,
						 uint8_t rate, uint8_t volume)
	{
		const uint8_t base = (uint8_t) (channel * 8);
		ga20Write (stream, time, (uint8_t) (base + 0), (uint8_t) ((start >> 4) & 0xFF));
		ga20Write (stream, time, (uint8_t) (base + 1), (uint8_t) ((start >> 12) & 0xFF));
		ga20Write (stream, time, (uint8_t) (base + 4), rate);
		ga20Write (stream, time, (uint8_t) (base + 5), volume);
		ga20Write (stream, time, (uint8_t) (base + 6), 0x02);
	}

	/** A periodic sample of `length` bytes, then the ROM's zeroes - which are the sample's end
		marker, the only thing that stops a GA20 note early. */
	std::vector<uint8_t> ga20Square (std::size_t size, std::size_t offset, int cycle,
										  std::size_t length = 512)
	{
		std::vector<uint8_t> rom (size, 0);
		for (std::size_t i = 0; i < length && offset + i < size; ++i)
		{
			rom[offset + i] = ((i % (std::size_t) cycle) < (std::size_t) cycle / 2) ? 0x50 : 0xB0;
		}
		return rom;
	}

	/** An 18-byte cycle at rate 131: the core runs at clock/4 = 894,886 samples a second and one
		byte lasts 256-131 = 125 of them, so the sample advances 7159 bytes a second and 7159/18 =
		397.7 Hz is G4. A decoder that used the output rate (44,100/125 = 353 bytes a second) would
		read 19.6 Hz here, which is not a note at all. The sample's 512 bytes then hit the 0x00
		terminator, the only end the core reads (there is no loop). */
	void testGa20Note (void)
	{
		Stream stream;
		startGa20Voice (stream, 0, 0, 0x4000, 131, 0xFF);

		const auto notes = runGa20 (stream, 20000, ga20Square (0x10000, 0x4000, 18));

		check (notes.size() == 1, "a GA20 key-on with a periodic sample is one note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 67, "an 18-byte cycle at 7159 bytes a second is G4");
		check (notes[0].logicalChannel == 0, "GA20 voice 0 is its own track");
		check (! notes[0].isDrum, "a sample with a period is melodic");
		check (notes[0].channelKind == toybox::chips::ChannelKind::ga20Pcm, "and its family says so");
		check (notes[0].velocity == 127, "full-scale volume is full velocity");
		check (distance (notes[0].endSample, 3153) <= 80,
			   "the 0x00 terminator ends the note: 512 bytes at 125 samples of clock/4 each");
	}

	/** The control bit is the gate: writing 0 ends the note where the driver says, not where the
		sample would have ended. */
	void testGa20KeyOff (void)
	{
		Stream stream;
		startGa20Voice (stream, 0, 0, 0x4000, 131, 0xFF);
		ga20Write (stream, 1000, 0x06, 0x00);

		const auto notes = runGa20 (stream, 20000, ga20Square (0x10000, 0x4000, 18));

		check (notes.size() == 1 && distance (notes[0].endSample, 1000) <= 64,
			   "writing the control bit back to zero ends the note");
	}

	/** A drum has no period to measure, so it stays the C4 trigger - these boards put drums and
		melody on the same four voices, and the decision is per key-on. */
	void testGa20Percussion (void)
	{
		std::vector<uint8_t> rom (0x10000, 0);
		uint32_t seed = 24681357u;
		for (std::size_t i = 0; i < 512; ++i)
		{
			seed = seed * 1103515245u + 12345u;
			rom[0x5000 + i] = (uint8_t) (seed >> 16);
		}

		Stream stream;
		startGa20Voice (stream, 0, 1, 0x5000, 131, 0xFF);

		const auto notes = runGa20 (stream, 20000, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 60 && notes[0].isDrum,
			   "a GA20 sample with no period is the C4 drum trigger");
	}

	/** The start registers are in 16-byte units: register 0x0400 addresses byte 0x4000, so a decoder
		that treats them as a byte address reads zeroes and plays nothing. */
	void testGa20AddressUnit (void)
	{
		Stream wrong;
		startGa20Voice (wrong, 0, 0, 0x0040, 131, 0xFF);		// 0x40 is silence in this ROM

		check (runGa20 (wrong, 20000, ga20Square (0x10000, 0x4000, 18)).empty(),
			   "start 0x0040 reads the empty part of the ROM, so the address is not a byte address");

		Stream right;
		startGa20Voice (right, 0, 0, 0x4000, 131, 0xFF);

		const auto notes = runGa20 (right, 20000, ga20Square (0x10000, 0x4000, 18));

		check (notes.size() == 1 && absoluteNote (notes[0]) == 67,
			   "start 0x4000 is register 0x0400: sixteen bytes a step");
	}

	/** **A MultiPCM sample's length is in a table, and its octave 1 is unity.**

		Two facts that a decoder can get wrong without anything looking broken. The metadata entry
		holds the length as its two's complement negation (`multipcm.c:289`), so a decoder that read
		it as a plain count would play 65,532 samples of whatever came next. And the pitch's octave
		field is shifted by `octave - 1` (`multipcm.c:314-324`): reading it as `2^octave` puts every
		note an octave high - which is what this decoder did before the ROM arrived.
	*/
	void testMultiPcmWave (void)
	{
		std::vector<uint8_t> rom (0x90000, 0x00);

		// Entry 1: start 0x000100, loop 0, length 4 (stored as 0x10000 - 4).
		rom[12] = 0x00;
		rom[13] = 0x01;
		rom[14] = 0x00;
		rom[15] = 0x00;
		rom[16] = 0x00;
		rom[17] = 0xFF;
		rom[18] = 0xFC;

		// Entry 2: start 0x100200 - above the 1 MB line with bit 19 clear, so bank0 applies.
		rom[24] = 0x10;
		rom[25] = 0x02;
		rom[26] = 0x00;
		rom[29] = 0xFF;
		rom[30] = 0xFC;

		rom[0x100] = 0x40;		// +0.5
		rom[0x101] = 0xC0;		// -0.5
		rom[0x102] = 0x20;		// +0.25
		rom[0x103] = 0xE0;		// -0.25

		rom[0x80200] = 0x7F;	// the banked window: entry 2 with bank0 = 0x80000

		toybox::chips::MultiPcmDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0, 0, 44444.0 });
		decoder.setRom (rom);

		decoder.write (toybox::chips::RegisterWrite { 0, 0x01, 0x00, 0, 0, 0 });	// voice 0
		decoder.write (toybox::chips::RegisterWrite { 0, 0x02, 0x01, 0, 0, 0 });	// register: index
		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x01, 0, 0, 0 });	// index 1
		decoder.write (toybox::chips::RegisterWrite { 0, 0x02, 0x03, 0, 0, 0 });	// register: octave
		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x10, 0, 0, 0 });	// octave 1, pitch 0
		decoder.write (toybox::chips::RegisterWrite { 0, 0x02, 0x04, 0, 0, 0 });	// register: control
		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x80, 0, 0, 0 });	// key on

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr && state.wave->size () == 4,
			   "the length comes from the metadata's negated count, not from a terminator");

		if (state.wave != nullptr && state.wave->size () == 4)
		{
			check ((*state.wave)[0] > 0.49f && (*state.wave)[0] < 0.51f, "0x40 is +0.5");
			check ((*state.wave)[1] < -0.49f && (*state.wave)[1] > -0.51f, "0xC0 is -0.5");
		}

		// Octave 1 with pitch 0 is unity, so the voice reads at the chip's own rate.
		check (std::abs (state.sampleRate - 44444.0f) < 1.0f,
			   "octave 1 is unity: the rate is the chip's, not twice it");

		// Now the same voice on entry 2, which needs the bank register to reach.
		decoder.write (toybox::chips::RegisterWrite { 0, 0x11, 0x01, 0, 0, 0 });	// bank0 = 0x80000
		decoder.write (toybox::chips::RegisterWrite { 0, 0x02, 0x01, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x02, 0, 0, 0 });	// index 2
		decoder.write (toybox::chips::RegisterWrite { 0, 0x02, 0x04, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x00, 0, 0, 0 });	// key off
		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x80, 0, 0, 0 });	// key on again

		const auto banked = decoder.channelState (0);

		check (banked.wave != nullptr && banked.wave->size () == 4 && (*banked.wave)[0] > 0.9f,
			   "the bank register picks the window: 0x100200 is not 0x000200");
	}

	/** **A Sega PCM voice draws the bytes it latched, and its rate is the pitch register.**

		The chip has no waveform generator: a row can only show the sample, so what has to be right
		is the range (`start` from the address registers, `end` from `(endReg + 1) * 256`) and the
		rate the bytes are read at (`pitch * clock / 32768`, one position step being 1/256 of a
		byte at `clock / 128` samples a second).

		Key-on is the control byte's bit 0 clearing - the core plays while it is clear
		(`segapcm.c:154`) - and the RAM starts at 0xFF, so a driver's first clear starts the voice.
	*/
	void testSegaPcmSample (void)
	{
		std::vector<uint8_t> rom (0x1000);

		for (std::size_t i = 0; i < rom.size (); ++i)
		{
			rom[i] = (uint8_t) (i & 0xFF);		// a sawtooth, so every byte differs
		}

		toybox::chips::SegaPcmDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		decoder.setRom (rom);

		decoder.write (toybox::chips::RegisterWrite { 0, 0x02, 0x7F, 0, 0, 0 });	// volume left
		decoder.write (toybox::chips::RegisterWrite { 0, 0x03, 0x7F, 0, 0, 0 });	// volume right
		decoder.write (toybox::chips::RegisterWrite { 0, 0x06, 0x03, 0, 0, 0 });	// end: 4 * 256
		decoder.write (toybox::chips::RegisterWrite { 0, 0x07, 128, 0, 0, 0 });		// pitch

		// 0x0100: `0x84` is address bits 8-15 and `0x85` bits 16-23, and the chip fetches
		// `rom[addr >> 8]` - so the byte address is `(high << 8) | mid`, and 0x0100 needs
		// mid 0x00 with high 0x01.
		decoder.write (toybox::chips::RegisterWrite { 0, 0x84, 0x00, 0x80, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x85, 0x01, 0x80, 0, 0 });

		// Clearing bit 0 of the control byte is the key-on (the reset value is 0xFF).
		decoder.write (toybox::chips::RegisterWrite { 0, 0x86, 0x00, 0x80, 0, 0 });

		const auto state = decoder.channelState (0);

		check (state.gate, "the voice is playing after the enable bit clears");
		check (state.wave != nullptr && state.wave->size () == 0x400 - 0x100,
			   "the shape is the latched range, from the address to the end register");
		check (std::abs (state.sampleRate - 31250.0f) < 1.0f,
			   "pitch 128 at 8 MHz reads 31250 bytes a second");

		if (state.wave != nullptr && state.wave->size () > 1)
		{
			check (std::abs ((*state.wave)[0] + 1.0f) < 1e-4f, "0x00 is the bottom of the scale");
			check (std::abs ((*state.wave)[1] - ((1.0f - 128.0f) / 128.0f)) < 1e-4f,
				   "and 0x80 is silence");
		}

		// The chip plays at one recording rate: transposition lives entirely in the pitch register.
		toybox::chips::SegaPcmDecoder quiet;
		quiet.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		quiet.setRom (rom);
		quiet.write (toybox::chips::RegisterWrite { 0, 0x84, 0x01, 0x80, 0, 0 });
		quiet.write (toybox::chips::RegisterWrite { 0, 0x85, 0x00, 0x80, 0, 0 });
		quiet.write (toybox::chips::RegisterWrite { 0, 0x86, 0x00, 0x80, 0, 0 });

		check (! quiet.channelState (0).gate,
			   "a voice with both volumes at zero is not sounding");
	}

	/** **The row draws the window the registers name right now**, not the one the attack latched.

		Two facts are pinned together here. `0x84` is the middle byte and `0x85` the high one - the
		core builds `(0x85 << 16) | (0x84 << 8) | low` - and the driver in this collection rewrites
		both while the voice plays, so a shape latched at key-on goes stale within a frame or two
		(`docs/research/2026-11-12-segapcm-registers-forensics.md` measures it: 15 000 such writes in
		one song).
	*/
	void testSegaPcmWindowFollowsTheRegisters (void)
	{
		constexpr uint32_t kRomBytes = 0x10000;

		std::vector<uint8_t> rom (kRomBytes);

		// One value per 256-byte block, so the first decoded sample says which block the row read.
		for (std::size_t i = 0; i < rom.size (); ++i)
		{
			rom[i] = (uint8_t) ((i >> 8) & 0xFF);
		}

		toybox::chips::SegaPcmDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		decoder.setRom (rom);

		const auto write = [&decoder] (uint8_t reg, uint8_t value, uint8_t port = 0)
		{
			toybox::chips::RegisterWrite w;
			w.reg = reg;
			w.value = value;
			w.port = port;
			decoder.write (w);
		};

		write (0x02, 0x7F);
		write (0x03, 0x7F);
		write (0x06, 0x54);			// end = (0x54 + 1) << 8 = 0x5500
		write (0x07, 128);
		write (0x84, 0x7C, 0x80);	// middle byte of 0x437C
		write (0x85, 0x43, 0x80);	// high byte
		write (0x86, 0x02, 0x80);	// play with loop disabled, so the gate can close

		const auto first = decoder.channelState (0);

		check (first.wave != nullptr && first.wave->size () == 0x5500 - 0x437C,
			   "the row covers the window the address registers name");

		if (first.wave != nullptr && ! first.wave->empty ())
		{
			check (std::abs ((*first.wave)[0] - ((0x43 - 128) / 128.0f)) < 1e-4f,
				   "and starts at 0x437C, not at 0x4300: the middle byte is honoured");
		}

		// The driver seeks while the voice plays; the row has to follow, or it draws a region the
		// chip stopped reading a frame ago.
		write (0x84, 0x00, 0x80);
		write (0x85, 0x50, 0x80);
		write (0x06, 0x60);			// end = 0x6100

		const auto second = decoder.channelState (0);

		check (second.wave != nullptr && second.wave->size () == 0x6100 - 0x5000,
			   "a rewritten window changes the row's length");

		if (second.wave != nullptr && ! second.wave->empty ())
		{
			check (std::abs ((*second.wave)[0] - ((0x50 - 128) / 128.0f)) < 1e-4f,
				   "and its first sample comes from the new start");
		}

		check (second.gate, "seeking does not stop the voice");

		// **The row keeps the last window after the voice stops**, which is what the other sample
		// players here do (C140, K053260, MultiPCM, the X1-010's PCM half): a row that went blank
		// the moment a drum ended would flicker on every hit.
		decoder.advance (44100u * 4u);

		const auto stopped = decoder.channelState (0);
		check (! stopped.gate, "the voice has finished its bytes");
		check (stopped.wave != nullptr && ! stopped.wave->empty (),
			   "and the row still draws the window it was playing");
	}

	// --- Sega PCM: sixteen voices, registers as playback state, an end address in 256-byte units --

	std::vector<NoteEvent> runSegaPcm (const Stream& stream, uint32_t totalSamples,
									   const std::vector<uint8_t>& rom,
									   uint32_t clock = 4026987)
	{
		toybox::chips::SegaPcmDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		decoder.setRom (rom);
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** `0xC0 <offset low> <offset high> <value>`, a byte of the chip's register RAM. */
	void segaWrite (Stream& stream, uint32_t time, uint16_t offset, uint8_t value)
	{
		RegisterWrite write;
		write.reg = (uint8_t) (offset & 0xFF);
		write.port = (uint8_t) (offset >> 8);
		write.value = value;
		write.sampleTime = time;
		stream.writes.push_back (write);
	}

	/** Volume, end, pitch and the current address, then the control byte that starts the voice. */
	void startSegaVoice (Stream& stream, uint32_t time, int channel, uint32_t start,
						 uint8_t pitch, uint8_t endReg, uint8_t control = 0x02)
	{
		const uint16_t low = (uint16_t) (channel * 8);
		const uint16_t high = (uint16_t) (0x80 + channel * 8);
		segaWrite (stream, time, (uint16_t) (low + 2), 0x7F);		// volume left
		segaWrite (stream, time, (uint16_t) (low + 3), 0x7F);		// volume right
		segaWrite (stream, time, (uint16_t) (low + 6), endReg);
		segaWrite (stream, time, (uint16_t) (low + 7), pitch);
		// the 24-bit position's low byte is the chip's own fraction, so the byte address is
		// `(high << 8) | mid`: a start of 0x4000 is mid 0x00 and high 0x40
		segaWrite (stream, time, (uint16_t) (high + 4), (uint8_t) (start & 0xFF));
		segaWrite (stream, time, (uint16_t) (high + 5), (uint8_t) ((start >> 8) & 0xFF));
		segaWrite (stream, time, (uint16_t) (high + 6), control);
	}

	/** At 4.03 MHz a pitch of 29 advances 3563 bytes a second, so a 16-byte cycle is A3. The end
		register counts 256-byte units: `0x47` ends the sample at `0x4800`, two kilobytes in. */
	void testSegaPcmNote (void)
	{
		Stream stream;
		startSegaVoice (stream, 0, 2, 0x4000, 29, 0x47);

		const auto notes = runSegaPcm (stream, 60000, ga20Square (0x10000, 0x4000, 16, 2048));

		check (notes.size() == 1, "a Sega PCM key-on with a periodic sample is one note");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].logicalChannel == 2, "Sega PCM voice 2 is its own track");
		check (absoluteNote (notes[0]) == 57, "a 16-byte cycle at 3563 bytes a second is A3");
		check (! notes[0].isDrum, "a sample with a period is melodic");
		check (notes[0].channelKind == toybox::chips::ChannelKind::segaPcm, "and its family says so");
		check (notes[0].velocity == 127, "a full-scale volume register is full velocity");
		check (distance (notes[0].endSample, 25350) <= 200,
			   "the end register ends it: 2048 bytes at 3563 a second");
	}

	/** The pitch register is a step: doubling it is an octave, which is what makes the same ROM
		sample a bass line instead of a single note. */
	void testSegaPcmPitchIsAStep (void)
	{
		Stream stream;
		startSegaVoice (stream, 0, 2, 0x4000, 58, 0x47);

		const auto notes = runSegaPcm (stream, 60000, ga20Square (0x10000, 0x4000, 16, 2048));

		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "twice the pitch is an octave up: A4 from the same sample");
	}

	/** Control bit 0 is the key: clear plays, set stops. A looping voice has no end to wait for, so
		that write is the only note-off there is. */
	void testSegaPcmKeyOff (void)
	{
		Stream stream;
		startSegaVoice (stream, 0, 2, 0x4000, 29, 0x47, 0x00);		// loops
		segaWrite (stream, 1000, (uint16_t) (0x80 + 2 * 8 + 6), 0x01);	// off

		const auto notes = runSegaPcm (stream, 60000, ga20Square (0x10000, 0x4000, 16, 2048));

		check (notes.size() == 1 && distance (notes[0].endSample, 1000) <= 64,
			   "setting the control bit ends a looping Sega PCM note");
	}

	/** Drums share these sixteen voices, so a sample with no period stays the C4 trigger. */
	void testSegaPcmPercussion (void)
	{
		std::vector<uint8_t> rom (0x10000, 0);
		uint32_t seed = 135792468u;
		for (std::size_t i = 0; i < 2048; ++i)
		{
			seed = seed * 1103515245u + 12345u;
			rom[0x5000 + i] = (uint8_t) (seed >> 16);
		}

		Stream stream;
		startSegaVoice (stream, 0, 3, 0x5000, 29, 0x57);

		const auto notes = runSegaPcm (stream, 60000, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 60 && notes[0].isDrum,
			   "a Sega PCM sample with no period is the C4 drum trigger");
	}
}

void runSegaPcmTests (void)
{
	testGa20Note ();
	testGa20KeyOff ();
	testGa20Percussion ();
	testGa20AddressUnit ();
	testMultiPcmWave ();
	testSegaPcmSample ();
	testSegaPcmWindowFollowsTheRegisters ();
	testSegaPcmNote ();
	testSegaPcmPitchIsAStep ();
	testSegaPcmKeyOff ();
	testSegaPcmPercussion ();
}
