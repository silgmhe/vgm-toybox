"""Generates opx.vgm: two four-operator YMF271 groups in FM mode, four notes each, one group an
octave above the other.

Why it exists: the YMF271 decoder (M3 in docs/desgin/midi-output-design.md) is tested in
vgm_chip_test against register streams this repository writes itself. That proves the decoder
agrees with its own reading of the chip; it does not prove the file path - the 0xD1 command, the
chip instance in bit 7 of the port byte, the bank left in the low seven bits, and a track that
the mixer can mute - works end to end. `[13]` compares what the mixer hears with what the MIDI
side says, so the song has to make the chip sound.

The chip: a group is four slots in four banks. Under sync mode 0 (the reset default) a write to
bank 0 copies the synced registers (key-on, pitch, algorithm, levels) into the other three banks,
so the pitch and the key-on only travel on port 0. Total level is per slot rather than synced and
is written on all four banks, otherwise every operator keeps the 0x7F silence default.

The notes: block 4 and fns 0x51C at 16.934 MHz is 440.25 Hz (the core's base rate is clock / 384 =
44100, and the phase step divides by 2^28), i.e. A4 on group 0; block 5 gives A5 on group 1.

    uv run --project tools toybox-assets opx
    build/plugin/vgm_mixer_test opx.vgm 2 44100 --notes
"""

from __future__ import annotations

from .common import Writer


def _add_wait(song: Writer, samples: int) -> None:
    song.u8(0x61)
    song.u16(samples)


def _add_opx(song: Writer, bank: int, address: int, value: int) -> None:
    # YMF271 register write: 0xD1 <chip 1 bit | bank 7 bits> <address> <data>. The address's low
    # nibble is the group, and 3/7/11/15 are holes (ymf271.c's fm_tab), so the two groups here are
    # 0 and 1.
    song.u8(0xD1)
    song.u8(bank)
    song.u8(address)
    song.u8(value)


def _add_rom_block(song: Writer, block_type: int, mem_size: int, data_offset: int, data: bytes) -> None:
    # ROM data block (0x67 0x66 <type> <len> <memSize> <dataOfs> <data...>). Type 0x85 is the
    # YMF271's external sample memory, and the core mutes every group - the FM ones included -
    # while that memory has not been allocated (`ymf271_update` skips a group whose
    # chip->mem_base is NULL), so a song that only wants FM still has to hand the chip a ROM block
    # or it plays silence.
    song.u8(0x67)
    song.u8(0x66)
    song.u8(block_type)
    song.u32(len(data) + 8)
    song.u32(mem_size)
    song.u32(data_offset)
    song.raw(data)


def _setup_opx_group(song: Writer, group: int, block: int, fns_low: int) -> None:
    # multiple 1 and total level 0 on every operator: a modulator at 0x7F is silent, and so is a
    # carrier, and which one carries depends on the algorithm.
    # 0x5 and 0x8 are per slot rather than synced, so they go to all four banks:
    #   attack rate 31  - a key-on starts the envelope at -60 dB, and at rate 0 it never rises,
    #                     which is silence even though the core acknowledges the key-on
    #   release rate 15 - the key-off has to bring the volume down, or the note only ends when
    #                     the stream does
    #   sustain level 0 - the high nibble of 0x8, no extra decay after the attack
    # total level 0x08 rather than 0x00: two groups at full scale add up past 1.0, and a clipped
    # reference WAV says nothing about whether the chip is distorting.
    for bank in range(4):
        _add_opx(song, bank, 0x30 | group, 0x01)
        _add_opx(song, bank, 0x40 | group, 0x08)
        _add_opx(song, bank, 0x50 | group, 0x1F)
        _add_opx(song, bank, 0x80 | group, 0x0F)
    _add_opx(song, 0, 0xC0 | group, 0x00)       # algorithm 0: only S4 (bank 3) reaches the output
    _add_opx(song, 0, 0xA0 | group, block)      # block in the high nibble, fns bits 8-11 below
    _add_opx(song, 0, 0x90 | group, fns_low)    # 0x9 latches fns and is what copies it to the banks


def generate() -> dict[str, bytes]:
    rate = 44100
    note_samples = 8820                         # 200 ms of sound
    gap_samples = 4410                          # 100 ms of silence
    notes = 4
    total_samples = (note_samples + gap_samples) * notes
    clock = 16934400

    song = Writer()

    # --- header -------------------------------------------------------------------------------
    song.ascii("Vgm ")                          # 0x00
    song.u32(0)                                 # 0x04 EOF offset, patched at the end
    song.u32(0x171)                             # 0x08 version 1.71 (the YMF271 clock field arrived in 1.51)
    song.u32(0)                                 # 0x0C SN76489 clock
    song.u32(0)                                 # 0x10 YM2413 clock
    song.u32(0)                                 # 0x14 GD3 offset
    song.u32(total_samples)                     # 0x18 total samples
    song.u32(0)                                 # 0x1C loop offset
    song.u32(0)                                 # 0x20 loop samples
    song.u32(rate)                              # 0x24 rate
    for _ in range(0x04):
        song.u8(0)                              # 0x28 SN76489 feedback/shift/flags
    song.u32(0)                                 # 0x2C YM2612 clock
    song.u32(0)                                 # 0x30 YM2151 clock
    song.u32(0xCC)                              # 0x34 data offset, relative to 0x34 -> data starts at 0x100
    song.u32(0)                                 # 0x38 Sega PCM clock
    song.u32(0)                                 # 0x3C Sega PCM interface, unused
    song.u32(0)                                 # 0x40 RF5C68 clock
    song.u32(0)                                 # 0x44 YM2203 clock
    song.u32(0)                                 # 0x48 YM2608 clock
    song.u32(0)                                 # 0x4C YM2610 clock
    song.u32(0)                                 # 0x50 YM3812 clock
    song.u32(0)                                 # 0x54 YM3526 clock
    song.u32(0)                                 # 0x58 Y8950 clock
    song.u32(0)                                 # 0x5C YMF262 clock
    song.u32(0)                                 # 0x60 YMF278B clock
    song.u32(clock)                             # 0x64 YMF271 clock (libvgm's _CHIPCLK_OFS entry for it)
    song.u32(0)                                 # 0x68 YMZ280B clock
    while len(song) < 0x100:
        song.u8(0)                              # remaining clock/volume fields, all zero

    if len(song) != 0x100:
        raise ValueError(f"header is {len(song)} bytes, expected 0x100")

    # --- data ---------------------------------------------------------------------------------
    # 16 bytes of ROM is enough: the FM groups never read it, they only need the memory to exist.
    _add_rom_block(song, 0x85, 0x1000, 0, bytes(16))

    _setup_opx_group(song, 0x00, 0x45, 0x1C)    # block 4 -> 440.25 Hz
    _setup_opx_group(song, 0x01, 0x55, 0x1C)    # block 5 -> 880.5 Hz

    for _ in range(notes):
        _add_opx(song, 0, 0x00, 0x01)           # key on group 0
        _add_opx(song, 0, 0x01, 0x01)           # key on group 1
        _add_wait(song, note_samples)
        _add_opx(song, 0, 0x00, 0x00)           # key off: one note per group per 300 ms
        _add_opx(song, 0, 0x01, 0x00)
        _add_wait(song, gap_samples)

    song.u8(0x66)                               # end of sound data
    song.patch_u32(4, len(song) - 4)            # EOF offset

    return {"opx.vgm": song.data()}
