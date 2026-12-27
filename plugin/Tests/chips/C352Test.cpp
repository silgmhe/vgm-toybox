// C352: 16-bit registers, execute-write key-on and the sample collector.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "backends/libvgm/C352Samples.h"
#include "chips/C352Decoder.h"
#include "midi/SongIr.h"

namespace
{
	using namespace toybox::chip_test;

	// --- C352: a playback rate behind an explicit key-on write -----------------------------------

	constexpr uint16_t kC352KeyOn = 0x4000;
	constexpr uint16_t kC352KeyOff = 0x2000;
	constexpr uint16_t kC352Loop = 0x0002;

	std::vector<NoteEvent> runC352 (const Stream& stream, uint32_t totalSamples,
									uint32_t clock = 12288000,
									const std::vector<uint8_t>& rom = {})
	{
		toybox::chips::C352Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		if (! rom.empty())
		{
			decoder.setRom (rom);
		}

		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** One C352 register write: the VGM's 0xE1 carries a 16-bit big-endian offset and a 16-bit
		big-endian value, so the offset's high byte goes in `port` and the value is one 16-bit word. */
	void c352Write (Stream& stream, uint32_t time, uint16_t offset, uint16_t value)
	{
		RegisterWrite write;
		write.port = (uint8_t) ((offset >> 8) & 0x7F);
		write.reg = (uint8_t) (offset & 0xFF);
		write.value = value;
		write.sampleTime = time;
		stream.writes.push_back (write);
	}

	/** Volume on all four outputs, a sample from `start` to `end`, the loop register, the frequency
		and the flags - everything but the execute write, which is what actually keys the voice on. */
	void setC352Voice (Stream& stream, int voice, uint16_t start, uint16_t end,
					   uint16_t loop, uint16_t frequency, uint16_t flags)
	{
		const uint16_t base = (uint16_t) (voice * 8);
		c352Write (stream, 0, (uint16_t) (base + 0), 0xFFFF);		// front left/right
		c352Write (stream, 0, (uint16_t) (base + 1), 0xFFFF);		// rear left/right
		c352Write (stream, 0, (uint16_t) (base + 2), frequency);
		c352Write (stream, 0, (uint16_t) (base + 4), 0x0000);		// bank 0
		c352Write (stream, 0, (uint16_t) (base + 5), start);
		c352Write (stream, 0, (uint16_t) (base + 6), end);
		c352Write (stream, 0, (uint16_t) (base + 7), loop);
		c352Write (stream, 0, (uint16_t) (base + 3), flags);
	}

	/** The execute write at offset 0x202: it starts every voice whose flag register asks for it. */
	void c352Execute (Stream& stream, uint32_t time)
	{
		c352Write (stream, time, 0x0202, 0x0000);
	}

	/** `bytes` of a two-level waveform at `offset`, one cycle every `period` bytes. */
	void fillC352Square (std::vector<uint8_t>& rom, std::size_t offset, int period,
						 std::size_t bytes)
	{
		for (std::size_t i = 0; i < bytes; ++i)
		{
			const bool high = (i % (std::size_t) period) < (std::size_t) period / 2;
			rom[offset + i] = high ? 0x50 : 0xB0;		// +80 / -80 as signed 8-bit PCM
		}
	}

	/** The frequency that plays 28160 bytes a second at 12.288 MHz: the rate a 64-byte cycle turns
		into 440 Hz. It is the rate the root-rate tests use, so their notes land where the root
		puts them rather than on a rounding step. */
	constexpr uint16_t kC352Rate28160 = 43254;

	/** At 12.288 MHz the frequency register is a rate of `frequency * 12288000 / 18874368` bytes a
		second, and 0x8000 is exactly the chip's own rate (`clock / 576`) - middle C. The note also
		needs both bytes of the register to arrive: a decoder that kept only the low byte would read
		zero and stay silent, and one that read the execute write as offset 0x02 would clear it. */
	void testC352Note (void)
	{
		Stream stream;
		setC352Voice (stream, 0, 0x0000, 0x0F00, 0x0000, 0x8000, kC352KeyOn);
		c352Execute (stream, 10);

		const auto notes = runC352 (stream, 20000);

		check (notes.size() == 1, "a C352 key-on is one note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 60, "0x8000 at 12.288 MHz is 21333 bytes a second, middle C");
		check (notes[0].logicalChannel == 0, "C352 voice 0 is its own track");
		check (! notes[0].isDrum, "a sampled voice is a melodic track");
		check (distance (notes[0].startSample, 10) <= 64, "the note starts at the execute write");
		check (distance (notes[0].endSample, 7948) <= 64,
			   "3840 bytes at 21333 a second is 180 ms, with no key-off written");
	}

	/** The flag write is not the key-on: the core only starts a voice when offset 0x202 is written,
		so a decoder that keyed on the flag would start every note a command early - and one that
		ignored 0x202 would never start any. */
	void testC352KeyOnIsTheExecuteWrite (void)
	{
		Stream stream;
		setC352Voice (stream, 0, 0x0000, 0x0F00, 0x0000, 0x8000, kC352KeyOn);

		check (runC352 (stream, 20000).empty(), "the key-on flag alone starts nothing");

		c352Execute (stream, 1000);
		const auto notes = runC352 (stream, 20000);

		check (notes.size() == 1 && distance (notes[0].startSample, 1000) <= 64,
			   "the execute write is where the note begins");
	}

	/** The length is the sample's own size: half the bytes, half the note. */
	void testC352EndAddressSetsTheLength (void)
	{
		Stream stream;
		setC352Voice (stream, 0, 0x0000, 0x0780, 0x0000, 0x8000, kC352KeyOn);
		c352Execute (stream, 10);

		const auto notes = runC352 (stream, 20000);

		check (notes.size() == 1 && distance (notes[0].endSample, 3979) <= 64,
			   "1920 bytes at 21333 a second is 90 ms");
	}

	/** With the loop bit the pointer jumps back to the loop address, so the end address never
		arrives and only the driver's key-off - its flag plus the execute write - stops the voice. */
	void testC352KeyOffEndsALoopingVoice (void)
	{
		Stream stream;
		setC352Voice (stream, 0, 0x0000, 0x0400, 0x0000, 0x8000, (uint16_t) (kC352KeyOn | kC352Loop));
		c352Execute (stream, 10);
		c352Write (stream, 8000, 0x0003, (uint16_t) (kC352KeyOff | kC352Loop));
		c352Execute (stream, 8000);

		const auto notes = runC352 (stream, 20000);

		check (notes.size() == 1 && distance (notes[0].endSample, 8000) <= 64,
			   "a looping voice runs past its end and only a key-off stops it");
	}

	/** Silence is not a note: zero on all four outputs attenuates the voice to nothing, and a
		frequency of zero never carries the counter over, so the core fetches no byte at all. */
	void testC352SilentVoiceIsNoNote (void)
	{
		Stream stream;
		c352Write (stream, 0, 0x0002, 0x8000);		// frequency, but the volumes stay 0
		c352Write (stream, 0, 0x0006, 0x0F00);
		c352Write (stream, 0, 0x0003, kC352KeyOn);
		c352Execute (stream, 10);

		check (runC352 (stream, 20000).empty(), "a voice at zero volume is not a note");

		Stream noFrequency;
		setC352Voice (noFrequency, 0, 0x0000, 0x0F00, 0x0000, 0x0000, kC352KeyOn);
		c352Execute (noFrequency, 10);

		check (runC352 (noFrequency, 20000).empty(), "a voice with no frequency is silent");
	}

	/** Every voice register is a whole word, and the two halves of one arrive in one command - so
		the volume pair and the frequency are only right when both bytes are used. The keyed bit
		here sits in the high half of the flag word, which a low-byte-only decoder would miss. */
	void testC352RegistersAreSixteenBits (void)
	{
		Stream stream;
		c352Write (stream, 0, 0x0000, 0xFF00);		// front left only: the high half of vol_f
		c352Write (stream, 0, 0x0001, 0x00FF);		// rear right only: the low half of vol_r
		c352Write (stream, 0, 0x0002, 0x8000);
		c352Write (stream, 0, 0x0006, 0x0F00);
		c352Write (stream, 0, 0x0003, kC352KeyOn);
		c352Execute (stream, 10);

		const auto notes = runC352 (stream, 20000);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 60,
			   "one output channel at full volume is a note, and the volume pairs are words");
	}

	/** With the ROM, the note is the sample's own pitch: 28160 bytes a second over a 64-byte cycle
		is 440 Hz, A4 - not the 65 the root rate claims for the same rate. */
	void testC352SamplePeriodIsTheNote (void)
	{
		std::vector<uint8_t> rom (0x2000, 0);
		fillC352Square (rom, 0x0000, 64, 2816);

		Stream stream;
		setC352Voice (stream, 0, 0x0000, 2816, 0x0000, kC352Rate28160, kC352KeyOn);
		c352Execute (stream, 10);

		const auto notes = runC352 (stream, 20000, 12288000, rom);

		check (notes.size() == 1, "one non-looping C352 voice is one note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "64 bytes a cycle at 28160 a second is 440 Hz, A4");
		// 28160 against the chip's own 12288000/576 = 21333 is +481 cents, so F4 - the absolute
		// A4 only appears once the sample's root (a 64-byte cycle, +420 cents) is added
		check (notes[0].note == 65 && distance (notes[0].transposeCents, 481) <= 3,
			   "L1 alone is F4 with +481 cents");
	}

	/** Without a ROM nothing can be measured, so the root rate still decides: 28160 bytes a second
		against the chip's own 21333 is a fourth up, MIDI 65. */
	void testC352WithoutRomKeepsTheRootRate (void)
	{
		Stream stream;
		setC352Voice (stream, 0, 0x0000, 2816, 0x0000, kC352Rate28160, kC352KeyOn);
		c352Execute (stream, 10);

		const auto notes = runC352 (stream, 20000);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 65,
			   "28160 bytes a second against the clock/576 root is F4 without a ROM");
	}

	/** A sample that never repeats - a drum, noise - must not get an invented pitch: its bytes
		correlate with nothing, so the root rate decides there too. */
	void testC352NoisySampleFallsBackToTheRootRate (void)
	{
		std::vector<uint8_t> rom (0x2000, 0);
		uint32_t seed = 12345u;
		for (int i = 0; i < 2816; ++i)
		{
			seed = seed * 1103515245u + 12345u;
			rom[0x0000 + (std::size_t) i] = (uint8_t) (seed >> 16);
		}

		Stream stream;
		setC352Voice (stream, 0, 0x0000, 2816, 0x0000, kC352Rate28160, kC352KeyOn);
		c352Execute (stream, 10);

		const auto notes = runC352 (stream, 20000, 12288000, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 65,
			   "a sample with no period keeps the root rate");
	}

	/** A sample address is `(bank << 16) | start`, and the core masks it with the ROM's size - so
		the same start offset in bank 1 is a different sample, 64 KB further in. A decoder that
		dropped the bank would measure the wrong waveforms and send the same note twice. */
	void testC352BankIsPartOfTheAddress (void)
	{
		std::vector<uint8_t> rom (0x20000, 0);
		fillC352Square (rom, 0x0000, 64, 2816);			// bank 0: 440 Hz at this rate
		fillC352Square (rom, 0x10000, 32, 2816);		// bank 1: an octave up

		Stream low;
		setC352Voice (low, 0, 0x0000, 2816, 0x0000, kC352Rate28160, kC352KeyOn);
		c352Execute (low, 10);

		Stream high;
		c352Write (high, 0, 0x0000, 0xFFFF);
		c352Write (high, 0, 0x0001, 0xFFFF);
		c352Write (high, 0, 0x0002, kC352Rate28160);
		c352Write (high, 0, 0x0004, 0x0001);			// bank 1
		c352Write (high, 0, 0x0005, 0x0000);
		c352Write (high, 0, 0x0006, 2816);
		c352Write (high, 0, 0x0003, kC352KeyOn);
		c352Execute (high, 10);

		const auto lowNotes = runC352 (low, 20000, 12288000, rom);
		const auto highNotes = runC352 (high, 20000, 12288000, rom);

		check (lowNotes.size() == 1 && absoluteNote (lowNotes[0]) == 69,
			   "bank 0 start 0 is the 64-byte cycle, A4");
		check (highNotes.size() == 1 && absoluteNote (highNotes[0]) == 81,
			   "bank 1 start 0 is 64 KB further in, and an octave up");
	}

	/** Some of Namco's own drivers play a whole song from one sixteen-byte waveform: the sample *is*
		one cycle, it loops from its first byte, and the frequency register does the rest. Sixteen
		bytes is shorter than any correlation window, so the loop length has to be the cycle -
		without that the voice is quantised against the root rate and lands more than three octaves
		low, which is exactly what the Galaga rips in `test_file/c352` did. The end address is
		inclusive (the core fetches the byte at `wave_end` and only then checks for the end), so the
		same waveform that stops one byte earlier is a semitone higher. */
	void testC352WavetableCycle (void)
	{
		std::vector<uint8_t> rom (0x2000, 0);
		for (int i = 0; i < 16; ++i)
		{
			const double value = std::sin ((double) i * 2.0 * 3.14159265358979 / 16.0) * 100.0;
			rom[0x1000 + (std::size_t) i] = (uint8_t) (int8_t) std::lround (value);
		}

		// 7040 bytes a second over a sixteen-byte cycle is 440 Hz, A4
		constexpr uint16_t kRate7040 = 10813;

		Stream whole;
		setC352Voice (whole, 0, 0x1000, 0x100F, 0x1000, kRate7040,
					  (uint16_t) (kC352KeyOn | kC352Loop));
		c352Execute (whole, 10);

		Stream shortCycle;
		setC352Voice (shortCycle, 0, 0x1000, 0x100E, 0x1000, kRate7040,
					  (uint16_t) (kC352KeyOn | kC352Loop));
		c352Execute (shortCycle, 10);

		const auto wholeNotes = runC352 (whole, 20000, 12288000, rom);
		const auto shortNotes = runC352 (shortCycle, 20000, 12288000, rom);

		check (wholeNotes.size() == 1 && absoluteNote (wholeNotes[0]) == 69,
			   "a one-cycle wavetable loop of sixteen bytes at 7040 a second is A4");
		check (shortNotes.size() == 1 && absoluteNote (shortNotes[0]) == 70,
			   "the byte at the end address is part of the sample: fifteen bytes is a semitone up");
	}

	/** Thirty-two voices, and the voice number is the offset divided by eight - so the high voices
		only exist when the whole 16-bit offset is reassembled. */
	void testC352HighVoices (void)
	{
		toybox::chips::C352Decoder decoder;
		check (decoder.channelCount() == 32, "the C352 has thirty-two voices");

		Stream stream;
		setC352Voice (stream, 16, 0x0000, 0x0F00, 0x0000, 0x8000, kC352KeyOn);
		setC352Voice (stream, 31, 0x0000, 0x0F00, 0x0000, 0x4000, kC352KeyOn);
		c352Execute (stream, 10);

		const auto notes = runC352 (stream, 20000);

		check (notes.size() == 2, "both high voices key on");
		if (notes.size() != 2)
		{
			return;
		}

		check (notes[0].logicalChannel == 16 && absoluteNote (notes[0]) == 60,
			   "offset 0x080 is voice 16, at middle C");
		check (notes[1].logicalChannel == 31 && absoluteNote (notes[1]) == 48,
			   "offset 0x0F8 is voice 31, an octave below");
	}

	/** The C352's wave, once an image and a frequency are in place. */
	void testC352WaveFromRom (void)
	{
		using namespace toybox;

		std::printf ("  the C352's wave\n");

		chips::C352Decoder decoder;
		decoder.reset (chips::ChipConfig { 12288000, 20000.0 });

		std::vector<uint8_t> rom (0x200, 0);

		for (int i = 0; i < 64; ++i)
		{
			rom[0x100 + (std::size_t) i] = (uint8_t) (0x10 + (i % 16) * 7);
		}

		const chips::ChipMemory memory { &rom, 0 };
		decoder.attachMemory (memory);

		const auto write = [&decoder] (uint16_t offset, uint16_t value)
		{
			chips::RegisterWrite w {};
			w.port = (uint8_t) ((offset >> 8) & 0x7F);
			w.reg = (uint8_t) (offset & 0xFF);
			w.value = value;
			decoder.write (w);
		};

		write (0x02, 0x8000);		// frequency: the reference rate
		write (0x04, 0x00);
		write (0x05, 0x0100);
		write (0x06, 0x013F);
		write (0x03, 0x4000);
		write (0x0202, 0);

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr, "an attached ROM gives the voice its bytes");
		check (state.wave != nullptr && state.wave->size () == 64, "as long as start..end");
		check (state.sampleRate > 0.0f, "and the rate travels with it");

		// mu-law: still a recording, and still decodable - `muLaw[]` expands the logarithm the same
		// way `cycleFor` does. Skipping these voices was the reason four rows drew nothing while
		// their piano keys lit up.
		write (0x03, 0x4008);
		write (0x0202, 0);
		check (decoder.channelState (0).wave != nullptr,
			   "a mu-law sample is decoded rather than skipped");

		// noise: not a recording, but not nothing either - the chip feeds its LFSR to the DAC, and a
		// row that drew nothing for it said the channel was broken rather than that it is noise.
		write (0x03, 0x4010);
		write (0x0202, 0);

		const auto noisy = decoder.channelState (0);

		check (noisy.wave != nullptr, "a noise voice draws the generator's own shape");

		bool varied = false;

		if (noisy.wave != nullptr)
		{
			for (std::size_t i = 1; i < noisy.wave->size (); ++i)
			{
				varied = varied || (*noisy.wave)[i] != (*noisy.wave)[0];
			}
		}

		check (varied, "and it is not a flat line");
	}

