"""Generates ym2610.vgm: two seconds of a YM2610 (OPNB) with one FM voice per half second, the
ADPCM-A channels and the Delta-T channel on top.

The YM2610 has no chips/ decoder: its FM half is the same OPN register set as the YM2203 (which
writeFm already handles), and the percussion is a register-to-one-shot mapping, so the code sits
in MidiSequenceBuilder::writeYm2610 next to the YM2608. This asset is what proves that path end
to end - the register writes, the 13 tracks, the ones the non-B variant cannot play and the
ADPCM triggers - without which only the hand-run mixer test would ever see it.

    uv run --project tools toybox-assets ym2610
    ..\\..\\..\\build\\plugin\\vgm_mixer_test.exe ym2610.vgm 2 44100 --notes

Expect five tracks with notes and eight without:
  * track 1  FM 2  A4 (69) at 0.00 s, key off at 0.50 s
  * track 2  FM 3  C5 (72) at 0.50 s, key off at 1.00 s
  * tracks 6 and 7  ADPCM-A 1/2, one C4 each at 1.00 s
  * track 12 ADPCM-B, one C4 at 1.40 s
  * track 4  FM 5  E5 (76) at 1.50 s, key off at 1.80 s
FM 1 (track 0) and FM 4 (track 3) stay silent: the non-B variant has no channel there, which is
why the notes are keyed on 0xF1/0xF2/0xF5/0xF6 (channel bits + the bit-2 group bit) and never on
0xF0/0xF4.

The layout follows the VGM 1.71 header as libvgm parses it (libs/libvgm/player/vgmplayer.cpp,
ParseHeader(): data offset at 0x34 relative to 0x34, YM2610 clock at 0x4C, bit 31 of that clock is
the B flag, no loop).
"""

from __future__ import annotations

from .common import Writer


