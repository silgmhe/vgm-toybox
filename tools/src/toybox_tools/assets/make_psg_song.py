"""Generates psg.vgm: two seconds of SN76489 + AY-3-8910 + RF5C68, one note per chip family so
the end-to-end check (vgm_mixer_test) has a real file to decode.

    uv run --project tools toybox-assets psg
    build/plugin/vgm_mixer_test psg.vgm 3 44100 --notes

Expect: AY channel A holds A4 (69) from 0.00 s to 0.50 s, SN76489 channel 0 A4 (69) from 0.50 s to
1.50 s, SN76489 noise a drum key at 1.00 s, RF5C68 channel 0 the C4 sample marker at 1.00 s (80 ms).
The header layout follows the VGM 1.71 offsets libvgm reads (libs/libvgm/player/vgmplayer.cpp,
ParseHeader(): SN76489 clock at 0x0C, RF5C68 at 0x60, AY8910 at 0x74, data offset at 0x34).
"""

from __future__ import annotations

from .common import Writer


def _add_sn(song: Writer, value: int) -> None:
    song.u8(0x50)
    song.u8(value)


def _add_ay(song: Writer, register: int, value: int) -> None:
    song.u8(0xA0)
    song.u8(register)
    song.u8(value)


def _add_rf(song: Writer, register: int, value: int) -> None:
    song.u8(0xB0)
    song.u8(register)
    song.u8(value)


def _add_wait(song: Writer, samples: int) -> None:
    song.u8(0x61)
    song.u16(samples)


def generate() -> dict[str, bytes]:
    rate = 44100
    total_samples = rate * 2

    song = Writer()

    # --- header -------------------------------------------------------------------------------
    song.ascii("Vgm ")                          # 0x00
    song.u32(0)                                 # 0x04 EOF offset, patched at the end
    song.u32(0x171)                             # 0x08 version 1.71
    song.u32(3579545)                           # 0x0C SN76489 clock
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
    for _ in range(0x08):
        song.u8(0)                              # 0x38 Sega PCM
    song.u32(12500000)                          # 0x40 RF5C68 clock
    for _ in range(0x30):
        song.u8(0)                              # 0x44 .. 0x73 unused clocks
    song.u32(1789773)                           # 0x74 AY8910 clock
    for _ in range(0x80):
        song.u8(0)                              # 0x78 .. 0xF7 unused

    if len(song) != 0xF8:
        raise ValueError(f"header is {len(song)} bytes, expected 0xF8")

    # --- data ---------------------------------------------------------------------------------
    step = 22050

    # AY channel A: 1789773 / (16 * 254) = 440.4 Hz
    _add_ay(song, 0x00, 0xFE)
    _add_ay(song, 0x01, 0x00)
    _add_ay(song, 0x07, 0x3E)
    _add_ay(song, 0x08, 0x0F)

    _add_wait(song, step)

    # AY off, SN76489 channel 0 on: 3579545 / (32 * 254) = 440.4 Hz
    _add_ay(song, 0x07, 0x3F)
    _add_sn(song, 0x8E)                         # latch: channel 0, tone, low nibble
    _add_sn(song, 0x0F)                         # high six bits -> divider 0x0FE
    _add_sn(song, 0x90)                         # channel 0 volume, attenuation 0

    _add_wait(song, step)

    # SN76489 noise (mode 4 = white, rate 0) plus RF5C68 channel 0
    _add_sn(song, 0xE4)
    _add_sn(song, 0xF0)                         # channel 3 volume
    _add_rf(song, 0x00, 0xFF)                   # envelope: a zero here is silence, as on the chip
    _add_rf(song, 0x08, 0xFE)                   # channel 0 enabled

    _add_wait(song, step)

    # SN76489 channel 0 off
    _add_sn(song, 0x9F)

    _add_wait(song, step)

    song.u8(0x66)                               # end of sound data
    song.patch_u32(4, len(song) - 4)            # EOF offset

    return {"psg.vgm": song.data()}
