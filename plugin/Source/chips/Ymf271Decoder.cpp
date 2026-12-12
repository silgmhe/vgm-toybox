#include "Ymf271Decoder.h"

#include <algorithm>

#include "Pitch.h"
#include "Ymf271Tables.h"

namespace toybox::chips
{
namespace
{
	// Most boards run the OPX at 16.9344 MHz, the same clock as the OPL4 next to it.
	constexpr uint32_t kDefaultClock = 16934400;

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
	constexpr uint32_t kOneShotPeriod = 0x80000000u;

	// A PCM slot has no length register that means anything in time (start/end/loop are sample
	// addresses), so the gate is a fixed window from the key-on edge - the X1-010's convention.
	constexpr uint32_t kPcmGateSamples = 3528;		// 80 ms at 44.1 kHz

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
			if ((period & kOneShotPeriod) != 0)
			{
				if (finePitch != nullptr)
				{
					*finePitch = 0;
				}

				return kOneShotNote;
			}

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
		bool gateOpen = false;		// PCM one-shot window
		uint32_t gateEnd = 0;
		uint8_t fnsHi = 0;		// 0xA: block in the high nibble, fns bits 8-11 below it
		uint16_t fns = 0;		// latched by 0x9, like the core
		uint8_t block = 0;
		uint8_t multiple = 0;	// 0x3
		uint8_t tl = 0;		// 0x4
		uint8_t waveform = 0;	// 0xB low nibble - the patch number this decoder reports
		uint8_t algorithm = 0;	// 0xC
		uint8_t ch0Level = 0;	// 0xD
		uint8_t ch1Level = 0;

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

	Slot slots[kSlots];
	Group groups[kSlotsPerBank];
	uint32_t now = 0;
	double clock = (double) kDefaultClock;
	std::unique_ptr<Ymf271NoteTable> table;

	void applySlot (int slotIndex, int reg, uint8_t value, uint32_t time);
};

void Ymf271Decoder::Impl::applySlot (int slotIndex, int reg, uint8_t value,
									 uint32_t time)
{
	Slot& slot = slots[slotIndex];
	const int group = slotIndex % kSlotsPerBank;
	const int bank = slotIndex / kSlotsPerBank;

	if (reg >= 0 && reg < 15)
	{
		slot.regs[reg] = value;		// the patch, as written; the fields below are what the note reads
	}

	++groups[group].version;

	switch (reg)
	{
	case 0x0:
	{
		const bool wasKeyed = slot.keyed;
		slot.keyed = (value & 0x01) != 0;

		if (! slot.keyed)
		{
			slot.gateOpen = false;
		}
		else if (! wasKeyed && isPcmSlot (groups[group].sync, bank))
		{
			slot.gateEnd = time + kPcmGateSamples;
			slot.gateOpen = true;
		}

		break;
	}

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

Ymf271Decoder::Ymf271Decoder() : impl (std::make_unique<Impl>())
{
	reset (ChipConfig { kDefaultClock, 44100.0 });
}

Ymf271Decoder::~Ymf271Decoder() = default;

void Ymf271Decoder::reset (const ChipConfig& config)
{
	[[maybe_unused]] const uint32_t clock = config.clockHz;
	[[maybe_unused]] const double sampleRate = config.timeBaseHz;
	(void) sampleRate;		// the one-shot window is counted in 44.1 kHz samples, the chip has no other time base

	impl = std::make_unique<Impl>();
	impl->clock = (clock > 100000) ? (double) clock : (double) kDefaultClock;
	impl->table = std::make_unique<Ymf271NoteTable> (impl->clock / 384.0);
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
			impl->applySlot (port * kSlotsPerBank + group, reg, w.value, w.sampleTime);
			return;
		}

		switch (impl->groups[group].sync)
		{
		case 0:
			for (int bank = 0; bank < kBanks; ++bank)
			{
				impl->applySlot (bank * kSlotsPerBank + group, reg, w.value, w.sampleTime);
			}
			break;

		case 1:
			// pair A is banks 0 / 2, pair B is banks 1 / 3
			impl->applySlot (port * kSlotsPerBank + group, reg, w.value, w.sampleTime);
			impl->applySlot ((port + 2) * kSlotsPerBank + group, reg, w.value, w.sampleTime);
			break;

		case 2:
			for (int bank = 0; bank < 3; ++bank)
			{
				impl->applySlot (bank * kSlotsPerBank + group, reg, w.value, w.sampleTime);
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

	// port 4 is the PCM register file (start/end/loop/format); none of it says when a sample ends,
	// and port 5/7 are not decoded by the core either.
}

void Ymf271Decoder::advance (uint32_t sampleTime)
{
	impl->now = sampleTime;

	for (auto& slot : impl->slots)
	{
		if (slot.gateOpen && sampleTime >= slot.gateEnd)
		{
			slot.gateOpen = false;
		}
	}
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
		// A sample has no pitch its registers describe; the decoder's 80 ms window is the note.
		//
		// **The slot is a voice whether or not a hit is sounding** - `audible` says it reaches the
		// mix, and `gate` says a hit is on it right now. Keeping the two apart matters outside the
		// notes: the export asks `audible`, and a sample row must stay draggable between hits.
		state.gate = slot.gateOpen;
		state.audible = true;
		state.period = kOneShotPeriod;
		state.volume = 15;
		return state;
	}

	// **An operator is a row whether or not it reaches the output.** MDPlayer reads the chip the
	// same way: the page shows what each slot is doing, and the mix decides separately which of
	// them is a voice. `audible` is that second answer - a property of the patch, not of whether a
	// key happens to be down, so a slot that can never be heard says so between notes too.
	const int keyBank = keyBankOf (sync, bank);
	const int algorithm = impl->slots[keyBank * kSlotsPerBank + group].algorithm;
	const bool silent = slot.tl >= 0x7F
						|| std::min (slot.ch0Level, slot.ch1Level) >= kSilentLevel;

	state.audible = opx::isCarrier (sync, algorithm, bank) && ! silent;

	if (! slot.keyed)
	{
		return state;
	}

	state.gate = true;
	state.block = slot.block;
	state.period = (uint32_t) slot.fns | ((uint32_t) (slot.multiple & 0x0F) << 12);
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
	(void) channel;		// one table: the PCM marker and the FM pitch share the period word
	return *impl->table;
}

ChannelKind Ymf271Decoder::channelKind (int channel) const
{
	const bool pcm = channel >= 0 && channel < channelCount_
					 && isPcmSlot (impl->groups[rowGroup (channel)].sync, rowBank (channel));
	return pcm ? ChannelKind::adpcmDrum : ChannelKind::fm;
}

bool Ymf271Decoder::isDrum (int channel) const
{
	return channel >= 0 && channel < channelCount_
		   && isPcmSlot (impl->groups[rowGroup (channel)].sync, rowBank (channel));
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
