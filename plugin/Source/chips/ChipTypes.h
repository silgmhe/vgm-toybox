#pragma once

#include <cassert>
#include <cstdint>
#include <memory>
#include <vector>

#include "VoicePatch.h"

namespace toybox::chips
{

/** What kind of channel produced a note - timbre, not identity.

	This answers "what is this channel" (a square, an FM voice, a drum), never "which chip is it";
	`midi::ChipKind` answers the latter. The two were one enum until R1 introduced ChipKind, which is
	why `fm` and `aySquare` could sit side by side: one names a synthesis method shared by four
	chips, the other a chip's channel. Splitting them was the review's M-2; renaming was the cheap
	half of it, and the expensive half (a separate ChipFamily enum) has no consumer - nothing above
	the decoders branches on which chip a note came from.

	Deliberately free of libvgm's DEVID_* values: the factory in backends/libvgm is the only place
	that knows the mapping. */
enum class ChannelKind
{
	nesPulse,
	nesTriangle,
	nesNoise,
	nesDmc,
	gbPulse,
	gbWave,
	gbNoise,
	vrc6Pulse,
	vrc6Saw,
	vrc7Fm,
	fdsWave,
	mmc5Pulse,
	n163Wave,
	aySquare,
	ayNoise,
	ayEnvelope,
	sn76489Square,
	sn76489Noise,
	c6280Wave,		// HuC6280: a 32-step wavetable channel, pitch from a 12-bit divider
	c6280Noise,		// HuC6280: channels 4 and 5 switched to their LFSR generator
	sccWave,		// K051649/SCC: the same idea at 16 clocks per sample
	x1Wave,			// X1-010: a 128-byte wavetable stepped at clock * pitch / 2^26
	c140Pcm,		// C140: a 16-bit playback rate over recorded samples, root rate in Pitch.h
	c352Pcm,		// C352: the same idea with a 16-bit rate and an explicit key-on/key-off register
	k053260Pcm,		// K053260: a 12-bit pitch over a sample whose length is a register
	k054539Pcm,		// K054539: 8 voices, an attenuating volume and a sample that ends on a marker
	qsoundPcm,		// QSound: 16 voices whose loop is a length and whose silence is rate 0
	ga20Pcm,		// GA20: 4 voices, a rate divider and a sample that ends on a 0x00 byte
	wavetableWave,	// ES5503: 32 oscillators walking tables at freq * (clock/8/(n+2)) / 2^(9+res-size)
	rf5cPcm,		// RF5C68/164: 8 voices stepping a 64 KB RAM at step * (clock/384) / 2048 bytes a second
	okimAdpcm,		// OKIM6295: 4 voices at one fixed DAC rate, so the note is the sample's own cycle
	segaPcm,		// Sega PCM: 16 voices, a step in 1/256 bytes and an end address in 256-byte units
	opnAdpcmB,		// YM2610/YM2608 ADPCM-B: a sampled voice with a real pitch register
	ymf278bPcm,		// OPL4 wavetable: 24 sampled voices, a step and a ROM header, no rate register
	ymf271Pcm,		// OPX sync 3: a slot playing bytes from the song's 0x85 ROM, rate from FNS/block/fs
	saaSquare,
	pokeySquare,	// distortion and clock mode change the timbre, not the note
	wsWave,			// WonderSwan: a 32-step waveform stepped at clock / (32 * (2048 - frequency))
	wsNoise,		// WonderSwan: the LFSR generator channel 3 can switch to
	fm,
	fmDrum,
	adpcmDrum,
	unknown
};

/** No device: the value `RegisterWrite::deviceId` carries until a loader or the assembler names one.

	A real device can legitimately be number 0 (the first chip of a song), so zero cannot mean
	"unspecified" - that ambiguity would make an unrouted write look like a write to the first chip. */
inline constexpr uint32_t kNoDevice = 0xFFFFFFFFu;

/** One register write, in stream order.

	`sampleTime` is in the unit the song's loader declared (ChipConfig::timeBaseHz): 44100 for a VGM,
	1.79 MHz for a CPU-cycle format. Nothing below the loader reinterprets it - see SongIr. */
struct RegisterWrite
{
	uint32_t deviceId = kNoDevice;	// routing only, never interpreted: an index into SongIr::chips
	uint8_t reg = 0;
	uint16_t value = 0;		// the whole register word; byte-wide chips use the low byte
	uint8_t port = 0;			// second port / second chip of a pair
	uint32_t sampleTime = 0;
	uint32_t streamOrder = 0;	// position in the source file, counted per command. Two events
								// can share a `sampleTime` - nothing waits between a RAM upload
								// and the key-on that plays it - so time alone cannot order them.

