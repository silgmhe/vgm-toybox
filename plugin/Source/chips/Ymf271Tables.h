#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace toybox::chips::opx
{

/** **One set of tables for the YMF271, shared by the decoder and the renderer.**

	Both sides need the same three facts - which group an address names, which slots a group's
	algorithm makes audible, and what `fns / block / multiple` mean in hertz - and both used to be
	the only place they existed. A second copy in the renderer would be a second answer to "what
	pitch is this patch", which is the kind of pair that stays in agreement until someone fixes one
	of them.

	Numbers and their reasons come from `ymf271.c`; the line numbers in the comments are where.
*/

constexpr int kBanks = 4;
constexpr int kGroups = 12;
constexpr int kSlots = kBanks * kGroups;

/** Channel output levels 13..15 are -96 dB in the core's attenuation table, i.e. silence. */
constexpr int kSilentLevel = 13;

/** A pitch word packs the twelve-bit FNS at the bottom, a four-bit multiple above it, and the
	block in the high nibble of whichever byte holds FNS's top four bits. */
constexpr uint32_t kFnsMask = 0x0FFF;
constexpr int kMultipleShift = 12;
constexpr uint32_t kMultipleMask = 0x0F;
constexpr uint32_t kBlockMask = 0x0F;

/** `ymf271.c:409-437`: the FM step is `2*fns * pow[block] * multiple * 1024 / (536870912/65536)`,
	which reduces to `fns * pow[block] * multiple / 4` table entries per sample. One period is
	`1024 << 16` of those, so hertz is `rate * fns * pow[block] * multiple / 2^28`. */
constexpr double kStepDivisor = 268435456.0;

/** `ymf271.c:278`. **Not monotonic in the index**: block 8 is 0.5 and block 0 is 128, so the
	frequency order runs 8..15 then 0..7. Every FM group in the test set stays inside 0-6. */
constexpr double kPowTable[16] = { 128, 256, 512, 1024, 2048, 4096, 8192, 16384,
								   0.5, 1, 2, 4, 8, 16, 32, 64 };

/** `ymf271.c:276`: index 0 is *half* speed, not one. */
constexpr double kMultipleTable[16] = { 0.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

/** `ymf271.c` `fm_tab`: the low nibble of an FM address is the group, and 3/7/11/15 are holes. */
constexpr int kFmGroup[16] = { 0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11, -1 };

/** **`ymf271.c:307` `pcm_tab`: the PCM file's low nibble names a slot**, compactly.

	Only every fourth group has sample addresses - 0, 4 and 8 - and the nibble is
	`bank * 4 + group / 4`, so 16, 20, 24 are out of the numbered range and 3/7/11/15 are holes.
	Getting this wrong sends start/end/loop to another slot, which reads as a wrong pitch or as
	silence depending on what that slot was playing.
*/
constexpr int kPcmSlot[16] = { 0, 4, 8, -1, 12, 16, 20, -1, 24, 28, 32, -1, 36, 40, 44, -1 };

/** `ymf271.c:293`: the PCM frequency shift halves the read rate per step. */
constexpr double kFsFrequency[4] = { 1.0, 0.5, 0.25, 0.125 };

/** **Rows are numbered `组-槽`, the core's slots are numbered `槽*12+组`.**

	A row (`1-1 … 12-4`) is what the mixer, the mute mask and the MIDI channel name; the core keeps
	its 48 slots bank-major so that a group's four operators are one stride apart. The two
	numberings meet here and nowhere else - getting the conversion wrong unmutes somebody else's
	slot, and the only symptom is silence.
*/
constexpr int kRowsPerGroup = 4;

inline int groupOfRow (int row) { return row / kRowsPerGroup; }
inline int bankOfRow (int row) { return row % kRowsPerGroup; }
inline int slotIndexOfRow (int row) { return bankOfRow (row) * kGroups + groupOfRow (row); }

/** **The row's name, `组-槽`, one-based**: row 0 is `1-1` and row 47 is `12-4`.

	One function because the mixer and the panel each used to spell this out, and a name that two
	places build is a name that will differ in one of them the day either is changed.
*/
inline std::string rowName (int row)
{
	return std::to_string (groupOfRow (row) + 1) + "-" + std::to_string (bankOfRow (row) + 1);
}

/** Which slots of a group reach the output under an algorithm.

	Bit n is bank n (slot n + 1 in the core's diagrams). The tables are read off the switches in
	`ymf271_update`: four-operator algorithms 0-5 end in S4 only, 6/7 add S3, 8/9 add S1, 10-12 add
	S2 and S3, 13-15 pick the remaining combinations; the two-operator algorithm only looks at its
	low two bits (0/1 = carrier S3, 2/3 = both); the three-operator one uses three bits (0-2 = S2
	only, 3 = S1+S2, 4/5 = S2+S3, 6/7 = all three).
*/
constexpr uint8_t kCarriers4[16] = { 0x8, 0x8, 0x8, 0x8, 0x8, 0x8, 0xC, 0xC,
										  0x9, 0x9, 0xE, 0xE, 0xE, 0xB, 0xD, 0xF };
constexpr uint8_t kCarriers2[4] = { 0x2, 0x2, 0x3, 0x3 };
constexpr uint8_t kCarriers3[8] = { 0x2, 0x2, 0x2, 0x3, 0x6, 0x6, 0x7, 0x7 };

/** The algorithm index is as wide as the bank type needs: four bits on the four-operator banks,
	two on the two-operator ones, three on the three-operator. */
constexpr uint8_t kAlgorithmMask4 = 0x0F;
constexpr uint8_t kAlgorithmMask2 = 0x03;
constexpr uint8_t kAlgorithmMask3 = 0x07;

/** Does `bank` of a group in this sync mode and algorithm reach the output? */
constexpr bool isCarrier (int sync, int algorithm, int bank)
{
	switch (sync)
	{
	case 0:
		return ((kCarriers4[algorithm & kAlgorithmMask4] >> bank) & 1) != 0;

	case 1:
	{
		// pair A is banks 0/2, pair B is banks 1/3. **The shift gives the position inside the pair,
		// not the pair number**: bank 0 and bank 1 are each a pair's first operator, so both map to
		// 0, and the two carriers (banks 2 and 3) map to 1. The pair itself is `bank & 1` - see
		// `keyBankOf` in the decoder, which needs that number rather than this one.
		const int positionInPair = bank >> 1;
		return ((kCarriers2[algorithm & kAlgorithmMask2] >> positionInPair) & 1) != 0;
	}

	case 2:
		return bank < 3 && ((kCarriers3[algorithm & kAlgorithmMask3] >> bank) & 1) != 0;

	default:
		return false;
	}
}

/** **Which bank's frequency the note is built on**: of the banks this patch carries and the
	algorithm lets through, the one with the lowest total level (the loudest). -1 when none does.

	Two callers need the same answer: the decoder marks a row `audible` from `isCarrier`, and the
	driver solves the f-number with *this* bank's multiple - the OPX's pitch is
	`fns * pow[block] * multiple`, so using another bank's multiplier would play the right
	f-number at the wrong pitch. Written once here so the two cannot disagree about which operator
	is the voice.
*/
inline int bestCarrierBank (int sync, int algorithm, const uint8_t tl[kBanks],
							const bool present[kBanks])
{
	int best = -1;
	int bestLevel = 0x80;

	for (int bank = 0; bank < kBanks; ++bank)
	{
		// **Only the banks the patch carries.** A sync-1 pair is two banks, and the other pair's
		// banks are absent from that patch - reading their defaults would pick a carrier that is
		// not there.
		if (! present[bank] || ! isCarrier (sync, algorithm, bank))
		{
			continue;
		}

		if (tl[bank] < bestLevel)
		{
			bestLevel = tl[bank];
			best = bank;
		}
	}

	return best;
}

/** **An operator that contributes nothing**, from the two registers that can silence it: total
	level at its maximum (7-bit attenuation, `0x7F`) or both of the group's output levels at index
	13 and up (the core's `channel_attenuation_table` is -96 dB from there).

	Both the FM branch and the PCM branch of `channelState` ask this, and they must agree: a row
	that draws as silent but plays as audible is the kind of split this project has fixed twice.
*/
inline bool isSilentOperator (int tl, int ch0Level, int ch1Level)
{
	return tl >= 0x7F || std::min (ch0Level, ch1Level) >= kSilentLevel;
}

/** What one slot's frequency word is worth, in hertz. */
inline double slotHz (double nativeRate, uint32_t fns, int block, int multiple)
{
	return nativeRate * (double) fns * kPowTable[block & kBlockMask]
			   * kMultipleTable[multiple & 0x0F] / kStepDivisor;
}

/** **How fast a PCM slot reads its bytes**, from `ymf271.c:438-446`.

	The PCM branch of `calculate_step` is `2 * (fns | 2048) * pow[block] * fs_frequency[fs] *
	multiple / 8`, in units of 1/65536 byte per output sample. So bytes a second is that over
	65536 times the chip's own rate - the `| 2048` is not decoration: a PCM slot's f-number is
	always at least 2048, which is why the driver can use the same FNS field for two very
	different scales.
*/
inline double pcmBytesPerSecond (double nativeRate, uint32_t fns, int block, int multiple, int fs)
{
	const double step = 2.0 * (double) (fns | 2048u) * kPowTable[block & kBlockMask]
						* kFsFrequency[fs & 0x03] * kMultipleTable[multiple & 0x0F] / 8.0;

	return nativeRate * step / 65536.0;
}

/** **The other end of `slotHz`: the frequency word that plays `hz` with this multiple.**

	`hz = rate * fns * pow[block] * multiple / 2^28`, so `fns = hz * 2^28 / (rate * pow * multiple)`.

	**The block is searched over 0-7 only.** Those eight cover 0.01 Hz to 165 kHz on a 16.9344 MHz
	clock; 8-15 are the same eight pitches again with smaller f-numbers, which is fewer bits of
	resolution for nothing - and every FM group in the test set stays inside 0-6. The search starts
	at 0, where the f-number is largest, and moves up until it fits twelve bits: the largest f-number
	that fits is the one with the most resolution.
*/
inline void frequencyWord (double nativeRate, double hz, int multiple, uint32_t& fns, int& block)
{
	const double perFns = std::max (1e-9, nativeRate * kMultipleTable[multiple & 0x0F] / kStepDivisor);
	block = 0;

	double value = hz / (perFns * kPowTable[0]);

	while (value > (double) kFnsMask && block < 7)
	{
		++block;
		value = hz / (perFns * kPowTable[block]);
	}

	while (value < 1.0 && block > 0)
	{
		--block;
		value = hz / (perFns * kPowTable[block]);
	}

	fns = (uint32_t) std::lround (std::clamp (value, 0.0, (double) kFnsMask));
}

} // namespace toybox::chips::opx