def generate() -> dict[str, bytes]:
    rate = 44100
    clock = 8000000
    total_samples = rate * 2

    vgm = Writer()

    # --- header, VGM 1.71, 0xF8 bytes, YM2610 clock at 0x4C ------------------------------------
    vgm.ascii("Vgm ")                  # 0x00
    vgm.u32(0)                         # 0x04 EOF offset, patched at the end
    vgm.u32(0x171)                     # 0x08 version
    for _ in range(0x0C):
        vgm.u8(0)                      # 0x0C SN76489 / YM2413 / GD3 offset
    vgm.u32(total_samples)             # 0x18 total samples
    vgm.u32(0)                         # 0x1C loop offset (0 = no loop)
    vgm.u32(0)                         # 0x20 loop samples
    vgm.u32(rate)                      # 0x24 rate
    for _ in range(0x0C):
        vgm.u8(0)                      # 0x28 flags, YM2612 / YM2151 clocks
    vgm.u32(0xC4)                      # 0x34 data offset, relative to 0x34 -> data starts at 0xF8
    for _ in range(0x10):
        vgm.u8(0)                      # 0x38 SegaPCM / SPCM / RF5C68 / YM2203
    vgm.u32(0)                         # 0x48 YM2608 clock (none)
    vgm.u32(clock)                     # 0x4C YM2610 clock, bit 31 clear = the 4-channel non-B variant
    for _ in range(0x6C):
        vgm.u8(0)                      # 0x50 .. 0xBB the remaining clocks
    vgm.u32(0)                         # 0xBC extra header offset (none)
    vgm.u32(0)                         # 0xC0 WonderSwan clock
    for _ in range(0x34):
        vgm.u8(0)                      # 0xC4 .. data offset

    if len(vgm) != 0xF8:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0xF8")

    # --- data ----------------------------------------------------------------------------------
    def add_port0(addr: int, value: int) -> None:
        vgm.u8(0x58)                   # YM2610 #0 port 0
        vgm.u8(addr)
        vgm.u8(value)

    def add_port1(addr: int, value: int) -> None:
        vgm.u8(0x59)                   # YM2610 #0 port 1
        vgm.u8(addr)
        vgm.u8(value)

    def add_wait(samples: int) -> None:
        vgm.u8(0x61)
        vgm.u16(samples)

    # A four-operator patch whose algorithm 7 makes every operator a carrier: TL 0 and the fastest
    # attack, so the channel is audible with nothing but these writes (an OPN powers up at TL 0x7F,
    # which is silence). ch is the channel number inside the port (1..3); port1 is the second
    # register bank, which is where channels 4..6 live.
    def add_fm_patch(ch: int, port1: bool) -> None:
        write = add_port1 if port1 else add_port0
        base = 0x30 + ch
        for slot in (0, 4, 8, 12):
            write(base + slot, 0x01)            # DT / MUL
            write(base + 0x10 + slot, 0x00)     # TL, loudest
            write(base + 0x20 + slot, 0x1F)     # AR, fastest attack
            write(base + 0x30 + slot, 0x00)     # DR
            write(base + 0x40 + slot, 0x00)     # SR
            write(base + 0x50 + slot, 0x0F)     # SL 0, RR 15
            write(base + 0x60 + slot, 0x00)     # SSG-EG
        write(0xB0 + ch, 0x07)                  # FB 0, ALG 7
        write(0xB4 + ch, 0xC0)                  # L + R

    # f = fnum * clock / (144 * 2^(20 - block)), so fnum = f * 144 * 2^(20 - block) / clock.
    # The exponent is 20 - block, not 21: the first version of this script had it one too high and
    # the three FM notes came out an octave sharp (A5/C6/E6) while the comments said A4/C5/E5 - the
    # chip was right and the expectation was wrong.
    def add_fm_pitch(ch: int, port1: bool, fnum: int, block: int) -> None:
        write = add_port1 if port1 else add_port0
        write(0xA0 + ch, fnum & 0xFF)
        write(0xA4 + ch, ((block & 7) << 3) | ((fnum >> 8) & 0x07))

    half = rate / 2
    beat = rate / 10

    # FM channel 2 (track 1): A4 = 440 Hz, fnum 0x207 at block 4
    add_fm_patch(1, False)
    add_fm_pitch(1, False, 0x207, 4)
    add_port0(0x28, 0xF1)              # all four operators on, channel 2

    add_wait(int(half))

    add_port0(0x28, 0x01)              # key off channel 2
    # FM channel 3 (track 2): C5 = 523.3 Hz, fnum 0x269 at block 4
    add_fm_patch(2, False)
    add_fm_pitch(2, False, 0x269, 4)
    add_port0(0x28, 0xF2)

    add_wait(int(half))

    add_port0(0x28, 0x02)              # key off channel 3
    add_port1(0x00, 0x03)              # ADPCM-A: start channels 1 and 2 (tracks 6 and 7)

    add_wait(int(beat * 4))

    add_port1(0x00, 0x80)              # ADPCM-A: stop everything
    # Delta-T: DELTA-N is the pitch register (29 is the set's own rate, A4 for the 16-nibble cycle),
    # 0x1B is the level - a start with either left at zero is silence
    # DELTA-N 8341: (clock/144)/65536 x 8341 = 7,070 nibbles a second, so the 16-nibble tone is A4
    add_port0(0x19, 0x95)
    add_port0(0x1A, 0x20)
    add_port0(0x1B, 0xFF)
    add_port0(0x10, 0x80)              # Delta-T: start (track 12)

    add_wait(int(beat))

    # FM channel 5 (track 4) lives in the second register bank: E5 = 659.3 Hz, fnum 0x30A at block 4
    add_fm_patch(1, True)
    add_fm_pitch(1, True, 0x30A, 4)
    add_port0(0x28, 0xF5)              # channel bits 1, group bit 2 -> FM channel 5

    add_wait(int(beat * 3))

    add_port0(0x28, 0x05)              # key off channel 5

    add_wait(int(beat * 2))

    vgm.u8(0x66)                       # end of sound data

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"ym2610.vgm": vgm.data()}
