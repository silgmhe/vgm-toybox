"""Generates s98_opna.s98: a two-second S98 v1 OPNA song.

Why it exists: the S98 path had only unit tests for the loader, while the interesting
integration is what a real OPNA rip does - it uploads its ADPCM-B sample through port 1
register 0x08 (not a VGM data block), keys a Delta-T note from that RAM, and plays an FM note
over it. The title tag, the loop point and the 100 Hz tick grid are exercised by the same file.

    uv run --project tools toybox-assets s98
    ..\\..\\..\\build\\plugin\\vgm_mixer_test.exe s98_opna.s98 2
"""

from __future__ import annotations

from .common import Writer


def _add_opna(w: Writer, port: int, register: int, value: int) -> None:
    # Device 0, port 0 is command byte 0x00; port 1 is 0x01.
    w.u8(port & 1)
    w.u8(register)
    w.u8(value)


def _add_wait_ticks(w: Writer, ticks: int) -> None:
    # 0xFF advances one tick; 0xFE advances (varint + 2) ticks. A single variable-length wait is
    # enough for every gap in this song.
    if ticks <= 0:
        return
    if ticks == 1:
        w.u8(0xFF)
        return
    if ticks > 129:
        raise ValueError(f"wait of {ticks} ticks is too long for one 0xFE")

    value = ticks - 2
    w.u8(0xFE)
    w.u8(value)


def generate() -> dict[str, bytes]:
    s98 = Writer()

    # --- S98 v1 header (0x40 bytes: 0x20 header + NUL-terminated title tag at 0x20) ------------
    s98.ascii("S98")
    s98.ascii("1")
    s98.u32(10)        # tickMult: 10 / 1000 = 100 Hz, 10 ms per tick
    s98.u32(1000)      # tickDiv (v1 ignores it and uses the default, but name it anyway)
    s98.u32(0)         # compression (unused)
    s98.u32(0x20)      # tagOfs: title string
    s98.u32(0x40)      # dataOfs
    s98.u32(0)         # loopOfs - patched after the upload section
    s98.u32(0)         # reserved at 0x1C

    # The title tag lives between 0x20 and 0x40.
    s98.ascii("S98 OPNA test")
    while len(s98) < 0x40:
        s98.u8(0)

    # --- ADPCM-B upload at tick 0 (control 0x68 = REC|MEMDATA + SPOFF) -------------------------
    _add_opna(s98, 1, 0x00, 0x68)   # external-memory write mode
    _add_opna(s98, 1, 0x01, 0x00)   # DRAM x1: page shift = 5 - 3 = 2
    _add_opna(s98, 1, 0x02, 0x00)   # start page 0 -> byte 0
    _add_opna(s98, 1, 0x03, 0x00)
    _add_opna(s98, 1, 0x04, 0x10)   # end page 0x10 -> 67 bytes
    _add_opna(s98, 1, 0x05, 0x00)

    # 64 bytes alternating positive/negative nibbles: a clearly non-silent Delta-T recording.
    for i in range(64):
        value = 0x77 if (i & 1) == 0 else 0x88
        _add_opna(s98, 1, 0x08, value)

    _add_opna(s98, 1, 0x09, 0x00)   # DELTA-N 0x4000: the reference playback rate
    _add_opna(s98, 1, 0x0A, 0x40)
    _add_opna(s98, 1, 0x0B, 0x60)   # moderate output level: leaves headroom under the FM note

    # The loop point is the start of the note section: looping re-triggers the notes without
    # re-uploading the sample (the chip's RAM is not cleared by a loop).
    loop_ofs = len(s98)
    s98.patch_u32(0x18, loop_ofs)

    # --- note section (tick 0 .. 200 = 2 seconds) ---------------------------------------------
    # YM2608 FM channel 1 at A4: f-number 0x21D, block 4 (same patch the unit tests use).
    _add_opna(s98, 0, 0x40, 0x7F)   # channel 1, operator 1 total level
    _add_opna(s98, 0, 0x4C, 0x00)   # channel 1, operator 4 total level (carrier)
    _add_opna(s98, 0, 0x50, 0x1F)   # attack rate: all four operators reach full level
    _add_opna(s98, 0, 0x54, 0x1F)
    _add_opna(s98, 0, 0x58, 0x1F)
    _add_opna(s98, 0, 0x5C, 0x1F)
    _add_opna(s98, 0, 0x80, 0x0F)   # SL 0, fast release
    _add_opna(s98, 0, 0x84, 0x0F)
    _add_opna(s98, 0, 0x88, 0x0F)
    _add_opna(s98, 0, 0x8C, 0x0F)
    _add_opna(s98, 0, 0xA0, 0x1D)   # f-number low
    _add_opna(s98, 0, 0xA4, 0x22)   # block 4, f-number high
    _add_opna(s98, 0, 0xB0, 0x00)   # algorithm 0
    _add_opna(s98, 0, 0x28, 0xF0)   # key on channel 1, all operators

    _add_wait_ticks(s98, 20)        # tick 20 (0.20 s): start the Delta-T voice from external memory
    _add_opna(s98, 1, 0x01, 0xC0)   # pan L+R (bits 7-6 = 3): control2=0 routes to OUTD_NONE in the core
    _add_opna(s98, 1, 0x00, 0xA0)

    _add_wait_ticks(s98, 70)        # tick 90 (0.90 s): level 0 ends the Delta-T note
    _add_opna(s98, 1, 0x0B, 0x00)

    _add_wait_ticks(s98, 10)        # tick 100 (1.00 s): release the FM note
    _add_opna(s98, 0, 0x28, 0x00)

    _add_wait_ticks(s98, 100)       # tick 200 (2.00 s): one full pass before looping
    s98.u8(0xFD)

    return {"s98_opna.s98": s98.data()}
