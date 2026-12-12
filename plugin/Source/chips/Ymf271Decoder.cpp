#include "Ymf271Decoder.h"

#include <algorithm>
#include <array>
#include <map>
#include <vector>

#include "Pitch.h"
#include "Ymf271Tables.h"

namespace toybox::chips
{
namespace
{
	// **The chip's arithmetic lives in `Ymf271Tables.h`.** The renderer has to answer "what pitch
	// is this patch" with the same numbers - see `FmVoiceDriver`'s OPX dialect - and two copies of
	// `pow_table` would stay in agreement only until someone fixed one of them.
	using opx::kBanks;
	using opx::kBlockMask;
	using opx::kFnsMask;
	using opx::kMultipleMask;
	using opx::kMultipleShift;
	using opx::kSilentLevel;
	using opx::kSlots;
	using opx::kStepDivisor;

	constexpr int kSlotsPerBank = opx::kGroups;

	constexpr int kOneShotNote = 60;

	/** **A ceiling on what one row will draw.** Measured sample regions on the test set top out at
		49 KB; a hand-made file can put `end` at 0x7FFFFF, and 256K samples is already six seconds
		of audio per slot - enough to draw, and small enough that twelve slots stay in the megabytes. */
	constexpr std::size_t kMaxSampleSamples = 1u << 18;

	// **A row is a slot** and its name is `组-槽` (`1-1 … 12-4`); `Ymf271Tables.h` owns the one
	// conversion between the row numbering and the core's slot numbering.

	int rowGroup (int row) { return opx::groupOfRow (row); }
	int rowBank (int row) { return opx::bankOfRow (row); }

	int slotIndexOf (int row) { return opx::slotIndexOfRow (row); }

	/** A group's four slots are four samples in sync 3, and its fourth slot is one sample in sync 2. */
	bool isPcmSlot (int sync, int bank)
	{
		return sync == 3 || (sync == 2 && bank == 3);
	}

	/** **The bank whose writes the core copies the synced registers from.** Bank 0 in every mode
		except sync 1, where each pair has its own key bank - which is also why a pair's patch starts
		at its own bank and gets that bank keyed. */
	int keyBankOf (int sync, int bank)
	{
		return (sync == 1) ? (bank & 1) : 0;
	}

	class Ymf271NoteTable final : public NoteTable
	{
	public:
		explicit Ymf271NoteTable (double nativeRate) : nativeRate (nativeRate) {}

		int noteFor (uint32_t period, int block, int* finePitch) const override
		{
			const uint32_t fns = period & kFnsMask;
			if (fns == 0)
			{
				return -1;		// a phase increment of zero is silence, not a very low note
			}

			const int multiple = (int) ((period >> kMultipleShift) & kMultipleMask);
			const double hz = opx::slotHz (nativeRate, fns, (int) (block & kBlockMask), multiple);
			return quantiseFrequency (hz, finePitch);
		}

	private:
		double nativeRate;
	};
}

struct Ymf271Decoder::Impl
{
	struct Slot
	{
		bool keyed = false;			// 0x0 bit 0; the core's "active" also waits for the envelope
		uint8_t fnsHi = 0;		// 0xA: block in the high nibble, fns bits 8-11 below it
		uint16_t fns = 0;		// latched by 0x9, like the core
		uint8_t block = 0;
		uint8_t multiple = 0;	// 0x3
		uint8_t tl = 0;		// 0x4
		uint8_t waveform = 0;	// 0xB low nibble - the patch number this decoder reports
		uint8_t algorithm = 0;	// 0xC
		uint8_t ch0Level = 0;	// 0xD
		uint8_t ch1Level = 0;

		// **The PCM file (port 4).** `startAddr` is absolute in the ROM; `endOff` and `loopOff`
		// are offsets from it - the core keeps `stepptr` in sample-relative units and reads
		// `startaddr + (stepptr >> 16)` (`ymf271.c:751`), which is also why a driver writes an end
		// of 0x18FE for a 2 MB sample.
		uint32_t startAddr = 0;
		uint32_t endOff = 0;
		uint32_t loopOff = 0;
		uint8_t fs = 0;			// 0x9 bits 0-1
		uint8_t pcmBits = 8;	// 0x9 bit 2: 0 = 8-bit, 1 = 12-bit (three bytes per two samples)

