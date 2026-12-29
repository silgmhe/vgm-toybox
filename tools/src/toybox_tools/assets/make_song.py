"""Generates minimal.vgm next to this module: six seconds of a 440 Hz SN76489 tone, no loop.

The tests need a song that is *in the repository* - the mixer gate renders one twice, and the
window scripts load one - but a real VGM cannot be committed (copyright, size). So the song is
generated: 431 bytes, public domain by construction, and regenerable if the format ever needs it.

    uv run --project tools toybox-assets song

The layout follows the VGM 1.50 header as libvgm parses it (libs/libvgm/player/vgmplayer.cpp,
ParseHeader(): data offset at 0x34 read relative to 0x34, total samples at 0x18, no loop).
"""

from __future__ import annotations

from .common import Writer


def generate() -> dict[str, bytes]:
    rate = 44100
    seconds = 6
    total_samples = rate * seconds

    vgm = Writer()

    # --- header, VGM 1.50, 0x40 bytes -----------------------------------------------------
    vgm.ascii("Vgm ")                  # 0x00
    vgm.u32(0)                         # 0x04 EOF offset, patched at the end
    vgm.u32(0x150)                     # 0x08 version
    vgm.u32(3579545)                   # 0x0C SN76489 clock
    vgm.u32(0)                         # 0x10 YM2413 clock
    vgm.u32(0)                         # 0x14 GD3 offset
    vgm.u32(total_samples)             # 0x18 total samples
    vgm.u32(0)                         # 0x1C loop offset (0 = no loop)
    vgm.u32(0)                         # 0x20 loop samples
    vgm.u32(rate)                      # 0x24 rate
    for _ in range(12):
        vgm.u8(0)                      # 0x28 SN feedback/shift/flags, YM2612 clock
    vgm.u32(0x0C)                      # 0x34 data offset, relative to 0x34 -> data at 0x40
    for _ in range(8):
        vgm.u8(0)                      # 0x38 reserved

    if len(vgm) != 0x40:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0x40")

    # --- data: one note, then 735-sample waits --------------------------------------------
    def add_write(value: int) -> None:
        vgm.u8(0x50)                   # SN76489 write
        vgm.u8(value)

    add_write(0x8E)    # channel 0, tone, low nibble of N
    add_write(0x0F)    # high 6 bits of N -> N = 0x0FE = 254 -> 3579545 / (32 * 254) = 440 Hz
    add_write(0x90)    # channel 0 attenuation 0 (loudest)

    remaining = total_samples
    while remaining > 0:
        vgm.u8(0x62)   # wait 735 samples
        remaining -= 735

    vgm.u8(0x66)       # end of sound data

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"minimal.vgm": vgm.data()}
