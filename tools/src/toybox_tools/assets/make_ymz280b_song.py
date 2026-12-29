"""Generates ymz280b.vgm: four sample hits from a YMZ280B voice, with an audible 8-bit PCM
waveform behind them.

Why it exists: the YMZ280B decoder (M3 in docs/desgin/midi-output-design.md) reports one-shot
triggers, and a trigger can only be checked end to end against a chip that actually makes a
sound - `[13]` compares the mixer's level with the MIDI side. Two chip details drive the layout:

  * the core returns silence until a ROM data block has allocated its memory, so the file carries
    a 0x67 block of type 0x86 (libvgm's _VGM_ROM_CHIPS entry for the chip);
  * a register write is one VGM command: "5D <reg> <data>". The chip's byte-wide bus needs an
    offset-0 select / offset-1 write pair, but VGM carries the resolved register number in `aa`
    (verified against real rips: 0x5D 0x0D 0x20, 0x5D 0x6C 0xBD, ...), and the core re-creates
    that latch internally.

Voice 0 is set up for 8-bit PCM (mode 2, bits 5-6 of register 0x01), sample 0..0x1000 of the ROM,
full level, and keyed on four times for 100 ms each. Global key-on enable (register 0x80 bit 7)
has to be set first, or the core ignores every key-on.

    uv run --project tools toybox-assets ymz280b
    ..\\..\\..\\build\\plugin\\vgm_mixer_test.exe ymz280b.vgm 2 44100 --notes
"""

from __future__ import annotations

from .common import Writer


def generate() -> dict[str, bytes]:
    rate = 44100
    note_samples = int(rate / 10)      # 4410 = 100 ms of sound, then 100 ms of silence
    notes = 4
    total_samples = note_samples * 2 * notes
    clock = 16934400

    vgm = Writer()

    def add_wait(samples: int) -> None:
        vgm.u8(0x61)
        vgm.u16(samples)

    def add_reg(reg: int, value: int) -> None:
        vgm.u8(0x5D)
        vgm.u8(reg)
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
    while len(vgm) < 0x68:
        vgm.u32(0)                     # 0x40 .. 0x67: unused clocks
    vgm.u32(clock)                     # 0x68 YMZ280B clock (libvgm's _CHIPCLK_OFS entry for it)
    while len(vgm) < 0x100:
        vgm.u32(0)

    if len(vgm) != 0x100:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0x100")

    # --- data ----------------------------------------------------------------------------------
    # The sample: 8-bit signed PCM, a square wave. Without a ROM block the core stays silent.
    # libvgm counts the block length from after the 4-byte length field, i.e. it includes the 8-byte
    # memSize/dataOfs header and then advances by that length - so memSize + dataOfs + sample has to
    # be exactly the value written in the length field, or the parser resumes in the middle of the
    # sample and every following command is off by a byte (that is how the register writes first
    # came out shifted here). The sample is 0x1000 - 8 for that reason.
    block_size = 0x1000
    sample_size = block_size - 8
    vgm.u8(0x67)
    vgm.u8(0x66)
    vgm.u8(0x86)
    vgm.u32(block_size)
    vgm.u32(block_size)                # memSize
    vgm.u32(0)                         # dataOfs
    for i in range(sample_size):
        vgm.u8(0x40 if (i % 16) < 8 else 0xC0)

    # 0xFF: bit 7 key-on enable; bit 6 stays 0, the ROM is read from the data block, not through an
    # external handler (which does not exist here)
    add_reg(0xFF, 0x80)
    add_reg(0x20, 0x00)                # start address high
    add_reg(0x40, 0x00)                # start address middle
    add_reg(0x60, 0x00)                # start address low
    add_reg(0x23, 0x00)                # stop address high
    add_reg(0x43, 0x08)                # stop address middle -> 0x1000
    add_reg(0x63, 0x00)                # stop address low
    add_reg(0x03, 0x08)                # pan: middle
    add_reg(0x02, 0xFF)                # total level: audible
    add_reg(0x00, 0x00)                # pitch low
    add_reg(0x01, 0xC1)                # pitch high bit + mode 2 (8-bit PCM), key off

    for _ in range(notes):
        add_reg(0x01, 0xC1)            # key on (bit 7) with the same mode and pitch
        add_wait(note_samples)
        add_reg(0x01, 0x41)            # key off, mode and pitch unchanged
        add_wait(note_samples)

    vgm.u8(0x66)

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"ymz280b.vgm": vgm.data()}
