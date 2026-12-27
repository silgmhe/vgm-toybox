// Wavetable and PCM chips without a dedicated file: X1-010, RF5C68, YMZ280B, K005289, MSM5232, VSU, Mikey.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "chips/K005289Decoder.h"
#include "chips/MikeyDecoder.h"
#include "chips/Msm5232Decoder.h"
#include "chips/Rf5c68Decoder.h"
#include "chips/VsuDecoder.h"
#include "chips/X1_010Decoder.h"
#include "chips/Ymz280bDecoder.h"

namespace
{
	using namespace toybox::chip_test;

	// ---- X1-010 ----

	/** **Two players in one chip.** A waveform channel walks one of thirty-two 128-step tables; a
		PCM channel plays the bytes between the start and end pages of the `0x91` image. */
	void testX1010WaveAndPcm (void)
	{
		constexpr uint32_t kClock = 16000000;

		// Waveform: upload table 0, point channel 0 at it, pitch 0x0100, key on.
		Stream wave;
		for (int i = 0; i < 128; ++i)
		{
			wave.at (0, 0x10, (uint8_t) i, (uint8_t) (i * 2 - 128));	// offset 0x1000 + i
		}
		wave.at (0, 0x00, 0x01, 0x00);		// waveform number 0
		wave.at (0, 0x00, 0x02, 0x00);		// pitch low
		wave.at (0, 0x00, 0x03, 0x01);		// pitch high -> 0x0100
		wave.at (0, 0x00, 0x00, 0x03);		// key on, waveform mode

		toybox::chips::X1_010Decoder waveDecoder;
		waveDecoder.reset (toybox::chips::ChipConfig { kClock, 44100.0 });

		for (const auto& write : wave.writes)
		{
			waveDecoder.write (write);
		}

		const auto waveState = waveDecoder.channelState (0);

		check (waveState.wave != nullptr && waveState.wave->size () == 128,
			   "a waveform channel draws its 128 steps");
		check (waveState.tableWave, "and says it is a cycle, not a recording");

		if (waveState.wave != nullptr && waveState.wave->size () == 128)
		{
			check (std::abs ((*waveState.wave)[0] + 1.0f) < 1e-6f, "signed 0x80 is the bottom");
			check (std::abs ((*waveState.wave)[64]) < 1e-6f, "0x00 is the midpoint");
		}

		check (std::abs (waveState.sampleRate - (float) (kClock * 256.0 / 524288.0)) < 1.0f,
			   "and the rate is clock * pitch / 524288 steps a second");

		// PCM: an 8 KB ROM, start page 0, end page 0xFE -> 0x2000, frequency 16 -> 31 250 Hz.
		std::vector<uint8_t> rom (0x2000);

		for (std::size_t i = 0; i < rom.size (); ++i)
		{
			rom[i] = (uint8_t) (i & 0xFF);
		}

		toybox::chips::ChipMemory memory;
		memory.bytes = &rom;

		Stream pcm;
		pcm.at (0, 0x00, 0x04, 0x00);		// start page 0
		pcm.at (0, 0x00, 0x05, 0xFE);		// end = (0x100 - 0xFE) << 12
		pcm.at (0, 0x00, 0x02, 16);			// frequency 16
		pcm.at (0, 0x00, 0x00, 0x01);		// key on, PCM mode

		toybox::chips::X1_010Decoder pcmDecoder;
		pcmDecoder.reset (toybox::chips::ChipConfig { kClock, 44100.0 });
		pcmDecoder.attachMemory (memory);

		for (const auto& write : pcm.writes)
		{
			pcmDecoder.write (write);
		}

		const auto pcmState = pcmDecoder.channelState (0);

		check (pcmState.wave != nullptr && pcmState.wave->size () == rom.size (),
			   "a PCM channel draws the bytes between start and end");
		check (! pcmState.tableWave, "and says it is a recording");
		check (pcmState.wave != nullptr && std::abs ((*pcmState.wave)[1] - (1.0f / 128.0f)) < 1e-6f,
			   "with the ROM's own bytes, signed");
		check (std::abs (pcmState.sampleRate - 31250.0f) < 1.0f,
			   "and the rate is clock / 8192 * frequency");
		check (pcmState.gate, "the sample is playing at the key-on edge");

		// 8192 bytes at 31 250 Hz is 0.262 s = 11 562 ticks at 44.1 kHz.
		pcmDecoder.advance (12000);
		check (! pcmDecoder.channelState (0).gate,
			   "and the gate closes at the sample's own duration, not after a fixed window");
	}

