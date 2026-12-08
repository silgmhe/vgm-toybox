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

		/** **Every write to the group's slots bumps this.** `channelState` rebuilds the patch only
			when it has moved, because the row redraws on a change of `voicePatch` identity: handing
			back the same pointer between notes is what keeps sixty registers of patch from being
			copied on every frame. */
		uint32_t version = 0;
		uint32_t patchVersion = 0xFFFFFFFFu;
		std::shared_ptr<const VoicePatch> patch;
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
		else if (! wasKeyed && groups[group].sync == 3)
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

	const int sync = impl->groups[channel].sync;

	if (sync == 3)
	{
		// PCM: no pitch, no readable end - the decoder's own 80 ms gate is the note
		for (int bank = 0; bank < kBanks; ++bank)
		{
			if (impl->slots[bank * kSlotsPerBank + channel].gateOpen)
			{
				state.gate = true;
				state.period = kOneShotPeriod;
				state.volume = 15;
				return state;
			}
		}

		return state;
	}

	// FM: a keyed carrier that is not silent is the voice. When several carriers answer, the
	// loudest one decides the pitch and the velocity - a modulator never does.
	int bestBank = -1;
	int bestTl = 0x80;

	for (int bank = 0; bank < kBanks; ++bank)
	{
		const Impl::Slot& slot = impl->slots[bank * kSlotsPerBank + channel];
		if (! slot.keyed)
		{
			continue;
		}

		if (! opx::isCarrier (sync, slot.algorithm, bank))
		{
			continue;
		}

		if (slot.tl >= 0x7F)
		{
			continue;		// maximum attenuation: the operator contributes nothing
		}

		if (std::min (slot.ch0Level, slot.ch1Level) >= kSilentLevel)
		{
			continue;		// the group's two outputs are both muted
		}

		if (slot.tl < bestTl)
		{
			bestTl = slot.tl;
			bestBank = bank;
		}
	}

	if (bestBank < 0)
	{
		return state;
	}

	const Impl::Slot& voice = impl->slots[bestBank * kSlotsPerBank + channel];
	state.gate = true;
	state.block = voice.block;
	state.period = (uint32_t) voice.fns | ((uint32_t) (voice.multiple & 0x0F) << 12);
	state.volume = 15 - (bestTl * 15) / 127;
	state.patch = voice.waveform;

	// **The whole voice rides along, and only when the registers moved.** A row redraws when
	// `voicePatch` changes *identity*, so the pointer is reused between frames; a fresh one per
	// frame would re-render eighty thousand samples of a note whose timbre had not changed.
	Impl::Group& group = impl->groups[channel];

	if (group.patchVersion != group.version)
	{
		VoicePatch built;

		if (capturePatch (channel, built))
		{
			group.patch = std::make_shared<const VoicePatch> (std::move (built));
		}
		else
		{
			group.patch.reset ();		// two voices or four samples: no one patch to hand out
		}

		group.patchVersion = group.version;
	}

	state.voicePatch = group.patch;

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
					 && impl->groups[channel].sync == 3;
	return pcm ? ChannelKind::adpcmDrum : ChannelKind::fm;
}

bool Ymf271Decoder::isDrum (int channel) const
{
	return channel >= 0 && channel < channelCount_ && impl->groups[channel].sync == 3;
}

bool Ymf271Decoder::capturePatch (int channel, VoicePatch& out) const
{
	if (channel < 0 || channel >= channelCount_)
	{
		return false;
	}

	const int sync = impl->groups[channel].sync;

	// **Sync 1 is two voices sharing one group, sync 3 is four PCM slots.** Neither is a single
	// patch: a row that captured one would draw its group's second voice with the first one's
	// registers, which is a wrong picture rather than a missing one.
	if (sync != 0 && sync != 2)
	{
		return false;
	}

	out = VoicePatch {};
	out.model = ChipModel::ymf271;

	// **The sync byte comes first, and the order is load-bearing.** The core copies the synced
	// registers (0x0, 0x9, 0xA, 0xC, 0xD, 0xE) into the other banks only once it knows the group's
	// mode. A patch written before this line would land in bank 0 alone - a four-operator voice
	// with three operators missing.
	out.regs.push_back ({ (uint16_t) (0x600u | channel), (uint16_t) (sync & 0x03) });

	const int banks = (sync == 2) ? 3 : kBanks;		// sync 2's fourth bank is the PCM slot

	for (int bank = 0; bank < banks; ++bank)
	{
		const Impl::Slot& slot = impl->slots[bank * kSlotsPerBank + channel];

		for (int reg = 0; reg < 15; ++reg)
		{
			uint8_t value = slot.regs[reg];

			// **Never carry a key-on into the patch.** The driver keys the voice itself; a set bit
			// here would start the note inside `load`, before the pitch had been written.
			if (reg == 0x0)
			{
				value = (uint8_t) (value & 0xFEu);
			}

			out.regs.push_back ({ (uint16_t) ((bank << 8) | ((reg << 4) | channel)), value });
		}
	}

	return true;
}

} // namespace toybox::chips
