// OPL family (Y8950 / OPL / OPLL / OPL2 / OPL3) and the YMF278b (OPL4) wavetable half.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "chips/OpnAdpcmB.h"
#include "chips/OplDecoder.h"
#include "chips/Ymf278bDecoder.h"

namespace
{
	using namespace toybox::chip_test;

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

	/** OPL2: FNUM 0x244 with block 4 is A4 at 3.58 MHz, and bit 5 of B0 is the key. */
	void testOpl2PitchAndKey (void)
	{
		Stream stream;
		stream.at (0, 0xA0, 0x44);			// FNUM low (0x244)
		stream.at (0, 0xB0, 0x32);			// FNUM bit 9, block 4, key on
		stream.at (22050, 0xB0, 0x12);		// same pitch, key off

		toybox::chips::OplDecoder decoder (toybox::chips::OplDecoder::Variant::opl2);
		decoder.reset (toybox::chips::ChipConfig { 3579545, 44100.0 });
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100, 44100.0);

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
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100, 44100.0);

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
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100, 44100.0);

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
		const auto notes = toybox::chips::extractNotes (decoder, stream.writes, 44100, 44100.0);

		check (notes.size() == 1 && notes[0].logicalChannel == 9,
			   "an OPL2 rhythm bit is one hit on channel 9");
		check (notes.size() == 1 && notes[0].isDrum, "the rhythm track is a drum track");
	}

	/** **The time base is a unit, not an audio rate.** At S98 v1's 100 Hz the OPL rhythm gate
		must be 10 ticks (100 ms), while 44.1 kHz keeps its old 4410-tick value. */
	void testTimeBaseDrivesGateLength (void)
	{
		using namespace toybox::chips;

		{
			OplDecoder decoder (OplDecoder::Variant::opl2);
			decoder.reset (ChipConfig { 3579545, 100.0 });

			RegisterWrite trigger;
			trigger.reg = 0xBD;
			trigger.value = 0x30;		// rhythm enable + bass drum
			decoder.write (trigger);

			decoder.advance (9);
			check (decoder.channelState (9).gate, "the 100 ms rhythm gate is open at 90 ms");
			decoder.advance (10);
			check (! decoder.channelState (9).gate, "and closes at 100 ms");
		}

		{
			OplDecoder decoder (OplDecoder::Variant::opl2);
			decoder.reset (ChipConfig { 3579545, 44100.0 });

			RegisterWrite trigger;
			trigger.reg = 0xBD;
			trigger.value = 0x30;
			decoder.write (trigger);

			decoder.advance (4409);
			check (decoder.channelState (9).gate, "at 44.1 kHz the gate is still the old 4410 ticks");
			decoder.advance (4410);
			check (! decoder.channelState (9).gate, "and closes on the same tick as before");
		}
	}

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
}

void runOplTests (void)
{
	testY8950CpuFedStream ();
	testY8950AdpcmRow ();
	testOpllVariantReachesTheDecoder ();
	testOpllPatchIsTheInstrumentByte ();
	testOpl2PatchIsBothOperators ();
	testOpl3PatchCarriesBothWaveforms ();
	testYmf278bWavetableVoice ();
	testYmf278bRamWave ();
	testOpl2PitchAndKey ();
	testOpllPitch ();
	testOpl3SecondBank ();
	testOplRhythm ();
	testTimeBaseDrivesGateLength ();
	testOplPatchRegisters ();
}
