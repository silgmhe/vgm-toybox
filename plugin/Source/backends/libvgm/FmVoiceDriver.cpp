#include "FmVoiceDriver.h"

#include <algorithm>
#include <cmath>

#include "chips/Ymf271Tables.h"
#include "emu/EmuStructs.h"
#include "emu/SoundDevs.h"
#include "emu/SoundEmu.h"

namespace toybox::backends::libvgm
{
namespace
{

/** The OPX's own tables live with the decoder that derived them; this file only reads them. */
namespace opx = toybox::chips::opx;

/** The YM2612's clock, the Mega Drive's - the same one the decoder's note table assumes. */
constexpr uint32_t kClock = 7670453;

/** How many samples to pull from the core at a time. */
constexpr int kBlock = 512;

/** **Full scale for a `DEV_SMPL` straight from a chip core.**

	Sixteen bits, not thirty-two: `VGMPlayer` shifts its output left by eight before handing it on,
	which is where the playback path's `2^31` comes from. Reading `devDef->Update` directly gives the
	core's own numbers, and the oracle test's silence floor of `1.0` is that same scale.
*/
// The 16-bit scale that used to live here is now computed per model from `chips::fmOutputBits` -
// see `render`. A single constant served the OPN2 and the OPNA alike, and the two do not accumulate
// to the same width.

/** **The core that renders a model.** Not a property of the patch - the patch only names the chip -
	so it lives with the other translation from a model to an emulator concept, and `fmOutputBits`
	beside it in `chips/VoicePatch.h` states how wide each of these actually accumulates.

	`unknown` falls back to the OPN: it is the chip this project has the most of, and a renderer that
	refuses to draw anything is worse than one that draws the right shape at the wrong width.
*/
constexpr DEV_ID deviceIdFor (chips::ChipModel model)
{
	switch (model)
	{
	case chips::ChipModel::ym2203:		return DEVID_YM2203;
	case chips::ChipModel::ym2608:		return DEVID_YM2608;
	case chips::ChipModel::ym2610:		return DEVID_YM2610;
	case chips::ChipModel::ym2151:		return DEVID_YM2151;
	case chips::ChipModel::ym2413:		return DEVID_YM2413;
	case chips::ChipModel::ym3812:		return DEVID_YM3812;
	case chips::ChipModel::ymf262:		return DEVID_YMF262;
	case chips::ChipModel::ymf271:		return DEVID_YMF271;

	case chips::ChipModel::ym2612:
	case chips::ChipModel::vrc7:
	case chips::ChipModel::unknown:	break;
	}

	return DEVID_YM2612;
}

/** **The clock each model is normally run at**, so that this agrees with `noteRateFor`.

	`noteRateFor` already divides by each chip's own divider - 144 for the OPN family, 64 for the
	OPM, 72 for the OPL - while the core used to be started at the Mega Drive's clock whatever the
	model named.

	**That mismatch does not show in the pitch.** The clock scales both the f-number and the core's
	own rate, so the two cancel: giving every model 7 670 453 Hz and re-running the pitch tests
	leaves both of them passing. What it does reach is the things a core derives from its clock and
	nothing else - the ADPCM playback rates on the OPNA and OPNB, the timers, the YM2612's DAC -
	**and none of those has an assertion yet**.

	So this corrects an inconsistency rather than a reported symptom. It is kept because a chip
	claiming another chip's clock is the kind of thing that surfaces later as a sample playing at the
	wrong speed, and because `noteRateFor` naming one number while this named another was already two
	answers to one question.

	VRC7 is absent on purpose. It is not a libvgm device - the NSF side hands its own clock to its
	own OPLL - so the fallback below is only ever the OPN2's.
*/
constexpr uint32_t clockFor (chips::ChipModel model)
{
	switch (model)
	{
	case chips::ChipModel::ym2203:	return 3993600;
	case chips::ChipModel::ym2608:
	case chips::ChipModel::ym2610:	return 8000000;
	case chips::ChipModel::ym2151:	return 3579545;
	case chips::ChipModel::ym3812:	return 3579545;

	// **The OPX's own nominal clock**, the one its note table divides by 384. A song that names
	// another clock still plays in tune because the core normalises to `STD_CLOCK`, but the rate it
	// generates is then not 44 100.
	case chips::ChipModel::ymf271:	return 16934400;

	case chips::ChipModel::ym2612:
	case chips::ChipModel::vrc7:
	case chips::ChipModel::unknown:	break;
	}

	return kClock;
}

/** **Which parts have to be told they are six-channel, and how.**

	`0x29` bit 7 is the "extend 3ch" switch. `reset` leaves it clear, so an OPNA or OPNB comes back
	as a three-channel part - the reason channels 4-6 held a complete patch that nothing ever started
	(see `load`).

	**A YM2612 has six without being told** and **a YM2203 has three**, so neither is written to: on
	the first the register means nothing, on the second setting the bit would open channels that do
	not exist.

	A named function rather than an `if` in `load`, because the same set of variants decides the
	divisor in `OpnDecoder::addressShiftFor`. Adding a part means editing both, and this at least
	makes the second edit a search away rather than a guess.
*/
/** **The one FM family whose registers the OPN's sequence must not touch.**

	`load` writes 0x22/0x27/0x2B/0x29 to bring a bare OPN to life. The OPM has none of them: `0x22`
	sits inside its operator banks and `0x27` inside the last channel's, so the writes would corrupt
	two patches rather than configure anything.
*/
constexpr bool isOpm (chips::ChipModel model)
{
	return model == chips::ChipModel::ym2151;
}

/** **The OPX, whose group mode decides whether it is an FM voice at all.** Unlike every other
	family here, its sync mode is part of the patch: the same four banks are four operators, two
	pairs, three operators plus a PCM slot, or four samples. */
constexpr bool isOpx (chips::ChipModel model)
{
	return model == chips::ChipModel::ymf271;
}

/** **The OPLL, whose patch is a preset number.** */
constexpr bool isOpll (chips::ChipModel model)
{
	return model == chips::ChipModel::ym2413;
}

/** **The OPL2 family, whose patch is nine real registers.** `ym3526` and `y8950` are captured under
	this model too - their FM halves are the same part, and `OplDecoder` decodes all three with one
	branch (`docs/desgin/2026-11-23-opl2-visualisation.md`, D1). */
constexpr bool isOpl2 (chips::ChipModel model)
{
	return model == chips::ChipModel::ym3812;
}

/** **The OPL3: the OPL2's nine-register voice, twice, plus four waveforms.** It shares the OPL2's
	key-on and its register banks, so the dialect is shared too; only the patch and the channel count
	differ. */
constexpr bool isOpl3 (chips::ChipModel model)
{
	return model == chips::ChipModel::ymf262;
}

constexpr bool hasSixChannelMode (chips::ChipModel model)
{
	switch (model)
	{
	case chips::ChipModel::ym2608:
	case chips::ChipModel::ym2610:
		return true;

	default:
		return false;
	}
}

/** Bit 7 sets six channels; the low five are the reset value of the IRQ mask, written back
	unchanged so that nothing masked becomes enabled.
*/
constexpr uint8_t sixChannelMode = 0x80 | 0x1F;

} // namespace

/** One core, alive across notes.

	**The same core the plugin plays through** - `emuCore = 0` is the default one, which for this
	project is `fmopn.c`. That is the whole point of rendering this way: what a panel draws and what
	a listener hears come from the same code, so they cannot disagree about a patch.
*/
/** **The libvgm device, in the namespace rather than nested in the class**, because `Dialect`'s
	functions take it and `Dialect` is declared in the header. The header only forward-declares it; its
	members are the engine's own types, which this file exists to keep out of everyone else.
*/
/** **Give a chip its sample banks, silent.** Two chips render nothing at all until these exist:
	the YM2610's sole core is the MAME one and it stays silent without the ADPCM banks, the FM
	voices included, and the YMF271 skips every group while `mem_base == NULL` (`ymf271.c:791`) -
	its FM voices too. Both were measured as `peak 0.000` from a standalone `SndEmu_Start`, and the
	YMF271's width could never have been calibrated from a test without this.

	`DEV_GEN_CFG` has no ROM field, so this goes through the core's own `rwFuncs`: allocate with
	`DEVRW_MEMSIZE`, then fill with `DEVRW_BLOCK`. Two passes rather than one, because the table lists
	them in the opposite order and the allocation has to come first.
*/
void attachSilentPcmBanks (DEV_INFO& info)
{
	if (info.devDef == nullptr || info.devDef->rwFuncs == nullptr)
	{
		return;
	}

	constexpr uint32_t kBankSize = 0x100000;		// 1 MiB: the ADPCM-A bank's usual size
	const std::vector<uint8_t> silence (kBankSize, 0x00);

	for (const DEVDEF_RWFUNC* rw = info.devDef->rwFuncs; rw->funcPtr != nullptr; ++rw)
	{
		if (rw->funcType == (RWF_MEMORY | RWF_WRITE) && rw->rwType == DEVRW_MEMSIZE)
		{
			reinterpret_cast<DEVFUNC_WRITE_MEMSIZE> (rw->funcPtr) (info.dataPtr, kBankSize);
		}
	}

	for (const DEVDEF_RWFUNC* rw = info.devDef->rwFuncs; rw->funcPtr != nullptr; ++rw)
	{
		if (rw->funcType == (RWF_MEMORY | RWF_WRITE) && rw->rwType == DEVRW_BLOCK)
		{
			reinterpret_cast<DEVFUNC_WRITE_BLOCK> (rw->funcPtr) (info.dataPtr, 0, kBankSize,
																 silence.data ());
		}
	}
}

struct Core
{
	DEV_INFO info {};
	DEVFUNC_WRITE_A8D8 writeFn = nullptr;
	double rate = 0.0;
	bool ready = false;

