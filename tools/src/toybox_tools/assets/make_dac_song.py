"""Generates dac.vgm: 2 s of YM2612 DAC playback, and nothing else.

The DAC channel produces no notes of its own: the sample bytes live in a 0x67 data block (type
0x00, the YM2612 PCM bank) and 0x80-0x8F is "write the next byte of that bank to register 0x2A,
then wait n samples". A reader that skips data blocks (which this one did) therefore has a DAC
track with audio and no MIDI at all - the M1.2 gap in docs/desgin/midi-output-design.md.

The stream writes one byte every 15 samples, which is the chip's own rate in the songs that use
it: 5880 bytes fill 88200 samples = 2 s. The decoder reports at most one DAC trigger per 50 ms,
so a passing run shows roughly 40 notes on "DAC", not 5880.

    uv run --project tools toybox-assets dac
    ../../../build/plugin/vgm_mixer_test.exe dac.vgm 2 44100 --notes

The header layout follows the VGM 1.61 offsets libvgm reads (libs/libvgm/player/vgmplayer.cpp,
ParseHeader(): YM2612 clock at 0x2C, data offset at 0x34).
"""

from __future__ import annotations

from .common import Writer


def generate() -> dict[str, bytes]:
    rate = 44100
    step = 15                               # samples per DAC byte: 0x8F
    bank_size = int((rate * 2) / step)      # 2 s of stream
    total_samples = bank_size * step
    clock = 7670453

    vgm = Writer()

    # --- header --------------------------------------------------------------------------------
    vgm.ascii("Vgm ")                       # 0x00
    vgm.u32(0)                              # 0x04 EOF offset, patched at the end
    vgm.u32(0x161)                          # 0x08 version 1.61
    vgm.u32(0)                              # 0x0C SN76489 clock
    vgm.u32(0)                              # 0x10 YM2413 clock
    vgm.u32(0)                              # 0x14 GD3 offset
    vgm.u32(total_samples)                  # 0x18 total samples
    vgm.u32(0)                              # 0x1C loop offset (0 = no loop)
    vgm.u32(0)                              # 0x20 loop samples
    vgm.u32(rate)                           # 0x24 rate
    for _ in range(0x04):                   # 0x28 SN76489 feedback/shift/flags
        vgm.u8(0)
    vgm.u32(clock)                          # 0x2C YM2612 clock
    vgm.u32(0)                              # 0x30 YM2151 clock
    vgm.u32(0x0C)                           # 0x34 data offset, relative to 0x34 -> data starts at 0x40
    vgm.u32(0)                              # 0x38 Sega PCM clock
    vgm.u32(0)                              # 0x3C Sega PCM interface, unused

    if len(vgm) != 0x40:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0x40")

    # --- data ----------------------------------------------------------------------------------
    # The stream alternates 50 ms of samples with 50 ms of 0x80: the decoder reports at most one DAC
    # trigger per 50 ms, so a burst is one trigger and the silence after it closes the note. That makes
    # the expected number of notes countable (one per 100 ms) instead of "at least one", and it is how
    # the DAC is used in songs: a drum hit, then nothing.
    burst = int(rate / 20)                  # 2205 samples = 50 ms
    burst_bytes = int(burst / step)         # 147 bytes
    period_bytes = 2 * burst_bytes

    def add_ym(reg: int, value: int) -> None:
        vgm.u8(0x52)
        vgm.u8(reg)
        vgm.u8(value)

    # One FM voice on channel 1, held for the whole song. Algorithm 4 makes all four operators
    # carriers, so the patch needs no thinking about which one reaches the output: the point of this
    # asset is the DAC stream. Without a single FM note the MIDI builder would have no events at all
    # and the harness's other sections would have nothing to talk about.
    add_ym(0x28, 0x00)                      # all keys off
    for op in range(4):
        base = op * 4
        add_ym(0x30 + base, 0x00)           # DT/MULT
        add_ym(0x40 + base, 0x20)           # total level: audible
        add_ym(0x50 + base, 0x1F)           # attack rate: audible at once
        add_ym(0x60 + base, 0x00)           # decay rate: the note holds
        add_ym(0x70 + base, 0x00)           # sustain rate
        add_ym(0x80 + base, 0x0F)           # sustain level 0, release rate 15
    add_ym(0xB0, 0x04)                      # feedback 0, algorithm 4
    add_ym(0xA4, 0x22)                      # block 4, f-number high
    add_ym(0xA0, 0x1D)                      # f-number low -> A4
    add_ym(0x28, 0xF0)                      # key on FM 1

    # DAC on: 0x2B bit 7 routes channel 6 to the sample stream instead of to FM operator output.
    add_ym(0x2B, 0x80)

    # The data block: 0x67 0x66 <type> <length> <data>. Type 0x00 is the uncompressed YM2612 PCM bank.
    vgm.u8(0x67)
    vgm.u8(0x66)
    vgm.u8(0x00)
    vgm.u32(bank_size)
    for i in range(bank_size):
        # A square wave while the burst lasts, then the chip's silence value: the decoder treats
        # exactly 0x80 as "nothing to report", which is what ends the note.
        if (i % period_bytes) >= burst_bytes:
            vgm.u8(0x80)
        elif ((i / 8) % 2) == 0:
            # PowerShell `/` is floating-point like Python's, so i / 8 is an integer only every
            # eighth byte and is even only when i is a multiple of 16: one 0x30 byte per burst.
            vgm.u8(0x30)
        else:
            vgm.u8(0xD0)

    # One DAC byte per command, then the wait that goes with it.
    for _ in range(bank_size):
        vgm.u8(0x8F)

    vgm.u8(0x66)

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"dac.vgm": vgm.data()}
