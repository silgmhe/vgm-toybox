r"""Generates k054539.vgm next to this module: two K054539 voices, four notes each - one melodic,
one percussion - played out of a ROM block.

Why it exists: the K054539 (M4 in docs/desgin/midi-output-design.md) is the fourth sampled player
and the first one whose samples say where they end. Three things about it are easy to get wrong,
and this asset pins down one of each:

  the marker          a sample stops when the core fetches 0x80 (8-bit PCM), not at a length
                      register and not at an end address. Both samples here end on that byte, so
                      four notes per track needs four key-ons and nothing else.
  the key registers   key-on is a bit in the mask at 0x214 and key-off a bit in the mask at 0x215.
                      The address is sixteen bits wide (0xD3 carries both halves), so a decoder
                      that kept only the low byte would see 0x14/0x15 and never start a voice.
  the pitch           pitch is 24 bits and the chip renders at clock / 384, adding pitch / 65536
                      units per output sample. At 18.432 MHz one unit per sample is 0x10000, and
                      56320 units a second over a 128-byte cycle is 440 Hz (A4, MIDI 69).

The two voices also cover the two things a sampled voice can be: voice 0 plays a periodic
waveform and must come out as A4; voice 1 plays noise, which has no period, so it must come out
as the C4 drum trigger rather than a pitch the correlator invented (these boards share the eight
voices between music and drums).

The ROM block type is 0x8C - the K054539's entry in libvgm's ROM table (vgmplayer_cmdhandler.cpp,
_VGM_ROM_CHIPS). The core returns silence unless the ROM exists and the control register's PCM bit
(0x22F bit 0) is set, so both are part of the test.

    uv run --project tools toybox-assets k054539
    ..\..\..\build\plugin\vgm_mixer_test.exe k054539.vgm 2 44100 --notes
"""

from __future__ import annotations

from .common import Writer

ROM_SIZE = 0x10000


def _add_wait(vgm: Writer, samples: int) -> None:
    vgm.u8(0x61)
    vgm.u16(samples)


def _add_k054539(vgm: Writer, offset: int, value: int) -> None:
    """K054539 register write: 0xD3 <offset high> <offset low> <data>."""
    vgm.u8(0xD3)
    vgm.u8((offset >> 8) & 0xFF)
    vgm.u8(offset & 0xFF)
    vgm.u8(value)


def _add_k054539_voice(vgm: Writer, voice: int, start: int, pitch: int, volume: int) -> None:
    """One voice: format byte, no loop, pitch (24 bits), volume (attenuation, 0 = full scale), pan
    centre (0x10) and the start address (24 bits)."""
    base = voice * 0x20
    _add_k054539(vgm, 0x200 + 2 * voice, 0x00)  # 8-bit PCM, no reverse
    _add_k054539(vgm, 0x201 + 2 * voice, 0x00)  # no loop
    _add_k054539(vgm, base + 0x00, pitch & 0xFF)
    _add_k054539(vgm, base + 0x01, (pitch >> 8) & 0xFF)
    _add_k054539(vgm, base + 0x02, (pitch >> 16) & 0xFF)
    _add_k054539(vgm, base + 0x03, volume)
    _add_k054539(vgm, base + 0x05, 0x10)  # pan centre
    _add_k054539(vgm, base + 0x08, 0x00)  # loop address (unused without the bit)
    _add_k054539(vgm, base + 0x09, 0x00)
    _add_k054539(vgm, base + 0x0A, 0x00)
    _add_k054539(vgm, base + 0x0C, start & 0xFF)
    _add_k054539(vgm, base + 0x0D, (start >> 8) & 0xFF)
    _add_k054539(vgm, base + 0x0E, (start >> 16) & 0xFF)


def _add_rom_block(vgm: Writer, rom_offset: int, payload: bytes) -> None:
    vgm.u8(0x67)
    vgm.u8(0x66)
    vgm.u8(0x8C)
    vgm.u32(8 + len(payload))
    vgm.u32(ROM_SIZE)
    vgm.u32(rom_offset)
    vgm.raw(payload)


def _tone(length: int, cycle: int) -> bytes:
    tone = bytearray(length + 1)
    for i in range(length):
        tone[i] = 0x50 if (i % cycle) < (cycle // 2) else 0xB0
    tone[length] = 0x80  # the end marker
    return bytes(tone)


def _noise(length: int) -> bytes:
    seed = 987654321
    noise = bytearray(length + 1)
    for i in range(length):
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
        noise[i] = (seed >> 16) & 0xFF
    noise[length] = 0x80
    return bytes(noise)


def _write_header(vgm: Writer, rate: int, total_samples: int, clock: int) -> None:
    vgm.ascii("Vgm ")  # 0x00
    vgm.u32(0)  # 0x04 EOF offset, patched at the end
    vgm.u32(0x161)  # 0x08 version 1.61
    vgm.u32(0)  # 0x0C SN76489 clock
    vgm.u32(0)  # 0x10 YM2413 clock
    vgm.u32(0)  # 0x14 GD3 offset
    vgm.u32(total_samples)  # 0x18 total samples
    vgm.u32(0)  # 0x1C loop offset
    vgm.u32(0)  # 0x20 loop samples
    vgm.u32(rate)  # 0x24 rate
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
    while len(vgm) < 0xA0:
        vgm.u8(0)  # 0x98 .. 0x9F: C140 clock and friends
    vgm.u32(clock)  # 0xA0 K054539 clock
    while len(vgm) < 0x100:
        vgm.u32(0)  # 0xA4 .. 0xFF: volume/loop fields

    if len(vgm) != 0x100:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0x100")


def generate() -> dict[str, bytes]:
    rate = 44100
    clock = 18432000
    note_samples = rate // 10  # 4410 = 100 ms of sound, then 100 ms of silence
    notes = 4
    total_samples = note_samples * 2 * notes

    pitch = 76896  # 56320 units/s at 18.432 MHz
    cycle = 128  # 56320 / 128 = 440 Hz, A4
    length = 2048  # 16 cycles
    start0 = 0x1000
    start1 = 0x2000

    vgm = Writer()
    _write_header(vgm, rate, total_samples, clock)

    # Two blocks at their own offsets, unioned by the builder's assembleRom(): a 128-byte periodic
    # waveform for the melodic voice and noise for the percussion one, each with an 0x80 end marker.
    _add_rom_block(vgm, start0, _tone(length, cycle))
    _add_rom_block(vgm, start1, _noise(length))

    _add_k054539(vgm, 0x22F, 0x01)  # control: PCM output enabled
    _add_k054539_voice(vgm, 0, start0, pitch, 0x00)
    _add_k054539_voice(vgm, 1, start1, pitch, 0x00)

    for _ in range(notes):
        _add_k054539(vgm, 0x214, 0x03)  # key on voices 0 and 1
        _add_wait(vgm, note_samples)
        _add_k054539(vgm, 0x215, 0x03)  # key off
        _add_wait(vgm, note_samples)

    vgm.u8(0x66)
    vgm.patch_u32(4, len(vgm) - 4)
    return {"k054539.vgm": vgm.data()}