	// ---- RF5C68 ----

	std::vector<NoteEvent> runRf5c (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::Rf5c68Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 12500000, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** Bit 0 of the channel mask cleared enables channel 0; the sample has no pitch, so the
		note is a C4 marker closed by the decoder's own gate. */
	void testRf5cChannelIsAOneShot (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0xFF);			// envelope: a zero here is silence, as on the chip
		stream.at (0, 0x08, 0xFE);			// channel 0 enabled

		const auto notes = runRf5c (stream, 44100);

		check (notes.size() == 1, "one RF5C68 channel enable is one sample note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 60, "the sample is a C4 marker");
		check (notes[0].logicalChannel == 0, "RF5C68 channel 0 is its own track");
		check (notes[0].isDrum, "the sample is a drum track");
		check (distance (notes[0].endSample, 3528) <= 64, "a driver that never disables still ends");
	}

	void testRf5cMaskSelectsTheChannel (void)
	{
		Stream stream;
		stream.at (0, 0x07, 0xC1);			// bit 7 output on, bit 6: the low registers are channel 1
		stream.at (0, 0x00, 0xFF);			// envelope
		stream.at (0, 0x08, 0xFD);			// channel 1 only

		const auto notes = runRf5c (stream, 22050);

		check (notes.size() == 1 && notes[0].logicalChannel == 1,
			   "only the unmasked channel plays");
	}

	void testRf5cMasterSwitchEndsTheNote (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0xFF);			// envelope
		stream.at (0, 0x08, 0xFE);			// channel 0 enabled
		stream.at (1323, 0x07, 0x00);		// sound output off before the gate expires

		const auto notes = runRf5c (stream, 22050);

		check (notes.size() == 1 && distance (notes[0].endSample, 1323) <= 64,
			   "the master switch ends a sounding channel");
	}

	// --- X1-010: one channel, two instruments ---------------------------------------------

