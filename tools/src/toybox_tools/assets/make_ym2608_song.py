"""Generates ym2608.vgm: two seconds of a YM2608 whose *only* sound is the SSG.

Why it exists: the SSG is a linked device behind the OPN chips, and a mute mask written for the
parent's channel numbers lands on the SSG's own three channels - so an FM track used to carry an
SSG voice (see docs/memo/2026-10-25-linked-devices-and-channel-numbering.md). A file whose FM half
is silent, and whose SSG is loud, turns that into a number: with correct isolation every FM track
renders nothing, and before the fix tracks 0-2 each rendered one SSG channel.

    uv run --project tools toybox-assets ym2608
    ..\\..\\..\\build\\plugin\\vgm_mixer_test.exe ym2608.vgm 2 44100 --tracks
"""

from __future__ import annotations

from .common import Writer


def generate() -> dict[str, bytes]:
    clock = 8000000
    rate = 44100
    total_samples = rate * 2

    vgm = Writer()

    def add_wait(samples: int) -> None:
        vgm.u8(0x61)
        vgm.u16(samples)

    # A 0x61 wait carries 16 bits of samples; a two-second gap needs more than one.
    def add_wait_long(samples: int) -> None:
        while samples > 65535:
            add_wait(65535)
            samples -= 65535
        if samples > 0:
            add_wait(samples)

    # YM2608 port 0 (0x56) carries the SSG registers 0x00..0x0F; port 1 (0x57) the FM half.
    def add_ssg(addr: int, value: int) -> None:
        vgm.u8(0x56)
        vgm.u8(addr)
        vgm.u8(value)

    # --- header, VGM 1.71, 0xF8 bytes, YM2608 clock at 0x48 ------------------------------------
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
    vgm.u32(clock)                     # 0x48 YM2608 clock
    for _ in range(0x6C):
        vgm.u8(0)                      # 0x4C .. 0xB7 the remaining clocks
    vgm.u32(0)                         # 0xB8 (unused by this file)
    for _ in range(0x3C):
        vgm.u8(0)                      # 0xBC .. data offset

    if len(vgm) != 0xF8:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0xF8")

    # --- the three SSG voices ------------------------------------------------------------------
    # period = clock / (16 * frequency): A4 440 Hz = 1136 = 0x0470, C5 523 Hz = 956 = 0x03BC,
    # E5 659 Hz = 759 = 0x02F7. Low byte first, then the high nibble.
    add_ssg(0x00, 0x70)
    add_ssg(0x01, 0x04)                # channel A
    add_ssg(0x02, 0xBC)
    add_ssg(0x03, 0x03)                # channel B
    add_ssg(0x04, 0xF7)
    add_ssg(0x05, 0x02)                # channel C

    # 0x07: the mixer. Bits 0-2 enable the three tone generators, bits 3-5 the noise ones; 0x38 is
    # "three tones, no noise", which keeps one voice per channel.
    add_ssg(0x07, 0x38)

    # 0x08..0x0A: the amplitudes, 0x0F being full scale.
    add_ssg(0x08, 0x0F)
    add_ssg(0x09, 0x0F)
    add_ssg(0x0A, 0x0F)

    add_wait_long(total_samples - 1600)
    add_ssg(0x08, 0x00)                # channel A off, so the last block is not all three
    add_wait_long(1600)

    vgm.u8(0x66)

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"ym2608.vgm": vgm.data()}
