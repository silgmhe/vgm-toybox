#pragma once

#include <cstddef>
#include <memory>
#include <vector>

#include "playback/MidiSequence.h"
#include "playback/SongBackend.h"
#include "midi/SongIr.h"

#include "player/playerbase.hpp"

namespace toybox::backends::libvgm
{

/** Builds the read-only MIDI event stream from a parsed song. Returns null when no channel has a
	decoder.

	The caller owns the parse, so the MIDI sequence and the display replay are two readings of the
	same `SongIr` rather than two parses of the same file.

	`transposeBySampleRoot` decides whether a sampled voice's note also carries the root measured
	out of its sample (design doc section 15): off, each note is the transposition the registers ask
	for, which is always computable; on, the sample's own root moves it to the absolute octave. */
std::unique_ptr<playback::MidiSequence> buildMidiSequence (const midi::SongIr& ir,
														   const std::vector<PLR_DEV_INFO>& devices,
														   const std::vector<playback::TrackInfo>& tracks,
														   bool transposeBySampleRoot);

} // namespace toybox::backends::libvgm
