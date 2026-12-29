"""Generates segapcm.vgm: two Sega PCM voices, four notes each - one melodic, one percussion -
played out of a ROM block.

Why it exists: the Sega PCM (M4 in docs/desgin/midi-output-design.md) keeps its playback state in
the register RAM the driver writes through command 0xC0, and three things about it are easy to get
wrong:

  the address      the 24-bit position's low byte is the chip's own fraction, so the byte address is
                   (reg 0x85 << 8) | reg 0x84. A start of 0x4000 is mid 0x00, high 0x40.
  the end          reg 8n+6 counts 256-byte units and the core compares `addr >> 16` against
                   `reg + 1`, so 0x47 ends the sample at 0x4800 - two kilobytes after 0x4000.
  the rate         the position advances `pitch` in 1/256-byte units per output sample at
                   clock/128, so the byte rate is pitch * clock / 32768. At the Galaxy Force II
                   clock (4,026,987 Hz) pitch 29 is 3563 bytes a second and a 16-byte cycle is A3.

Voice 0 plays the periodic waveform and must come out as A3. Voice 1 plays noise, which has no
period, so it must come out as the C4 drum trigger - Galaxy Force II's slap bass and its drums ride
the same sixteen voices.

The ROM block type is 0x80 and the command is 0xC0 (`C0 <offset low> <offset high> <value>`).

    uv run --project tools toybox-assets segapcm
    ..\\..\\..\\build\\plugin\\vgm_mixer_test.exe segapcm.vgm 2 44100 --notes
"""

from __future__ import annotations

from .common import Writer


def _add_wait(w: Writer, samples: int) -> None:
    w.u8(0x61)
    w.u16(samples)


def _add_sega_pcm(w: Writer, offset: int, value: int) -> None:
    # Sega PCM: a byte of the register RAM at a 16-bit offset.
    w.u8(0xC0)
    w.u8(offset & 0xFF)
    w.u8((offset >> 8) & 0xFF)
    w.u8(value)


def _add_sega_voice(w: Writer, channel: int, start: int, pitch: int, end_reg: int, control: int) -> None:
    # Volume, end, pitch, current address - then the control byte that starts (0x02) or stops (0x01).
    low = channel * 8
    high = 0x80 + channel * 8
    _add_sega_pcm(w, low + 2, 0x7F)
    _add_sega_pcm(w, low + 3, 0x7F)
    _add_sega_pcm(w, low + 6, end_reg)
    _add_sega_pcm(w, low + 7, pitch)
    _add_sega_pcm(w, high + 4, start & 0xFF)
    _add_sega_pcm(w, high + 5, (start >> 8) & 0xFF)
    _add_sega_pcm(w, high + 6, control)


def _add_rom_block(w: Writer, rom_size: int, rom_offset: int, payload: bytes) -> None:
    w.u8(0x67)
    w.u8(0x66)
    w.u8(0x80)
    w.u32(8 + len(payload))
    w.u32(rom_size)
    w.u32(rom_offset)
    w.raw(payload)


def generate() -> dict[str, bytes]:
    rate = 44100
    clock = 4026987
    note_samples = int(rate / 10)
    notes = 4
    total_samples = note_samples * 2 * notes

    pitch = 29                         # 29 * 4026987 / 32768 = 3563 bytes a second
    cycle = 16                         # 3563 / 16 = 222.7 Hz, A3
    length = 2048
    start0 = 0x4000
    start1 = 0x5000
    rom_size = 0x10000

    vgm = Writer()

    # --- header -------------------------------------------------------------------------------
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
    vgm.u32(clock)                     # 0x38 Sega PCM clock
    vgm.u32(0x0D)                      # 0x3C Sega PCM bank shift, as Galaxy Force II's header has it
    vgm.u32(0)                         # 0x40 Sega PCM interface / bank mask
    while len(vgm) < 0x100:
        vgm.u32(0)

    if len(vgm) != 0x100:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0x100")

    # --- ROM ----------------------------------------------------------------------------------
    tone = bytearray(length)
    for i in range(length):
        tone[i] = 0x50 if (i % cycle) < (cycle / 2) else 0xB0

    seed = 987654321
    noise = bytearray(length)
    for i in range(length):
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
        noise[i] = (seed >> 16) & 0xFF

    _add_rom_block(vgm, rom_size, start0, bytes(tone))
    _add_rom_block(vgm, rom_size, start1, bytes(noise))

    # --- voices -------------------------------------------------------------------------------
    end0 = ((start0 + length) // 256 - 1) & 0xFF   # (reg + 1) * 256 is the end byte address
    end1 = ((start1 + length) // 256 - 1) & 0xFF

    for _ in range(notes):
        _add_sega_voice(vgm, 0, start0, pitch, end0, 0x02)   # start, no loop
        _add_sega_voice(vgm, 1, start1, pitch, end1, 0x02)
        _add_wait(vgm, note_samples)
        _add_sega_voice(vgm, 0, start0, pitch, end0, 0x01)   # control bit 0 set: key off
        _add_sega_voice(vgm, 1, start1, pitch, end1, 0x01)
        _add_wait(vgm, note_samples)

    vgm.u8(0x66)

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"segapcm.vgm": vgm.data()}
