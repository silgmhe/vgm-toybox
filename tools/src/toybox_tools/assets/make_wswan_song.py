"""Generates wswan.vgm: two seconds of a WonderSwan, one channel per voice type.

The WonderSwan decoder is the only one whose test song has no real track behind it - the files
this repository carries (test_file/) are Neo Geo, NES, Sega CD and Mega Drive - so the end-to-end
check (vgm_mixer_test) would otherwise need a hand-made file in a temp folder. Same reasoning as
make_song.py: a real VGM cannot be committed, a generated one can, and the expected notes are
written down here.

    uv run --project tools toybox-assets wswan
    ..\\..\\..\\build\\plugin\\vgm_mixer_test.exe wswan.vgm 3 44100 --notes

Expect four tracks: Ch 1 holds A4 (69) from 0.00 s, Ch 2 fires the voice one-shot (60) at 0.50 s,
Ch 4 the noise drum (38) at 1.00 s, and Ch 3 walks down from A4 over the last half second (the
sweep). The layout follows the VGM 1.71 header as libvgm parses it (libs/libvgm/player/vgmplayer.cpp,
ParseHeader(): data offset at 0x34 relative to 0x34, WonderSwan clock at 0xC0, no loop).
"""

from __future__ import annotations

from .common import Writer


def generate() -> dict[str, bytes]:
    rate = 44100
    clock = 3072000
    total_samples = rate * 2

    vgm = Writer()

    # --- header, VGM 1.71, 0xF8 bytes, WonderSwan clock at 0xC0 --------------------------------
    vgm.ascii("Vgm ")                  # 0x00
    vgm.u32(0)                         # 0x04 EOF offset, patched at the end
    vgm.u32(0x171)                     # 0x08 version
    for _ in range(0x0C):
        vgm.u8(0)                      # 0x0C SN76489 / YM2413 clocks
    vgm.u32(total_samples)             # 0x18 total samples
    vgm.u32(0)                         # 0x1C loop offset (0 = no loop)
    vgm.u32(0)                         # 0x20 loop samples
    vgm.u32(rate)                      # 0x24 rate
    for _ in range(0x0C):
        vgm.u8(0)                      # 0x28 flags, YM2612 clock
    vgm.u32(0xC4)                      # 0x34 data offset, relative to 0x34 -> data starts at 0xF8
    for _ in range(0x84):
        vgm.u8(0)                      # 0x38 .. 0xBB unused clocks
    vgm.u32(0)                         # 0xBC extra header offset (none)
    vgm.u32(clock)                     # 0xC0 WonderSwan clock
    for _ in range(0x34):
        vgm.u8(0)                      # 0xC4 .. data offset

    if len(vgm) != 0xF8:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0xF8")

    # --- data ----------------------------------------------------------------------------------
    def add_reg(reg: int, value: int) -> None:
        vgm.u8(0xBC)                   # WonderSwan register write
        # The command stores the address from 0x00; the chip's I/O starts at 0x80.
        vgm.u8(reg - 0x80)
        vgm.u8(value)

    def add_wait(samples: int) -> None:
        vgm.u8(0x61)
        vgm.u16(samples)

    half = rate / 2

    # Ch 1: A4 for the whole song - 3072000 / (32 * (2048 - 1830)) = 440.4 Hz
    add_reg(0x80, 0x26)                # divider low
    add_reg(0x81, 0x07)                # divider high
    add_reg(0x88, 0xFF)                # volume 15 on both sides
    add_reg(0x90, 0x01)                # channel 1 on

    add_wait(int(half))

    # Ch 2: the voice stream, one trigger per DMA burst
    add_reg(0x94, 0xFF)                # PCM volume
    add_reg(0x90, 0x23)                # channel 2 on, voice on
    add_reg(0x89, 0x80)                # a sound DMA byte - the trigger

    add_wait(int(half))

    # Ch 4: noise, divider 0 = the slowest generator rate, hence the base drum key
    add_reg(0x86, 0x00)
    add_reg(0x87, 0x00)
    add_reg(0x8B, 0xFF)                # volume 15 on both sides
    add_reg(0x90, 0x89)                # channel 1, channel 4 and the noise generator on

    add_wait(int(half))

    # Ch 3: a sweep, one step of -1 every ~118 samples (0x8D = 0)
    add_reg(0x84, 0x26)                # divider low, also the start of the sweep
    add_reg(0x85, 0x07)
    add_reg(0x8A, 0xFF)
    add_reg(0x8C, 0xFF)                # step -1
    add_reg(0x8D, 0x00)                # the fastest sweep interval
    add_reg(0x90, 0xCD)                # channel 3 on, sweep on, the rest unchanged

    add_wait(int(half))

    vgm.u8(0x66)                       # end of sound data

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"wswan.vgm": vgm.data()}
