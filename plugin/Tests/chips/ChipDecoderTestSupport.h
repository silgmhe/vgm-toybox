/*  Shared plumbing for the chip decoder tests under Tests/chips/.

    One translation unit per chip family; these are the only things they share. The failure
    counter is an inline function with a static local so every translation unit increments the
    same count (C++17 guarantees one instance).

    Deliberately free of JUCE and of any song-format header: vgm_chip_test links only the chip
    decoders and runs without libvgm, JUCE or an audio device.
*/

#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "chips/ChipTypes.h"
#include "chips/NoteExtractor.h"

namespace toybox::chip_test
{
	using toybox::chips::NoteEvent;
	using toybox::chips::RegisterWrite;

	inline int& failures()
	{
		static int count = 0;
		return count;
	}

	inline void check (bool ok, const char* what)
	{
		std::printf (" %s  %s\n", ok ? "OK  " : "FAIL", what);
		if (! ok)
		{
			++failures();
		}
	}

	/** The note the chip actually sounds: the transposition layer plus the sample's own root.

		Before the two layers existed the decoder reported this sum directly, so the older
		expectations ("64 bytes a cycle at 28160 a second is A4") still hold - as a statement about
		the absolute pitch - while `note` alone is now the register-only answer. */
	inline int absoluteNote (const NoteEvent& note)
	{
		return (int) std::lround ((double) (note.note * 100 + note.rootCents) / 100.0);
	}

	/** Keeps the notes easy to read: `stream.at (44100, 0x03, 0x00)` is a write at one second. */
	struct Stream
	{
		std::vector<RegisterWrite> writes;

		void at (uint32_t time, uint8_t reg, uint8_t value)
		{
			RegisterWrite write;
			write.reg = reg;
			write.value = value;
			write.sampleTime = time;
			writes.push_back (write);
		}

		void at (uint32_t time, uint8_t port, uint8_t reg, uint8_t value)
		{
			RegisterWrite write;
			write.port = port;
			write.reg = reg;
			write.value = value;
			write.sampleTime = time;
			writes.push_back (write);
		}
	};

	inline uint32_t distance (uint32_t a, uint32_t b)
	{
		return a > b ? a - b : b - a;
	}

	/** A note table that answers whatever the test needs, so the conversion can be checked without
		a chip. Used by the OPL patch-register test and by channelFromChip's translation check. */
	struct FixedNoteTable final : toybox::chips::NoteTable
	{
		int note = 69;			// A4
		int finePitch = 0;

		int noteFor (uint32_t, int, int* fine) const override
		{
			*fine = finePitch;
			return note;
		}
	};

	template <typename Decoder>
	std::vector<NoteEvent> runChip (const Stream& stream, uint32_t totalSamples,
									uint32_t clock)
	{
		Decoder decoder;
		decoder.reset (toybox::chips::ChipConfig { clock, 44100.0 });
		return toybox::chips::extractNotes (decoder, stream.writes, totalSamples, 44100.0);
	}
}
