"""Generates vrc7_song.nsf: two seconds of one VRC7 FM voice.

Why it exists: the VRC7's six voices had no describe path at all, so a VRC7 song showed a chip name
and no rows. Nothing in test_file/nsf declares the chip, and it is the one expansion whose channels
have no waveform to read - the panel has to synthesise one - so the shape kind needs an assertion
of its own. One voice is enough: what is being checked is that the rows exist, that the sounding
one says so, and that it carries a pitch.

Registers (nes_vrc7.cpp): the chip exposes exactly two addresses, both of them the OPLL's ports.
  $9010  register number
  $9030  data
Then (emu2413): 0x30+ch instrument/volume, 0x10+ch fnum low, 0x20+ch key on / block / fnum high.

    uv run --project tools toybox-assets vrc7
    ..\\..\\..\\build\\plugin\\vgm_nsf_probe.exe vrc7_song.nsf --chips

Expect eleven tracks - five 2A03, six FM - of which FM 1 is active at 437 Hz.
"""

from __future__ import annotations

from .common import Writer


def generate() -> dict[str, bytes]:
    rom = bytearray()

    # --- INIT at $8000 ------------------------------------------------------------------------
    # Volume first, so the key-on that follows is not a note at zero level. Instrument 1, not 0: 0 is
    # the custom slot, and this file never loads a patch into it, so a voice on 0 is silent.
    rom += bytes([0xA9, 0x30, 0x8D, 0x10, 0x90])   # LDA #$30 : STA $9010 - register 0x30
    rom += bytes([0xA9, 0x10, 0x8D, 0x30, 0x90])   # LDA #$10 : STA $9030 - instrument 1, volume 0 (loudest)

    rom += bytes([0xA9, 0x10, 0x8D, 0x10, 0x90])   # LDA #$10 : STA $9010 - register 0x10
    rom += bytes([0xA9, 0x48, 0x8D, 0x30, 0x90])   # LDA #$48 : STA $9030 - fnum low: 72

    # Block 6, fnum high bit 0, key on. The chip halves the clock it was given by 36 before using
    # it, so the pitch is (1789772/36) * 72 / 2^(19-6) = 437 Hz, near A4.
    rom += bytes([0xA9, 0x20, 0x8D, 0x10, 0x90])   # LDA #$20 : STA $9010 - register 0x20
    rom += bytes([0xA9, 0x1C, 0x8D, 0x30, 0x90])   # LDA #$1C : STA $9030 - key on, block 6
    rom += bytes([0x60])                           # RTS

    play_address = 0x8000 + len(rom)
    rom += bytes([0x60])                           # PLAY: RTS - the voice sustains on its own

    header = Writer()
    header.ascii("NESM")
    header.u8(0x1A)
    header.u8(1)                                   # version
    header.u8(1)                                   # songs
    header.u8(1)                                   # starting song

    header.u16(0x8000)                             # load address
    header.u16(0x8000)                             # init address
    header.u16(play_address)                       # play address

    header.ascii("VRC7 tone")
    while len(header) < 0x6E:
        header.u8(0)
    header.u16(16666)                              # NTSC speed
    while len(header) < 0x78:
        header.u8(0)
    header.u16(19997)                              # PAL speed
    header.u8(0x02)                                # chip flags: bit 1 declares the VRC7
    while len(header) < 0x80:
        header.u8(0)

    nsf = Writer()
    nsf.raw(header.data())
    nsf.raw(bytes(rom))

    return {"vrc7_song.nsf": nsf.data()}
