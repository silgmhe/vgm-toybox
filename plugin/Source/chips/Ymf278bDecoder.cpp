#include "Ymf278bDecoder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

#include "Pitch.h"

namespace toybox::chips
{
namespace
{

constexpr int kVoices = 24;
constexpr uint32_t kFnumMask = 0x3FF;

/** The core's `calcStep` (`ymf278b.c:463-474`): a 16.16 advance through the sample per output
	sample. Kept as the chip writes it - shifts, not a floating-point multiply - so the integer
	truncation of an octave below the reference stays the same number the core uses. */
double stepFor (int octave, uint16_t fn)
{
	if (octave == -8)
	{
		return 0.0;
	}

	const uint32_t base = (uint32_t) fn + 1024u;
	const int shift = 5 + octave;

	return (shift >= 0) ? (double) (base << shift) : (double) (base >> -shift);
}

int8_t signedOctave (uint8_t nibble)
{
	return (int8_t) ((nibble & 0x08) != 0 ? (int) (nibble | 0xF0) : (int) nibble);
}

} // namespace

struct Ymf278bDecoder::Impl
{
	struct Voice
	{
		uint8_t waveLow = 0;
		bool waveHigh = false;
		uint16_t fn = 0;
		int8_t octave = 0;
		uint8_t totalLevel = 0;		// 7-bit attenuation, 0 loudest
		uint8_t pan = 0;
		bool keyed = false;
		uint32_t keyOns = 0;
	};

	/** One wave header's answer, measured once. The header lives in the ROM, not in a register, so
		a voice changing wave number is what makes a new entry. */
	struct Sample
	{
		uint32_t start = 0;
		uint32_t length = 0;		// sample positions, not bytes: 12-bit packs two in three
		uint32_t loop = 0;
		uint8_t bits = 0;
		double cycle = 0.0;
		std::shared_ptr<const std::vector<float>> wave;
	};

	/** The note extractor asks a `NoteTable`, not `ChannelState::hz`, so a sample's note needs a
		table that knows which wave its channel is playing. One per voice, like the C352's: the
		period is the FN field, the block is OCT, and the cycle comes from the sample header. */
	struct VoiceNoteTable final : NoteTable
	{
		const Impl* owner = nullptr;
		int channel = 0;

		int noteFor (uint32_t period, int block, int* finePitch) const override
		{
			if (finePitch != nullptr)
			{
				*finePitch = 0;
			}

			if (owner == nullptr || channel < 0 || channel >= kVoices)
			{
				return -1;
			}

			const Voice& voice = owner->voices[(std::size_t) channel];

			if (! voice.keyed)
			{
				return -1;
			}

			const Sample sample = owner->sampleFor (voice);

			if (sample.cycle <= 0.0)
			{
				// A recorded sample with no repeating period is a drum or a one-shot: the same C4
				// trigger the other sample decoders use for an unmeasurable pitch. Returning -1
				// would make the row exist with a waveform and no note, which is the "empty row"
				// this stage exists to remove.
				return 60;
			}

			const double rate = stepFor (block, (uint16_t) (period & kFnumMask))
								* owner->streamRate / 65536.0;
			const SampledPitch pitch = describeSamplePitch (rate, owner->streamRate, sample.cycle, true);

			return quantiseFrequency (pitch.hz, finePitch);
		}
	};

	std::array<Voice, kVoices> voices {};
	std::array<VoiceNoteTable, kVoices> tables {};
	std::vector<uint8_t> rom;
	std::vector<uint8_t> ram;		// 0x87: MoonSound's sample RAM, after the ROM
	mutable std::map<uint32_t, Sample> samples;

	double clock = 28636350.0;
	double streamRate = 44100.0;
	uint8_t header = 0;		// 0x02 bits 2-4: the base of the wave-header table

	Impl ()
	{
		for (int channel = 0; channel < kVoices; ++channel)
		{
			tables[(std::size_t) channel].owner = this;
			tables[(std::size_t) channel].channel = channel;
		}
	}

	uint16_t waveOf (const Voice& voice) const
	{
		return (uint16_t) ((uint16_t) voice.waveLow | (voice.waveHigh ? 0x100u : 0u));
	}

