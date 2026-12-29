"""Generates qsound.vgm: two QSound voices, four notes each - one melodic, one percussion -
played out of a ROM block.

Why it exists: the QSound (M4 in docs/desgin/midi-output-design.md) is the fifth sampled player and
the one with no key bit at all. Three things about it are easy to get wrong, and this asset pins
down one of each:

  the key              a voice sounds while its rate and its volume are both non-zero; there is no
                       key-on register. The driver writes the start/end/volume and then the rate,
                       and silences the voice by writing the rate back to zero. A decoder looking
                       for a key bit plays nothing (this asset produced silence until the rising
                       edge of the rate was used); one that ignores the zero write never stops.
  the bank register    offset (n<<3)+0 writes the bank of voice n+1, not of voice n (the core's
                       init_register_map). Both voices here stay in bank 0, so the value only has
                       to arrive, but a decoder that gives it to the wrong voice reads the wrong
                       sample as soon as a driver banks.
  the pitch            the rate is 4.12 fixed point added to a 28-bit position, so a voice
                       advances rate/4096 bytes per output sample at clock/2/1248. With the VGM's
                       4 MHz clock normalised to 60 MHz that is 24038 bytes a second at rate
                       0x1000, and a 55-byte cycle is 437 Hz - A4.

The two voices also cover the two things a sampled voice can be: voice 0 plays a periodic waveform
and must come out as A4; voice 1 plays noise, which has no period, so it must come out as the C4
drum trigger rather than a pitch the correlator invented (Street Fighter II's drum kit lives on
these same sixteen voices).

The ROM block type is 0x8F - the QSound's entry in libvgm's ROM table (vgmplayer_cmdhandler.cpp,
_VGM_ROM_CHIPS).

    uv run --project tools toybox-assets qsound
    ..\\..\\..\\build\\plugin\\vgm_mixer_test.exe qsound.vgm 2 44100 --notes
"""

from __future__ import annotations

from .common import Writer


def _add_wait(w: Writer, samples: int) -> None:
    w.u8(0x61)
    w.u16(samples)


def _add_qsound(w: Writer, offset: int, value: int) -> None:
    # QSound register write: 0xC4 <value high> <value low> <offset>.
    w.u8(0xC4)
    w.u8((value >> 8) & 0xFF)
    w.u8(value & 0xFF)
    w.u8(offset)


def _add_qsound_voice(w: Writer, voice: int, start: int, end: int) -> None:
    # One voice: pan centre, start, end, no loop, full-scale volume - and no rate, because the
    # rate write is what starts (and stops) the voice.
    base = voice * 8
    _add_qsound(w, 0x80 + voice, 0x0120)   # pan centre
    _add_qsound(w, base + 1, start)        # start
    _add_qsound(w, base + 5, end)          # end
    _add_qsound(w, base + 4, 0x0000)       # no loop
    _add_qsound(w, base + 6, 0x4000)       # volume, full scale


def _add_rom_block(w: Writer, rom_size: int, rom_offset: int, payload: bytes) -> None:
    w.u8(0x67)
    w.u8(0x66)
    w.u8(0x8F)
    w.u32(8 + len(payload))
    w.u32(rom_size)
    w.u32(rom_offset)
    w.raw(payload)


def generate() -> dict[str, bytes]:
    rate = 44100
    note_samples = int(rate / 10)
    notes = 4
    total_samples = note_samples * 2 * notes

    pitch_rate = 0x1000                # one byte per output sample
    cycle = 55                         # 24038 / 55 = 437 Hz, A4
    length = 2048                      # 85 ms
    start0 = 0x1000
    start1 = 0x2000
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
    vgm.u32(0)                         # 0x38 Sega PCM clock
    vgm.u32(0)                         # 0x3C Sega PCM interface, unused
    while len(vgm) < 0x94:
        vgm.u32(0)                     # 0x40 .. 0x93: unused clocks
    vgm.u16(0)                         # 0x94 K051649 clock, unused
    vgm.u8(0x00)                       # 0x96 C140 banking type
    vgm.u8(0x00)                       # 0x97
    while len(vgm) < 0xB4:
        vgm.u8(0)                      # 0x98 .. 0xB3: MSM6295/C140/K053260
    vgm.u32(4000000)                   # 0xB4 QSound clock (the classic form; libvgm normalises it to 60 MHz)
    while len(vgm) < 0x100:
        vgm.u32(0)                     # 0xB8 .. 0xFF: volume/loop fields

    if len(vgm) != 0x100:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0x100")

    # --- ROM ----------------------------------------------------------------------------------
    # Two blocks at their own offsets, unioned by the builder's assembleRom(): a 55-byte periodic
    # waveform for the melodic voice and noise for the percussion one.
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
    _add_qsound_voice(vgm, 0, start0, start0 + length)
    _add_qsound_voice(vgm, 1, start1, start1 + length)

    for _ in range(notes):
        _add_qsound(vgm, 0x02, pitch_rate)   # voice 0: rate -> key on
        _add_qsound(vgm, 0x0A, pitch_rate)   # voice 1
        _add_wait(vgm, note_samples)
        _add_qsound(vgm, 0x02, 0x0000)       # rate 0 -> key off
        _add_qsound(vgm, 0x0A, 0x0000)
        _add_wait(vgm, note_samples)

    vgm.u8(0x66)

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"qsound.vgm": vgm.data()}