	/** **Where this write came from**: a `0x8n` byte of the YM2612's DAC stream, or a `0x52 0x2A`
		poke the driver made itself. Both arrive at register 0x2A with a time, and only the stream is
		a sample - a poke is a stop, a volume step, or a one-off level. The sampler cuts runs by the
		stream's own timing, so it has to be able to tell the two apart (`vgm2fur` ignores the pokes
		outright, and this flag is what lets us do the same without losing them for the panel). */
	bool fromStream = false;

	/** **A byte written into the chip's own RAM rather than into a register.**

		Only the WonderSwan needs this: its waveform tables do not live in a register file at all, but
		in the 16 KB of internal RAM the sound hardware can see, and the driver uploads them through
		the same command stream. On that chip `port` and `reg` carry an address instead of a register
		number, which is indistinguishable from a register write to 0x80-0x9F when the address is low -
		so the space travels as its own flag rather than as a convention.
	*/
	bool isMemory = false;
};

	/** **The one fallback time base** (the historical VGM sample rate).

	A loader declares the unit of its timestamps in `SongIr::tickRate`; this number is only for
	callers that were built before that contract or for a malformed format with no usable rate.
	Keeping it in one place stops the "missing means 44.1 kHz" assumption from being copied into
	the next CPU-rate format - S98's 100 Hz ticks and SPC/GSF's processor clocks are not samples. */
	inline constexpr double kDefaultTimeBaseHz = 44100.0;

	/** What a decoder needs to know to start: the chip's clock, and the unit of the timestamps it will be told.

	This is the cure for the leak the review found in IChipDecoder::reset: the signature used to be
	(clock, sampleRate), with a comment saying the clock came "from the VGM header" - a file format
	inside the chip layer. A decoder needs a clock and a time base; where they came from is the loader's
	business. flags carries the board variants a chip needs (C140's banking). */
	struct ChipConfig
	{
		uint32_t clockHz = 0;			// 0 = unknown: the decoder falls back to its default
		double timeBaseHz = kDefaultTimeBaseHz;	// the unit of RegisterWrite::sampleTime
		uint32_t flags = 0;		// board / variant selection

		/** The rate the emulated device reports for itself, when one is running.

			Zero for every decoder that has no use for it. It exists because a clock plus a divider
			is not always enough: the OKIM6295's divider is a board strap (132 or 165) that the file
			may never mention, and guessing it plays a sample 1.25x off. The device starts with the
			answer already in it, so a decoder that plays samples should prefer this to arithmetic.
		*/
		double deviceRateHz = 0.0;
	};

	/** Where a note's pitch came from - the honesty label the pitch model is built around.

	`registerExact` is a chip whose registers (plus documented hardware constants: a clock divider,
	a DAC rate, a delta-N scale) fully determine the frequency. `registerWithRoot` is the same plus
	a per-sample root correction - still from a documented constant in the end, but one that needed a
	root to place the octave. `sampleInferred` means the pitch had to be measured out of the sample's
	own bytes, which is the fallback for chips that give a rate but no reference (GA20, ES5503's
	multi-cycle tables) and is the part that can be wrong about the absolute octave. `unpitched` is
	no note at all: the C4 trigger a drum or an ambiguous sample reports. */
enum class PitchSource
{
	registerExact,
	registerWithRoot,
	sampleInferred,
	unpitched
};

/** The normalised description of one channel at one moment. A decoder produces this; the note
	extractor turns a sequence of them into notes. Everything here is chip-agnostic on purpose:
	period stays in chip units and is resolved through the channel's note table. */
struct ChannelState
{
	bool present = false;			// the channel exists on this chip
	bool gate = false;				// key on: the channel is producing sound
	bool released = false;			// key off, but the envelope is still audible

	/** **Whether this row can be heard at all**, as distinct from whether it is keyed.

		True by default, because for every other chip a channel is a voice. On the YMF271 a row is a
		*slot*: a four-operator voice's modulators are keyed and carry pitch, but their output feeds
		another operator and never the mix. Those rows are drawn (MDPlayer draws them too) and must
		not produce a MIDI note - there is no separate voice behind them to notate.
	*/
	bool audible = true;