	std::vector<NoteEvent> runX1 (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::X1_010Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 16000000, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** Waveform mode: pitch is a 6.10 value over a 128-byte table, so one cycle is
		clock * pitch / 2^26 Hz. 0x0735 = 1845 at 16 MHz is 439.9 Hz - A4. */
	void testX1WaveNote (void)
	{
		Stream stream;
		stream.at (0, 0x02, 0x35);			// pitch lo
		stream.at (0, 0x03, 0x07);			// pitch hi
		stream.at (10, 0x00, 0x03);			// waveform mode + key on
		stream.at (8000, 0x00, 0x02);		// key off

		const auto notes = runX1 (stream, 12000);

		check (notes.size() == 1, "an X1-010 waveform key-on is one note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "0x0735 of 6.10 pitch at 16 MHz is A4");
		check (notes[0].logicalChannel == 0, "X1-010 channel 0 is its own track");
		check (! notes[0].isDrum, "a wavetable voice is a melodic track");
		check (distance (notes[0].endSample, 8000) <= 2, "the key-off ends the note");
	}

	/** Status bit 7 halves the pitch (the "divider flag" the hardware notes call out). */
	void testX1DividerHalvesTheFrequency (void)
	{
		Stream stream;
		stream.at (0, 0x02, 0x35);
		stream.at (0, 0x03, 0x07);
		stream.at (10, 0x00, 0x83);			// divider + waveform + key on
		stream.at (8000, 0x00, 0x82);		// key off

		const auto notes = runX1 (stream, 12000);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 57, "the divider flag drops the note an octave");
	}

	/** PCM mode: the same channel plays a sample, and the note is a C4 marker that ends where the
		**registers** say the sample ends - `0x04` is the start and `0x05` the end page, so a driver
		that never keys off still gets exactly one hit of the right length. */
	void testX1PcmIsAOneShot (void)
	{
		Stream stream;
		stream.at (0, 0x01, 0x77);			// PCM volume, both sides
		stream.at (0, 0x04, 0x00);			// start page 0
		stream.at (0, 0x05, 0xFF);			// end = (0x100 - 0xFF) << 12 = 0x1000 bytes
		stream.at (0, 0x02, 16);			// 31 250 Hz, so 4 096 bytes are 5 780 ticks
		stream.at (10, 0x00, 0x01);			// PCM mode + key on
		stream.at (9000, 0x06, 0x00);		// a reserved write, only to move the clock on

		const auto notes = runX1 (stream, 12000);

		check (notes.size() == 1, "one PCM key-on is one sample note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 60, "the sample is a C4 marker");
		check (notes[0].isDrum, "a PCM channel is a drum track");
		check (distance (notes[0].endSample, 10 + 5780) <= 64,
			   "the gate ends where the sample's start and end pages say it does");
	}

	/** Offsets from 0x80 up are envelope and wavetable data: uploading a waveform must not
		look like a key-on on channel 0. */
	void testX1EnvelopeWritesDoNotKey (void)
	{
		Stream stream;
		stream.at (0, 0x01, 0x00);			// high byte of the offset
		stream.at (0, 0x00, 0x03);			// offset 0x0100: wavetable data
		stream.at (10, 0x01, 0x00, 0x0F);

		const auto notes = runX1 (stream, 2000);

		check (notes.empty(), "waveform data does not key a channel on");
	}

	// --- YMZ280B: a latch, then a key-on ------------------------------------------------

	std::vector<NoteEvent> runYmz (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::Ymz280bDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	/** VGM's 0x5D carries the register number in `aa` and the value in `dd` - the shape a real
		rip uses (0x5D 0x0D 0x20, 0x5D 0x6C 0xBD, ...), not a latch pair. */
	void writeYmz (Stream& stream, uint32_t time, uint8_t reg, uint8_t value)
	{
		stream.at (time, reg, value);
	}

	/** Voice 0: level, then key on. The sample has no note of its own, so it is a C4 marker
		closed by the decoder's own gate. */
	void testYmzChannelIsAOneShot (void)
	{
		Stream stream;
		writeYmz (stream, 0, 0x02, 0xFF);		// total level, full
		writeYmz (stream, 10, 0x01, 0x80);		// key on
		writeYmz (stream, 12000, 0x01, 0x00);	// and the key-off that ends it

		const auto notes = runYmz (stream, 16000);

		check (notes.size() == 1, "one YMZ280B key-on is one sample note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 60, "the sample is a C4 marker");
		check (notes[0].logicalChannel == 0, "voice 0 is its own track");
		check (notes[0].isDrum, "a PCM voice is a drum track");

		// **A voice lasts until it is told to stop.** The old model closed the gate on an 80 ms
		// timer of our own invention; these rips stream one long sample per song, so the timer
		// ended the note almost immediately and the row was blank for the rest of the song.
		check (distance (notes[0].endSample, 12000) <= 64,
			   "the note ends at the key-off, not on a timer");
	}

	/** Register 0x05 is the next voice up: (reg >> 2) & 7 picks the voice, so 0x04/0x05 are
		voice 1. A latch that leaked across voices would put this note on voice 0. */
	void testYmzLatchSelectsTheVoice (void)
	{
		Stream stream;
		writeYmz (stream, 0, 0x06, 0xFF);		// voice 1 level
		writeYmz (stream, 10, 0x05, 0x80);		// voice 1 key on

		const auto notes = runYmz (stream, 4000);

		check (notes.size() == 1 && notes[0].logicalChannel == 1, "register 0x05 keys voice 1");
	}

	/** A voice whose level is zero makes no sound, so it must not make a note either. */
	void testYmzSilentLevelIsNoNote (void)
	{
		Stream stream;
		writeYmz (stream, 10, 0x01, 0x80);		// key on with the level left at 0

		const auto notes = runYmz (stream, 8000);

		check (notes.empty(), "a voice at level 0 does not key a note");
	}

	/** K005289: two wavetable voices whose pitch is arithmetic, not measured - `clock / (32 *
		(freq + 1))` - the divider arriving inverted and the TG write acting as the key. */

	void testK005289Notes (void)
	{
		std::vector<toybox::chips::RegisterWrite> writes;
		const auto add = [&writes] (uint8_t reg, uint16_t data, uint32_t time)
		{
			toybox::chips::RegisterWrite write;
			write.reg = reg;
			write.value = data;
			write.sampleTime = time;
			writes.push_back (write);
		};

		add (0x00, 0x000F, 0);				// volume 15, waveform 0
		add (0x02, 0x0FFF - 249, 0);		// LD: the driver's inverted divider, freq becomes 249
		add (0x04, 0x0000, 0);				// TG: the trigger

		toybox::chips::K005289Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 4000000, 44100.0 });

		const auto performance = toybox::chips::extractPerformance (decoder, writes, 44100, 44100.0);
		const auto& notes = performance.notes;

		check (notes.size() == 1, "a K005289 TG write is one note");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].logicalChannel == 0, "address bit 0 selects the voice");
		check (! notes[0].isDrum, "a wavetable voice is melodic");
		// 4 MHz / (32 * 250) is 500 Hz, and 500 Hz is B4 (71) plus 21 cents
		check (notes[0].note == 71, "the divider is arithmetic: 500 Hz is B4");
	}

