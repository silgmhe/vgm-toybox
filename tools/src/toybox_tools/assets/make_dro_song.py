"""Generates dro_opl3.dro and dro_dual_opl2.dro: two small DRO files for the integration tests.

Why they exist: the DRO unit tests cover the format reader and loader without libvgm, while
these two files go through libvgm's DROPlayer and the real PlaybackEngine path.

- dro_opl3.dro: v2, header says DualOPL2 but its initialization block writes 0x105 = 1, so
  libvgm promotes it to OPL3. It has an FM note on bank 0 at 0.000 s, one on bank 1 at
  0.512 s (through the port-1 selector), a long delay, and a bass-drum trigger at 0.768 s.
- dro_dual_opl2.dro: v1 with hardware 2 (DualOPL2 on v0/v1), patch + note on both YM3812s
  at 0.000 s and 0.500 s, using a v1 two-byte delay and the 0x02/0x03 chip selectors.

    uv run --project tools toybox-assets dro
"""

from __future__ import annotations

from .common import Writer

REG_MAP = [
    0x05, 0x20, 0x23, 0x40, 0x43, 0x60, 0x63, 0x80, 0x83,
    0xC0, 0xE0, 0xE3, 0xBD, 0xA0, 0xB0,
]

OPL2_PATCH = [
    0x20, 0x01, 0x23, 0x01,
    0x40, 0x10, 0x43, 0x00,
    0x60, 0xF0, 0x63, 0xF0,
    0x80, 0x77, 0x83, 0x77,
    0xC0, 0x0E,
    0xA0, 0x44, 0xB0, 0x32,
]


