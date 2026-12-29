"""Generates mmc5_song.nsf: two seconds of one MMC5 pulse channel.

Why it exists: the MMC5's two pulse channels and its PCM voice were never instantiated by the
player, so a song that declares the chip lost them in silence. There is no way to test the wiring
without a file, and MMC5 NSFs are rare in the wild - so the file is assembled here, a few bytes of
6502 that turn one channel on and return.

Registers (nes_mmc5.cpp, case 0x5000..):
  $5015  enable: bit 0 pulse 1, bit 1 pulse 2
  $5000  pulse 1: volume 0-3, bit 4 constant volume, bits 6-7 duty
  $5002  pulse 1 period low
  $5003  pulse 1 period high (bits 0-2) and length index (bits 3-7)

    uv run --project tools toybox-assets mmc5
    build/plugin/vgm_mixer_test mmc5_song.nsf 1 44100 --tracks

Expect eight tracks: the five 2A03 ones, all silent, and Square 1 / Square 2 / PCM, of which the
first carries the tone.
"""

from __future__ import annotations

from .common import Writer


def _make_rom() -> tuple[bytes, int]:
    rom = Writer()

    # --- INIT at $8000 --------------------------------------------------------------------------
    rom.raw(bytes([0xA9, 0x03, 0x8D, 0x15, 0x50]))     # LDA #$03 : STA $5015 - enable both pulse channels
    rom.raw(bytes([0xA9, 0xBF, 0x8D, 0x00, 0x50]))     # LDA #$BF : STA $5000 - duty 2, constant volume 15
    rom.raw(bytes([0xA9, 0x7F, 0x8D, 0x02, 0x50]))     # LDA #$7F : STA $5002 - period low
    rom.raw(bytes([0xA9, 0x3A, 0x8D, 0x03, 0x50]))     # LDA #$3A : STA $5003 - period high 2, length index 7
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

    header.ascii("MMC5 tone")
    while len(header) < 0x6E:
        header.u8(0)
    header.u16(16666)                           # NTSC speed
    while len(header) < 0x78:
        header.u8(0)
    header.u16(19997)                           # PAL speed
    header.u8(0x08)                             # chip flags: bit 3 declares the MMC5
    while len(header) < 0x80:
        header.u8(0)

    song = Writer()
    song.raw(header.data())
    song.raw(rom)
    return {"mmc5_song.nsf": song.data()}
