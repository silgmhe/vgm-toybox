"""Generates loop.vgm: one FM voice playing twenty short notes, with the song's own loop point
declared in the header.

Why it exists: `PlaybackEngineTest` `[12]` checks that MIDI keeps coming when the song loops - the
event list covers one pass, and the engine folds the play position back into it at every repeat.
A song without a loop point cannot show that, so the check printed "no loop point in this song -
loop check skipped" for every asset in the repository and has never actually run (M1.1 in
docs/desgin/midi-output-design.md).

Layout: 50 ms of lead-in (so the loop point is not zero), then 20 bursts of
"key on / 50 ms / key off / 50 ms" = 88200 samples = 2 s of loop body. The header declares the
loop with the two fields libvgm reads (libs/libvgm/player/vgmplayer.cpp, ParseHeader): the loop
offset at 0x1C, relative to 0x1C, and the loop length in samples at 0x20. Both have to be right -
a zero length is ignored, and an offset outside the data area is dropped with a warning.

The header is a full 0x100 bytes (VGM 1.61's own data offset), not the 0x40 the other assets use:
libvgm reads the loop base count from byte 0x7E and the loop modifier from 0x7F, which with a
0x40-byte header would be command bytes. A non-zero base count would silently cut the repeats the
test asks for.

    uv run --project tools toybox-assets loop
    build/plugin/vgm_mixer_test loop.vgm 2 44100 --notes
"""

from __future__ import annotations

from .common import Writer


def _add_wait(song: Writer, samples: int) -> None:
    song.u8(0x61)
    song.u16(samples)


def _add_ym(song: Writer, register: int, value: int) -> None:
    song.u8(0x52)
    song.u8(register)
    song.u8(value)


def generate() -> dict[str, bytes]:
    rate = 44100
    note_samples = int(rate / 20)               # 2205 samples = 50 ms per half note
    lead_in = note_samples                      # 50 ms before the loop point
    notes = 20
    loop_samples = note_samples * 2 * notes     # 88200 = 2 s
    total_samples = lead_in + loop_samples
    clock = 7670453

    song = Writer()

    # --- header -------------------------------------------------------------------------------
    song.ascii("Vgm ")                          # 0x00
    song.u32(0)                                 # 0x04 EOF offset, patched at the end
    song.u32(0x161)                             # 0x08 version 1.61
    song.u32(0)                                 # 0x0C SN76489 clock
    song.u32(0)                                 # 0x10 YM2413 clock
    song.u32(0)                                 # 0x14 GD3 offset
    song.u32(total_samples)                     # 0x18 total samples
    song.u32(0)                                 # 0x1C loop offset, patched once the data offset is known
    song.u32(loop_samples)                      # 0x20 loop samples
    song.u32(rate)                              # 0x24 rate
    for _ in range(0x04):
        song.u8(0)                              # 0x28 SN76489 feedback/shift/flags
    song.u32(clock)                             # 0x2C YM2612 clock
    song.u32(0)                                 # 0x30 YM2151 clock
    song.u32(0xCC)                              # 0x34 data offset, relative to 0x34 -> data starts at 0x100
    song.u32(0)                                 # 0x38 Sega PCM clock
    song.u32(0)                                 # 0x3C Sega PCM interface, unused
    # 0x40 .. 0x7B: clocks of the chips this asset does not use
    while len(song) < 0x7C:
        song.u32(0)
    song.u8(0)                                  # 0x7C volume gain: 0 dB
    song.u8(0)                                  # 0x7D reserved
    song.u8(0)                                  # 0x7E loop base: 0 (a repeat count of 2 has to stay 2)
    song.u8(0)                                  # 0x7F loop modifier: 0
    while len(song) < 0x100:
        song.u32(0)

    if len(song) != 0x100:
        raise ValueError(f"header is {len(song)} bytes, expected 0x100")

    # --- data ---------------------------------------------------------------------------------
    # One FM voice on channel 1, algorithm 4 (all four operators are carriers, so the patch needs
    # no thought about which one reaches the output). The notes are the MIDI the loop test counts.
    _add_ym(song, 0x28, 0x00)                   # all keys off
    for op in range(4):
        base = op * 4
        _add_ym(song, 0x30 + base, 0x00)        # DT/MULT
        _add_ym(song, 0x40 + base, 0x20)        # total level: audible
        _add_ym(song, 0x50 + base, 0x1F)        # attack rate: audible at once
        _add_ym(song, 0x60 + base, 0x00)        # decay rate: the note holds
        _add_ym(song, 0x70 + base, 0x00)        # sustain rate
        _add_ym(song, 0x80 + base, 0x0F)        # sustain level 0, release rate 15
    _add_ym(song, 0xB0, 0x04)                   # feedback 0, algorithm 4
    _add_ym(song, 0xA4, 0x22)                   # block 4, f-number high
    _add_ym(song, 0xA0, 0x1D)                   # f-number low -> A4

    _add_wait(song, lead_in)                    # silence before the loop point

    loop_start = len(song)
    for _ in range(notes):
        _add_ym(song, 0x28, 0xF0)               # key on FM 1
        _add_wait(song, note_samples)
        _add_ym(song, 0x28, 0x00)               # key off: one note per burst
        _add_wait(song, note_samples)

    song.u8(0x66)                               # end of sound data

    song.patch_u32(4, len(song) - 4)            # EOF offset
    # The loop offset is relative to the header field itself, not to the data area.
    song.patch_u32(0x1C, loop_start - 0x1C)

    return {"loop.vgm": song.data()}
