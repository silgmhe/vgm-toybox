"""Generates x1.vgm: four notes from an X1-010 channel, with an audible wavetable behind them.

Why it exists: the X1-010 decoder (M2 in docs/desgin/midi-output-design.md) can only be checked
end to end by a song whose chip actually makes a sound - `[13]` compares what the mixer hears with
what the MIDI side says, and a silent chip proves nothing. The chip's wavetable and envelope
tables are ordinary memory in the register space (libs/libvgm/emu/cores/x1_010.c: waveform `n` is
at 0x1000 + 128 * n, envelope `n` at 128 * n), so they can be uploaded with the same 0xC8
register writes as the notes - no data block needed.

The song: 128 bytes of square wave at 0x1000, 128 bytes of "full volume" envelope at 0x80, then
four 100 ms notes on channel 1 at A4 (6.10 pitch 0x0735 at 16 MHz = 439.9 Hz).

    uv run --project tools toybox-assets x1
    ..\\..\\..\\build\\plugin\\vgm_mixer_test.exe x1.vgm 2 44100 --notes
"""

from __future__ import annotations

from .common import Writer


def generate() -> dict[str, bytes]:
    rate = 44100
    note_samples = int(rate / 10)      # 4410 = 100 ms of sound, then 100 ms of silence
    notes = 4
    total_samples = note_samples * 2 * notes
    clock = 16000000

    vgm = Writer()

    def add_wait(samples: int) -> None:
        vgm.u8(0x61)
        vgm.u16(samples)

    def add_x1(offset: int, value: int) -> None:
        # X1-010 register write: 0xC8 <offset hi> <offset lo> <data>
        vgm.u8(0xC8)
        vgm.u8((offset >> 8) & 0xFF)
        vgm.u8(offset & 0xFF)
        vgm.u8(value)

    # --- header --------------------------------------------------------------------------------
    vgm.ascii("Vgm ")                  # 0x00
    vgm.u32(0)                         # 0x04 EOF offset, patched at the end
    vgm.u32(0x161)                     # 0x08 version 1.61
    vgm.u32(0)                         # 0x0C SN76489 clock
    vgm.u32(0)                         # 0x10 YM2413 clock
    vgm.u32(0)                         # 0x14 GD3 offset
    vgm.u32(total_samples)             # 0x18 total samples
    vgm.u32(0)                         # 0x1C loop offset
    vgm.u32(0)                         # 0x20 loop samples
    vgm.u32(rate)                      # 0x24 rate
    for _ in range(0x04):
        vgm.u8(0)                      # 0x28 SN76489 feedback/shift/flags
    vgm.u32(0)                         # 0x2C YM2612 clock
    vgm.u32(0)                         # 0x30 YM2151 clock
    vgm.u32(0xCC)                      # 0x34 data offset, relative to 0x34 -> data starts at 0x100
    vgm.u32(0)                         # 0x38 Sega PCM clock
    vgm.u32(0)                         # 0x3C Sega PCM interface, unused
    while len(vgm) < 0xD8:
        vgm.u32(0)                     # 0x40 .. 0xD7: unused clocks
    vgm.u32(clock)                     # 0xD8 X1-010 clock (libvgm's _CHIPCLK_OFS entry for it)
    while len(vgm) < 0x100:
        vgm.u32(0)                     # volume/loop fields, all zero

    if len(vgm) != 0x100:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0x100")

    # --- data ----------------------------------------------------------------------------------
    # The core returns silence until its memory has been allocated (`if (info->rom == NULL) return;`
    # in seta_update), and only a ROM data block does that. Type 0x91 is the X1-010's entry in
    # libvgm's ROM table (vgmplayer_cmdhandler.cpp, _VGM_ROM_CHIPS), and the payload is memSize,
    # dataOfs, data.
    vgm.u8(0x67)
    vgm.u8(0x66)
    vgm.u8(0x91)
    vgm.u32(0x08 + 4)                  # block length: header plus the four payload bytes
    vgm.u32(0x1000)                    # memSize: enough for the whole register space
    vgm.u32(0)                         # dataOfs
    for _ in range(4):
        vgm.u8(0x00)

    # The wavetable: one square wave in block 0. Signed 8-bit, centred on zero.
    for i in range(128):
        add_x1(0x1000 + i, 0x30 if i < 64 else 0xD0)

    # The envelope table in block 1 (0x80..0xFF): both nibbles at 7 is full volume on both sides.
    for i in range(128):
        add_x1(0x80 + i, 0x77)

    add_x1(0x0005, 0x01)               # envelope number 1 -> the table uploaded above
    add_x1(0x0001, 0x00)               # waveform number 0 -> the square wave uploaded above
    add_x1(0x0002, 0x35)               # pitch low  (6.10: 0x0735 = 1845 = 439.9 Hz at 16 MHz)
    add_x1(0x0003, 0x07)               # pitch high
    add_x1(0x0000, 0x02)               # waveform mode, key off

    for _ in range(notes):
        add_x1(0x0000, 0x03)           # key on
        add_wait(note_samples)
        add_x1(0x0000, 0x02)           # key off: one note per 100 ms
        add_wait(note_samples)

    vgm.u8(0x66)

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"x1.vgm": vgm.data()}
