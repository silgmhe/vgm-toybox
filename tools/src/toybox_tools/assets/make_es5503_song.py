"""Generates es5503.vgm: two ES5503 oscillators, four notes each - one melodic, one percussion -
played out of the chip's 128 KB of wave RAM.

Why it exists: the ES5503 (M4 in docs/desgin/midi-output-design.md) is the one *wavetable* chip in
the family, and its three traps are each a way to get every note wrong:

  the chip rate   the core runs at (clock / 8) / (oscillatorsEnabled + 2), so enabling more
                  oscillators lowers every pitch. This asset enables thirty-two (0xE1 = 0x3E),
                  which is 7,159,090 / 8 / 34 = 26,320 samples a second.
  the step        the accumulator gains `freq` per sample and the index is
                  `accumulator >> (9 + resolution - tableSize)`, so a voice reads
                  freq * 26320 / 512 bytes a second when the two size fields agree.
  the table       a DOC table is a waveform: one cycle here, but drivers upload several (the
                  Undercover Cops stage theme packs ten cycles into 1024 bytes). The note is the
                  *table's* repeat rate, so it is the measured cycle that divides the byte rate.

Voice 0 is a 1024-byte single-cycle square at frequency 8,000: 8000 * 26320 / 512 / 1024 = 401.6 Hz
= G4. Voice 1 is a one-shot noise table, which has no period and must come out as the C4 trigger.

The RAM arrives as a 0x67 block of type 0xE1 (the block type libvgm's _VGM_RAM_CHIPS table names
for DEVID_ES5503), whose payload starts with the 32-bit address to write at. The register command
is 0xD5 <port> <register> <value>.

    uv run --project tools toybox-assets es5503
    ../../../build/plugin/vgm_mixer_test.exe es5503.vgm 2 44100 --notes
"""

from __future__ import annotations

from .common import Writer


def _add_es5503(data: Writer, register: int, value: int) -> None:
    """ES5503 register write: 0xD5 <port> <register> <value>."""
    data.u8(0xD5)
    data.u8(0x00)
    data.u8(register)
    data.u8(value)


def _add_es5503_voice(
    data: Writer,
    osc: int,
    pointer_high: int,
    size_and_resolution: int,
    frequency: int,
    control: int,
) -> None:
    """One oscillator: pointer, size/resolution, frequency, volume - then the control byte.

    The control byte clears the halt bit and so keys the voice on.
    """
    _add_es5503(data, 0x80 + osc, pointer_high)
    _add_es5503(data, 0xC0 + osc, size_and_resolution)
    _add_es5503(data, 0x00 + osc, frequency & 0xFF)
    _add_es5503(data, 0x20 + osc, (frequency >> 8) & 0xFF)
    _add_es5503(data, 0x40 + osc, 0xFF)
    _add_es5503(data, 0xA0 + osc, control)


def _build_ram() -> bytearray:
    table_size = 1024
    ram = bytearray(0x20000)
    for i in range(table_size):
        ram[i] = 0x50 if i < (table_size // 2) else 0xB0    # one cycle, 1024 bytes -> G4

    # 32-bit LCG noise table; ([long]$seed * 1103515245 + 12345) stays inside int64 before the mask.
    seed = 987654321
    for i in range(table_size):
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
        ram[table_size + i] = (seed >> 16) & 0xFF           # noise, one-shot -> C4
    return ram


def generate() -> dict[str, bytes]:
    rate = 44100
    note_samples = int(rate / 5)        # 0.2 s per note
    notes = 4
    total_samples = note_samples * notes

    clock = 7159090
    frequency = 8000                    # 8000 * 26320 / 512 / 1024 = 401.6 Hz, G4
    ram_size = 0x20000

    vgm = Writer()

    # --- header --------------------------------------------------------------------------------
    vgm.ascii("Vgm ")                   # 0x00
    vgm.u32(0)                          # 0x04 EOF offset, patched at the end
    vgm.u32(0x171)                      # 0x08 version 1.71
    vgm.u32(0)                          # 0x0C SN76489 clock
    vgm.u32(0)                          # 0x10 YM2413 clock
    vgm.u32(0)                          # 0x14 GD3 offset
    vgm.u32(total_samples)              # 0x18 total samples
    vgm.u32(0)                          # 0x1C loop offset
    vgm.u32(0)                          # 0x20 loop samples
    vgm.u32(rate)                       # 0x24 rate
    for _ in range(0x04):               # 0x28 SN76489 feedback/shift/flags
        vgm.u8(0)
    vgm.u32(0)                          # 0x2C YM2612 clock
    vgm.u32(0)                          # 0x30 YM2151 clock
    vgm.u32(0xCC)                       # 0x34 data offset, relative to 0x34 -> data starts at 0x100
    vgm.u32(0)                          # 0x38 Sega PCM clock
    vgm.u32(0)                          # 0x3C Sega PCM interface
    while len(vgm) < 0x94:              # 0x40 .. 0x93: unused clocks
        vgm.u32(0)
    vgm.u16(0)                          # 0x94 K051649 clock
    vgm.u8(0x00)                        # 0x96 C140 banking type
    vgm.u8(0x00)                        # 0x97
    while len(vgm) < 0xCC:              # 0x98 .. 0xCB
        vgm.u8(0)
    vgm.u32(clock)                      # 0xCC ES5503 clock (libvgm's _CHIPCLK_OFS slot for DEVID_ES5503)
    while len(vgm) < 0x100:
        vgm.u8(0)

    if len(vgm) != 0x100:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0x100")

    # --- wave RAM ------------------------------------------------------------------------------
    vgm.u8(0x67)
    vgm.u8(0x66)
    vgm.u8(0xE1)                        # RAM write, 32-bit address
    vgm.u32(4 + ram_size)
    vgm.u32(0)                          # address 0x0000
    vgm.raw(_build_ram())

    # --- voices --------------------------------------------------------------------------------
    _add_es5503(vgm, 0xE1, 0x3E)        # thirty-two oscillators
    _add_es5503_voice(vgm, 0, 0x00, 0x12, frequency, 0x00)   # table at 0x0000, free-running
    _add_es5503_voice(vgm, 1, 0x04, 0x12, frequency, 0x02)   # table at 0x0400, one-shot

    def wait(samples: int) -> None:
        vgm.u8(0x61)
        vgm.u16(samples)

    for _ in range(notes):
        _add_es5503(vgm, 0xA0, 0x00)    # voice 0: clear halt -> key on
        _add_es5503(vgm, 0xA1, 0x02)    # voice 1: one-shot key on
        wait(note_samples // 2)
        _add_es5503(vgm, 0xA0, 0x01)    # voice 0: set halt -> key off
        wait(note_samples // 2)

    vgm.u8(0x66)

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"es5503.vgm": vgm.data()}