	/** **This channel's `wave` is one cycle by definition**, not a recording.

		A wavetable chip states a rate because it walks its table at one - the VSU's
		`clock / (2048 - freq)` entries per second - and until this flag existed, reporting that
		rate made the export classify the channel as a *sample* and write it raw: no depth, no
		one-period marker, no repeat. A table is a shape that happens to know how fast it is read,
		so it has to go down the shape path even though the number beside it looks like a sample's.
	*/
	bool tableWave = false;

	/** **One note from key-on to silence**, for a voice that has to be computed rather than read.

		Separate from the one-cycle `wave` a wavetable reports: this is the whole envelope of a
		single note, which is what a panel draws and what a drag-export writes. Null for every
		chip with nothing to compute.
	*/
	std::shared_ptr<const std::vector<float>> noteWaveform;

	/** The registers behind this channel's voice, for a caller that wants to replay it. */
	std::shared_ptr<const VoicePatch> voicePatch;

	uint32_t period = 0;		// chip-native period / F-number (0 = silence)
	int block = 0;					// FM octave
	int volume = 0;					// 0..15, envelope already applied
	int patch = 0;					// duty / waveform / drum id
	int16_t finePitch = 0;		// cents outside the note table

	/** The pitch as the registers state it, in Hz. 0 when the channel has no pitch (a gate that is
		closed, a drum, a rate register of zero). */

	double hz = 0.0;

	/** L1: the transposition the registers ask for, in cents from the rate the chip's samples are
		taken to be recorded at. Always computable for a voiced channel, and the number the MIDI
		output uses unless the user asks for root correction (design doc section 14). */
	int transposeCents = 0;

	/** L2: the per-sample root correction in cents - 0 when the chip's reference rate is a
		documented constant (the default) or when the sample's root could not be measured. */
	int rootCents = 0;

	PitchSource pitchSource = PitchSource::unpitched;

	/** The four numbers that make an FM voice look unlike the next one.

		Here rather than as a virtual on `IChipDecoder` because exactly three decoders fill them (OPN,
		OPM, OPL) and the other twenty-seven would each owe an empty implementation. A display-only
		consumer reads them; nothing in the note path does, which is why they are not part of
		`pitchFieldsOf` or the sanity check.

		The MIDI output does not need them - a MIDI note has no timbre. They exist so a keyboard row
		can draw the patch instead of a generic sine, and they are packed into `shapeParameter` by
		`waveform::packFm` at the boundary. See docs/desgin/libvgm-visualisation.md, section 4. */
	/** Whether the four numbers below describe this channel's patch.

		Not inferable from the numbers: `fmMultiple == 0` is a legal multiplier, so zero cannot mean
		"unread". A decoder that does not fill them leaves this false, and the display draws its
		generic FM shape rather than a patch made of defaults - which would look like a real one. */
	bool fmKnown = false;

	int fmMultiple = 0;		// the modulator's frequency multiple, 0..15
	int fmLevel = 0;		// the modulator's total level, 0..63 (attenuation, 0 is loudest)
	int fmWaveform = 0;		// the carrier's waveform select, 0..3 (OPM/OPL only; OPN has one sine)
	int fmFeedback = 0;		// the carrier's self-feedback, 0..7

	/** One period of the channel's waveform, values in -1..1, or null when the chip generates its
		shape instead of reading one.

		Shared rather than held by value, for the same reason as `playback::ChannelState::wave`: the
		audio thread asks every channel of every chip for its state once per frame, and a sampled
		channel's wave is tens of kilobytes. The decoder keeps one copy and hands out a reference;
		nothing is allocated unless the sample itself changes.
	*/
	std::shared_ptr<const std::vector<float>> wave;

	/** For a channel that plays recorded bytes: how many of them it reads per second. Zero for the
		rest.

		Not `hz`. A sample's read rate says how fast its bytes go by, and its pitch is that rate
		divided by one cycle of whatever those bytes happen to contain - which is why a drum has a
		rate and no note.
	*/
	float sampleRate = 0.0f;

	/** How many times this channel has been keyed, for display only.

		Separate from `keyOns`, which the note extractor uses to cut one note into two: changing what
		that count means changes the MIDI output. This one is read by nobody else, so a decoder can
		report it without moving a single note.

		It exists because a hit is an event and a snapshot is a sample. A drum sounds for five to
		twenty milliseconds and the display can skip a whole block, so a gate reading misses hits
		that a count cannot: the count says "something happened since you asked last".
	*/
	uint32_t hitCount = 0;