		/** **The fifteen register bytes this slot was last written with**, indexed by register
			number. The named fields above are what the note needs; these are what a patch needs,
			and they are the only place the envelope, the LFO and the output levels survive long
			enough for `capturePatch` to replay them into a core. */
		uint8_t regs[15] = {};
	};

	struct Group
	{
		uint8_t sync = 0;		// 0x0/0x1/0x2/0x3 on the timer port; reset value is 4-op FM

		/** **Every write to the group's slots bumps this.** `channelState` rebuilds the patches only
			when it has moved, because the row redraws on a change of `voicePatch` identity: handing
			back the same pointer between notes is what keeps sixty registers of patch from being
			copied on every frame. */
		uint32_t version = 0;
		uint32_t patchVersion = 0xFFFFFFFFu;

		/** Sync 1 has two voices in one group; every other mode has one. Index is the pair. */
		std::shared_ptr<const VoicePatch> patch[2];
	};

	/** One sample region, decoded and measured. */
	struct Sample
	{
		std::shared_ptr<const std::vector<float>> wave;
		double cycle = 0.0;		// samples per period; 0 when nothing repeats
	};

	/** The key a measurement is cached under: the window and the format, never the pitch. */
	using SampleKey = std::array<uint32_t, 4>;

	/** **The bytes a PCM slot plays, decoded and measured once per window.**

		`endOff`/`loopOff` are offsets from `startAddr`, so the window is `[start, start + end]`; the
		loop region is what gets measured when it is long enough to be a loop. The decoding follows
		the core: 8-bit is a signed byte (`read << 8`), 12-bit is three bytes into two samples
		(`ymf271.c:756-759`).

		Measured lazily, from `channelState`/`noteFor` - the message thread - never from the audio
		thread, and cached per window: the test set has twelve to twenty-two windows a song.
	*/
	Sample sampleFor (const Slot& slot) const
	{
		const SampleKey key { slot.startAddr, slot.endOff, slot.loopOff, (uint32_t) slot.pcmBits };
		const auto found = samples.find (key);

		if (found != samples.end ())
		{
			return found->second;
		}

		Sample sample;

		const std::size_t bytes = (std::size_t) slot.endOff + 1u;
		const std::size_t available = (slot.startAddr < rom.size ()) ? rom.size () - slot.startAddr : 0;
		const std::size_t samplesAvailable = (slot.pcmBits == 8) ? available : (available / 3u) * 2u;

		std::size_t count = (slot.pcmBits == 8) ? bytes : (bytes / 3u) * 2u;
		count = std::min (count, samplesAvailable);
		count = std::min (count, kMaxSampleSamples);

		// **Sixteen samples is the floor the estimator needs**, not a measured length: it compares
		// the window against itself at every lag up to half of it, so a shorter region has nothing
		// to correlate and no shape worth drawing. Measured regions bottom out at 5 bytes, so this
		// does reject real hits - a one-shot shorter than that is a click either way.
		if (rom.empty () || count < 16u)
		{
			samples.emplace (key, sample);
			return sample;
		}

		std::vector<double> measured;
		measured.reserve (count);

		// Safe by the clamps above, and by the 12-bit case needing at most `count / 2 * 3` bytes.
		const uint8_t* base = rom.data () + slot.startAddr;

		for (std::size_t i = 0; i < count; ++i)
		{
			if (slot.pcmBits == 8)
			{
				measured.push_back ((double) (int8_t) base[i] / 128.0);
			}
			else
			{
				const std::size_t pair = (i / 2u) * 3u;
				const uint16_t raw = ((i & 1u) != 0u)
					? (uint16_t) (((uint16_t) base[pair + 2u] << 8) | (base[pair + 1u] & 0xF0u))
					: (uint16_t) (((uint16_t) base[pair] << 8) | (base[pair + 1u] & 0xF0u));
				measured.push_back ((double) (int16_t) raw / 32768.0);
			}
		}

		const std::size_t loopOffset = std::min<std::size_t> (slot.loopOff, count);
		const std::size_t loopLength = (slot.loopOff <= slot.endOff)
										 ? std::min<std::size_t> (slot.endOff - slot.loopOff + 1u,
																  count - loopOffset)
										 : 0;

		sample.cycle = estimateCycleLength (measured, loopOffset, loopLength);

		// The same fallback the C352 and the OPL4 make: a driver may loop a region shorter than the
		// estimator's window, and then the loop itself is the only period there is. A three-byte
		// hold tail comes out as 3 and is rejected below, which is what makes it a one-shot.
		if (sample.cycle <= 0.0 && loopLength > 0 && loopLength <= 256)
		{
			sample.cycle = (double) loopLength;
		}

		if (sample.cycle > 0.0 && sample.cycle < 8.0)
		{
			sample.cycle = 0.0;		// a click or a noise tail, not a note
		}

		auto waveform = std::make_shared<std::vector<float>> ();
		waveform->reserve (measured.size ());

		for (const double value : measured)
		{
			waveform->push_back ((float) value);
		}

		sample.wave = std::move (waveform);

		return samples.emplace (key, std::move (sample)).first->second;
	}

