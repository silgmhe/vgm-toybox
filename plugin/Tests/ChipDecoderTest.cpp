// Chip-level tests: register writes in, notes out - no libvgm, no JUCE, no audio device.
//
// This is the layer the rest of the MIDI path trusts: if the 2A03 decoder says A4 lasts one
// second, the encoder will emit exactly that. Nothing here listens to a chip; every expectation
// is a number that follows from the register values.
//
//   cmake --build <build dir> --target vgm_chip_test
//   <build dir>/plugin/vgm_chip_test

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

#include "midi/ChipPlans.h"
#include "midi/SongIr.h"

#include "backends/libvgm/C140Samples.h"
#include "backends/libvgm/C352Samples.h"
#include "backends/libvgm/QSoundSamples.h"
#include "backends/libvgm/K053260Samples.h"
#include "backends/libvgm/K054539Samples.h"

#include "playback/ChannelFromChip.h"
#include "playback/WaveExport.h"
#include "playback/WaveShape.h"

#include "chips/Ay8910Decoder.h"
#include "chips/C140Decoder.h"
#include "chips/C352Decoder.h"
#include "chips/GbcApuDecoder.h"
#include "chips/HuC6280Decoder.h"
#include "chips/K051649Decoder.h"
#include "chips/K053260Decoder.h"
#include "chips/K054539Decoder.h"
#include "chips/QSoundDecoder.h"
#include "chips/Es5503Decoder.h"
#include "chips/MikeyDecoder.h"
#include "chips/Pitch.h"
#include "chips/Ymf271Decoder.h"
#include "chips/Ymf271Tables.h"
#include "chips/Ymf278bDecoder.h"
#include "formats/vgm/VgmSongLoader.h"
#include "chips/Msm5232Decoder.h"
#include "chips/K005289Decoder.h"
#include "chips/VsuDecoder.h"
#include "chips/K007232Decoder.h"
#include "chips/MultiPcmDecoder.h"
#include "chips/Okim6295Decoder.h"
#include "chips/Ga20Decoder.h"
#include "chips/SegaPcmDecoder.h"
#include "chips/NesApuDecoder.h"
#include "chips/NoteExtractor.h"
#include "chips/PokeyDecoder.h"
#include "chips/Rf5c68Decoder.h"
#include "chips/X1_010Decoder.h"
#include "chips/Ymf271Decoder.h"
#include "chips/Ymz280bDecoder.h"
#include "chips/Saa1099Decoder.h"
#include "chips/Sn76489Decoder.h"
#include "chips/WswanDecoder.h"
#include "chips/OplDecoder.h"
#include "chips/OpmDecoder.h"
#include "TestSettings.h"
#include "chips/OpnAdpcmB.h"
#include "chips/OpnDecoder.h"

namespace
{
	using toybox::chips::NoteEvent;
	using toybox::chips::RegisterWrite;

	int failures = 0;

	void check (bool ok, const char* what)
	{
		std::printf (" %s  %s\n", ok ? "OK  " : "FAIL", what);
		if (! ok)
		{
			++failures;
		}
	}

	/** The note the chip actually sounds: the transposition layer plus the sample's own root.

		Before the two layers existed the decoder reported this sum directly, so the older
		expectations ("64 bytes a cycle at 28160 a second is A4") still hold - as a statement about
		the absolute pitch - while `note` alone is now the register-only answer. */
	int absoluteNote (const NoteEvent& note)
	{
		return (int) std::lround ((double) (note.note * 100 + note.rootCents) / 100.0);
	}

	/** Keeps the notes easy to read: `stream.at (44100, 0x03, 0x00)` is a write at one second. */
	struct Stream
	{
		std::vector<RegisterWrite> writes;

		void at (uint32_t time, uint8_t reg, uint8_t value)
		{
			RegisterWrite write;
			write.reg = reg;
			write.value = value;
			write.sampleTime = time;
			writes.push_back (write);
		}

		void at (uint32_t time, uint8_t port, uint8_t reg, uint8_t value)
		{
			RegisterWrite write;
			write.port = port;
			write.reg = reg;
			write.value = value;
			write.sampleTime = time;
			writes.push_back (write);
		}
	};

	std::vector<NoteEvent> run (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::NesApuDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 1789773, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
	}