	/** Whether the decoder can name this channel's pitch even when its period field reads zero.

		Most chips treat period 0 as "nothing is playing", and the conversion skips the note table
		for them. The 2A03's noise channel is the case that breaks that rule: its period field is an
		index into a sixteen-entry table, and zero is a legal entry - the lowest noise rate. Without
		this flag the row was blank for the slowest setting of a channel that has a pitch at every
		setting.
	*/
	bool hasPitch = false;

	/** Which recorded sample this channel is playing, or zero.

		A number the chip's own registers produce - for the 2A03, its page and length - so a caller
		can tell one sample from another without reading the bytes. It means nothing outside the chip
		that filled it; what it is for is a lookup key, and the table belongs to whoever knows the
		whole song.

		This is what lets a drum row be told apart rather than merely placed. Notes alone cannot do
		it: a drum has no pitch, so two different hits would otherwise have to share one number.
	*/
	uint32_t sampleId = 0;

	/** Monotonic count of key-on events on this channel, for the chips that have one.

		A driver that retriggers a voice at the same pitch - a bass line repeating a note, a drum
		hit on the same key - is starting a *new* note, but the sampled state alone cannot say so:
		the gate never dropped and the pitch never moved. The counter is what lets the extractor cut
		the previous note at the retrigger. Chips that do not fill it leave every note as it was. */
	uint32_t keyOns = 0;
};

/** Which set of pitch fields a decoder filled - derived from the state, never stored, so a
	decoder cannot forget to set it.

	`ChannelState` has two camps and always had: an FM channel describes a note as a period
	(f-number) plus a block, while a sampled or wavetable chip describes it as a frequency in Hz
	plus the two pitch layers. A decoder must fill exactly one camp:

	| camp | fields | who fills it |
	|---|---|---|
	| period | `period`, `block`, `finePitch` | OPN/OPM/OPL FM, SN76489, AY, NES, Game Boy, SAA1099, POKEY, WonderSwan, HuC6280, SCC, X1-010 |
	| frequency | `hz`, `transposeCents`, `rootCents`, `pitchSource` | sample players and ADPCM |

	Filling neither leaves the channel silent in MIDI; filling both is allowed but means the two
	must agree. `isPitchStateSane()` is what the tests and the debug build check, which is the
	first half of the review's M-1 - the type split is deferred until a decoder actually needs it. */
enum class PitchFields { none, period, frequency, both };

inline PitchFields pitchFieldsOf (const ChannelState& state)
{
	const bool period = state.period != 0 || state.block != 0;
	const bool frequency = state.hz > 0.0;

	if (period && frequency)
	{
		return PitchFields::both;
	}

	return period ? PitchFields::period : (frequency ? PitchFields::frequency : PitchFields::none);
}

/** The contract in one place: a voiced, pitched channel must say something about its pitch, and
	`finePitch` stays inside one semitone. Drums and one-shot triggers are exempt - they are
	unpitched by definition and report a C4 trigger. */
inline bool isPitchStateSane (const ChannelState& state)
{
	if (! state.present || ! state.gate)
	{
		return true;		// silence has no pitch to describe
	}

	if (state.pitchSource == PitchSource::unpitched)
	{
		return true;
	}

	if (pitchFieldsOf (state) == PitchFields::none)
	{
		return false;
	}

	return state.finePitch > -100 && state.finePitch <= 100;
}

/** A period-to-note lookup. Built per chip family, clock and tuning, because a period means
	different pitches on a 1.79 MHz CPU divider and on an FM chip. */
class NoteTable
{
public:
	/** Nearest MIDI note for a chip period, or -1 when the period is out of range. Sets
		finePitch to the distance from the table entry in cents. */
	virtual int noteFor (uint32_t period, int block, int* finePitch) const = 0;

	virtual ~NoteTable() = default;
};

/** One note as the encoder wants it. Times are absolute samples at 44100 Hz. */
struct NoteEvent
{
	uint32_t startSample = 0;
	uint32_t endSample = 0;
	uint8_t note = 60;
	uint8_t velocity = 100;
	int logicalChannel = 0;			// track / chip channel index inside the song
	ChannelKind channelKind = ChannelKind::unknown;
	int patch = 0;
	bool isDrum = false;

