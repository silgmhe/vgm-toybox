"""Writes the synthetic QSound ADPCM probe song (test_file/QSound/99 ADPCM probe.vgm).

The probe exists to check the ADPCM sample export path (see docs/desgin/libvgm-visualisation.md):
a 256-byte QSound ROM block whose nibbles swing between 0x88 and 0x77, four ADPCM voice
registers, then the voice started twice with a one-second wait each time.

    uv run --project tools toybox-qsound-probe
"""

from __future__ import annotations

import argparse
import struct
from pathlib import Path

from .paths import repo_root

DEFAULT_OUT = Path("test_file") / "QSound" / "99 ADPCM probe.vgm"


def build_probe() -> bytes:
    """Return the 454-byte VGM image the tool writes."""
    rom_size = 256

    data = bytearray()

    # data block: 0x67 0x66, type 0x8F (QSound ROM), size as four little-endian bytes
    data += bytes((0x67, 0x66, 0x8F))
    data += struct.pack("<I", rom_size)

    # 0x88 and 0x77 alternate: nibbles of -8 and +7, the widest swings the format has,
    # so the decoded waveform is a square-ish wave rather than a slow drift.
    for i in range(rom_size):
        data.append(0x88 if i % 2 == 0 else 0x77)

    # ADPCM voice 0: start 0x0010, end 0x0090, bank 0x8000 (sample ROM), volume 0x7FFF.
    for value, register in ((0x0010, 0xCA), (0x0090, 0xCB), (0x8000, 0xCC), (0x7FFF, 0xCD)):
        data.append(0xC4)
        data.append((value >> 8) & 0xFF)
        data.append(value & 0xFF)
        data.append(register)

    # Start it, wait a second, start it again, wait another second.
    for _ in range(2):
        data += bytes((0xC4, 0x00, 0x01, 0xD6))   # flag = 1
        data += bytes((0x61, 0x44, 0xAC))         # wait 44100 samples

    data.append(0x66)   # end of stream

    total = 0xA0 + len(data)
    header = bytearray(0xA0)
    header[0:4] = b"Vgm "

    header[0x08] = 0x51
    header[0x09] = 0x01    # version 1.51
    header[0x24] = 60      # rate
    header[0x34] = 0x6C    # VGM data offset: 0xA0 - 0x34

    header[0x9C:0xA0] = struct.pack("<I", 40_000_000)        # QSound clock
    header[0x04:0x08] = struct.pack("<I", total - 4)         # EOF offset

    return bytes(header) + bytes(data)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="toybox-qsound-probe",
        description="Write the synthetic QSound ADPCM probe VGM.",
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=None,
        help=f"output file (default: <repo>/{DEFAULT_OUT.as_posix()})",
    )
    args = parser.parse_args(argv)

    out_path: Path = args.out if args.out is not None else repo_root() / DEFAULT_OUT
    image = build_probe()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(image)
    print(f"  wrote {out_path}: {len(image)} bytes ({0xA0} header + {len(image) - 0xA0} data)")
    return 0