	/** The OPLL's last `0x20` write: key bit, block and the f-number's ninth bit. A key-off has to
		clear bit 4 without moving the pitch the note was played at. */
	uint8_t oplKey = 0;

	/** The same for an OPL2's `0xB0`: key in bit 5, block in 4-2, the f-number's top two bits in 1-0. */
	uint8_t opl2Key = 0;

	/** Which bit of `0x0E` starts the loaded rhythm voice. Zero for everything else. */
	uint8_t rhythmTrigger = 0;

	/** **The OPX's carrier frequency multiplier**, taken from the patch when it is loaded.

		An OPX pitch is `fns * pow[block] * multiple`, and the multiple belongs to the carrier: a
		patch whose carrier runs at 4x sounds an octave and a fifth above the same f-number at 1x.
		`noteOn` has to write a frequency word for a target pitch, so it has to know which multiplier
		that word is being solved for. One is right only for a patch built on 1x.
	*/
	int opxMultiple = 1;

	Core (double sampleRate, chips::ChipModel model)
		: rate (sampleRate)
	{
		DEV_GEN_CFG config {};
		config.emuCore = 0;					// the default core: the one the plugin plays
		config.srMode = DEVRI_SRMODE_CUSTOM;
		config.flags = 0;
		config.clock = clockFor (model);
		config.smplRate = (uint32_t) std::lround (rate);

		ready = SndEmu_Start (deviceIdFor (model), &config, &info) == EERR_OK;

		if (ready)
		{
			// Only the YM2610 needs banks before it will run - see `attachSilentPcmBanks`.
			attachSilentPcmBanks (info);

			ready = SndEmu_GetDeviceFunc (info.devDef, RWF_REGISTER | RWF_WRITE, DEVRW_A8D8, 0,
										   (void**) &writeFn) == EERR_OK;
		}
	}

