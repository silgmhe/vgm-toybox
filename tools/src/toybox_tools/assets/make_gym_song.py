"""Generates gym_song.gym and gym_dac_long.gym: GYMX songs for the GYM integration tests.

Why they exist: the GYM unit tests cover the reader and loader without libvgm, while these files
go through libvgm's GYMPlayer and the real PlaybackEngine path.

`gym_song.gym` (1.5 s) covers the three things a GYM has to present like a Sega Genesis VGM/VGZ:

- YM2612 FM 1 at A4 from 0.00 s to 1.00 s (fnum 0x21D, block 4, algorithm 4);
- SN76489 channel 1 at A4 (divider 0x0FE) from 0.50 s to 1.25 s. The divider is loaded at
  frame 0 while the channel is still silent, and only the volume write at frame 30 starts the
  note: the SN76489 core toggles its output every sample while its period register is zero, so
  waiting with period 0 until frame 30 flips the square's polarity against a fresh player
  depending on block alignment;
- two DAC-enabled PCM bursts: 600 bytes over frames 6..11 (0.10 s) and 180 bytes over frames
  30..32 (0.50 s), separated by a DAC-off gap. Four extra 0x2A bytes before the DAC is enabled
  (frame 2) must be gated out of the export list, so exactly two samples are expected,
  ym2612dac_00_000000_00258 and ym2612dac_01_000258_000B4.

`gym_dac_long.gym` (110 frames, ~1.83 s) is the regression song for the DAC drag export: one
continuous 10 000-byte run (100 bytes per frame over frames 0..99). That is longer than the old
8 192-point display cap, which made the dragged file play about 1.2x too fast while File > Export
(reading the full collector sample) was correct. The row now carries the whole run, so
`engine wave.6` (the DAC row) is 10 000 points, not 8 192.

    uv run --project tools toybox-assets gym
    ..\\..\\..\\build\\plugin\\vgm_mixer_test.exe gym_song.gym 2
    ..\\..\\..\\build\\plugin\\vgm_mixer_test.exe gym_dac_long.gym 2
"""

from __future__ import annotations

from .common import Writer


def _ym(w: Writer, port: int, register: int, value: int) -> None:
    w.u8(0x01 + port)
    w.u8(register)
    w.u8(value)


def _psg(w: Writer, byte: int) -> None:
    w.u8(0x03)
    w.u8(byte)


def _wait(w: Writer) -> None:
    w.u8(0x00)


def _tag(w: Writer, text: str, size: int) -> None:
    encoded = text.encode("ascii")
    if len(encoded) > size:
        raise ValueError(f"tag {text!r} is longer than its {size}-byte slot")
    w.raw(encoded)
    for _ in range(size - len(encoded)):
        w.u8(0)


