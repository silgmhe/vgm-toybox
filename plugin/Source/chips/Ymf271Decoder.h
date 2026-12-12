#pragma once

#include <memory>

#include "IChipDecoder.h"
#include "Ymf271Tables.h"

namespace toybox::chips
{

/** The Yamaha YMF271 (OPX): twelve groups of four operator slots, where the group's *sync* mode
	decides what those four slots are.

	The chip is not one chip but four arrangements behind the same register file (ymf271.c:
	`ymf271_write_fm` and `ymf271_update`):

	- **sync 0** - a four-operator FM voice. Bank 0 is the key-on bank: its writes to the synced
	  registers (0x0, 0x9, 0xA, 0xC, 0xD, 0xE) are copied to all four slots, which is why a driver
	  only addresses the first bank. The algorithm picks the carriers.
	- **sync 1** - two two-operator voices per group: slots 1/3 (banks 0/2) and slots 2/4
	  (banks 1/3), each pair with its own key-on bank and its own algorithm.
	- **sync 2** - a three-operator voice on banks 0-2 plus a PCM slot on bank 3. Both halves are
	  decoded: the FM one as a three-bank patch, the PCM one from the same `0x85` sample file the
	  four-slot mode uses.
	- **sync 3** - the group is four independent PCM slots. Each reads bytes from the song's ROM at a
	  rate its own `fns`/`block`/`fs` describe, and its note lasts as long as the driver holds the
	  key - the registers say where the sample is, never when it ends.

	Register addressing (`ymf271_w`): the VGM command's port selects the bank - 0-3 are the FM
	banks, 4 is the PCM register file, 6 the timer/sync registers - and the address byte is
	`register << 4 | group`, with group numbers 3, 7, 11 and 15 unused (fm_tab). So the FM total
	level of group 0 slot 1 is address 0x40 written to port 0.

	Pitch comes from the core's step arithmetic (ymf271.c `calculate_step`): one cycle is 1024
	table entries, the phase advances by `2 * fns * pow[block] * multiple / 8` entries per output
	sample, and the core renders at `clock / 384`. That reduces to

	    hz = clock / 384 * fns * pow[block] * multiple / 2^28

	so the note table carries fns in the low twelve bits of the period and the operator's multiple
	above them - the carrier's multiple is part of the pitch, not a timbre setting. */
class Ymf271Decoder final : public IChipDecoder
{
public:
	Ymf271Decoder();
	~Ymf271Decoder() override;

	/** What this chip needs besides its register writes: the clock to assume when the song names
		none, and the sample ROM its PCM slots read. The assembler asks instead of carrying a table
		of these - see `ChipRequirements`. */
	static constexpr ChipRequirements kRequirements { kOpxClock, true, 0x85, 8u << 20, false, false };

	void attachMemory (const ChipMemory& memory) override
	{
		if (memory.bytes != nullptr && ! memory.bytes->empty ())
		{
			setRom (*memory.bytes);
		}
	}

	/** **The song's `0x85` blocks, assembled at their own offsets.**

		The PCM slots address up to eight megabytes, and a file places its payload where the chip
		expects it - on the test set the four blocks sit at 0x200000 and up inside a declared 4 MB
		image. Without it a PCM slot still has a shape (a pitch, a level, a key), but no bytes to
		draw or to measure, so every sample stays a C4 marker.

		The ROM survives `reset()`: it belongs to the song, not to the run.
	*/
	void setRom (std::vector<uint8_t> rom);

	void reset (const ChipConfig& config) override;
	void write (const RegisterWrite& write) override;
	void advance (uint32_t sampleTime) override;

	int channelCount() const override { return channelCount_; }
	ChannelState channelState (int channel) const override;
	const NoteTable& noteTable (int channel) const override;
	ChannelKind channelKind (int channel) const override;
	bool isDrum (int channel) const override;

	/** **Forty-eight: one row per slot, not per group.**

		A group is four slots and its sync mode decides what they are - one four-operator voice, two
		two-operator voices, three operators plus a sample, or four samples. A group is therefore a
		channel only in the first of those; the two samples of a PCM group are heard separately, and
		so are the two pairs of a sync-1 group. The row numbering is `组-槽` (`1-1 … 12-4`), which is
		the one numbering a sync change cannot invalidate.

		The count is `opx::kSlots` rather than a second 48: the tables header already derives it from
		`kBanks * kGroups`, and that is the same number the core's `DeviceChannels` reports.
	*/
	static constexpr int kRows = opx::kSlots;

	/** **One voice, replayed register by register.** A voice is the set of banks the group's mode
		puts together: all four in sync 0, three in sync 2, and one pair (`0+2` or `1+3`) in sync 1 -
		so a pair can be captured on its own and rendered on its own. A PCM slot has no registers
		that describe a voice, and says false. */
	bool capturePatch (int channel, VoicePatch& out) const override;

private:
	struct Impl;
	std::unique_ptr<Impl> impl;
	int channelCount_ = kRows;

	/** The one place a patch is built: `(group, pair)` → the banks of that voice. */
	bool buildPatch (int group, int pair, VoicePatch& out) const;
};

} // namespace toybox::chips
