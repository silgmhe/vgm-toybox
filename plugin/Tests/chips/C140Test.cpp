// C140: playback-rate sample voice, ROM period measurement and the sample collector.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "backends/libvgm/C140Samples.h"
#include "chips/C140Decoder.h"
#include "midi/SongIr.h"

namespace
{
	using namespace toybox::chip_test;

	// --- C140: a playback rate, an end address and a loop bit ---------------------------------

	std::vector<NoteEvent> runC140 (const Stream& stream, uint32_t totalSamples,
									uint32_t clock = 8000000,
									const std::vector<uint8_t>& rom = {})
	{
		toybox::chips::C140Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		if (! rom.empty())
		{
			decoder.setRom (rom);
		}

		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** A ROM holding one sine wave of `period` bytes - sixteen cycles of it - at 0x1000. */
	std::vector<uint8_t> makeC140SinRom (int period)
	{
		std::vector<uint8_t> rom (0x1100, 0);
		for (int i = 0; i < 16 * period; ++i)
		{
			const double phase = 2.0 * 3.14159265358979323846 * (double) i / (double) period;
			rom[0x1000 + (std::size_t) i] = (uint8_t) (128 + (int) std::lround (std::sin (phase) * 100.0));
		}

		return rom;
	}

	/** The voice the period tests key on: 256 bytes at 0x1000, looped back to the start, played at
		19931 - 8448 bytes a second at 8 MHz. */
	void setC140LoopedSampleAt (Stream& stream, uint16_t frequency)
	{
		stream.at (0, 0x00, 0x00, 0xFF);		// volume right
		stream.at (0, 0x00, 0x01, 0xFF);		// volume left
		stream.at (0, 0x00, 0x06, 0x10);		// start 0x1000
		stream.at (0, 0x00, 0x07, 0x00);
		stream.at (0, 0x00, 0x08, 0x11);		// end 0x1100: 256 bytes
		stream.at (0, 0x00, 0x09, 0x00);
		stream.at (0, 0x00, 0x0A, 0x10);		// loop back to the start
		stream.at (0, 0x00, 0x0B, 0x00);
		stream.at (0, 0x00, 0x02, (uint8_t) (frequency >> 8));		// the C140 holds it high first
		stream.at (0, 0x00, 0x03, (uint8_t) (frequency & 0xFF));
		stream.at (10, 0x00, 0x05, 0x90);		// key on with loop
		stream.at (8000, 0x00, 0x05, 0x10);		// the loop bit alone: the key-off
	}

	void setC140LoopedSample (Stream& stream)
	{
		stream.at (0, 0x00, 0x00, 0xFF);		// volume right
		stream.at (0, 0x00, 0x01, 0xFF);		// volume left
		stream.at (0, 0x00, 0x06, 0x10);		// start 0x1000
		stream.at (0, 0x00, 0x07, 0x00);
		stream.at (0, 0x00, 0x08, 0x11);		// end 0x1100: 256 bytes
		stream.at (0, 0x00, 0x09, 0x00);
		stream.at (0, 0x00, 0x0A, 0x10);		// loop back to the start
		stream.at (0, 0x00, 0x0B, 0x00);
		stream.at (0, 0x00, 0x02, 0x4D);		// frequency 19931
		stream.at (0, 0x00, 0x03, 0xDB);
		stream.at (10, 0x00, 0x05, 0x90);		// key on with loop
		stream.at (8000, 0x00, 0x05, 0x10);		// the loop bit alone: the key-off
	}

	/** Volume, a sample at 0x1000 with 1344 bytes, and the frequency for 13440 bytes a second. */
	void setC140Voice (Stream& stream, uint8_t port, uint8_t base)
	{
		stream.at (0, port, base, 0xFF);			// volume right
		stream.at (0, port, (uint8_t) (base + 1), 0xFF);	// volume left
		stream.at (0, port, (uint8_t) (base + 6), 0x10);	// start 0x1000
		stream.at (0, port, (uint8_t) (base + 7), 0x00);
		stream.at (0, port, (uint8_t) (base + 8), 0x15);	// end 0x1540
		stream.at (0, port, (uint8_t) (base + 9), 0x40);
		stream.at (0, port, (uint8_t) (base + 2), 0x7B);	// frequency 31711
		stream.at (0, port, (uint8_t) (base + 3), 0xDF);
	}

	/** The frequency register is a rate, not a note: at 8 MHz 31711 is 13440 bytes a second, and
		against the 8 kHz root rate that is A4. The sample is 1344 bytes, so the note lasts 100 ms -
		and no key-off is ever written, because the end address ends it. */
	void testC140Note (void)
	{
		Stream stream;
		setC140Voice (stream, 0x00, 0x00);
		stream.at (10, 0x05, 0x80);			// key on, no loop

		const auto notes = runC140 (stream, 20000);

		check (notes.size() == 1, "a C140 key-on is one note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "31711 at 8 MHz is 13440 bytes a second, A4");
		check (notes[0].logicalChannel == 0, "C140 voice 0 is its own track");
		check (! notes[0].isDrum, "a sampled voice is a melodic track");
		check (distance (notes[0].endSample, 4420) <= 64, "the end address ends the note at 100 ms");
	}

	/** The length is the sample's own size, not a fixed window: half the bytes, half the note. */
	void testC140EndAddressSetsTheLength (void)
	{
		Stream stream;
		setC140Voice (stream, 0x00, 0x00);
		stream.at (0, 0x08, 0x12);			// end 0x12A0: 672 bytes
		stream.at (0, 0x09, 0xA0);
		stream.at (10, 0x05, 0x80);

		const auto notes = runC140 (stream, 20000);

		check (notes.size() == 1 && distance (notes[0].endSample, 2215) <= 64,
			   "672 bytes at 13440 a second is 50 ms");
	}

	/** start/end/loop are latched at key-on, where the core copies them into the voice: moving the
		end mid-note changes the next note, not the one playing. */
	void testC140EndAddressIsLatchedAtKeyOn (void)
	{
		Stream stream;
		setC140Voice (stream, 0x00, 0x00);
		stream.at (10, 0x05, 0x80);
		stream.at (1000, 0x08, 0x10);		// end 0x1080 mid-note: 128 bytes
		stream.at (1000, 0x09, 0x80);

		const auto notes = runC140 (stream, 20000);

		check (notes.size() == 1 && distance (notes[0].endSample, 4420) <= 64,
			   "the end address only takes effect on the next key-on");
	}

	/** With the loop bit the pointer wraps, so the end address never arrives and only a mode write
		without bit 7 - the driver's key-off - stops the voice. */
	void testC140LoopRunsUntilKeyOff (void)
	{
		Stream stream;
		setC140Voice (stream, 0x00, 0x00);
		stream.at (0, 0x0A, 0x10);			// loop back to the start
		stream.at (0, 0x0B, 0x00);
		stream.at (10, 0x05, 0x90);			// key on with loop
		stream.at (8000, 0x05, 0x10);		// loop bit only: the key-off

		const auto notes = runC140 (stream, 20000);

		check (notes.size() == 1 && distance (notes[0].endSample, 8000) <= 64,
			   "a looping voice runs past its end and only a key-off stops it");
	}

	/** The rate is the frequency times the clock, so doubling the clock is an octave. */
	void testC140ClockDoublesThePitch (void)
	{
		Stream stream;
		setC140Voice (stream, 0x00, 0x00);
		stream.at (10, 0x05, 0x80);

		const auto notes = runC140 (stream, 20000, 16000000);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 81, "double the clock is an octave up");
	}

	/** Silence is not a note: both volumes at zero attenuate the voice to nothing, and the core
		skips a voice whose frequency is zero (`if (frequency == 0) continue;`). */
	void testC140SilentVoiceIsNoNote (void)
	{
		Stream stream;
		stream.at (0, 0x06, 0x10);
		stream.at (0, 0x07, 0x00);
		stream.at (0, 0x08, 0x15);
		stream.at (0, 0x09, 0x40);
		stream.at (0, 0x02, 0x7B);
		stream.at (0, 0x03, 0xDF);
		stream.at (10, 0x05, 0x80);			// keyed, but the volumes stay at 0

		check (runC140 (stream, 20000).empty(), "a voice at zero volume is not a note");

		Stream zeroFrequency;
		zeroFrequency.at (0, 0x00, 0xFF);
		zeroFrequency.at (0, 0x01, 0xFF);
		zeroFrequency.at (0, 0x06, 0x10);
		zeroFrequency.at (0, 0x07, 0x00);
		zeroFrequency.at (0, 0x08, 0x15);
		zeroFrequency.at (0, 0x09, 0x40);
		zeroFrequency.at (10, 0x05, 0x80);	// no frequency written at all

		check (runC140 (zeroFrequency, 20000).empty(), "the core skips a zero-frequency voice");
	}

	/** Voices 16 and up live at offsets of 0x100 and above, so 0xD4's high offset byte is the only
		thing that says which voice a write belongs to; a decoder that dropped it would put every
		note on a low voice and still look right. */
	void testC140HighVoiceNeedsTheHighOffsetByte (void)
	{
		toybox::chips::C140Decoder decoder;
		check (decoder.channelCount() == 24, "the C140 has twenty-four voices");

		Stream stream;
		setC140Voice (stream, 0x01, 0x00);		// port 1, register 0: voice 16
		stream.at (0, 0x01, 0x02, 0xF7);		// frequency 63422, an octave above the helper's A4
		stream.at (0, 0x01, 0x03, 0xBE);
		stream.at (10, 0x01, 0x05, 0x80);

		const auto notes = runC140 (stream, 20000);

		check (notes.size() == 1, "a voice above 0xFF still keys on");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].logicalChannel == 16, "offset 0x105 is voice 16, not voice 0");
		check (absoluteNote (notes[0]) == 81, "and it keeps its own frequency, an octave above voice 0's");
	}

	/** The cross-rate property, which is what makes the measured root trustworthy: the *same* sample
		at twice the rate must report the same root, and its transposition must move by exactly an
		octave. A root that moved with the rate would be the measurement reading the window instead
		of the sample. */
	void testC140RootIsStableAcrossRates (void)
	{
		const auto rom = makeC140SinRom (16);

		Stream octave;
		setC140LoopedSampleAt (octave, 39862);		// twice 19931
		const auto base = runC140 (octave, 20000, 8000000, rom);

		Stream half;
		setC140LoopedSampleAt (half, 19931);
		const auto lower = runC140 (half, 20000, 8000000, rom);

		check (base.size() == 1 && lower.size() == 1, "the same sample at two rates is two notes");
		if (base.empty() || lower.empty())
		{
			return;
		}

		check (base[0].rootCents == lower[0].rootCents,
			   "the same sample measures the same root at twice the rate");
		check (distance (base[0].transposeCents - lower[0].transposeCents, 1200) <= 4,
			   "and the transposition moves by exactly the octave the rate did");
	}

	/** The pitch is two layers, and this is the case that shows both: the note is the transposition
		the rate register asks for (8448 bytes a second against the 8 kHz reference is +94 cents, so
		C#4), while the sample's own root - a sixteen-byte cycle, which at 8 kHz would be 500 Hz - is
		a separate +1121 cents. Adding them puts the note back on C5, which is what the chip sounds,
		and that sum is the invariant the refactor is built on. */
	void testC140TranspositionAndRoot (void)
	{
		Stream stream;
		setC140LoopedSample (stream);

		const auto notes = runC140 (stream, 20000, 8000000, makeC140SinRom (16));

		check (notes.size() == 1, "one looped C140 voice is one note");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].note == 61, "L1: 8448 bytes a second against 8 kHz is C#4");
		check (distance (notes[0].transposeCents, 94) <= 2, "L1 is +94 cents");
		check (distance (notes[0].rootCents, 1121) <= 3,
			   "L2: a sixteen-byte cycle at 8 kHz is 500 Hz, +1121 cents from middle C");
		check (notes[0].pitchSource == toybox::chips::PitchSource::sampleInferred,
			   "a measured root says so");
		check (distance (notes[0].note * 100 + notes[0].rootCents, 7200) <= 25,
			   "L1 + L2 is the C5 the chip sounds: the two layers must add up to the old mapping");
	}

	/** Without a ROM nothing can be measured, so the root rate still decides - that is the C140's
		behaviour before the data blocks reach the decoder, and it stays as the fallback. */
	void testC140WithoutRomKeepsTheRootRate (void)
	{
		Stream stream;
		setC140LoopedSample (stream);

		const auto notes = runC140 (stream, 20000);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 61,
			   "8448 bytes a second against the 8 kHz root is C#4 without a ROM");
	}

	/** The C140's sample bytes, once an image is attached.

		Same halves as the 2A03: the rate comes from the registers alone, and the waveform only
		exists when the file carried the ROM the sample lives in. A mu-law voice reports the rate
		and no wave, because its bytes are logarithmically coded and drawing them as levels would
		show a shape the chip never makes.
	*/
	void testC140WaveFromRom (void)
	{
		std::printf ("  the C140's sample bytes\n");

		using toybox::chips::C140Decoder;
		using toybox::chips::ChipConfig;
		using toybox::chips::ChipMemory;
		using toybox::chips::RegisterWrite;

		// One megabyte with a distinguishable sample at the System 2 fold of bank 0x14.
		std::vector<uint8_t> rom (0x100000, 0);
		const uint32_t offset = 0x495C0;

		for (int i = 0; i < 64; ++i)
		{
			rom[offset + (std::size_t) i] = (uint8_t) (0x10 + (i % 16) * 7);
		}

		C140Decoder decoder;
		decoder.reset (ChipConfig { 8000000, 20000.0 });

		const ChipMemory memory { &rom, 0 };
		decoder.attachMemory (memory);

		const auto write = [&decoder] (uint8_t reg, uint8_t value)
		{
			decoder.write (RegisterWrite { 0, reg, value, 0, 0 });
		};

		// voice 0: bank 0x14, start 0x95C0, end 0x9600 - forty-eight bytes of the sample
		write (0x00, 0xFF);
		write (0x02, 0x02);		// frequency high - without it the rate is zero
		write (0x03, 0x00);		// frequency low
		write (0x04, 0x14);
		write (0x05, 0x00);		// linear PCM, no loop
		write (0x06, 0x95);
		write (0x07, 0xC0);
		write (0x08, 0x96);
		write (0x09, 0x00);
		write (0x05, 0x80);		// key on

		const auto state = decoder.channelState (0);

		check (state.sampleRate > 0.0f, "the rate comes from the registers");
		check (state.wave != nullptr, "and an attached ROM gives the voice its bytes");
		check (state.wave != nullptr && state.wave->size () == 64,
			   "the wave is as long as start..end");

		// The same voice with the mu-law bit set: bytes, but not levels.
		write (0x05, 0x88);		// mu-law, key on
		check (decoder.channelState (0).wave == nullptr,
			   "a mu-law sample reports no wave rather than a wrong one");
	}

	/** The bank register is folded into the ROM, not appended to it. A System 2 voice is bank 0x14
		with address 0x95C0, which is ROM offset 0x495C0 - not 0x1495C0, which a one-megabyte ROM
		does not have. Getting this wrong makes every sample unmeasurable and the song falls back
		to the root rate, which is hard to tell from "the ROM is not wired up at all". */
	void testC140System2BankIsFolded (void)
	{
		std::vector<uint8_t> rom (0x100000, 0);
		const uint32_t offset = 0x495C0;		// (0x14 << 16 | 0x95C0) folded by System 2
		for (int i = 0; i < 256; ++i)
		{
			const double phase = 2.0 * 3.14159265358979323846 * (double) i / 16.0;
			rom[offset + (std::size_t) i] = (uint8_t) (128 + (int) std::lround (std::sin (phase) * 100.0));
		}

		Stream stream;
		stream.at (0, 0x00, 0x00, 0xFF);
		stream.at (0, 0x00, 0x01, 0xFF);
		stream.at (0, 0x00, 0x04, 0x14);		// bank 0x14
		stream.at (0, 0x00, 0x06, 0x95);		// start 0x95C0
		stream.at (0, 0x00, 0x07, 0xC0);
		stream.at (0, 0x00, 0x08, 0x96);		// end 0x96C0
		stream.at (0, 0x00, 0x09, 0xC0);
		stream.at (0, 0x00, 0x0A, 0x95);		// loop back to the start
		stream.at (0, 0x00, 0x0B, 0xC0);
		stream.at (0, 0x00, 0x02, 0x4D);		// the same 8448 bytes a second
		stream.at (0, 0x00, 0x03, 0xDB);
		stream.at (10, 0x00, 0x05, 0x90);
		stream.at (8000, 0x00, 0x05, 0x10);

		// the note is L1 and does not depend on the ROM at all, so the folding shows up in the root:
		// bank 0x14 address 0x95C0 is ROM offset 0x495C0, where the sixteen-byte cycle is measured
		const auto folded = runC140 (stream, 20000, 8000000, rom);
		check (folded.size() == 1 && folded[0].note == 61,
			   "the note is the transposition, C#4, whatever the ROM holds");
		check (! folded.empty() && distance (folded[0].rootCents, 1121) <= 3,
			   "bank 0x14 address 0x95C0 is ROM offset 0x495C0, where the root is measured");

		// the same registers with a linear ROM (the banking type the header may name instead)
		// address 0x1495C0, which no one-megabyte image holds: no root is measured, so L2 is zero
		toybox::chips::C140Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		decoder.setRom (rom, toybox::chips::C140Decoder::Banking::linear);
		const auto linear = toybox::chips::extractNotes (decoder, stream.writes, 20000, 44100.0);
		check (linear.size() == 1 && absoluteNote (linear[0]) == 61 && linear[0].rootCents == 0,
			   "an unfolded address past the ROM leaves no root, so only L1 remains");
	}

	/** A sample that never repeats - a drum, noise - must not get an invented pitch: its bytes
		correlate with nothing, so the root rate decides there too. */
	void testC140NoisySampleFallsBackToTheRootRate (void)
	{
		std::vector<uint8_t> rom (0x1100, 0);
		uint32_t seed = 12345u;
		for (int i = 0; i < 256; ++i)
		{
			seed = seed * 1103515245u + 12345u;
			rom[0x1000 + (std::size_t) i] = (uint8_t) (seed >> 16);
		}

		Stream stream;
		setC140LoopedSample (stream);

		const auto notes = runC140 (stream, 20000, 8000000, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 61,
			   "a sample with no period keeps the root rate");
	}

	/** What the sample export finds in a C140 song.

		The export walks the writes rather than playing the file, so this is a statement about the
		walk: one keyed voice naming one sample yields one entry, as long as start..end, at the
		chip's reference rate.
	*/
	void testC140SampleCollection (void)
	{
		using namespace toybox;

		std::printf ("  the C140's sample list\n");

		midi::SongIr ir;

		midi::ChipSlot slot;
		slot.kind = midi::ChipKind::c140;
		slot.flags = 0x03;		// linear banking: the address is the ROM offset
		ir.chips.push_back (slot);

		std::vector<uint8_t> rom (256, 0);

		for (int i = 0; i < 64; ++i)
		{
			rom[0x40 + (std::size_t) i] = (uint8_t) (0x10 + (i % 16) * 7);
		}

		midi::RomBlock block;
		block.memoryType = 0x8D;
		block.romSize = (uint32_t) rom.size ();
		block.romOffset = 0;
		block.data = rom.data ();
		block.size = rom.size ();
		ir.roms.push_back (block);

		const auto write = [&ir] (uint8_t reg, uint8_t value)
		{
			ir.writes.push_back (RegisterWrite { 0, reg, value, 0, 0 });
		};

		write (0x04, 0x00);		// bank
		write (0x06, 0x00);		// start high
		write (0x07, 0x40);		// start low: 0x0040
		write (0x08, 0x00);		// end high
		write (0x09, 0x80);		// end low: 0x0080
		write (0x05, 0x80);		// key on

		const auto samples = toybox::backends::libvgm::collectC140Samples (ir);

		check (samples.size () == 1, "one keyed voice names one sample");
		check (! samples.empty () && samples[0].values.size () == 64,
			   "as long as start..end");
		check (! samples.empty () && samples[0].rate > 0.0, "at the chip's reference rate");

		// Keying the same sample again is still one entry: two voices on one drum are one file.
		write (0x05, 0x80);
		check (toybox::backends::libvgm::collectC140Samples (ir).size () == 1,
			   "and a second hit of it adds nothing");
	}
}

void runC140Tests (void)
{
	testC140Note ();
	testC140EndAddressSetsTheLength ();
	testC140EndAddressIsLatchedAtKeyOn ();
	testC140LoopRunsUntilKeyOff ();
	testC140ClockDoublesThePitch ();
	testC140SilentVoiceIsNoNote ();
	testC140HighVoiceNeedsTheHighOffsetByte ();
	testC140TranspositionAndRoot ();
	testC140RootIsStableAcrossRates ();
	testC140WithoutRomKeepsTheRootRate ();
	testC140NoisySampleFallsBackToTheRootRate ();
	testC140System2BankIsFolded ();
	testC140WaveFromRom ();
	testC140SampleCollection ();
}
