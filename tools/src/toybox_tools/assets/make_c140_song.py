"""Generates c140.vgm: two C140 voices, an octave apart, each playing four 100 ms notes
out of a ROM block.

Why it exists: the C140 decoder (M3 in docs/desgin/midi-output-design.md) reads a playback rate,
not a pitch, and its ROM has to be allocated by a data block before the core makes any sound - so
a register-only asset would prove the decoder and nothing else. `[13]` compares what the mixer
hears with what the MIDI side says, which needs both.

The two voices prove the two ways a C140 note ends, which is the whole reason this decoder does
not use the 80 ms one-shot window the RF5C68 needs:

  voice 0  no loop bit: the voice stops when the pointer reaches `end - start`, so no key-off is
           ever written and the 100 ms still has to come out as four notes
  voice 16 loop bit:    the pointer wraps to `loop`, so only a mode write without bit 7 stops it;
           its four notes are exactly the key-off edges, and its registers sit above 0xFF so the
           16-bit offset of 0xD4 has to be reassembled to reach them at all

Pitch: the chip advances the sample at `frequency * clock / 288` bytes a second (c140.c), so at
8 MHz `frequency` 31711 is 13440 bytes a second. Taken against the 8 kHz root rate in Pitch.h
that is A4 (MIDI 69), and 63422 is 26882 bytes a second, an octave up (A5, MIDI 81). The sample
data is a square wave at the pitch the MIDI note names, so what is heard and what is sent agree.

    uv run --project tools toybox-assets c140
    ../../../build/plugin/vgm_mixer_test.exe c140.vgm 2 44100 --notes
"""

from __future__ import annotations

import math

from .common import Writer


def _add_c140(data: Writer, offset: int, value: int) -> None:
    """C140 register write: 0xD4 <offset hi> <offset lo> <data>.

    The offset is big-endian and bit 7 of the high byte selects the second chip, so this asset
    keeps it clear.
    """
    data.u8(0xD4)
    data.u8((offset >> 8) & 0x7F)
    data.u8(offset & 0xFF)
    data.u8(value & 0xFF)


def _build_rom(rate0: float, rate1: float) -> bytearray:
    """32 KB C140 ROM: a sine-sign square wave for each of the two voices."""
    length0 = 1344
    length1 = 2688
    start0 = 0x1000
    start1 = 0x2000

    # A square wave at the pitch each voice's MIDI note names: the sign of a sine at the rate the
    # chip will play the bytes back at. The rest of the ROM stays 0, which is silence for INT8 PCM.
    rom = bytearray(0x8000)
    for i in range(length0):
        rom[start0 + i] = 0x30 if math.sin(2.0 * math.pi * 440.0 * i / rate0) >= 0 else 0xD0
    for i in range(length1):
        rom[start1 + i] = 0x30 if math.sin(2.0 * math.pi * 880.0 * i / rate1) >= 0 else 0xD0
    return rom


