r"""Generates ga20.vgm next to this module: two GA20 voices, four notes each - one melodic, one
percussion - played out of a ROM block.

Why it exists: the GA20 (M4 in docs/desgin/midi-output-design.md) is the fourth sampled player and
the simplest, which is exactly why its two quirks are easy to get wrong:

  the address unit     the start registers are not a byte address: offset 0 supplies bits 4..11
                       and offset 1 bits 12..19, so a sample starts at ((reg1 << 8) | reg0) << 4.
                       This asset starts at 0x4000, which is register value 0x0400.
  the end              there is no usable end register - a sample ends where its ROM says 0x00
                       (iremga20_cache_samples calls it the sample end marker). The tone here is
                       512 bytes followed by the block's zeroes, so the note's length is the
                       sample's length, not a guessed gate.
  the rate             the rate register is a divider, but the counter runs at the core's own
                       rate, clock/4 (iremga20.c hands cfg->clock / 4 to INIT_DEVINF and libvgm
                       resamples that down). At the 3,579,545 Hz clock this header declares that is
                       894,886 samples a second, so rate 131 plays 894886/125 = 7159 bytes a
                       second and an 18-byte cycle is 397.7 Hz - G4. Reading the *output* rate
                       instead (44100/125 = 353 bytes a second) gives 19.6 Hz, which is not a note,
                       and that is how every GA20 voice in every song became a C4 trigger.

Voice 0 plays the periodic waveform and must come out as G4. Voice 1 plays noise, which has no
period, so it must come out as the C4 drum trigger - the same convention the other sampled players
use, because these boards put drums on the same four voices as the music.

The ROM block type is 0x93 - the GA20's entry in libvgm's ROM table (vgmplayer_cmdhandler.cpp,
_VGM_ROM_CHIPS), and the command is 0xBF (`BF aa dd`, register aa, value dd).

    uv run --project tools toybox-assets ga20
    ..\..\..\build\plugin\vgm_mixer_test.exe ga20.vgm 2 44100 --notes
"""

from __future__ import annotations

from .common import Writer

ROM_SIZE = 0x10000


def _add_wait(vgm: Writer, samples: int) -> None:
    vgm.u8(0x61)
    vgm.u16(samples)


def _add_ga20(vgm: Writer, register: int, value: int) -> None:
    """GA20 register write: 0xBF <register> <value>, register = channel * 8 + n."""
    vgm.u8(0xBF)
    vgm.u8(register)
    vgm.u8(value)


def _add_ga20_voice(vgm: Writer, channel: int, start: int, rate: int, volume: int) -> None:
    """One voice: start (two 16-byte-unit halves), rate, volume - then the control bit keys it on."""
    base = channel * 8
    _add_ga20(vgm, base + 0, (start >> 4) & 0xFF)
    _add_ga20(vgm, base + 1, (start >> 12) & 0xFF)
    _add_ga20(vgm, base + 4, rate)
    _add_ga20(vgm, base + 5, volume)


def _add_rom_block(vgm: Writer, rom_offset: int, payload: bytes) -> None:
    vgm.u8(0x67)
    vgm.u8(0x66)
    vgm.u8(0x93)
    vgm.u32(8 + len(payload))
    vgm.u32(ROM_SIZE)
    vgm.u32(rom_offset)
    vgm.raw(payload)


def _write_header(vgm: Writer, total_samples: int) -> None:
    vgm.ascii("Vgm ")  # 0x00
    vgm.u32(0)  # 0x04 EOF offset, patched at the end
    vgm.u32(0x171)  # 0x08 version 1.71 (the version that carries the GA20 clock)
    vgm.u32(0)  # 0x0C SN76489 clock
    vgm.u32(0)  # 0x10 YM2413 clock
    vgm.u32(0)  # 0x14 GD3 offset
    vgm.u32(total_samples)  # 0x18 total samples
    vgm.u32(0)  # 0x1C loop offset
    vgm.u32(0)  # 0x20 loop samples
    vgm.u32(44100)  # 0x24 rate
    for _ in range(0x04):
        vgm.u8(0)  # 0x28 SN76489 feedback/shift/flags
    vgm.u32(0)  # 0x2C YM2612 clock
    vgm.u32(0)  # 0x30 YM2151 clock
    vgm.u32(0xCC)  # 0x34 data offset, relative to 0x34 -> data starts at 0x100
    vgm.u32(0)  # 0x38 Sega PCM clock
    vgm.u32(0)  # 0x3C Sega PCM interface, unused
    while len(vgm) < 0x94:
        vgm.u32(0)  # 0x40 .. 0x93: unused clocks
    vgm.u16(0)  # 0x94 K051649 clock, unused
    vgm.u8(0x00)  # 0x96 C140 banking type
    vgm.u8(0x00)  # 0x97
    while len(vgm) < 0xB4:
        vgm.u8(0)  # 0x98 .. 0xB3: MSM6295/C140/K053260
    vgm.u32(0)  # 0xB4 QSound clock, unused
    while len(vgm) < 0xE0:
        vgm.u32(0)  # 0xB8 .. 0xDF: volume/loop fields
    vgm.u32(3579545)  # 0xE0 GA20 clock (libvgm's header slot for DEVID_GA20)
    while len(vgm) < 0x100:
        vgm.u8(0)

    if len(vgm) != 0x100:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0x100")


def _tone(length: int, cycle: int) -> bytes:
    tone = bytearray(length + 1)
    for i in range(length):
        tone[i] = 0x50 if (i % cycle) < (cycle // 2) else 0xB0
    # the tone needs a zero byte after it: that is the sample end marker the chip looks for
    tone[length] = 0
    return bytes(tone)


def _noise(length: int) -> bytes:
    seed = 987654321
    noise = bytearray(length + 1)
    for i in range(length):
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
        noise[i] = (seed >> 16) & 0xFF
    noise[length] = 0
    return bytes(noise)


def generate() -> dict[str, bytes]:
    rate = 44100
    note_samples = rate // 10
    notes = 4
    total_samples = note_samples * 2 * notes

    speed = 131  # 894886 / (256-131) = 7159 bytes a second
    cycle = 18  # 7159 / 18 = 397.7 Hz, G4
    length = 512
    start0 = 0x4000
    start1 = 0x5000

    vgm = Writer()
    _write_header(vgm, total_samples)

    _add_rom_block(vgm, start0, _tone(length, cycle))
    _add_rom_block(vgm, start1, _noise(length))

    _add_ga20_voice(vgm, 0, start0, speed, 0xFF)  # tone, full-scale volume
    _add_ga20_voice(vgm, 1, start1, speed, 0xFF)  # noise

    for _ in range(notes):
        _add_ga20(vgm, 0x06, 0x02)  # voice 0 key on
        _add_ga20(vgm, 0x0E, 0x02)  # voice 1 key on
        _add_wait(vgm, note_samples)
        _add_ga20(vgm, 0x06, 0x00)  # key off
        _add_ga20(vgm, 0x0E, 0x00)
        _add_wait(vgm, note_samples)

    vgm.u8(0x66)
    vgm.patch_u32(4, len(vgm) - 4)
    return {"ga20.vgm": vgm.data()}