	/** A C352 sample whose endpoint is below its start.

		Not a broken voice: the position register only moves forward and the core compares its low
		sixteen bits against the endpoint, so the sample runs off the top of its window and continues
		at the bottom. Subtracting anyway underflowed, and the guard that skipped the case was why
		some rows had a note and no wave at all.
	*/
	void testC352WrappingSample (void)
	{
		using namespace toybox;

		std::printf ("  the C352's wrapping sample\n");

		chips::C352Decoder decoder;
		decoder.reset (chips::ChipConfig { 12288000, 20000.0 });

		// Big enough to hold the window's top and the wrapped tail.
		std::vector<uint8_t> rom (0x11000, 0);

		for (int i = 0; i < 64; ++i)
		{
			rom[0xFFC0 + (std::size_t) i] = (uint8_t) (0x10 + (i % 16) * 7);
		}

		const chips::ChipMemory memory { &rom, 0 };
		decoder.attachMemory (memory);

		const auto write = [&decoder] (uint16_t offset, uint16_t value)
		{
			chips::RegisterWrite w {};
			w.port = (uint8_t) ((offset >> 8) & 0x7F);
			w.reg = (uint8_t) (offset & 0xFF);
			w.value = value;
			decoder.write (w);
		};

		write (0x02, 0x8000);
		write (0x04, 0x00);
		write (0x05, 0xFFC0);		// start near the top of the window
		write (0x06, 0x003F);		// end below the start: wraps
		write (0x03, 0x4000);
		write (0x0202, 0);

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr, "an endpoint below the start still names a sample");
		check (state.wave != nullptr && state.wave->size () == 128,
			   "of the length that wraps to the top of the window");
	}

	/** What the export finds in a C352 song.

		Key-on here is a flags bit that the execute write acts on, not a write of its own, so this is
		as much a statement about the sweep as about the address arithmetic: one keyed voice, one
		sample, running to its end inclusively.
	*/
	void testC352SampleCollection (void)
	{
		using namespace toybox;

		std::printf ("  the C352's sample list\n");

		midi::SongIr ir;

		midi::ChipSlot slot;
		slot.kind = midi::ChipKind::c352;
		slot.clockHz = 12288000;
		ir.chips.push_back (slot);

		std::vector<uint8_t> rom (0x200, 0);

		for (int i = 0; i < 64; ++i)
		{
			rom[0x100 + (std::size_t) i] = (uint8_t) (0x10 + (i % 16) * 7);
		}

		midi::RomBlock block;
		block.memoryType = 0x92;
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

		write (0x04, 0x00);			// bank
		write (0x05, 0x0100);		// start
		write (0x06, 0x013F);		// end
		write (0x03, 0x4000);		// key on
		write (0x0202, 0);			// execute

		const auto samples = backends::libvgm::collectC352Samples (ir);

		check (samples.size () == 1, "one keyed voice names one sample");
		check (! samples.empty () && samples[0].values.size () == 64,
			   "and it runs to its end inclusively");

		// The same voice keyed again is still one file.
		write (0x03, 0x4000);
		write (0x0202, 0);
		check (backends::libvgm::collectC352Samples (ir).size () == 1,
			   "and a second hit of it adds nothing");
	}
}

void runC352Tests (void)
{
	testC352WaveFromRom ();
	testC352WrappingSample ();
	testC352SampleCollection ();
	testC352Note ();
	testC352KeyOnIsTheExecuteWrite ();
	testC352EndAddressSetsTheLength ();
	testC352KeyOffEndsALoopingVoice ();
	testC352SilentVoiceIsNoNote ();
	testC352RegistersAreSixteenBits ();
	testC352SamplePeriodIsTheNote ();
	testC352WithoutRomKeepsTheRootRate ();
	testC352NoisySampleFallsBackToTheRootRate ();
	testC352BankIsPartOfTheAddress ();
	testC352WavetableCycle ();
	testC352HighVoices ();
}
