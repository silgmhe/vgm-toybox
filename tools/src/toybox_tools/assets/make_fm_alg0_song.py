r"""Generates fm_alg0.vgm next to this module: 2 s of YM2612, three keyed channels (FM 1, FM 2, FM 4)
whose only carrier is operator 4, because algorithm 0 routes op1 -> op2 -> op3 -> op4 and only the
last one reaches the output. All three non-carriers are set to total level 0x7F (silent) and the
carrier to 0x00, so the only thing that makes these channels audible is the total-level register.

That is the register the decoder used to get wrong: in 0x40-0x4F the low two bits are the channel
and bits 2-3 the operator. Swapped, each write lands on a stranger's channel, the real carrier
stays at its 0x7F default and the channel plays with no MIDI note (FM5 of "Star Light Zone").
This file is the smallest stream that separates the two readings: a swapped decoder hears silence
in all three channels while the chip sounds them.

    uv run --project tools toybox-assets fm_alg0
    ..\..\..\build\plugin\vgm_mixer_test.exe fm_alg0.vgm 2 44100 --notes

Expect: A4 on FM 1 at 0.25 s, C5 on FM 2 at 0.50 s, E5 on FM 4 at 0.75 s; vgm_mixer_test's [13]
requires exactly one note per keyed channel.
The header layout follows the VGM 1.61 offsets libvgm reads (libs/libvgm/player/vgmplayer.cpp,
ParseHeader(): YM2612 clock at 0x2C, data offset at 0x34).
"""

from __future__ import annotations

from .common import Writer

RATE = 44100
YM2612_CLOCK = 7670453


def _add_ym(stream: Writer, port: int, reg: int, value: int) -> None:
    stream.u8(0x52 if port == 0 else 0x53)
    stream.u8(reg)
    stream.u8(value)


def _add_wait(stream: Writer, samples: int) -> None:
    stream.u8(0x61)
    stream.u16(samples)


def _add_carrier_only_voice(stream: Writer, port: int, channel: int) -> None:
    """One silent chain with the carrier open.

    0x30/0x40/0x50/0x60/0x70/0x80 take the operator in bits 2-3 and the channel in bits 0-1,
    which is the layout the decoder has to agree on.
    """
    for op in range(4):
        base = op * 4
        _add_ym(stream, port, 0x30 + base + channel, 0x00)  # DT/MULT
        # only operator 4 (slot index 3) is a carrier under algorithm 0
        if op == 3:
            _add_ym(stream, port, 0x40 + base + channel, 0x00)  # total level: full volume
        else:
            _add_ym(stream, port, 0x40 + base + channel, 0x7F)  # total level: silent
        _add_ym(stream, port, 0x50 + base + channel, 0x1F)  # attack rate: audible at once
        _add_ym(stream, port, 0x60 + base + channel, 0x00)  # decay rate: no decay, the note holds
        _add_ym(stream, port, 0x70 + base + channel, 0x00)  # sustain rate
        _add_ym(stream, port, 0x80 + base + channel, 0x0F)  # sustain level 0, release rate 15

    _add_ym(stream, port, 0xB0 + channel, 0x00)  # feedback 0, algorithm 0


def _add_pitch(stream: Writer, port: int, channel: int, fnum: int) -> None:
    # block 4 and the f-number that plays the given note on a 7.670453 MHz YM2612:
    # hz = fnum * clock / (144 * 2^(20 - block))
    _add_ym(stream, port, 0xA4 + channel, 0x20 | (fnum >> 8))
    _add_ym(stream, port, 0xA0 + channel, fnum & 0xFF)


def _write_header(stream: Writer, total_samples: int) -> None:
    stream.ascii("Vgm ")  # 0x00
    stream.u32(0)  # 0x04 EOF offset, patched at the end
    stream.u32(0x161)  # 0x08 version 1.61
    stream.u32(0)  # 0x0C SN76489 clock
    stream.u32(0)  # 0x10 YM2413 clock
    stream.u32(0)  # 0x14 GD3 offset
    stream.u32(total_samples)  # 0x18 total samples
    stream.u32(0)  # 0x1C loop offset (0 = no loop)
    stream.u32(0)  # 0x20 loop samples
    stream.u32(RATE)  # 0x24 rate
    for _ in range(0x04):
        stream.u8(0)  # 0x28 SN76489 feedback/shift/flags
    stream.u32(YM2612_CLOCK)  # 0x2C YM2612 clock
    stream.u32(0)  # 0x30 YM2151 clock
    stream.u32(0x0C)  # 0x34 data offset, relative to 0x34 -> data starts at 0x40
    stream.u32(0)  # 0x38 Sega PCM clock
    stream.u32(0)  # 0x3C Sega PCM interface, unused

    if len(stream) != 0x40:
        raise ValueError(f"header is {len(stream)} bytes, expected 0x40")


def generate() -> dict[str, bytes]:
    rate = RATE
    quarter = rate // 4
    total_samples = rate * 2

    vgm = Writer()
    _write_header(vgm, total_samples)

    def add_key(value: int) -> None:
        _add_ym(vgm, 0, 0x28, value)

    # all keys off before the voices are set up, so the first key-on is a rising edge
    add_key(0x00)

    _add_carrier_only_voice(vgm, 0, 0)
    _add_pitch(vgm, 0, 0, 0x21D)  # A4
    _add_carrier_only_voice(vgm, 0, 1)
    _add_pitch(vgm, 0, 1, 0x284)  # C5
    _add_carrier_only_voice(vgm, 1, 0)
    _add_pitch(vgm, 1, 0, 0x32B)  # E5

    _add_wait(vgm, quarter)
    add_key(0xF0)  # FM 1
    _add_wait(vgm, quarter)
    add_key(0xF1)  # FM 2
    _add_wait(vgm, quarter)
    add_key(0xF4)  # FM 4 (port 1, channel 0)
    _add_wait(vgm, quarter)
    add_key(0x00)  # all off
    _add_wait(vgm, total_samples - 4 * quarter)

    vgm.u8(0x66)
    vgm.patch_u32(4, len(vgm) - 4)
    return {"fm_alg0.vgm": vgm.data()}