	/** Both pitch layers travel with the note, so the "transpose by the sample's root" setting can
		be switched at render time instead of re-parsing the song (design doc section 14). `note` is
		already the L1 result; adding `rootCents` moves it by the sample's root. */
	int transposeCents = 0;
	int rootCents = 0;
	PitchSource pitchSource = PitchSource::unpitched;
};

/** A pitch inside a note, in cents from its nearest MIDI note. Vibrato and slides write the
	pitch registers every frame, so a note's pitch is a curve the note itself cannot carry. */
struct PitchEvent
{
	uint32_t sampleTime = 0;
	int logicalChannel = 0;
	int16_t cents = 0;
};


/** **What a channel is, in the seven pictures the panels draw.**

	The 41 `ChannelKind` values name *which* generator a channel is; these name *what kind of thing*
	it makes. Two consumers ask only the second question - the waveform drawer and the mixer's type
	mark - and each used to carry a 41-case `switch` of its own. Adding a chip meant editing both,
	with no compiler complaint if one was missed: this project builds without `/WX`, so an uncovered
	`case` is a warning and both switches had a silent fallback.

	`wavetable` and `pcm` are separate here, unlike `waveform::Kind` which merges them into `stored`.
	For drawing a shape they are both "read out of memory", but a reader looking at a strip wants to
	know whether the thing making that noise is a synth or a recording.
*/
enum class ChannelFamily : uint8_t
{
	none = 0,		// nothing to draw: the kind is unknown
	pulse,
	triangle,
	saw,
	noise,
	fm,
	wavetable,		// one cycle, scanned - the chip steps through a table it owns
	pcm			// recorded (or delta-coded) material, played back
};

/** The family of a channel kind.

	**Exhaustive over `ChannelKind`**, and the fallthrough asserts. A kind added to the enum without
	a line here therefore stops a debug build rather than drawing as a square wave - which is what
	the two switches this replaced did, silently.
*/
constexpr ChannelFamily familyOf (ChannelKind kind)
{
	switch (kind)
	{
	// Square waves. AY's envelope channel is a square wave wearing a hardware volume envelope, so
	// it is a pulse: the envelope decides how loud, not what shape.
	case ChannelKind::nesPulse:
	case ChannelKind::gbPulse:
	case ChannelKind::vrc6Pulse:
	case ChannelKind::mmc5Pulse:
	case ChannelKind::aySquare:
	case ChannelKind::ayEnvelope:
	case ChannelKind::sn76489Square:
	case ChannelKind::saaSquare:
	case ChannelKind::pokeySquare:
		return ChannelFamily::pulse;

	case ChannelKind::nesTriangle:
		return ChannelFamily::triangle;

	case ChannelKind::vrc6Saw:
		return ChannelFamily::saw;

	// An LFSR: audible, but with no period to name.
	case ChannelKind::nesNoise:
	case ChannelKind::gbNoise:
	case ChannelKind::ayNoise:
	case ChannelKind::sn76489Noise:
	case ChannelKind::wsNoise:
	case ChannelKind::c6280Noise:
		return ChannelFamily::noise;

	// Two operators, so the shape is the patch rather than the kind.
	case ChannelKind::vrc7Fm:
	case ChannelKind::fm:
	case ChannelKind::fmDrum:
		return ChannelFamily::fm;

	// One cycle, read out of memory and scanned.
	case ChannelKind::gbWave:
	case ChannelKind::fdsWave:
	case ChannelKind::n163Wave:
	case ChannelKind::c6280Wave:
	case ChannelKind::sccWave:
	case ChannelKind::x1Wave:
	case ChannelKind::wavetableWave:
	case ChannelKind::wsWave:
		return ChannelFamily::wavetable;

	// Recorded material. The DMC belongs here for the mark even though it draws as `delta`: one bit
	// is still a recording, and the staircase is a drawing decision rather than a family.
	case ChannelKind::nesDmc:
	case ChannelKind::rf5cPcm:
	case ChannelKind::c140Pcm:
	case ChannelKind::c352Pcm:
	case ChannelKind::k053260Pcm:
	case ChannelKind::k054539Pcm:
	case ChannelKind::qsoundPcm:
	case ChannelKind::ga20Pcm:
	case ChannelKind::okimAdpcm:
	case ChannelKind::segaPcm:
	case ChannelKind::opnAdpcmB:
	case ChannelKind::ymf278bPcm:
	case ChannelKind::ymf271Pcm:
	case ChannelKind::adpcmDrum:
		return ChannelFamily::pcm;

	case ChannelKind::unknown:
		return ChannelFamily::none;
	}

	// Only reachable for a kind added after this table was written. `assert` rather than `jassert`:
	// this header is pure C++ and does not know about JUCE.
	assert (false && "ChannelKind has a new value; add it to familyOf()");
	return ChannelFamily::none;
}

} // namespace toybox::chips
