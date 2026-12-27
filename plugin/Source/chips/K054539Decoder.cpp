#include "K054539Decoder.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <vector>

#include "Pitch.h"

namespace toybox::chips
{
namespace
{
	// Konami's boards clock the K054539 at 18.432 MHz; the header supplies the real one.
	constexpr uint32_t kDefaultClock = 18432000;

	// k054539.c: the device renders at `clock / 384` (48 kHz at the default clock).
	constexpr double kOutputDivisor = 384.0;

	// One output sample adds the 24-bit pitch to a 16-bit fraction and fetches a unit whenever it
	// carries, so the unit rate is `pitch * clock / (65536 * 384)`. A unit is a byte for 8-bit PCM,
	// a word for 16-bit PCM and a nibble for 4-bit DPCM; the rate below is in those units.
	constexpr double kStepDivisor = 65536.0 * 384.0;

	constexpr uint16_t kKeyOnRegister = 0x214;
	constexpr uint16_t kKeyOffRegister = 0x215;
	constexpr uint16_t kControlRegister = 0x22F;

	/** A channel owns 0x20 bytes of the register space, so the channel index is the offset divided
		by that and the register inside it is the offset masked. The chip's own key registers sit
		outside every channel block, at 0x214/0x215, which is why the switch masks instead of
		trusting the caller to have already done it. */
	constexpr uint16_t kChannelRegisterStride = 0x20;
	constexpr uint16_t kChannelRegisterMask = 0x1F;
	constexpr uint16_t kRegisterSpace = 0x100;	// channels only; the key registers are above it

	/** The three addresses - pitch, loop and start - are 24 bits wide and written a byte at a
		time, so each write replaces one byte and keeps the other two. The masks are complements,
		not three independent fields: what a mask keeps is the whole point of it. */
	constexpr uint32_t kKeepUpperTwoBytes = 0xFFFF00u;	// writing the low byte
	constexpr uint32_t kKeepOuterBytes = 0xFF00FFu;		// writing the middle byte
	constexpr uint32_t kKeepLowerTwoBytes = 0x00FFFFu;	// writing the high byte
	constexpr int kMiddleByteShift = 8;
	constexpr int kHighByteShift = 16;

	/** The sample stream is four-bit values, and the core stores two per byte low half first. */
	constexpr uint8_t kNibbleMask = 0x0F;
	constexpr int kNibbleShift = 4;
	constexpr uint8_t kControlPcmEnable = 0x01;

	// The formats the type register selects (`base2[0] & 0xc` in the core).
	constexpr uint8_t kTypeEightBit = 0x00;
	constexpr uint8_t kTypeSixteenBit = 0x04;
	constexpr uint8_t kTypeFourBit = 0x08;

	// The unit that ends a sample, one per format.
	constexpr uint8_t kEndMarkerEightBit = 0x80;
	constexpr uint16_t kEndMarkerSixteenBit = 0x8000;
	constexpr uint8_t kEndMarkerFourBit = 0x88;

	// 4-bit DPCM deltas (`dpcm` in k054539.c). Unlike the K053260's table the eighth entry is a
	// second zero rather than -128: this chip's nibbles are seven steps either way from silence.
	constexpr int kDpcmTable[16] = { 0, 1, 2, 4, 8, 16, 32, 64, 0, -64, -32, -16, -8, -4, -2, -1 };

	// Above this the "pitch" is a measurement artifact: a drum's bytes often correlate at a handful
	// of samples, and no music on these boards is written up there (C8).
	constexpr int kHighestMelodicNote = 108;

	// How far a marker scan may run before the sample is treated as unterminated, and how much of a
	// sample the measurement looks at: 8192 units is eight cycles of a 500 Hz note at 48 kHz.
	constexpr std::size_t kMaxMarkerScan = 1 << 18;
	constexpr std::size_t kMeasurementUnits = 8192;

	// 80 ms in time, converted through the configured time base like the OPN/OPL gates: the
	// trigger window the OPN's ADPCM-A, the YMZ280B and the YMF271 use for a sample with no pitch.
	constexpr double kDrumGateSeconds = 0.080;

