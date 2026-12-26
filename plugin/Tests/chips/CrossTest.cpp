// Cross-cutting checks: chip plans, pitch helpers, the VGM loader, display columns and channel wiring.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

#include "ChipDecoderTestSupport.h"

#include "chips/Ay8910Decoder.h"
#include "chips/OpnDecoder.h"
#include "chips/Pitch.h"
#include "formats/vgm/VgmSongLoader.h"
#include "midi/ChipPlans.h"
#include "midi/SongIr.h"
#include "playback/ChannelFromChip.h"
#include "playback/WaveShape.h"

namespace
{
	using namespace toybox::chip_test;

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
}

void runCrossTests (void)
{
	// First, because it is the cheapest thing here and because a table that promises nothing for a
	// chip whose decoder exists makes every test below describe a promise nobody can reach.
	testChipPlans ();
	testLinkedVoiceSetIsAskedOfTheDecoder ();
	testDisplayColumns ();
	testSampledNoteHelpers ();
	testPitchFieldsContract ();
	testVgmLoaderIr ();
	testChannelKindShapes ();
	testChannelFromChip ();
}
