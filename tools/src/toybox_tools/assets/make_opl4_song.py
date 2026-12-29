"""Generates opl4.vgm: two seconds of YMF278B (OPL4) FM, one note on each of the two OPL3 banks,
so the end-to-end check (vgm_mixer_test) has a real file for the 0xD0 command path.

    uv run --project tools toybox-assets opl4
    build/plugin/vgm_mixer_test opl4.vgm 2 44100 --notes

Expect: A4 (69) on YMF278B channel 0 from 0.00 s to 0.50 s and A4 on channel 9 (the second bank,
reached through port 1) from 1.00 s to 1.50 s. Both keys sit on block 4, FNUM 0x246:
582 * (33868800 * 8 / 19) / 288 / 2^16 = 439.7 Hz, which rounds to A4. The FM clock is the header
clock times 8/19 because the OPL4 drives its OPL3 at that rate (libvgm's init_opl3_devinfo).
The header layout follows the VGM offsets libvgm reads (libs/libvgm/player/vgmplayer.cpp,
_CHIPCLK_OFS): YMF278B clock at 0x60, data offset at 0x34.
"""

from __future__ import annotations

from .common import Writer


def _add_opl4(song: Writer, port: int, register: int, value: int) -> None:
    song.u8(0xD0)
    song.u8(port)
    song.u8(register)
    song.u8(value)


def _add_wait(song: Writer, samples: int) -> None:
    song.u8(0x61)
    song.u16(samples)


def _add_patch(song: Writer, port: int) -> None:
    # one 2-operator patch: both operators full volume, fastest attack, op2 carrier
    _add_opl4(song, port, 0x20, 0x21)           # op1: multiplier 1
    _add_opl4(song, port, 0x23, 0x21)           # op2: multiplier 1
    _add_opl4(song, port, 0x40, 0x00)           # op1: no attenuation
    _add_opl4(song, port, 0x43, 0x00)           # op2: no attenuation
    _add_opl4(song, port, 0x60, 0xF0)           # op1: instant attack, fast decay
    _add_opl4(song, port, 0x63, 0xF0)           # op2
    _add_opl4(song, port, 0x80, 0x00)           # op1: no sustain, no release
    _add_opl4(song, port, 0x83, 0x00)           # op2
    _add_opl4(song, port, 0xC0, 0x00)           # FM connection, no feedback
    _add_opl4(song, port, 0xA0, 0x46)           # FNUM 0x246, low byte
    _add_opl4(song, port, 0xB0, 0x32)           # key on, block 4, FNUM high 0x02


def generate() -> dict[str, bytes]:
    rate = 44100
    total_samples = rate * 2

    song = Writer()

    # --- header -------------------------------------------------------------------------------
    song.ascii("Vgm ")                          # 0x00
    song.u32(0)                                 # 0x04 EOF offset, patched at the end
    song.u32(0x171)                             # 0x08 version 1.71
    song.u32(0)                                 # 0x0C SN76489 clock
    for _ in range(0x08):
        song.u8(0)                              # 0x10 YM2413, Game Gear PSG
    song.u32(total_samples)                     # 0x18 total samples
    song.u32(0)                                 # 0x1C loop offset (0 = no loop)
    song.u32(0)                                 # 0x20 loop samples
    song.u32(rate)                              # 0x24 rate
    for _ in range(0x08):
        song.u8(0)                              # 0x28 SN76489 flags, YM2612
    song.u32(0)                                 # 0x30 YM2151 clock
    song.u32(0xC4)                              # 0x34 data offset, relative to 0x34 -> data starts at 0xF8
    for _ in range(0x28):
        song.u8(0)                              # 0x38 Sega PCM .. 0x5F YMF271
    song.u32(33868800)                          # 0x60 YMF278B clock
    for _ in range(0x94):
        song.u8(0)                              # 0x64 .. 0xF7 unused clocks

    if len(song) != 0xF8:
        raise ValueError(f"header is {len(song)} bytes, expected 0xF8")

    # --- data ---------------------------------------------------------------------------------
    # one 2-operator patch on bank 0 channel 0
    _add_patch(song, 0x00)

    _add_wait(song, 22050)

    _add_opl4(song, 0x00, 0xB0, 0x12)           # key off

    _add_wait(song, 22050)

    # the second bank is a separate port, not a separate register range
    _add_patch(song, 0x01)

    _add_wait(song, 22050)

    _add_opl4(song, 0x01, 0xB0, 0x12)           # key off

    _add_wait(song, 22050)

    song.u8(0x66)                               # end of sound data
    song.patch_u32(4, len(song) - 4)            # EOF offset

    return {"opl4.vgm": song.data()}