def generate() -> dict[str, bytes]:
    rate = 44100
    clock = 8000000
    note_samples = int(rate / 10)        # 4410 = 100 ms of sound, then 100 ms of silence
    notes = 4
    total_samples = note_samples * 2 * notes

    # bytes per second = frequency * clock / 18874368 (288 * 65536)
    bytes_per_second_per_step = clock / 18874368.0
    frequency0 = 31711                   # A4: 13440.6 bytes/s
    frequency1 = 63422                   # A5: 26881.9 bytes/s, an octave up
    rate0 = frequency0 * bytes_per_second_per_step
    rate1 = frequency1 * bytes_per_second_per_step

    # Both samples are 100 ms long: the length in bytes follows from the playback rate, so an octave
    # up covers twice as many bytes in the same time
    length0 = 1344
    length1 = 2688
    start0 = 0x1000
    start1 = 0x2000

    if (start0 + length0) > start1 or (start1 + length1) > 0x8000:
        raise ValueError("the two samples overlap or leave the ROM")

    vgm = Writer()

    # --- header --------------------------------------------------------------------------------
    vgm.ascii("Vgm ")                    # 0x00
    vgm.u32(0)                           # 0x04 EOF offset, patched at the end
    vgm.u32(0x161)                       # 0x08 version 1.61
    vgm.u32(0)                           # 0x0C SN76489 clock
    vgm.u32(0)                           # 0x10 YM2413 clock
    vgm.u32(0)                           # 0x14 GD3 offset
    vgm.u32(total_samples)               # 0x18 total samples
    vgm.u32(0)                           # 0x1C loop offset
    vgm.u32(0)                           # 0x20 loop samples
    vgm.u32(rate)                        # 0x24 rate
    for _ in range(0x04):                # 0x28 SN76489 feedback/shift/flags
        vgm.u8(0)
    vgm.u32(0)                           # 0x2C YM2612 clock
    vgm.u32(0)                           # 0x30 YM2151 clock
    vgm.u32(0xCC)                        # 0x34 data offset, relative to 0x34 -> data starts at 0x100
    vgm.u32(0)                           # 0x38 Sega PCM clock
    vgm.u32(0)                           # 0x3C Sega PCM interface, unused
    while len(vgm) < 0x94:               # 0x40 .. 0x93: unused clocks
        vgm.u32(0)
    vgm.u16(0)                           # 0x94 K051649 clock, still unused
    vgm.u16(0)                           # 0x96 C140 banking type: 0 = System 2
    while len(vgm) < 0xA8:               # 0x98/0x9C/0xA0/0xA4: unused clocks
        vgm.u8(0)
    vgm.u32(clock)                       # 0xA8 C140 clock (libvgm's _CHIPCLK_OFS entry for it)
    while len(vgm) < 0x100:              # volume/loop fields, all zero
        vgm.u32(0)

    if len(vgm) != 0x100:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0x100")

    # --- data ----------------------------------------------------------------------------------
    # The core returns silence until its memory has been allocated (`if (info->pRom == NULL) return;`
    # in c140_update), and only a ROM data block does that. Type 0x8D is the C140's entry in libvgm's
    # ROM table (vgmplayer_cmdhandler.cpp, _VGM_ROM_CHIPS); the payload is memSize, dataOfs, data.
    rom_size = 0x8000
    vgm.u8(0x67)
    vgm.u8(0x66)
    vgm.u8(0x8D)
    vgm.u32(8 + rom_size)                # block length: memSize + dataOfs + the data itself
    vgm.u32(rom_size)                    # memSize
    vgm.u32(0)                           # dataOfs
    vgm.raw(_build_rom(rate0, rate1))

    # --- voices --------------------------------------------------------------------------------
    _add_c140(vgm, 0x0000, 0xFF)         # voice 0 right volume
    _add_c140(vgm, 0x0001, 0xFF)         # voice 0 left volume
    _add_c140(vgm, 0x0004, 0x00)         # bank 0
    _add_c140(vgm, 0x0006, (start0 >> 8) & 0xFF)                # start high
    _add_c140(vgm, 0x0007, start0 & 0xFF)                       # start low
    _add_c140(vgm, 0x0008, ((start0 + length0) >> 8) & 0xFF)    # end high
    _add_c140(vgm, 0x0009, (start0 + length0) & 0xFF)           # end low
    _add_c140(vgm, 0x0002, (frequency0 >> 8) & 0xFF)            # frequency high
    _add_c140(vgm, 0x0003, frequency0 & 0xFF)                   # frequency low

    # Voice 1 is channel 16, not 1: its registers start at offset 0x100, so 0xD4's high offset byte is
    # non-zero and the split across the write's port and register bytes has to be reassembled for the
    # note to appear at all - a voice below 16 would pass even if the high half were dropped.
    _add_c140(vgm, 0x0100, 0xFF)         # voice 16 right volume
    _add_c140(vgm, 0x0101, 0xFF)         # voice 16 left volume
    _add_c140(vgm, 0x0104, 0x00)         # bank 0
    _add_c140(vgm, 0x0106, (start1 >> 8) & 0xFF)
    _add_c140(vgm, 0x0107, start1 & 0xFF)
    _add_c140(vgm, 0x0108, ((start1 + length1) >> 8) & 0xFF)
    _add_c140(vgm, 0x0109, (start1 + length1) & 0xFF)
    _add_c140(vgm, 0x010A, (start1 >> 8) & 0xFF)                # loop back to the sample start
    _add_c140(vgm, 0x010B, start1 & 0xFF)
    _add_c140(vgm, 0x0102, (frequency1 >> 8) & 0xFF)
    _add_c140(vgm, 0x0103, frequency1 & 0xFF)

    def wait(samples: int) -> None:
        vgm.u8(0x61)
        vgm.u16(samples)

    for _ in range(notes):
        _add_c140(vgm, 0x0005, 0x80)     # voice 0: key on, no loop - the end address ends the note
        _add_c140(vgm, 0x0105, 0x90)     # voice 16: key on with loop
        wait(note_samples)
        _add_c140(vgm, 0x0105, 0x10)     # voice 16: loop bit without the key bit is a key-off
        wait(note_samples)

    vgm.u8(0x66)

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"c140.vgm": vgm.data()}
