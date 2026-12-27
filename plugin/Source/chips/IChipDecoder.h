#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "ChipTypes.h"
#include "VoicePatch.h"

namespace toybox::chips
{

/** What a decoder needs besides its register writes.

	The assembler used to hold this knowledge one hand-written line per chip: the block type that
	carries its samples, how large the image may be, whether it is a ROM or a RAM upload, and which
	clock to assume when the song names none. Those are facts about the chip, so the chip states
	them and the assembler only serves them - the same rule that moved DEVID_* out of the chip layer.

	Declared as `static constexpr` per decoder (`C140Decoder::kRequirements`), because nothing about
	it changes per song. */
struct ChipRequirements
{
	uint32_t fallbackClock = 0;	// used when the device reports no clock of its own
	bool hasMemory = false;				// the decoder needs a ROM or RAM image
	uint8_t memoryType = 0;		// the stream's block type that carries it
	std::size_t memoryBytes = 0;		// the chip's addressable limit
	bool memoryIsRam = false;			// RAM uploads concatenate; ROM blocks place at an offset
	bool clipToContent = false;			// mask by what was sent rather than by the declared size

	/** **A second and third image, for a chip whose voices do not share one.**

		The OPN family is why: its ADPCM-A voices page through the `0x82` block, while Delta-T reads a
		block of its own - `0x83` on the OPNB and `0x81` on the OPNA, because the two boards number
		their sample ROMs differently. A chip names both types and the replayer hands over whichever the
		song actually carries; a decoder that needs neither leaves them zero.
	*/
	uint8_t secondaryMemoryType = 0;
	std::size_t secondaryMemoryBytes = 0;
	uint8_t alternateMemoryType = 0;
	std::size_t alternateMemoryBytes = 0;
};

/** The image the assembler built for a decoder, plus the board variant it was found in.

	`bytes` is borrowed: it lives for the duration of one flush and the decoder copies what it needs.
	`banking` only means anything to the C140, whose ROM offset folds a voice's bank into it. */
struct ChipMemory
{
	const std::vector<uint8_t>* bytes = nullptr;
	uint8_t banking = 0;

	/** The VGM block type this image was built from, so a decoder that asked for several can tell
		them apart. Zero means "the one it asked for" - every single-image caller leaves it there. */
	uint8_t type = 0;
};

/** A chip's register-level model.

	A decoder only answers "what does this channel sound like right now"; it never decides what
	a MIDI note is. That split is what lets the note extractor stay chip-agnostic and lets a new
	chip be added without touching the encoder.

	Call order per device: reset(), then writes in stream order interleaved with advance(). The
	decoder must be usable with a clock it does not recognise: fall back to a sensible default
	rather than failing, because a missing clock in the header is common.

	**Timestamps are in `ChipConfig::timeBaseHz`, never audio samples.** A decoder may not treat a
	tick as 1/44100 s or hard-code a gate length in ticks; durations written as seconds convert
	through the configured time base (as OPN/OPL do), because a loader may declare 100 Hz ticks
	(S98) or a CPU-rate clock (SPC/GSF). Only a decoder's own sample boundary can be converted
	against the device clock. */
class IChipDecoder
{
public:
	virtual ~IChipDecoder() = default;

	/** @param config the chip's clock and the unit its write timestamps are expressed in. A missing
		clock (0) is common and must fall back to a default rather than fail. */
	virtual void reset (const ChipConfig& config) = 0;

	/** One register write, positioned at an absolute sample time. Decoders may apply it
		immediately or queue it for the next advance(), depending on the chip. */
	virtual void write (const RegisterWrite& write) = 0;

	/** Move the internal timers/sequencers forward to this absolute sample time. */
	virtual void advance (uint32_t sampleTime) = 0;

	virtual int channelCount() const = 0;

	/** The channel's current state; index out of range returns a default (present = false). */
	virtual ChannelState channelState (int channel) const = 0;

	/** The note table for one channel - per channel, because a chip's noise channel and its
		tone channels do not share a pitch mapping. */
	virtual const NoteTable& noteTable (int channel) const = 0;

	virtual ChannelKind channelKind (int channel) const = 0;

	/** **The registers that make this channel's voice.**

		Asked for by the panels that draw a whole note rather than a single cycle, and by anything
		that wants to replay the voice later - the same value either way, so a picture and a sound
		cannot disagree about what the patch is.

		Default false: a decoder that cannot serialise its voice says so instead of inventing one.
		A sampled or wavetable chip has nothing to add here - its voice *is* the `wave` the
		channel state already carries.
	*/
	virtual bool capturePatch (int channel, VoicePatch& out) const
	{
		(void) channel;
		(void) out;
		return false;
	}

	/** True when the channel should be treated as a drum track (GM drum key mapping). */
	virtual bool isDrum (int channel) const { return false; }

	/** **True when this decoder stands in for a voice set linked behind another device.**

		libvgm reports a linked voice set - the three SSG squares of a YM2203, YM2608 or YM2610 -
		under the parent's device id *and* its type, so the caller cannot tell the two instances
		apart from the device alone. What it can tell is which decoder it is holding, and this is
		where that decoder answers.

		**Asked here rather than inferred by the caller.** The player used to decide with a
		`typeid` comparison against `Ay8910Decoder`, which put a class name into playback code and
		would have failed silently if a subclass were ever added. A YM2203's FM is also three
		channels, so a channel count alone cannot answer it either - that was the trap the first
		version of this fell into.

		False by default: a decoder that does not say so is the chip it is reported under.
	*/
	virtual bool isLinkedVoiceSet (void) const { return false; }

	/** Hand over the image `kRequirements` asked for. Called once, before the first write.
		The default ignores it, which is right for every chip that names a pitch from registers. */
	virtual void attachMemory (const ChipMemory&) {}

	/** The second or third image, for a decoder that asked for one. Called once per block the song
		carries, before the first write; `ChipMemory::type` says which one it is. Default ignores it. */
	virtual void attachSecondaryMemory (const ChipMemory&) {}
};

} // namespace toybox::chips