	/** The core's header address (`ymf278b.c`, case 0): waves 384 and up live behind the header
		table's base, everything below is one 12-byte record each. */
	uint32_t headerAddress (uint16_t wave) const
	{
		if (wave < 384 || header == 0)
		{
			return (uint32_t) wave * 12u;
		}

		return (uint32_t) header * 0x80000u + (uint32_t) (wave - 384) * 12u;
	}

	uint32_t ramBase (void) const
	{
		return (uint32_t) rom.size ();
	}

	/** Bytes available from `address` inside the region that owns it, or 0 when unmapped. */
	uint32_t availableFrom (uint32_t address) const
	{
		if (address < rom.size ())
		{
			return (uint32_t) rom.size () - address;
		}

		const uint32_t base = ramBase ();

		if (address >= base && address - base < ram.size ())
		{
			return (uint32_t) ram.size () - (address - base);
		}

		return 0;
	}

	bool readable (uint32_t address, uint32_t length) const
	{
		return length <= availableFrom (address);
	}

	uint8_t byteAt (uint32_t address) const
	{
		if (address < rom.size ())
		{
			return rom[address];
		}

		const uint32_t base = ramBase ();

		if (address >= base && address - base < ram.size ())
		{
			return ram[address - base];
		}

		return 0;
	}