def _commands() -> bytes:
    song = Writer()
    frame = 0

    def wait_until(target: int) -> None:
        nonlocal frame
        if target < frame:
            raise ValueError(f"cannot move backwards from frame {frame} to {target}")
        while frame < target:
            _wait(song)
            frame += 1

    # --- frame 0: FM1 A4 patch and key-on -----------------------------------------------------
    _ym(song, 0, 0x28, 0x00)                 # all keys off
    for op in range(4):
        base = op * 4
        _ym(song, 0, 0x30 + base, 0x00)      # DT / multiply
        _ym(song, 0, 0x40 + base, 0x20)      # total level: audible
        _ym(song, 0, 0x50 + base, 0x1F)      # attack rate
        _ym(song, 0, 0x60 + base, 0x00)      # decay rate
        _ym(song, 0, 0x70 + base, 0x00)      # sustain rate
        _ym(song, 0, 0x80 + base, 0x0F)      # SL 0, fast release
    _ym(song, 0, 0xB0, 0x04)                 # algorithm 4: all four operators reach output
    _ym(song, 0, 0xA4, 0x22)                 # block 4, f-number high bits 2
    _ym(song, 0, 0xA0, 0x1D)                 # f-number low 0x1D -> 0x21D = A4
    _ym(song, 0, 0x28, 0xF0)                 # key on FM1, all operators

    # PSG1 tone divider loaded now (silent: the channel's volume is still off), so the square
    # oscillator starts at a defined phase independent of the render block that enables it.
    _psg(song, 0x8E)                         # channel 0 tone latch, low nibble 0xE
    _psg(song, 0x0F)                         # high six bits -> divider 0x0FE = 440.4 Hz

    # --- frame 2: 0x2A writes while the DAC is off (must not become samples) -------------------
    wait_until(2)
    for value in (0x99, 0x88, 0x77, 0x66):
        _ym(song, 0, 0x2A, value)

    # --- frames 6..11: DAC enabled, first burst: 100 bytes per frame = 600 bytes -----------------
    wait_until(6)
    _ym(song, 0, 0x2B, 0x80)                 # DAC on
    for f in range(6, 12):
        wait_until(f)
        for i in range(100):
            _ym(song, 0, 0x2A, 0x30 if ((f * 100 + i) & 1) == 0 else 0xD0)

    wait_until(12)
    _ym(song, 0, 0x2B, 0x00)                 # DAC off; the gap splits the two runs

    # --- frame 30 (0.50 s): PSG1 A4 volume on and the second DAC burst (60 bytes/frame) --------
    wait_until(30)
    _psg(song, 0x90)                         # channel 0 volume, attenuation 0: the note starts here
    _ym(song, 0, 0x2B, 0x80)                 # DAC on again
    for f in range(30, 33):
        wait_until(f)
        for i in range(60):
            _ym(song, 0, 0x2A, 0x30 if ((f * 60 + i) & 1) == 0 else 0xD0)

    wait_until(33)
    _ym(song, 0, 0x2B, 0x00)                 # DAC off

    # --- frame 60 (1.00 s): FM key off -------------------------------------------------------
    wait_until(60)
    _ym(song, 0, 0x28, 0x00)

    # --- frame 75 (1.25 s): PSG off ----------------------------------------------------------
    wait_until(75)
    _psg(song, 0x9F)

    # Waits to frame 90 (1.5 s): the last 15 frames are silence, and the last byte is a 0x00 wait.
    wait_until(90)
    return song.data()


def _gymx (commands: bytes, title: str, comment: str) -> bytes:
    image = Writer()

    # GYMX header (0x1AC bytes): magic, six fixed-size text tags, loopFrame and uncomprSize.
    image.ascii("GYMX")
    _tag(image, title, 0x20)
    _tag(image, "Toybox", 0x20)
    _tag(image, "Toybox", 0x20)
    _tag(image, "Toybox generator", 0x20)
    _tag(image, "", 0x20)
    _tag(image, comment, 0x100)
    image.u32(0)                             # loopFrame: no loop
    image.u32(0)                             # uncomprSize: uncompressed command stream

    if len(image) != 0x1AC:
        raise ValueError(f"GYMX header is {len(image)} bytes, expected 0x1AC")

    image.raw(commands)
    return image.data()


def _dac_long_commands() -> bytes:
    song = Writer()

    # 100 bytes per frame over frames 0..99: 10 000 bytes, one continuous DAC run.
    _ym(song, 0, 0x2B, 0x80)
    for f in range(100):
        for i in range(100):
            _ym(song, 0, 0x2A, 0x30 if (i & 1) == 0 else 0xD0)
        _wait(song)

    _ym(song, 0, 0x2B, 0x00)
    for _ in range(10):
        _wait(song)

    return song.data()


def generate() -> dict[str, bytes]:
    return {
        "gym_song.gym": _gymx(_commands(), "GYM Toybox Test",
                              "FM + PSG + DAC stream test asset"),
        "gym_dac_long.gym": _gymx(_dac_long_commands(), "GYM DAC Long Test",
                                  "one 10000-byte DAC run longer than the old 8192 display cap"),
    }
