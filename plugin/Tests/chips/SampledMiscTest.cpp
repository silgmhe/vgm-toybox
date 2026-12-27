// ES5503, OKIM6295 and K007232: wavetable / ADPCM voices.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "chips/Es5503Decoder.h"
#include "chips/K007232Decoder.h"
#include "chips/Okim6295Decoder.h"

namespace
{
	using namespace toybox::chip_test;

	// --- OKIM6295: a two-byte command port, no pitch register, the sample's cycle is the note ------

	std::vector<NoteEvent> runOkim6295 (const Stream& stream,
										const std::vector<uint8_t>& rom,
										uint32_t totalSamples = 44100)
	{
		toybox::chips::Okim6295Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 1000000, 44100.0 });
		decoder.setRom (rom);
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** A 4 KB ROM whose sample 0 runs 0x0200..0x02FF, with `byte` in every position: the sample
		table is three bytes of start and three of stop, big endian, at `sample * 8`. */
	std::vector<uint8_t> okimRom (uint8_t byte)
	{
		std::vector<uint8_t> rom (4096, byte);
		rom[0] = 0x00;			// start 0x000200
		rom[1] = 0x02;
		rom[2] = 0x00;
		rom[3] = 0x00;			// stop 0x0002FF
		rom[4] = 0x02;
		rom[5] = 0xFF;
		return rom;
	}

	/** The register interface is a command port: bit 7 of the first byte names the sample, the
		second byte's bits 4-7 start voices and its low nibble is the volume (0 is the loudest).
		The pitch is the sample's own cycle - nibbles of +2 then -2 walk a period of 16 - because
		the chip has no pitch register at all. */
	void testOkim6295Notes (void)
	{
		std::vector<uint8_t> rom = okimRom (0x00);
		for (std::size_t i = 0x200; i <= 0x2FF; ++i)
		{
			rom[i] = ((i - 0x200) % 16 < 8) ? 0x02 : 0x0E;		// eight up, eight down: 16 nibbles
		}

		Stream stream;
		stream.at (0, 0, 0x80);			// sample 0
		stream.at (0, 0, 0x10);			// voice 0 starts, volume 0 (the loudest)
		const auto notes = runOkim6295 (stream, rom);

		check (notes.size() == 1, "an OKIM6295 start is one note");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].logicalChannel == 0, "the mask's bit 4 is voice 0");
		check (! notes[0].isDrum, "a periodic sample is melodic even without a pitch register");
		check (notes[0].velocity == 127, "volume 0 is full scale");
		// the exact octave depends on how many nibbles of this triangle the correlator locks onto,
		// which is the nature of a chip with no pitch register - what has to hold is that the note
		// comes from the sample (not the 60 marker) and says so
		check (notes[0].note != 60 && notes[0].pitchSource == toybox::chips::PitchSource::sampleInferred,
			   "the note comes from the sample's measured cycle");
	}

	/** Bit 7 of the start byte is part of the voice mask when a sample is pending, which is the
		only way voice 3 can start: reading it as "sample select" left that voice silent. */
	void testOkim6295FourthVoice (void)
	{
		Stream stream;
		stream.at (0, 0, 0x80);
		stream.at (0, 0, 0x8F);			// bit 7 set *and* mask bit 7: voice 3, volume 15

		const auto notes = runOkim6295 (stream, okimRom (0x00));

		check (notes.size() == 1 && notes[0].logicalChannel == 3,
			   "voice 3 starts through a byte that also has bit 7 set");
		check (notes.size() == 1 && notes[0].velocity < 40, "volume 15 is the quietest step");
	}

	/** **A sample's length is in its last byte.** The K007232 has no length register: the voice
		restarts at the first byte with bit 7 set, so an export that guessed a length - or took the
		whole window - would append the next sample's opening to this one. */
	void testK007232Wave (void)
	{
		std::vector<uint8_t> rom (0x30000, 0x40);

		// Bank 0, start 0: three levels and a terminator.
		rom[0x000] = 0x40;		//  0.0
		rom[0x001] = 0x20;		// -0.5
		rom[0x002] = 0x60;		// +0.5
		rom[0x003] = 0x80;		// the marker, and not a level

		// Bank 1, start 0x10: two levels, to prove the bank register is applied.
		rom[0x20010] = 0x00;	// -1.0
		rom[0x20011] = 0x7F;	// just under +1
		rom[0x20012] = 0x90;	// the marker

		toybox::chips::K007232Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		decoder.setRom (rom);

		// Step 0x0F00: the low nibble of the high byte is the top of the twelve-bit step.
		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x00, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x01, 0x0F, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x02, 0x00, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x03, 0x00, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x04, 0x00, 0, 0, 0 });	// key on

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr && state.wave->size () == 3,
			   "a sample ends at its bit-7 marker, which is not one of its levels");

		if (state.wave != nullptr && state.wave->size () == 3)
		{
			check (std::abs ((*state.wave)[0]) < 1e-6f, "0x40 is silence, not a level below it");
			check ((*state.wave)[1] < -0.49f && (*state.wave)[1] > -0.51f, "0x20 is -0.5");
			check ((*state.wave)[2] > 0.49f && (*state.wave)[2] < 0.51f, "0x60 is +0.5");
		}

		// 8 MHz / 128 * 32 / (0x1000 - 0xF00) = 62500 * 32 / 256 = 7812.5 bytes per second.
		check (std::abs (state.sampleRate - 7812.5f) < 1.0f,
			   "the rate is the device's, scaled by the counter's walk for this step");

		// The other voice reads bank 1: one image, a different window.
		decoder.write (toybox::chips::RegisterWrite { 0, 0x15, 0x01, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x06, 0x00, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x07, 0x0F, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x08, 0x10, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x09, 0x00, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x0A, 0x00, 0, 0, 0 });

		const auto second = decoder.channelState (1);

		check (second.wave != nullptr && second.wave->size () == 2,
			   "the bank register picks the window: 0x20010 is not 0x00010");
	}

	/** **The rate a sample is read at is not its pitch.** `frequencyOf` answers bytes per second, and
		reporting that as a frequency put every K007232 row at MIDI 123-135 - three octaves above the
		keyboard's top note, so the rows had nowhere to be drawn. The pitch is the rate divided by the
		period *measured* inside the sample; a drum has no period and therefore no note. */
	void testK007232Pitch (void)
	{
		std::vector<uint8_t> rom (0x400, 0x40);

		// A 32-byte cycle: sixteen high then sixteen low, repeated past the 64 samples `bestPeriod`
		// needs before it will answer at all.
		for (std::size_t i = 0; i < 0x200; ++i)
		{
			rom[i] = ((i % 32) < 16) ? 0x60 : 0x20;
		}

		rom[0x200] = 0x80;		// the terminator, one cycle-boundary past the data

		toybox::chips::K007232Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		decoder.setRom (rom);

		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x00, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x01, 0x0F, 0, 0, 0 });	// step 0x0F00
		decoder.write (toybox::chips::RegisterWrite { 0, 0x02, 0x00, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x03, 0x00, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x04, 0x00, 0, 0, 0 });

		const auto state = decoder.channelState (0);

		// 7812.5 bytes per second over a 32-byte cycle is 244 Hz, whatever the byte rate says.
		check (state.hz > 200.0 && state.hz < 300.0,
			   "the pitch is the byte rate divided by the measured cycle, not the byte rate");

		check (state.pitchSource == toybox::chips::PitchSource::sampleInferred,
			   "a measured pitch is labelled as measured");

		// The same chip reading bytes that never repeat is a drum: no cycle, no note.
		std::vector<uint8_t> noise (0x400, 0x40);
		for (std::size_t i = 0; i < 0x200; ++i)
		{
			noise[i] = (uint8_t) (0x40 + ((i * 37 + (i * i) / 7) % 60) - 30);
		}

		noise[0x200] = 0x80;

		toybox::chips::K007232Decoder drums;
		drums.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		drums.setRom (noise);

		drums.write (toybox::chips::RegisterWrite { 0, 0x00, 0x00, 0, 0, 0 });
		drums.write (toybox::chips::RegisterWrite { 0, 0x01, 0x0F, 0, 0, 0 });
		drums.write (toybox::chips::RegisterWrite { 0, 0x02, 0x00, 0, 0, 0 });
		drums.write (toybox::chips::RegisterWrite { 0, 0x03, 0x00, 0, 0, 0 });
		drums.write (toybox::chips::RegisterWrite { 0, 0x04, 0x00, 0, 0, 0 });

		check (drums.channelState (0).hz == 0.0,
			   "a sample with no repeating shape has no pitch, rather than the rate it is read at");
	}

	/** **The row needs the bytes, not only the pitch.** This chip generates nothing: its shape comes
		from a ROM table plus a delta codec, so a row that can draw it has to be handed the decoded
		nibbles and the rate they are read at. Without this the family's rows are blank while the
		channel is plainly audible, which is what the coverage table in the design doc calls "no
		wave" and what the export refuses with `nothingToWrite`. */
	void testOkim6295Wave (void)
	{
		std::vector<uint8_t> rom = okimRom (0x00);
		for (std::size_t i = 0x200; i <= 0x2FF; ++i)
		{
			rom[i] = ((i - 0x200) % 16 < 8) ? 0x02 : 0x0E;
		}

		toybox::chips::Okim6295Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 1000000, 44100.0 });
		decoder.setRom (rom);

		decoder.write (toybox::chips::RegisterWrite { 0, 0, 0x80, 0, 0, 0 });	// sample 0
		decoder.write (toybox::chips::RegisterWrite { 0, 0, 0x10, 0, 0, 0 });	// voice 0 starts

		const auto state = decoder.channelState (0);

		// 0x200..0x2FF is 0x100 bytes, and the codec packs two nibbles into each: one level per
		// nibble, so the decoded wave is twice the byte count.
		check (state.wave != nullptr && state.wave->size() == 512,
			   "a sampled channel hands out one level per nibble of its sample");

		if (state.wave == nullptr)
		{
			return;
		}

		bool inRange = true;
		bool varies = false;

		for (const float value : *state.wave)
		{
			inRange = inRange && value >= -1.0f && value <= 1.0f;
			varies = varies || (value != state.wave->front());
		}

		check (inRange, "the decoded wave is normalised to -1..1");
		check (varies, "the decoded wave is the sample, not a flat line");

		// The chip runs at one fixed rate for every voice; the file a row drags out has to declare
		// it, and a zero here is what makes an export play at the wrong speed.
		check (state.sampleRate > 0.0f, "a sampled channel declares the rate its bytes are read at");
	}

	/** A sample with no period - the constant output of a zeroed ROM - is the C4 trigger. */
	void testOkim6295Unpitched (void)
	{
		Stream stream;
		stream.at (0, 0, 0x80);
		stream.at (0, 0, 0x10);

		const auto notes = runOkim6295 (stream, okimRom (0x00));

		check (notes.size() == 1 && notes[0].isDrum && notes[0].note == 60,
			   "an OKIM6295 sample with no period is the C4 drum trigger");
	}

	// --- ES5503: thirty-two wavetable oscillators, a halt bit as the key and a table's own cycle ----

	std::vector<NoteEvent> runEs5503 (const Stream& stream, uint32_t totalSamples,
									  const std::vector<uint8_t>& ram,
									  uint32_t clock = 7159090)
	{
		toybox::chips::Es5503Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		decoder.setRam (ram);
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** `0xD5 <port> <register> <value>` - the register space is the chip's own. */
	void es5503Write (Stream& stream, uint32_t time, uint8_t reg, uint8_t value)
	{
		RegisterWrite write;
		write.reg = reg;
		write.value = value;
		write.sampleTime = time;
		stream.writes.push_back (write);
	}

	/** Pointer, table size and resolution, frequency, full volume - then the control byte that
		starts the oscillator (bit 0 is the halt bit, so clearing it is the key-on). */
	void startEs5503Voice (Stream& stream, uint32_t time, int osc, uint16_t frequency,
						   uint8_t pointerHigh, uint8_t sizeAndResolution,
						   uint8_t control = 0x00)
	{
		const uint8_t base = (uint8_t) osc;
		es5503Write (stream, time, 0xE1, 0x3E);			// thirty-two oscillators
		es5503Write (stream, time, (uint8_t) (0x80 + base), pointerHigh);
		es5503Write (stream, time, (uint8_t) (0xC0 + base), sizeAndResolution);
		es5503Write (stream, time, (uint8_t) (0x00 + base), (uint8_t) (frequency & 0xFF));
		es5503Write (stream, time, (uint8_t) (0x20 + base), (uint8_t) (frequency >> 8));
		es5503Write (stream, time, (uint8_t) (0x40 + base), 0xFF);
		es5503Write (stream, time, (uint8_t) (0xA0 + base), control);
	}

	/** A table of `cycle`-byte waves repeated over `length` bytes. */
	std::vector<uint8_t> es5503Ram (std::size_t tableOffset, std::size_t cycle, std::size_t length,
										 std::size_t ramSize = 128 * 1024)
	{
		std::vector<uint8_t> ram (ramSize, 0);
		for (std::size_t i = 0; i < length && tableOffset + i < ramSize; ++i)
		{
			ram[tableOffset + i] = ((i % cycle) < cycle / 2) ? 0x50 : 0xB0;
		}
		return ram;
	}

	/** **The row needs the table's bytes, and the rate is the chip's own - which 0xE1 moves.**

		Two things this pins down. The table stops at its **0x00 marker**: `es5503.c:301` halts the
		oscillator there whatever the mode, so that byte is not a level. And the rate a file has to
		declare is `freq / 2^(9 + resolution - size)` bytes per *chip* sample - where the chip's own
		sample rate depends on how many oscillators are enabled, so 0xE1 moves it for every voice.
	*/
	void testEs5503Wave (void)
	{
		std::vector<uint8_t> ram (0x900, 0x00);
		ram[0x800] = 0x80;		//  0.0
		ram[0x801] = 0x40;		// -0.5
		ram[0x802] = 0xC0;		// +0.5
		ram[0x803] = 0x00;		// the halt marker

		toybox::chips::Es5503Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 7159090, 44100.0 });
		decoder.setRam (ram);

		decoder.write (toybox::chips::RegisterWrite { 0, 0xE1, 0x3E, 0, 0, 0 });	// 32 oscillators
		decoder.write (toybox::chips::RegisterWrite { 0, 0x80, 0x08, 0, 0, 0 });	// pointer 0x0800
		decoder.write (toybox::chips::RegisterWrite { 0, 0xC0, 0x00, 0, 0, 0 });	// 256 bytes, res 0
		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x00, 0, 0, 0 });	// freq low
		decoder.write (toybox::chips::RegisterWrite { 0, 0x20, 0x02, 0, 0, 0 });	// freq 0x0200
		decoder.write (toybox::chips::RegisterWrite { 0, 0x40, 0xFF, 0, 0, 0 });	// volume
		decoder.write (toybox::chips::RegisterWrite { 0, 0xA0, 0x01, 0, 0, 0 });	// halted
		decoder.write (toybox::chips::RegisterWrite { 0, 0xA0, 0x00, 0, 0, 0 });	// key on

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr && state.wave->size () == 3,
			   "a DOC table ends at its 0x00 marker, which is not one of its levels");

		if (state.wave != nullptr && state.wave->size () == 3)
		{
			check (std::abs ((*state.wave)[0]) < 1e-6f, "0x80 is silence");
			check ((*state.wave)[1] < -0.49f && (*state.wave)[1] > -0.51f, "0x40 is -0.5");
			check ((*state.wave)[2] > 0.49f && (*state.wave)[2] < 0.51f, "0xC0 is +0.5");
		}

		// 512 of frequency over a 512-count step is one byte per chip sample, and with thirty-two
		// oscillators the chip runs at (7159090 / 8) / 34 = 26,320.2 samples a second.
		check (std::abs (state.sampleRate - 26320.2f) < 1.0f,
			   "the rate is the chip's own, and 0xE1 decides what the chip's is");
	}

	/** With thirty-two oscillators enabled the chip runs at (7159090/8)/34 = 26,320 samples a
		second, and a 1024-byte table at frequency 8,000 is 8000 * 26320 / 512 / 1024 = 401.6 Hz -
		G4. A decoder that read the table as ten times shorter, or that used the output rate as the
		chip's, lands somewhere else entirely. */
	void testEs5503Note (void)
	{
		Stream stream;
		startEs5503Voice (stream, 0, 0, 8000, 0x00, 0x12);

		const auto notes = runEs5503 (stream, 30000, es5503Ram (0x0000, 1024, 1024));

		check (notes.size() == 1, "an ES5503 key-on with a table is one note");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].logicalChannel == 0, "ES5503 oscillator 0 is its own track");
		check (absoluteNote (notes[0]) == 67, "a 1024-byte table at 8,000 is G4");
		check (! notes[0].isDrum, "a table with a pitch is melodic");
		check (notes[0].channelKind == toybox::chips::ChannelKind::wavetableWave, "and its family says so");
		check (notes[0].velocity == 127, "full-scale volume is full velocity");
	}

	/** The same 1024 bytes holding four cycles of a 256-byte wave is the same note at a quarter of
		the frequency register - the chip repeats the *wave*, not the table. A decoder that divided
		by the table size would report G2 here. */
	void testEs5503TableCycle (void)
	{
		Stream stream;
		startEs5503Voice (stream, 0, 1, 2000, 0x00, 0x12);

		const auto notes = runEs5503 (stream, 30000, es5503Ram (0x0000, 256, 1024));

		check (notes.size() == 1 && absoluteNote (notes[0]) == 67,
			   "four 256-byte cycles in 1024 bytes are the same G4 at a quarter of the frequency");
	}

	/** Control bit 0 is the halt bit: setting it is the key-off. A free-running table has no end
		of its own, so that write is the only end there is. */
	void testEs5503KeyOff (void)
	{
		Stream stream;
		startEs5503Voice (stream, 0, 2, 8000, 0x00, 0x12);
		es5503Write (stream, 1000, (uint8_t) (0xA0 + 2), 0x01);

		const auto notes = runEs5503 (stream, 30000, es5503Ram (0x0000, 1024, 1024));

		check (notes.size() == 1 && distance (notes[0].endSample, 1000) <= 64,
			   "setting the halt bit ends a free-running ES5503 note");
	}

	/** A one-shot table ends when it runs out, and that length is exact: 32,768 bytes at 8,000 is
		411,253 bytes a second, so 79.7 ms - 3,515 samples. */
	void testEs5503OneShot (void)
	{
		Stream stream;
		startEs5503Voice (stream, 0, 3, 8000, 0x00, 0x3F, 0x02);		// size 7, one-shot

		const auto notes = runEs5503 (stream, 60000, es5503Ram (0x0000, 1024, 32768));

		check (notes.size() == 1, "a one-shot ES5503 voice is one note");
		if (notes.empty())
		{
			return;
		}

		check (distance (notes[0].endSample, 3515) <= 120,
			   "a one-shot ends at the table's length: 32768 entries at 411,253 a second");
	}

	/** A table with no period that does not loop is a drum - these boards put drums on the same
		thirty-two oscillators as the music. */
	void testEs5503Percussion (void)
	{
		std::vector<uint8_t> ram (128 * 1024, 0);
		uint32_t seed = 24681357u;
		for (std::size_t i = 0; i < 1024; ++i)
		{
			seed = seed * 1103515245u + 12345u;
			ram[0x0000 + i] = (uint8_t) (seed >> 16);
		}

		Stream stream;
		startEs5503Voice (stream, 0, 4, 8000, 0x00, 0x12, 0x02);

		const auto notes = runEs5503 (stream, 30000, ram);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 60 && notes[0].isDrum,
			   "a one-shot ES5503 table with no period is the C4 drum trigger");
	}

	/** The oscillator count is part of the pitch: the core runs at `clock / 8 / (enabled + 2)`, so
		the same registers on a chip with two oscillators enabled walk their tables four times
		faster than on one with thirty-two. */
	void testEs5503OscillatorCount (void)
	{
		Stream many;
		startEs5503Voice (many, 0, 5, 500, 0x00, 0x12);		// 0xE1 = 0x3E, thirty-two

		Stream few;
		es5503Write (few, 0, 0xE1, 0x02);					// (0x02 >> 1) + 1 = two
		es5503Write (few, 0, 0x85, 0x00);
		es5503Write (few, 0, 0xC5, 0x12);
		es5503Write (few, 0, 0x05, (uint8_t) (500 & 0xFF));
		es5503Write (few, 0, 0x25, 0x01);
		es5503Write (few, 0, 0x45, 0xFF);
		es5503Write (few, 0, 0xA5, 0x00);

		const auto ram = es5503Ram (0x0000, 1024, 1024);
		const auto slow = runEs5503 (many, 30000, ram);
		const auto fast = runEs5503 (few, 30000, ram);

		check (! slow.empty() && ! fast.empty() && slow[0].note != fast[0].note,
			   "fewer oscillators enabled means a faster chip, so the same registers are a higher note");
		check (! slow.empty() && absoluteNote (slow[0]) == 19, "thirty-two oscillators at 500 is E0");
		check (! fast.empty() && absoluteNote (fast[0]) == 56, "two oscillators at 500 is G#3 (213 Hz)");
	}
}

void runSampledMiscTests (void)
{
	testOkim6295Notes ();
	testOkim6295Wave ();
	testK007232Wave ();
	testK007232Pitch ();
	testOkim6295FourthVoice ();
	testOkim6295Unpitched ();
	testEs5503Note ();
	testEs5503TableCycle ();
	testEs5503KeyOff ();
	testEs5503OneShot ();
	testEs5503Percussion ();
	testEs5503OscillatorCount ();
	testEs5503Wave ();
}