class _V2Writer:
    """Appends v2 commands using the register map above."""

    def __init__(self, data: Writer) -> None:
        self._data = data

    def register(self, port: int, register: int, value: int) -> None:
        try:
            code = REG_MAP.index(register)
        except ValueError:
            raise ValueError(f"register 0x{register:02X} is not in the v2 map") from None
        if port != 0:
            code |= 0x80
        self._data.u8(code)
        self._data.u8(value)

    def short_wait(self, code: int, milliseconds: int) -> None:
        if not 1 <= milliseconds <= 256:
            raise ValueError(f"a v2 short delay is 1..256 ms, not {milliseconds}")
        self._data.u8(code)
        self._data.u8(milliseconds - 1)

    def long_wait(self, code: int, milliseconds: int) -> None:
        if not (256 <= milliseconds <= 65536 and milliseconds % 256 == 0):
            raise ValueError(f"a v2 long delay is a multiple of 256 in 256..65536 ms, not {milliseconds}")
        self._data.u8(code)
        self._data.u8(milliseconds // 256 - 1)


def _v1_register(data: Writer, register: int, value: int) -> None:
    data.u8(register)
    data.u8(value)


def _v1_short_wait(data: Writer, milliseconds: int) -> None:
    if not 1 <= milliseconds <= 256:
        raise ValueError(f"a v1 short delay is 1..256 ms, not {milliseconds}")
    data.u8(0x00)
    data.u8(milliseconds - 1)


def _v1_long_wait(data: Writer, milliseconds: int) -> None:
    # 0x01 followed by a 16-bit count. The low byte is 0xF3 here, outside the unescaped
    # register-write shape (0x00/0x20 low, 0x08/>=0x20 high), so it stays a delay.
    if not 1 <= milliseconds <= 65536:
        raise ValueError(f"a v1 two-byte delay is 1..65536 ms, not {milliseconds}")
    value = milliseconds - 1
    data.u8(0x01)
    data.u8(value & 0xFF)
    data.u8((value >> 8) & 0xFF)


def _make_opl3() -> bytes:
    data = Writer()
    v2 = _V2Writer(data)

    # Initialization block: everything before the first delay. 0x105 = 1 is what turns the
    # header's DualOPL2 into OPL3 in libvgm's default detection mode.
    v2.register(1, 0x05, 0x01)
    for port in (0, 1):
        v2.register(port, 0x20, 0x01)
        v2.register(port, 0x23, 0x01)
        v2.register(port, 0x40, 0x10)
        v2.register(port, 0x43, 0x00)
        v2.register(port, 0x60, 0xF0)
        v2.register(port, 0x63, 0xF0)
        v2.register(port, 0x80, 0x77)
        v2.register(port, 0x83, 0x77)
        # 0xC0 = 0x3E: feedback 7, serial connection, and OPL3 register 0xC0 bits 4/5 (left/right
        # output enable). AdLibEmu's OPL3 core multiplies each channel by those bits, so clearing
        # them makes the chip silent even though the key-on and frequency are correct.
        v2.register(port, 0xC0, 0x3E)
        v2.register(port, 0xE0, 0x00)
        v2.register(port, 0xE3, 0x01)

    # FM 1 (bank 0, channel 0) at A4: FNUM 0x244, block 4, key on.
    v2.register(0, 0xA0, 0x44)
    v2.register(0, 0xB0, 0x32)

    v2.long_wait(0x7B, 512)            # tick 512

    # FM 10 (bank 1, channel 0) at A4.
    v2.register(1, 0xA0, 0x44)
    v2.register(1, 0xB0, 0x32)

    v2.short_wait(0x7A, 256)           # tick 768

    # Release both FM voices and hit the bass drum: 0xBD bit 5 enables rhythm, bit 4 is the hit.
    v2.register(0, 0xB0, 0x12)
    v2.register(1, 0xB0, 0x12)
    v2.register(0, 0xBD, 0x30)

    v2.short_wait(0x7A, 100)           # tick 868
    v2.register(0, 0xBD, 0x20)

    v2.short_wait(0x7A, 132)           # tick 1000, the end of a one-second song

    pairs = len(data) // 2

    image = Writer()
    image.ascii("DBRAWOPL")
    image.u16(2)                       # major at 0x08
    image.u16(0)                       # minor at 0x0A
    image.u32(pairs)                   # data length in pairs at 0x0C
    image.u32(1000)                    # length in ms at 0x10
    image.u8(1)                        # hardware at 0x14: DualOPL2; 0x105 promotes it to OPL3
    image.u8(0)                        # format at 0x15: interleaved
    image.u8(0)                        # compression at 0x16: none
    image.u8(0x7A)                     # cmdDlyShort at 0x17
    image.u8(0x7B)                     # cmdDlyLong at 0x18
    image.u8(len(REG_MAP))             # regCmdCnt at 0x19
    image.raw(bytes(REG_MAP))
    image.raw(data.data())
    return image.data()


def _make_dual_opl2() -> bytes:
    data = Writer()

    def add_opl2_voice() -> None:
        for i in range(0, len(OPL2_PATCH), 2):
            _v1_register(data, OPL2_PATCH[i], OPL2_PATCH[i + 1])

    # Chip 0 at tick 0.
    add_opl2_voice()

    _v1_long_wait(data, 500)           # tick 500: a v1 two-byte delay

    # Chip 1 at tick 500: 0x03 selects the second chip for DualOPL2.
    data.u8(0x03)
    add_opl2_voice()

    _v1_short_wait(data, 100)          # tick 600

    # Key off chip 1, then select chip 0 and key it off too.
    _v1_register(data, 0xB0, 0x12)
    data.u8(0x02)
    _v1_register(data, 0xB0, 0x12)

    _v1_short_wait(data, 200)          # tick 800, the end of the song

    image = Writer()
    image.ascii("DBRAWOPL")
    image.u16(0)                       # minor at 0x08
    image.u16(1)                       # major at 0x0A
    image.u32(800)                     # length in ms at 0x0C
    image.u32(len(data))               # data size at 0x10
    image.u32(2)                       # hardware at 0x14: v1 value 2 is DualOPL2
    image.raw(data.data())
    return image.data()


def generate() -> dict[str, bytes]:
    return {
        "dro_opl3.dro": _make_opl3(),
        "dro_dual_opl2.dro": _make_dual_opl2(),
    }
