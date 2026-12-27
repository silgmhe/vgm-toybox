#pragma once

#include <cstdint>
#include <vector>

#include "ChipTypes.h"
#include "IChipDecoder.h"

namespace toybox::chips
{

/** What one pass over a write stream yields: the notes, and the pitch curve inside them. */
struct ExtractedPerformance
{
	std::vector<NoteEvent> notes;
	std::vector<PitchEvent> bends;
};

/** Turns a decoder's continuous channel state into discrete notes and pitch bends.

	The decoder runs over the whole write stream at a fixed grid; every grid point where a
	channel's gate opens or its pitch changes starts a note, every point where it closes ends
	one. Nothing here knows about NES, FM or PSG - a decoder only has to answer channelState().

	@param totalSamples the end of the stream, used to close notes still sounding
	@param timeBaseHz the unit of write timestamps and `totalSamples` (ChipConfig::timeBaseHz). The
		polling grid is derived from it so a 100 Hz S98 stream is not polled every 640 ms; the
		default is the historical VGM/Sound-for-playback base and leaves that grid at 64 ticks. */
ExtractedPerformance extractPerformance (IChipDecoder& decoder,
										 const std::vector<RegisterWrite>& writes,
										 uint32_t totalSamples,
										 double timeBaseHz = 44100.0);

/** The notes alone, for callers that do not reproduce vibrato. */
std::vector<NoteEvent> extractNotes (IChipDecoder& decoder,
									 const std::vector<RegisterWrite>& writes,
									 uint32_t totalSamples,
									 double timeBaseHz = 44100.0);

} // namespace toybox::chips