	/** One note table per voice: the pitch register is a rate, and the sample each voice plays has
		its own cycle length. `melodic` says whether the length turned into a pitch somebody wrote;
		when it did not, the voice is a drum and the note is the C4 trigger. */
	class K054539NoteTable final : public NoteTable
	{
	public:
		K054539NoteTable (double clock, const double* sampleCycle, const bool* melodic,
						  const std::vector<uint8_t>* rom)
			: unitsPerSecondPerStep (clock / kStepDivisor)
			, rootRate (clock / kOutputDivisor)
			, cycleLength (sampleCycle)
			, melodic (melodic)
			, rom (rom) {}

		int noteFor (uint32_t period, int, int* finePitch) const override
		{
			const double rate = (double) period * unitsPerSecondPerStep;

const bool measured = (rom == nullptr || rom->empty())
						|| (melodic != nullptr && *melodic && cycleLength != nullptr && *cycleLength > 0.0);
			return noteFromPlaybackRate (rate, rootRate, measured, 60, finePitch);
		}

	private:
		double unitsPerSecondPerStep;
		double rootRate;
		const double* cycleLength;
		const bool* melodic;
		const std::vector<uint8_t>* rom;
	};

	/** What a measurement belongs to: the registers that name one sample's bytes. */
	struct SampleKey
	{
		uint32_t start;
		uint8_t type;
		bool loop;
		uint32_t loopAddress;

		bool operator< (const SampleKey& other) const
		{
			return std::tie (start, type, loop, loopAddress)
				   < std::tie (other.start, other.type, other.loop, other.loopAddress);
		}
	};

	uint32_t pow2Mask (std::size_t size)
	{
		if (size == 0)
		{
			return 0;
		}

		uint32_t mask = (uint32_t) (size - 1);
		mask |= mask >> 1;
		mask |= mask >> 2;
		mask |= mask >> 4;
		mask |= mask >> 8;
		mask |= mask >> 16;
		return mask;
	}
}

struct K054539Decoder::Impl
{
	struct Voice
	{
		uint32_t pitch = 0;		// 24 bits
		uint8_t volume = 0;		// attenuation: 0 is loudest, 0x40 is -36 dB
		uint8_t reverb = 0;
		uint8_t pan = 0;			// 1..0x0F right, 0x10 centre, 0x11..0x1F left
		uint32_t loopAddress = 0;
		uint32_t start = 0;		// also the live position; latched at key-on
		uint8_t type = kTypeEightBit;
		bool loop = false;
		bool reverse = false;

		// latched where the core latches its pointer and fraction
		bool keyed = false;
		uint32_t keyOns = 0;		// monotonic: a retrigger at the same pitch is a new note
		uint32_t latchStart = 0;
		uint32_t gateEnd = 0;
		double cycleLength = 0.0;		// one cycle in units; 0 = no period (a drum)
		bool melodic = false;
	};

	Voice voices[numChannels];
	uint32_t now = 0;
	double clock = (double) kDefaultClock;
	double streamRate = kDefaultTimeBaseHz;
	std::vector<uint8_t> rom;
	uint32_t romMask = 0;
	uint8_t mode = 0;				// 0x22F: bit 0 gates all sound, as in the core
	std::map<SampleKey, double> cycleCache;
	std::map<std::pair<uint32_t, uint8_t>, std::size_t> lengthCache;

	/** Decoded levels per sample, keyed by where it starts and its format - not by voice, and not by
		the loop registers, because looping repeats bytes a row already shows. */
	std::map<std::pair<uint32_t, uint8_t>, std::shared_ptr<const std::vector<float>>> waveCache;
	std::vector<std::unique_ptr<K054539NoteTable>> tables;

	uint32_t ticksForSeconds (double seconds) const
	{
		return (uint32_t) std::max (1.0, (double) std::lround (seconds * streamRate));
	}

	uint8_t romByte (uint32_t address) const
	{
		const uint32_t index = address & romMask;
		return (index < rom.size()) ? rom[index] : 0;
	}

	/** The bytes one step covers: two for 16-bit PCM, half a byte for 4-bit DPCM, otherwise one. */
	bool isSixteenBit (uint8_t type) const { return type == kTypeSixteenBit; }
	bool isFourBit (uint8_t type) const { return type == kTypeFourBit; }