	uint32_t distance (uint32_t a, uint32_t b)
	{
		return a > b ? a - b : b - a;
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
		const auto performance = toybox::chips::extractPerformance (decoder, stream.writes, 33075);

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

	// --- YM2612 -------------------------------------------------------------------------------

	constexpr uint32_t kYmClock = 7670453;		// the Mega Drive's master clock

	template <typename Decoder>
	std::vector<NoteEvent> runChip (const Stream& stream, uint32_t totalSamples,
									uint32_t clock)
	{
		Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
	}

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
		const auto performance = toybox::chips::extractPerformance (decoder, stream.writes, 66150);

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

	/** **The other memory mode: the driver writes the bytes.** Control 0x07 bit 5 clear selects
		CPU-fed Delta-T - there is no ROM range, the data arrives on `0x0F` and the unit synthesises as
		it lands (`ymdeltat.c:169-171`). The row shows that stream, decoded through the same table, so
		a driver that never names an address still gets a shape.
	*/
	void testY8950CpuFedStream (void)
	{
		using toybox::chips::ChipConfig;
		using toybox::chips::OplDecoder;
		using toybox::chips::RegisterWrite;

		OplDecoder decoder (OplDecoder::Variant::opl2, false);
		decoder.reset (ChipConfig { 3579545u, 44100.0, 1, 0.0 });	// flags bit 0 = Y8950

		const auto write = [&decoder] (uint32_t time, uint8_t reg, uint8_t value)
		{
			RegisterWrite w;
			w.sampleTime = time;
			w.port = 0;
			w.reg = reg;
			w.value = value;
			decoder.write (w);
		};

		write (0, 0x10, 0xF0);		// DELTA-N 0x51F0 -> 15 912.5 Hz
		write (1, 0x11, 0x51);
		write (2, 0x07, 0x80);		// START with bit 5 clear: CPU-managed memory

		check (decoder.channelState (14).wave == nullptr, "nothing to draw until a byte arrives");

		for (int i = 0; i < 4; ++i)
		{
			write ((uint32_t) (3 + i), 0x0F, (uint8_t) (0x12 + i));
		}

		const auto state = decoder.channelState (14);

		check (state.wave != nullptr && state.wave->size () == 8,
			   "four bytes are eight nibbles on the row");
		check (state.sampleRate > 15900.0f && state.sampleRate < 15930.0f,
			   "at the same rate the external mode reports");
		check (state.gate, "and the stream is sounding");

		// A fresh START discards the previous stream rather than appending to it: the next hit is a
		// different sample, even when the driver reuses the same registers.
		write (10, 0x07, 0x80);
		check (decoder.channelState (14).wave == nullptr, "a new stream starts empty again");
	}

	/** **The Y8950's Delta-T row can point at a sample**, unlike the YM2612 DAC: two registers name
		the range and one names the pitch, so the row draws the same bytes the exporter writes.

		The rate is the OPL's own time base - `delta * clock / (72 * 65536)` - and not the OPN's 144.
		`fmopl.c` sets `freqbase = (clock / 72) / rate` and `ymdeltat.c` consumes one nibble per
		overflow, so the same DELTA-N on a 3.58 MHz Y8950 and an 8 MHz OPN is not the same pitch.
	*/
	void testY8950AdpcmRow (void)
	{
		using toybox::chips::ChipConfig;
		using toybox::chips::ChipMemory;
		using toybox::chips::OplDecoder;
		using toybox::chips::RegisterWrite;

		OplDecoder decoder (OplDecoder::Variant::opl2, false);
		decoder.reset (ChipConfig { 3579545u, 44100.0, 1, 0.0 });	// flags bit 0 = Y8950

		std::vector<uint8_t> rom (32768, 0);

		for (std::size_t i = 0; i < rom.size (); ++i)
		{
			rom[i] = (uint8_t) ((i * 31 + 7) & 0xFF);
		}

		ChipMemory memory;
		memory.bytes = &rom;
		decoder.attachMemory (memory);

		const auto write = [&decoder] (uint32_t time, uint8_t reg, uint8_t value)
		{
			RegisterWrite w;
			w.sampleTime = time;
			w.port = 0;
			w.reg = reg;
			w.value = value;
			decoder.write (w);
		};

		write (0, 0x08, 0x00);		// four-byte pages: control2's low bits are 0
		write (1, 0x09, 0x00);		// start page 0
		write (2, 0x0A, 0x00);
		write (3, 0x0B, 0xFF);		// stop page 1023 -> bytes 0..4095
		write (4, 0x0C, 0x03);
		write (5, 0x10, 0xF0);		// DELTA-N 0x51F0
		write (6, 0x11, 0x51);
		write (7, 0x07, 0xA0);		// start

		const auto state = decoder.channelState (14);

		check (state.present && state.wave != nullptr && state.wave->size () == 8192,
			   "the Delta-T row draws two nibbles per byte of the range it names");
		check (state.sampleRate > 15900.0f && state.sampleRate < 15930.0f,
			   "at the OPL's own base: delta * clock / (72 * 65536)");

		// **The exporter decodes these bytes with the same function**, so a value that differs here
		// is a file that differs from the picture.
		std::vector<float> expected;
		toybox::chips::opn::deltaT::decode (rom.data (), 4096, expected);

		bool same = state.wave != nullptr && state.wave->size () == expected.size ();

		for (std::size_t i = 0; same && i < expected.size (); ++i)
		{
			same = std::abs ((*state.wave)[i] - expected[i]) < 1e-6f;
		}

		check (same, "and the exporter's decoder produces the same levels as the panel");
	}

	/** **The device's variant reaches a decoder the registry made.**

		`DecoderRegistry::makeDecoder` default-constructs, and `OplDecoder`'s default is `opl2`. Four
		kinds share that decoder, so the variant has to travel through `ChipConfig::flags` - and it
		did not: a YM2413 was decoded through OPL2's register map, reading `0xA0`/`0xB0` for pitch and
		key-on while an OPLL writes `0x10..0x18` and `0x20..0x28`.

		The visible result was a keyboard row with no note and no key highlight, on a chip whose
		MIDI was correct - because `MidiSequenceBuilder` builds a decoder of its own with the right
		variant, which is why nothing caught this.

		Both halves are asserted: with the flag the row lives, without it the same stream says
		nothing. The second is the one that would have failed before the flag existed.
	*/
	void testOpllVariantReachesTheDecoder (void)
	{
		using toybox::chips::ChipConfig;
		using toybox::chips::OplDecoder;
		using toybox::chips::RegisterWrite;

		const auto write = [] (OplDecoder& decoder, uint32_t time, uint8_t reg, uint8_t value)
		{
			RegisterWrite w;
			w.sampleTime = time;
			w.port = 0;
			w.reg = reg;
			w.value = value;
			decoder.write (w);
		};

		// The OPLL puts its pitch on 0x10..0x18, its block and key-on on 0x20..0x28, and the
		// instrument number on 0x30..0x38. Channel 2 here: fnum 0x169, block 6, key on.
		const auto stream = [] (OplDecoder& decoder)
		{
			return [&decoder] (uint32_t time, uint8_t reg, uint8_t value)
			{
				RegisterWrite w;
				w.sampleTime = time;
				w.port = 0;
				w.reg = reg;
				w.value = value;
				decoder.write (w);
			};
		};

		{
			OplDecoder decoder (OplDecoder::Variant::opl2, false);		// what the registry builds
			decoder.reset (ChipConfig { 3579545u, 44100.0,
										OplDecoder::slotFlag (OplDecoder::Variant::opll), 0.0 });

			const auto at = stream (decoder);
			at (0, 0x32, 0x10);		// channel 2: instrument 1, volume 0
			at (1, 0x12, 0x69);		// FNUM low
			at (2, 0x22, 0x1D);		// key on, block 6, FNUM bit 8

			const auto state = decoder.channelState (2);

			check (state.present, "the flagged decoder has a row for an OPLL channel");
			check (state.gate, "and its 0x20 key-on bit opens the gate");
			check (state.period != 0 && state.block == 6,
				   "with the pitch registers read from 0x10 and 0x20");
		}

		{
			// The same stream against the default: an OPL2 has no registers at those addresses, so
			// the row stays silent. This is the state the YM2413 was shipped in.
			OplDecoder decoder;
			decoder.reset (ChipConfig { 3579545u, 44100.0, 0, 0.0 });

			const auto at = stream (decoder);
			at (0, 0x32, 0x10);
			at (1, 0x12, 0x69);
			at (2, 0x22, 0x1D);

			const auto state = decoder.channelState (2);

			check (state.period == 0 && ! state.gate,
				   "an unflagged decoder reads those addresses as OPL2 operator registers");
		}

		(void) write;
	}

	/** **An OPLL patch is the instrument byte**, not a transcription of the chip's ROM table.

		The chip selects one of fifteen presets by number and the core carries the parameters, so
		capturing the voice means handing back `0x30`'s two halves - which is also why
		`docs/desgin/2026-11-22-opl-visualisation.md` says a table would be an unnecessary risk.

		The user voice is the other case: instrument 0 means the eight global registers, and they have
		to travel *before* the selector, because the core copies them into the channel at the moment
		`0x30` is written.
	*/
	void testOpllPatchIsTheInstrumentByte (void)
	{
		using toybox::chips::ChipConfig;
		using toybox::chips::OplDecoder;
		using toybox::chips::RegisterWrite;
		using toybox::chips::VoicePatch;

		OplDecoder decoder;
		decoder.reset (ChipConfig { 3579545u, 44100.0,
									OplDecoder::slotFlag (OplDecoder::Variant::opll), 0.0 });

		const auto write = [&decoder] (uint8_t reg, uint8_t value)
		{
			RegisterWrite w;
			w.sampleTime = 0;
			w.port = 0;
			w.reg = reg;
			w.value = value;
			decoder.write (w);
		};

		VoicePatch patch;

		// A preset: instrument 5, volume 3.
		write (0x32, 0x53);

		check (decoder.capturePatch (2, patch), "an OPLL voice is captured");
		check (patch.model == toybox::chips::ChipModel::ym2413, "and names the chip");
		check (patch.regs.size () == 1, "as a single register: the preset lives in the chip's own ROM");
		check (patch.regs[0].first == 0x30 && patch.regs[0].second == 0x53,
			   "the selector for channel 0, exactly as the song wrote it");

		// The user voice: instrument 0, so the eight global registers come with it.
		write (0x00, 0x11);
		write (0x04, 0xF0);
		write (0x33, 0x0C);

		check (decoder.capturePatch (3, patch), "the user voice is captured too");
		check (patch.regs.size () == 9, "eight global registers and a selector");
		check (patch.regs[0].first == 0x00 && patch.regs[0].second == 0x11,
			   "the global bytes come first...");
		check (patch.regs[4].first == 0x04 && patch.regs[4].second == 0xF0,
			   "...in register order, so 0x04 stays 0x04");
		check (patch.regs[8].first == 0x30 && patch.regs[8].second == 0x0C,
			   "and the selector last, because the core copies the voice when it is written");

		// A rhythm row is a pulse, not a voice.
		// **A rhythm row does capture now, and it captures a different kind of thing.** It has no
		// pitch and no release: the patch is the trigger bit plus the three level/instrument bytes,
		// and the chip ends the hit by itself. This assertion used to demand `false`.
		check (decoder.capturePatch (9, patch), "a rhythm row captures a one-shot patch");
		check (patch.oneShot && patch.triggerMask == 0x10, "...keyed by the bit for the bass drum");
		check (patch.regs.size () == 9,
			   "...with three drums' worth of f-number, block and level, not a melodic voice");
	}

	/** **An OPL2 patch is nine registers: both operators, four banks each, plus the connection.**

		The envelope lives in `0x60` (attack/decay) and `0x80` (sustain/release), and **the decoder
		read neither before this** - so a patch assembled from the two bytes it did keep would have had
		a zero attack rate on both operators and rendered as silence, with nothing anywhere saying so.
	*/
	void testOpl2PatchIsBothOperators (void)
	{
		using toybox::chips::ChipConfig;
		using toybox::chips::OplDecoder;
		using toybox::chips::RegisterWrite;
		using toybox::chips::VoicePatch;

		OplDecoder decoder;		// the default is opl2, which is what the registry builds
		decoder.reset (ChipConfig { 3579545u, 44100.0, 0, 0.0 });

		const auto write = [&decoder] (uint8_t reg, uint8_t value)
		{
			RegisterWrite w;
			w.sampleTime = 0;
			w.port = 0;
			w.reg = reg;
			w.value = value;
			decoder.write (w);
		};

		write (0x20, 0xA1);		// modulator: 0x20 bank
		write (0x23, 0xB2);		// carrier:   the same bank, slot 3
		write (0x40, 0x11);
		write (0x43, 0x22);
		write (0x60, 0x33);		// attack 3, decay 3
		write (0x63, 0x44);
		write (0x80, 0x55);
		write (0x83, 0x66);
		write (0xC0, 0x0F);		// feedback 7, connection 1

		VoicePatch patch;
		check (decoder.capturePatch (0, patch), "an OPL2 voice is captured");
		check (patch.model == toybox::chips::ChipModel::ym3812, "and names the chip");
		check (patch.regs.size () == 9, "as nine registers: eight operator bytes and the connection");

		const auto at = [&patch] (uint16_t address) -> int
		{
			for (const auto& reg : patch.regs)
			{
				if (reg.first == address)
				{
					return (int) reg.second;
				}
			}

			return -1;
		};

		check (at (0x20) == 0xA1 && at (0x23) == 0xB2, "both operators' 0x20 bank, at channel 0's slots");
		check (at (0x40) == 0x11 && at (0x43) == 0x22, "both operators' level");
		check (at (0x60) == 0x33 && at (0x63) == 0x44, "and the envelope, which was not read before");
		check (at (0x80) == 0x55 && at (0x83) == 0x66, "sustain and release, likewise");
		check (at (0xC0) == 0x0F, "the connection byte, so additive and serial stay different");
		check (at (0x30) == -1 && at (0xE0) == -1,
			   "no OPLL selector and no OPL3 waveform: neither register exists on this chip");

		// A rhythm row is a pulse, not a voice.
		// **The OPL2's rhythm voices borrow channels 6-8.** Their patch is those operators, addressed
		// through the bank's offset windows - so a drum is a one-shot whose registers are the
		// operator set the chip reads for it, not a preset number.
		check (decoder.capturePatch (9, patch), "an OPL2 percussion row captures a one-shot patch");
		check (patch.oneShot && patch.triggerMask == 0x10, "...keyed by the bit for the bass drum");
		check (patch.model == toybox::chips::ChipModel::ym3812, "...and named for the chip");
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
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 22050);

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
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100);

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

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100);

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

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100);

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

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100);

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

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100);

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

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100);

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

		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "the OPNA reaches the same sample 32 bytes at a time: still A4 at its clock");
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
		const auto four = toybox::chips::extractNotes (fourChannel, stream.writes, 22050);

		toybox::chips::OpnDecoder sixChannel (toybox::chips::OpnDecoder::Variant::ym2610b);
		sixChannel.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		const auto six = toybox::chips::extractNotes (sixChannel, stream.writes, 22050);

		// **libvgm emulates the YM2610B for both ids.** The plain part wires four FM voices, but the
		// core models the six-voice revision and this music was written for it, so the decoder keeps
		// all six: marking two absent took their rows away while the mixer kept a fader for each.
		check (four.size() == 2, "the OPNB keys both channels, whichever revision");
		check (six.size() == 2, "the B revision keys both channels");
	}

	/** OPM pitch is KC, not an f-number: block 4 with note code 10 is A4 at the reference
		clock, and a zero operator mask in 0x08 is the key-off. */
	void testOpmPitchAndKey (void)
	{
		Stream stream;
		stream.at (0, 0x28, 0x4A);			// block 4, note code 10
		stream.at (0, 0x08, 0x78);			// all four operators of channel 0
		stream.at (22050, 0x08, 0x00);		// key off

		toybox::chips::OpmDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100);

		check (notes.size() == 1, "one OPM key-on in, one note out");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "KC 0x4A decodes to A4 at the reference clock");
		check (notes[0].logicalChannel == 0, "OPM channel 0 is its own track");
		check (distance (notes[0].endSample, 22050) <= 64, "a zero operator mask ends the note");
	}

	/** The KC pitch is laid out for 3.579545 MHz; a chip running at twice that plays an octave
		higher for the same register value. */
	void testOpmClockScaling (void)
	{
		Stream stream;
		stream.at (0, 0x28, 0x4A);
		stream.at (0, 0x08, 0x78);

		toybox::chips::OpmDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 7159090, 44100.0 });
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 22050);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 81,
			   "a doubled OPM clock lifts the same KC by an octave");
	}

	/** OPL2: FNUM 0x244 with block 4 is A4 at 3.58 MHz, and bit 5 of B0 is the key. */
	void testOpl2PitchAndKey (void)
	{
		Stream stream;
		stream.at (0, 0xA0, 0x44);			// FNUM low (0x244)
		stream.at (0, 0xB0, 0x32);			// FNUM bit 9, block 4, key on
		stream.at (22050, 0xB0, 0x12);		// same pitch, key off

		toybox::chips::OplDecoder decoder (toybox::chips::OplDecoder::Variant::opl2);
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100);

		check (notes.size() == 1, "one OPL2 key-on in, one note out");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "OPL2 FNUM 0x244 block 4 decodes to A4");
		check (notes[0].logicalChannel == 0, "OPL2 channel 0 is its own track");
		check (distance (notes[0].endSample, 22050) <= 64, "clearing B0 bit 5 ends the note");
	}

	/** OPLL puts FNUM bit 8 and the block in 0x20..0x28 and its reference octave is one lower,
		so the same A4 needs FNUM 0x122 there. */
	void testOpllPitch (void)
	{
		Stream stream;
		stream.at (0, 0x10, 0x22);			// FNUM low (0x122)
		stream.at (0, 0x20, 0x19);			// FNUM bit 8, block 4, key on
		stream.at (11025, 0x30, 0x20);		// key off

		toybox::chips::OplDecoder decoder (toybox::chips::OplDecoder::Variant::opll);
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100);

		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "OPLL FNUM 0x122 block 4 decodes to A4");
		check (notes.size() == 1 && distance (notes[0].endSample, 11025) <= 64,
			   "0x30 bit 5 is the OPLL key-off");
	}

	/** An OPL3's second register port addresses the second nine-channel bank, which is the
		ninth track after the first one. */
	void testOpl3SecondBank (void)
	{
		Stream stream;
		stream.at (0, 1, 0xA0, 0x44);		// bank 1, channel 0
		stream.at (0, 1, 0xB0, 0x32);		// key on
		stream.at (11025, 1, 0xB0, 0x12);	// key off

		toybox::chips::OplDecoder decoder (toybox::chips::OplDecoder::Variant::opl3);
		decoder.reset (toybox::chips::ChipConfig { 14318180, 44100.0 });
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100);

		check (notes.size() == 1 && notes[0].logicalChannel == 9,
			   "the OPL3 second port plays channel 9");
		check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
			   "the OPL3 clock is compensated by its divisor");
	}

	/** Rhythm bits are level-triggered: setting bit 4 of 0xBD once is one bass-drum hit on the
		first rhythm track, which is channel 9 of an OPL2. */
	void testOplRhythm (void)
	{
		Stream stream;
		stream.at (0, 0xBD, 0x30);			// rhythm enable + bass drum
		stream.at (22050, 0xBD, 0x20);		// drum bit cleared

		toybox::chips::OplDecoder decoder (toybox::chips::OplDecoder::Variant::opl2);
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100);

		check (notes.size() == 1 && notes[0].logicalChannel == 9,
			   "an OPL2 rhythm bit is one hit on channel 9");
		check (notes.size() == 1 && notes[0].isDrum, "the rhythm track is a drum track");
	}

	// --- Game Boy DMG -------------------------------------------------------------------------

	constexpr uint32_t kGbClock = 4194304;		// the DMG's CPU clock

	std::vector<NoteEvent> runGb (const Stream& stream, uint32_t totalSamples)
	{
		return runChip<toybox::chips::GbcApuDecoder> (stream, totalSamples, kGbClock);
	}

	/** Pulse 1 at A4: 131072 / (2048 - 1750) = 439.8 Hz. The envelope holds at 15, so only the
		power switch or the length counter can end the note. */
	void startGbA4 (Stream& stream, uint32_t time, uint8_t envelope = 0xF0,
					bool lengthEnable = false, uint8_t lengthLoad = 0)
	{
		// the trigger seeds the counter from the length load, so that write goes first
		stream.at (time, 0x01, (uint8_t) (0x80 | (lengthLoad & 0x3F)));	// duty 2
		stream.at (time, 0x02, envelope);	// NR12
		stream.at (time, 0x03, 0xD6);		// frequency 1750 low
		stream.at (time, 0x04, (uint8_t) (0x86 | (lengthEnable ? 0x40 : 0)));
	}

	void testGbPulseNote (void)
	{
		Stream stream;
		stream.at (0, 0x16, 0x80);			// NR52: sound on
		startGbA4 (stream, 0);
		stream.at (44100, 0x16, 0x00);		// power off

		const auto notes = runGb (stream, 88200);

		check (notes.size() == 1, "one Game Boy pulse note in, one note out");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "frequency 1750 decodes to A4");
		check (notes[0].startSample == 0, "the note starts with the trigger");
		check (distance (notes[0].endSample, 44100) <= 128, "the power switch ends the note");
		check (notes[0].velocity == 127, "envelope volume 15 is full velocity");
		check (notes[0].logicalChannel == 0, "pulse 1 is channel 0");
		check (notes[0].channelKind == toybox::chips::ChannelKind::gbPulse, "the note carries the GB family");
	}

	void testGbLengthCounterEndsTheNote (void)
	{
		Stream stream;
		stream.at (0, 0x16, 0x80);
		startGbA4 (stream, 0, 0xF0, true, 48);	// length load 48: the counter starts at 16

		const auto notes = runGb (stream, 44100);

		check (notes.size() == 1, "nothing but the length counter ends the note");
		if (notes.empty())
		{
			return;
		}

		// 16 length clocks at 256 Hz, the first one 86 samples in: 86 + 15 * 172.3 = 2670
		check (distance (notes[0].endSample, 2670) <= 200,
			   "the length counter ends the note by itself");
	}

	void testGbEnvelopeDecaysTheNoteAway (void)
	{
		Stream stream;
		stream.at (0, 0x16, 0x80);
		startGbA4 (stream, 0, 0x81);		// initial volume 8, decrease, period 1

		const auto notes = runGb (stream, 44100);

		check (notes.size() == 1, "the envelope, not the driver, ends this note");
		if (notes.empty())
		{
			return;
		}

		// 8 volume steps, two 64 Hz clocks each, first envelope clock 689 samples in
		check (distance (notes[0].endSample, 11024) <= 300,
			   "the envelope runs down at 64 Hz and silences the channel");
		check (notes[0].velocity == 68, "the note keeps the volume it was triggered at");
	}

	void testGbWaveChannel (void)
	{
		Stream stream;
		stream.at (0, 0x16, 0x80);
		stream.at (0, 0x0A, 0x80);			// NR30: wave DAC on
		stream.at (0, 0x0C, 0x20);			// NR32: full volume
		stream.at (0, 0x0D, 0x6B);			// 65536 / (2048 - 1899) = 439.8 Hz
		stream.at (0, 0x0E, 0x87);			// trigger, frequency high 7

		const auto notes = runGb (stream, 22050);

		check (notes.size() == 1, "the wave channel is a tone channel");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "the wave channel divides the clock by 64, so 1899 is A4");
		check (notes[0].logicalChannel == 2, "the wave channel is channel 2");
		check (notes[0].channelKind == toybox::chips::ChannelKind::gbWave, "the note carries the wave family");
		check (notes[0].isDrum == false, "the wave channel is melodic");
	}

	/** **The wave channel's shape is RAM, not a register.** `0xB3` offsets 0x20-0x2F are the sixteen
		bytes of 0xFF30-0xFF3F; two 4-bit steps share a byte and - the reverse of the WonderSwan - an
		**even** step takes the **high** nibble. */
	void testGbWaveTable (void)
	{
		toybox::chips::GbcApuDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { kGbClock, 44100.0 });

		toybox::chips::RegisterWrite write;
		write.reg = 0x16;					// NR52: sound on
		write.value = 0x80;
		decoder.write (write);

		// byte i = (i << 4) | (15 - i): step 0 is high nibble 0, step 1 low nibble 15
		for (int i = 0; i < 16; ++i)
		{
			write.reg = (uint8_t) (0x20 + i);
			write.value = (uint16_t) ((i << 4) | (15 - i));
			decoder.write (write);
		}

		write.reg = 0x0A;					// NR30: wave DAC on
		write.value = 0x80;
		decoder.write (write);
		write.reg = 0x0C;					// NR32: full volume
		write.value = 0x20;
		decoder.write (write);
		write.reg = 0x0D;					// frequency 1024
		write.value = 0x00;
		decoder.write (write);
		write.reg = 0x0E;
		write.value = 0x84;					// trigger, frequency high 4
		decoder.write (write);

		const auto state = decoder.channelState (toybox::chips::GbcApuDecoder::wave);

		check (state.wave != nullptr && state.wave->size () == 32,
			   "the row carries the channel's thirty-two steps");
		check (state.tableWave, "and says it is one cycle, not a recording");

		if (state.wave != nullptr && state.wave->size () == 32)
		{
			check (std::abs ((*state.wave)[0] + 1.0f) < 1e-6f,
				   "an even step takes the high nibble: 0 is the bottom of the range");
			check (std::abs ((*state.wave)[1] - 0.875f) < 1e-6f,
				   "and an odd step the low one: 15 is one step below full scale");
			check (std::abs ((*state.wave)[2] + 0.875f) < 1e-6f,
				   "the next byte continues the pair");
		}

		check (std::abs (state.sampleRate - (float) (kGbClock / (2.0 * 1024.0))) < 1.0f,
			   "and the rate is clock / (2 * (2048 - f)), the counter's own step rate");
	}

	void testGbNoiseIsADrum (void)
	{
		Stream fast;
		fast.at (0, 0x16, 0x80);
		fast.at (0, 0x11, 0xF0);			// NR42: volume 15
		fast.at (0, 0x12, 0x00);			// NR43: shift 0, divisor 8 - the highest frequency
		fast.at (0, 0x13, 0x80);			// trigger

		Stream slow;
		slow.at (0, 0x16, 0x80);
		slow.at (0, 0x11, 0xF0);
		slow.at (0, 0x12, 0x80);			// shift 8: 256 times lower
		slow.at (0, 0x13, 0x80);

		const auto fastNotes = runGb (fast, 22050);
		const auto slowNotes = runGb (slow, 22050);

		check (fastNotes.size() == 1 && slowNotes.size() == 1, "one noise hit each");
		if (fastNotes.empty() || slowNotes.empty())
		{
			return;
		}

		check (fastNotes[0].isDrum, "the noise channel is a drum track");
		check (fastNotes[0].logicalChannel == 3, "the noise is channel 3");
		check (fastNotes[0].channelKind == toybox::chips::ChannelKind::gbNoise, "the note carries the noise family");
		check (absoluteNote (fastNotes[0]) == 38, "the fastest noise lands on the first drum key");
		check (slowNotes[0].note > fastNotes[0].note, "a slower noise lands on a higher drum key");
	}

	void testGbSilenceWithoutPower (void)
	{
		Stream stream;
		startGbA4 (stream, 0);				// never turns NR52 on

		check (runGb (stream, 22050).empty(), "an APU that was never powered on makes no notes");
	}

	// ---- HuC6280 (PC Engine) ----

	std::vector<NoteEvent> runC6280 (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::HuC6280Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
	}

	/** Register 0x00 selects the channel, 0x02/0x03 hold its 12-bit divider, 0x04 enables it. */
	void startC6280Note (Stream& stream, uint32_t time, uint8_t channel, int frequency)
	{
		stream.at (time, 0x00, channel);
		stream.at (time, 0x02, (uint8_t) (frequency & 0xFF));
		stream.at (time, 0x03, (uint8_t) ((frequency >> 8) & 0x0F));
		stream.at (time, 0x04, 0x9F);		// enable, volume 31
	}

	void testC6280WaveNote (void)
	{
		Stream stream;
		startC6280Note (stream, 0, 0, 254);		// 3579545 / (32 * 254) = 440.4 Hz

		const auto notes = runC6280 (stream, 22050);

		check (notes.size() == 1, "one wave note");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69, "divider 254 decodes to A4");
		check (notes[0].logicalChannel == 0, "the selected channel is channel 0");
		check (notes[0].channelKind == toybox::chips::ChannelKind::c6280Wave, "the note carries the wave family");
		check (notes[0].velocity == 127, "volume 31 is full velocity");
		check (! notes[0].isDrum, "a wave channel is melodic");
	}

	void testC6280SelectsOneChannel (void)
	{
		Stream stream;
		startC6280Note (stream, 0, 0, 254);		// A4
		startC6280Note (stream, 0, 2, 508);		// 3579545 / (32 * 508) = 220.2 Hz, A3

		const auto notes = runC6280 (stream, 22050);

		check (notes.size() == 2, "two selected channels play two notes");
		if (notes.size() != 2)
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69 && notes[0].logicalChannel == 0,
			   "the first note keeps its own channel");
		check (absoluteNote (notes[1]) == 57 && notes[1].logicalChannel == 2,
			   "the high nibble of the divider reaches channel 2");
	}

	void testC6280NoiseIsADrum (void)
	{
		// channel 4 with noise on; the rate field counts down, so 0x1F is the fastest
		Stream fast;
		fast.at (0, 0x00, 0x04);
		fast.at (0, 0x04, 0x9F);
		fast.at (0, 0x07, 0x9F);

		Stream slow;
		slow.at (0, 0x00, 0x04);
		slow.at (0, 0x04, 0x9F);
		slow.at (0, 0x07, 0x80);

		const auto fastNotes = runC6280 (fast, 22050);
		const auto slowNotes = runC6280 (slow, 22050);

		check (fastNotes.size() == 1 && slowNotes.size() == 1, "one noise hit each");
		if (fastNotes.empty() || slowNotes.empty())
		{
			return;
		}

		check (fastNotes[0].isDrum, "the noise channel is a drum track");
		check (fastNotes[0].logicalChannel == 4, "the noise is channel 4");
		check (absoluteNote (fastNotes[0]) == 38, "the fastest noise lands on the first drum key");
		check (slowNotes[0].note > fastNotes[0].note, "a slower rate lands on a higher drum key");
	}

	void testC6280NoiseOnlyOnTheLastTwoChannels (void)
	{
		// the same register on channel 0: the core ignores it there, so the divider still decides
		Stream stream;
		startC6280Note (stream, 0, 0, 254);
		stream.at (0, 0x07, 0x9F);

		const auto notes = runC6280 (stream, 22050);

		check (notes.size() == 1, "channel 0 stays a tone channel");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 69 && ! notes[0].isDrum, "the noise bit does nothing on channel 0");
	}

	/** The row draws the table the driver loaded, at the rate the counter walks it.

		The chip's wavetable is thirty-two steps of five bits, unsigned and centred on 16; the tone is
		that table walked at `clock / f` steps a second, which is why the note divides by `32 * f`.
	*/
	void testC6280WaveTable (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0x00);				// channel 0, still silent
		for (int i = 0; i < 32; ++i)
		{
			stream.at (0, 0x06, (uint8_t) i);	// the table, loaded while the channel is off
		}
		stream.at (0, 0x02, 254);				// A4: 3579545 / (32 * 254) = 440.4 Hz
		stream.at (0, 0x03, 0x00);
		stream.at (0, 0x04, 0x9F);				// key on, volume 31

		toybox::chips::HuC6280Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr && state.wave->size () == 32,
			   "the row carries the channel's thirty-two steps");
		check (state.tableWave, "and says it is one cycle, not a recording");

		if (state.wave != nullptr && state.wave->size () == 32)
		{
			check (std::abs ((*state.wave)[0] + 1.0f) < 1e-6f, "step 0 is the bottom of the range");
			check (std::abs ((*state.wave)[16]) < 1e-6f, "step 16 is the midpoint, not full scale");
			check (std::abs ((*state.wave)[31] - 0.9375f) < 1e-6f,
				   "step 31 is one sixteenth below full scale");
		}

		check (std::abs (state.sampleRate - 3579545.0f / 254.0f) < 1.0f,
			   "and the rate is clock / divider, the counter's own step rate");
	}

	/** Where the next `0x06` write lands: only a silent channel advances the index, and DDA off
		resets it. Copying this is what keeps the row's shape aligned with what the chip plays. */
	void testC6280WaveIndex (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0x00);
		stream.at (0, 0x06, 0x00);				// silent: writes step 0, index -> 1
		stream.at (0, 0x06, 0x00);				// step 1, index -> 2
		stream.at (0, 0x06, 0x00);				// step 2, index -> 3
		stream.at (0, 0x04, 0x9F);				// key on at index 3
		stream.at (0, 0x06, 0x1F);				// keyed: rewrites step 3, does not advance
		stream.at (0, 0x04, 0xC0);				// DDA on
		stream.at (0, 0x04, 0x80);				// DDA off: index back to 0
		stream.at (0, 0x06, 0x00);				// so this writes step 0 again

		toybox::chips::HuC6280Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr && state.wave->size () == 32, "the table is still there");

		if (state.wave != nullptr && state.wave->size () == 32)
		{
			check (std::abs ((*state.wave)[0] + 1.0f) < 1e-6f,
				   "DDA off put the pointer back, so the last write landed on step 0");
			check (std::abs ((*state.wave)[3] - 0.9375f) < 1e-6f,
				   "and the keyed write stayed on the step it was playing");
		}
	}

	/** A channel switched to noise says so, keeps its drum key, and has no table to draw. */
	void testC6280NoiseKind (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0x04);
		stream.at (0, 0x04, 0x9F);
		stream.at (0, 0x07, 0x9F);				// noise on, fastest rate

		toybox::chips::HuC6280Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		check (decoder.channelKind (4) == toybox::chips::ChannelKind::c6280Noise,
			   "channel 4 reports the noise generator, not a table");
		check (decoder.isDrum (4), "and stays a drum track");
		check (decoder.channelState (4).wave == nullptr, "with nothing for the row to draw as a table");
		check (decoder.channelKind (0) == toybox::chips::ChannelKind::c6280Wave,
			   "the other channels keep their wave kind");
	}

	/** One SCC access as the loader hands it over: the latch (register number) on the even offset,
		then the data on the odd one. `block` is the VGM port: 0/4 wave, 1 frequency, 2 volume, 3 key. */
	void sccWrite (Stream& stream, uint32_t time, int block, uint8_t reg, uint8_t value)
	{
		stream.at (time, (uint8_t) ((block << 1) | 0), reg);
		stream.at (time, (uint8_t) ((block << 1) | 1), value);
	}

	/** The row draws the channel's waveform RAM: thirty-two signed bytes walked at
		`2 * clock / (f + 1)` steps a second. */
	void testSccWaveTable (void)
	{
		constexpr uint32_t clock = 1789772;		// the MSX SCC clock these files carry

		Stream stream;
		for (int i = 0; i < 32; ++i)
		{
			sccWrite (stream, 0, 0, (uint8_t) i, (uint8_t) (i * 8 - 128));	// -128 .. +120
		}
		sccWrite (stream, 0, 1, 0x00, 254);		// ch0 frequency low
		sccWrite (stream, 0, 1, 0x01, 0x00);	// high nibble
		sccWrite (stream, 0, 2, 0x00, 0x0F);	// volume 15
		sccWrite (stream, 0, 3, 0x00, 0x01);	// key on channel 0

		toybox::chips::K051649Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0, 0, 0.0 });

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		const auto state = decoder.channelState (0);

		check (state.wave != nullptr && state.wave->size () == 32,
			   "the SCC row carries the channel's thirty-two steps");
		check (state.tableWave, "and says it is one cycle, not a recording");

		if (state.wave != nullptr && state.wave->size () == 32)
		{
			check (std::abs ((*state.wave)[0] + 1.0f) < 1e-6f, "signed 0x80 is the bottom of the range");
			check (std::abs ((*state.wave)[16]) < 1e-6f, "0x00 is the midpoint");
			check (std::abs ((*state.wave)[31] - 0.9375f) < 1e-6f, "0x78 is just below full scale");
		}

		check (std::abs (state.sampleRate - (float) (2.0 * clock / 255.0)) < 2.0f,
			   "and the rate is two clocks per step, the counter's own step rate");
	}

	/** SCC mode shares one table between channels 3 and 4: one write lands in both, whichever of the
		two waveform ports it arrived on. */
	void testSccSharedChannelFour (void)
	{
		Stream stream;
		sccWrite (stream, 0, 0, 0x60, 0x40);		// channel 3/4 table, step 0
		sccWrite (stream, 0, 4, 0x80, 0x80);		// the SCC+ half, still shared in SCC mode

		toybox::chips::K051649Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 1789772, 44100.0, 0, 0.0 });

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		const auto three = decoder.channelState (3);
		const auto four = decoder.channelState (4);

		check (three.wave != nullptr && four.wave != nullptr, "both shared channels have a table");
		check (three.wave == four.wave, "SCC mode draws channels 3 and 4 from the same bytes");
		check (three.wave != nullptr && std::abs ((*three.wave)[0] + 1.0f) < 1e-6f,
			   "the second write overwrote step 0 for both");
	}

	/** SCC+ gives channel 4 its own half, so the two channels stop sharing. */
	void testSccPlusKeepsChannelFourSeparate (void)
	{
		Stream stream;
		sccWrite (stream, 0, 0, 0x60, 0x40);		// channel 3, step 0
		sccWrite (stream, 0, 0, 0x80, 0x80);		// channel 4, step 0 in SCC+ layout

		toybox::chips::K051649Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 1789772, 44100.0, 1, 0.0 });	// flags bit 0 = SCC+

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		const auto three = decoder.channelState (3);
		const auto four = decoder.channelState (4);

		check (three.wave != nullptr && four.wave != nullptr, "both channels have a table");
		check (three.wave != four.wave, "SCC+ keeps channel 4's table apart from channel 3's");
		check (three.wave != nullptr && std::abs ((*three.wave)[0] - 0.5f) < 1e-6f,
			   "channel 3 keeps its own step 0");
		check (four.wave != nullptr && std::abs ((*four.wave)[0] + 1.0f) < 1e-6f,
			   "and channel 4 keeps the byte written at 0x80");
	}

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

	// ---- K051649 / SCC ----

	std::vector<NoteEvent> runScc (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::K051649Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
	}

	/** Every SCC access is a latch (even offset) and then a value (the offset after it). */
	void setSccRegister (Stream& stream, uint32_t time, uint8_t group, uint8_t latch,
						 uint8_t value)
	{
		stream.at (time, (uint8_t) (group * 2), latch);
		stream.at (time, (uint8_t) (group * 2 + 1), value);
	}

	void testSccWaveNote (void)
	{
		Stream stream;
		setSccRegister (stream, 0, 0x02, 0x00, 0x0F);		// volume 15 on channel 0
		setSccRegister (stream, 0, 0x01, 0x00, 0xFC);		// divider low: 0xFC = 252
		setSccRegister (stream, 0, 0x01, 0x01, 0x01);		// divider high: 0x1FC = 508
		setSccRegister (stream, 0, 0x03, 0x00, 0x01);		// key on channel 0

		const auto notes = runScc (stream, 22050);

		check (notes.size() == 1, "the key mask starts one note");
		if (notes.empty())
		{
			return;
		}

		// 3579545 / (16 * 509) = 439.5 Hz
		check (absoluteNote (notes[0]) == 69, "divider 508 is A4");
		check (notes[0].logicalChannel == 0, "the latch selected channel 0");
		check (notes[0].channelKind == toybox::chips::ChannelKind::sccWave, "the note carries the wave family");
		check (notes[0].velocity == 127, "volume 15 is full velocity");
	}

	void testSccKeyMaskEndsTheNote (void)
	{
		Stream stream;
		setSccRegister (stream, 0, 0x02, 0x00, 0x0F);
		setSccRegister (stream, 0, 0x01, 0x00, 0xFC);
		setSccRegister (stream, 0, 0x01, 0x01, 0x01);
		setSccRegister (stream, 0, 0x03, 0x00, 0x01);
		setSccRegister (stream, 22050, 0x03, 0x00, 0x00);	// key off

		const auto notes = runScc (stream, 44100);

		check (notes.size() == 1, "the key mask, not a timer, ends the note");
		if (notes.empty())
		{
			return;
		}

		check (distance (notes[0].endSample, 22050) <= 128, "the note ends with the key off");
	}

	void testSccLatchPicksTheChannel (void)
	{
		Stream stream;
		setSccRegister (stream, 0, 0x02, 0x01, 0x0F);		// volume 15 on channel 1
		setSccRegister (stream, 0, 0x01, 0x02, 0xFE);		// channel 1, low byte 254
		setSccRegister (stream, 0, 0x01, 0x03, 0x00);		// channel 1, high nibble 0
		setSccRegister (stream, 0, 0x03, 0x00, 0x02);		// key on channel 1

		const auto notes = runScc (stream, 22050);

		check (notes.size() == 1, "one note from the other channel");
		if (notes.empty())
		{
			return;
		}

		// 3579545 / (16 * 255) = 877.3 Hz
		check (absoluteNote (notes[0]) == 81, "divider 254 is A5");
		check (notes[0].logicalChannel == 1, "the frequency latch selected channel 1");
	}

	void testSccSilentWithoutVolume (void)
	{
		Stream stream;
		setSccRegister (stream, 0, 0x01, 0x00, 0xFC);
		setSccRegister (stream, 0, 0x01, 0x01, 0x01);
		setSccRegister (stream, 0, 0x03, 0x00, 0x01);		// key on, volume still 0

		check (runScc (stream, 22050).empty(), "a keyed channel at volume 0 makes no note");
	}

	// ---- SAA1099 ----

	std::vector<NoteEvent> runSaa (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::Saa1099Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 8000000, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
	}

	void testSaaSquareNote (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0xFF);			// amplitude: both sides 15
		stream.at (0, 0x08, 227);			// frequency 227 at octave 3
		stream.at (0, 0x10, 0x33);			// octave 3 for both channels of the pair
		stream.at (0, 0x14, 0x01);			// tone on channel 0
		stream.at (0, 0x1C, 0x01);			// the chip-wide enable

		const auto notes = runSaa (stream, 22050);

		check (notes.size() == 1, "one square note");
		if (notes.empty())
		{
			return;
		}

		// 8000000 * 8 / (512 * (511 - 227)) = 440.1 Hz
		check (absoluteNote (notes[0]) == 69, "octave 3 and frequency 227 are A4");
		check (notes[0].logicalChannel == 0, "the note is on channel 0");
		check (notes[0].channelKind == toybox::chips::ChannelKind::saaSquare, "the note carries the SAA family");
		check (notes[0].velocity == 127, "amplitude 15 is full velocity");
		check (! notes[0].isDrum, "a tone channel is melodic");
	}

	void testSaaOctaveIsAnOctave (void)
	{
		Stream low;
		low.at (0, 0x00, 0xFF);
		low.at (0, 0x08, 227);
		low.at (0, 0x10, 0x33);
		low.at (0, 0x14, 0x01);
		low.at (0, 0x1C, 0x01);

		Stream high = low;
		high.writes[2].value = 0x44;		// octave 4

		const auto lowNotes = runSaa (low, 22050);
		const auto highNotes = runSaa (high, 22050);

		check (lowNotes.size() == 1 && highNotes.size() == 1, "one note each");
		if (lowNotes.empty() || highNotes.empty())
		{
			return;
		}

		check (highNotes[0].note == lowNotes[0].note + 12, "one octave up doubles the pitch");
	}

	void testSaaNeedsTheChipEnable (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0xFF);
		stream.at (0, 0x08, 227);
		stream.at (0, 0x10, 0x33);
		stream.at (0, 0x14, 0x01);			// everything but register 0x1C

		check (runSaa (stream, 22050).empty(), "a disabled chip is silent");
	}

	void testSaaNoiseOnlyChannelIsADrum (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0xFF);
		stream.at (0, 0x15, 0x01);			// noise on channel 0
		stream.at (0, 0x16, 0x00);			// both noise generators on their fastest rate
		stream.at (0, 0x1C, 0x01);

		const auto notes = runSaa (stream, 22050);

		check (notes.size() == 1, "noise alone still carries a note");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].isDrum, "a noise-only channel is a drum track");
		check (absoluteNote (notes[0]) == 38, "the fastest noise generator lands on the first drum key");
	}

	void testSaaNoiseRatePicksTheDrumKey (void)
	{
		Stream slow;
		slow.at (0, 0x00, 0xFF);
		slow.at (0, 0x15, 0x01);
		slow.at (0, 0x16, 0x02);			// generator 0 at its slowest rate
		slow.at (0, 0x1C, 0x01);

		const auto notes = runSaa (slow, 22050);

		check (notes.size() == 1, "one drum hit");
		if (notes.empty())
		{
			return;
		}

		check (absoluteNote (notes[0]) == 42, "a slower generator lands on a higher drum key");
	}

	// ---- POKEY ----

	std::vector<NoteEvent> runPokey (const Stream& stream, uint32_t totalSamples)
	{
		toybox::chips::PokeyDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 1789772, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
	}

	void testPokeySquareNote (void)
	{
		Stream stream;
		stream.at (0, 0x00, 72);			// AUDF1: divider 73
		stream.at (0, 0x01, 0x0F);			// AUDC1: distortion 0, volume 15

		const auto notes = runPokey (stream, 22050);

		check (notes.size() == 1, "one divider note");
		if (notes.empty())
		{
			return;
		}

		// (1789772 / 28) / (2 * 73) = 437.8 Hz
		check (absoluteNote (notes[0]) == 69, "divider 72 in the 64 kHz mode is A4");
		check (notes[0].logicalChannel == 0, "the note is on channel 0");
		check (notes[0].channelKind == toybox::chips::ChannelKind::pokeySquare, "the note carries the POKEY family");
		check (notes[0].velocity == 127, "volume 15 is full velocity");
	}

	void testPokeyClockModeChangesThePitch (void)
	{
		Stream fast;
		fast.at (0, 0x00, 72);
		fast.at (0, 0x01, 0x0F);

		Stream slow = fast;
		slow.at (0, 0x08, 0x01);			// AUDCTL: 15 kHz base clock

		const auto fastNotes = runPokey (fast, 22050);
		const auto slowNotes = runPokey (slow, 22050);

		check (fastNotes.size() == 1 && slowNotes.size() == 1, "one note each");
		if (fastNotes.empty() || slowNotes.empty())
		{
			return;
		}

		// 114 / 28 is two octaves and a bit: the same divider lands far lower
		check (slowNotes[0].note < fastNotes[0].note - 12, "the 15 kHz clock lowers the pitch");
	}

	void testPokeyJoinedPairIsOneVoice (void)
	{
		Stream stream;
		stream.at (0, 0x00, 0x00);			// AUDF1 low byte 0
		stream.at (0, 0x01, 0x0F);			// AUDC1 volume 15
		stream.at (0, 0x02, 0x01);			// AUDF2 high byte 1
		stream.at (0, 0x08, 0x10);			// AUDCTL: join channels 1 and 2

		const auto notes = runPokey (stream, 22050);

		check (notes.size() == 1, "a joined pair is one voice");
		if (notes.empty())
		{
			return;
		}

		// 16-bit divider 0x100 + 1; 63920 / (2 * 257) = 124.4 Hz
		check (notes[0].logicalChannel == 0, "the pair reports on its low channel");
		check (absoluteNote (notes[0]) == 47, "the 16-bit divider is B2");
	}

	void testPokeyVolumeOnlyIsSilent (void)
	{
		Stream stream;
		stream.at (0, 0x00, 72);
		stream.at (0, 0x01, 0x1F);			// AUDC1 bit 4: a DC level, not a tone

		check (runPokey (stream, 22050).empty(), "volume-only mode makes no note");
		}

		// ---- WonderSwan ----

		std::vector<NoteEvent> runWswan (const Stream& stream, uint32_t totalSamples,
										 uint32_t clock = 3072000)
		{
			toybox::chips::WswanDecoder decoder;
			decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
			return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
		}

		void testWswanWaveNote (void)
		{
			Stream stream;
			stream.at (0, 0x80, 0x26);			// channel 0 divider 1830
			stream.at (0, 0x81, 0x07);
			stream.at (0, 0x88, 0xFF);			// full volume on both sides
			stream.at (0, 0x90, 0x01);			// channel 0 on

			const auto notes = runWswan (stream, 22050);

			check (notes.size() == 1, "one WonderSwan wave note");
			if (notes.empty())
			{
				return;
			}

			// 3072000 / (32 * (2048 - 1830)) = 440.4 Hz
			check (absoluteNote (notes[0]) == 69, "divider 1830 is A4");
			check (notes[0].logicalChannel == 0, "the note is on channel 0");
			check (notes[0].channelKind == toybox::chips::ChannelKind::wsWave,
				   "the note carries the WonderSwan family");
			check (notes[0].velocity == 127, "volume 15 is full velocity");

			const auto fallback = runWswan (stream, 22050, 0);
			check (fallback.size() == 1 && absoluteNote (fallback[0]) == 69,
				   "a header without a clock falls back to 3.072 MHz");
		}

		void testWswanEnableBitEndsTheNote (void)
		{
			Stream stream;
			stream.at (0, 0x80, 0x26);
			stream.at (0, 0x81, 0x07);
			stream.at (0, 0x88, 0xFF);
			stream.at (0, 0x90, 0x01);
			stream.at (11025, 0x90, 0x00);		// clear the enable bit: no key-off register exists

			const auto notes = runWswan (stream, 22050);

			check (notes.size() == 1, "clearing the enable bit ends the note");
			if (notes.empty())
			{
				return;
			}

			// the extractor polls every 64 samples, so the end lands on the next poll
			check (notes[0].endSample >= 11025 && notes[0].endSample <= 11089,
				   "the note ends where the bit was cleared");
		}

		void testWswanSilentWithoutVolume (void)
		{
			Stream stream;
			stream.at (0, 0x80, 0x26);
			stream.at (0, 0x81, 0x07);
			stream.at (0, 0x88, 0x00);			// volume 0
			stream.at (0, 0x90, 0x01);

			check (runWswan (stream, 22050).empty(), "volume 0 makes no note");
		}

		void testWswanNoiseIsADrum (void)
		{
			Stream stream;
			stream.at (0, 0x86, 0x00);			// channel 3 divider 0: the slowest noise rate
			stream.at (0, 0x87, 0x00);
			stream.at (0, 0x8B, 0xFF);
			stream.at (0, 0x90, 0x88);			// channel 3 on, noise on

			const auto notes = runWswan (stream, 22050);

			check (notes.size() == 1, "the noise generator makes one drum note");
			if (notes.empty())
			{
				return;
			}

			check (absoluteNote (notes[0]) == 38, "the slowest noise rate is the base drum key");
			check (notes[0].isDrum, "the noise channel is a drum");
			check (notes[0].channelKind == toybox::chips::ChannelKind::wsNoise,
				   "the note carries the noise family");

			Stream stopped;
			stopped.at (0, 0x86, 0xFF);			// 0xFFFF: the core stops the LFSR too
			stopped.at (0, 0x87, 0xFF);
			stopped.at (0, 0x8B, 0xFF);
			stopped.at (0, 0x90, 0x88);

			check (runWswan (stopped, 22050).empty(), "a stopped noise divider is silent");
		}

		void testWswanNoiseRatePicksTheDrumKey (void)
		{
			Stream slow;
			slow.at (0, 0x86, 0x00);
			slow.at (0, 0x87, 0x00);
			slow.at (0, 0x8B, 0xFF);
			slow.at (0, 0x90, 0x88);

			Stream fast = slow;
			fast.at (0, 0x86, 0xFF);			// channel 3 divider 2047: the fastest rate
			fast.at (0, 0x87, 0x07);

			const auto slowNotes = runWswan (slow, 22050);
			const auto fastNotes = runWswan (fast, 22050);

			check (slowNotes.size() == 1 && fastNotes.size() == 1, "one drum note each");
			if (slowNotes.empty() || fastNotes.empty())
			{
				return;
			}

			check (fastNotes[0].note > slowNotes[0].note + 12, "a faster generator lands on a higher key");
		}

		void testWswanSweepMovesThePitch (void)
		{
			Stream stream;
			stream.at (0, 0x84, 0x26);			// channel 2 divider 1830 = A4
			stream.at (0, 0x85, 0x07);
			stream.at (0, 0x8A, 0xFF);
			stream.at (0, 0x8C, 0xFF);			// sweep step -1
			stream.at (0, 0x8D, 0x00);			// one step every 8192 clocks (~118 samples)
			stream.at (0, 0x90, 0x44);			// channel 2 on, sweep on

			const auto notes = runWswan (stream, 22050);

			check (notes.size() > 2, "a running sweep walks the pitch down through several notes");
			if (notes.size() < 2)
			{
				return;
			}

			check (notes.back().note < notes.front().note - 6, "a negative step lowers the pitch");
		}

		void testWswanVoiceIsAOneShot (void)
		{
			Stream stream;
			stream.at (0, 0x94, 0xFF);			// PCM volume 12/12
			stream.at (0, 0x90, 0x22);			// channel 1 on, voice mode
			stream.at (441, 0x89, 0x80);		// a sound DMA byte

			const auto notes = runWswan (stream, 22050);

			check (notes.size() == 1, "the DMA stream is one trigger, not one note per byte");
			if (notes.empty())
			{
				return;
			}

			check (absoluteNote (notes[0]) == 60, "the voice is a C4 marker");
			check (notes[0].endSample <= 4480, "the marker lasts about 100 ms");
			check (notes[0].channelKind == toybox::chips::ChannelKind::adpcmDrum, "the voice is a sample");
		}

		/** **A WonderSwan table lives in RAM, not in a register.** `0x8F` names the base in 64-byte
		units, the four tables sit sixteen bytes apart, and `0xC6` uploads one byte at a time. Two
		4-bit samples share a byte with the **low** nibble first, and a step is `(nibble - 8) / 8`. */
	void testWswanWaveTable (void)
	{
		toybox::chips::WswanDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3072000, 44100.0 });

		const auto memory = [] (uint16_t address, uint8_t value)
		{
			toybox::chips::RegisterWrite write;
			write.isMemory = true;			// a RAM byte, not a register with the same number
			write.port = (uint8_t) (address >> 8);
			write.reg = (uint8_t) (address & 0xFF);
			write.value = value;
			return write;
		};

		// Channel 0's table: low nibble 15, high nibble 0 - so step 0 is the top of the range and
		// step 1 the bottom, which is the pair that tells the nibble order apart.
		for (int i = 0; i < 16; ++i)
		{
			decoder.write (memory ((uint16_t) (0xC00 + i), (uint8_t) (15 | (i << 4))));
		}

		decoder.write (memory (0xC10, 0xFF));	// channel 1's first byte, for the +0x10 stride

		toybox::chips::RegisterWrite write;
		write.reg = 0x8F;
		write.value = 0x30;						// 0x30 << 6 = 0xC00
		decoder.write (write);

		write.reg = 0x80;						// channel 0 pitch: 2048 - 1024 clocks a step
		write.value = 0x00;
		decoder.write (write);
		write.reg = 0x81;
		write.value = 0x04;
		decoder.write (write);

		write.reg = 0x88;						// channel 0 volume, both sides
		write.value = 0x77;
		decoder.write (write);

		write.reg = 0x90;						// channel 0 on
		write.value = 0x01;
		decoder.write (write);

		const auto first = decoder.channelState (0);
		const auto second = decoder.channelState (1);

		check (first.wave != nullptr && first.wave->size () == 32,
			   "the row carries the channel's thirty-two steps");
		check (first.tableWave, "and says it is one cycle, not a recording");

		if (first.wave != nullptr && first.wave->size () == 32)
		{
			check (std::abs ((*first.wave)[0] - 0.875f) < 1e-6f,
				   "an even step takes the low nibble");
			check (std::abs ((*first.wave)[1] + 1.0f) < 1e-6f,
				   "an odd step takes the high one - the pair is what pins the order");
			check (std::abs ((*first.wave)[2] - 0.875f) < 1e-6f,
				   "and the next byte starts the pair over");
		}

		check (std::abs (first.sampleRate - 3000.0f) < 1.0f,
			   "the rate is clock / (2048 - f), the counter's own step rate");
		check (second.wave != nullptr && std::abs ((*second.wave)[0] - 0.875f) < 1e-6f,
			   "channel 1 reads its own sixteen bytes, 0x10 after channel 0's");
	}

	/** `0x0082` is a byte of RAM; `0x82` is channel 1's pitch low byte. The space flag is the only
		thing that tells them apart - without it, uploading a table at a low address would retune a
		channel instead of loading a shape. */
	void testWswanMemoryIsNotARegister (void)
	{
		toybox::chips::WswanDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3072000, 44100.0 });

		Stream stream;
		stream.at (0, 0x82, 0x00);
		stream.at (0, 0x83, 0x04);			// channel 1: 1024 clocks a step
		stream.at (0, 0x89, 0x77);			// channel 1 volume
		stream.at (0, 0x90, 0x02);			// channel 1 on

		for (const auto& write : stream.writes)
		{
			decoder.write (write);
		}

		check (decoder.channelState (1).period == 1024, "the pitch is set");

		toybox::chips::RegisterWrite ram;
		ram.isMemory = true;
		ram.port = 0x00;
		ram.reg = 0x82;
		ram.value = 0xFF;
		decoder.write (ram);

		check (decoder.channelState (1).period == 1024,
			   "a RAM byte at 0x0082 is not the pitch register it shares a number with");
	}

	// ---- SN76489 ----

		std::vector<NoteEvent> runSn (const Stream& stream, uint32_t totalSamples,
									  uint32_t clock = 3579545)
		{
			toybox::chips::Sn76489Decoder decoder;
			decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
			return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
		}

		/** Channel 0, divider 254: 3579545 / (32 * 254) = 440 Hz. */
		void testSnToneNote (void)
		{
			Stream stream;
			stream.at (0, 0x8E, 0x00);			// latch: channel 0, tone, low nibble 0xE
			stream.at (0, 0x0F, 0x00);			// high six bits: divider 0x0FE
			stream.at (0, 0x90, 0x00);			// channel 0, volume: attenuation 0
			stream.at (22050, 0x9F, 0x00);		// attenuation 15 ends the note

			const auto notes = runSn (stream, 44100);

			check (notes.size() == 1, "one SN76489 tone in, one note out");
			if (notes.empty())
			{
				return;
			}

			check (absoluteNote (notes[0]) == 69, "SN76489 divider 254 decodes to A4");
			check (notes[0].logicalChannel == 0, "SN76489 channel 0 is its own track");
			check (distance (notes[0].endSample, 22050) <= 64, "attenuation 15 ends the note");
		}

		/** The divider is written in two bytes; a lone latch byte must not be read as a whole
			divider, or the second write would shorten the note by an octave instead. */
		void testSnDividerNeedsBothBytes (void)
		{
			Stream stream;
			stream.at (0, 0xAE, 0x00);			// channel 1, tone, low nibble 0xE
			stream.at (0, 0x0F, 0x00);			// high six bits: divider 0x0FE
			stream.at (0, 0xB0, 0x00);			// channel 1 volume

			const auto notes = runSn (stream, 22050);

			check (notes.size() == 1 && absoluteNote (notes[0]) == 69,
				   "the high divider byte belongs to the latch channel");
			check (notes.size() == 1 && notes[0].logicalChannel == 1,
				   "SN76489 channel 1 is its own track");
		}

		/** The noise generator has no pitch: its mode picks a GM drum key. */
		void testSnNoiseIsADrum (void)
		{
			Stream stream;
			stream.at (0, 0xE4, 0x00);			// channel 3: noise, white, rate 0
			stream.at (0, 0xF0, 0x00);			// channel 3 volume

			const auto notes = runSn (stream, 22050);

			check (notes.size() == 1, "one SN76489 noise mode in, one drum note out");
			if (notes.empty())
			{
				return;
			}

			check (notes[0].note >= 35 && notes[0].note <= 81, "the noise mode lands on a drum key");
			check (notes[0].isDrum, "SN76489 channel 3 is a drum track");
			check (notes[0].channelKind == toybox::chips::ChannelKind::sn76489Noise, "the noise has its own family");
		}

		/** Sega parts stop at divider 0 instead of folding it to 0x400, so it must be silence. */
		void testSnZeroDividerIsSilent (void)
		{
			Stream stream;
			stream.at (0, 0x80, 0x00);			// divider low nibble 0
			stream.at (0, 0x00, 0x00);			// divider high bits 0
			stream.at (0, 0x90, 0x00);			// volume

			check (runSn (stream, 22050).empty(), "SN76489 divider 0 is silent");
		}

		// ---- AY-3-8910 ----

		std::vector<NoteEvent> runAy (const Stream& stream, uint32_t totalSamples,
									  uint32_t clock = 1789773)
		{
			toybox::chips::Ay8910Decoder decoder;
			decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
			return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
		}

		/** Channel A, divider 254: 1789773 / (16 * 254) = 440 Hz. */
		void testAyToneNote (void)
		{
			Stream stream;
			stream.at (0, 0x00, 0xFE);			// tone period low
			stream.at (0, 0x01, 0x00);			// tone period high, 12 bits
			stream.at (0, 0x07, 0x3E);			// tone A on, everything else off
			stream.at (0, 0x08, 0x0F);			// channel A amplitude 15

			const auto notes = runAy (stream, 22050);

			check (notes.size() == 1, "one AY tone in, one note out");
			if (notes.empty())
			{
				return;
			}

			check (absoluteNote (notes[0]) == 69, "AY divider 254 decodes to A4");
			check (notes[0].logicalChannel == 0, "AY channel A is its own track");
			check (notes[0].channelKind == toybox::chips::ChannelKind::aySquare, "the AY square has its own family");
		}

		/** A set mixer bit disables the tone: the register is an enable mask, not a volume. */
		void testAyMixerBitEndsTheNote (void)
		{
			Stream stream;
			stream.at (0, 0x00, 0xFE);
			stream.at (0, 0x01, 0x00);
			stream.at (0, 0x07, 0x3E);
			stream.at (0, 0x08, 0x0F);
			stream.at (11025, 0x07, 0x3F);		// disable tone A

			const auto notes = runAy (stream, 22050);

			check (notes.size() == 1 && distance (notes[0].endSample, 11025) <= 64,
				   "setting the mixer bit ends the note");
		}

		void testAySilentAmplitude (void)
		{
			Stream stream;
			stream.at (0, 0x00, 0xFE);
			stream.at (0, 0x01, 0x00);
			stream.at (0, 0x07, 0x3E);
			stream.at (0, 0x08, 0x00);			// amplitude 0

			check (runAy (stream, 22050).empty(), "AY amplitude 0 is silent");
		}

		// ---- RF5C68 ----

		std::vector<NoteEvent> runRf5c (const Stream& stream, uint32_t totalSamples)
		{
			toybox::chips::Rf5c68Decoder decoder;
			decoder.reset (toybox::chips::ChipConfig { 12500000, 44100.0 });
			return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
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
			return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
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
			return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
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

		// --- YMF271 / OPX: twelve groups, four sync modes ----------------------------------

		std::vector<NoteEvent> runOpx (const Stream& stream, uint32_t totalSamples)
		{
			toybox::chips::Ymf271Decoder decoder;
			decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });
			return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
		}

		/** One FM register write: the address byte is register << 4 | group. */
		void writeOpx (Stream& stream, uint32_t time, uint8_t port, uint8_t reg,
					   uint8_t group, uint8_t value)
		{
			stream.at (time, port, (uint8_t) ((reg << 4) | group), value);
		}

		/** A four-operator group at block 4, fns 0x51C, multiple 1: 440 Hz, A4. The pitch and the
			algorithm go to bank 0, where the group copies them to the other operators. */
		void startOpxFm (Stream& stream, uint8_t group, uint8_t algorithm)
		{
			for (uint8_t port = 0; port < 4; ++port)
			{
				writeOpx (stream, 0, port, 0x3, group, 0x01);		// multiple 1 on every operator
			}
			writeOpx (stream, 0, 0, 0xA, group, 0x45);				// block 4, fns high nibble 5
			writeOpx (stream, 0, 0, 0x9, group, 0x1C);				// fns low byte
			writeOpx (stream, 0, 0, 0xC, group, algorithm);			// copies to the group
		}

		void testOpxFmNote (void)
		{
			Stream stream;
			startOpxFm (stream, 0, 0x08);						// algorithm 8: S1 and S4 carry
			writeOpx (stream, 100, 0, 0x0, 0, 0x01);			// key on
			writeOpx (stream, 8000, 0, 0x0, 0, 0x00);			// key off

			const auto notes = runOpx (stream, 12000);

			// **Every row is a slot**, so the two carriers of algorithm 8 are two notes - rows 0 and
			// 3 of group 0. They are the same pitch because the pitch registers are synced, which is
			// what a four-operator voice is: two operators that reach the output together.
			check (notes.size() == 2, "algorithm 8 keys the two carriers it lets through");
			if (notes.size() != 2)
			{
				return;
			}

			check (absoluteNote (notes[0]) == 69, "block 4, fns 0x51C, multiple 1 is A4");
			check (notes[0].logicalChannel == 0 && notes[1].logicalChannel == 3,
				   "the carriers are their own rows: group 0 banks 0 and 3");
			check (absoluteNote (notes[1]) == 69, "both carriers are tuned alike");
			check (notes[0].channelKind == toybox::chips::ChannelKind::fm, "the note carries the FM family");
			check (! notes[0].isDrum, "a four-operator group is melodic");
			check (notes[0].velocity == 127, "total level 0 is full velocity");
			check (distance (notes[0].endSample, 8000) <= 64, "the key-off ends the note");
		}

		/** The algorithm, not the bank order, decides what reaches the output: under algorithm 5
			only S4 (bank 3) carries, so silencing it leaves the group silent; algorithm 8 brings
			S1 (bank 0) in and the same silenced S4 no longer matters. */
		void testOpxAlgorithmDecidesTheCarrier (void)
		{
			Stream silent;
			startOpxFm (silent, 0, 0x05);
			writeOpx (silent, 0, 3, 0x4, 0, 0x7F);				// S4 at maximum attenuation
			writeOpx (silent, 100, 0, 0x0, 0, 0x01);			// key on

			Stream audible;
			startOpxFm (audible, 0, 0x08);
			writeOpx (audible, 0, 3, 0x4, 0, 0x7F);				// the same silenced S4
			writeOpx (audible, 100, 0, 0x0, 0, 0x01);

			check (runOpx (silent, 8000).empty(),
				   "algorithm 5 with a silenced carrier makes no note");
			check (runOpx (audible, 8000).size() == 1,
				   "algorithm 8 adds S1 beside the silenced S4");
		}

		/** Register 0xD is the group's two output levels: 13 and up are -96 dB in the core, so a
			muted group must not look like a sounding one. */
		void testOpxGroupLevelMutes (void)
		{
			Stream loud;
			startOpxFm (loud, 0, 0x08);
			writeOpx (loud, 0, 0, 0xD, 0, 0x00);				// both outputs at 0 dB
			writeOpx (loud, 100, 0, 0x0, 0, 0x01);

			Stream muted;
			startOpxFm (muted, 0, 0x08);
			writeOpx (muted, 0, 0, 0xD, 0, 0xDD);				// both outputs at -96 dB
			writeOpx (muted, 100, 0, 0x0, 0, 0x01);

			check (runOpx (loud, 4000).size() == 2, "a group at 0 dB sounds, one note per carrier");
			check (runOpx (muted, 4000).empty(), "a group at -96 dB is not a note");
		}

		void testOpxBlockIsAnOctave (void)
		{
			Stream low;
			startOpxFm (low, 0, 0x08);
			writeOpx (low, 100, 0, 0x0, 0, 0x01);

			// 0xA only latches the high byte: the core recomputes fns and block on the next 0x9
			Stream high;
			startOpxFm (high, 0, 0x08);
			writeOpx (high, 0, 0, 0xA, 0, 0x55);				// block 5: same fns, one octave up
			writeOpx (high, 0, 0, 0x9, 0, 0x1C);
			writeOpx (high, 100, 0, 0x0, 0, 0x01);

			const auto lowNotes = runOpx (low, 4000);
			const auto highNotes = runOpx (high, 4000);

			check (! lowNotes.empty() && ! highNotes.empty(), "both octaves sound");
			if (lowNotes.empty() || highNotes.empty())
			{
				return;
			}

			check (highNotes[0].note == lowNotes[0].note + 12, "one block is one octave");
		}

		/** Sync mode 1 splits the group into banks 0/2 and 1/3. Under algorithm 0 the carrier is
			bank 2, which is never written directly - only the bank-0 key-on can ever sound it. */
		void testOpxSyncOneCopiesToThePair (void)
		{
			Stream stream;
			stream.at (0, 6, 0x00, 0x01);						// group 0: two 2-operator voices
			writeOpx (stream, 0, 0, 0x3, 0, 0x01);				// multiple 1, pair A slot 1
			writeOpx (stream, 0, 2, 0x3, 0, 0x01);				// multiple 1, pair A slot 2
			writeOpx (stream, 0, 0, 0xA, 0, 0x45);				// pitch, copied to bank 2
			writeOpx (stream, 0, 0, 0x9, 0, 0x1C);
			writeOpx (stream, 0, 0, 0xC, 0, 0x00);				// algorithm 0: S3 (bank 2) carries
			writeOpx (stream, 100, 0, 0x0, 0, 0x01);			// key on pair A

			const auto notes = runOpx (stream, 4000);

			check (notes.size() == 1, "a pair A key-on copies into bank 2");
			if (notes.empty())
			{
				return;
			}

			check (absoluteNote (notes[0]) == 69, "the pair's carrier plays A4");
			check (notes[0].logicalChannel == 2,
				   "the pair's carrier is its own row: group 0, bank 2");
		}

		/** Sync mode 3 makes the four banks four PCM slots. A sample has no pitch and no readable
			end, so it is a C4 marker closed by the decoder's own 80 ms gate - and the driver's key
			off arriving later changes nothing. */
		/** **A PCM slot with no ROM is still a visible hit.** There are no bytes to measure, so no
			period, so the C4 trigger - and the note's length is the key the driver released, not a
			window the decoder invented. */
		/** **A PCM slot lasts as long as the driver holds its key.** The name used to say "one-shot"
			because the decoder invented an 80 ms window; since M5 the gate is the key's own edge, and
			the sample is measured from the song's ROM. Without a ROM it is still a C4 marker, which
			is the drum convention every sampled chip here shares.
		*/
		void testOpxPcmFollowsTheKey (void)
		{
			Stream stream;
			stream.at (0, 6, 0x00, 0x03);						// group 0: four PCM slots
			writeOpx (stream, 100, 0, 0x0, 0, 0x01);			// key on bank 0
			writeOpx (stream, 5000, 0, 0x0, 0, 0x00);			// key off 111 ms later

			const auto notes = runOpx (stream, 12000);

			check (notes.size() == 1, "a PCM key-on is one sample note");
			if (notes.empty())
			{
				return;
			}

			check (absoluteNote (notes[0]) == 60, "with no ROM the sample is a C4 marker");
			check (notes[0].isDrum, "and a drum, because nothing repeats");
			check (notes[0].channelKind == toybox::chips::ChannelKind::adpcmDrum,
				   "the note carries the ADPCM family");
			check (distance (notes[0].startSample, 100) <= 64, "the note starts at the key-on");
			check (distance (notes[0].endSample, 5000) <= 64, "and ends at the key-off");
		}

		/** A ROM with `period` bytes a cycle at 0x1000: two kilobytes of it. */
		std::vector<uint8_t> makeOpxSineRom (int period, int bytes)
		{
			std::vector<std::uint8_t> rom (0x1000 + (std::size_t) bytes, 0);

			for (int i = 0; i < bytes; ++i)
			{
				const double phase = 2.0 * 3.14159265358979323846 * (double) i / (double) period;
				rom[0x1000 + (std::size_t) i]
					= (std::uint8_t) (std::int8_t) std::lround (std::sin (phase) * 100.0);
			}

			return rom;
		}

		std::vector<NoteEvent> runOpxWithRom (const Stream& stream, std::vector<std::uint8_t> rom,
											  uint32_t totalSamples)
		{
			toybox::chips::Ymf271Decoder decoder;
			decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });
			decoder.setRom (std::move (rom));
			return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
		}

		/** **The sample's own pitch, not a marker.** A 32-byte cycle read at 44 100 bytes a second
			is 1 378 Hz, which is F6; the row draws the bytes and reports that note instead of C4. */
		void testOpxPcmSampleIsMeasured (void)
		{
			Stream stream;
			stream.at (0, 6, 0x00, 0x03);						// group 0: four PCM slots
			stream.at (0, 4, 0x00, 0x00);						// start = 0x1000 (slot 0, low)
			stream.at (0, 4, 0x10, 0x10);						// start middle
			stream.at (0, 4, 0x20, 0x00);						// start high
			stream.at (0, 4, 0x30, 0xFF);						// end = 0x07FF: 2048 bytes
			stream.at (0, 4, 0x40, 0x07);
			stream.at (0, 4, 0x50, 0x00);
			stream.at (0, 4, 0x60, 0x00);						// loop = 0 (offsets from start)
			stream.at (0, 4, 0x70, 0x00);
			stream.at (0, 4, 0x80, 0x00);
			stream.at (0, 4, 0x90, 0x00);						// 8-bit, no frequency shift
			writeOpx (stream, 0, 0, 0x3, 0, 0x01);				// multiple 1
			writeOpx (stream, 100, 0, 0x0, 0, 0x01);			// key on
			writeOpx (stream, 5000, 0, 0x0, 0, 0x00);			// key off

			const auto rom = makeOpxSineRom (32, 2048);

			toybox::chips::Ymf271Decoder decoder;
			decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });
			decoder.setRom (rom);

			for (const auto& write : stream.writes)
			{
				decoder.write (write);
			}

			const auto state = decoder.channelState (0);
			check (state.wave != nullptr && state.wave->size () == 2048,
				   "the row holds the sample's bytes");
			check (state.sampleRate > 44099.0f && state.sampleRate < 44101.0f,
				   "and declares the rate the chip reads them at");
			check (! decoder.isDrum (0), "a 32-byte cycle is a pitch, not a drum");
			check (decoder.channelKind (0) == toybox::chips::ChannelKind::ymf271Pcm,
				   "so the row is a sampled voice, not a drum");

			const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 12000);
			check (notes.size() == 1, "one key-on is one note");
			if (! notes.empty())
			{
				// **Two layers, as the C352 reports them**: `note` is the rate register against the
				// chip's reference rate - here the same, so middle C - and the sample's own root is
				// the correction beside it. Their sum is the pitch that is heard.
				check (absoluteNote (notes[0]) == 89, "44 100 bytes a second over a 32-byte cycle is F6 (89)");
				check (notes[0].note == 60, "and the register alone reads as middle C");
			}
		}

		/** **Twelve-bit samples are three bytes into two samples**, exactly as the core reads them:
			`b0<<8 | (b1&0xF0)` for the even one and `b2<<8 | ((b1<<4)&0xF0)` for the odd. The rate is
			two samples per three bytes. */
		void testOpxPcmTwelveBitDecodes (void)
		{
			constexpr int kPeriod = 48;			// samples
			constexpr int kSamples = 960;		// twenty cycles
			constexpr int kBytes = (kSamples / 2) * 3;

			std::vector<std::uint8_t> rom (0x1000 + (std::size_t) kBytes, 0);

			for (int i = 0; i < kSamples; ++i)
			{
				const double phase = 2.0 * 3.14159265358979323846 * (double) i / (double) kPeriod;
				const int value = (int) std::lround (std::sin (phase) * 2047.0);
				const std::size_t pair = 0x1000 + (std::size_t) (i / 2) * 3;
				const std::uint8_t high = (std::uint8_t) ((value >> 4) & 0xFF);
				const std::uint8_t nibble = (std::uint8_t) (value & 0x0F);

				if ((i & 1) == 0)
				{
					rom[pair] = high;
					rom[pair + 1] = (std::uint8_t) (nibble << 4);
				}
				else
				{
					rom[pair + 2] = high;
					rom[pair + 1] = (std::uint8_t) (rom[pair + 1] | nibble);
				}
			}

			Stream stream;
			stream.at (0, 6, 0x00, 0x03);
			stream.at (0, 4, 0x00, 0x00);						// start = 0x1000
			stream.at (0, 4, 0x10, 0x10);
			stream.at (0, 4, 0x20, 0x00);
			stream.at (0, 4, 0x30, (std::uint8_t) (kBytes - 1));	// end: the last offset
			stream.at (0, 4, 0x40, (std::uint8_t) ((kBytes - 1) >> 8));
			stream.at (0, 4, 0x50, 0x00);
			stream.at (0, 4, 0x90, 0x04);						// 12-bit packing
			writeOpx (stream, 0, 0, 0x3, 0, 0x01);				// multiple 1
			writeOpx (stream, 100, 0, 0x0, 0, 0x01);

			toybox::chips::Ymf271Decoder decoder;
			decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });
			decoder.setRom (std::move (rom));

			for (const auto& write : stream.writes)
			{
				decoder.write (write);
			}

			const auto state = decoder.channelState (0);
			check (state.wave != nullptr && state.wave->size () == (std::size_t) kSamples,
				   "three bytes decode into two samples");
			check (state.sampleRate > 29399.0f && state.sampleRate < 29401.0f,
				   "and the rate is two thirds of the byte rate");

			const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 4000);
			check (! notes.empty (), "the sample makes a note");
			if (! notes.empty ())
			{
				// 29 400 samples a second over a 48-sample cycle is 612.5 Hz, between D#5 and E5.
				check (absoluteNote (notes[0]) == 75, "and it is the sample's own pitch");
			}
		}

		/** **The patch is the whole group**: four operator banks of fifteen registers behind one
			sync byte, with no key bit in it. A sync-3 group is four PCM slots and cannot be one
			voice, so it says so rather than handing back the first operator's registers.
		*/
		void testOpxCapturePatch (void)
		{
			toybox::chips::Ymf271Decoder decoder;
			decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });

			Stream stream;
			startOpxFm (stream, 1, 0x08);						// group 1: four operators
			writeOpx (stream, 100, 0, 0x0, 1, 0x01);			// key on, which must not travel

			for (const auto& write : stream.writes)
			{
				decoder.write (write);
			}

			toybox::chips::VoicePatch patch;
			check (decoder.capturePatch (4, patch), "an OPX group in sync 0 is one patch");
			check (patch.model == toybox::chips::ChipModel::ymf271, "the patch names the OPX");
			check (! patch.regs.empty () && patch.regs.front ().first == 0x601,
				   "the group's sync byte leads the patch");
			check (patch.regs.size () == 1 + 4 * 15, "four operator banks of fifteen registers");
			check (! patch.oneShot, "a four-operator voice is not a one-shot");

			bool carriesKeyOn = false;

			for (const auto& reg : patch.regs)
			{
				if ((reg.first & 0x0F) == 1 && (reg.first & 0xF0) == 0x00 && (reg.second & 0x01) != 0)
				{
					carriesKeyOn = true;
				}
			}

			check (! carriesKeyOn, "the patch does not carry a key-on");

			// Sync 3 on the same decoder: four PCM slots, no single voice to serialise.
			Stream pcm;
			writeOpx (pcm, 0, 6, 0x0, 0, 0x03);

			for (const auto& write : pcm.writes)
			{
				decoder.write (write);
			}

			check (! decoder.capturePatch (0, patch), "a sync-3 group is not one FM patch");

			// **Sync 2 is three operators plus a PCM slot**, so its patch is the three banks that
			// make the voice - the fourth slot is the sample, not an operator.
			Stream threeOperator;
			writeOpx (threeOperator, 0, 6, 0x0, 2, 0x02);		// group 2: 3-op FM + PCM
			startOpxFm (threeOperator, 2, 0x04);				// algorithm 4: S2 and S3 carry
			writeOpx (threeOperator, 100, 0, 0x0, 2, 0x01);	// key on the key bank

			toybox::chips::Ymf271Decoder second;
			second.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });

			for (const auto& write : threeOperator.writes)
			{
				second.write (write);
			}

			check (second.capturePatch (8, patch), "a sync-2 group's FM half is one patch");
			check (patch.regs.size () == 1 + 3 * 15, "sync 2 captures three banks, not four");
			check (patch.regs.front ().first == 0x602, "and its sync byte still leads");
			check (! second.capturePatch (11, patch), "and its fourth bank is the sample, not a voice");
		}

		/** **Sync 1 has two voices in one group, and each pair is its own patch**: banks 0+2 and
			banks 1+3, each keyed by its own bank. Capturing one pair alone is what lets the row for
			its carrier be drawn and soloed without the other pair.
		*/
		void testOpxSyncOnePairsAreSeparatePatches (void)
		{
			Stream stream;
			stream.at (0, 6, 0x00, 0x01);						// group 0: two 2-operator voices

			for (uint8_t port = 0; port < 4; ++port)
			{
				writeOpx (stream, 0, port, 0x3, 0, 0x01);		// multiple 1 on every slot
			}

			writeOpx (stream, 0, 0, 0xA, 0, 0x45);				// pair A pitch, copied to bank 2
			writeOpx (stream, 0, 1, 0xA, 0, 0x55);				// pair B an octave up, copied to bank 3
			writeOpx (stream, 0, 0, 0x9, 0, 0x1C);
			writeOpx (stream, 0, 1, 0x9, 0, 0x1C);
			writeOpx (stream, 0, 0, 0xC, 0, 0x00);				// algorithm 0: the second slot carries
			writeOpx (stream, 0, 1, 0xC, 0, 0x00);
			writeOpx (stream, 100, 0, 0x0, 0, 0x01);			// key pair A
			writeOpx (stream, 200, 1, 0x0, 0, 0x01);			// key pair B

			toybox::chips::Ymf271Decoder decoder;
			decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });

			for (const auto& write : stream.writes)
			{
				decoder.write (write);
			}

			toybox::chips::VoicePatch patch;
			check (decoder.capturePatch (2, patch), "pair A's carrier is a patch");
			check (patch.regs.size () == 1 + 2 * 15, "a pair is two banks, not four");
			check (patch.regs[1].first == 0x000, "pair A's first bank is bank 0");
			check (patch.regs[1 + 15].first == 0x200, "and its second bank is bank 2");

			check (decoder.capturePatch (3, patch), "pair B's carrier is a patch of its own");
			check (patch.regs.size () == 1 + 2 * 15, "also two banks");
			check (patch.regs[1].first == 0x100, "pair B's first bank is bank 1");
			check (patch.regs[1 + 15].first == 0x300, "and its second bank is bank 3");
		}

		/** **A sync change rebuilds what every row means, never how many rows there are.** That
			is the whole reason a row is a slot: the alternative - rows that follow the mode - would
			have to add and remove tracks while the song plays.
		*/
		void testOpxSyncChangeKeepsTheRows (void)
		{
			toybox::chips::Ymf271Decoder decoder;
			decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });

			Stream fm;
			startOpxFm (fm, 0, 0x00);
			writeOpx (fm, 100, 0, 0x0, 0, 0x01);

			for (const auto& write : fm.writes)
			{
				decoder.write (write);
			}

			check (decoder.channelCount () == 48, "the chip has 48 rows in every mode");
			check (decoder.channelKind (0) == toybox::chips::ChannelKind::fm,
				   "slot 1 is an operator while the group is sync 0");
			check (decoder.channelState (0).audible == false,
				   "and slot 1 modulates under algorithm 0, so it is not a voice");
			check (decoder.channelState (3).audible == true,
				   "while slot 4 is the carrier that does reach the mix");

			Stream pcm;
			pcm.at (0, 6, 0x00, 0x03);						// group 0: four PCM slots
			writeOpx (pcm, 200, 2, 0x0, 0, 0x01);				// key the sample in bank 2

			for (const auto& write : pcm.writes)
			{
				decoder.write (write);
			}

			check (decoder.channelCount () == 48, "still 48 rows after the change");
			check (decoder.channelKind (0) == toybox::chips::ChannelKind::adpcmDrum,
				   "and slot 1 is now a sample");

			toybox::chips::VoicePatch patch;
			check (! decoder.capturePatch (0, patch), "a sample slot has no FM patch");
		}

		/** In PCM mode the port is the bank and the address's low nibble the group - and the
			nibbles 3, 7, 11 and 15 have no group behind them. */
		void testOpxPcmBanksAreIndependent (void)
		{
			Stream stream;
			stream.at (0, 6, 0x00, 0x03);						// group 0: PCM
			stream.at (0, 6, 0x04, 0x03);						// nibble 4 is group 3: PCM as well
			writeOpx (stream, 100, 1, 0x0, 0x00, 0x01);			// bank 1, group 0
			writeOpx (stream, 200, 2, 0x0, 0x04, 0x01);			// bank 2, group 3

			const auto notes = runOpx (stream, 8000);

			check (notes.size() == 2, "two PCM slots key two notes");
			if (notes.size() != 2)
			{
				return;
			}

			check (notes[0].logicalChannel == 1 && notes[1].logicalChannel == 14,
				   "the port picks the bank, the low nibble the group, and 3/7/11/15 are holes");
		}

		/** **The row's name is built in one place**, and this is what "one place" has to mean: the
			first row is `1-1`, the last is `12-4`, and the boundary between groups is a new group
			number rather than a bank 5. Two call sites used to spell the arithmetic out (the mixer's
			track names and the snapshot's fallback), which is a name that drifts in one of them.
		*/
		void testOpxRowNames (void)
		{
			check (toybox::chips::opx::rowName (0) == "1-1", "row 0 is group 1 slot 1");
			check (toybox::chips::opx::rowName (3) == "1-4", "the fourth row is still group 1");
			check (toybox::chips::opx::rowName (4) == "2-1", "the fifth row is group 2");
			check (toybox::chips::opx::rowName (47) == "12-4", "the last row is group 12 slot 4");
		}

		/** **The plan and the decoder must agree about how many rows a chip has.** The plan decides
			what the MIDI side promises and how rows are numbered past the plan; the decoder decides
			how many rows exist. Nothing tied them together, so a change to one would misname rows
			rather than fail - the YMF271's 48 was written in both places by hand.
		*/
		void testOpxPlanMatchesRows (void)
		{
			const auto plan = toybox::midi::channelPlanFor (toybox::midi::ChipKind::ymf271);
			const int promised = plan.melodicCount + plan.oneShotCount + plan.tailMelodicCount;

			toybox::chips::Ymf271Decoder decoder;

			check (promised == decoder.channelCount (),
				   "the OPX plan promises as many rows as the decoder reports");
			check (decoder.channelCount () == toybox::chips::opx::kSlots,
				   "and that is the chip's own slot count");
		}

		/** **The decoder's `audible` and the driver's carrier choice are one rule.** The row is drawn
			from the first and the pitch is solved from the second; if they pick different operators,
			the panel names a note the ear does not hear. Both now go through
			`opx::bestCarrierBank` / `opx::isCarrier`, so this walks all sixteen algorithms and asks
			whether the chosen bank is one of the rows the decoder calls audible.
		*/
		void testOpxCarrierAgreesWithAudible (void)
		{
			for (int algorithm = 0; algorithm < 16; ++algorithm)
			{
				// S4 is the only loud operator, so the driver must build the pitch on bank 3 - and
				// bank 3 is a carrier in every four-operator algorithm (kCarriers4 has bit 3 set in
				// all sixteen). The decoder's registers say the same thing, which is the point:
				// one of them reads `tl`, the other reads `audible`, and they must name one bank.
				const uint8_t tl[4] = { 0x7F, 0x7F, 0x7F, 0x00 };
				const bool present[4] = { true, true, true, true };

				Stream stream;
				startOpxFm (stream, 0, (uint8_t) algorithm);

				for (int bank = 0; bank < 4; ++bank)
				{
					writeOpx (stream, 0, (uint8_t) bank, 0x4, 0, tl[bank]);
				}

				toybox::chips::Ymf271Decoder decoder;
				decoder.reset (toybox::chips::ChipConfig { 16934400, 44100.0 });

				for (const auto& write : stream.writes)
				{
					decoder.write (write);
				}

				const int best = toybox::chips::opx::bestCarrierBank (0, algorithm, tl, present);

				check (best == 3, "the only loud carrier is S4, so the pitch is built on it");
				check (decoder.channelState (3).audible, "and the decoder calls that row audible");

				if (best >= 0)
				{
					check (toybox::chips::opx::isCarrier (0, algorithm, best),
						   "the chosen bank is a carrier of this algorithm");
				}

				// Every row the decoder calls audible must be a carrier, and every silenced carrier
				// must not be - the two halves of the same rule.
				for (int bank = 0; bank < 4; ++bank)
				{
					const bool audible = decoder.channelState (bank).audible;
					const bool carrier = toybox::chips::opx::isCarrier (0, algorithm, bank);

					if (audible)
					{
						check (carrier, "an audible row is a carrier");
					}

					if (carrier && tl[bank] >= 0x7F)
					{
						check (! audible, "a carrier at maximum attenuation is not audible");
					}
				}
			}
		}
	}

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

		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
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
		const auto linear = toybox::chips::extractNotes (decoder, stream.writes, 20000);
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

		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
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

		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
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

		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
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

		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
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

	// --- GA20: four voices, a 16-byte address unit and a sample that ends on 0x00 ------------------

	std::vector<NoteEvent> runGa20 (const Stream& stream, uint32_t totalSamples,
								   const std::vector<uint8_t>& rom)
	{
		toybox::chips::Ga20Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });
		decoder.setRom (rom);
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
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

	// --- OKIM6295: a two-byte command port, no pitch register, the sample's cycle is the note ------

	std::vector<NoteEvent> runOkim6295 (const Stream& stream,
										const std::vector<uint8_t>& rom,
										uint32_t totalSamples = 44100)
	{
		toybox::chips::Okim6295Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { 1000000, 44100.0 });
		decoder.setRom (rom);
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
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

		const auto performance = toybox::chips::extractPerformance (decoder, writes, 44100);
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
	/** VSU: five wavetable voices whose pitch is `clock / (32 * (2048 - freq))`, keyed by bit 7 of
		the voice's IntlControl byte, and a sixth voice that is noise. */

	/** MSM5232: the register is not a divider but a key index into the chip's eighty-eight-entry
		ROM, and eighty-eight entries is the span from A0, so the index is the note: 21 + index. */

	/** H-3: the two shapes the sampled decoders kept writing by hand. The point of the helpers is
		that "not melodic" and "silence" are different answers - a drum is a C4 trigger, a stopped
		voice is no note at all - so both are pinned here. */

	void testSampledNoteHelpers (void)
	{
		int fine = 0;

		// 1000 bytes a second over a two-byte cycle is 500 Hz: B4
		check (toybox::chips::noteFromSampleCycle (1000.0, 2.0, true, 60, &fine) == 71,
			   "a measured cycle is the whole pitch");

		check (toybox::chips::noteFromSampleCycle (1000.0, 2.0, false, 60, &fine) == 60,
			   "an unmelodic sample is the one-shot trigger, not a note");

		check (toybox::chips::noteFromSampleCycle (0.0, 2.0, true, 60, &fine) == -1,
			   "a stopped voice is silent, not a drum");

		// the register's own rate against the chip's reference: unity is middle C
		check (toybox::chips::noteFromPlaybackRate (8000.0, 8000.0, true, 60, &fine) == 60,
			   "unity playback rate is middle C");

		check (toybox::chips::noteFromPlaybackRate (16000.0, 8000.0, true, 60, &fine) == 72,
			   "twice the reference rate is an octave up");

		check (toybox::chips::noteFromPlaybackRate (8000.0, 8000.0, false, 60, &fine) == 60,
			   "an unmelodic sample reports the trigger");

		check (toybox::chips::noteFromPlaybackRate (0.0, 8000.0, true, 60, &fine) == -1,
			   "a zero rate stays silent");
	}

	/** M-1: the two pitch camps. A decoder must fill one of them; a channel that fills neither is
		silent in MIDI with nothing to show for it, which is the failure this contract exists to catch. */

	void testPitchFieldsContract (void)
	{
		using toybox::chips::ChannelState;
		using toybox::chips::PitchFields;
		using toybox::chips::PitchSource;

		const ChannelState fresh;
		check (toybox::chips::pitchFieldsOf (fresh) == PitchFields::none,
			   "a fresh channel says nothing about pitch");

		ChannelState period;
		period.present = true;
		period.gate = true;
		period.period = 0x2A4;
		period.block = 4;
		period.pitchSource = PitchSource::registerExact;
		check (toybox::chips::pitchFieldsOf (period) == PitchFields::period,
			   "an FM state is the period camp");
		check (toybox::chips::isPitchStateSane (period), "the period camp passes the check");

		ChannelState frequency;
		frequency.present = true;
		frequency.gate = true;
		frequency.hz = 440.0;
		frequency.pitchSource = PitchSource::registerExact;
		check (toybox::chips::pitchFieldsOf (frequency) == PitchFields::frequency,
			   "a rate state is the frequency camp");
		check (toybox::chips::isPitchStateSane (frequency), "the frequency camp passes the check");

		ChannelState broken;
		broken.present = true;
		broken.gate = true;
		broken.pitchSource = PitchSource::registerExact;
		check (! toybox::chips::isPitchStateSane (broken),
			   "a voiced channel with neither camp is rejected");

		ChannelState drum;
		drum.present = true;
		drum.gate = true;
		drum.pitchSource = PitchSource::unpitched;
		check (toybox::chips::isPitchStateSane (drum), "a drum is exempt, it reports a C4 trigger");
	}

	/** The VGM loader is the seam between format and assembly, so it is tested on its own: a
		synthetic stream must come out as chip kinds and instances, a sixteen-bit value already packed,
		and the data block as a view rather than a copy. */

	void testVgmLoaderIr (void)
	{
		std::vector<uint8_t> image (0x100, 0);
		image[0] = 'V'; image[1] = 'g'; image[2] = 'm'; image[3] = ' ';

		const auto put32 = [&image] (std::size_t at, uint32_t value)
		{
			for (int i = 0; i < 4; ++i)
			{
				image[at + (std::size_t) i] = (uint8_t) ((value >> (8 * i)) & 0xFF);
			}
		};

		put32 (0x08, 0x150);					// version 1.50
		put32 (0x34, 0x100 - 0x34);				// data starts right after the header block

		std::vector<uint8_t> data;
		const auto emit = [&data] (std::initializer_list<uint8_t> bytes)
		{
			data.insert (data.end(), bytes.begin(), bytes.end());
		};

		emit ({ 0x50, 0x90 });			// SN76489: register 0, value 0x90
		emit ({ 0x52, 0x28, 0xF0 });			// OPN2 port 0
		emit ({ 0x53, 0x2A, 0x11 });			// OPN2 port 1
		emit ({ 0xE1, 0x00, 0x80, 0x12, 0x34 });	// C352: offset 0x0080, value 0x1234

		// one ROM block: type 0x8D, romSize 0x100, placed at 0, sixteen payload bytes
		std::vector<uint8_t> payload (16, 0xAB);
		emit ({ 0x67, 0x66, 0x8D });
		const uint32_t blockSize = 8 + (uint32_t) payload.size();
		emit ({ (uint8_t) (blockSize & 0xFF), (uint8_t) ((blockSize >> 8) & 0xFF),
				(uint8_t) ((blockSize >> 16) & 0xFF), (uint8_t) ((blockSize >> 24) & 0xFF) });
		emit ({ 0x00, 0x01, 0x00, 0x00 });		// romSize 0x100
		emit ({ 0x00, 0x00, 0x00, 0x00 });		// romOffset 0
		data.insert (data.end(), payload.begin(), payload.end());
		emit ({ 0x66 });

		image.insert (image.end(), data.begin(), data.end());
		put32 (0x04, (uint32_t) image.size());

		toybox::midi::SongIr ir;
		std::string error;
		toybox::formats::vgm::VgmSongLoader loader;
		check (loader.load (image.data(), image.size(), ir, error), "the synthetic VGM loads");

		check (ir.tickRate == 44100.0, "the loader declares VGM's 44100 Hz grid");
		check (ir.chips.size() == 3, "three chips appear in first-write order");
		check (ir.writes.size() == 4, "one write per command, the pair counted once each");

		if (ir.chips.size() != 3 || ir.writes.size() != 4)
		{
			return;
		}

		check (ir.chips[0].kind == toybox::midi::ChipKind::sn76489, "0x50 is the SN76489");
		check (ir.chips[1].kind == toybox::midi::ChipKind::ym2612, "0x52 is an OPN2, not a family");
		check (ir.chips[2].kind == toybox::midi::ChipKind::c352, "0xE1 is the C352");
		check (ir.chips[2].instance == 0, "0xE1's bit 7 is the instance and it is clear here");

		check (ir.writes[0].reg == 0x90 && ir.writes[0].value == 0x90, "the SN76489 write survives");
		check (ir.writes[1].port == 0, "0x52 lands on OPN port 0");
		check (ir.writes[2].port == 1, "0x53 lands on OPN port 1");
		check (ir.writes[3].value == 0x1234, "the C352's two big-endian bytes are one word");

		check (ir.roms.size() == 1, "the data block travels as one view");
		if (ir.roms.size() == 1)
		{
			check (ir.roms[0].memoryType == 0x8D, "the block keeps its type");
			check (ir.roms[0].romSize == 0x100, "the block keeps the ROM size it declares");
			check (ir.roms[0].size == 16, "the block keeps its payload length");
			check (! ir.roms[0].isRam, "a 0x8D block is a ROM, not RAM");
		}

		check (ir.totalTicks == 0, "no wait commands means the stream ends at tick zero");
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

		const auto performance = toybox::chips::extractPerformance (decoder, writes, 44100);
		const auto& notes = performance.notes;

		check (notes.size() == 1, "an MSM5232 key write is one note");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].logicalChannel == 0, "register 0 is the first voice");
		check (notes[0].note == 69, "index 48 is A4, because 21 + 48 = 69");
	}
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

		const auto performance = toybox::chips::extractPerformance (decoder, writes, 44100);
		const auto& notes = performance.notes;

		check (notes.size() == 1, "a VSU key write is one note");
		if (notes.empty())
		{
			return;
		}

		check (notes[0].logicalChannel == 0, "the first voice is channel 0");
		check (notes[0].note == 69, "clock / (32 * (2048 - freq)) puts 381 on A4");
	}

	// --- ES5503: thirty-two wavetable oscillators, a halt bit as the key and a table's own cycle ----

	std::vector<NoteEvent> runEs5503 (const Stream& stream, uint32_t totalSamples,
									  const std::vector<uint8_t>& ram,
									  uint32_t clock = 7159090)
	{
		toybox::chips::Es5503Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		decoder.setRam (ram);
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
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

	// --- Sega PCM: sixteen voices, registers as playback state, an end address in 256-byte units --

	std::vector<NoteEvent> runSegaPcm (const Stream& stream, uint32_t totalSamples,
									   const std::vector<uint8_t>& rom,
									   uint32_t clock = 4026987)
	{
		toybox::chips::SegaPcmDecoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		decoder.setRom (rom);
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples);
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

	/* The capability table: what each chip promises its MIDI output will do.

	This is the check the AY bug needed and nothing had. A decoder arrived, the table was keyed on
	something else, and the two disagreed for a year without a single failure - because the only
	question anyone asked was whether the channel makes sound, and a channel marked unavailable is
	exempt from that question.

	The table is keyed on the vocabulary the decoders use now, so this can assert that every kind
	with a decoder promises something on at least one channel.
*/
void testChipPlans (void)
{
	using toybox::midi::ChipKind;
	using toybox::playback::MidiCapability;

	const int last = (int) ChipKind::x1_010;
	int checked = 0;

	// Every kind in the vocabulary, so a chip added without a plan fails here rather than in a
	// mixer that silently refuses to route it.
	for (int raw = 1; raw <= last; ++raw)
	{
		const auto plan = toybox::midi::channelPlanFor ((ChipKind) raw);

		bool promises = false;

		for (int channel = 0; channel < 32 && ! promises; ++channel)
		{
			promises = plan.at (channel) != MidiCapability::unavailable;
		}

		check (promises, "every chip with a decoder promises notes on some channel");
		++checked;
	}

	check (checked == last, "and the loop visited every kind in the vocabulary");

	// The shapes the table has to express. AY is the one that was wrong; the two OPN parts are why
	// there is a third field at all.
	const auto ay = toybox::midi::channelPlanFor (ChipKind::ay8910);
	check (ay.at (0) == MidiCapability::melodic && ay.at (2) == MidiCapability::melodic
			   && ay.at (3) == MidiCapability::unavailable,
		   "an AY is three melodic channels and nothing else");

	const auto opna = toybox::midi::channelPlanFor (ChipKind::ym2608);
	check (opna.at (0) == MidiCapability::melodic, "OPNA's FM channels are melodic");
	check (opna.at (6) == MidiCapability::oneShot, "its ADPCM-A channels only trigger");
	check (opna.at (12) == MidiCapability::melodic, "ADPCM-B carries a pitch");
	check (opna.at (13) == MidiCapability::melodic && opna.at (15) == MidiCapability::melodic,
		   "and the SSG behind it is melodic again, after the triggers");

	check (toybox::midi::channelPlanFor (ChipKind::unknown).at (0) == MidiCapability::unavailable,
		   "an unknown chip promises nothing");
}

/* The wavetable writer: one period, at the length and rate a synth expects.

	This replaced a writer that repeated the cycle sixteen times and set the sample rate from the
	note being played, so that a sampler looping the file reproduced the original pitch. Both were
	right for a sampler and wrong for a wavetable: Serum reads the whole file as one period, so
	sixteen copies read as a wave that oscillates sixteen times per cycle, and a rate derived from
	the note makes the file's pitch a property of the song rather than of the shape.
*/
/** **The two export lists are two lists.** A cycle has no duration, so it must not go through
	`writeSamples`; a recording has one, so it must not go through `writeCycleSamples`. Both
	failures are silent - each writes a legal wav of the wrong shape - which is why the filter and
	the writer are pinned together here.
*/
void testWavetableBatchExport (void)
{
	using namespace toybox::playback;

	DecodedSample record;
	record.name = "__batch_record";
	record.values = { 0.0f, 0.5f, -0.5f, 1.0f, 0.25f };
	record.rate = 8000.0;

	DecodedSample cycle;
	cycle.name = "__batch_cycle";
	cycle.values.assign (32, 0.25f);
	cycle.values[0] = -0.5f;
	cycle.rate = 2000.0;
	cycle.isCycle = true;

	const std::vector<DecodedSample> all { record, cycle };

	check (recordsOnly (all).size () == 1, "the list splits: one recording");
	check (cyclesOnly (all).size () == 1, "and one cycle");

	const int records = writeSamples (all, ".", 0.0, nullptr, 0.0);
	check (records == 1, "the PCM export writes the recording and leaves the cycle out");

	const auto cycleFile = [] (const char* path)
	{
		std::FILE* file = std::fopen (path, "rb");

		if (file == nullptr)
		{
			return -1L;
		}

		std::fseek (file, 0, SEEK_END);
		const auto size = (long) std::ftell (file);
		std::fclose (file);
		return size;
	};

	check (cycleFile ("__batch_record.wav") > 0, "the recording is on disk");
	check (cycleFile ("__batch_cycle.wav") < 0, "and the cycle was not written as audio");

	const auto written = writeCycleSamples (all, ".", ExportMode::single, 2.0, kNativeBits);
	check (written.written == 1 && written.skippedSample == 1,
		   "the wavetable export writes only the cycle");

	check (cycleFile ("__batch_cycle.wav") == 100 + (long) kWavetableSamples * 4L,
		   "a cycle is one period at 2048 points, exactly what the button writes");

	std::remove ("__batch_record.wav");
	std::remove ("__batch_cycle.wav");
}

void testWaveExport (void)
{
	using namespace toybox::playback;

	const char* path = "__wave_export_test.wav";

	// A synthesised shape: the registers describe it, and `wave` is empty - which is the case this
	// export used to skip, on every chip except FDS and N163.
	ChannelState pulse;
	pulse.waveKind = (int) waveform::Kind::pulse;
	pulse.duty = 0.25f;

	check (hasPeriodicShape (pulse), "a pulse is a period even with an empty wave array");
	check (cycleOf (pulse).size () == 32, "its cycle is the synthesiser's 32 points");

	check (writeCycleWav (pulse, path), "the wavetable writes");

	std::FILE* file = std::fopen (path, "rb");

	check (file != nullptr, "the written file can be opened");

	if (file != nullptr)
	{
		// A hundred bytes, not forty-four: the data chunk sits behind the marker chunk now, and a
		// buffer that stops at the fmt chunk cannot see it.
		unsigned char header[100] = {};
		const auto headerRead = std::fread (header, 1, sizeof (header), file);

		std::fseek (file, 0, SEEK_END);
		const auto size = (long) std::ftell (file);
		std::fclose (file);

		check (headerRead == sizeof (header), "the header is 100 bytes");
		check (size == 100 + (long) kWavetableSamples * 4L,
			   "the file holds one period and not sixteen");

		const auto u32 = [&header] (int at)
		{
			return (uint32_t) header[at] | ((uint32_t) header[at + 1] << 8)
				   | ((uint32_t) header[at + 2] << 16) | ((uint32_t) header[at + 3] << 24);
		};

		check (header[0] == 'R' && header[1] == 'I' && header[2] == 'F' && header[3] == 'F',
			   "the file starts with RIFF");
		check (header[92] == 'd' && header[93] == 'a' && header[94] == 't' && header[95] == 'a',
			   "and carries a data chunk, after the marker");
		check (u32 (24) == (uint32_t) kWavetableRate, "the rate is 44100, not the note's frequency");
		check (u32 (96) == (uint32_t) kWavetableSamples * 4u, "the data chunk is 2048 float samples");
		check (header[20] == 3, "and its format is IEEE float, which is what a wavetable is");

		std::remove (path);
	}

	// A sampled channel is a recording with a start and an end, so it is not a wavetable. Its row
	// is drawn from a synthesised mark rather than from sample data, which is why exporting it
	// would write a picture of nothing.
	ChannelState dpcm;
	dpcm.waveKind = (int) waveform::Kind::delta;
	dpcm.shapeParameter = 3;

	check (! hasPeriodicShape (dpcm), "a DPCM row is not exported as a wavetable");

	// A channel carrying its own table is written from that table, not from a synthesis.
	ChannelState stored;
	stored.waveKind = (int) waveform::Kind::stored;
	stored.wave = std::make_shared<const std::vector<float>> (
		std::vector<float> { -1.0f, 1.0f, -1.0f, 1.0f });

	check (cycleOf (stored).size () == 4, "a stored table is used as given");
	check (hasPeriodicShape (stored), "and it is a period");

	// --- what a row shows of a sample -----------------------------------------------------------
	//
	// A DPCM sample is up to 32648 points and a row is about a hundred and twenty pixels wide, so
	// the drawing reduces it. The reduction keeps the extreme of each bucket rather than every nth
	// value, because a drum's attack is one or two points wide and a fixed stride walks past it -
	// two hits differing only in their first millisecond would then draw the same line.
	{
		const std::vector<float> small { 0.0f, 0.5f, -0.5f };
		check (waveform::decimateForDisplay (small, 128).size () == 3,
			   "a cycle shorter than the limit is left alone");

		std::vector<float> wide (1000, 0.0f);
		wide[500] = 1.0f;

		const auto reduced = waveform::decimateForDisplay (wide, 100);

		check (reduced.size () == 100, "a longer one is reduced to the limit");

		auto tallest = 0.0f;

		for (const auto& column : reduced)
		{
			tallest = (std::max) (tallest, (std::max) (std::abs (column.max), std::abs (column.min)));
		}

		check (std::abs (tallest - 1.0f) < 0.0001f,
			   "and the one point that differs survives, wherever it falls");

		// A bucket keeps the range it spanned, not the first value it met: the deepest excursion and
		// the highest one both reach the column.
		std::vector<float> bipolar (200, 0.0f);
		bipolar[10] = 0.25f;
		bipolar[11] = -0.75f;

		const auto kept = waveform::decimateForDisplay (bipolar, 20);

		auto deepest = 0.0f;

		for (const auto& column : kept)
		{
			deepest = (std::min) (deepest, column.min);
		}

		check (std::abs (deepest + 0.75f) < 0.0001f, "the larger excursion wins over the earlier one");

		check (waveform::decimateForDisplay (wide, 0).size () == 1000,
			   "a limit of zero is not a crash and not a truncation");
	}

	// --- names ---------------------------------------------------------------------------------
	check (legalFileName ("2A03/Pulse 1") == "2A03_Pulse-1",
		   "illegal characters become underscores and spaces become hyphens");
	check (legalFileName ("  Wave 8  ") == "Wave-8", "leading and trailing spaces go");
	check (legalFileName ("...") == "unnamed", "a name that is only dots still produces something");

	// --- depth ---------------------------------------------------------------------------------
	{
		check (nativeBits ((int) waveform::Kind::pulse) == 1, "a pulse is one bit on the chip");
		check (nativeBits ((int) waveform::Kind::triangle) == 4, "a triangle is four");
		check (nativeBits ((int) waveform::Kind::saw) == 4, "the VRC6 ramp is four");
		check (nativeBits ((int) waveform::Kind::stored) == 6, "the widest stored table here is six");
		check (nativeBits ((int) waveform::Kind::fm) == 16, "an FM voice has no steps to snap");

		// One bit is two levels and the threshold sits at the centre, so anything above zero goes
		// to the top rail and anything below to the bottom.
		check (std::abs (quantiseSample (0.9f, 1) - 1.0f) < 0.001f, "one bit puts 0.9 at the top");
		check (std::abs (quantiseSample (-0.9f, 1) + 1.0f) < 0.001f, "and -0.9 at the bottom");
		check (std::abs (quantiseSample (0.1f, 1) - 1.0f) < 0.001f, "and 0.1 up with it");

		// Four bits is fifteen intervals: whatever comes out has to sit on one of them.
		const auto fourBit = quantiseSample (0.5f, 4);
		const auto level = (fourBit + 1.0f) * 0.5f * 15.0f;

		check (std::abs (level - std::round (level)) < 0.001f, "four bits lands on a fifteenth");

		// Sixteen bits is 65535 intervals and thirty-two is four billion; both are beneath the
		// precision of a float, so neither changes a value anyone can measure. Thirty-two also
		// exercises the shift that used to be undefined at this depth.
		check (std::abs (quantiseSample (0.12345f, 16) - 0.12345f) < 0.001f,
			   "sixteen bits is transparent");
		check (std::abs (quantiseSample (0.12345f, 32) - 0.12345f) < 0.001f,
			   "and thirty-two is as well");
	}

	// --- the whole export, as the window drives it ---------------------------------------------
	//
	// One call, a snapshot in and counts out. This is the shape that reported "nothing was
	// written" over a full screen twice - both times because the loop that walked the channels
	// took its bound from one object and its elements from another. There is no loop to get wrong
	// now, and this asserts the counts a panel would show.
	{
		const std::string folder = "__wave_export_dir";

		std::filesystem::remove_all (folder);
		std::filesystem::create_directories (folder);

		toybox::playback::ChipStateSnapshot snapshot;

		toybox::playback::ChannelState first;
		first.chipName = "2A03";
		first.name = "Pulse 1";
		first.waveKind = (int) waveform::Kind::pulse;
		first.duty = 0.5f;

		toybox::playback::ChannelState second;
		second.chipName = "N163";
		second.name = "Wave 8";
		second.waveKind = (int) waveform::Kind::triangle;

		toybox::playback::ChannelState third;
		third.chipName = "2A03";
		third.name = "DPCM";
		third.waveKind = (int) waveform::Kind::delta;

		snapshot.channels = { first, second, third };

		const auto outcome = exportWavetables (snapshot, folder);

		check (outcome.channelsSeen == 3, "the export saw every channel in the snapshot");
		check (outcome.written == 2, "and wrote the two that have a period");
		check (outcome.skippedSample == 1, "skipping the one whose shape is a recording");
		check (outcome.failed == 0, "with nothing failing");

		check (std::filesystem::exists (folder + "/2A03_Pulse-1.wav"),
			   "the first file is named for its chip and its channel, with no row number");
		check (std::filesystem::exists (folder + "/N163_Wave-8.wav"), "and so is the second");

		// The same 44 + 2048 * 2 as the single-file check above, so the pair cannot drift.
		check (std::filesystem::file_size (folder + "/2A03_Pulse-1.wav") == 100 + 2048 * 4,
			   "and each is one period");

		// **A row that cannot be heard has nothing to write.** An OPX modulator is keyed, has a
		// pitch and a synthesised cycle, and never reaches the mix - so a drag would hand over a
		// shape no patch plays. The window asks this same function before it lets a drag start.
		{
			toybox::playback::ChannelState modulator;
			modulator.chipName = "YMF271";
			modulator.name = "1-1";
			modulator.waveKind = (int) waveform::Kind::fm;
			modulator.audible = false;

			check (! toybox::playback::hasSomethingToWrite (modulator),
				   "an operator that only modulates is not draggable");

			toybox::playback::ChipStateSnapshot one;
			one.valid = true;
			one.channels = { modulator };

			const auto skipped = exportWavetables (one, folder);

			check (skipped.channelsSeen == 1 && skipped.written == 0,
				   "and the batch export writes nothing for it");
			check (skipped.failed == 0, "without calling that a failure");
		}

		// --- a channel that carries a sample is written as audio ---------------------------------
		//
		// The marker says "this file is one period". A DPCM hit is not one: written with the
		// marker, a synth loops the hit at a pitch nothing plays it at. So no marker, no
		// resampling and no quantisation - the bytes at the rate the chip reads them.
		{
			toybox::playback::ChannelState sampled = third;
			sampled.sampleRate = 11186.1f;
			sampled.wave = std::make_shared<const std::vector<float>> (
				std::vector<float> { 0.0f, 0.25f, -0.25f, 0.5f, -0.5f, 0.125f, -0.125f, 0.0f });

			toybox::playback::ChipStateSnapshot one;
			one.valid = true;
			one.channels = { sampled };

			const auto only = exportWavetables (one, folder);

			check (only.written == 1, "a channel that carries a sample is written");
			check (only.skippedSample == 0, "and is not counted among the ones that cannot be");

			const auto written = folder + "/2A03_DPCM.wav";

			check (std::filesystem::exists (written), "under its chip and channel name");
			check (std::filesystem::file_size (written) == 44 + 8 * 4,
				   "with a plain forty-four byte header and no marker");

			std::FILE* file = std::fopen (written.c_str (), "rb");

			check (file != nullptr, "and can be read back");

			if (file != nullptr)
			{
				unsigned char header[44] = {};
				const auto read = std::fread (header, 1, sizeof (header), file);

				check (read == sizeof (header), "the header is forty-four bytes");

				const auto rate = (uint32_t) header[24] | ((uint32_t) header[25] << 8)
								  | ((uint32_t) header[26] << 16) | ((uint32_t) header[27] << 24);

				// Not the wavetable's fixed 44100: a drum sampled at 11 kHz and written as 44 kHz is
				// the same drum three octaves down and four times too long.
				check (rate == 11186u, "at the rate the chip is reading it");

				// "data" straight after fmt. A clm chunk would sit here, and its absence is what
				// makes a synth treat the file as audio rather than as one cycle.
				check (header[36] == 'd' && header[37] == 'a' && header[38] == 't'
						   && header[39] == 'a',
					   "no marker sits between the format and the samples");

				// The second value rather than the first: the first is zero, and a read that failed
				// also answers zero, so it could not tell success from failure.
				std::fseek (file, 44 + 4, SEEK_SET);

				int b0 = std::fgetc (file);
				int b1 = std::fgetc (file);
				int b2 = std::fgetc (file);
				int b3 = std::fgetc (file);

				float firstSample = 0.0f;

				if (b0 != EOF && b1 != EOF && b2 != EOF && b3 != EOF)
				{
					const uint32_t bits = (uint32_t) b0 | ((uint32_t) b1 << 8)
										| ((uint32_t) b2 << 16) | ((uint32_t) b3 << 24);

					std::memcpy (&firstSample, &bits, sizeof (firstSample));
				}

				// The second value, because the first is zero and could be a failed read.
				check (std::abs (firstSample - 0.25f) < 0.0001f,
					   "and the values are what went in, at their own precision");

				std::fclose (file);
			}

			std::remove (written.c_str ());
		}

		// --- a sampled channel with nothing behind it is still skipped ----------------------------
		//
		// MMC5's PCM writes its sample a byte at a time and has no bank to read, so it keeps the
		// synthesised mark and there is no data to write.
		{
			toybox::playback::ChannelState mark = third;
			mark.sampleRate = 0.0f;

			toybox::playback::ChipStateSnapshot one;
			one.valid = true;
			one.channels = { mark };

			const auto only = exportWavetables (one, folder);

			check (only.skippedSample == 1, "a sample with nothing behind it is skipped");
			check (only.written == 0, "and nothing is written for it");
		}

		// --- the samples repeat, they are not interpolated -------------------------------------
		//
		// The chip quantises and the panel draws those steps; a wavetable has to match. Linear
		// interpolation was the first attempt here, and it turned a thirty-two-step staircase into
		// a ramp - a shape the hardware never produced.
		{
			const std::string single = "__wave_single.wav";
			writeCycleWav (first, single, ExportMode::single, 2.0);

			std::FILE* file = std::fopen (single.c_str (), "rb");

			check (file != nullptr, "the single-period file can be read back");

			if (file != nullptr)
			{
				// Past RIFF, the fmt chunk and the marker chunk: 100 bytes.
				std::fseek (file, 100, SEEK_SET);

				const auto readSample = [file] () -> float
				{
					const int b0 = std::fgetc (file);
					const int b1 = std::fgetc (file);
					const int b2 = std::fgetc (file);
					const int b3 = std::fgetc (file);

					if (b0 == EOF || b1 == EOF || b2 == EOF || b3 == EOF)
					{
						return 0.0f;
					}

					const uint32_t bits = (uint32_t) b0 | ((uint32_t) b1 << 8)
										  | ((uint32_t) b2 << 16) | ((uint32_t) b3 << 24);

					float value = 0.0f;
					std::memcpy (&value, &bits, sizeof (value));

					return value;
				};

				const float firstSample = readSample ();
				bool allEqual = true;

				for (int i = 1; i < 64; ++i)
				{
					if (readSample () != firstSample)
					{
						allEqual = false;
					}
				}

				std::fclose (file);

				// 2048 samples from a 32-point cycle is 64 repeats of each, so the first 64 samples
				// are one source sample - which is what "no interpolation" looks like in a file.
				check (allEqual, "each source sample is repeated, not interpolated");
			}

			std::remove (single.c_str ());
		}

		// --- the shape a wavetable synth expects ------------------------------------------------
		//
		// A reference wavetable shipped by such a synth measures like this: 2048 float samples at
		// 44100, values on -1 .. 1, seventeen distinct levels for a four-bit triangle, each level
		// held for 2048/32 = 64 samples. This asserts the same three facts about ours, because the
		// first version wrote sixteen-bit PCM and the steps were lost in the container.
		{
			const std::string shaped = "__wave_shaped.wav";

			ChannelState triangle;
			triangle.chipName = "2A03";
			triangle.name = "Triangle";
			triangle.waveKind = (int) waveform::Kind::triangle;

			check (writeCycleWav (triangle, shaped, ExportMode::single, 2.0, 4),
				   "a four-bit single period writes");

			std::FILE* file = std::fopen (shaped.c_str (), "rb");

			check (file != nullptr, "and can be read back");

			if (file != nullptr)
			{
				std::fseek (file, 100, SEEK_SET);

				std::vector<float> levels;

				for (int i = 0; i < (int) kWavetableSamples; ++i)
				{
					const int b0 = std::fgetc (file);
					const int b1 = std::fgetc (file);
					const int b2 = std::fgetc (file);
					const int b3 = std::fgetc (file);

					const uint32_t bits = (uint32_t) b0 | ((uint32_t) b1 << 8)
										  | ((uint32_t) b2 << 16) | ((uint32_t) b3 << 24);

					float value = 0.0f;
					std::memcpy (&value, &bits, sizeof (value));

					levels.push_back (value);
				}

				std::fclose (file);

				std::sort (levels.begin (), levels.end ());
				levels.erase (std::unique (levels.begin (), levels.end ()), levels.end ());

				// Four bits is sixteen intervals, so seventeen values at most - and that is the
				// ceiling, not the count. The 2A03's triangle runs its counter from fifteen down to
				// zero and back, which is sixteen levels with no centre among them, so a four-bit
				// triangle lands on sixteen of the seventeen. A reference wavetable of the same name
				// has seventeen because whatever made it stepped through zero as well.
				check (levels.size () <= 17, "four bits cannot produce more than seventeen levels");
				check (levels.size () >= 8, "and a triangle is far from a square");

				check (std::abs (levels.front () + 1.0f) < 0.001f
						   && std::abs (levels.back () - 1.0f) < 0.001f,
					   "and they span the full -1 to 1");
			}

			std::remove (shaped.c_str ());
		}

		// --- depth is vertical only --------------------------------------------------------------
		//
		// Both files are one period of the same triangle at the same rate; the only difference is
		// how many levels the quantiser offers. Neither of them interpolates: a four-bit counter
		// really does hold each level, and so does a sixteen-bit one - the platform is what the
		// chip's counter does, not an artefact of its being coarse.
		{
			ChannelState triangle;
			triangle.chipName = "2A03";
			triangle.name = "Triangle";
			triangle.waveKind = (int) waveform::Kind::triangle;

			const auto readHead = [] (const std::string& file, std::vector<float>& out)
			{
				std::FILE* handle = std::fopen (file.c_str (), "rb");

				if (handle == nullptr)
				{
					return false;
				}

				std::fseek (handle, 100, SEEK_SET);

				for (int i = 0; i < 64; ++i)
				{
					const int b0 = std::fgetc (handle);
					const int b1 = std::fgetc (handle);
					const int b2 = std::fgetc (handle);
					const int b3 = std::fgetc (handle);

					const uint32_t bits = (uint32_t) b0 | ((uint32_t) b1 << 8)
										  | ((uint32_t) b2 << 16) | ((uint32_t) b3 << 24);

					float value = 0.0f;
					std::memcpy (&value, &bits, sizeof (value));
					out.push_back (value);
				}

				std::fclose (handle);
				return true;
			};

			const auto allEqual = [] (const std::vector<float>& values)
			{
				for (std::size_t i = 1; i < values.size (); ++i)
				{
					if (values[i] != values[0])
					{
						return false;
					}
				}

				return true;
			};

			const std::string coarse = "__wave_4bit.wav";
			const std::string fine = "__wave_16bit.wav";

			writeCycleWav (triangle, coarse, ExportMode::single, 2.0, 4);
			writeCycleWav (triangle, fine, ExportMode::single, 2.0, 16);

			std::vector<float> coarseHead;
			std::vector<float> fineHead;

			check (readHead (coarse, coarseHead), "the four-bit file reads back");
			check (readHead (fine, fineHead), "and so does the sixteen-bit one");

			check (allEqual (coarseHead), "four bits holds each level for a platform");
			check (allEqual (fineHead), "and sixteen bits holds the platform too");

			std::remove (coarse.c_str ());
			std::remove (fine.c_str ());
		}

		// --- the marker a wavetable synth reads -------------------------------------------------
		//
		// Dragging a file onto the oscillator is refused as a multi-cycle import unless it carries
		// this chunk; dragging it into the Wavetable Editor works either way. The format was read
		// off a reference file: "<!>" then the samples per cycle, then a byte count and a signature.
		{
			const std::string tagged = "__wave_tagged.wav";
			writeCycleWav (first, tagged, ExportMode::single, 2.0, 4);

			std::FILE* file = std::fopen (tagged.c_str (), "rb");

			check (file != nullptr, "a tagged single cycle can be read back");

			if (file != nullptr)
			{
				unsigned char header[100] = {};
				const auto read = std::fread (header, 1, sizeof (header), file);
				std::fclose (file);

				check (read == sizeof (header), "with a 100-byte header");

				// "clm " at 36: RIFF(12) then the fmt chunk (8 + 16), and the marker's body starts
				// at 44 and runs 48 bytes, ending where "data" begins.
				check (header[36] == 'c' && header[37] == 'l' && header[38] == 'm' && header[39] == ' ',
					   "the marker chunk is there");

				const uint32_t size = (uint32_t) header[40] | ((uint32_t) header[41] << 8)
									  | ((uint32_t) header[42] << 16) | ((uint32_t) header[43] << 24);

				check (size == 48u, "and it is forty-eight bytes long");

				const std::string marker (reinterpret_cast<const char*> (header + 44), size);

				check (marker.rfind ("<!>2048 ", 0) == 0,
					   "and it starts by naming the samples per cycle");
			}

			std::remove (tagged.c_str ());
		}

		// --- the looped mode --------------------------------------------------------------------
		{
			const std::string looped = "__wave_looped.wav";

			// A 32-point cycle at A4 is one period in 1/440 s: rate 14080, and one second holds
			// 440 periods.
			writeCycleWav (first, looped, ExportMode::looped, 1.0);

			check (std::filesystem::exists (looped), "the looped file is written");
			check (std::filesystem::file_size (looped) == 44 + 440 * 32 * 4,
				   "one second at A4 is 440 periods of the source cycle");

			std::FILE* file = std::fopen (looped.c_str (), "rb");

			check (file != nullptr, "and it can be read back");

			if (file != nullptr)
			{
				unsigned char header[44] = {};
				const auto read = std::fread (header, 1, sizeof (header), file);
				std::fclose (file);

				check (read == sizeof (header), "with a header");

				const auto u32 = [&header] (int at)
				{
					return (uint32_t) header[at] | ((uint32_t) header[at + 1] << 8)
						   | ((uint32_t) header[at + 2] << 16) | ((uint32_t) header[at + 3] << 24);
				};

				check (u32 (24) == 14080u, "and its rate is 440 times the cycle length");
			}

			std::remove (looped.c_str ());
		}

		std::filesystem::remove_all (folder);
	}
}

	/** Every kind of channel a decoder can report, with the shape a row draws for it.

		Walked by integer value rather than from a hand-written list: a list is exactly the thing
		this test exists to replace, since a chip added to the enum would be missing from the list and
		from the check along with it. `unknown` is the last enumerator, so everything below it is a
		kind that must have an answer.
	*/
	void testChannelKindShapes (void)
	{
		using namespace toybox::playback;

		std::printf ("  channel kinds to shapes\n");

		for (int value = 0; value < (int) toybox::chips::ChannelKind::unknown; ++value)
		{
			const auto kind = (toybox::chips::ChannelKind) value;
			const int shape = waveKindForChannelKind (kind);

			check (shape != (int) toybox::playback::waveform::Kind::none,
				   ("kind " + std::to_string (value) + " has a shape to draw").c_str ());
		}

		// A sample of each answer, so the loop above cannot pass by returning one value for all.
		using toybox::chips::ChannelKind;
		using Kind = toybox::playback::waveform::Kind;

		check (waveKindForChannelKind (ChannelKind::nesPulse) == (int) Kind::pulse, "2A03 pulse is a square");
		check (waveKindForChannelKind (ChannelKind::nesTriangle) == (int) Kind::triangle, "2A03 triangle is a ramp");
		check (waveKindForChannelKind (ChannelKind::nesNoise) == (int) Kind::noise, "2A03 noise is an LFSR");
		check (waveKindForChannelKind (ChannelKind::nesDmc) == (int) Kind::delta, "2A03 DPCM is a stepped sample");
		check (waveKindForChannelKind (ChannelKind::vrc6Saw) == (int) Kind::saw, "VRC6 saw is its own shape");
		check (waveKindForChannelKind (ChannelKind::fm) == (int) Kind::fm, "an FM voice is a patch, not a kind");
		check (waveKindForChannelKind (ChannelKind::fdsWave) == (int) Kind::stored, "FDS reads its shape from memory");
		check (waveKindForChannelKind (ChannelKind::c140Pcm) == (int) Kind::stored, "and so does a sample player");
		check (waveKindForChannelKind (ChannelKind::ayEnvelope) == (int) Kind::pulse,
			   "AY's envelope channel is a square wearing a volume envelope");
		check (waveKindForChannelKind (ChannelKind::unknown) == (int) Kind::none, "an unknown kind draws nothing");
	}

	/** A note table that answers whatever the test needs, so the conversion can be checked without
		a chip. */
	struct FixedNoteTable final : toybox::chips::NoteTable
	{
		int note = 69;			// A4
		int finePitch = 0;

		int noteFor (uint32_t, int, int* fine) const override
		{
			*fine = finePitch;
			return note;
		}
	};

	/** The OPL's patch registers are addressed by slot, and the slot order is not 0,1,2,3.

		This is the one test that can tell a correct table from a plausible one: 0x20 is slot 0
		(channel 0's modulator) and 0x21 is slot 2 (channel 1's). Reading the register index as a
		channel number puts both on channel 0 and yields a patch that looks entirely reasonable -
		which is why it would never be noticed from a screenshot.
	*/
	void testOplPatchRegisters (void)
	{
		std::printf ("  the OPL patch registers\n");

		using toybox::chips::ChipConfig;
		using toybox::chips::OplDecoder;
		using toybox::chips::RegisterWrite;

		OplDecoder decoder;
		decoder.reset (ChipConfig { 3579545, 44100.0 });

		const auto write = [&decoder] (uint8_t reg, uint16_t value)
		{
			decoder.write (RegisterWrite { 0, reg, value, 0, 0 });
		};

		write (0x20, 0x03);		// slot 0: channel 0's modulator multiplier
		write (0x21, 0x07);		// slot 2: channel 1's, not channel 0's again
		write (0x40, 10);		// slot 0: its total level
		write (0xC0, 0x0A);		// channel 0: feedback in bits 1-3

		const auto first = decoder.channelState (0);
		const auto second = decoder.channelState (1);

		check (first.fmKnown, "an OPL2 channel reports a patch it can read");
		check (first.fmMultiple == 3, "slot 0 is channel 0's modulator");
		check (second.fmMultiple == 7, "and slot 2 is channel 1's - not channel 0's twice");
		check (first.fmLevel == 10, "the total level is six bits, the packed form's own range");
		check (first.fmFeedback == 5, "feedback is bits 1-3 of 0xC0");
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

	/** Which part of a recorded sample a row draws.

		A sample's sounding part is not always at its start: a C140 voice's address is where the
		driver pointed, and several of them point at a run of silence before the attack. Drawn from
		offset zero those rows were flat lines while the channel played, which reads as a broken
		display rather than as a sample with a quiet head.
	*/
	void testDisplayColumns (void)
	{
		std::printf ("  the columns a row draws\n");

		// A thousand points of a sine whose period is shorter than a bucket, so every column spans
		// a real part of a cycle. Slower than that and the columns inside one period barely change,
		// which measures the sine rather than the reducer.
		std::vector<float> wave (1000);

		for (int i = 0; i < 1000; ++i)
		{
			wave[(std::size_t) i] = (float) std::sin ((double) i * 0.5) * 0.5f;
		}

		const auto columns = toybox::playback::waveform::decimateForDisplay (wave, 128);

		check (columns.size () == 128, "one column per pixel");

		// Each column carries the range its slice spanned, not one value from it. That range is
		// what a filled row draws, and it is the difference between a sampler's ribbon and a line.
		bool spanned = false;

		for (const auto& column : columns)
		{
			spanned = spanned || (column.max - column.min) > 0.2f;
		}

		check (spanned, "and a column is a range, not a single value");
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

	void testChannelFromChip (void)
	{
		using namespace toybox::playback;

		std::printf ("  chip state to displayable state\n");

		using toybox::chips::ChannelState;
		using Kind = toybox::playback::waveform::Kind;

		const FixedNoteTable table;

		toybox::playback::ChipShapeHints hints;
		hints.waveKind = (int) Kind::pulse;
		hints.duty = 0.25f;

		{
			ChannelState chip;
			chip.present = false;

			const auto state = channelFromChip (chip, table, hints, "YM2612", "FM 3");

			// A channel the chip does not have: the names are still handed back, because they name
			// the slot rather than a sound, but nothing else is claimed about it.
			check (! state.active, "an absent channel is not active");
			check (state.note == -1, "and has no note");
			check (state.chipName == "YM2612", "the chip name survives");
		}

		{
			ChannelState chip;
			chip.present = true;
			chip.gate = true;
			chip.volume = 15;
			chip.hz = 440.0;

			const auto state = channelFromChip (chip, table, hints, "2A03", "Pulse 1");

			check (state.active, "a keyed channel is active");
			check (state.note == 69, "and its note comes from the frequency it reports");
			check (state.frequency > 439.0f && state.frequency < 441.0f, "at the frequency given");
			check (state.volume > 0.99f, "a full volume register is a full bar");
			check (state.waveKind == (int) Kind::pulse, "the shape comes from the hints");
			check (state.duty == 0.25f, "and so does the duty");
		}

		{
			// Key off, envelope still running. Drawing it as silent would make an FM voice blink out
			// the moment the key came up, which reads as a dropped frame rather than as a release.
			ChannelState chip;
			chip.present = true;
			chip.gate = false;
			chip.released = true;
			chip.hz = 440.0;

			const auto state = channelFromChip (chip, table, hints, "YM2612", "FM 1");

			check (state.active, "a releasing channel is still drawn as sounding");
		}

		{
			// The period camp: no hz, so the chip's own table has to place it.
			ChannelState chip;
			chip.present = true;
			chip.gate = true;
			chip.period = 0x2A4;
			chip.block = 4;

			const auto state = channelFromChip (chip, table, hints, "YM2612", "FM 1");

			check (state.note == 69, "a period is placed by the chip's own table");
			check (state.frequency > 439.0f && state.frequency < 441.0f, "and becomes a frequency");
		}

		{
			// A period the table cannot place. Not an error: a chip asked for a pitch outside its
			// range, and the row says so instead of guessing an octave.
			FixedNoteTable outOfRange;
			outOfRange.note = -1;

			ChannelState chip;
			chip.present = true;
			chip.gate = true;
			chip.period = 1;
			chip.block = 0;

			const auto state = channelFromChip (chip, outOfRange, hints, "SN76489", "Ch 1");

			check (state.note == -1, "an unplaceable period leaves the note empty");
			check (state.frequency == 0.0f, "and claims no frequency");
		}

		{
			ChannelState chip;
			chip.present = true;
			chip.gate = true;
			chip.hz = 440.0;

			chip.volume = 0;
			check (channelFromChip (chip, table, hints, "x", "y").volume == 0.0f, "a zero volume register is an empty bar");

			chip.volume = 7;
			const auto half = channelFromChip (chip, table, hints, "x", "y").volume;
			check (half > 0.45f && half < 0.49f, "and seven of fifteen is just under half");

			// Clamped rather than overflowing: a decoder that reports more than its own stated
			// maximum is a bug, but a bar twice its height is a worse way to find out.
			chip.volume = 40;
			check (channelFromChip (chip, table, hints, "x", "y").volume == 1.0f, "an over-range volume is clamped");
		}

		{
			// `patch` means a different thing per family, so only the kinds that read it as one
			// number get it. A pulse channel's patch is its duty, which the hints already carry.
			ChannelState chip;
			chip.present = true;
			chip.gate = true;
			chip.hz = 440.0;
			chip.patch = 12;

			auto noiseHints = hints;
			noiseHints.waveKind = (int) Kind::noise;
			check (channelFromChip (chip, table, noiseHints, "2A03", "Noise").shapeParameter == 12,
				   "a noise channel's patch is its period");

			auto pulseHints = hints;
			pulseHints.waveKind = (int) Kind::pulse;
			check (channelFromChip (chip, table, pulseHints, "2A03", "Pulse 1").shapeParameter == 0,
				   "a pulse channel keeps the duty instead of the patch");
		}

		{
			// A sampled drum: no frequency to read, so it keeps the note a drum part is written
			// at. Without this the row stands outside the note grid with an empty cell, which
			// reads as "this channel is broken" rather than "this channel has no pitch".
			ChannelState chip;
			chip.present = true;
			chip.gate = true;
			chip.sampleRate = 11186.0f;

			auto drumHints = hints;
			drumHints.waveKind = (int) Kind::delta;
			drumHints.isDrum = true;

			const auto drum = channelFromChip (chip, table, drumHints, "2A03", "DPCM");

			check (drum.note == 60, "a sample with no measurable pitch reports the C4 trigger");
			check (drum.frequency > 261.0f && drum.frequency < 262.0f, "at middle C");

			// And a channel that is percussion but does have a pitch keeps its own note: a noise
			// channel's period is a real number.
			ChannelState noiseChip;
			noiseChip.present = true;
			noiseChip.gate = true;
			noiseChip.hz = 440.0;

			auto noiseHints = hints;
			noiseHints.waveKind = (int) Kind::noise;
			noiseHints.isDrum = true;

			check (channelFromChip (noiseChip, table, noiseHints, "2A03", "Noise").note == 69,
				   "a percussion channel with a readable pitch keeps it");
		}

		{
			// An FM channel carries a packed patch - but only when the decoder actually read one.
			// "Multiple 0, level 0, no feedback" is a legitimate patch, so the flag is what
			// separates "this sound" from "this decoder has not been taught to read it yet".
			ChannelState chip;
			chip.present = true;
			chip.gate = true;
			chip.hz = 440.0;
			chip.fmMultiple = 3;
			chip.fmLevel = 10;
			chip.fmWaveform = 1;
			chip.fmFeedback = 5;

			auto fmHints = hints;
			fmHints.waveKind = (int) Kind::fm;

			chip.fmKnown = true;
			check (channelFromChip (chip, table, fmHints, "YM2612", "FM 1").shapeParameter
					   == toybox::playback::waveform::packFm (3, 10, 1, 5),
				   "a read patch is packed for the drawing");

			chip.fmKnown = false;
			check (channelFromChip (chip, table, fmHints, "YM2608", "FM 1").shapeParameter == 0,
				   "an unread patch leaves the generic sine alone");
		}

		{
			// A pulse channel whose `patch` is a duty index - the 2A03's two-bit register.
			ChannelState chip;
			chip.present = true;
			chip.gate = true;
			chip.hz = 440.0;

			auto dutyHints = hints;
			dutyHints.patchIsDuty = true;

			chip.patch = 0;
			check (channelFromChip (chip, table, dutyHints, "2A03", "Pulse 1").duty == 0.125f,
				   "patch 0 is the narrowest pulse");

			chip.patch = 2;
			check (channelFromChip (chip, table, dutyHints, "2A03", "Pulse 1").duty == 0.5f,
				   "patch 2 is square");

			chip.patch = 3;
			check (channelFromChip (chip, table, dutyHints, "2A03", "Pulse 1").duty == 0.75f,
				   "and patch 3 the widest");

			// A decoder that read a register the chip does not have. Square is the least
			// misleading answer: it is a width the chip can make.
			chip.patch = 9;
			check (channelFromChip (chip, table, dutyHints, "2A03", "Pulse 1").duty == 0.5f,
				   "an out-of-range patch falls back to square");
		}
	}

/** **A linked voice set is asked of the decoder, not inferred from the device.**

	libvgm reports an OPN's SSG under the parent's id *and* its type, so the two instances of one
	YM2608 differ only in which decoder they hold. The player used to decide with a `typeid`
	comparison against `Ay8910Decoder`; this is the property it reads now.

	The YM2203 line is the one worth having: its FM is three channels as well, so a channel count
	cannot answer the question - which is exactly how the first attempt at that fix could have gone
	wrong.
*/
void testLinkedVoiceSetIsAskedOfTheDecoder (void)
{
	using namespace toybox::chips;

	check (Ay8910Decoder ().isLinkedVoiceSet (), "an AY8910 is a linked voice set");
	check (! OpnDecoder (OpnDecoder::Variant::ym2612).isLinkedVoiceSet (),
		   "an OPN2 FM decoder is not");
	check (! OpnDecoder (OpnDecoder::Variant::ym2203).isLinkedVoiceSet (),
		   "nor a three-channel OPN's FM, which a channel count alone would confuse");
	check (! OpnDecoder (OpnDecoder::Variant::ym2608).isLinkedVoiceSet (),
		   "nor the OPNA's six-channel FM");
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

/** **The OPM's patch is six banks of four operators at the chip's own addresses.**

	The check that matters is the stride: `0x40 + bank*0x20 + op*8 + ch`. The OPN's is
	`0x40 + op*4 + ch`, and an encoder that reused it would put channel 4's patch over channel 0's -
	silently, because both are legal addresses.

	Written after the OPM's first working render, whose `peak` was verified by hand and by nothing
	else. If the stride breaks, this fails before a waveform has to be listened to.
*/
void testOpmPatchUsesTheChipsOwnStride (void)
{
	using namespace toybox::chips;

	OpmDecoder decoder;
	decoder.reset (ChipConfig { 3579545u, 44100.0, 0u });

	// Two recognisable writes: op 0's DT1/MUL and op 3's total level, channel 0.
	RegisterWrite mul;
	mul.reg = 0x40;		// 0x40 + op0*8 + ch0
	mul.value = 0x05;
	decoder.write (mul);

	RegisterWrite level;
	level.reg = (uint8_t) (0x60 + 3 * 8 + 0);	// op3, ch0 -> 0x78
	level.value = 0x20;
	decoder.write (level);

	VoicePatch patch;
	check (decoder.capturePatch (0, patch), "the OPM can serialise its voice");
	check (patch.model == ChipModel::ym2151, "and it names its model");
	check (patch.regs.size () == 25, "25 pairs: six banks of four operators, plus control");

	bool foundMul = false;
	bool foundLevel = false;

	for (const auto& reg : patch.regs)
	{
		if (reg.first == 0x40)
		{
			foundMul = reg.second == 0x05;
		}

		if (reg.first == 0x78)
		{
			foundLevel = reg.second == 0x20;
		}
	}

	check (foundMul, "op 0's DT1/MUL is at 0x40 and holds what was written");

	// **The stride.** 0x78 is `0x60 + 3*8 + 0`; with the OPN's stride of four it would be 0x6C,
	// and an encoder using that would write channel 4's patch over channel 0's.
	check (foundLevel, "op 3's total level is at 0x78 - the stride is eight, not four");
}

	/** **An OPL3 patch is the OPL2's nine registers plus two waveforms.** The `0xE0` bytes are what
		the second half of the timbre lives in, and they are stored per operator now - an earlier
		version kept only the modulator's and silently dropped the carrier's. */
	void testOpl3PatchCarriesBothWaveforms (void)
	{
		using toybox::chips::ChipConfig;
		using toybox::chips::OplDecoder;
		using toybox::chips::RegisterWrite;
		using toybox::chips::VoicePatch;

		OplDecoder decoder;
		// Bits 1-2 carry `variant + 1`; zero means "the constructor already said".
		decoder.reset (ChipConfig { 14318180u, 44100.0,
									  ((uint32_t) OplDecoder::Variant::opl3 + 1u) << 1, 0.0 });

		const auto write = [&decoder] (uint8_t reg, uint8_t value)
		{
			RegisterWrite w;
			w.sampleTime = 0;
			w.port = 0;
			w.reg = reg;
			w.value = value;
			decoder.write (w);
		};

		write (0x20, 0xA1);
		write (0x23, 0xB2);
		write (0x40, 0x11);
		write (0x43, 0x22);
		write (0x60, 0x33);
		write (0x63, 0x44);
		write (0x80, 0x55);
		write (0x83, 0x66);
		write (0xE0, 0x02);
		write (0xE3, 0x03);
		write (0xC0, 0x0F);

		// The chip's own state: note-select, and both LFO depths with rhythm off.
		write (0x08, 0x40);
		write (0xBD, 0xC0);

		VoicePatch patch;
		check (decoder.capturePatch (0, patch), "an OPL3 voice is captured");
		check (patch.model == toybox::chips::ChipModel::ymf262, "and names the chip, not the OPL2");
		check (patch.regs.size () == 13,
			   "thirteen registers: eight operator bytes, two waveforms, one connection, and the chip's two");

		const auto at = [&patch] (uint16_t address) -> int
		{
			for (const auto& reg : patch.regs)
			{
				if (reg.first == address)
				{
					return (int) reg.second;
				}
			}

			return -1;
		};

		check (at (0xE0) == 0x02 && at (0xE3) == 0x03,
			   "both waveforms, which an earlier version dropped for the carrier");
		check (at (0x60) == 0x33 && at (0x83) == 0x66, "and the envelope the OPL2 already had");

		// **A voice is partly what the chip was told globally.** Without these two an exported note
		// starts on a fresh core with both LFO depths at zero and the note-select bit clear, so a
		// voice that uses AM or VIB plays modulated during playback and flat in the file.
		check (at (0x08) == 0x40, "the note-select bit, or the key scaling differs from playback");
		check (at (0xBD) == 0xC0, "and both LFO depths, with rhythm left off");
	}

	/** **The OPL4's wavetable half is a sample player on port 2.** The register file is ten bytes
		per voice, and the pitch is the step divided by the sample's own cycle - not the step as a
		frequency. A 100-sample square loop at FN 0 / OCT 1 is 441 Hz, which is the number the row
		and the MIDI note should both see. */
	void testYmf278bWavetableVoice (void)
	{
		using toybox::chips::ChannelKind;
		using toybox::chips::ChipConfig;
		using toybox::chips::ChipMemory;
		using toybox::chips::RegisterWrite;
		using toybox::chips::Ymf278bDecoder;

		// Twelve-byte header, then one 100-sample 8-bit square. Start 12, loop 0, and the endpoint
		// is the chip's negated length: 0x10000 - 100.
		std::vector<uint8_t> rom (12 + 100, 0);
		rom[2] = 12;		// start address low; bits 7-6 are the 8-bit format
		const uint16_t end = (uint16_t) (0x10000u - 100u);
		rom[5] = (uint8_t) (end & 0xFF);
		rom[6] = (uint8_t) (end >> 8);

		for (int i = 0; i < 100; ++i)
		{
			rom[12 + (std::size_t) i] = (uint8_t) (i < 50 ? 28 : 228);
		}

		Ymf278bDecoder decoder;
		decoder.reset (ChipConfig { 28636350u, 44100.0, 0, 44100.0 });

		ChipMemory memory;
		memory.bytes = &rom;
		decoder.attachMemory (memory);

		const auto write = [&decoder] (uint16_t reg, uint8_t value)
		{
			RegisterWrite w;
			w.sampleTime = 0;
			w.port = 2;		// the wavetable register file, not the linked OPL3's banks
			w.reg = (uint8_t) reg;
			w.value = value;
			decoder.write (w);
		};

		write (0x08, 0x00);		// wave number 0
		write (0x20, 0x00);		// FN bits 7-0: zero
		write (0x38, 0x10);		// OCT +1, FN bits 9-8 zero
		write (0x50, 0x00);		// TL: loudest
		write (0x68, 0x80);		// key on

		const auto state = decoder.channelState (0);
		check (state.present, "the OPL4 reports its first wavetable voice");
		check (state.gate, "and the key bit is a gate");
		check (state.keyOns == 1, "one key-on was counted");
		check (decoder.channelKind (0) == ChannelKind::ymf278bPcm, "the voice is a wavetable sample");
		check (state.wave != nullptr && state.wave->size () == 100,
			   "the row gets the sample's own hundred-byte shape");
		check (state.hz > 430.0 && state.hz < 450.0,
			   "and 441 Hz from one sample per output sample over hundred-sample cycle");

		write (0x68, 0x00);		// key off
		check (! decoder.channelState (0).gate, "the key bit falling releases the gate");
	}

	/** **The 0x87 half is RAM behind the ROM.** A MoonSound wave 384 lives at `0x200000` and its
		sample at `0x201200`; the decoder has to read the header out of the RAM image and the sample
		from the same image, not look for either in the ROM. */
	void testYmf278bRamWave (void)
	{
		using toybox::chips::ChipConfig;
		using toybox::chips::ChipMemory;
		using toybox::chips::RegisterWrite;
		using toybox::chips::Ymf278bDecoder;

		std::vector<uint8_t> rom (0x200000, 0);
		std::vector<uint8_t> ram (0x1200 + 100, 0);

		// Header at RAM offset 0: 8-bit, start 0x201200, loop 0, 100-sample negated end.
		ram[0] = 0x20;
		ram[1] = 0x12;
		ram[2] = 0x00;
		const uint16_t end = (uint16_t) (0x10000u - 100u);
		ram[5] = (uint8_t) (end & 0xFF);
		ram[6] = (uint8_t) (end >> 8);

		for (int i = 0; i < 100; ++i)
		{
			ram[0x1200 + (std::size_t) i] = (uint8_t) (i < 50 ? 28 : 228);
		}

		Ymf278bDecoder decoder;
		decoder.reset (ChipConfig { 28636350u, 44100.0, 0, 44100.0 });

		ChipMemory romMemory;
		romMemory.bytes = &rom;
		decoder.attachMemory (romMemory);

		ChipMemory ramMemory;
		ramMemory.bytes = &ram;
		ramMemory.type = 0x87;
		decoder.attachSecondaryMemory (ramMemory);

		const auto write = [&decoder] (uint16_t reg, uint8_t value)
		{
			RegisterWrite w;
			w.sampleTime = 0;
			w.port = 2;
			w.reg = (uint8_t) reg;
			w.value = value;
			decoder.write (w);
		};

		write (0x02, 0x10);		// header base 4 -> 0x200000
		write (0x08, 0x80);		// wave 0x180: low byte
		write (0x20, 0x01);		// wave bit 8, FN low zero
		write (0x38, 0x10);		// OCT +1
		write (0x50, 0x00);
		write (0x68, 0x80);		// key on

		const auto state = decoder.channelState (0);
		check (state.gate, "the RAM voice keys on");
		check (state.wave != nullptr && state.wave->size () == 100,
			   "the sample comes from the 0x87 image behind the ROM");
		check (state.hz > 430.0 && state.hz < 450.0,
			   "and its 100-sample cycle at FN 0/OCT 1 is 441 Hz");
	}

int main (void){
	std::printf ("chip decoder test\n");

	// Isolated settings: a decoder test reads none, but the store must never open this machine's
	// own file from a test either (see TestSettings.h for the failure that taught us).
	const toybox::test::ScopedSettingsDirectory settings;

	// First, because it is the cheapest thing here and because a table that promises nothing for a
	// chip whose decoder exists makes every test below describe a promise nobody can reach.
	testChipPlans();

	testWavetableBatchExport();
	testWaveExport();

	testPulseNote();
	testPitchChange();
	testNesVibratoBecomesAPitchBend();
	testLengthCounterEndsTheNote();
	testTriangle();
	testNoiseIsADrum();
	testSecondPulseIsASeparateChannel();
	testSilenceProducesNoNotes();

	testFmNote();

	testLinkedVoiceSetIsAskedOfTheDecoder();
	testOpnaRhythmRowIsCutFromItsRom();
	testOpmPatchUsesTheChipsOwnStride();
	testFmSilentCarrier();
	testFmAlgorithmDecidesTheCarrier();
	testFmBlockIsAnOctave();
	testFmPitchBendFollowsTheFnumber();
	testFmSecondPortIsASeparateChannel();
	testFmDacTakesOverChannelSix();
	testYm2612DacWindow();
	testY8950CpuFedStream();
	testY8950AdpcmRow();
	testOpllVariantReachesTheDecoder();
	testOpllPatchIsTheInstrumentByte();
	testOpl2PatchIsBothOperators();
	testOpl3PatchCarriesBothWaveforms();
	testYmf278bWavetableVoice();
	testYmf278bRamWave();
	testOpnThreeChannels();
	testOpnChannelFamilies();
	testOpnAdpcmBShape();
	testOpnDeltaTBlockChoice();
	testOpnaAdpcmOneShots();
	testOpnAdpcmBPitch();
	testOpnAdpcmBDeltaIsThePitch();
	testOpnAdpcmBRealDeltaScale();
	testOpnAdpcmBLevelEndsTheNote();
	testOpnAdpcmBPercussion();
	testOpnAdpcmBAddressShift();
	testOpnbFourChannelVariant();

	testOpmPitchAndKey();
	testOpmClockScaling();

	testOpl2PitchAndKey();
	testOpllPitch();
	testOpl3SecondBank();
	testOplRhythm();

	testGbPulseNote();
	testGbLengthCounterEndsTheNote();
	testGbEnvelopeDecaysTheNoteAway();
	testGbWaveChannel();
	testGbWaveTable();
	testGbNoiseIsADrum();
	testGbSilenceWithoutPower();

	testC6280WaveNote();
	testC6280SelectsOneChannel();
	testC6280NoiseIsADrum();
	testC6280NoiseOnlyOnTheLastTwoChannels();
	testC6280WaveTable();
	testC6280WaveIndex();
	testC6280NoiseKind();
	testSccWaveTable();
	testSccSharedChannelFour();
	testSccPlusKeepsChannelFourSeparate();
	testX1010WaveAndPcm();

	testSccWaveNote();
	testSccKeyMaskEndsTheNote();
	testSccLatchPicksTheChannel();
	testSccSilentWithoutVolume();

	testSaaSquareNote();
	testSaaOctaveIsAnOctave();
	testSaaNeedsTheChipEnable();
	testSaaNoiseOnlyChannelIsADrum();
	testSaaNoiseRatePicksTheDrumKey();

	testPokeySquareNote();
	testPokeyClockModeChangesThePitch();
	testPokeyJoinedPairIsOneVoice();
	testPokeyVolumeOnlyIsSilent();

	testWswanWaveNote();
	testWswanEnableBitEndsTheNote();
	testWswanSilentWithoutVolume();
	testWswanNoiseIsADrum();
	testWswanNoiseRatePicksTheDrumKey();
	testWswanSweepMovesThePitch();
	testWswanVoiceIsAOneShot();
	testWswanWaveTable();
	testWswanMemoryIsNotARegister();

	testSnToneNote();
	testSnDividerNeedsBothBytes();
	testSnNoiseIsADrum();
	testSnZeroDividerIsSilent();

	testAyToneNote();
	testAyMixerBitEndsTheNote();
	testAySilentAmplitude();

	testRf5cChannelIsAOneShot();
	testRf5cMaskSelectsTheChannel();
	testRf5cMasterSwitchEndsTheNote();

	testX1WaveNote();
	testX1DividerHalvesTheFrequency();
	testX1PcmIsAOneShot();
	testX1EnvelopeWritesDoNotKey();

	testYmzChannelIsAOneShot();
	testYmzLatchSelectsTheVoice();
	testYmzSilentLevelIsNoNote();

	testOpxFmNote();
	testOpxAlgorithmDecidesTheCarrier();
	testOpxGroupLevelMutes();
	testOpxBlockIsAnOctave();
	testOpxSyncOneCopiesToThePair();
	testOpxPcmFollowsTheKey();
	testOpxPcmSampleIsMeasured();
	testOpxPcmTwelveBitDecodes();
	testOpxCapturePatch();
	testOpxSyncOnePairsAreSeparatePatches();
	testOpxSyncChangeKeepsTheRows();
	testOpxPcmBanksAreIndependent();
	testOpxRowNames();
	testOpxPlanMatchesRows();
	testOpxCarrierAgreesWithAudible();

	testC140Note();
	testC140EndAddressSetsTheLength();
	testC140EndAddressIsLatchedAtKeyOn();
	testC140LoopRunsUntilKeyOff();
	testC140ClockDoublesThePitch();
	testC140SilentVoiceIsNoNote();
	testC140HighVoiceNeedsTheHighOffsetByte();
	testC140TranspositionAndRoot();
	testC140RootIsStableAcrossRates();
	testC140WithoutRomKeepsTheRootRate();
	testC140NoisySampleFallsBackToTheRootRate();
	testC140System2BankIsFolded();
	testC140WaveFromRom();
	testC140SampleCollection();
	testC352WaveFromRom();
	testC352WrappingSample();
	testK054539SampleCollection();
	testK053260Kadpcm();
	testK053260SampleCollection();
	testQSoundAdpcm();
	testQSoundSampleCollection();
	testC352SampleCollection();
	testDisplayColumns();

	testC352Note();
	testC352KeyOnIsTheExecuteWrite();
	testC352EndAddressSetsTheLength();
	testC352KeyOffEndsALoopingVoice();
	testC352SilentVoiceIsNoNote();
	testC352RegistersAreSixteenBits();
	testC352SamplePeriodIsTheNote();
	testC352WithoutRomKeepsTheRootRate();
	testC352NoisySampleFallsBackToTheRootRate();
	testC352BankIsPartOfTheAddress();
	testC352WavetableCycle();
	testC352HighVoices();

	testK053260Note();
	testK053260KeyOnIsARisingEdge();
	testK053260LengthSetsTheDuration();
	testK053260LoopRunsUntilKeyOff();
	testK053260SilentVoiceIsNoNote();
	testK053260PercussionIsATrigger();
	testK053260UnmusicalPeriodIsATrigger();
	testK053260KadpcmIsMeasured();
	testK053260Voices();

	testK054539Note();
	testK054539MarkerSetsTheLength();
	testK054539VolumeAttenuates();
	testK054539LoopRunsUntilKeyOff();
	testK054539SilentVoiceIsNoNote();
	testK054539SixteenBitPcm();
	testK054539FourBitDpcm();
	testK054539SmoothAttackIsADrum();
	testK054539RetriggerIsANewNote();
	testK054539Voices();

	testQSoundNote();
	testQSoundRateIsTheKey();
	testQSoundLoopIsALength();
	testQSoundRateSlideIsNotANewNote();
	testQSoundRomBeyondFourMegabytes();
	testQSoundPercussion();
	testQSoundBankBelongsToTheNextVoice();
	testQSoundSilentVoiceIsNoNote();
	testQSoundChannelsAndAdpcm();

	testGa20Note();
	testGa20KeyOff();
	testGa20Percussion();
	testGa20AddressUnit();

	testSampledNoteHelpers();

	testPitchFieldsContract();

	testVgmLoaderIr();

	testMikeyNotes();

	testMsm5232Notes();

	testVsuNotes();

	testK005289Notes();

	testOkim6295Notes();
	testOkim6295Wave();
	testK007232Wave();
	testK007232Pitch();
	testOkim6295FourthVoice();
	testOkim6295Unpitched();

	testEs5503Note();
	testEs5503TableCycle();
	testEs5503KeyOff();
	testEs5503OneShot();
	testEs5503Percussion();
	testEs5503OscillatorCount();
	testEs5503Wave();
	testMultiPcmWave();
	testVsuWave();
	testK005289Wave();
	testMsm5232Shape();
	testSegaPcmSample();
	testSegaPcmWindowFollowsTheRegisters();

	testSegaPcmNote();
	testSegaPcmPitchIsAStep();
	testSegaPcmKeyOff();
	testSegaPcmPercussion();

	testChannelKindShapes();
	testOplPatchRegisters();
	testNesDpcmSampleIdentity();
	testNesNoisePitch();
	testNesPulseHitCount();
	testNesSweepSilenceIsPerFrame();
	testChannelFromChip();

	std::printf ("Result    : %s\n", failures == 0 ? "PASS" : "FAILURES");
	return failures == 0 ? 0 : 1;
}
