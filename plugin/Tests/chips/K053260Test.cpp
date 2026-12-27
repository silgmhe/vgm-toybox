// K053260: pitch over a sample with a register length, KADPCM and the sample collector.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "backends/libvgm/K053260Samples.h"
#include "chips/K053260Decoder.h"
#include "midi/SongIr.h"

namespace
{
	using namespace toybox::chip_test;

	// --- K053260: four voices keyed by a shared mask register ------------------------------------

	std::vector<NoteEvent> runK053260 (const Stream& stream, uint32_t totalSamples,
									   uint32_t clock = 3579545,
									   const std::vector<uint8_t>& rom = {})
	{
		toybox::chips::K053260Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		if (! rom.empty())
		{
			decoder.setRom (rom);
		}

		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	void k053260Write (Stream& stream, uint32_t time, uint8_t offset, uint8_t value)
	{
		RegisterWrite write;
		write.reg = offset;
		write.value = value;
		write.sampleTime = time;
		stream.writes.push_back (write);
	}

	/** Sound output on, both pan registers at centre (4), then the voice's four registers. The
		start address is the one the driver writes: the core's first fetch is `start + 1`. */
	void setK053260Voice (Stream& stream, int voice, uint32_t start, uint16_t length,
						  uint16_t pitch, uint8_t volume)
	{
		const uint8_t base = (uint8_t) (0x08 + voice * 8);
		k053260Write (stream, 0, 0x2F, 0x06);		// control: sound output enabled
		k053260Write (stream, 0, 0x2C, 0x24);		// pan voices 0/1: both centre
		k053260Write (stream, 0, 0x2D, 0x24);		// pan voices 2/3: both centre
		k053260Write (stream, 0, (uint8_t) (base + 0), (uint8_t) (pitch & 0xFF));
		k053260Write (stream, 0, (uint8_t) (base + 1), (uint8_t) (pitch >> 8));
		k053260Write (stream, 0, (uint8_t) (base + 2), (uint8_t) (length & 0xFF));
		k053260Write (stream, 0, (uint8_t) (base + 3), (uint8_t) (length >> 8));
		k053260Write (stream, 0, (uint8_t) (base + 4), (uint8_t) (start & 0xFF));
		k053260Write (stream, 0, (uint8_t) (base + 5), (uint8_t) ((start >> 8) & 0xFF));
		k053260Write (stream, 0, (uint8_t) (base + 6), (uint8_t) ((start >> 16) & 0x1F));
		k053260Write (stream, 0, (uint8_t) (base + 7), volume);
	}

	/** The key mask: a rising bit starts that voice, a cleared bit stops it. */
	void k053260Key (Stream& stream, uint32_t time, uint8_t mask)
	{
		k053260Write (stream, time, 0x28, mask);
	}

	void fillK053260Square (std::vector<uint8_t>& rom, std::size_t offset, int period,
							std::size_t bytes)
	{
		for (std::size_t i = 0; i < bytes; ++i)
		{
			const bool high = (i % (std::size_t) period) < (std::size_t) period / 2;
			rom[offset + i] = high ? 0x50 : 0xB0;
		}
	}

	/** At 3.579545 MHz a voice advances by `pitch * clock / 262144` bytes a second, so pitch 2062
		is 28156 bytes a second. A 64-byte cycle is 440 Hz - A4 - and the length register says the
		note lasts 1024 bytes, which is 36 ms and needs no key-off. */
	void testK053260Note (void)
	{
		std::vector<uint8_t> rom (0x2000, 0);
		fillK053260Square (rom, 0x1000, 64, 1024);

		Stream stream;
		setK053260Voice (stream, 0, 0x0FFF, 1024, 2062, 0x7F);
		k053260Key (stream, 10, 0x01);

		const auto notes = runK053260 (stream, 20000, 3579545, rom);

		check (notes.size() == 1, "a K053260 key-on is one note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "a 64-byte cycle at 28156 bytes a second is A4");
		check (notes[0].logicalChannel == 0, "K053260 voice 0 is its own track");
		check (! notes[0].isDrum, "a sample with a period is melodic");
		check (distance (notes[0].startSample, 10) <= 64, "the note starts at the key mask write");
		check (distance (notes[0].endSample, 1614) <= 64,
			   "the length register ends the note: 1024 bytes at 28156 a second");
	}

	/** The mask is a level with an edge: writing the same bit again starts nothing, clearing it
		stops the voice, and raising it again is the next note. */
	void testK053260KeyOnIsARisingEdge (void)
	{
		std::vector<uint8_t> rom (0x2000, 0);
		fillK053260Square (rom, 0x1000, 64, 1024);

		Stream stream;
		setK053260Voice (stream, 0, 0x0FFF, 1024, 2062, 0x7F);
		k053260Key (stream, 10, 0x01);
		k053260Key (stream, 2000, 0x01);		// same level: not a new note
		k053260Key (stream, 4000, 0x00);		// key off
		k053260Key (stream, 6000, 0x01);		// and on again

		const auto notes = runK053260 (stream, 20000, 3579545, rom);

		check (notes.size() == 2, "a repeated key mask bit is not a second key-on");
		if (notes.size() != 2)
		{
			return;
		}

		check (distance (notes[1].startSample, 6000) <= 64,
			   "the note that follows a key-off starts at the next rising edge");
	}

	/** Half the length register, half the note - the length is the sample's own size, not a guess. */
	void testK053260LengthSetsTheDuration (void)
	{
		std::vector<uint8_t> rom (0x2000, 0);
		fillK053260Square (rom, 0x1000, 64, 1024);

		Stream stream;
		setK053260Voice (stream, 0, 0x0FFF, 512, 2062, 0x7F);
		k053260Key (stream, 10, 0x01);

		const auto notes = runK053260 (stream, 20000, 3579545, rom);

		check (notes.size() == 1 && distance (notes[0].endSample, 812) <= 64,
			   "512 bytes at 28156 a second is 18 ms");
	}

	/** With the loop bit the pointer wraps instead of stopping, so only a key-off ends it. */
	void testK053260LoopRunsUntilKeyOff (void)
	{
		std::vector<uint8_t> rom (0x2000, 0);
		fillK053260Square (rom, 0x1000, 64, 1024);

		Stream stream;
		setK053260Voice (stream, 0, 0x0FFF, 1024, 2062, 0x7F);
		k053260Write (stream, 0, 0x2A, 0x01);		// loop voice 0
		k053260Key (stream, 10, 0x01);
		k053260Key (stream, 8000, 0x00);

		const auto notes = runK053260 (stream, 20000, 3579545, rom);

		check (notes.size() == 1 && distance (notes[0].endSample, 8000) <= 64,
			   "a looping voice runs past its length and only a key-off stops it");
	}

	/** Silence is not a note: no volume, a pan of 0, a pitch of 0 and a length of 0 each leave the
		voice with nothing to play, and the control register's sound bit gates the whole chip. */
	void testK053260SilentVoiceIsNoNote (void)
	{
		std::vector<uint8_t> rom (0x2000, 0);
		fillK053260Square (rom, 0x1000, 64, 1024);

		Stream quiet;
		setK053260Voice (quiet, 0, 0x0FFF, 1024, 2062, 0x00);
		k053260Key (quiet, 10, 0x01);
		check (runK053260 (quiet, 20000, 3579545, rom).empty(), "a voice at zero volume is not a note");

		Stream unplugged;
		setK053260Voice (unplugged, 0, 0x0FFF, 1024, 2062, 0x7F);
		k053260Write (unplugged, 0, 0x2C, 0x20);		// voice 0 pan 0, voice 1 centre
		k053260Key (unplugged, 10, 0x01);
		check (runK053260 (unplugged, 20000, 3579545, rom).empty(), "a voice panned out is silent");

		Stream noPitch;
		setK053260Voice (noPitch, 0, 0x0FFF, 1024, 0x0000, 0x7F);
		k053260Key (noPitch, 10, 0x01);
		check (runK053260 (noPitch, 20000, 3579545, rom).empty(), "a pitch of 0 never fetches a byte");

		Stream noLength;
		setK053260Voice (noLength, 0, 0x0FFF, 0, 2062, 0x7F);
		k053260Key (noLength, 10, 0x01);
		check (runK053260 (noLength, 20000, 3579545, rom).empty(), "a length of 0 has no sample");

		Stream noSound;
		setK053260Voice (noSound, 0, 0x0FFF, 1024, 2062, 0x7F);
		k053260Write (noSound, 0, 0x2F, 0x04);		// control: sound output off
		k053260Key (noSound, 10, 0x01);
		check (runK053260 (noSound, 20000, 3579545, rom).empty(),
			   "the control register's sound bit gates the chip, as the core does");
	}

	/** A drum has no cycle to measure - a kick sweeps, a snare is noise - and reporting a pitch for
		it would make a DAW play a tone. It comes out as the C4 trigger with the drum family, which
		is what the four shared voices need on these boards. */
	void testK053260PercussionIsATrigger (void)
	{
		std::vector<uint8_t> rom (0x2000, 0);
		uint32_t seed = 987654321u;
		for (int i = 0; i < 1024; ++i)
		{
			seed = seed * 1103515245u + 12345u;
			rom[0x1000 + (std::size_t) i] = (uint8_t) (seed >> 16);
		}

		Stream stream;
		setK053260Voice (stream, 0, 0x0FFF, 1024, 2062, 0x7F);
		k053260Key (stream, 10, 0x01);

		const auto notes = runK053260 (stream, 20000, 3579545, rom);

		check (notes.size() == 1, "a percussion voice keyed on is one hit");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 60, "a sample with no period is the C4 trigger, not a pitch");
		check (notes[0].isDrum, "and it is marked as a drum");
		check (notes[0].channelKind == toybox::chips::ChannelKind::adpcmDrum,
			   "its family says the pitch is not real");
	}

	/** A drum's bytes can repeat at a tiny lag - an alternating byte pair every two samples - and at
		this chip's rates that "period" reads as several kilohertz. Nothing on these boards is written
		up there, so a measured pitch above C8 (108) is a measurement artifact and the hit stays a
		trigger; a real note below the ceiling is unaffected. */
	void testK053260UnmusicalPeriodIsATrigger (void)
	{
		std::vector<uint8_t> rom (0x2000, 0);
		fillK053260Square (rom, 0x1000, 8, 1024);

		Stream fast;
		setK053260Voice (fast, 0, 0x0FFF, 1024, 3000, 0x7F);		// 40965 bytes/s over 8 = 5.1 kHz
		k053260Key (fast, 10, 0x01);

		const auto notes = runK053260 (fast, 20000, 3579545, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 60 && notes[0].isDrum,
			   "a period that lands above C8 is a drum hit, not a 5 kHz note");
	}

	/** KADPCM is a stream of deltas: the nibbles are integrated before the period is measured, and
		low nibble first. Sixteen nibbles of +1 then -1 make a triangle, so 128 nibbles hold eight
		cycles and a pitch of 516 (7046 nibbles a second) is A4 again. */
	void testK053260KadpcmIsMeasured (void)
	{
		std::vector<uint8_t> rom (0x2000, 0);
		const uint8_t pattern[8] = { 0x11, 0x11, 0x11, 0x11, 0xFF, 0xFF, 0xFF, 0xFF };
		for (std::size_t i = 0; i < 64; ++i)
		{
			rom[0x1000 + i] = pattern[i % 8];
		}

		Stream stream;
		setK053260Voice (stream, 0, 0x0FFF, 64, 516, 0x7F);
		k053260Write (stream, 0, 0x2A, 0x10);		// voice 0: KADPCM
		k053260Key (stream, 10, 0x01);

		const auto notes = runK053260 (stream, 20000, 3579545, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "a decoded KADPCM triangle of sixteen nibbles at 7046 a second is A4");
	}

	/** Four voices, and the last one lives at offset 0x20 with its pan in the second pan register. */
	void testK053260Voices (void)
	{
		toybox::chips::K053260Decoder decoder;
		check (decoder.channelCount() == 4, "the K053260 has four voices");

		std::vector<uint8_t> rom (0x2000, 0);
		fillK053260Square (rom, 0x1000, 64, 1024);

		Stream stream;
		setK053260Voice (stream, 3, 0x0FFF, 1024, 2062, 0x7F);
		k053260Key (stream, 10, 0x08);

		const auto notes = runK053260 (stream, 20000, 3579545, rom);

		check (notes.size() == 1 && notes[0].logicalChannel == 3,
			   "offset 0x20 with key mask bit 3 is voice 3, at A4");
	}

	/** The K053260's KADPCM, which no song here starts.

		Built from registers rather than from a file, because there is no file: `0x2A`'s high nibble
		is never set in the only K053260 song in `test_file`, and neither are its loop bits.

		What can be checked is the one thing that separates this format from the K054539's: index 8 of
		the table is -128 here and 0 there. A nibble of 8 has to move the level, and with the wrong
		table it would hold it - a sample that stays flat, which is exactly the failure that was
		reported on the other chip.
	*/
	void testK053260Kadpcm (void)
	{
		using namespace toybox;

		std::printf ("  the K053260's KADPCM\n");

		midi::SongIr ir;

		midi::ChipSlot slot;
		slot.kind = midi::ChipKind::k053260;
		slot.clockHz = 3579545;
		ir.chips.push_back (slot);

		std::vector<uint8_t> rom (0x1000, 0);

		// The core's first fetch is the byte after the start address, so the data begins at 0x101.
		rom[0x101] = 0x88;			// two nibbles of 8: two full downward steps
		rom[0x102] = 0x00;

		midi::RomBlock block;
		block.memoryType = 0x8E;
		block.romSize = (uint32_t) rom.size ();
		block.romOffset = 0;
		block.data = rom.data ();
		block.size = rom.size ();
		ir.roms.push_back (block);

		const auto write = [&ir] (uint8_t offset, uint16_t value)
		{
			RegisterWrite w;
			w.deviceId = 0;
			w.port = 0;
			w.reg = offset;
			w.value = value;
			ir.writes.push_back (w);
		};

		write (0x08, 0x00);
		write (0x09, 0x0F);			// pitch 0x0F00
		write (0x0A, 0x04);			// length four bytes: eight nibbles
		write (0x0B, 0x00);
		write (0x0C, 0x00);
		write (0x0D, 0x01);			// start 0x0100, so the data is at 0x0101
		write (0x0E, 0x00);
		write (0x2A, 0x10);			// KADPCM, voice 0
		write (0x28, 0x01);			// key on

		const auto samples = backends::libvgm::collectK053260Samples (ir);

		check (samples.size () == 1, "a KADPCM voice is exported rather than skipped");
		check (! samples.empty () && samples[0].values.size () == 8,
			   "two levels per byte, as the format does");

		check (! samples.empty () && samples[0].values[1] < 0.0f,
			   "and its table's -128 moves the level, where the K054539's 0 would hold it");
	}

	/** What the export finds in a K053260 song.

		The first chip whose length is a register rather than an end address, and the first whose
		start is off by one: the core fetches the byte *after* the start address, so a correct-looking
		export of a wrong region is one byte away from this one.
	*/
	void testK053260SampleCollection (void)
	{
		using namespace toybox;

		std::printf ("  the K053260's sample list\n");

		midi::SongIr ir;

		midi::ChipSlot slot;
		slot.kind = midi::ChipKind::k053260;
		slot.clockHz = 3579545;
		ir.chips.push_back (slot);

		std::vector<uint8_t> rom (0x1000, 0);

		// A ramp rather than a constant, so a one-byte shift shows up as a different first value
		// instead of the same picture with different words describing it.
		for (int i = 0; i < 64; ++i)
		{
			rom[0x100 + (std::size_t) i] = (uint8_t) (0x10 + i);
		}

		midi::RomBlock block;
		block.memoryType = 0x8E;
		block.romSize = (uint32_t) rom.size ();
		block.romOffset = 0;
		block.data = rom.data ();
		block.size = rom.size ();
		ir.roms.push_back (block);

		const auto write = [&ir] (uint8_t offset, uint16_t value)
		{
			RegisterWrite w;
			w.deviceId = 0;
			w.port = 0;
			w.reg = offset;
			w.value = value;
			ir.writes.push_back (w);
		};

		// voice 0: pitch 0x0F00 (the register keeps twelve bits), length 32, start 0x0100
		write (0x08, 0x00);
		write (0x09, 0x0F);
		write (0x0A, 0x20);
		write (0x0B, 0x00);
		write (0x0C, 0x00);
		write (0x0D, 0x01);
		write (0x0E, 0x00);
		write (0x0F, 0x70);
		write (0x28, 0x01);			// key-on mask: voice 0

		const auto samples = backends::libvgm::collectK053260Samples (ir);

		check (samples.size () == 1, "the key-on mask names one sample");
		check (! samples.empty () && samples[0].values.size () == 32,
			   "of the length the register asks for");

		// 0x101, not 0x100: the core's first fetch is the byte after the start address.
		check (! samples.empty ()
				   && std::abs (samples[0].values[0] - (float) (int8_t) 0x11 / 128.0f) < 0.001f,
			   "read from one byte past the start address");

		// 0x0F00 * 3579545 / 262144 = 52433.
		check (! samples.empty () && std::abs (samples[0].rate - 52433.0) < 5.0,
			   "at the rate its pitch register asks for");

		// The drivers write the same mask once per voice, so the second write has no rising edge.
		write (0x28, 0x01);
		check (backends::libvgm::collectK053260Samples (ir).size () == 1,
			   "and the same mask written again starts nothing new");

		// KADPCM is exported too, through its own table rather than this one - the negative case
		// (that the two tables are not interchangeable) lives in `testK053260Kadpcm`.
		ir.writes.clear ();
		write (0x08, 0x00);
		write (0x09, 0x0F);			// pitch, which a voice needs before it counts
		write (0x0A, 0x20);
		write (0x0B, 0x00);
		write (0x0C, 0x00);
		write (0x0D, 0x01);
		write (0x0E, 0x00);
		write (0x2A, 0x10);			// KADPCM, voice 0
		write (0x28, 0x01);

		check (backends::libvgm::collectK053260Samples (ir).size () == 1,
			   "and a KADPCM voice is exported rather than skipped");
	}
}

void runK053260Tests (void)
{
	testK053260Kadpcm ();
	testK053260SampleCollection ();
	testK053260Note ();
	testK053260KeyOnIsARisingEdge ();
	testK053260LengthSetsTheDuration ();
	testK053260LoopRunsUntilKeyOff ();
	testK053260SilentVoiceIsNoNote ();
	testK053260PercussionIsATrigger ();
	testK053260UnmusicalPeriodIsATrigger ();
	testK053260KadpcmIsMeasured ();
	testK053260Voices ();
}