	/** The unit a voice fetches at `index` steps past `start`, in the format's own units. 4-bit
		DPCM returns the raw nibble: it is a delta and has to be summed by the caller. */
	double fetchUnit (uint32_t start, uint8_t type, std::size_t index) const
	{
		if (isSixteenBit (type))
		{
			const uint32_t address = start + (uint32_t) (index * 2);
			const int low = romByte (address);
			const int high = romByte (address + 1);
			return (double) (int16_t) (low | (high << 8));
		}

		if (isFourBit (type))
		{
			// the core doubles the position for 4-bit samples, so the low nibble of a byte comes
			// first and the address advances once per two steps
			const uint8_t byte = romByte (start + (uint32_t) (index / 2));
			return (double) ((index % 2 == 0) ? (byte & kNibbleMask) : (byte >> kNibbleShift));
		}

		return (double) (int8_t) romByte (start + (uint32_t) index);
	}

	bool isEndMarker (uint32_t start, uint8_t type, std::size_t index) const
	{
		if (isSixteenBit (type))
		{
			return fetchUnit (start, type, index) == (double) kEndMarkerSixteenBit;
		}

		if (isFourBit (type))
		{
			return romByte (start + (uint32_t) (index / 2)) == kEndMarkerFourBit;
		}

		return romByte (start + (uint32_t) index) == kEndMarkerEightBit;
	}

	/** How many units a sample holds before its end marker.

		The core keys the voice off when the unit it fetched is the marker, so the distance to the
		marker *is* the note's length - exact, and the reason this chip needs no gate guess. A
		sample with no marker in reach is treated as unterminated (the song is malformed, or the
		marker is past the ROM); the caller then uses a two-second gate instead of a number that
		the scan invented. */
	std::size_t sampleUnits (uint32_t start, uint8_t type)
	{
		const auto key = std::make_pair (start, type);
		const auto cached = lengthCache.find (key);
		if (cached != lengthCache.end())
		{
			return cached->second;
		}

		std::size_t units = kMaxMarkerScan;
		for (std::size_t i = 0; i < kMaxMarkerScan; ++i)
		{
			if (isEndMarker (start, type, i))
			{
				units = i;
				break;
			}
		}

		lengthCache[key] = units;
		return units;
	}

	/** A byte address in the sample turned into a step index (the loop register is a byte
		address; the position is in the format's units). */
	std::size_t stepsForAddress (uint32_t address, uint32_t start, uint8_t type) const
	{
		const uint32_t delta = (address > start) ? (address - start) : 0;
		if (isSixteenBit (type))
		{
			return (std::size_t) (delta / 2);
		}

		if (isFourBit (type))
		{
			return (std::size_t) delta * 2;
		}

		return (std::size_t) delta;
	}

	double unitsPerSecond (const Voice& voice) const
	{
		return (double) voice.pitch * clock / kStepDivisor;
	}

	/** How long a non-looping voice lasts, in stream samples. A loop jumps to its loop address
		instead of stopping, so only a key-off ends it. */
	uint32_t durationOf (const Voice& voice)
	{
		if (voice.loop || voice.pitch == 0)
		{
			return 0;
		}

		std::size_t units = sampleUnits (voice.latchStart, voice.type);
		if (units >= kMaxMarkerScan)
		{
			units = (std::size_t) std::llround (2.0 * unitsPerSecond (voice));
		}

		const double samples = (double) units / unitsPerSecond (voice) * streamRate;
		return (uint32_t) std::llround (std::min (samples, 1.0e9));
	}

	/** The cycle length of the sample a voice is about to play, measured once per sample.

		The region runs from the start to the end marker, or to the measurement window if that is
		shorter; the loop part is what a sustained note repeats, and it is the part worth measuring.
		4-bit DPCM is summed before it is measured - the nibbles are deltas, and only the summed
		waveform has the period the sample was recorded with. */
	double cycleFor (const Voice& voice)
	{
		if (rom.empty() || voice.pitch == 0)
		{
			return 0.0;
		}

		const SampleKey key { voice.latchStart, voice.type, voice.loop, voice.loopAddress };
		const auto cached = cycleCache.find (key);
		if (cached != cycleCache.end())
		{
			return cached->second;
		}

		const std::size_t total = sampleUnits (voice.latchStart, voice.type);
		const std::size_t window = std::min (total, kMeasurementUnits);
		std::vector<double> waveform (window);

		if (isFourBit (voice.type))
		{
			double accumulator = 0.0;
			for (std::size_t i = 0; i < window; ++i)
			{
				accumulator += (double) kDpcmTable[(int) fetchUnit (voice.latchStart, voice.type, i)];
				accumulator = std::clamp (accumulator, -32768.0, 32767.0);
				waveform[i] = accumulator;
			}
		}
		else
		{
			for (std::size_t i = 0; i < window; ++i)
			{
				waveform[i] = fetchUnit (voice.latchStart, voice.type, i);
			}
		}

		std::size_t loopOffset = 0;
		std::size_t loopLength = 0;
		if (voice.loop && voice.loopAddress > voice.latchStart)
		{
			const std::size_t offset = stepsForAddress (voice.loopAddress, voice.latchStart, voice.type);
			if (offset > 0 && offset < window)
			{
				loopOffset = offset;
				loopLength = window - offset;
			}
		}

		const double cycle = estimateCycleLength (waveform, loopOffset, loopLength);
		cycleCache[key] = cycle;
		return cycle;
	}

