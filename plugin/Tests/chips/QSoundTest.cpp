// QSound: 16 PCM voices + 3 ADPCM, rate-driven notes and the sample collector.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "backends/libvgm/QSoundSamples.h"
#include "chips/QSoundDecoder.h"
#include "midi/SongIr.h"

namespace
{
	using namespace toybox::chip_test;

	// --- QSound: sixteen voices, no key bit, and a loop that is a length -------------------------

	std::vector<NoteEvent> runQSound (const Stream& stream, uint32_t totalSamples,
									  uint32_t clock = 60000000,
									  const std::vector<uint8_t>& rom = {})
	{
		toybox::chips::QSoundDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		if (! rom.empty())
		{
			decoder.setRom (rom);
		}

		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** QSound writes are a 16-bit value first, then the offset (`0xC4 vh vl ofs`). */
	void qsoundWrite (Stream& stream, uint32_t time, uint8_t offset, uint16_t value)
	{
		RegisterWrite write;
		write.reg = offset;
		write.value = value;
		write.sampleTime = time;
		stream.writes.push_back (write);
	}

	/** One voice: pan centre, start, end, no loop, full volume - the driver's own order, with the
		rate written last because that is what starts the voice. */
	void setQSoundVoice (Stream& stream, int voice, uint32_t start, uint32_t end,
						 uint16_t rate, uint16_t volume)
	{
		const uint8_t base = (uint8_t) (voice * 8);
		qsoundWrite (stream, 0, (uint8_t) (0x80 + voice), 0x0120);		// pan centre
		qsoundWrite (stream, 0, (uint8_t) (base + 1), (uint16_t) start);
		qsoundWrite (stream, 0, (uint8_t) (base + 5), (uint16_t) end);
		qsoundWrite (stream, 0, (uint8_t) (base + 4), 0x0000);			// no loop
		qsoundWrite (stream, 0, (uint8_t) (base + 6), volume);
		qsoundWrite (stream, 0, (uint8_t) (base + 2), rate);			// key on
	}

	void qsoundKeyOff (Stream& stream, uint32_t time, int voice)
	{
		qsoundWrite (stream, time, (uint8_t) (voice * 8 + 2), 0x0000);
	}

	void fillQSoundSquare (std::vector<uint8_t>& rom, std::size_t offset, int period,
						   std::size_t bytes)
	{
		for (std::size_t i = 0; i < bytes; ++i)
		{
			const bool high = (i % (std::size_t) period) < (std::size_t) period / 2;
			rom[offset + i] = high ? 0x50 : 0xB0;
		}
	}

	/** At 60 MHz a voice advances `rate * 60e6 / 10223616` bytes a second, so rate 0x1000 plays a
		byte per output sample (24038 a second) and a 55-byte cycle is 437 Hz - A4. The end address
		ends it: 2048 bytes is 85 ms, with no key-off anywhere. */
	void testQSoundNote (void)
	{
		std::vector<uint8_t> rom (0x8000, 0);
		fillQSoundSquare (rom, 0x1000, 55, 2048);

		Stream stream;
		setQSoundVoice (stream, 0, 0x1000, 0x1800, 0x1000, 0x4000);

		const auto notes = runQSound (stream, 20000, 60000000, rom);

		check (notes.size() == 1, "a QSound voice that starts sounding is one note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "a 55-byte cycle at 24038 bytes a second is A4");
		check (notes[0].logicalChannel == 0, "QSound voice 0 is its own track");
		check (! notes[0].isDrum, "a sample with a period is melodic");
		check (notes[0].velocity == 127, "a full-scale volume register is full velocity");
		check (distance (notes[0].endSample, 3757) <= 80,
			   "the end address ends the note: 2048 bytes at 24038 a second");
	}

	/** There is no key bit: the rate going from zero to non-zero is the key-on, and back to zero is
		the key-off - which is exactly what the core's mixer plays. */
	void testQSoundRateIsTheKey (void)
	{
		std::vector<uint8_t> rom (0x8000, 0);
		fillQSoundSquare (rom, 0x1000, 55, 4096);

		Stream stream;
		setQSoundVoice (stream, 0, 0x1000, 0x2000, 0x1000, 0x4000);
		qsoundKeyOff (stream, 5000, 0);

		const auto notes = runQSound (stream, 20000, 60000000, rom);

		check (notes.size() == 1 && distance (notes[0].endSample, 5000) <= 64,
			   "writing the rate back to zero ends the note");
	}

	/** The loop is a length: the voice wraps from `end` back `loop_len` bytes, so a sustained note
		repeats that region and only the rate going to zero stops it. */
	void testQSoundLoopIsALength (void)
	{
		std::vector<uint8_t> rom (0x8000, 0);
		fillQSoundSquare (rom, 0x1000, 55, 4096);

		Stream stream;
		qsoundWrite (stream, 0, 0x80, 0x0120);
		qsoundWrite (stream, 0, 0x01, 0x1000);		// start
		qsoundWrite (stream, 0, 0x05, 0x1800);		// end
		qsoundWrite (stream, 0, 0x04, 0x00DC);		// loop 220 bytes = four 55-byte cycles
		qsoundWrite (stream, 0, 0x06, 0x4000);
		qsoundWrite (stream, 0, 0x02, 0x1000);

		qsoundKeyOff (stream, 6000, 0);

		const auto notes = runQSound (stream, 20000, 60000000, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "a looping QSound voice keeps the note its loop measures");
		check (notes.size() == 1 && distance (notes[0].endSample, 6000) <= 64,
			   "and only the rate going to zero ends it");
	}

	/** A rate written while a voice is already sounding is a slide, not a key-on. The QSound Logo
		(`test_file/QSound/01 QSound Logo.vgz`) writes the rate nine times inside one sustained note,
		and keying on every write turned the melody into a burst of triggers. */
	void testQSoundRateSlideIsNotANewNote (void)
	{
		std::vector<uint8_t> rom (0x8000, 0);
		fillQSoundSquare (rom, 0x1000, 55, 4096);

		Stream stream;
		qsoundWrite (stream, 0, 0x80, 0x0120);
		qsoundWrite (stream, 0, 0x01, 0x1000);
		qsoundWrite (stream, 0, 0x05, 0x1800);
		qsoundWrite (stream, 0, 0x04, 0x00DC);		// loops, so only a zero rate ends it
		qsoundWrite (stream, 0, 0x06, 0x4000);
		qsoundWrite (stream, 0, 0x02, 0x1000);		// key on
		qsoundWrite (stream, 1000, 0x02, 0x1040);	// vibrato: a third of a semitone, still A4
		qsoundWrite (stream, 2000, 0x02, 0x1080);
		qsoundKeyOff (stream, 6000, 0);

		const auto notes = runQSound (stream, 20000, 60000000, rom);

		// The rate writes are a slide, not key-ons: the note starts at the key-on and any further
		// entry is the *same* note split where the vibrato crosses a semitone boundary. Which
		// boundary that is moved when the pitch became L1 (a constant offset), which is why this
		// counts starts rather than notes - the property under test is that no key-on happens.
		check (! notes.empty() && notes.front().startSample == 0,
			   "a rate written while sounding slides the note, it does not start one");
		check (notes.size() <= 2, "the vibrato can only split the note once, at a semitone boundary");
	}

	/** The chip addresses eight megabytes - a 15-bit bank of 64 KB pages - and the QSound Logo's
		samples sit at 0x520000 and 0x640000. A ROM image clipped to four megabytes reads zeroes
		there, and every voice then measures no period and becomes a C4 trigger. */
	void testQSoundRomBeyondFourMegabytes (void)
	{
		std::vector<uint8_t> rom (5 * 1024 * 1024, 0);
		fillQSoundSquare (rom, 0x480000, 55, 2048);

		Stream stream;
		qsoundWrite (stream, 0, 0x00, 0x8048);		// voice 0's bank register -> voice 1, bank 0x48
		setQSoundVoice (stream, 1, 0x0000, 0x0800, 0x1000, 0x4000);

		const auto notes = runQSound (stream, 20000, 60000000, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "a sample at 0x480000 is reachable: the QSound addresses eight megabytes, not four");
	}

	/** A drum has no cycle to measure: noise stays the C4 trigger, exactly as on the K053260 and
		the K054539, because the Street Fighter II drum kit shares these sixteen voices. */
	void testQSoundPercussion (void)
	{
		std::vector<uint8_t> rom (0x8000, 0);
		uint32_t seed = 987654321u;
		for (std::size_t i = 0; i < 2048; ++i)
		{
			seed = seed * 1103515245u + 12345u;
			rom[0x2000 + i] = (uint8_t) (seed >> 16);
		}

		Stream stream;
		setQSoundVoice (stream, 1, 0x2000, 0x2800, 0x1000, 0x4000);

		const auto notes = runQSound (stream, 20000, 60000000, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 60 && notes[0].isDrum,
			   "a sample with no period is the C4 drum trigger");
		check (notes.size() == 1 && notes[0].channelKind == toybox::chips::ChannelKind::adpcmDrum,
			   "and its family says the pitch is not real");
	}

	/** A bank register belongs to the next voice (init_register_map in the core): writing offset 0
		of voice 0 points voice 1 at another 64 KB bank. Voice 0's own sample is noise, so a decoder
		that gave the bank to the wrong voice makes voice 1 a drum instead of the A4 in bank 1. */
	void testQSoundBankBelongsToTheNextVoice (void)
	{
		std::vector<uint8_t> rom (0x20000, 0);
		uint32_t seed = 12345u;
		for (std::size_t i = 0; i < 2048; ++i)			// bank 0: noise
		{
			seed = seed * 1103515245u + 12345u;
			rom[0x1000 + i] = (uint8_t) (seed >> 16);
		}
		fillQSoundSquare (rom, 0x11000, 55, 2048);		// bank 1: a periodic waveform

		Stream stream;
		qsoundWrite (stream, 0, 0x00, 0x8001);			// voice 0's bank register -> voice 1
		setQSoundVoice (stream, 1, 0x1000, 0x1800, 0x1000, 0x4000);

		const auto notes = runQSound (stream, 20000, 60000000, rom);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "the bank register of voice 0 addresses voice 1, which is why this is A4");
	}

	/** The volume is the only silence: a pan of 0 still sounds (it is hard left), but a zero
		volume register is not a note. */
	void testQSoundSilentVoiceIsNoNote (void)
	{
		std::vector<uint8_t> rom (0x8000, 0);
		fillQSoundSquare (rom, 0x1000, 55, 2048);

		Stream quiet;
		qsoundWrite (quiet, 0, 0x80, 0x0000);			// pan 0: hard left, still audible
		qsoundWrite (quiet, 0, 0x01, 0x1000);
		qsoundWrite (quiet, 0, 0x05, 0x1800);
		qsoundWrite (quiet, 0, 0x06, 0x0000);			// volume 0
		qsoundWrite (quiet, 0, 0x02, 0x1000);

		check (runQSound (quiet, 20000, 60000000, rom).empty(),
			   "a voice at zero volume is not a note");
	}

	/** Nineteen channels: sixteen PCM and three ADPCM, and the ADPCM voices start from their own
		flag register (`0xD6+n`) rather than from a rate. */
	void testQSoundChannelsAndAdpcm (void)
	{
		toybox::chips::QSoundDecoder decoder;
		check (decoder.channelCount() == 19, "QSound has sixteen PCM voices and three ADPCM ones");

		std::vector<uint8_t> rom (0x8000, 0);
		fillQSoundSquare (rom, 0x3000, 55, 2048);

		Stream stream;
		qsoundWrite (stream, 0, 0x90, 0x0120);			// ADPCM 1 pan centre
		qsoundWrite (stream, 0, 0xCA, 0x3000);			// start
		qsoundWrite (stream, 0, 0xCB, 0x3800);			// end
		qsoundWrite (stream, 0, 0xCC, 0x8000);			// bank 0
		qsoundWrite (stream, 0, 0xCD, 0x4000);			// volume
		qsoundWrite (stream, 0, 0xD6, 0x0001);			// start playback

		const auto notes = runQSound (stream, 30000, 60000000, rom);

		check (notes.size() == 1 && notes[0].logicalChannel == 16,
			   "an ADPCM flag write starts voice 17 of 19");
		check (notes.size() == 1 && distance (notes[0].endSample, 22540) <= 80,
			   "its end address ends it: 2048 bytes is 4096 nibbles at 8 kHz, half a second");
	}

	/** The QSound's ADPCM, which no song here starts.

		Built from registers for the same reason the K053260's KADPCM was: the start flag at 0xD6 never
		appears in `01 QSound Logo`, and that is the only QSound file in `test_file`. `99 ADPCM
		probe.vgm` is generated for a manual check; this is the assertion that runs in the suite.

		What makes this format worth its own decoder: the step size is not a table lookup but a running
		value that grows and shrinks with the signal, so the same nibble means a different distance
		depending on what came before it.
	*/
	void testQSoundAdpcm (void)
	{
		using namespace toybox;

		std::printf ("  the QSound's ADPCM\n");

		midi::SongIr ir;

		midi::ChipSlot slot;
		slot.kind = midi::ChipKind::qsound;
		slot.clockHz = 40000000;
		ir.chips.push_back (slot);

		std::vector<uint8_t> rom (256, 0);

		// -8 and +7 alternating: the widest swings the format has, so the decoded shape has to move
		// rather than drift.
		for (std::size_t i = 0; i < rom.size (); ++i)
		{
			rom[i] = (i % 2 == 0) ? 0x88 : 0x77;
		}

		midi::RomBlock block;
		block.memoryType = 0x8F;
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

		write (0xCA, 0x0010);		// start
		write (0xCB, 0x0090);		// end
		write (0xCC, 0x8000);		// bank, with the sample-ROM bit
		write (0xCD, 0x7FFF);		// volume
		write (0xD6, 0x0001);		// start flag: this is the write that keys it

		const auto samples = backends::libvgm::collectQSoundSamples (ir);

		check (samples.size () == 1, "an ADPCM voice is exported rather than skipped");
		check (! samples.empty () && samples[0].values.size () == 256,
			   "two levels per byte, high nibble first");

		// If the adaptive step were skipped and the nibbles read as fixed steps, the shape would
		// still move; what it would not do is match the chip. The rate is the check that survives:
		// an ADPCM voice has no pitch register and runs at a third of the output rate.
		check (! samples.empty () && std::abs (samples[0].rate - 5342.0) < 20.0,
			   "at the chip's fixed ADPCM rate, not a pitch register");

		float lowest = 0.0f;
		float highest = 0.0f;

		for (const float level : samples.empty () ? std::vector<float> () : samples[0].values)
		{
			lowest = (std::min) (lowest, level);
			highest = (std::max) (highest, level);
		}

		check (highest > 0.5f && lowest < -0.5f, "and the alternating nibbles swing both ways");
	}

	/** What the export finds in a QSound song.

		Three of the chip's quirks are load-bearing here and each has its own assertion: the bank
		register belongs to the *next* voice, the start address is the play position rather than a
		separate register, and an endpoint below the start wraps through the bottom of the bank
		instead of being empty.
	*/
	void testQSoundSampleCollection (void)
	{
		using namespace toybox;

		std::printf ("  the QSound's sample list\n");

		midi::SongIr ir;

		midi::ChipSlot slot;
		slot.kind = midi::ChipKind::qsound;
		slot.clockHz = 60000000;
		ir.chips.push_back (slot);

		std::vector<uint8_t> rom (0x11000, 0);

		for (int i = 0; i < 64; ++i)
		{
			rom[0xFFC0 + (std::size_t) i] = (uint8_t) (0x10 + (i % 16) * 7);
		}

		midi::RomBlock block;
		block.memoryType = 0x8F;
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

		// Voice 0's bank is written through voice 15's register row: `(i << 3) + 0` addresses
		// `voice[(i + 1) % 16]`, so 15 << 3 = 0x78 is the only way to reach voice 0's bank.
		write (0x78, 0x8000);		// bank 0, bit 15 set: sample ROM rather than DSP program
		write (0x01, 0x0100);		// start, and the play position
		write (0x05, 0x0140);		// end, exclusive
		write (0x06, 0x1000);		// volume
		write (0x02, 0x1000);		// rate 1.0 - this rising edge is what keys the note

		const auto samples = backends::libvgm::collectQSoundSamples (ir);

		check (samples.size () == 1, "the bank written through the previous voice still names a sample");
		check (! samples.empty () && samples[0].values.size () == 64,
			   "running from its start up to but not including its end");
		check (! samples.empty () && std::abs (samples[0].rate - 24038.0) < 1.0,
			   "at the rate its register asks for");

		// The same voice started again is still one file.
		write (0x06, 0x1000);
		write (0x02, 0x1000);
		check (backends::libvgm::collectQSoundSamples (ir).size () == 1,
			   "and a second start of it adds nothing");

		// An endpoint below the start runs past the top of the bank and continues at the bottom.
		ir.writes.clear ();
		write (0x78, 0x8000);
		write (0x01, 0xFFC0);
		write (0x05, 0x0040);
		write (0x06, 0x1000);
		write (0x02, 0x1000);

		const auto wrapped = backends::libvgm::collectQSoundSamples (ir);

		check (! wrapped.empty () && wrapped[0].values.size () == 128,
			   "and an endpoint below the start wraps to the bottom of the bank");
	}
}

void runQSoundTests (void)
{
	testQSoundAdpcm ();
	testQSoundSampleCollection ();
	testQSoundNote ();
	testQSoundRateIsTheKey ();
	testQSoundLoopIsALength ();
	testQSoundRateSlideIsNotANewNote ();
	testQSoundRomBeyondFourMegabytes ();
	testQSoundPercussion ();
	testQSoundBankBelongsToTheNextVoice ();
	testQSoundSilentVoiceIsNoNote ();
	testQSoundChannelsAndAdpcm ();
}
