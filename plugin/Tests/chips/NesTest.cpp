// NES 2A03: pulse, triangle, noise and DPCM register writes to notes.

#include <cstdint>
#include <cstdio>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "chips/NesApuDecoder.h"
#include "playback/ChannelFromChip.h"
#include "playback/WaveShape.h"

namespace
{
	using namespace toybox::chip_test;

	std::vector<NoteEvent> run (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::NesApuDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 1789773, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}

	void enableApu (Stream& stream, uint32_t time = 0)
	{
		stream.at (time, 0x15, 0x0F);		// pulse 1/2, triangle, noise
	}

	/** Pulse 1, constant volume 15, period 252 = 442 Hz = A4 (69). */
	void startA4 (Stream& stream, uint32_t time)
	{
		stream.at (time, 0x00, 0x9F);		// duty 2, halt, constant volume 15
		stream.at (time, 0x02, 0xFC);
		stream.at (time, 0x03, 0x08);		// length index 1, timer high 0
	}

	void testPulseNote (void)
	{
		Stream stream;
		enableApu (stream);
		startA4 (stream, 0);
		stream.at (44100, 0x15, 0x00);		// clearing the enable bit keys the channel off

		const auto notes = run (stream, 88200);

		check (notes.size() == 1, "one pulse note in, one note out");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "442 Hz decodes to A4");
		check (notes[0].startSample == 0, "the note starts with the write that opened it");
		check (distance (notes[0].endSample, 44100) <= 64, "the note ends where the length went to 0");
		check (notes[0].velocity == 127, "constant volume 15 is full velocity");
		check (notes[0].logicalChannel == 0, "pulse 1 is channel 0");
	}

	void testPitchChange (void)
	{
		Stream stream;
		enableApu (stream);
		startA4 (stream, 0);
		stream.at (22050, 0x02, 0xFB);		// period 507 = 220 Hz
		stream.at (22050, 0x03, 0x09);

		const auto notes = run (stream, 44100);

		check (notes.size() == 2, "a pitch change starts a second note");
		if (notes.size() != 2)
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69 && absoluteNote (notes[1]) == 57, "the second note is an octave lower");
		check (notes[0].endSample == notes[1].startSample, "the notes meet without a gap");
		check (distance (notes[1].startSample, 22050) <= 64, "the second note starts at the write");
	}

	void testNesVibratoBecomesAPitchBend (void)
	{
		Stream stream;
		enableApu (stream);
		startA4 (stream, 0);
		stream.at (22050, 0x02, 0xFB);		// period 251: ~8 cents sharp

		toybox::chips::NesApuDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 1789773, 44100.0 });
		const auto performance = toybox::chips::extractPerformance (decoder, stream.writes, 33075, 44100.0);

		check (performance.notes.size() == 1, "a vibrato does not re-trigger the note");
		check (performance.bends.size() >= 2, "a vibrato arrives as a pitch bend");
		if (performance.bends.size() >= 2)
		{
			check (performance.bends.back().cents >= 5, "the bend carries the pitch difference in cents");
		}
	}

	void testLengthCounterEndsTheNote (void)
	{
		Stream stream;
		enableApu (stream);
		stream.at (0, 0x00, 0x1F);			// halt off, constant volume 15
		stream.at (0, 0x02, 0xFC);
		stream.at (0, 0x03, 0x08);			// length index 1 = 254 half frames ~ 2.1 s

		const auto notes = run (stream, 132300);	// three seconds of stream, no explicit key off

		check (notes.size() == 1, "nothing retriggers the note");
		if (notes.empty())
		{
			return;
		}

		// 254 half frames * 7457 cycles / 1789773 Hz * 44100 = 93310 samples
		check (distance (notes[0].endSample, 93310) <= 256,
			   "the length counter ends the note by itself");
	}

	void testTriangle (void)
	{
		Stream stream;
		enableApu (stream);
		stream.at (0, 0x08, 0xFF);			// control on, linear reload 127
		stream.at (0, 0x0A, 0xFC);
		stream.at (0, 0x0B, 0x08);

		const auto notes = run (stream, 44100);

		check (notes.size() == 1, "the triangle holds one note");
		if (notes.empty())
		{
			return;
		}

		// 1789773 / (32 * 253) = 221 Hz
		check (absoluteNote (notes[0]) == 57, "the triangle plays A3");
		check (notes[0].logicalChannel == 2, "the triangle is channel 2");
		check (notes[0].isDrum == false, "the triangle is a melodic channel");
	}

	void testNoiseIsADrum (void)
	{
		Stream stream;
		enableApu (stream);
		stream.at (0, 0x0C, 0x9F);			// halt off, constant volume 15
		stream.at (0, 0x0E, 0x04);			// period index 4
		stream.at (0, 0x0F, 0x08);

		const auto notes = run (stream, 22050);

		check (notes.size() == 1, "one noise hit");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].isDrum, "the noise channel is a drum track");
		check (absoluteNote (notes[0]) == 40, "period index 4 maps to the snare key");
		check (notes[0].logicalChannel == 3, "the noise is channel 3");
	}

	void testSecondPulseIsASeparateChannel (void)
	{
		Stream stream;
		enableApu (stream);
		startA4 (stream, 0);
		stream.at (0, 0x04, 0x9F);			// pulse 2, same pitch
		stream.at (0, 0x06, 0xFC);
		stream.at (0, 0x07, 0x08);

		const auto notes = run (stream, 22050);

		check (notes.size() == 2, "two pulses sound at once");
		check (notes.size() == 2 && notes[0].logicalChannel == 0
				   && notes[1].logicalChannel == 1,
			   "pulse 2 is its own channel");
	}

	void testSilenceProducesNoNotes (void)
	{
		Stream stream;
		enableApu (stream);
		stream.at (0, 0x00, 0x90);			// constant volume 0

		const auto notes = run (stream, 22050);

		check (notes.empty(), "a channel at volume 0 is not a note");
	}

	/** The 2A03's DPCM channel, once an image is attached.

		Two halves, and the second is the one that was missing: `$4010` alone gives a read rate, which
		the channel always could report; the waveform only exists when the file carried the bytes
		`$4012` and `$4013` point at. A VGM records the registers and not the memory, so a rip without
		its ROM is expected to have a rate and no wave - and saying so is the whole point of the null.
	*/
	void testNesDpcmSampleIdentity (void)
	{
		std::printf ("  the 2A03's DPCM channel\n");

		using toybox::chips::ChipConfig;
		using toybox::chips::NesApuDecoder;
		using toybox::chips::RegisterWrite;

		NesApuDecoder decoder;
		decoder.reset (ChipConfig { 1789773, 44100.0 });

		const auto write = [&decoder] (uint8_t reg, uint8_t value)
		{
			decoder.write (RegisterWrite { 0, reg, value, 0, 0 });
		};

		write (0x10, 0x05);		// rate index 5, no loop
		write (0x12, 0x00);		// sample page 0: $C000
		write (0x13, 0x02);		// 2 * 16 + 1 = 33 bytes
		write (0x15, 0x10);		// enable the DPCM channel

		const auto state = decoder.channelState (4);

		check (state.sampleRate > 0.0f, "the read rate comes from $4010");

		// The identity a caller with the whole song keys its note table on: page and length, so two
		// hits of one drum share it and two different samples do not.
		check (state.sampleId == ((0u << 16) | 33u), "the sample is named by its page and its length");

		// Counted rather than sampled: a hit that lasts milliseconds can fall inside a block the
		// display never looked at. Not `keyOns`, which the note extractor cuts notes with.
		check (state.hitCount == 1, "the enable edge counts as one hit");

		// And the bytes are not read here. The export's collection already has them; a second
		// reading was what drew a flat line for a drum that exported correctly.
		check (state.wave == nullptr, "and it leaves the bytes to whoever collected them");

		write (0x12, 0x05);		// a different page: $C140
		write (0x13, 0x03);		// and a different length
		check (decoder.channelState (4).sampleId == ((5u << 16) | 49u),
			   "and a different sample has a different name");

		// The page register is eight bits wide. Masking it to six turned 0x80 into 0 and gave the
		// sample a name the collector never used - the row then drew a synthesised shape, which
		// looked like a waveform and never changed.
		write (0x12, 0x80);
		check (decoder.channelState (4).sampleId == ((0x80u << 16) | 49u),
			   "a page above 0x3F is still its own page, not zero");

		// A drum hit lasts milliseconds, and the row must not blink between them - but that is the
		// panel's decision, not the chip's. It holds the last hit for as long as the keyboard page's
		// note-off delay says, for every channel alike. A decoder that answered `released` here
		// would be the one channel ignoring that setting.
		decoder.advance (100000u);

		const auto after = decoder.channelState (4);
		check (! after.gate, "the sample has finished");
		check (! after.released, "and the decoder does not decide how long it stays drawn");
	}

	/** The 2A03's noise channel at its slowest rate.

		Its period field is an index into sixteen rates, not a period: zero means the slowest, not
		"silent". The conversion skipped the note table whenever the period read zero, so the row
		was blank at exactly that setting - the one setting a reader would most likely test, since
		it is where a noise channel spends its time in a bass-and-drum pattern.
	*/
	void testNesNoisePitch (void)
	{
		using namespace toybox::playback;

		std::printf ("  the 2A03's noise channel\n");

		using toybox::chips::ChipConfig;
		using toybox::chips::NesApuDecoder;
		using toybox::chips::RegisterWrite;

		NesApuDecoder decoder;
		decoder.reset (ChipConfig { 1789773, 44100.0 });

		const auto write = [&decoder] (uint8_t reg, uint8_t value)
		{
			decoder.write (RegisterWrite { 0, reg, value, 0, 0 });
		};

		write (0x0C, 0x0F);		// constant volume, no envelope
		write (0x0E, 0x00);		// period index 0: the slowest rate
		write (0x0F, 0x08);		// load the length counter: what makes the channel sound
		write (0x15, 0x08);		// enable the noise channel

		// The edge is noticed while advancing, after the sequencer has run - the noise channel has
		// no key-on register, only a length counter being loaded while enabled.
		decoder.advance (2000u);

		const auto noise = decoder.channelState (3);

		check (noise.hitCount == 1, "the gate going true counts as one hit");
		check (noise.hasPitch, "the noise channel has a pitch at every period index");
		check (noise.period == 0, "and index 0 is a legal one, not an absence");

		ChipShapeHints hints;
		hints.waveKind = (int) waveform::Kind::noise;

		const auto row = channelFromChip (noise, decoder.noteTable (3), hints, "2A03", "Noise");

		// 38 is D2, the first entry of the noise table.
		check (row.note == 38, "so the slowest noise rate reads as a note");
	}

	/** A pulse channel's hits.

		Loading the length counter is the only way this chip starts a channel sounding, so it is the
		key-on - and a driver holding one note rewrites it every frame. Counted for the display, where
		a gate reading can fall between two snapshots and lose the note entirely.
	*/
	void testNesPulseHitCount (void)
	{
		std::printf ("  the 2A03's pulse hit count\n");

		using toybox::chips::ChipConfig;
		using toybox::chips::NesApuDecoder;
		using toybox::chips::RegisterWrite;

		NesApuDecoder decoder;
		decoder.reset (ChipConfig { 1789773, 44100.0 });

		const auto write = [&decoder] (uint8_t reg, uint8_t value)
		{
			decoder.write (RegisterWrite { 0, reg, value, 0, 0 });
		};

		write (0x00, 0x0F);		// constant volume, duty 0
		write (0x02, 0x40);		// timer low
		write (0x03, 0x08);		// length load: the key-on

		check (decoder.channelState (0).hitCount == 1, "loading the length counter counts as a hit");

		write (0x03, 0x08);		// the same write again, as a driver holding a note does
		check (decoder.channelState (0).hitCount == 2,
			   "and every load counts - which is what a held note looks like from here");
	}

	/** **The sweep's silence lasts one frame, not the rest of the song.**

		`clockSweep` used to write `pulse.muted = true` and nothing ever wrote `false`. The hardware
		decides this every half frame: a sweep whose target period overflows 0x7FF silences the channel
		*for that frame*, and the next frame re-evaluates. Sticky, one overflow early in a song removed
		the channel from every note the extractor produced afterwards - which is how `01 Good Morning`'s
		Square 1 lost its sound while the mixer and the keyboard page both still showed it.

		Two claims, and the second is the one that matters: it goes silent, and it comes back.
	*/
	void testNesSweepSilenceIsPerFrame (void)
	{
		std::printf ("  the 2A03's sweep silences one frame at a time\n");

		using toybox::chips::ChipConfig;
		using toybox::chips::NesApuDecoder;
		using toybox::chips::RegisterWrite;

		NesApuDecoder decoder;
		decoder.reset (ChipConfig { 1789773, 44100.0 });

		const auto write = [&decoder] (uint8_t reg, uint8_t value)
		{
			decoder.write (RegisterWrite { 0, reg, value, 0, 0 });
		};

		write (0x00, 0x3F);		// duty 2, length halt, constant volume 15
		write (0x01, 0x81);		// sweep on, divider period 0, shift 1
		write (0x02, 0xF8);		// timer low
		write (0x03, 0x07);		// timer high 7 -> 0x7F8, and the length load

		// 0x7F8 + (0x7F8 >> 1) = 0xBF4, past the 11-bit range: the hardware mutes the channel.
		check (decoder.channelState (0).gate, "the pulse sounds until the sweep runs");

		// Two frame-sequencer steps; the second one is a half frame, which clocks the sweep.
		decoder.advance (400);
		check (! decoder.channelState (0).gate, "a sweep that overflows silences the channel");

		// **Turning the sweep off brings it back on the next frame.** Without this line the flag
		// could be sticky again and everything above would still pass.
		write (0x01, 0x00);
		decoder.advance (800);
		check (decoder.channelState (0).gate,
			   "and clearing the sweep brings it back - the flag describes this frame");
	}
}

void runNesTests (void)
{
	testPulseNote ();
	testPitchChange ();
	testNesVibratoBecomesAPitchBend ();
	testLengthCounterEndsTheNote ();
	testTriangle ();
	testNoiseIsADrum ();
	testSecondPulseIsASeparateChannel ();
	testSilenceProducesNoNotes ();
	testNesDpcmSampleIdentity ();
	testNesNoisePitch ();
	testNesPulseHitCount ();
	testNesSweepSilenceIsPerFrame ();
}