	/** The key-on edge of one channel: the core copies the position register and starts stepping
		from there, so the length and the pitch both come from the registers as they are now. */
	void keyOn (int channel, uint32_t sampleTime)
	{
		Voice& voice = voices[channel];
		voice.keyed = true;
		voice.latchStart = voice.start;
		voice.cycleLength = cycleFor (voice);

		voice.melodic = false;
		if (! rom.empty() && voice.cycleLength > 0.0)
		{
			int fine = 0;
			voice.melodic =
				quantiseFrequency (unitsPerSecond (voice) / voice.cycleLength, &fine)
				<= kHighestMelodicNote;
		}

		// A drum is a trigger, not a note: its sample can be long (the K054539 drum samples in
		// test_file/K054539 run to the end of their ROM block), and two hits of the same drum would
		// then overlap into one long note. The 80 ms window is the convention the OPN's ADPCM-A,
		// the YMZ280B and the YMF271 already use.
		voice.gateEnd = sampleTime
						+ (voice.melodic || rom.empty() ? durationOf (voice)
														: ticksForSeconds (kDrumGateSeconds));
	}

	/** The volume register is an attenuation: 0 is full scale and 0x40 is -36 dB, so the level is
		ten to the minus a fraction of that. Mapped onto the extractor's 0..15. */
	int volumeOf (const Voice& voice) const
	{
		const double decibels = (double) voice.volume * 36.0 / 64.0;
		const double amplitude = std::pow (10.0, -decibels / 20.0);
		return std::clamp ((int) std::lround (amplitude * 15.0), 0, 15);
	}

