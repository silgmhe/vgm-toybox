#pragma once

#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "chips/ChipTypes.h"
#include "chips/VoicePatch.h"

namespace toybox::playback
{

/**
	A snapshot of what the chips are doing, for display.

	This is deliberately a copy and not a view: the audio thread cannot be asked to lend out its
	state, and a display that reads live register arrays from another thread is a data race with a
	pretty face. Each render block ends by capturing this, and the UI reads the copy.

	It is also deliberately per-format rather than per-chip: a backend fills in whatever it can
	describe, and a panel renders whatever arrived. A backend that has nothing to say leaves the
	snapshot empty and the panel stays blank - which is the honest outcome, not a fabricated one.
*/
struct ChannelState
{
	std::string name;					// "Pulse 1", "Wave 3", ...
	std::string chipName;				// "2A03", "N163", ...

	bool active = false;				// key on / currently producing a tone

	/** **Keyed and reaching the mix are two questions.** False for an operator that only modulates
		another one - see `chips::ChannelState::audible`. The row is still drawn; it is not a voice. */
	bool audible = true;
	int note = -1;						// semitones above C-1, -1 when silent

	/** The song is still being scanned, so this row's note is not known yet.

		Only the DPCM row can be in this state: its note is a sample slot, and a slot has to be
		numbered against the whole song before it means anything. The row can still be drawn -
		the shape comes from the address and rate, not from the slot - so this is a note-cell
		label rather than a blank row.
	*/
	bool analysing = false;
	float frequency = 0.0f;				// Hz, 0 when unknown

	/** For a channel that plays from a sample bank: the rate its bytes are read at, which is also
		the rate a file of them has to declare. Zero when this channel's shape is not a sample.

		Separate from `frequency` rather than sharing it: that field is a pitch and is cleared for
		the channels whose note is a numbering rather than a frequency, the DPCM among them, so a
		sample's rate has nowhere to live there.
	*/
	float sampleRate = 0.0f;

	/** **`wave` is one cycle of a table, not a recording.** A wavetable channel also declares a rate
		(it walks its table at one), so `sampleRate > 0` alone cannot say which kind of thing this is
		- and the export has to: a sample is written raw at its rate, a table is snapped to the
		chip's depth and marked as one period. Without this flag a VSU table was exported as a
		sample, which is why the depth setting appeared to do nothing.
	*/
	bool tableWave = false;
	/** **The chip's own name for this channel**, for the type mark a panel draws beside its name.

		`waveKind` and `tableWave` between them describe how to *draw* the shape, which is not the
		same question as what the channel is: `stored` covers a C140 drum and an SCC table alike, and
		`tableWave` separates them only for a channel that declares a `sampleRate` at all - it exists
		to veto the sampled path in WaveExport, not to name a type. This value comes straight from
		`decoder->channelKind()`, so it cannot drift.
	*/
	chips::ChannelKind channelKind = chips::ChannelKind::unknown;

	float volume = 0.0f;				// 0..1, normalised against the chip's own maximum

	/** One period of the channel's waveform, values in -1..1. Null for chips that generate their
		shape rather than read it from memory - the display synthesises those from `waveKind`.

		Shared rather than held by value: a sampled channel's wave can be tens of kilobytes, and a
		snapshot is taken sixty times a second for every channel of every chip. Copying it into
		each snapshot would allocate and copy that much per frame. The decoder owns one copy for
		the lifetime of the state it describes, and the snapshot carries a reference to it.

		The pointer is to `const` on purpose: a consumer that could write through it would be able
		to change what a decoder believes about its own sample.
	*/
	std::shared_ptr<const std::vector<float>> wave;

	/** **One note from key-on to silence**, for a voice that has to be computed rather than read.

		Separate from `wave` on purpose. `wave` is one cycle of a table, or - with `sampleRate` - a
		recording; this is neither. It is what a panel draws to show the envelope of a single note,
		and what the exporter writes when someone drags an FM channel out.

		`nullptr` for every chip with nothing to compute, which is most of them.
	*/
	std::shared_ptr<const std::vector<float>> noteWaveform;

	/** **The rate `noteWaveform` was computed at.** It has to travel with the samples: a file that
		declares 44 100 about samples rendered at 53 267 plays them slower and lower than the chip
		did, and no part of the file says so.
	*/
	float noteWaveformRate = 0.0f;

	/** **The registers behind this channel's voice**, shared rather than copied: 29 bytes on
		every channel on every frame is not what a panel needs - it needs an identity that changes
		when the patch does.
	*/
	std::shared_ptr<const chips::VoicePatch> voicePatch;

	/** The wave as a reference, empty when the channel has none.

		Every reader wants the values, not the pointer, and every one of them would otherwise write
		the same null check. Returning a reference to a shared empty vector keeps the call sites
		reading as if the member were still a value.
	*/
	const std::vector<float>& waveValues (void) const
	{
		static const std::vector<float> none;

		return wave != nullptr ? *wave : none;
	}

	/** How the channel makes its shape, so a panel can draw it without knowing the chip:
		0 none, 1 stored table, 2 pulse, 3 triangle, 4 noise, 5 delta, 6 saw, 7 FM. */
	int waveKind = 0;

	/** Duty cycle for a pulse channel, 0..1. Ignored by the other kinds. */
	float duty = 0.5f;

	/** What the shape needs beyond its kind, in the channel's own units: the noise channel's
		period setting (0..15, the coarsest last), the DPCM channel's sample identity. Zero for
		the chips whose shape is fixed - a pulse's duty already carries everything a pulse has.

		Both exist because those two shapes are not fixed: a noise burst at period 0 is a fine
		hiss and at period 15 a slow rumble, and a kick and a hi-hat are two different samples.
		Drawing one generic mark for either would say nothing about what is playing.
	*/
	int shapeParameter = 0;

	/** Index into the engine's track list, or -1. A panel needs this to offer mute and solo:
		the engine already owns that state, and a second copy would drift. */
	int trackIndex = -1;
};

struct ChipStateSnapshot
{
	/** The chips this song declares, whether or not their channels can be described. A panel needs
		this to say "VRC6 is playing here and I cannot show it" instead of showing nothing. */
	std::vector<std::string> chips;

	std::vector<ChannelState> channels;
	double positionSeconds = 0.0;
	bool valid = false;
};

/** Semitones above C-1 for a frequency in Hz; -1 when the frequency is not usable. */
inline int noteForFrequency (float hz)
{
	if (! (hz > 0.0f))
	{
		return -1;
	}

	return (int) std::lround (12.0 * std::log2 ((double) hz / 440.0) + 69.0);
}

} // namespace toybox::playback
