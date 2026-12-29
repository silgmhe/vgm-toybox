r"""Generates fds_song.nsf next to this module: a two-second FDS tone and nothing else.

Why it exists: the Famicom Disk System's wavetable channel was never instantiated by the player,
so an FDS song lost its only expansion voice to silence - audible in neither the plain nor the
mixer path (see docs/review/2026-10-25-nsf-playback-experience.md). This asset is the smallest
file that proves the wiring: a hand-assembled INIT that writes the wavetable and a frequency, and
a PLAY that does nothing, which is all an FDS needs to keep sounding.

Header offsets follow this repository's reader, formats/nsf/NsfFile.h.

    uv run --project tools toybox-assets fds
    ..\..\..\build\plugin\vgm_mixer_test.exe fds_song.nsf 1 44100 --tracks

Expect six tracks: the five 2A03 ones, all silent, and "FDS" with a non-zero RMS.
"""

from __future__ import annotations

from .common import Writer


def _emit(rom: Writer, *values: int) -> None:
    for value in values:
        rom.u8(value)


def _build_rom() -> tuple[Writer, int]:
    rom = Writer()

    # --- INIT at $8000 --------------------------------------------------------------------------
    _emit(rom, 0xA9, 0x02, 0x8D, 0x23, 0x40)  # LDA #$02 : STA $4023  - FDS master I/O on, sound on
    _emit(rom, 0xA9, 0x80, 0x8D, 0x89, 0x40)  # LDA #$80 : STA $4089  - wavetable writes enabled

    # The 64-byte wavetable, one STA per byte at $4040 + i. A ramp is the simplest shape that is not flat.
    for i in range(64):
        value = (i * 4) & 0x3F
        _emit(rom, 0xA9, value, 0x8D, 0x40 + i, 0x40)

    _emit(rom, 0xA9, 0x00, 0x8D, 0x89, 0x40)  # LDA #$00 : STA $4089  - wavetable writes off
    _emit(rom, 0xA9, 0x80, 0x8D, 0x84, 0x40)  # LDA #$80 : STA $4084  - mod envelope off (no modulation)
    _emit(rom, 0xA9, 0x80, 0x8D, 0x87, 0x40)  # LDA #$80 : STA $4087  - mod halt
    _emit(rom, 0xA9, 0xBF, 0x8D, 0x80, 0x40)  # LDA #$BF : STA $4080  - volume envelope off, level 3F
    _emit(rom, 0xA9, 0x00, 0x8D, 0x82, 0x40)  # LDA #$00 : STA $4082  - frequency low
    _emit(rom, 0xA9, 0x03, 0x8D, 0x83, 0x40)  # LDA #$03 : STA $4083  - frequency high -> 0x300
    _emit(rom, 0xA9, 0x03, 0x8D, 0x8A, 0x40)  # LDA #$03 : STA $408A  - master volume
    _emit(rom, 0x60)                          # RTS

    play_address = 0x8000 + len(rom)
    _emit(rom, 0x60)                          # PLAY: RTS - the FDS sounds on its own

    return rom, play_address


def _build_header(play_address: int) -> Writer:
    # --- the NSF 1 header -----------------------------------------------------------------------
    header = Writer()
    header.ascii("NESM")
    header.u8(0x1A)                           # 0x04 signature
    header.u8(1)                              # 0x05 version
    header.u8(1)                              # 0x06 total songs
    header.u8(1)                              # 0x07 starting song

    header.u16(0x8000)                        # 0x08 load address
    header.u16(0x8000)                        # 0x0A init address
    header.u16(play_address)                  # 0x0C play address

    header.ascii("FDS tone")
    while len(header) < 0x6E:
        header.u8(0)
    header.u16(16666)                         # 0x6E NTSC speed, microseconds per frame
    while len(header) < 0x78:
        header.u8(0)
    header.u16(19997)                         # 0x78 PAL speed
    header.u8(0x04)                           # 0x7A chip flags: bit 2 declares the FDS
    while len(header) < 0x80:
        header.u8(0)

    return header


def generate() -> dict[str, bytes]:
    rom, play_address = _build_rom()
    header = _build_header(play_address)
    return {"fds_song.nsf": header.data() + rom.data()}