	bool isSounding (int channel) const
	{
		const Voice& voice = voices[channel];

		if (! voice.keyed || (mode & kControlPcmEnable) == 0)
		{
			return false;
		}

		if (voice.pitch == 0 || volumeOf (voice) == 0)
		{
			return false;
		}

		return voice.loop || now < voice.gateEnd;
	}
};

K054539Decoder::K054539Decoder() : impl (std::make_unique<Impl>())
{
	reset (ChipConfig { kDefaultClock, 44100.0 });
}

K054539Decoder::~K054539Decoder() = default;

void K054539Decoder::reset (const ChipConfig& config)
{
	[[maybe_unused]] const uint32_t clock = config.clockHz;
	[[maybe_unused]] const double sampleRate = config.timeBaseHz;
	// the ROM belongs to the song, not to the clock
	std::vector<uint8_t> rom = impl != nullptr ? std::move (impl->rom) : std::vector<uint8_t>();
	const uint32_t romMask = impl != nullptr ? impl->romMask : 0u;

	impl = std::make_unique<Impl>();
	impl->clock = (clock > 100000) ? (double) clock : (double) kDefaultClock;
	impl->streamRate = (sampleRate > 0.0) ? sampleRate : kDefaultTimeBaseHz;
	impl->rom = std::move (rom);
	impl->romMask = romMask;
	impl->tables.reserve ((std::size_t) numChannels);
	for (auto& voice : impl->voices)
	{
		impl->tables.push_back (std::make_unique<K054539NoteTable> (impl->clock, &voice.cycleLength,
																   &voice.melodic, &impl->rom));
	}
}

void K054539Decoder::setRom (std::vector<uint8_t> rom)
{
	impl->romMask = pow2Mask (rom.size());
	impl->rom = std::move (rom);
	impl->cycleCache.clear();
	impl->lengthCache.clear();
}

void K054539Decoder::write (const RegisterWrite& w)
{
	// the chip is addressed with sixteen bits (0xD3 carries both), so the high byte travels in the
	// write's port like the C140's
	const uint16_t offset = (uint16_t) (((uint16_t) w.port << 8) | w.reg);
	const uint8_t value = w.value;

	if (offset < kRegisterSpace)
	{
		const int channel = (int) (offset / kChannelRegisterStride);
		Impl::Voice& voice = impl->voices[channel];

		// A voice owns 0x20 bytes; the offsets inside them carry the fields, three bytes at a time
		// where the field is wide:
		//
		//   0x00..0x02  pitch, low, middle, high - the playback rate and the chip's only pitch
		//   0x03  volume            0x04  reverb send      0x05  pan
		//   0x08..0x0A  loop address, low, middle, high
		//   0x0C..0x0E  start address, same three-byte pattern
		//   0x22        key-on and loop flags (outside the 0x1F block this switch masks)
		switch (offset & kChannelRegisterMask)
		{
		case 0x00:		// pitch, low byte
			voice.pitch = (voice.pitch & kKeepUpperTwoBytes) | value;
			break;
		case 0x01:		// pitch, middle byte
			voice.pitch = (voice.pitch & kKeepOuterBytes) | ((uint32_t) value << kMiddleByteShift);
			break;
		case 0x02:		// pitch, high byte
			voice.pitch = (voice.pitch & kKeepLowerTwoBytes) | ((uint32_t) value << kHighByteShift);
			break;
		case 0x03:
			voice.volume = value;
			break;
		case 0x04:
			voice.reverb = value;
			break;
		case 0x05:
			voice.pan = value;
			break;
		case 0x08:		// loop address, low byte
			voice.loopAddress = (voice.loopAddress & kKeepUpperTwoBytes) | value;
			break;
		case 0x09:
			voice.loopAddress = (voice.loopAddress & kKeepOuterBytes) | ((uint32_t) value << kMiddleByteShift);
			break;
		case 0x0A:
			voice.loopAddress = (voice.loopAddress & kKeepLowerTwoBytes) | ((uint32_t) value << kHighByteShift);
			break;
		case 0x0C:		// start, low byte - and the chip's live position
			voice.start = (voice.start & kKeepUpperTwoBytes) | value;
			break;
		case 0x0D:
			voice.start = (voice.start & kKeepOuterBytes) | ((uint32_t) value << kMiddleByteShift);
			break;
		case 0x0E:
			voice.start = (voice.start & kKeepLowerTwoBytes) | ((uint32_t) value << kHighByteShift);
			break;
		default:
			break;
		}
		return;
	}

	if (offset >= 0x200 && offset < 0x210)
	{
		const int channel = (int) ((offset - 0x200) / 2);
		Impl::Voice& voice = impl->voices[channel];

		if ((offset & 1) == 0)
		{
			// type byte: bits 2-3 are the format, bit 5 reverses the sample
			voice.type = (uint8_t) (value & 0x0C);
			voice.reverse = (value & 0x20) != 0;
		}
		else
		{
			voice.loop = (value & 0x01) != 0;
		}
		return;
	}

	switch (offset)
	{
	case kKeyOnRegister:
		for (int channel = 0; channel < channelCount_; ++channel)
		{
			if ((value & (1 << channel)) != 0)
			{
				impl->keyOn (channel, w.sampleTime);
			}
		}
		break;
	case kKeyOffRegister:
		for (int channel = 0; channel < channelCount_; ++channel)
		{
			if ((value & (1 << channel)) != 0)
			{
				impl->voices[channel].keyed = false;
				impl->voices[channel].gateEnd = 0;
			}
		}
		break;
	case kControlRegister:
		impl->mode = value;
		break;
	default:
		break;		// the timer, the ROM port and the reverb registers carry no note
	}
}

void K054539Decoder::advance (uint32_t sampleTime)
{
	impl->now = sampleTime;

	for (auto& voice : impl->voices)
	{
		// the core keys a non-looping voice off when its marker arrives
		if (voice.keyed && ! voice.loop && sampleTime >= voice.gateEnd)
		{
			voice.keyed = false;
		}
	}
}

ChannelState K054539Decoder::channelState (int channel) const
{
	ChannelState state;

	if (channel < 0 || channel >= channelCount_)
	{
		return state;
	}

	const Impl::Voice& voice = impl->voices[channel];
	state.present = true;
	state.gate = impl->isSounding (channel);
	state.keyOns = voice.keyOns;
	state.period = voice.pitch;
	state.volume = impl->volumeOf (voice);

	const SampledPitch pitch = describeSamplePitch (impl->unitsPerSecond (voice),
													impl->clock / kOutputDivisor, voice.cycleLength,
													voice.melodic);
	state.hz = pitch.hz;
	state.transposeCents = pitch.transposeCents;
	state.rootCents = pitch.rootCents;
	state.pitchSource = pitch.source;

	// The same units-per-second that the pitch above divides by the cycle; a dragged-out file
	// declares it directly, because a file has no cycle to divide by. "Units" rather than bytes:
	// a unit is a byte, a sixteen-bit word or a nibble depending on the voice's format.
	state.sampleRate = (float) impl->unitsPerSecond (voice);

	// The bytes this voice is playing, so the row can draw the sample rather than a placeholder.
	//
	// `latchStart` and not `start`: the core writes the live position back into the start registers
	// every output sample, so the register holds where the voice has got to, not where it began. The
	// value is latched on key-on, which is the same moment the core latches its own pointer.
	//
	// The length is not a register either - a sample ends on a marker (`0x80`, `0x8000` or `0x88`),
	// and `sampleUnits` is what scans for it. That scan already exists because a non-looping note's
	// duration needs it.
	if (! impl->rom.empty () && voice.pitch != 0)
	{
		const auto key = std::make_pair (voice.latchStart, voice.type);
		const auto found = impl->waveCache.find (key);

		if (found != impl->waveCache.end ())
		{
			state.wave = found->second;
		}
		else
		{
			const std::size_t units = impl->sampleUnits (voice.latchStart, voice.type);

			if (units > 1)
			{
				auto wave = std::make_shared<std::vector<float>> ();
				wave->resize (units);

				if (impl->isFourBit (voice.type))
				{
					// Nibbles are deltas and only the running sum is a waveform; `kDpcmTable` is in
					// this file because the pitch measurement needed the same sum.
					//
					// The sum is then normalised to its own peak, not to the sixteen-bit full scale.
					// Its steps are small - the largest is 64 - so a few hundred units of travel is
					// an ordinary sample, and dividing that by 32768 leaves every four-bit voice flat
					// against the centre line: drawn, but nothing scaled to be seen. This is why the
					// K053260's KADPCM already normalises the same way.
					double accumulator = 0.0;
					float peak = 1.0f;

					for (std::size_t i = 0; i < units; ++i)
					{
						accumulator += (double) kDpcmTable[(int) impl->fetchUnit (voice.latchStart, voice.type, i)];
						accumulator = std::clamp (accumulator, -32768.0, 32767.0);
						(*wave)[i] = (float) accumulator;
						peak = (std::max) (peak, std::abs ((*wave)[i]));
					}

					for (float& level : *wave)
					{
						level /= peak;
					}
				}
				else
				{
					// Eight-bit is -128..127, sixteen-bit is -32768..32767: two full scales, and one
					// divisor for both would flatten the first into a line.
					const float scale = impl->isSixteenBit (voice.type) ? 32768.0f : 128.0f;

					for (std::size_t i = 0; i < units; ++i)
					{
						(*wave)[i] = (float) (impl->fetchUnit (voice.latchStart, voice.type, i) / (double) scale);
					}
				}

				// A reversed voice plays its bytes backwards, so the picture of what it plays is the
				// sample backwards. The cycle measurement ignores this - reversing does not change a
				// period.
				if (voice.reverse)
				{
					std::reverse (wave->begin (), wave->end ());
				}

				state.wave = std::move (wave);
				impl->waveCache.emplace (key, state.wave);
			}
		}
	}

	return state;
}

const NoteTable& K054539Decoder::noteTable (int channel) const
{
	const std::size_t index = (channel >= 0 && channel < channelCount_) ? (std::size_t) channel : 0;
	return *impl->tables[index];
}

ChannelKind K054539Decoder::channelKind (int channel) const
{
	return isDrum (channel) ? ChannelKind::adpcmDrum : ChannelKind::k054539Pcm;
}

bool K054539Decoder::isDrum (int channel) const
{
	if (channel < 0 || channel >= channelCount_ || impl->rom.empty())
	{
		return false;
	}

	return ! impl->voices[channel].melodic;
}

} // namespace toybox::chips
