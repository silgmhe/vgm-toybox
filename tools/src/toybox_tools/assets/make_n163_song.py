"""Generates n163_song.nsf: one N163 wave channel, sounding.

Why it exists: the backend never declared the N163 to the mixer, so a file that uses one showed
a chip card with the 2A03 alone while the mixer drew all eight of its channels underneath. No
file in the corpus declares the chip - the one that looked like it (Entry080) turned out to be a
VRC6 once the header was read properly - so nothing in the suite could catch it.

Registers (nes_n106.cpp): the chip has no address space of its own, only two ports.
  $F800  register number; bit 7 on means "advance after each write"
  $4800  the value
  $E000  master switch; left alone, which is enabled, and reg 0x7F stays 0 = one channel

Then, per channel, eight bytes from 0x40 + channel*8:
  +0/+2 frequency low/mid, +4 frequency high 2 bits and the length ($44 & 0xFC is 256 - len)
  +6 wave offset, +7 volume (low nibble)
The wave RAM is regs 0x00..0x7F, two four-bit samples per byte; one channel means all 128 bytes
belong to it. Only the first eight are written - the rest stay zero, which is the second half
of a square.

    uv run --project tools toybox-assets n163
    build/plugin/vgm_nsf_probe n163_song.nsf --chips

Expect thirteen channels, 2A03 and N163, with Wave 8 sounding at 440 Hz. That is the row trk 0
answers with: the chip numbers its channels backwards, so the one channel a one-channel file
gets is the last one.
"""

from __future__ import annotations

from .common import Writer


def _make_rom() -> tuple[bytes, int]:
    rom = Writer()

    # --- INIT at $8000 --------------------------------------------------------------------------
    # Wave RAM, first eight bytes: two samples of 15 each. Auto-advance because this is a run, and
    # eight STA $4800 in a row because A does not change.
    rom.raw(bytes([0xA9, 0x80, 0x8D, 0x00, 0xF8]))     # LDA #$80 : STA $F800 - register 0, advance
    rom.raw(bytes([0xA9, 0xFF]))                       # LDA #$FF - two samples of 15
    for _ in range(8):
        rom.raw(bytes([0x8D, 0x00, 0x48]))             # STA $4800 (0..7)

    # The channel a one-channel chip uses is channel 7. GetTrackInfo indexes with 7 - trk, so trk 0
    # - the first row - is the last channel; with one channel enabled that is the only row with
    # anything to read, and its registers start at 0x78. 0x1E36 over a 32-sample wave gives
    # 7734 * 1789772 / (15 * 65536 * 1 * 32) = 440 Hz.
    rom.raw(bytes([0xA9, 0x78, 0x8D, 0x00, 0xF8]))     # LDA #$78 : STA $F800 - frequency low
    rom.raw(bytes([0xA9, 0x36, 0x8D, 0x00, 0x48]))     # LDA #$36 : STA $4800
    rom.raw(bytes([0xA9, 0x7A, 0x8D, 0x00, 0xF8]))     # LDA #$7A : STA $F800 - frequency mid
    rom.raw(bytes([0xA9, 0x1E, 0x8D, 0x00, 0x48]))     # LDA #$1E : STA $4800
    rom.raw(bytes([0xA9, 0x7C, 0x8D, 0x00, 0xF8]))     # LDA #$7C : STA $F800 - high bits and length
    rom.raw(bytes([0xA9, 0xE0, 0x8D, 0x00, 0x48]))     # LDA #$E0 : STA $4800 - 256 - 0xE0 = 32 samples
    rom.raw(bytes([0xA9, 0x7E, 0x8D, 0x00, 0xF8]))     # LDA #$7E : STA $F800 - wave offset
    rom.raw(bytes([0xA9, 0x00, 0x8D, 0x00, 0x48]))     # LDA #$00 : STA $4800
    rom.raw(bytes([0xA9, 0x7F, 0x8D, 0x00, 0xF8]))     # LDA #$7F : STA $F800 - count and volume
    rom.raw(bytes([0xA9, 0x0F, 0x8D, 0x00, 0x48]))     # LDA #$0F : STA $4800 - high nibble 0 = one channel, low 15 = volume
    rom.raw(bytes([0x60]))                             # RTS

    play_address = 0x8000 + len(rom)
    rom.raw(bytes([0x60]))                             # PLAY: RTS - the channel sustains on its own
    return rom.data(), play_address


def generate() -> dict[str, bytes]:
    rom, play_address = _make_rom()

    header = Writer()
    header.ascii("NESM")
    header.u8(0x1A)
    header.u8(1)                                # version
    header.u8(1)                                # songs
    header.u8(1)                                # starting song

    header.u16(0x8000)                          # load address
    header.u16(0x8000)                          # init address
    header.u16(play_address)                    # play address

    header.ascii("N163 wave")
    while len(header) < 0x6E:
        header.u8(0)
    header.u16(16666)                           # NTSC speed
    while len(header) < 0x78:
        header.u8(0)
    header.u16(19997)                           # PAL speed
    header.u8(0x00)                             # 0x7A: the format's own chip byte, left empty
    header.u8(0x10)                             # 0x7B: where every file in the wild actually puts it
    while len(header) < 0x80:
        header.u8(0)

    song = Writer()
    song.raw(header.data())
    song.raw(rom)
    return {"n163_song.nsf": song.data()}