	/** The sample's own shape and period. Length and endpoint follow `ymf278b_getSample` and
		`ymf278b_nextPos`: the endpoint is a negative length (0x10000 - end), and the loop is a
		position inside that span. */
	Sample sampleFor (const Voice& voice) const
	{
		const uint16_t wave = waveOf (voice);
		const uint32_t key = ((uint32_t) header << 16) | wave;
		const auto found = samples.find (key);

		if (found != samples.end ())
		{
			return found->second;
		}

		Sample sample;
		const uint32_t headerBytes = headerAddress (wave);

		if (! readable (headerBytes, 12u))
		{
			samples.emplace (key, sample);
			return sample;
		}

		sample.bits = (uint8_t) ((byteAt (headerBytes) >> 6) & 0x03);
		sample.start = (uint32_t) byteAt (headerBytes + 2)
					   | ((uint32_t) byteAt (headerBytes + 1) << 8)
					   | ((uint32_t) (byteAt (headerBytes) & 0x3F) << 16);
		sample.loop = (uint32_t) byteAt (headerBytes + 4) | ((uint32_t) byteAt (headerBytes + 3) << 8);

		const uint16_t end = (uint16_t) ((uint16_t) byteAt (headerBytes + 6)
										 | ((uint16_t) byteAt (headerBytes + 5) << 8));
		sample.length = 0x10000u - (uint32_t) end;

		if (sample.length == 0 || availableFrom (sample.start) == 0)
		{
			samples.emplace (key, sample);
			return sample;
		}

		// The three widths read a different number of bytes per sample, so the span has to be
		// clamped in samples - not bytes - or a 12-bit voice reads past the image.
		const std::size_t available = availableFrom (sample.start);
		std::size_t limit = available;

		if (sample.bits == 2)
		{
			limit = available / 2;
		}
		else if (sample.bits == 1)
		{
			limit = (available / 3) * 2;
		}

		sample.length = (uint32_t) std::min<std::size_t> (sample.length, limit);

		if (sample.length == 0)
		{
			samples.emplace (key, sample);
			return sample;
		}

		// The shared measurement works on doubles (Pitch.h), while a row draws floats. Measure the
		// double copy, then hand the row a float vector - the same split the C352 makes.
		std::vector<double> measured;
		measured.reserve (sample.length);

		for (uint32_t i = 0; i < sample.length; ++i)
		{
			const uint32_t address = sample.start + i;
			double value = 0.0;

			switch (sample.bits)
			{
			case 0:
				// `readMem << 8` in the core is the same as sign-extending the byte.
				value = (double) (int8_t) byteAt (address) / 128.0;
				break;

			case 1:
			{
				const uint32_t pair = sample.start + (i / 2) * 3;
				const uint16_t raw = (i & 1) != 0
					? (uint16_t) (((uint16_t) byteAt (pair + 2) << 8) | (byteAt (pair + 1) & 0xF0))
					: (uint16_t) (((uint16_t) byteAt (pair) << 8) | ((byteAt (pair + 1) & 0x0F) << 4));
				value = (double) (int16_t) raw / 32768.0;
				break;
			}

			case 2:
			{
				const uint32_t pair = sample.start + i * 2;
				const uint16_t raw = (uint16_t) (((uint16_t) byteAt (pair) << 8) | byteAt (pair + 1));
				value = (double) (int16_t) raw / 32768.0;
				break;
			}

			default:
				value = 0.0;
				break;
			}

			measured.push_back (value);
		}

		const std::size_t loopOffset = std::min<std::size_t> (sample.loop, sample.length);
		const std::size_t loopLength = sample.length - loopOffset;

		double cycle = estimateCycleLength (measured, loopOffset, loopLength);

		auto waveform = std::make_shared<std::vector<float>> ();
		waveform->reserve (measured.size ());

		for (const double value : measured)
		{
			waveform->push_back ((float) value);
		}

		// The driver may loop a table shorter than a measurement window; a loop that short can only
		// be the cycle itself. The C352 makes the same call for its sixteen-byte wavetable songs
		// (`C352Decoder.cpp:283`), and it is the difference between a note and an empty cell.
		if (cycle <= 0.0 && loopLength > 0 && loopLength <= 256)
		{
			cycle = (double) loopLength;
		}

		// A loop shorter than the estimator's shortest lag is a noise tail or a click, not a note.
		// Leaving it as a cycle put four samples at 44.1 kHz onto D7 for every percussion voice; the
		// caller's C4 trigger is the honest answer for a sample with no musical period.
		if (cycle > 0.0 && cycle < 8.0)
		{
			cycle = 0.0;
		}

		sample.cycle = cycle;
		sample.wave = std::move (waveform);
		const auto inserted = samples.emplace (key, std::move (sample));
		return inserted.first->second;
	}
};

Ymf278bDecoder::Ymf278bDecoder () : impl (std::make_unique<Impl> ())
{
}

Ymf278bDecoder::~Ymf278bDecoder () = default;

void Ymf278bDecoder::reset (const ChipConfig& config)
{
	impl->voices = {};
	impl->header = 0;
	impl->samples.clear ();
	impl->clock = config.clockHz > 0 ? (double) config.clockHz : 28636350.0;
	impl->streamRate = config.deviceRateHz > 0.0 ? config.deviceRateHz
												 : (config.timeBaseHz > 0.0 ? config.timeBaseHz : 44100.0);

	// The ROM survives a reset: it is the chip's memory, not part of the transport state, and the
	// replayer attaches it once per device. A new song replaces it in `attachMemory`.
}

void Ymf278bDecoder::attachMemory (const ChipMemory& memory)
{
	impl->rom.clear ();

	if (memory.bytes != nullptr && ! memory.bytes->empty ())
	{
		impl->rom = *memory.bytes;
	}

	impl->samples.clear ();
}

void Ymf278bDecoder::attachSecondaryMemory (const ChipMemory& memory)
{
	if (memory.bytes == nullptr || memory.bytes->empty ())
	{
		return;
	}

	impl->ram = *memory.bytes;

	// **The RAM starts after the ROM, and MoonSound's ROM is 2 MB.** A song that uploads only
	// 0x87 still addresses its wave table at `0x200000`; keeping the ROM at its hardware size
	// (zero-filled when no 0x84 block exists) is what puts the RAM where the driver expects it.
	if (impl->rom.size () < 0x200000u)
	{
		impl->rom.resize (0x200000u, 0);
	}

	impl->samples.clear ();
}

void Ymf278bDecoder::write (const RegisterWrite& write)
{
	// Ports 0 and 1 are the linked OPL3's banks; 3-5 are the chip's memory window. Only port 2 is
	// this decoder's register file, and it is the only one it may read as voices.
	if (write.port != 2)
	{
		return;
	}

	const uint8_t reg = write.reg;

	if (reg >= 0x08 && reg <= 0xF7)
	{
		const int index = reg - 0x08;
		const int slot = index % kVoices;
		const int parameter = index / kVoices;

		if (slot < 0 || slot >= kVoices)
		{
			return;
		}

		Impl::Voice& voice = impl->voices[(std::size_t) slot];

		switch (parameter)
		{
		case 0:
			voice.waveLow = write.value;
			break;

		case 1:
			voice.waveHigh = (write.value & 0x01) != 0;
			voice.fn = (uint16_t) ((voice.fn & 0x380u) | (write.value >> 1));
			break;

		case 2:
			voice.fn = (uint16_t) ((voice.fn & 0x07Fu) | ((write.value & 0x07u) << 7));
			voice.octave = signedOctave ((uint8_t) ((write.value >> 4) & 0x0F));
			break;

		case 3:
			voice.totalLevel = (uint8_t) (write.value >> 1);
			break;

		case 4:
		{
			// Bit 4 mutes both sides, which is a pan of -inf rather than a key state.
			voice.pan = (write.value & 0x10) != 0 ? 8 : (uint8_t) (write.value & 0x0F);

			const bool nowKeyed = (write.value & 0x80) != 0;

			if (nowKeyed && ! voice.keyed)
			{
				++voice.keyOns;
			}

			voice.keyed = nowKeyed;
			break;
		}

		default:
			// 5-9 are the envelope; a row's gate is the key bit, and the v1 decoder does not
			// simulate the envelope. The values stay unreadable by design rather than half-read.
			break;
		}

		return;
	}

	if (reg == 0x02)
	{
		const uint8_t header = (uint8_t) ((write.value >> 2) & 0x07);

		if (header != impl->header)
		{
			impl->header = header;
			impl->samples.clear ();
		}
	}
}

void Ymf278bDecoder::advance (uint32_t sampleTime)
{
	(void) sampleTime;
}

ChannelState Ymf278bDecoder::channelState (int channel) const
{
	ChannelState state;

	if (channel < 0 || channel >= kVoices)
	{
		return state;
	}

	const Impl::Voice& voice = impl->voices[(std::size_t) channel];
	const Impl::Sample sample = impl->sampleFor (voice);

	state.present = true;
	state.gate = voice.keyed;
	state.keyOns = voice.keyOns;
	state.period = voice.fn;
	state.block = voice.octave;
	state.tableWave = false;

	// TL is seven bits of attenuation, 0 loudest and 0x7F silent (the core maps 0x7F to 0xFF).
	state.volume = voice.totalLevel >= 0x7F
					   ? 0
					   : 15 - ((int) voice.totalLevel * 15 + 63) / 127;

	state.wave = sample.wave;

	if (sample.wave != nullptr && sample.cycle > 0.0)
	{
		const double rate = stepFor (voice.octave, voice.fn) * impl->streamRate / 65536.0;
		const SampledPitch pitch = describeSamplePitch (rate, impl->streamRate, sample.cycle, true);

		state.hz = pitch.hz;
		state.transposeCents = pitch.transposeCents;
		state.rootCents = pitch.rootCents;
		state.pitchSource = pitch.source;
		state.sampleRate = (float) rate;
	}

	return state;
}

const NoteTable& Ymf278bDecoder::noteTable (int channel) const
{
	// The note extractor reads `noteFor`, not `channelState.hz`; a sample's cycle belongs to the
	// wave its channel is playing, so each voice gets a table that can find that wave.
	const std::size_t index = (channel >= 0 && channel < kVoices) ? (std::size_t) channel : 0u;
	return impl->tables[index];
}

bool Ymf278bDecoder::isDrum (int channel) const
{
	if (channel < 0 || channel >= kVoices)
	{
		return false;
	}

	// No repeating period means no pitch to name: a one-shot or a noise tail. The C4 trigger is
	// the same convention the other sample decoders use; it is also what makes the row draw a
	// note instead of leaving the cell empty while the waveform is right beside it.
	const Impl::Sample sample = impl->sampleFor (impl->voices[(std::size_t) channel]);
	return sample.cycle <= 0.0;
}

ChannelKind Ymf278bDecoder::channelKind (int channel) const
{
	(void) channel;
	return ChannelKind::ymf278bPcm;
}

} // namespace toybox::chips
