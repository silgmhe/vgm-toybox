"""Generates c352.vgm: two C352 voices, an octave apart, each playing four 100 ms notes
out of a ROM block.

Why it exists: the C352 decoder (M4 in docs/desgin/midi-output-design.md) is the C140's closest
relative - a playback rate over recorded samples - but it differs in the three places a decoder
is most likely to get wrong, and each one is what one of the two voices proves:

  the execute write  setting KEYON in a flag register starts nothing; offset 0x202 is what keys
                     the voices that asked for it. Both voices are keyed by a single 0x202.
  the word writes    every register is 16-bit and the 0xE1 command carries offset and value as
                     four bytes, so a decoder that kept only the low halves would read frequency
                     0 and stay silent.
  the sample address `(bank << 16) | start`: voice 1 plays bank 1, i.e. 64 KB further into the
                     ROM, where a different waveform sits.

The two voices also prove the two ways a C352 note ends, which is why this decoder does not fall
back to the 80 ms one-shot window the RF5C68 needs:

  voice 0  no loop bit: the voice stops when the pointer reaches `wave_end`, so no key-off is
           ever written and the 100 ms still has to come out as four notes
  voice 1  loop bit:    the pointer jumps back to `wave_loop`, so only a key-off (KEYOFF plus an
           execute write) stops it; its four notes are exactly the key-off edges

Pitch: the chip advances the sample by `frequency * clock / (288 * 65536)` bytes a second
(c352.c), so at 12.288 MHz frequency 43254 is 28160 bytes a second. Taken against the 64-byte
cycle of voice 0's sample that is 440 Hz (A4, MIDI 69); voice 1's sample repeats every 32 bytes,
so the same rate is an octave up (A5, MIDI 81). The ROMs hold square waves at exactly the pitch
the MIDI note names, so what is heard and what is sent agree.

The clock is written the way libvgm reads it: its C352 device config is
`hdr[0xDC] * 72 / hdr[0xD6]` (vgmplayer.cpp, `DEVID_C352`), so a header clock of 682667 with the
usual divider of 4 is 12,288,006 Hz - 12.288 MHz to within a rounding step.

    uv run --project tools toybox-assets c352
    ../../../build/plugin/vgm_mixer_test.exe c352.vgm 2 44100 --notes
"""

from __future__ import annotations

from .common import Writer


def _add_c352(data: Writer, offset: int, value: int) -> None:
    """C352 register write: 0xE1 <offset hi> <offset lo> <data hi> <data lo>.

    Both halves are big-endian; bit 15 of the offset selects the second chip, which this asset
    keeps clear.
    """
    data.u8(0xE1)
    data.u8((offset >> 8) & 0x7F)
    data.u8(offset & 0xFF)
    data.u8((value >> 8) & 0xFF)
    data.u8(value & 0xFF)


def _add_c352_voice(data: Writer, voice: int, register: int, value: int) -> None:
    """One voice register: the eight word registers of voice `voice` start at offset 8 * voice.

    The table is c352.c's C352RegMap: 0 vol_f, 1 vol_r, 2 freq, 3 flags, 4 bank, 5 start, 6 end,
    7 loop.
    """
    _add_c352(data, voice * 8 + register, value)