	/** **MIKEY: the divider is a step rate, and the note only exists once the pattern does.**

		The old version of this test wrote volume, backup and CONTROL A and expected a note, because
		the note table assumed the two-step pattern a plain square has. That assumption was wrong for
		this chip and produced a constant bogus note (3937 Hz, note 107) on every idle frame. A
		channel needs its **taps** before it has a cycle at all, and the fundamental is the step rate
		divided by that cycle's length:

			16 MHz / (125 * 2^7) = 1000 steps per second, and taps 0x07 gives a four-step cycle
			-> 250 Hz, which is closest to B3
	*/
	void testMikeyNotes (void)
	{
		std::vector<toybox::chips::RegisterWrite> writes;
		const auto add = [&writes] (uint8_t reg, uint8_t value)
		{
			toybox::chips::RegisterWrite write;
			write.reg = reg;
			write.value = value;
			write.sampleTime = 0;
			writes.push_back (write);
		};

		add (0x20, 0x0F);		// channel 0 volume
		add (0x21, 0x07);		// FEEDBACK: taps whose cycle is four steps
		add (0x24, 124);		// BACKUP: the reload value
		add (0x25, 0x03);		// CONTROL A: clock shift 3

		toybox::chips::MikeyDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 16000000, 44100.0 });

		for (const auto& write : writes)
		{
			decoder.write (write);
		}

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr && state.wave->size () == 4,
			   "taps 0x07 make a four-step cycle, so there is a wave to draw");
		check (std::abs (state.sampleRate - 1000.0f) < 0.5f, "16 MHz / (125 * 2^7) is the step rate");
		check (std::abs (state.hz - 250.0f) < 0.5f, "and four steps per cycle put it at 250 Hz");

		// Without taps there is no cycle: volume and a divider alone must not invent a note.
		toybox::chips::MikeyDecoder bare;
		bare.reset (toybox::chips::ChipConfig { 16000000, 44100.0 });
		bare.write (toybox::chips::RegisterWrite { 0, 0x20, 0x0F, 0, 0, 0 });
		bare.write (toybox::chips::RegisterWrite { 0, 0x24, 124, 0, 0, 0 });
		bare.write (toybox::chips::RegisterWrite { 0, 0x25, 0x03, 0, 0, 0 });

		const auto silent = bare.channelState (0);

		check (silent.wave == nullptr && silent.hz == 0.0,
			   "no taps, no cycle: the row says unpitched instead of guessing a square");
	}

	/** MSM5232: the register is not a divider but a key index into the chip's eighty-eight-entry
		ROM, and eighty-eight entries is the span from A0, so the index is the note: 21 + index. */
	void testMsm5232Notes (void)
	{
		std::vector<toybox::chips::RegisterWrite> writes;

		// **The group control comes first, and it is not decoration.** A voice feeds the taps its
		// group enables; with none enabled the chip is silent however the voices are keyed, so a
		// test that only keys one would now assert a note the hardware does not play.
		toybox::chips::RegisterWrite control;
		control.reg = 0x0C;
		control.value = 0x0F;
		control.sampleTime = 0;
		writes.push_back (control);

		toybox::chips::RegisterWrite write;
		write.reg = 0x00;							// voice 0
		write.value = (uint8_t) (0x80 | 48);	// gate, key A4
		write.sampleTime = 0;
		writes.push_back (write);

		toybox::chips::Msm5232Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 2119040, 44100.0 });

		const auto performance = toybox::chips::extractPerformance (decoder, writes, 44100, 44100.0);
		const auto& notes = performance.notes;

		check (notes.size() == 1, "an MSM5232 key write is one note");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].logicalChannel == 0, "register 0 is the first voice");
		check (notes[0].note == 69, "index 48 is A4, because 21 + 48 = 69");
	}

	/** VSU: five wavetable voices whose pitch is `clock / (32 * (2048 - freq))`, keyed by bit 7 of
		the voice's IntlControl byte, and a sixth voice that is noise. */
	void testVsuNotes (void)
	{
		std::vector<toybox::chips::RegisterWrite> writes;
		const auto add = [&writes] (uint8_t reg, uint8_t value, uint32_t time)
		{
			toybox::chips::RegisterWrite write;
			write.reg = reg;
			write.value = value;
			write.sampleTime = time;

			// Port 1 is the channel-register half of the address space (`vsu.c:238`): the wave RAM
			// below 0x100 shares the same low byte, so a write without this talks to the table.
			write.port = 1;
			writes.push_back (write);
		};

		// voice 0: 2048 - 1667 = 381, and 5 370 000 / (32 * 381) is 440 Hz - A4
		add (0x02, 0x83, 0);				// frequency, low byte
		add (0x03, 0x06, 0);				// frequency, high three bits
		add (0x00, 0x80, 0);				// IntlControl: bit 7 keys the voice

		toybox::chips::VsuDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 5370000, 44100.0 });

		const auto performance = toybox::chips::extractPerformance (decoder, writes, 44100, 44100.0);
		const auto& notes = performance.notes;

		check (notes.size() == 1, "a VSU key write is one note");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].logicalChannel == 0, "the first voice is channel 0");
		check (notes[0].note == 69, "clock / (32 * (2048 - freq)) puts 381 on A4");
	}

	/** **An MSM5232 voice emits the sum of the taps its group enables, and one period is
		`2^(divider + 1)` ticks.**

		The index is a key (`note = 21 + index`), so A4 is index 48 and needs no measurement. What
		has to be right is the shape: four phase-aligned squares an octave apart, only the ones the
		group control's low nibble enables, and a period set by the divider inside the pitch ROM.
		INDEX 48's entry is `0x08FD`, so its divider is 4 and one period is 32 ticks.
	*/
	void testMsm5232Shape (void)
	{
		toybox::chips::Msm5232Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 2119040, 44100.0 });

		decoder.write (toybox::chips::RegisterWrite { 0, 0x0C, 0x0F, 0, 0, 0 });	// group 1: all four taps
		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x80 | 48, 0, 0, 0 });	// A4, gate on

		const auto state = decoder.channelState (0);

		check (std::abs (state.hz - 440.0f) < 0.5f, "index 48 is A4: the index is the key");
		check (state.wave != nullptr && state.wave->size () == 32,
			   "divider 4 makes one period thirty-two ticks");
		check (std::abs (state.sampleRate - 14080.0f) < 1.0f, "and the rate is 440 Hz times 32 steps");
		check (state.tableWave, "the export must treat it as a table, not a recording");

		if (state.wave != nullptr && state.wave->size () >= 3)
		{
			// All four taps enabled and the counter starting at zero: every square is low, so the
			// period opens at -4. The fastest tap (bit 1 here) is the first to rise, two ticks in -
			// that is what makes the sum a staircase rather than a square.
			check ((*state.wave)[0] < -3.9f, "the period opens with every tap low");
			check ((*state.wave)[2] > (*state.wave)[0], "and the fastest tap rises first");
		}

		// A group that enables no tap is silent however its voices are keyed.
		toybox::chips::Msm5232Decoder muted;
		muted.reset (toybox::chips::ChipConfig { 2119040, 44100.0 });
		muted.write (toybox::chips::RegisterWrite { 0, 0x0C, 0x00, 0, 0, 0 });
		muted.write (toybox::chips::RegisterWrite { 0, 0x00, 0x80 | 48, 0, 0, 0 });

		const auto silent = muted.channelState (0);

		check (! silent.gate && silent.wave == nullptr, "no enabled tap, no sound and no shape");

		// 0xD8 and above is the noise mode, not a high key.
		toybox::chips::Msm5232Decoder noisy;
		noisy.reset (toybox::chips::ChipConfig { 2119040, 44100.0 });
		noisy.write (toybox::chips::RegisterWrite { 0, 0x0C, 0x0F, 0, 0, 0 });
		noisy.write (toybox::chips::RegisterWrite { 0, 0x00, 0xD8, 0, 0, 0 });

		const auto noise = noisy.channelState (0);

		check (noise.gate && noise.wave == nullptr, "0xD8 is noise: it sounds and has no cycle");
	}

	/** **A K005289 voice sounds before its PROM arrives, and only gains a shape when it does.**

		The pitch here is arithmetic - `clock / (32 * (freq + 1))` - so a song without the `0xC3`
		block still plays; what it loses is the waveform. That split is worth pinning because the
		opposite assumption (no image, no note) would silently mute every voice of a file whose PROM
		the assembler failed to place, and nothing would say so.
	*/
	void testK005289Wave (void)
	{
		// 512 bytes: two channels of eight waveforms of thirty-two four-bit steps (`k005289.c:59`).
		std::vector<uint8_t> prom (0x200, 0);

		prom[0] = 8;		// silence
		prom[1] = 15;		// the top of the four-bit range
		prom[2] = 0;		// and the bottom

		toybox::chips::K005289Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });

		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x0A, 0, 0, 0 });	// volume 10, waveform 0
		decoder.write (toybox::chips::RegisterWrite { 0, 0x02, 0xC00, 0, 0, 0 });	// LD: 0xFFF - 0xC00 = 0x3FF
		decoder.write (toybox::chips::RegisterWrite { 0, 0x04, 0x00, 0, 0, 0 });	// TG: the key-on edge

		const auto withoutProm = decoder.channelState (0);

		check (withoutProm.wave == nullptr, "no PROM means no shape, not no note");
		check (std::abs (withoutProm.hz - 109.24f) < 0.1f,
			   "the divider is arithmetic: 3579545 / (32 * 1024)");

		decoder.setProm (prom);
		const auto state = decoder.channelState (0);

		check (state.wave != nullptr && state.wave->size () == 32,
			   "one cycle of the PROM is thirty-two steps");

		if (state.wave != nullptr && state.wave->size () == 32)
		{
			check (std::abs ((*state.wave)[0]) < 1e-6f, "0x08 is silence");
			check ((*state.wave)[1] > 0.87f && (*state.wave)[1] < 0.88f, "0x0F is just short of +1");
			check ((*state.wave)[2] < -0.99f, "0x00 is the bottom of the four-bit range");
		}

		// 3579545 / 1024 entries per second, thirty-two of which make the cycle.
		check (std::abs (state.sampleRate - 3495.6f) < 0.5f, "the rate is the entry rate");
		check (state.tableWave, "and the export must treat it as a table, not a recording");
	}

	/** **A VSU row draws one cycle of a table it was never handed as memory, and the two halves of
		the address space must not be confused.**

		The wave comes in as register writes below 0x100 (`vsu.c:229`), while the channel registers
		start at 0x100 and land on the same low byte. A decoder that cannot tell the halves apart
		will read a wave byte as a control register - which is exactly what happens if the write's
		`port` is dropped: the table upload keys a voice on and the rows go blank.
	*/
	void testVsuWave (void)
	{
		std::vector<uint8_t> ram;

		toybox::chips::VsuDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 5000000, 44100.0 });

		// Table 0: silence, the top level, and the bottom one. Port 0 is the wave half.
		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x20, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x01, 0x3F, 0, 0, 0 });
		decoder.write (toybox::chips::RegisterWrite { 0, 0x02, 0x00, 0, 0, 0 });

		// The control register at 0x100 also arrives as reg 0x00 - port 1 tells them apart.
		decoder.write (toybox::chips::RegisterWrite { 0, 0x06, 0x00, 1, 0, 0 });	// table 0
		decoder.write (toybox::chips::RegisterWrite { 0, 0x02, 0x00, 1, 0, 0 });	// freq low
		decoder.write (toybox::chips::RegisterWrite { 0, 0x03, 0x01, 1, 0, 0 });	// freq 0x100
		decoder.write (toybox::chips::RegisterWrite { 0, 0x00, 0x80, 1, 0, 0 });	// key on

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr && state.wave->size () == 32,
			   "a wave file here is one cycle: thirty-two entries");

		if (state.wave != nullptr && state.wave->size () == 32)
		{
			check (std::abs ((*state.wave)[0]) < 1e-6f, "0x20 is silence");
			check ((*state.wave)[1] > 0.96f && (*state.wave)[1] < 0.97f, "0x3F is just short of +1");
			check ((*state.wave)[2] < -0.99f, "0x00 is the bottom of the range");
		}

		// 2048 - 0x100 = 1792 clocks per entry, so the step rate is 5000000 / 1792.
		check (std::abs (state.sampleRate - 2790.178f) < 1.0f,
			   "the declared rate is the entry rate, thirty-two of which make the cycle");
		check (std::abs (state.hz - 87.19f) < 0.1f, "and the note is that cycle rate");

		// The wave upload must not have keyed the voice: that write was a level, not a control word.
		check (state.gate, "the control write at port 1 is what keys the voice");
	}
}

void runSampledPcmTests (void)
{
	testX1010WaveAndPcm ();
	testRf5cChannelIsAOneShot ();
	testRf5cMaskSelectsTheChannel ();
	testRf5cMasterSwitchEndsTheNote ();
	testX1WaveNote ();
	testX1DividerHalvesTheFrequency ();
	testX1PcmIsAOneShot ();
	testX1EnvelopeWritesDoNotKey ();
	testYmzChannelIsAOneShot ();
	testYmzLatchSelectsTheVoice ();
	testYmzSilentLevelIsNoNote ();
	testMikeyNotes ();
	testMsm5232Notes ();
	testVsuNotes ();
	testK005289Notes ();
	testVsuWave ();
	testK005289Wave ();
	testMsm5232Shape ();
}
