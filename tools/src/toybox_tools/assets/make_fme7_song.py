r"""Generates fme7_song.nsf next to this module: two seconds of one S5B (FME-7) tone channel.

Why it exists: the S5B was instantiated and given tracks, but a track only means something if the
chip reaches it. No FME7 NSF was available to test with, so the file is assembled here.

The S5B takes its registers through a pair of addresses: $C000 selects the register number and
$E000 writes the value. Register 0x00/0x01 are channel A's period, 0x07 is the mixer (a cleared
bit enables a channel), and 0x08..0x0A are the three amplitudes.

    uv run --project tools toybox-assets fme7
    ..\..\..\build\plugin\vgm_mixer_test.exe fme7_song.nsf 1 44100 --tracks

Expect eight tracks: the five 2A03 ones, all silent, and Square 1..3, of which the first carries
the tone.
"""

from __future__ import annotations

from .common import Writer


def _emit(rom: Writer, *values: int) -> None:
    for value in values:
        rom.u8(value)


def _reg(rom: Writer, index: int, value: int) -> None:
    _emit(rom, 0xA9, index, 0x8D, 0x00, 0xC0)  # LDA #index : STA $C000 - select
    _emit(rom, 0xA9, value, 0x8D, 0x00, 0xE0)  # LDA #value : STA $E000 - write


def _build_rom() -> tuple[Writer, int]:
    rom = Writer()

    # --- INIT at $8000 --------------------------------------------------------------------------
    _reg(rom, 0x07, 0x38)  # mixer: tones A, B and C on, no noise
    _reg(rom, 0x00, 0x00)  # channel A period low
    _reg(rom, 0x01, 0x01)  # channel A period high -> 0x0100
    _reg(rom, 0x08, 0x0F)  # channel A volume, full
    _emit(rom, 0x60)  # RTS

    play_address = 0x8000 + len(rom)
    _emit(rom, 0x60)  # PLAY: RTS - the tone sustains on its own

    return rom, play_address


def _build_header(play_address: int) -> Writer:
    header = Writer()
    header.ascii("NESM")
    header.u8(0x1A)
    header.u8(1)
    header.u8(1)
    header.u8(1)

    header.u16(0x8000)
    header.u16(0x8000)
    header.u16(play_address)

    header.ascii("FME7 tone")
    while len(header) < 0x6E:
        header.u8(0)
    header.u16(16666)
    while len(header) < 0x78:
        header.u8(0)
    header.u16(19997)
    header.u8(0x20)  # chip flags: bit 5 declares the S5B / FME-7
    while len(header) < 0x80:
        header.u8(0)

    return header


def generate() -> dict[str, bytes]:
    rom, play_address = _build_rom()
    header = _build_header(play_address)
    return {"fme7_song.nsf": header.data() + rom.data()}