def _build_rom() -> bytearray:
    """128 KB ROM: voice 0's square wave in bank 0, voice 1's in bank 1 at 0x10000."""
    cycle0 = 64                          # 28160 / 64 = 440 Hz, A4
    cycle1 = 32                          # 28160 / 32 = 880 Hz, A5
    length0 = 2816                       # 100 ms at 28160 bytes/s
    length1 = 512                        # 16 cycles of 32 bytes, i.e. a whole loop
    start0 = 0x0000
    start1 = 0x0000                      # in bank 1, i.e. ROM offset 0x10000

    # A square wave at the pitch each voice's MIDI note names. The rest of the ROM stays 0, which
    # is silence for signed 8-bit PCM.
    rom = bytearray(0x20000)
    for i in range(length0):
        rom[start0 + i] = 0x50 if (i % cycle0) < (cycle0 // 2) else 0xB0
    for i in range(length1):
        rom[0x10000 + start1 + i] = 0x50 if (i % cycle1) < (cycle1 // 2) else 0xB0
    return rom


def generate() -> dict[str, bytes]:
    rate = 44100
    clock_field = 682667
    clock_divider = 4
    note_samples = int(rate / 10)        # 4410 = 100 ms of sound, then 100 ms of silence
    notes = 4
    total_samples = note_samples * 2 * notes

    # bytes per second = frequency * clock / 18874368 (288 * 65536); see the header comment
    frequency = 43254                    # 28160 bytes/s at 12.288 MHz

    length0 = 2816                       # 100 ms at 28160 bytes/s
    length1 = 512                        # 16 cycles of 32 bytes, i.e. a whole loop
    start0 = 0x0000
    start1 = 0x0000                      # in bank 1, i.e. ROM offset 0x10000
    bank1 = 0x0001

    rom_size = 0x20000                   # 128 KB: bank 1 has to be inside the image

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
    vgm.u16(0)                           # 0x94 K051649 clock, unused
    vgm.u16(0)                           # 0x96 C140 banking type, unused here
    while len(vgm) < 0xD6:               # 0x98 .. 0xD5: unused clocks
        vgm.u8(0)
    vgm.u8(clock_divider)                # 0xD6 C352 clock divider
    while len(vgm) < 0xDC:               # 0xD8 X1-010 clock, unused
        vgm.u8(0)
    vgm.u32(clock_field)                 # 0xDC C352 clock
    while len(vgm) < 0x100:              # volume/loop fields, all zero
        vgm.u32(0)

    if len(vgm) != 0x100:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0x100")

    # --- data ----------------------------------------------------------------------------------
    # The core returns silence until its memory has been allocated (`if (c->wave == NULL) return;` in
    # c352_update), and only a ROM data block does that. Type 0x92 is the C352's entry in libvgm's ROM
    # table (vgmplayer_cmdhandler.cpp, _VGM_ROM_CHIPS); the payload is memSize, dataOfs, data.
    vgm.u8(0x67)
    vgm.u8(0x66)
    vgm.u8(0x92)
    vgm.u32(8 + rom_size)                # block length: memSize + dataOfs + the data itself
    vgm.u32(rom_size)                    # memSize
    vgm.u32(0)                           # dataOfs
    vgm.raw(_build_rom())

    # --- voices --------------------------------------------------------------------------------
    for voice in (0, 1):
        _add_c352_voice(vgm, voice, 0, 0xFFFF)      # front volume: left and right at full
        _add_c352_voice(vgm, voice, 1, 0xFFFF)      # rear volume: the same
        _add_c352_voice(vgm, voice, 2, frequency)
    _add_c352_voice(vgm, 0, 4, 0x0000)      # voice 0: bank 0
    _add_c352_voice(vgm, 0, 5, start0)
    _add_c352_voice(vgm, 0, 6, start0 + length0)    # end: the sample's own size - it ends the note
    _add_c352_voice(vgm, 1, 4, bank1)       # voice 1: bank 1, ROM offset 0x10000
    _add_c352_voice(vgm, 1, 5, start1)
    _add_c352_voice(vgm, 1, 6, start1 + length1)
    _add_c352_voice(vgm, 1, 7, start1)      # loop back to the sample start

    def wait(samples: int) -> None:
        vgm.u8(0x61)
        vgm.u16(samples)

    for _ in range(notes):
        _add_c352_voice(vgm, 0, 3, 0x4000)  # voice 0: key on, no loop
        _add_c352_voice(vgm, 1, 3, 0x4002)  # voice 1: key on with loop
        _add_c352(vgm, 0x0202, 0x0000)      # the execute write that actually starts both
        wait(note_samples)
        _add_c352_voice(vgm, 1, 3, 0x2002)  # voice 1: key off, loop still set
        _add_c352(vgm, 0x0202, 0x0000)
        wait(note_samples)

    vgm.u8(0x66)

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"c352.vgm": vgm.data()}
