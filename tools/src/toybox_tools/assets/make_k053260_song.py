r"""Generates k053260.vgm next to this module: two K053260 voices, four hits each - one melodic,
one percussion - out of a ROM block.

Why it exists: the K053260 (M4 in docs/desgin/midi-output-design.md) is the third sampled player
and the first whose registers say how long a note is, but three things about it are easy to get
wrong and each one is what this asset pins down:

  the key mask        offset 0x28 is a four-bit level register: a voice starts on the rising edge
                      of its bit and stops when the bit is cleared. Writing a bit that is already
                      set is not a second note, and writing the voice's own registers is not a
                      key-on at all.
  the length register  a non-looping voice plays `length` bytes from `start + 1` (the core's
                      documented pre-increment) and then stops by itself - no key-off needed.
                      Both voices here last 1024 bytes, i.e. 36 ms at 28156 bytes a second, so
                      four notes need four key-ons and nothing else.
  the pitch            pitch is 12 bits and the rate is `pitch * clock / 262144` bytes a second
                      at clock 3.579545 MHz. Taken against the 64-byte cycle of voice 0's sample
                      that is 440 Hz (A4, MIDI 69).

The two voices also cover the two things a sampled voice can be: voice 0 plays a periodic
waveform and must come out as A4; voice 1 plays noise, which has no period, so it must come out
as the C4 drum trigger instead of a made-up pitch (these boards put their drums on the same four
voices as the music - the Vendetta title demo in test_file/K053260 does exactly that).

The ROM block is type 0x92's neighbour: 0x8E is the K053260's entry in libvgm's ROM table
(vgmplayer_cmdhandler.cpp, _VGM_ROM_CHIPS). The core returns silence until the memory exists
(`if ((info->mode & 2) && info->rom != NULL)`), and the control register 0x2F has to enable the
output as well, so a song without either proves nothing about the audio.

    uv run --project tools toybox-assets k053260
    ..\..\..\build\plugin\vgm_mixer_test.exe k053260.vgm 2 44100 --notes
"""

from __future__ import annotations

from .common import Writer

ROM_SIZE = 0x10000


def _add_wait(vgm: Writer, samples: int) -> None:
    vgm.u8(0x61)
    vgm.u16(samples)


def _add_k053260(vgm: Writer, offset: int, value: int) -> None:
    """K053260 register write: 0xBA <offset> <data>, the chip's own 8-bit address/data pair."""
    vgm.u8(0xBA)
    vgm.u8(offset)
    vgm.u8(value)


def _add_k053260_voice(
    vgm: Writer, voice: int, pitch: int, length: int, start: int, volume: int
) -> None:
    """One voice's four registers: pitch (12 bits), length (16 bits), start (21 bits), volume (7 bits)."""
    base = 0x08 + voice * 8
    _add_k053260(vgm, base + 0, pitch & 0xFF)
    _add_k053260(vgm, base + 1, (pitch >> 8) & 0x0F)
    _add_k053260(vgm, base + 2, length & 0xFF)
    _add_k053260(vgm, base + 3, (length >> 8) & 0xFF)
    _add_k053260(vgm, base + 4, start & 0xFF)
    _add_k053260(vgm, base + 5, (start >> 8) & 0xFF)
    _add_k053260(vgm, base + 6, (start >> 16) & 0x1F)
    _add_k053260(vgm, base + 7, volume)


def _add_rom_block(vgm: Writer, rom_offset: int, payload: bytes) -> None:
    vgm.u8(0x67)
    vgm.u8(0x66)
    vgm.u8(0x8E)
    vgm.u32(8 + len(payload))
    vgm.u32(ROM_SIZE)
    vgm.u32(rom_offset)
    vgm.raw(payload)


def _tone(length: int, cycle: int) -> bytes:
    tone = bytearray(length)
    for i in range(length):
        tone[i] = 0x50 if (i % cycle) < (cycle // 2) else 0xB0
    return bytes(tone)


def _noise(length: int) -> bytes:
    seed = 987654321
    noise = bytearray(length)
    for i in range(length):
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
        noise[i] = (seed >> 16) & 0xFF
    return bytes(noise)


def _write_header(vgm: Writer, rate: int, total_samples: int, clock: int) -> None:
    vgm.ascii("Vgm ")  # 0x00
    vgm.u32(0)  # 0x04 EOF offset, patched at the end
    vgm.u32(0x161)  # 0x08 version 1.61
    vgm.u32(0)  # 0x0C SN76489 clock
    vgm.u32(0)  # 0x10 YM2413 clock
    vgm.u32(0)  # 0x14 GD3 offset
    vgm.u32(total_samples)  # 0x18 total samples
    vgm.u32(0)  # 0x1C loop offset
    vgm.u32(0)  # 0x20 loop samples
    vgm.u32(rate)  # 0x24 rate
    for _ in range(0x04):
        vgm.u8(0)  # 0x28 SN76489 feedback/shift/flags
    vgm.u32(0)  # 0x2C YM2612 clock
    vgm.u32(0)  # 0x30 YM2151 clock
    vgm.u32(0xCC)  # 0x34 data offset, relative to 0x34 -> data starts at 0x100
    vgm.u32(0)  # 0x38 Sega PCM clock
    vgm.u32(0)  # 0x3C Sega PCM interface, unused
    while len(vgm) < 0x94:
        vgm.u32(0)  # 0x40 .. 0x93: unused clocks
    vgm.u16(0)  # 0x94 K051649 clock, unused
    vgm.u16(0)  # 0x96 C140 banking type, unused here
    while len(vgm) < 0xAC:
        vgm.u8(0)  # 0x98 .. 0xAB: C140 and friends
    vgm.u32(clock)  # 0xAC K053260 clock
    while len(vgm) < 0x100:
        vgm.u32(0)  # volume/loop fields, all zero

    if len(vgm) != 0x100:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0x100")


def generate() -> dict[str, bytes]:
    rate = 44100
    clock = 3579545
    note_samples = rate // 10  # 4410 = 100 ms of sound, then 100 ms of silence
    notes = 4
    total_samples = note_samples * 2 * notes

    pitch = 2062  # 28156 bytes/s at 3.579545 MHz
    cycle = 64  # 28156 / 64 = 440 Hz, A4
    length = 1024  # 16 cycles, and 36 ms of sound
    start0 = 0x0FFF  # the core fetches start + 1 first
    start1 = 0x1FFF

    vgm = Writer()
    _write_header(vgm, rate, total_samples, clock)

    # Two blocks at their own offsets, unioned by MidiSegmentBuilder's assembleRom(): a 64-byte
    # periodic waveform for the melodic voice and noise for the percussion one.
    _add_rom_block(vgm, 0x1000, _tone(length, cycle))
    _add_rom_block(vgm, 0x2000, _noise(length))

    _add_k053260(vgm, 0x2F, 0x06)  # control: sound output enabled
    _add_k053260(vgm, 0x2C, 0x24)  # pan voices 0/1: both centre (pan 0 would be silent)
    _add_k053260_voice(vgm, 0, pitch, length, start0, 0x7F)
    _add_k053260_voice(vgm, 1, pitch, length, start1, 0x7F)

    for _ in range(notes):
        _add_k053260(vgm, 0x28, 0x03)  # key mask: both voices on a rising edge
        _add_wait(vgm, note_samples)
        _add_k053260(vgm, 0x28, 0x00)  # both off
        _add_wait(vgm, note_samples)

    vgm.u8(0x66)
    vgm.patch_u32(4, len(vgm) - 4)
    return {"k053260.vgm": vgm.data()}
