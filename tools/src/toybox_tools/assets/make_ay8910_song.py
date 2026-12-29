"""Generates ay8910.vgm: two seconds of a standalone AY-3-8910, three tones.

Why it exists: the AY is the one chip whose MIDI capability was marked unavailable while its
decoder worked. Ay8910Decoder has been in the tree since cbaf588 and computes pitch from the
twelve-bit tone divider; midiCapabilityFor() still said "nothing in this backend decodes the
SSG", a sentence written before the decoder existed. Nothing in Tests/assets was a standalone
AY file, so the branch was never exercised and the two never contradicted each other in CI.

The three tones are A4, C5 and E5, the same notes make_ym2608_song plays through a linked
SSG, so the two files are comparable: one AY behind an OPN chip, one AY on its own.

    uv run --project tools toybox-assets ay8910
    ../../../build/plugin/vgm_mixer_test.exe ay8910.vgm 2 44100 --notes
"""

from __future__ import annotations

from .common import Writer


class _VgmWriter:
    """VGM commands used by this song, on top of the shared little-endian Writer."""

    def __init__(self, data: Writer) -> None:
        self._data = data

    def wait(self, samples: int) -> None:
        # 0x61 carries 16 bits of samples; longer gaps are split by wait_long().
        self._data.u8(0x61)
        self._data.u16(samples)

    def wait_long(self, samples: int) -> None:
        # A 0x61 wait carries 16 bits of samples; a two-second gap needs more than one.
        while samples > 65535:
            self.wait(65535)
            samples -= 65535
        if samples > 0:
            self.wait(samples)

    def ay(self, addr: int, value: int) -> None:
        # 0xA0 <addr> <value> is the AY8910 register write. Unlike the YM2608's SSG, which reaches
        # the same registers through port 0x56, a standalone chip has a command of its own.
        self._data.u8(0xA0)
        self._data.u8(addr)
        self._data.u8(value)


def generate() -> dict[str, bytes]:
    rate = 44100
    clock = 1789773    # the decoder's default when the song names no clock (Ay8910Decoder::kRequirements)
    total_samples = rate * 2

    vgm = Writer()

    # --- header, VGM 1.71, 0xF8 bytes, AY8910 clock at 0x74 ------------------------------------
    vgm.ascii("Vgm ")                    # 0x00
    vgm.u32(0)                           # 0x04 EOF offset, patched at the end
    vgm.u32(0x171)                       # 0x08 version
    for _ in range(0x0C):                # 0x0C SN76489 / YM2413 / GD3 offset
        vgm.u8(0)
    vgm.u32(total_samples)               # 0x18 total samples
    vgm.u32(0)                           # 0x1C loop offset (0 = no loop)
    vgm.u32(0)                           # 0x20 loop samples
    vgm.u32(rate)                        # 0x24 rate
    for _ in range(0x0C):                # 0x28 flags, YM2612 / YM2151 clocks
        vgm.u8(0)
    vgm.u32(0xC4)                        # 0x34 data offset, relative to 0x34 -> data starts at 0xF8
    for _ in range(0x10):                # 0x38 SegaPCM / SPCM / RF5C68 / YM2203
        vgm.u8(0)
    for _ in range(0x2C):                # 0x48 .. 0x73 the OPN and OPL clocks, unused here
        vgm.u8(0)
    vgm.u32(clock)                       # 0x74 AY8910 clock
    vgm.u8(0x00)                         # 0x78 AY8910 chip type: 0 = AY-3-8910 (1 would be YM2149)
    for _ in range(0x3F):                # 0x79 .. 0xB7
        vgm.u8(0)
    vgm.u32(0)                           # 0xB8 (unused by this file)
    for _ in range(0x3C):                # 0xBC .. data offset
        vgm.u8(0)

    if len(vgm) != 0xF8:
        raise ValueError(f"header is {len(vgm)} bytes, expected 0xF8")

    out = _VgmWriter(vgm)

    # --- the three voices ----------------------------------------------------------------------
    # period = clock / (16 * frequency): A4 440 Hz = 254 = 0x00FE, C5 523 Hz = 214 = 0x00D6,
    # E5 659 Hz = 170 = 0x00AA. Low byte first, then the high nibble.
    out.ay(0x00, 0xFE)
    out.ay(0x01, 0x00)                   # channel A
    out.ay(0x02, 0xD6)
    out.ay(0x03, 0x00)                   # channel B
    out.ay(0x04, 0xAA)
    out.ay(0x05, 0x00)                   # channel C

    # 0x07: the mixer. Bits 0-2 enable the three tone generators, bits 3-5 the noise ones; 0x38 is
    # "three tones, no noise".
    out.ay(0x07, 0x38)

    # 0x08..0x0A: the amplitudes, 0x0F being full scale.
    out.ay(0x08, 0x0F)
    out.ay(0x09, 0x0F)
    out.ay(0x0A, 0x0F)

    out.wait_long(total_samples - 1600)
    out.ay(0x08, 0x00)                   # channel A off, so the last block is not all three
    out.wait_long(1600)

    vgm.u8(0x66)

    eof = len(vgm) - 4
    vgm.patch_u32(4, eof)

    return {"ay8910.vgm": vgm.data()}
