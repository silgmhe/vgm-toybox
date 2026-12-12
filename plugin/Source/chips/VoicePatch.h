#pragma once

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace toybox::chips
{

/** Which chip a voice belongs to.

	**Its own enum, not libvgm's `DEVID_*`.** Those name a device *instance* inside one backend, and
	a chip that arrives from an NSF file has no such handle at all. This is the model - "what is
	this sound made by" - which both backends can answer, and which a saved patch can carry.
*/
enum class ChipModel : uint8_t
{
	unknown = 0,
	ym2203,		// OPN, three FM channels and an SSG
	ym2612,		// OPN2, six FM channels and a DAC
	ym2608,		// OPNA, the PC-98 part
	ym2610,		// OPNB, the Neo Geo part
	ym2151,		// OPM, eight four-operator channels with a different envelope layout
	ym2413,		// OPLL, nine two-operator channels whose voice is a *preset number*, not registers
	ym3812,		// OPL2, two operators, eight registers per voice
	ymf262,		// OPL3, the same voice twice over: two banks of nine, plus `0xE0` waveforms
	ymf271,		// OPX, four operator banks whose arrangement is the group's sync mode
	vrc7		// the NES expansion chip, an OPL2 relative
};

/** **The registers behind one channel's voice**, as the chip itself addresses them.

	**Offsets are 16 bits because the chip has two ports.** The OPN's second port carries channels
	3-5, and its registers are written with the port in bit 8. An 8-bit offset would make channel 4
	indistinguishable from channel 0 - the low two bits of both are zero - which is a patch that
	loads somewhere else.

	`(offset, value)` pairs rather than a struct of named fields, and that is deliberate:

	- it is what a replayer needs: `load()` writes them back in order, with no encoding step in
	  between;
	- it assumes no layout - the YM2612's patch is 31 bytes over four operators, the VRC7's is 8
	  over two, and one array holds either;
	- a struct of named fields would have to be turned *back* into register writes before anything
	  could be played, and that encoder would be a second authority over the same numbers. That is
	  the shape this project has already paid for twice (`tableWave`, the SSG's channel count).

	The offsets are the chip's own (0x30..0xB0 for the OPN family), so an empty `regs` and a
	`model` of `unknown` are the two ways of saying "no patch". A decoder that cannot serialise
	its voice says so by returning false from `capturePatch()` rather than inventing one.
*/
/** **The rate a *picture* of a note is sampled at.**

	Low on purpose: the row is about ninety pixels wide, and 1.6 seconds at 8 kHz is already more
	points than that width can show. It lives here rather than beside the renderer because
	`playback/` may not include an engine header - the build enforces that.

	**Export does not use this.** A dragged file keeps the chip's own rate, because above 4 kHz the
	corners of a waveform are what make its timbre recognisable - see `chips::noteRateFor`.

	**The two were one constant until this rename**, and that is why the name matters: "the rate of
	a note" read as if it applied to both, so when a YM2151 stutter forced the visual rate down the
	export came down with it - seven times too fast, and no test looked at the file's header.
*/
constexpr double kVisualNoteRate = 8000.0;

/** **A note rendered for export: the samples and the rate they are at.**

	The rate travels with the samples because they are one fact. Keeping them apart is what let a
	YM2151 export declare 55 930 over samples made at 8 000 - seven times too fast, and invisible to
	every test that only looked at the length of the vector.

	Here rather than beside `ITrackPlayer`, because `backends/nsf/NsfPlayer.h` renders notes too and
	may not include a JUCE-bearing header. This struct is standard library only.
*/
struct RenderedNote
{
	std::shared_ptr<const std::vector<float>> wave;
	double rate = 0.0;
};

/** **How long a rendered note is, and whether it is normalised**, read once where the settings
	live and handed to whoever renders.

	**Read on the message thread, not where the render happens.** `renderNoteAt` runs on the export
	pool or on a drag, and reading `SettingsStore` there is a second source of the same three values
	- the same shape this project has paid for more than once. It is also a read of a file-backed
	`PropertiesFile` from a worker while the message thread may be writing one.
*/
struct NoteRenderShape
{
	double sustainSeconds = 0.0;
	double releaseSeconds = 0.0;
	bool normalise = false;

	/** **The rate the file will be written at**, or 0 to render at the chip's own rate.

		An export renders at this rate rather than resampling down to it afterwards. The player starts
		every core at the host's rate for the same reason: the core times itself from `freqbase`, so
		pitch and timbre are unchanged, while resampling costs the top of the spectrum and adds the
		step that `heldAt` would otherwise have to paper over.
	*/
	double rate = 0.0;
};

/** The two stages of a rendered note, in seconds. Both are settings; these are the fallbacks.

	They are separate because they answer different questions. The sustain is how long the sound is
	held before the key comes up - a choice, since the chip's "S" is a level and it decays through
	it rather than holding. The release is the tail after the key, which the patch does define, but
	its rate code reaches four minutes at RR = 1, so the length is capped here rather than read.
*/
constexpr double kDefaultSustainSeconds = 1.5;
constexpr double kDefaultReleaseSeconds = 0.1;

/** **How many bits of magnitude a chip's FM core actually produces.**

	Not the DAC's width. An eight-bit converter fed by a fourteen-bit sum still leaves all fourteen
	bits in `DEV_SMPL`, and quantising to the converter discards detail the emulator produces - a
	different sound, not a more authentic one.

	**Every figure here is measured, and four of them differ from what the first version assumed.**
	Each core was rendered at `normalise = false` and its peak compared against full scale: a value
	one bit too wide costs 6 dB of level *and* moves the quantiser off the core's own LSB, and neither
	shows up in a test that only counts samples.

	| model | peak when declared sixteen | measured width |
	|---|---|---|
	| YM2612 | 0.250 | 14 |
	| YM2203 / YM2608 | 0.997 | 16 |
	| YM2610 (MAME core) | - | 15, by ear |
	| YM2151 | 0.249 | 14 |

	Adding a chip means measuring it, not copying its neighbour: the two six-channel OPNs do not even
	share a core, and one needed a width the other did not.
*/
constexpr int fmOutputBits (ChipModel model)
{
	switch (model)
	{
	// **Fourteen for both four-operator-with-own-core parts, sixteen for the two that share fmopn.**
	// Measured, not assumed: a YM2612 peaks at ±0x2000 and a YM2151 at ±0x2000, while a YM2203 and a
	// YM2608 reach ±0x8000. Saying fourteen for all of them made the YM2612's exports 12 dB quiet and
	// shifted its quantiser off the core's own LSB.
	case ChipModel::ym2612:		return 14;

	case ChipModel::ym2608:
	case ChipModel::ym2203:		return 16;

	// **Fifteen, and it is the one value here that a fixture cannot check.** The YM2610's only core is
	// the MAME one, which renders `peak 0.000` from a standalone `SndEmu_Start` even with silent PCM
	// banks attached through `rwFuncs` - so its width was settled by comparing an export against
	// playback, where sixteen was audibly quiet and fifteen matches.
	//
	// **Two sibling parts, two different widths, and that is not a mistake**: `sndDev_YM2610` declares
	// only the MAME core while the YM2608 gets fmopn, and the two do not accumulate to the same scale.
	// Whoever adds a part here should measure it, not copy its neighbour's number.
	case ChipModel::ym2610:		return 15;

	// **Fourteen for the OPM too, measured the same way as the OPN2.** `nukedopm` reaches ±0x2000,
	// so a declared sixteen left every YM2151 export at a quarter of the chip's level - `peak
	// 0.249` against a real full scale. Same failure as the YM2612's, same fix.
	case ChipModel::ym2151:		return 14;

	// **Twelve for the OPLL, measured off `emu2413` with its own user voice at total level zero.**
	// Its mixer sums fourteen channel buffers with no shift and one voice reaches about ±2048, so a
	// declared sixteen left every YM2413 export at a sixteenth of the chip's level - worse than the
	// quarter the YM2612 had, and the same class of mistake.
	case ChipModel::ym2413:		return 12;

	// **Sixteen for the OPL2, because that is the scale the mixer uses, and the export is now
	// required to sound like the mixer.**
	//
	// Two conventions live in this table and they disagree. "The chip's DAC full scale" (13 here:
	// one voice at total level zero peaks at `0x0FFE`) makes a stem fill the range, and it is what
	// the entries below were written for. But libvgm presents the same device as int16 (`1/32768`),
	// and its **nine-voice mix** is what fills that range - so a single voice sits at about a ninth
	// of it. Measured against the app on `ym3812/02`: a track renders at `rms 0.069`, while a
	// thirteen-bit export of the same voice is `rms 0.15-0.20`, two to three times louder.
	//
	// Sixteen puts an exported note at `peak 0.125` for its loudest patch - `rms ~0.05` for a real
	// one - which is where the timeline plays it. **An export is a stem, and a stem is at the level
	// the mix gives it.**
	case ChipModel::ym3812:		return 16;

	// **Sixteen for the OPL3 as well, and for the same reason rather than by copying.** Measured on
	// `nukedopl3` with both operators at total level zero: the loudest of the four feedback/connection
	// corners peaks at `0.1182` on this scale, against the YM3812's `0.125` - the two cores present a
	// single voice at the same place in int16, so a stem pasted back into the mix lands where the
	// other one does. Thirteen would be this chip's own DAC full scale and, exactly as on the OPL2,
	// eight times too loud for a stem.
	case ChipModel::ymf262:		return 16;

	// **Fourteen for the OPX, measured on the core.** One four-operator group with its carrier at
	// total level zero peaks at `±0x2000` - `peak 0.250` when sixteen was declared - which is the
	// same accumulation as the YM2151 and the YM2612 rather than the OPL2's int16 mix.
	case ChipModel::ymf271:		return 14;

	// **The VRC7 is still sixteen, and has not been measured.** Its notes are rendered by
	// `Vrc7VoiceDriver`, not by this table's core, so it needs its own fixture.
	case ChipModel::vrc7:		return 16;

	case ChipModel::unknown:	break;
	}

	// Same rule as `noteRateFor` below: this is `unknown`'s answer, not a guess for a chip that has
	// no case. Sixteen is what the OPL and OPM cores accumulate, so an unfilled model silently reads
	// as "wide" and its quantisation would be wrong by up to four bits.
	return 16;
}

/** **The OPX's nominal clock, named once.**

	Three things need it and all three are in this repository's own code: the model's rate below
	(`/ 384`), the decoder's default clock and its `ChipRequirements`, and the driver's `clockFor`.
	Four literals would agree only until someone corrected one of them - and the symptom would be a
	note whose pitch and whose length disagree, which reads as two separate bugs.
*/
inline constexpr uint32_t kOpxClock = 16934400;

/** **The OPX divides that clock by this** (`ymf271.c:1868`). Named beside the clock because the two
	only mean something together: the core has no rate converter, so this ratio *is* the rate. */
inline constexpr double kOpxRateDivisor = 384.0;

/** **The rate a chip's FM channels actually produce samples at.**

	`clock / 144` for the OPN family, straight out of `ym2612.c` (`Rate = Clock / 144`, with the 144
	being 12 * prescale-6 * 2). Rendering slower than this and holding the samples back up to the
	export rate is what gives a dragged file its wide horizontal steps - a real property of a real
	chip, but not the one an eight-bit converter has.

	The figures are the nominal clock divided by its divider; a song may name a different clock, and
	the core is started with whatever the patch's chip is normally clocked at.
*/
constexpr double noteRateFor (ChipModel model)
{
	switch (model)
	{
	case ChipModel::ym2612:		return 7670453.0 / 144.0;		// 53 267 Hz, the Mega Drive
	case ChipModel::ym2203:		return 3993600.0 / 144.0;		// 27 733 Hz, the three-channel OPN
	case ChipModel::ym2608:
	case ChipModel::ym2610:		return 8000000.0 / 144.0;		// 55 556 Hz
	case ChipModel::ym2151:		return 3579545.0 / 64.0;		// 55 930 Hz
	// **The OPLL and the OPL2 divide the same nominal clock by 72**, and both cores generate at that
	// rate when they are asked for it - `emu2413.c` starts at `clock / 72` (`:1563`).
	case ChipModel::ym2413:
	case ChipModel::ym3812:		return 3579545.0 / 72.0;		// 49 716 Hz

	// **The OPL3 runs at `clock / 288`**: the same 3.58 MHz crystal but four times the internal
	// resolution per output sample, which is why its rhythm and waveform logic could be added without
	// raising the output rate. A 14.3 MHz YMF262 therefore lands on the same 49 716 Hz as the OPL2.
	case ChipModel::ymf262:		return 14318180.0 / 288.0;

	// **The OPX runs at `clock / 384`** (`ymf271.c:1868`), which on its usual 16.9344 MHz is exactly
	// 44 100 Hz - the rate the panel draws at.
	case ChipModel::ymf271:		return (double) kOpxClock / kOpxRateDivisor;

	case ChipModel::vrc7:
	case ChipModel::unknown:	break;
	}

	// **The OPN's figure is for `unknown`, not for "a chip nobody filled in yet".** A model added to
	// the enum without a case here lands on this number, which is plausible enough to survive review
	// and wrong for anything that is not an OPN. `ymf271` used to be the example of that state; it
	// has a case above now that `Ymf271Decoder` produces patches - see
	// `docs/issue/2026-11-22-the-drag-that-kept-the-panels-shape.md` §5 for why the default is
	// still a trap.
	return 7670453.0 / 144.0;
}

struct VoicePatch
{
	ChipModel model = ChipModel::unknown;
	std::vector<std::pair<uint16_t, uint16_t>> regs;

	/** **A one-shot voice has no pitch.** The OPL family's rhythm section is triggered by a bit in a
		control register rather than by a frequency, so the driver must not try to key it with `hz`.

		`triggerMask` is that bit (OPLL: `0x0E` bits 4-0 for BD, SD, TOM, CYM, HH). `lengthSeconds`
		is how long the hit is rendered, because the chip ends it by itself - there is no release to
		ask for.

		With `oneShot` set, the `regs` are the rhythm parameters (`0x16-0x18`, `0x26-0x28`,
		`0x36-0x38` on an OPLL) and `trim` scales the result: a drum hit is several times louder than
		a melodic voice at the same register scale, measured rather than assumed.
	*/
	bool oneShot = false;
	uint8_t triggerMask = 0;
	double lengthSeconds = 0.30;
	float trim = 1.0f;
};

} // namespace toybox::chips
