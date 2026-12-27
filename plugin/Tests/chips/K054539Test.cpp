// K054539: pitch, volume attenuation, marker-ended samples and the sample collector.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "backends/libvgm/K054539Samples.h"
#include "chips/K054539Decoder.h"
#include "midi/SongIr.h"

namespace
{
	using namespace toybox::chip_test;

	// --- K054539: an attenuating volume and a sample that ends on a marker ------------------------

	std::vector<NoteEvent> runK054539 (const Stream& stream, uint32_t totalSamples,
									   uint32_t clock = 18432000,
									   const std::vector<uint8_t>& rom = {})
	{
		toybox::chips::K054539Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		if (! rom.empty())
		{
			decoder.setRom (rom);
		}

		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** The chip is addressed with sixteen bits (0xD3), so the high byte of the offset travels in
		the write's port - and its key-on/key-off registers (0x214/0x215) are not channel indices. */
	void k054539Write (Stream& stream, uint32_t time, uint16_t offset, uint8_t value)
	{
		RegisterWrite write;
		write.port = (uint8_t) ((offset >> 8) & 0xFF);
		write.reg = (uint8_t) (offset & 0xFF);
		write.value = value;
		write.sampleTime = time;
		stream.writes.push_back (write);
	}

	const uint8_t k054539Type8 = 0x00;
	const uint8_t k054539Type16 = 0x04;
	const uint8_t k054539Type4 = 0x08;

	/** One voice: output on, format, no loop, pitch, volume, pan centre and the start address. */
	void setK054539Voice (Stream& stream, int channel, uint32_t start, uint8_t type,
						  uint32_t pitch, uint8_t volume)
	{
		const uint16_t base = (uint16_t) (channel * 0x20);
		k054539Write (stream, 0, 0x22F, 0x01);		// control: PCM output enabled
		k054539Write (stream, 0, (uint16_t) (0x200 + 2 * channel), type);
		k054539Write (stream, 0, (uint16_t) (0x201 + 2 * channel), 0x00);		// no loop
		k054539Write (stream, 0, (uint16_t) (base + 0x00), (uint8_t) (pitch & 0xFF));
		k054539Write (stream, 0, (uint16_t) (base + 0x01), (uint8_t) ((pitch >> 8) & 0xFF));
		k054539Write (stream, 0, (uint16_t) (base + 0x02), (uint8_t) ((pitch >> 16) & 0xFF));
		k054539Write (stream, 0, (uint16_t) (base + 0x03), volume);
		k054539Write (stream, 0, (uint16_t) (base + 0x05), 0x10);				// pan centre
		k054539Write (stream, 0, (uint16_t) (base + 0x08), 0x00);
		k054539Write (stream, 0, (uint16_t) (base + 0x09), 0x00);
		k054539Write (stream, 0, (uint16_t) (base + 0x0A), 0x00);
		k054539Write (stream, 0, (uint16_t) (base + 0x0C), (uint8_t) (start & 0xFF));
		k054539Write (stream, 0, (uint16_t) (base + 0x0D), (uint8_t) ((start >> 8) & 0xFF));
		k054539Write (stream, 0, (uint16_t) (base + 0x0E), (uint8_t) ((start >> 16) & 0xFF));
	}

	/** Key on (0x214) or off (0x215) by bit mask. */
	void k054539Key (Stream& stream, uint32_t time, uint16_t offset, uint8_t mask)
	{
		k054539Write (stream, time, offset, mask);
	}

	/** `bytes` of a two-level 8-bit waveform at `offset`, one cycle every `period` bytes. */
	void fillK054539Square (std::vector<uint8_t>& rom, std::size_t offset, int period,
							std::size_t bytes)
	{
		for (std::size_t i = 0; i < bytes; ++i)
		{
			const bool high = (i % (std::size_t) period) < (std::size_t) period / 2;
			rom[offset + i] = high ? 0x50 : 0xB0;
		}
	}

	/** 440 Hz needs 56320 units a second over a 128-byte cycle; at 18.432 MHz the pitch for that
		is 76896 (one unit per output sample is 0x10000). */
	constexpr uint32_t kK054539PitchA4 = 76896;

	/** A non-looping voice ends where the sample's marker byte sits, not at a length register: the
		core keys off when it fetches 0x80. 2048 bytes at 56320 a second is 36 ms. */
	void testK054539Note (void)
	{
		std::vector<uint8_t> rom (0x4000, 0);
		fillK054539Square (rom, 0x1000, 128, 2048);
		rom[0x1000 + 2048] = 0x80;		// the end marker

		Stream stream;
		setK054539Voice (stream, 0, 0x1000, k054539Type8, kK054539PitchA4, 0x00);
		k054539Key (stream, 10, 0x214, 0x01);

		const auto notes = runK054539 (stream, 20000, 18432000, rom);

		check (notes.size() == 1, "a K054539 key-on is one note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "a 128-byte cycle at 56320 units a second is A4");
		check (notes[0].logicalChannel == 0, "K054539 voice 0 is its own track");
		check (! notes[0].isDrum, "a sample with a period is melodic");
		check (notes[0].velocity == 127, "a volume register of 0 is full scale");
		check (distance (notes[0].endSample, 1614) <= 64,
			   "2048 bytes at 56320 a second is 36 ms, ended by the marker alone");
	}

	/** Half the sample, half the note - and the marker has to be in the ROM for that to work. */
	void testK054539MarkerSetsTheLength (void)
	{
		std::vector<uint8_t> rom (0x4000, 0);
		fillK054539Square (rom, 0x1000, 128, 2048);
		rom[0x1000 + 512] = 0x80;

		Stream stream;
		setK054539Voice (stream, 0, 0x1000, k054539Type8, kK054539PitchA4, 0x00);
		k054539Key (stream, 10, 0x214, 0x01);

		const auto notes = runK054539 (stream, 20000, 18432000, rom);

		check (notes.size() == 1 && distance (notes[0].endSample, 411) <= 64,
			   "512 bytes at 56320 a second is 9 ms");
	}

	/** The volume register attenuates: 0x40 is -36 dB, which the extractor hears as silence, and
		0x20 is quiet rather than loud. A decoder that read it as a level would invert both. */
	void testK054539VolumeAttenuates (void)
	{
		std::vector<uint8_t> rom (0x4000, 0);
		fillK054539Square (rom, 0x1000, 128, 2048);
		rom[0x1000 + 2048] = 0x80;

		Stream quiet;
		setK054539Voice (quiet, 0, 0x1000, k054539Type8, kK054539PitchA4, 0x20);
		k054539Key (quiet, 10, 0x214, 0x01);

		const auto quietNotes = runK054539 (quiet, 20000, 18432000, rom);
		check (quietNotes.size() == 1 && quietNotes[0].velocity == 17,
			   "-18 dB is a quiet note, not a loud one");

		Stream silent;
		setK054539Voice (silent, 0, 0x1000, k054539Type8, kK054539PitchA4, 0x40);
		k054539Key (silent, 10, 0x214, 0x01);

		check (runK054539 (silent, 20000, 18432000, rom).empty(),
			   "-36 dB is silence for a note");
	}

	/** With the loop bit the marker jumps to the loop address instead of stopping, so only the
		key-off register (0x215) ends the note. */
	void testK054539LoopRunsUntilKeyOff (void)
	{
		std::vector<uint8_t> rom (0x4000, 0);
		fillK054539Square (rom, 0x1000, 128, 2048);
		rom[0x1000 + 2048] = 0x80;

		Stream stream;
		setK054539Voice (stream, 0, 0x1000, k054539Type8, kK054539PitchA4, 0x00);
		k054539Write (stream, 0, 0x201, 0x01);		// loop voice 0
		k054539Key (stream, 10, 0x214, 0x01);
		k054539Key (stream, 8000, 0x215, 0x01);

		const auto notes = runK054539 (stream, 20000, 18432000, rom);

		check (notes.size() == 1 && distance (notes[0].endSample, 8000) <= 64,
			   "a looping voice runs past its marker and only a key-off stops it");
	}

	/** The control register's PCM bit gates the chip, and a pitch of zero never steps. */
	void testK054539SilentVoiceIsNoNote (void)
	{
		std::vector<uint8_t> rom (0x4000, 0);
		fillK054539Square (rom, 0x1000, 128, 2048);
		rom[0x1000 + 2048] = 0x80;

		Stream noOutput;
		setK054539Voice (noOutput, 0, 0x1000, k054539Type8, kK054539PitchA4, 0x00);
		k054539Write (noOutput, 0, 0x22F, 0x00);		// PCM output off
		k054539Key (noOutput, 10, 0x214, 0x01);
		check (runK054539 (noOutput, 20000, 18432000, rom).empty(),
			   "the control register's PCM bit gates the chip, as the core does");

		Stream noPitch;
		setK054539Voice (noPitch, 0, 0x1000, k054539Type8, 0, 0x00);
		k054539Key (noPitch, 10, 0x214, 0x01);
		check (runK054539 (noPitch, 20000, 18432000, rom).empty(),
			   "a pitch of 0 never fetches a unit");
	}

	/** 16-bit PCM is little-endian pairs, and its marker is the word 0x8000 - a sample that stops
		on a byte 0x80 inside a word would end in the wrong place. */
	void testK054539SixteenBitPcm (void)
	{
		std::vector<uint8_t> rom (0x4000, 0);
		for (int i = 0; i < 64 * 8; ++i)		// 8 cycles of 64 16-bit samples
		{
			const bool high = (i % 64) < 32;
			const uint16_t value = high ? 0x5000 : 0xB000;
			rom[0x1000 + (std::size_t) i * 2] = (uint8_t) (value & 0xFF);
			rom[0x1000 + (std::size_t) i * 2 + 1] = (uint8_t) (value >> 8);
		}
		rom[0x1000 + 512 * 2] = 0x00;				// the marker 0x8000
		rom[0x1000 + 512 * 2 + 1] = 0x80;

		Stream stream;
		// 440 Hz over 64 words is 28160 units a second: pitch 38448
		setK054539Voice (stream, 0, 0x1000, k054539Type16, 38448, 0x00);
		k054539Key (stream, 10, 0x214, 0x01);

		const auto notes = runK054539 (stream, 20000, 18432000, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "a 64-word cycle at 28160 words a second is A4");
	}

	/** 4-bit DPCM: the nibbles are deltas, so the cycle only appears after the running sum - and
		the byte 0x88 is the marker, whatever its nibbles would mean. */
	void testK054539FourBitDpcm (void)
	{
		std::vector<uint8_t> rom (0x4000, 0);
		uint8_t triangle[16];
		for (int i = 0; i < 8; ++i)
		{
			triangle[i] = 0x11;			// sixteen nibbles of +1
			triangle[i + 8] = 0xFF;		// then sixteen of -1: one 32-nibble cycle
		}

		for (std::size_t i = 0; i < 128; ++i)
		{
			rom[0x1000 + i] = triangle[i % 16];		// four cycles
		}
		rom[0x1000 + 128] = 0x88;

		Stream stream;
		// 440 Hz over 32 nibbles is 14080 nibbles a second: pitch 19224
		setK054539Voice (stream, 0, 0x1000, k054539Type4, 19224, 0x00);
		k054539Key (stream, 10, 0x214, 0x01);

		const auto notes = runK054539 (stream, 20000, 18432000, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "a decoded 32-nibble DPCM cycle at 14080 a second is A4");
	}

	/** A drum's attack is smooth: the correlation stays high at every short lag, and the shortest
		lag then wins by being smooth rather than by being a period. These are the first bytes of
		the kick drum in test_file/K054539 (X-Men, "Please.. Rescue The Professor"): the measurement
		used to call it "eight samples", i.e. 2.6 kHz at the pitch the driver uses, and every hit
		became a melodic note an octave below C8. `estimateCycleLength()` now requires the
		correlation to fall away before the peak it picks, which is what makes this a trigger. */
	void testK054539SmoothAttackIsADrum (void)
	{
		const uint8_t drum[96] = {
			0x06, 0x0A, 0x0A, 0x0D, 0x10, 0x13, 0x15, 0x18, 0x1C, 0x21, 0x26, 0x2C,
			0x32, 0x38, 0x3E, 0x43, 0x4A, 0x52, 0x59, 0x60, 0x66, 0x6B, 0x6D, 0x6F,
			0x6E, 0x6F, 0x73, 0x76, 0x78, 0x77, 0x76, 0x71, 0x6F, 0x6D, 0x67, 0x5F,
			0x5C, 0x5D, 0x5F, 0x58, 0x4F, 0x4A, 0x4D, 0x51, 0x4E, 0x48, 0x41, 0x40,
			0x43, 0x45, 0x3F, 0x36, 0x2E, 0x2A, 0x29, 0x26, 0x21, 0x1D, 0x1E, 0x1D,
			0x18, 0x0E, 0x06, 0x01, 0x00, 0xFD, 0xF7, 0xEF, 0xE6, 0xDE, 0xDA, 0xDA,
			0xD9, 0xD8, 0xD7, 0xD4, 0xCE, 0xC9, 0xC9, 0xC9, 0xC9, 0xC8, 0xBE, 0xB5,
			0xBA, 0xC0, 0xBE, 0xBB, 0xB8, 0xBA, 0xBD, 0xBD, 0xB8, 0xB3, 0xB3, 0xB4
		};

		std::vector<uint8_t> rom (0x4000, 0);
		for (std::size_t i = 0; i < sizeof (drum); ++i)
		{
			rom[0x1000 + i] = drum[i];
		}
		rom[0x1000 + sizeof (drum)] = 0x80;

		Stream stream;
		// the pitch the X-Men driver uses: 21096 units a second
		setK054539Voice (stream, 0, 0x1000, k054539Type8, 28803, 0x00);
		k054539Key (stream, 10, 0x214, 0x01);

		const auto notes = runK054539 (stream, 20000, 18432000, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 60 && notes[0].isDrum,
			   "a smooth attack is a drum hit, not the 2.6 kHz its smoothness suggests");

		// The 80 ms drum gate follows the stream's time base rather than a fixed 3528 ticks: at
		// S98 v1's 100 Hz it is 8 ticks after the key-on at tick 10, not 35 seconds.
		toybox::chips::K054539Decoder fast;
		fast.reset (toybox::chips::ChipConfig { 18432000, 100.0 });
		fast.setRom (rom);
		const auto performance = toybox::chips::extractPerformance (fast, stream.writes, 400, 100.0);
		check (performance.notes.size () == 1 && performance.notes[0].isDrum,
			   "the drum is still a drum on a 100 Hz grid");
		check (performance.notes.size () == 1 && performance.notes[0].startSample == 10
			   && performance.notes[0].endSample == 18,
			   "and its 80 ms drum gate is 8 ticks at 100 Hz");
	}

	/** Retriggering a voice at the same pitch is a new note: the gate never dropped and the pitch
		never moved, so only the key-on counter can say so. Without it a drum or bass line that
		repeats a note collapses into one long note - the X-Men stage theme in test_file/K054539
		came out as a single note per track over 82 seconds. */
	void testK054539RetriggerIsANewNote (void)
	{
		std::vector<uint8_t> rom (0x4000, 0);
		fillK054539Square (rom, 0x1000, 128, 2048);
		rom[0x1000 + 2048] = 0x80;

		Stream stream;
		setK054539Voice (stream, 0, 0x1000, k054539Type8, kK054539PitchA4, 0x00);
		k054539Key (stream, 10, 0x214, 0x01);
		k054539Key (stream, 3000, 0x214, 0x01);		// same voice, same pitch, no key-off
		k054539Key (stream, 6000, 0x215, 0x01);

		const auto notes = runK054539 (stream, 20000, 18432000, rom);

		check (notes.size() == 2, "a retrigger at the same pitch is a second note");
		if (notes.size() == 2)
		{
			check (distance (notes[1].startSample, 3000) <= 64,
				   "the second note starts at the second key-on");
		}
	}

	/** Eight voices: the last one's registers start at 0xE0 and its key bit is bit 7. */
	void testK054539Voices (void)
	{
		toybox::chips::K054539Decoder decoder;
		check (decoder.channelCount() == 8, "the K054539 has eight voices");

		std::vector<uint8_t> rom (0x4000, 0);
		fillK054539Square (rom, 0x1000, 128, 2048);
		rom[0x1000 + 2048] = 0x80;

		Stream stream;
		setK054539Voice (stream, 7, 0x1000, k054539Type8, kK054539PitchA4, 0x00);
		k054539Key (stream, 10, 0x214, 0x80);

		const auto notes = runK054539 (stream, 20000, 18432000, rom);

		check (notes.size() == 1 && notes[0].logicalChannel == 7,
			   "offset 0xE0 with key bit 7 is voice 7, at A4");
	}

	/** What the export finds in a K054539 song.

		The fourth way these chips name a sample: no length and no end address, a marker instead. The
		scan is exact because the ROM is here - but `0x80` is also a legal data value, so a sample
		whose data happens to contain it ends early, on the hardware too. That is the format, not a
		bug in the scan.
	*/
	void testK054539SampleCollection (void)
	{
		using namespace toybox;

		std::printf ("  the K054539's sample list\n");

		midi::SongIr ir;

		midi::ChipSlot slot;
		slot.kind = midi::ChipKind::k054539;
		slot.clockHz = 18432000;
		ir.chips.push_back (slot);

		std::vector<uint8_t> rom (0x1000, 0);

		// Eight-bit at 0x100: sixteen levels, then the marker.
		for (int i = 0; i < 16; ++i)
		{
			rom[0x100 + (std::size_t) i] = (uint8_t) (0x10 + i);
		}
		rom[0x110] = 0x80;

		// Sixteen-bit at 0x200: eight words, then 0x8000 little endian.
		for (int i = 0; i < 8; ++i)
		{
			rom[0x200 + (std::size_t) i * 2] = (uint8_t) (0x10 + i);
			rom[0x201 + (std::size_t) i * 2] = 0x01;
		}
		rom[0x210] = 0x00;
		rom[0x211] = 0x80;

		midi::RomBlock block;
		block.memoryType = 0x8C;
		block.romSize = (uint32_t) rom.size ();
		block.romOffset = 0;
		block.data = rom.data ();
		block.size = rom.size ();
		ir.roms.push_back (block);

		const auto write = [&ir] (uint16_t offset, uint16_t value)
		{
			RegisterWrite w;
			w.deviceId = 0;
			w.port = (uint8_t) ((offset >> 8) & 0x7F);
			w.reg = (uint8_t) (offset & 0xFF);
			w.value = value;
			ir.writes.push_back (w);
		};

		// voice 0: eight-bit, pitch 0x010000 (one unit per output sample), start 0x000100
		write (0x00, 0x00);
		write (0x01, 0x00);
		write (0x02, 0x01);
		write (0x0C, 0x00);
		write (0x0D, 0x01);
		write (0x0E, 0x00);
		write (0x200, 0x00);		// type: eight-bit
		write (0x214, 0x01);		// key-on: voice 0

		const auto samples = backends::libvgm::collectK054539Samples (ir);

		check (samples.size () == 1, "the key-on mask names one sample");
		check (! samples.empty () && samples[0].values.size () == 16,
			   "of the length up to its end marker");

		// 0x010000 / 65536 = one unit per output sample, at 18432000 / 384.
		check (! samples.empty () && std::abs (samples[0].rate - 48000.0) < 5.0,
			   "at the rate its pitch register asks for");

		// The same mask written again has no rising edge.
		write (0x214, 0x01);
		check (backends::libvgm::collectK054539Samples (ir).size () == 1,
			   "and the same mask written again starts nothing new");

		// voice 1: sixteen-bit at 0x000200, which the scan must walk two bytes at a time.
		ir.writes.clear ();
		write (0x20, 0x00);
		write (0x21, 0x00);
		write (0x22, 0x01);
		write (0x2C, 0x00);
		write (0x2D, 0x02);
		write (0x2E, 0x00);
		write (0x202, 0x04);		// type: sixteen-bit
		write (0x214, 0x02);		// key-on: voice 1

		const auto wide = backends::libvgm::collectK054539Samples (ir);

		check (! wide.empty () && wide[0].values.size () == 8,
			   "and a sixteen-bit voice is scanned in words, not bytes");

		// Four-bit DPCM at 0x000300: eight bytes of nibbles, then the 0x88 marker.
		for (int i = 0; i < 8; ++i)
		{
			rom[0x300 + (std::size_t) i] = 0x12;
		}
		rom[0x308] = 0x88;

		ir.writes.clear ();
		write (0x00, 0x00);
		write (0x01, 0x00);
		write (0x02, 0x01);			// pitch, which a voice needs before it counts
		write (0x0C, 0x00);
		write (0x0D, 0x03);
		write (0x0E, 0x00);
		write (0x200, 0x08);		// type: four-bit
		write (0x214, 0x01);

		const auto narrow = backends::libvgm::collectK054539Samples (ir);

		check (! narrow.empty () && narrow[0].values.size () == 16,
			   "and a four-bit voice expands to two levels per byte");

		// The running sum is normalised to its own peak. Dividing it by the sixteen-bit full scale
		// instead left every four-bit voice flat against the centre line - drawn, but with nothing
		// scaled to be seen, which is what the drum rows were reported as.
		float peak = 0.0f;

		for (const float level : narrow.empty () ? std::vector<float> () : narrow[0].values)
		{
			peak = (std::max) (peak, std::abs (level));
		}

		check (peak > 0.9f, "normalised to its own peak, so the row has a shape");
	}
}

void runK054539Tests (void)
{
	testK054539SampleCollection ();
	testK054539Note ();
	testK054539MarkerSetsTheLength ();
	testK054539VolumeAttenuates ();
	testK054539LoopRunsUntilKeyOff ();
	testK054539SilentVoiceIsNoNote ();
	testK054539SixteenBitPcm ();
	testK054539FourBitDpcm ();
	testK054539SmoothAttackIsADrum ();
	testK054539RetriggerIsANewNote ();
	testK054539Voices ();
}