	/** **A PCM slot's pitch is not in its period word alone.** The rate comes from `fns`, `block`,
		`multiple` and `fs` together, and all four can change while the note plays, so this reads the
		slot rather than a captured word. Bytes a second for 8-bit; two samples per three bytes for
		12-bit. */
	double pcmRate (const Slot& slot) const
	{
		const double bytes = opx::pcmBytesPerSecond (nativeRate, slot.fns, slot.block, slot.multiple,
													 slot.fs);

		return (slot.pcmBits == 12) ? (bytes * 2.0 / 3.0) : bytes;
	}

	/** **A sample's note is its read rate over its own cycle**, so the table has to know which
		sample the slot is playing - the same shape the OPL4's voice table takes. One per slot:
		`noteTable()` returns a reference and `noteFor` is not told which channel it is for. */
	struct PcmNoteTable final : NoteTable
	{
		const Impl* owner = nullptr;
		int slotIndex = 0;

		int noteFor (uint32_t, int, int* finePitch) const override
		{
			if (finePitch != nullptr)
			{
				*finePitch = 0;
			}

			if (owner == nullptr)
			{
				return -1;
			}

			const Slot& slot = owner->slots[slotIndex];

			if (! slot.keyed)
			{
				return -1;
			}

			const Sample sample = owner->sampleFor (slot);

			if (sample.cycle <= 0.0)
			{
				return kOneShotNote;	// nothing repeats: the C4 trigger the other sample chips use
			}

			const SampledPitch pitch = describeSamplePitch (owner->pcmRate (slot), owner->nativeRate,
															sample.cycle, true);

			// **L1 only, as the C352 does it.** `note` is the rate register read against the chip's
			// reference rate; the sample's own root travels in `state.rootCents` and the user's
			// "sample root" setting decides whether to add it (design doc section 14). Folding the
			// root in here as well would count it twice for anyone with the setting on.
			const int note = quantiseTransposition (pitch.transposeCents, finePitch);

			// Outside MIDI's range is still a hit on a row: keep it visible rather than leave a
			// waveform with no note beside it. Two per cent of the test set lands out there.
			return (note < 0) ? kOneShotNote : note;
		}
	};

	Slot slots[kSlots];
	Group groups[kSlotsPerBank];

	/** The clock and the rate it implies, both filled by `reset` - the constructor only allocates.
		A song may name a clock of its own, so these are not constants of the chip. */
	double clock = 0.0;
	double nativeRate = 0.0;
	std::unique_ptr<Ymf271NoteTable> table;

	/** The song's `0x85` image, and what has been measured out of it. The ROM outlives a `reset`
		(see `setRom`); the measurements do not, because they are derived from it. */
	std::vector<uint8_t> rom;
	mutable std::map<SampleKey, Sample> samples;
	std::array<PcmNoteTable, kSlots> pcmTables {};