	~Core ()
	{
		if (ready)
		{
			SndEmu_Stop (&info);
		}

		SndEmu_FreeDevLinkData (&info);
	}

	Core (const Core&) = delete;
	Core& operator= (const Core&) = delete;

	/** **Everything back to silence.**

		One core serves every channel of a song, so the channel rendered before this one is still
		keyed on - or still releasing - when the next patch arrives. Writing a new patch over it does
		not stop it: the release keeps sounding, and its notes end up inside the next channel's
		waveform. That is what "shared registers" looks like from the outside: two rows drawing the
		same shape, or one drawing a mix of two timbres.

		`Reset` rather than `SndEmu_Stop` + `SndEmu_Start`: it is the same call `SndEmu_Start` makes
		once the core exists, and it costs a state clear rather than an allocation.
	*/
	void reset (void)
	{
		if (ready && info.devDef != nullptr && info.devDef->Reset != nullptr)
		{
			info.devDef->Reset (info.dataPtr);
		}
	}

	/** An address byte then a data byte, which is how an A8D8 device is written. The port sits in
		the address's bit 8, so `port * 2` selects either register latch. */
	void write (int writePort, uint8_t reg, uint8_t value)
	{
		if (writeFn == nullptr)
		{
			return;
		}

		writeFn (info.dataPtr, (uint8_t) (writePort * 2), reg);
		writeFn (info.dataPtr, (uint8_t) (writePort * 2 + 1), value);
	}
};

void opnInit ( Core& core, int channel, chips::ChipModel model )
{
	(void) channel;

	// **The three registers a bare core needs before it will make a sound.** A freshly started YM2612
	// has the LFO and the timers in whatever state the core's constructor leaves them, and channel 3
	// may be in special mode. Without them every note came out silent.
	core.write (0, 0x22, 0x00);		// LFO off: a tremolo would make the level time-dependent
	core.write (0, 0x27, 0x00);		// no timers, channel 3 in normal mode
	core.write (0, 0x2B, 0x00);		// DAC off: this is a voice, not the sample channel

	// **The OPNA and OPNB have to be told they are six-channel parts, and `reset` un-tells them.**
	// 0x29 bit 7 is the "extend 3ch" switch: the core's own reset writes 0x29 = 0x1F, whose bit 7 is
	// clear. The register writes still land in the right place - 0x30|0x100 reaches channel 4 because
	// that path tests the address, not the mode - but 0x28 does not: its bank bit is ignored while
	// the mode is off, so `0xF4` keys channel 1 instead of channel 4.
	if (hasSixChannelMode (model))
	{
		core.write (0, 0x29, sixChannelMode);
	}
}

void opmInit ( Core& core, int channel, chips::ChipModel model )
{
	(void) model;

	// **Pan, and only pan.** `0x20` bits 6 and 7 are L and R, and `render` mixes `(L+R)/2`, so a
	// channel with both clear is silent however good its patch is. Connection 0 keeps the four
	// operators in series, which is what a song's patch normally assumes.
	//
	// **None of the OPN's four registers are written here.** 0x22/0x27/0x2B/0x29 do not exist on this
	// chip: `0x22` is inside the operator banks and `0x27` inside the last channel's, so those writes
	// would corrupt two patches rather than configure anything.
	core.write (0, (uint8_t) (0x20 + channel), 0xC0);
}

void opnNoteOn ( Core& core, int port, int channel, chips::ChipModel model, double hz )
{
	const double clock = (double) clockFor (model);

	// **One value, and every part is in tune with it except where measurement said otherwise.**
	//
	//     YM2203  144   measured at all three rates  (testNotePitchIsWhatWasAsked)
	//     YM2608  288   measured at all three rates, and by the 440/220 Hz assertions
	//     YM2612  144   **settled by ear**: this fixture's patch makes its carriers partly cancel, so
	//                   the crossing count read half the pitch. The chip is in tune.
	//     YM2610  144   settled by ear: the MAME core gives `peak 0.000` here, so nothing can measure
	//                   it.
	//
	// **Only the YM2608 needs the doubling**, and that is `fmopn.c`'s `pres` disagreeing with its
	// frequency base on the six-channel part whose core is fmopn - the YM2610 is six-channel too, but
	// it runs the MAME core instead, and 288 made its exports an octave high.
	const double kOpnDivisor = (model == chips::ChipModel::ym2608) ? 288.0 : 144.0;

	int block = 4;
	double fnum = hz * kOpnDivisor * std::exp2 (20.0 - (double) block) / clock;

	while (fnum >= 2048.0 && block < 7)
	{
		++block;
		fnum = hz * kOpnDivisor * std::exp2 (20.0 - (double) block) / clock;
	}

	while (fnum < 1.0 && block > 0)
	{
		--block;
		fnum = hz * kOpnDivisor * std::exp2 (20.0 - (double) block) / clock;
	}

	const auto fnumBits = (uint16_t) std::lround (std::clamp (fnum, 0.0, 2047.0));

	// **0xA4 before 0xA0, and the order is load-bearing.** The chip latches the whole f-number when
	// 0xA0 is written: the low byte from that write, the high bits and block from whatever 0xA4 last
	// held. Writing 0xA0 first locks in high = 0 and block = 0 - a few hertz.
	core.write (port, (uint8_t) (0xA4 + channel),
				(uint8_t) (((fnumBits >> 8) & 0x07) | (block << 3)));
	core.write (port, (uint8_t) (0xA0 + channel), (uint8_t) (fnumBits & 0xFF));

	// **Key on the way a driver does it**, which is three writes and not one:
	//
	//  0x28 = 0x00 | channelKey    first, so the envelope starts from silence.
	//  0x28 = 0xF0 | channelKey    then the actual key.
	//  0xB4 = 0xC0                 and the pan, both sides. **The core starts with it closed**, so
	//                              every note rendered without this line came out at zero.
	//
	// `channelKey` is `(bank << 2) | slot`, not a channel number from 0 to 5.
	const auto channelKey = (uint8_t) ((port << 2) | channel);

	core.write (0, 0x28, channelKey);
	core.write (0, 0x28, (uint8_t) (0xF0 | channelKey));
	core.write (port, (uint8_t) (0xB4 + channel), 0xC0);
}

void opmNoteOn ( Core& core, int port, int channel, chips::ChipModel model, double hz )
{
	(void) port;

	// **The OPM has no f-number.** `0x28` carries the octave in bits 6-4 and a note code in bits 3-0,
	// `0x30` adds 1/64 of a semitone in its top six bits. The code layout skips four values per octave
	// - 3, 7, 11 and 15 repeat the previous semitone - so the inverse needs a table.
	//
	// The forward direction is `OpmNoteTable::noteFor`, which fourteen songs' pitches agree with; this
	// is its other end, and `ChipDecoderTest` holds the two to a round trip.
	(void) model;

	const double semitones = 69.0 + 12.0 * std::log2 (hz / 440.0);
	const double x = semitones - 13.0;		// 0 is C#0, the code table's origin

	const int block = std::clamp ((int) std::floor (x / 12.0), 0, 7);
	const double r = x - 12.0 * (double) block;
	const int delta = std::clamp ((int) std::floor (r), 0, 11);
	const int kf = (int) std::lround ((r - (double) delta) * 64.0);

	// `code - (code >> 2) == delta`, smallest code first.
	static constexpr int kCodeForDelta[12] = { 0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14 };

	core.write (0, (uint8_t) (0x28 + channel), (uint8_t) ((block << 4) | kCodeForDelta[delta]));
	core.write (0, (uint8_t) (0x30 + channel), (uint8_t) ((kf & 0x3F) << 2));

	// **One key register for the chip**: the channel is in the value's low three bits, 0x78 being
	// "all four operators".
	core.write (0, 0x08, (uint8_t) (0x78 | channel));
}

void opnNoteOff ( Core& core, int port, int channel )
{
	core.write (0, 0x28, (uint8_t) ((port << 2) | channel));
}

void opmNoteOff ( Core& core, int port, int channel )
{
	(void) port;

	// The same address as key-on, with a zero operator mask.
	core.write (0, 0x08, (uint8_t) channel);
}

void opnAfterPatch ( Core&, int )
{
	// Nothing: the OPN's pan is written by `opnNoteOn`.
}

void opmAfterPatch ( Core& core, int channel )
{
	// **After the patch, not before.** The patch carries `0x20|ch` with whatever pan the song chose,
	// and a song that never sets it leaves both bits clear - which is silence, because `render` mixes
	// `(L+R)/2`. The pan is a mix position, not a timbre: forcing both sides changes where the note
	// sits, not what it sounds like.
	core.write (0, (uint8_t) (0x20 + channel), 0xC0);
}

/** **An OPLL patch is a number, so there is nothing to configure before it.** Writing `0x30 + ch` with
	the instrument in the high nibble makes the core load its own ROM preset (`emu2413.c:1419`), which
	is why `capturePatch` needs no table and this function needs no register. */
void oplInit ( Core&, int, chips::ChipModel )
{
}

/** **The OPLL's pitch and key, in two writes.**

	`0x10 + ch` is the f-number's low eight bits and `0x20 + ch` carries everything else: the block in
	bits 3-1, the ninth f-number bit in bit 0 and the key in bit 4. `OplNoteTable::noteFor` reads the
	same three fields, so this is its inverse - `f = fnum * clock / 72 * 2^(block - 19)`.

	The f-number is nine bits, so the block is chosen to keep it inside that range; the loop bounds
	match `opnNoteOn`'s, which does the same for a ten-bit f-number.

	**Channel 0, always.** An OPLL patch is captured for channel 0 (`OplDecoder::capturePatch`), so the
	registers and the key land on the same channel the patch was written to.
*/
void opllNoteOn ( Core& core, int port, int channel, chips::ChipModel model, double hz )
{
	(void) port;
	(void) channel;

	const double clock = (double) clockFor (model);

	auto fnumFor = [hz, clock] (int block)
	{
		return hz * 72.0 * std::exp2 (19.0 - (double) block) / clock;
	};

	int block = 4;
	double fnum = fnumFor (block);

	while (fnum >= 512.0 && block < 7)
	{
		++block;
		fnum = fnumFor (block);
	}

	while (fnum < 1.0 && block > 0)
	{
		--block;
		fnum = fnumFor (block);
	}

	const auto fnumBits = (uint16_t) std::lround (std::clamp (fnum, 0.0, 511.0));

	// Low byte first, then the byte that latches the rest - the same order the chip expects and the
	// same reason `opnNoteOn` writes 0xA4 before 0xA0.
	core.write (0, 0x10, (uint8_t) (fnumBits & 0xFF));

	core.oplKey = (uint8_t) (0x10 | ((block & 0x07) << 1) | ((fnumBits >> 8) & 0x01));
	core.write (0, 0x20, core.oplKey);
}

/** Clearing bit 4 of the key byte releases the voice; the block and f-number stay where they were, so
	the release tail keeps its pitch. */
void opllNoteOff ( Core& core, int port, int channel )
{
	(void) port;
	(void) channel;

	core.write (0, 0x20, (uint8_t) (core.oplKey & ~0x10));
}

void opllAfterPatch ( Core&, int )
{
	// Nothing: the OPLL has no pan and no second register to fix after the patch.
}

/** **An OPL2 needs no setup before its patch**: the nine registers in `capturePatch` are the whole
	voice, there is no LFO to switch off and no pan register to open. */
void opl2Init ( Core&, int, chips::ChipModel )
{
}

/** **The OPL2's pitch and key, in two writes, and the order is the chip's.**

	`0xA0 + ch` carries the f-number's low eight bits and `0xB0 + ch` the rest: the top two bits of a
	ten-bit f-number in 1-0, the block in 4-2, and the key in **bit 5** - which is the OPN's bit, not
	the OPLL's `0x20` bit 4. `OplNoteTable::noteFor` reads the same three fields, so this is its
	inverse at its reference of 20: `f = fnum * clock / 72 * 2^(block - 20)`.
*/
void opl2NoteOn ( Core& core, int port, int channel, chips::ChipModel model, double hz )
{
	(void) port;
	(void) channel;

	const double clock = (double) clockFor (model);

	// **The divisor is the chip's own step, and the OPL3's is four times the OPL2's.** The phase
	// accumulator advances `(f_num << block) >> 1` per internal step and an OPL3 takes four of
	// those per output sample, so the same f-number produces a quarter of the frequency. Measured
	// before this: a requested 440 Hz came out at **110.0** on the YMF262 against 440.0 on the
	// YM3812, and an exported note played two octaves under the timeline.
	const double divisor = isOpl3 (model) ? 288.0 : 72.0;

	auto fnumFor = [hz, clock, divisor] (int block)
	{
		return hz * divisor * std::exp2 (20.0 - (double) block) / clock;
	};

	int block = 4;
	double fnum = fnumFor (block);

	// Ten bits, not the OPLL's nine: `kFnumHighTwoBits` is two bits wide and this is the bound that
	// matches it.
	while (fnum >= 1024.0 && block < 7)
	{
		++block;
		fnum = fnumFor (block);
	}

	while (fnum < 1.0 && block > 0)
	{
		--block;
		fnum = fnumFor (block);
	}

	const auto fnumBits = (uint16_t) std::lround (std::clamp (fnum, 0.0, 1023.0));

	core.write (0, 0xA0, (uint8_t) (fnumBits & 0xFF));

	core.opl2Key = (uint8_t) (0x20 | ((block & 0x07) << 2) | ((fnumBits >> 8) & 0x03));
	core.write (0, 0xB0, core.opl2Key);
}

void opl2NoteOff ( Core& core, int port, int channel )
{
	(void) port;
	(void) channel;

	core.write (0, 0xB0, (uint8_t) (core.opl2Key & ~0x20));
}

void opl2AfterPatch ( Core&, int )
{
	// Nothing: an OPL2 has no pan, and its nine registers are the whole voice.
}

/** **Which multiplier the patch's note is built on.**

	The OPX has no single pitch register: every slot has its own frequency word and its own
	multiple, and the note the listener hears is the one the *carriers* produce. Two rules decide
	which carrier that is, and `Ymf271Decoder::channelState` already applies both:

	1. the algorithm decides which banks reach the output (`opx::isCarrier`);
	2. of those, the loudest wins - a modulator never sets the pitch.

	So this reads the sync mode, the algorithm and the per-bank total levels back out of the patch
	and returns the same slot's multiple. One is the honest answer when no carrier survives: a
	patch whose carriers are all at maximum attenuation has no pitch to be wrong about.
*/
int opxCarrierMultiple (const chips::VoicePatch& patch)
{
	int sync = 0;
	int algorithm = 0;
	bool haveAlgorithm = false;
	bool present[opx::kBanks] = { false, false, false, false };
	uint8_t tl[opx::kBanks] = { 0x7F, 0x7F, 0x7F, 0x7F };
	uint8_t multiple[opx::kBanks] = { 1, 1, 1, 1 };

	for (const auto& reg : patch.regs)
	{
		const int regPort = (int) ((reg.first >> 8) & 0x07);
		const int number = (int) ((reg.first >> 4) & 0x0F);
		const int value = (int) (reg.second & 0xFF);

		if (regPort == 6)
		{
			sync = value & 0x03;
			continue;
		}

		if (regPort >= opx::kBanks)
		{
			continue;
		}

		present[regPort] = true;

		if (number == 0xC && ! haveAlgorithm)
		{
			algorithm = value & 0x0F;
			haveAlgorithm = true;
		}
		else if (number == 0x4)
		{
			tl[regPort] = (uint8_t) (value & 0x7F);
		}
		else if (number == 0x3)
		{
			multiple[regPort] = (uint8_t) (value & 0x0F);
		}
	}

	const int banks = (sync == 2) ? 3 : opx::kBanks;

	int bestBank = -1;
	int bestLevel = 0x80;

	for (int bank = 0; bank < banks; ++bank)
	{
		// **Only the banks the patch actually carries.** A sync-1 pair is two banks, and the other
		// pair's banks are not in this patch at all - reading their defaults would pick a carrier
		// that is not there.
		if (! present[bank])
		{
			continue;
		}

		if (! opx::isCarrier (sync, algorithm, bank))
		{
			continue;
		}

		if (tl[bank] < bestLevel)
		{
			bestLevel = tl[bank];
			bestBank = bank;
		}
	}

	if (bestBank < 0)
	{
		return 1;
	}

	return multiple[bestBank];
}

/** **The OPX has nothing to configure before its registers.** Its group mode - four operators, two
	pairs, three plus a PCM slot, four samples - is part of the patch itself, and it has to be the
	*first* register written because the core copies the synced registers only once it knows the
	mode. Doing it here as well would give one fact two writers, and the one here would lose to the
	patch's.
*/
void opxInit ( Core&, int, chips::ChipModel )
{
}

/** **The OPX's pitch is the patch's own multiple**, so `noteOn` solves for the f-number that plays
	`hz` *with the carrier's multiplier* rather than with a fixed one. The multiplier arrives from
	`load`, which read it off the patch - the carrier is the loudest of the slots the algorithm
	lets through, the same rule `Ymf271Decoder::channelState` uses to report the note.
*/
void opxNoteOn ( Core& core, int port, int channel, chips::ChipModel model, double hz )
{
	(void) model;

	uint32_t fns = 0;
	int block = 0;

	// **The rate the core actually runs at**, which `load` pins to `clock / 384` - the pitch is
	// `rate * fns * pow * multiple / 2^28`, and this core has no converter to hide a different one.
	opx::frequencyWord (core.rate, hz, core.opxMultiple, fns, block);

	// **0xA before 0x9, for the OPN's reason.** `0x9` latches the whole frequency word: the low
	// eight bits from that write, and the block plus the top four bits from whatever `0xA` last
	// held. Writing 0x9 first keeps the previous note's octave.
	core.write (port, (uint8_t) (0xA0 | channel), (uint8_t) (((block & 0x0F) << 4) | ((fns >> 8) & 0x0F)));
	core.write (port, (uint8_t) (0x90 | channel), (uint8_t) (fns & 0xFF));

	// **The key bank, which `load` found as the lowest port the patch writes.** Sync 0 and 2 key
	// from bank 0 and the core copies it to the other operators; sync 1 has a key bank per pair, so
	// pair B's patch opens with bank 1 and its key has to land there - bank 0 would key the other
	// voice.
	core.write (port, (uint8_t) (0x00 | channel), 0x01);
}

void opxNoteOff ( Core& core, int port, int channel )
{
	// The pair's own key bank, which is where the note was started: in sync 0 the synced key
	// register reaches all four banks from bank 0, in sync 1 each pair has its own.
	core.write (port, (uint8_t) (0x00 | channel), 0x00);
}

void opxAfterPatch ( Core&, int )
{
	// Nothing: the OPX's output levels travel in the patch (`0xD`/`0xE`), not in a pan register.
}

constexpr Dialect kOpnDialect { 0x03, &opnInit, &opnNoteOn, &opnNoteOff, &opnAfterPatch };
constexpr Dialect kOpmDialect { 0x07, &opmInit, &opmNoteOn, &opmNoteOff, &opmAfterPatch };
constexpr Dialect kOpxDialect { 0x0F, &opxInit, &opxNoteOn, &opxNoteOff, &opxAfterPatch };

/** **The OPLL's rhythm section: a trigger bit, not a frequency.**

	`0x0E` bit 5 turns rhythm mode on and bits 4-0 are BD, SD, TOM, CYM and HH; a rising edge starts
	the hit and the chip ends it by itself, so there is no pitch to write and no release to ask for.
	The trigger to pulse arrives in `Core::rhythmTrigger`, put there by `load`.
*/
void opllRhythmInit ( Core& core, int, chips::ChipModel )
{
	core.write (0, 0x0E, 0x20);		// rhythm mode on, nothing triggered
}

void opllRhythmNoteOn ( Core& core, int port, int channel, chips::ChipModel model, double )
{
	(void) port;
	(void) channel;
	(void) model;

	core.write (0, 0x0E, (uint8_t) (0x20 | core.rhythmTrigger));
}

void opllRhythmNoteOff ( Core& core, int port, int channel )
{
	(void) port;
	(void) channel;

	core.write (0, 0x0E, 0x20);		// drop the trigger; the voice is already decaying
}

constexpr Dialect kOpllRhythmDialect { 0x0F, &opllRhythmInit, &opllRhythmNoteOn,
									   &opllRhythmNoteOff, &opllAfterPatch };

/** **The OPL2 family's rhythm section: the same five trigger bits at `0xBD`.**

	Bit 5 turns rhythm mode on, bits 4-0 are BD, SD, TOM, CYM and HH. Unlike the OPLL there is no ROM
	preset behind them: each drum is the borrowed channels' own operator registers, which the patch
	carries.
*/
void opl2RhythmInit ( Core& core, int, chips::ChipModel )
{
	core.write (0, 0xBD, 0x20);
}

void opl2RhythmNoteOn ( Core& core, int port, int channel, chips::ChipModel model, double )
{
	(void) port;
	(void) channel;
	(void) model;

	core.write (0, 0xBD, (uint8_t) (0x20 | core.rhythmTrigger));
}

void opl2RhythmNoteOff ( Core& core, int port, int channel )
{
	(void) port;
	(void) channel;

	core.write (0, 0xBD, 0x20);
}

constexpr Dialect kOpl2RhythmDialect { 0x1F, &opl2RhythmInit, &opl2RhythmNoteOn,
									   &opl2RhythmNoteOff, &opl2AfterPatch };

// Channel 0, and the low nibble of `0x20` / `0x40` / `0x60` / `0x80` is zero for it, so any of the
// nine registers can answer which channel this patch is for.
constexpr Dialect kOpl2Dialect { 0x1F, &opl2Init, &opl2NoteOn, &opl2NoteOff, &opl2AfterPatch };

// The channel is the low nibble of `0x30 + ch` (or of `0x00`, the user patch's first register, which
// is also channel 0 - see `OplDecoder::capturePatch` for why an OPLL patch is always channel 0).
constexpr Dialect kOpllDialect { 0x0F, &oplInit, &opllNoteOn, &opllNoteOff, &opllAfterPatch };

FmVoiceDriver::FmVoiceDriver (bool exportQualityToUse, double exportRateToUse)
	: exportQuality (exportQualityToUse), exportRate (exportRateToUse)
{
}

FmVoiceDriver::~FmVoiceDriver () = default;

std::unique_ptr<playback::IVoiceDriver> makeFmVoiceDriver (bool exportQuality, double exportRate)
{
	return std::make_unique<FmVoiceDriver> (exportQuality, exportRate);
}

bool FmVoiceDriver::startCore (chips::ChipModel model, double rate)
{
	core = std::make_unique<Core> (rate, model);
	loadedRate = rate;
	loadedModel = model;

	return core != nullptr && core->ready;
}

bool FmVoiceDriver::load (const chips::VoicePatch& patch)
{
	if (patch.regs.empty ())
	{
		return false;
	}

	// Rebuild only when the chip changes. A driver serving six channels of one YM2612 keeps one
	// core; a backend with an OPN and an OPM rebuilds when the patch names a different chip.
	// **The rate is part of "the same chip".** A panel opened after an export would otherwise keep
	// the export's core, because the model had not changed - and every drawn note would be the wrong
	// size.
	//
	// **An export runs at the rate the file will be written at**, not at the chip's own rate. The
	// player does exactly the same thing - it starts every core at the host's rate - and the reason
	// is that resampling afterwards is a step nobody needs: the core times itself from `freqbase`, so
	// the pitch and the timbre are the same at any rate, and only the top of the spectrum moves.
	//
	// **The OPX is the exception, and it is a different shape of core.** It has no `freqbase` and no
	// rate converter: `ymf271_update` advances one phase step per sample, and its own LFO divides by
	// 44 100 in so many words (`ymf271.c:623`). Asked for 8 kHz it would therefore play five and a
	// half times low with an envelope five and a half times too fast - both wrong, neither audible
	// as an error. So it runs at `clock / 384` whatever the caller wants, reports that rate, and
	// lets the panel and `WaveExport`'s low-pass do the conversion, which is the same arrangement
	// `LibvgmTrackPlayer::renderNoteAt` already makes for the OPM and the OPLL.
	const double wantedRate = isOpx (patch.model)
								  ? chips::noteRateFor (patch.model)
								  : exportQuality
								  ? (exportRate > 0.0 ? exportRate : chips::noteRateFor (patch.model))
								  : chips::kVisualNoteRate;

	// A tolerance rather than `!=`, matching the check that decides whether to rebuild the export
	// core in `LibvgmTrackPlayer`: the two rates are built from the same expression here, but a
	// setting that arrives through `std::lround` need not compare exactly to its own source.
	if (core == nullptr || ! core->ready || loadedModel != patch.model
		|| std::abs (loadedRate - wantedRate) > 0.5)
	{
		if (! startCore (patch.model, wantedRate))
		{
			return false;
		}
	}

	// **The dialect follows the model, and it decides the channel mask too.** The channel is the low
	// bits of the addresses the patch came back with; the port is in bit 8 - see VoicePatch.h. The
	// OPN's operator stride is four, so its channel is two bits; the OPM's is eight, so it is three.
	// **A one-shot carries its own dialect**, because its note-on is a trigger bit rather than a
	// frequency: the OPL family's rhythm voices have no pitch at all.
	loadedOneShot = patch.oneShot;
	loadedTrim = patch.oneShot ? patch.trim : 1.0f;
	core->rhythmTrigger = patch.triggerMask;

	dialect = (patch.oneShot && isOpll (patch.model))  ? &kOpllRhythmDialect
			  : (patch.oneShot && isOpl2 (patch.model)) ? &kOpl2RhythmDialect
			  : isOpm (patch.model)						? &kOpmDialect
			  : isOpx (patch.model)						? &kOpxDialect
			  : isOpll (patch.model)					? &kOpllDialect
			  // **The OPL3 keys a channel exactly the way the OPL2 does** - `0xA0` then `0xB0`, key
			  // in bit 5 - and a patch is always rendered on channel 0 of port 0, so the OPL2 dialect
			  // is the right one. What differs is inside the patch (the `0xE0` waveforms) and in which
			  // registers the decoder hands over, not in how a note starts.
			  : (isOpl2 (patch.model) || isOpl3 (patch.model)) ? &kOpl2Dialect
														: &kOpnDialect;

	channelInPort = (int) (patch.regs.front ().first & dialect->channelMask);

	// **The port a patch keys on is the lowest one it writes.** Two chips have two banks, so "first
	// or second" was enough for them; the OPX writes four operator banks, a PCM file and a timer
	// file, and its patch opens with the timer file's sync byte - a port that cannot key anything.
	// The bank the core copies the synced registers from is the lowest FM bank, and every patch
	// includes it.
	port = 0x07;
	for (const auto& reg : patch.regs)
	{
		port = std::min (port, (reg.first >> 8) & 0x07);
	}

	// **Start from silence, not from whatever the last channel left.** The core is shared, and the
	// previous channel is still releasing when this patch arrives.
	core->reset ();

	dialect->init (*core, channelInPort, patch.model);

	core->opxMultiple = opxCarrierMultiple (patch);

	for (const auto& reg : patch.regs)
	{
		// **The port is per register, not per patch.** A patch is mostly one bank, but `0x104` and
		// `0x105` live above it - and writing those to port 0 sends bank-0 `0x04`/`0x05`, which the
		// chip drops. Measured: a 4-op patch rendered **identically** to the same operators taken two
		// at a time, because the pairing never reached the core.
		//
		// Three bits, not one: the OPX's banks are 0-3 and its timer file is 6.
		const int registerPort = (int) ((reg.first >> 8) & 0x07);

		core->write (registerPort, (uint8_t) (reg.first & 0xFF), (uint8_t) reg.second);
	}

	// The OPM's pan has to come after the patch, which carries `0x20|ch` with the song's value.
	dialect->afterPatch (*core, channelInPort);

	return true;
}

void FmVoiceDriver::noteOn (double hz)
{
	// **A one-shot has no frequency to check.** Its note-on is the trigger bit the patch carried, so
	// the guard on `hz` belongs to the pitched voices only.
	if (core == nullptr || ! core->ready || (hz <= 0.0 && ! loadedOneShot))
	{
		return;
	}

	// **The family does the pitch and the key**, in one run because the order matters: the OPN has to
	// write 0xA4 before 0xA0 for the f-number to latch, and the OPM writes KC/KF and then the one key
	// register the chip has. Both are in `FmVoiceDriver.cpp`'s anonymous namespace, beside `Core`.
	dialect->noteOn (*core, port, channelInPort, loadedModel, hz);
}

void FmVoiceDriver::noteOff (void)
{
	if (core == nullptr || ! core->ready)
	{
		return;
	}

	dialect->noteOff (*core, port, channelInPort);
}

void FmVoiceDriver::render (float* out, int frames)
{
	if (core == nullptr || ! core->ready || out == nullptr || frames <= 0)
	{
		return;
	}

	// Two scratch channels, pooled per call rather than per sample: `Update` fills both, and a voice
	// that a song panned to one side would otherwise halve in level when mixed down.
	static thread_local std::vector<DEV_SMPL> left;
	static thread_local std::vector<DEV_SMPL> right;

	// **Scaled by what this chip actually accumulates, not by sixteen bits.** `fmopn` reaches
	// ±0x8000 on the three-channel and six-channel parts but only ±0x2000 on the OPN2 - measured as
	// `peak 0.250` for a YM2612 at the old `1/32768`, against `0.997` for a YM2608. Dividing every
	// model by the same constant therefore did two things to the YM2612 at once: it made an export
	// 12 dB quiet, and it left `noteWave`'s quantiser working at a step four times the core's own
	// LSB - so the quantisation noise sat 12 dB higher relative to the signal than it should.
	// The upper bound is 24, not 16, because one chip needs more than sixteen - see `fmOutputBits`.
	const int bits = noteWidth ();

	// **A one-shot brings its own trim.** The rhythm slots sum more than one operator, so a drum hit
	// at the same register scale is several times a melodic voice; `VoicePatch::trim` is where that
	// measured ratio lives, and it is one for everything that is not a drum.
	const double scale = (1.0 / (double) (1 << (std::clamp (bits, 2, 24) - 1)))
						 * (double) (loadedOneShot ? loadedTrim : 1.0f);

	if ((int) left.size () < kBlock)
	{
		left.resize ((size_t) kBlock);
		right.resize ((size_t) kBlock);
	}

	int done = 0;

	while (done < frames)
	{
		const int count = std::min (kBlock, frames - done);
		DEV_SMPL* outputs[2] = { left.data (), right.data () };
		core->info.devDef->Update (core->info.dataPtr, (uint32_t) count, outputs);

		for (int i = 0; i < count; ++i)
		{
			const double value = ((double) left[(size_t) i] + (double) right[(size_t) i]) * 0.5;
			out[done + i] = (float) (value * scale);
		}

		done += count;
	}
}

double FmVoiceDriver::rate (void) const
{
	if (core != nullptr)
	{
		return core->rate;
	}

	return chips::noteRateFor (loadedModel);
	}

	int FmVoiceDriver::noteWidth (void) const
	{
	// From the model the core is running, which `load` keeps equal to the last patch's - the same
	// value `render` scales by, so a caller that quantises with it cannot disagree about the width.
	return chips::fmOutputBits (loadedModel);
	}

	} // namespace toybox::backends::libvgm