	Impl (void)
	{
		for (int i = 0; i < kSlots; ++i)
		{
			pcmTables[(std::size_t) i].owner = this;
			pcmTables[(std::size_t) i].slotIndex = i;
		}
	}

	void applySlot (int slotIndex, int reg, uint8_t value);

	/** The PCM file's own write path: address nibble -> slot, high nibble -> field. */
	void applyPcm (int nibble, int field, uint8_t value);
};

void Ymf271Decoder::Impl::applySlot (int slotIndex, int reg, uint8_t value)
{
	Slot& slot = slots[slotIndex];
	const int group = slotIndex % kSlotsPerBank;

	if (reg >= 0 && reg < 15)
	{
		slot.regs[reg] = value;		// the patch, as written; the fields below are what the note reads
	}

	++groups[group].version;

	switch (reg)
	{
	case 0x0:
		slot.keyed = (value & 0x01) != 0;
		break;

	// One slot's parameter block, by offset inside it:
	//
	//   0x0  key-on and the slot's control bits (the edge is what starts a note)
	//   0x3  MULTIPLE, the operator's frequency multiplier
	//   0x4  TL, total level - attenuation from the loudest, so a large value is quiet
	//   0x9/0xA  FNS, the frequency number: low eight bits at 0x9, and the high byte at 0xA also
	//            carries the block (octave), which is why both are latched together
	//   0xB  waveform select
	//   0xC  algorithm, which decides how many operators a note really uses
	//   0xD  channel 0 and 1 levels, one nibble each
	case 0x3:
		slot.multiple = value & 0x0F;
		break;

	case 0x4:
		slot.tl = value & 0x7F;
		break;

	case 0x9:
		// the core latches both halves here and reads the block out of the high byte
		slot.fns = (uint16_t) (((slot.fnsHi << 8) & 0x0F00) | value);
		slot.block = (uint8_t) ((slot.fnsHi >> 4) & 0x0F);
		break;

	case 0xA:
		slot.fnsHi = value;
		break;

	case 0xB:
		slot.waveform = value & 0x07;
		break;

	case 0xC:
		slot.algorithm = value & 0x0F;
		break;

	case 0xD:
		slot.ch0Level = (uint8_t) (value >> 4);
		slot.ch1Level = (uint8_t) (value & 0x0F);
		break;

	default:
		break;		// envelope, LFO and the ch2/ch3 levels do not change the note
	}
}

/** **Port 4 is the PCM file, and its address nibble is a slot number**, not a group: `pcm_tab`
	maps 0,1,2 to bank 0's groups 0/4/8, 4,5,6 to bank 1's, and so on - which is why only every
	fourth group can hold samples and 3/7/11/15 are holes.

	`end` and `loop` are offsets from `startAddr`: the core keeps its position in sample-relative
	units and reads `startaddr + (stepptr >> 16)`, so a driver's `0x18FE` is a 6 KB sample at a 2 MB
	base, not an address before it.
*/
void Ymf271Decoder::Impl::applyPcm (int nibble, int field, uint8_t value)
{
	const int index = (nibble >= 0 && nibble < 16) ? opx::kPcmSlot[nibble] : -1;

	if (index < 0)
	{
		return;
	}

	Slot& slot = slots[index];
	const uint32_t byte = value;

	switch (field)
	{
	case 0x0: slot.startAddr = (slot.startAddr & ~0xFFu) | byte; break;
	case 0x1: slot.startAddr = (slot.startAddr & ~0xFF00u) | (byte << 8); break;
	case 0x2: slot.startAddr = (slot.startAddr & ~0xFF0000u) | ((byte & 0x7Fu) << 16); break;

	case 0x3: slot.endOff = (slot.endOff & ~0xFFu) | byte; break;
	case 0x4: slot.endOff = (slot.endOff & ~0xFF00u) | (byte << 8); break;
	case 0x5: slot.endOff = (slot.endOff & ~0xFF0000u) | ((byte & 0x7Fu) << 16); break;

	case 0x6: slot.loopOff = (slot.loopOff & ~0xFFu) | byte; break;
	case 0x7: slot.loopOff = (slot.loopOff & ~0xFF00u) | (byte << 8); break;
	case 0x8: slot.loopOff = (slot.loopOff & ~0xFF0000u) | ((byte & 0x7Fu) << 16); break;

	case 0x9:
		// `srcnote` and `srcb` live in this byte too and the core ignores both (its header lists
		// them as TODO), so neither is modelled here - a number nothing reads is a second answer.
		slot.fs = (uint8_t) (value & 0x03);
		slot.pcmBits = (value & 0x04) ? 12 : 8;
		break;

	default:
		break;
	}
}

Ymf271Decoder::Ymf271Decoder() : impl (std::make_unique<Impl>())
{
	reset (ChipConfig { kOpxClock, 44100.0 });
}

Ymf271Decoder::~Ymf271Decoder() = default;

void Ymf271Decoder::reset (const ChipConfig& config)
{
	const uint32_t clock = config.clockHz;

	// **The ROM is the song's, not the run's.** A seek resets every decoder, and a sample that had
	// to be re-attached on each one would be gone after the first loop - so the image is carried
	// across, and only the measurements derived from it are thrown away.
	std::vector<uint8_t> keptRom = std::move (impl->rom);

	impl = std::make_unique<Impl> ();
	impl->clock = (clock > 100000) ? (double) clock : (double) kOpxClock;
	impl->nativeRate = impl->clock / kOpxRateDivisor;
	impl->table = std::make_unique<Ymf271NoteTable> (impl->nativeRate);
	impl->rom = std::move (keptRom);
}

void Ymf271Decoder::setRom (std::vector<uint8_t> rom)
{
	impl->rom = std::move (rom);
	impl->samples.clear ();		// measured from bytes that are no longer there
}

void Ymf271Decoder::write (const RegisterWrite& w)
{
	const uint8_t port = (uint8_t) (w.port & 0x7F);

	if (port <= 3)
	{
		// The FM register files: port 0 also propagates the synced registers to the other banks.
		const int group = opx::kFmGroup[w.reg & 0x0F];
		if (group < 0)
		{
			return;
		}

		const int reg = (w.reg >> 4) & 0x0F;
		const bool synced = (reg == 0x0 || reg == 0x9 || reg == 0xA || reg == 0xC
							 || reg == 0xD || reg == 0xE);

		int keyBank = -1;		// the bank whose writes the group copies, -1 for no propagation
		switch (impl->groups[group].sync)
		{
		case 0:
			keyBank = 0;
			break;

		case 1:
			keyBank = (port <= 1) ? (int) port : -1;
			break;

		case 2:
			keyBank = 0;
			break;

		default:
			break;		// sync 3 is four independent PCM slots: every write is its own
		}

		if (! synced || (int) port != keyBank)
		{
			impl->applySlot (port * kSlotsPerBank + group, reg, w.value);
			return;
		}

		switch (impl->groups[group].sync)
		{
		case 0:
			for (int bank = 0; bank < kBanks; ++bank)
			{
				impl->applySlot (bank * kSlotsPerBank + group, reg, w.value);
			}
			break;

		case 1:
			// pair A is banks 0 / 2, pair B is banks 1 / 3
			impl->applySlot (port * kSlotsPerBank + group, reg, w.value);
			impl->applySlot ((port + 2) * kSlotsPerBank + group, reg, w.value);
			break;

		case 2:
			for (int bank = 0; bank < 3; ++bank)
			{
				impl->applySlot (bank * kSlotsPerBank + group, reg, w.value);
			}
			break;

		default:
			break;
		}

		return;
	}

	if (port == 6)
	{
		// Timer and group control share one register file; 0x00-0x0F are the group sync modes.
		if ((w.reg & 0xF0) != 0)
		{
			return;
		}

		const int group = opx::kFmGroup[w.reg & 0x0F];
		if (group < 0)
		{
			return;
		}

		impl->groups[group].sync = (uint8_t) (w.value & 0x03);
		return;
	}

	if (port == 4)
	{
		// The PCM file: start/end/loop addresses and the read format. It says nothing about *when*
		// a sample ends - the core loops between loop and end forever - so the note's length is
		// the driver's key-off, not anything here.
		impl->applyPcm (w.reg & 0x0F, (w.reg >> 4) & 0x0F, w.value);
		return;
	}

	// port 5 and port 7 are not decoded by the core either.
}

void Ymf271Decoder::advance (uint32_t sampleTime)
{
	// **Nothing here is timed.** A note's length is the driver's key-off edge, and the pitch comes
	// from the registers; there is no window to expire, so the interface's clock is not read.
	(void) sampleTime;
}

ChannelState Ymf271Decoder::channelState (int channel) const
{
	ChannelState state;

	if (channel < 0 || channel >= channelCount_)
	{
		return state;
	}

	state.present = true;

	const int group = rowGroup (channel);
	const int bank = rowBank (channel);
	const int sync = impl->groups[group].sync;
	const Impl::Slot& slot = impl->slots[slotIndexOf (channel)];

	if (isPcmSlot (sync, bank))
	{
		// **A sample's pitch is its read rate over its own cycle**, and its shape is the bytes the
		// slot plays. Neither is a register value, so both come from the song's ROM through
		// `sampleFor` - measured once per window, on this thread.
		const Impl::Sample sample = impl->sampleFor (slot);
		const double rate = impl->pcmRate (slot);
		const bool silent = opx::isSilentOperator (slot.tl, slot.ch0Level, slot.ch1Level);

		state.gate = slot.keyed;
		state.audible = true;
		state.wave = sample.wave;

		// **Only a slot with bytes declares a rate.** A rate with no wave is what the export reads
		// as "this channel carries a sample" and would write an empty file for.
		if (sample.wave != nullptr)
		{
			state.sampleRate = (float) rate;
		}

		state.period = (uint32_t) slot.fns | ((uint32_t) (slot.multiple & 0x0F) << kMultipleShift);
		state.block = slot.block & kBlockMask;
		state.volume = silent ? 0 : 15 - (slot.tl * 15) / 127;

		if (sample.wave != nullptr && sample.cycle > 0.0)
		{
			const SampledPitch pitch = describeSamplePitch (rate, impl->nativeRate, sample.cycle, true);

			state.hz = pitch.hz;
			state.transposeCents = pitch.transposeCents;
			state.rootCents = pitch.rootCents;
			state.pitchSource = pitch.source;
		}

		return state;
	}

	// **An operator is a row whether or not it reaches the output.** MDPlayer reads the chip the
	// same way: the page shows what each slot is doing, and the mix decides separately which of
	// them is a voice. `audible` is that second answer - a property of the patch, not of whether a
	// key happens to be down, so a slot that can never be heard says so between notes too.
	const int keyBank = keyBankOf (sync, bank);
	const int algorithm = impl->slots[keyBank * kSlotsPerBank + group].algorithm;
	const bool silent = opx::isSilentOperator (slot.tl, slot.ch0Level, slot.ch1Level);

	state.audible = opx::isCarrier (sync, algorithm, bank) && ! silent;

	if (! slot.keyed)
	{
		return state;
	}

	state.gate = true;
	state.block = slot.block;
	state.period = (uint32_t) slot.fns | ((uint32_t) (slot.multiple & 0x0F) << kMultipleShift);
	state.volume = 15 - (slot.tl * 15) / 127;
	state.patch = slot.waveform;

	// **The whole voice rides on the slots that can be heard.** A modulator has no sound of its own,
	// and handing it the voice's patch would draw a waveform for a row that cannot play one.
	Impl::Group& voice = impl->groups[group];

	if (voice.patchVersion != voice.version)
	{
		for (int pair = 0; pair < 2; ++pair)
		{
			VoicePatch built;

			if (buildPatch (group, pair, built))
			{
				voice.patch[pair] = std::make_shared<const VoicePatch> (std::move (built));
			}
			else
			{
				voice.patch[pair].reset ();
			}
		}

		voice.patchVersion = voice.version;
	}

	if (state.audible)
	{
		state.voicePatch = voice.patch[(size_t) ((sync == 1) ? (bank & 1) : 0)];
	}

	return state;
}

const NoteTable& Ymf271Decoder::noteTable (int channel) const
{
	// **A sample's note needs the sample, not a period word.** FM rows share one table - the
	// pitch is entirely in `fns`/`block`/`multiple` - while a PCM row's note is its read rate over
	// its own cycle, so it gets the table that can look the cycle up.
	if (channel >= 0 && channel < channelCount_
		&& isPcmSlot (impl->groups[rowGroup (channel)].sync, rowBank (channel)))
	{
		return impl->pcmTables[(std::size_t) slotIndexOf (channel)];
	}

	return *impl->table;
}

ChannelKind Ymf271Decoder::channelKind (int channel) const
{
	if (channel < 0 || channel >= channelCount_)
	{
		return ChannelKind::fm;
	}

	if (! isPcmSlot (impl->groups[rowGroup (channel)].sync, rowBank (channel)))
	{
		return ChannelKind::fm;
	}

	// The same split the K054539 makes: a sample with no measurable period is a drum, one with a
	// period is a sampled voice. Reporting `adpcmDrum` for both would label every pitched PCM row
	// a drum for as long as the channel exists.
	return isDrum (channel) ? ChannelKind::adpcmDrum : ChannelKind::ymf271Pcm;
}

bool Ymf271Decoder::isDrum (int channel) const
{
	if (channel < 0 || channel >= channelCount_
		|| ! isPcmSlot (impl->groups[rowGroup (channel)].sync, rowBank (channel)))
	{
		return false;
	}

	return impl->sampleFor (impl->slots[slotIndexOf (channel)]).cycle <= 0.0;
}

bool Ymf271Decoder::capturePatch (int channel, VoicePatch& out) const
{
	if (channel < 0 || channel >= channelCount_)
	{
		return false;
	}

	const int sync = impl->groups[rowGroup (channel)].sync;
	const int bank = rowBank (channel);

	if (isPcmSlot (sync, bank))
	{
		return false;		// a sample's registers describe its bytes, not a voice
	}

	return buildPatch (rowGroup (channel), (sync == 1) ? (bank & 1) : 0, out);
}

bool Ymf271Decoder::buildPatch (int group, int pair, VoicePatch& out) const
{
	const int sync = impl->groups[group].sync;

	if (sync == 3 || pair < 0 || pair > 1 || (sync != 1 && pair != 0))
	{
		return false;		// four samples, or a second pair in a mode that has only one
	}

	out = VoicePatch {};
	out.model = ChipModel::ymf271;

	// **The sync byte comes first, and the order is load-bearing.** The core copies the synced
	// registers (0x0, 0x9, 0xA, 0xC, 0xD, 0xE) into the other banks only once it knows the group's
	// mode. A patch written before this line would land in bank 0 alone - a four-operator voice
	// with three operators missing.
	out.regs.push_back ({ (uint16_t) (0x600u | group), (uint16_t) (sync & 0x03) });

	// **Which banks are one voice.** Sync 0 is four operators; sync 2 is three plus a sample;
	// sync 1 is two pairs - banks 0+2 and 1+3 - and capturing one pair alone is what lets it be
	// drawn and keyed without its neighbour.
	int firstBank = 0;
	int bankStride = 1;
	int bankCount = (sync == 2) ? 3 : kBanks;

	if (sync == 1)
	{
		firstBank = pair;
		bankStride = 2;
		bankCount = 2;
	}

	for (int i = 0; i < bankCount; ++i)
	{
		const int bank = firstBank + i * bankStride;
		const Impl::Slot& slot = impl->slots[bank * kSlotsPerBank + group];

		for (int reg = 0; reg < 15; ++reg)
		{
			uint8_t value = slot.regs[reg];

			// **Never carry a key-on into the patch.** The driver keys the voice itself; a set bit
			// here would start the note inside `load`, before the pitch had been written.
			if (reg == 0x0)
			{
				value = (uint8_t) (value & 0xFEu);
			}

			out.regs.push_back ({ (uint16_t) ((bank << 8) | ((reg << 4) | group)), value });
		}
	}

	return true;
}

} // namespace toybox::chips
