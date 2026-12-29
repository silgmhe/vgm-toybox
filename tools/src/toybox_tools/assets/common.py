"""Shared byte-buffer plumbing for the test-asset generators.

Every generator builds little-endian song data with :class:`Writer` and returns a mapping of
file name to bytes. Kept in one place so the generators describe the song, not the byte
packing.
"""

from __future__ import annotations

import struct


class Writer:
    """Append-only byte buffer with little-endian helpers and in-place patching."""

    def __init__(self) -> None:
        self._data = bytearray()

    def __len__(self) -> int:
        return len(self._data)

    def data(self) -> bytes:
        return bytes(self._data)

    def u8(self, value: int) -> None:
        self._data.append(value & 0xFF)

    def u16(self, value: int) -> None:
        self._data += struct.pack("<H", value & 0xFFFF)

    def u32(self, value: int) -> None:
        self._data += struct.pack("<I", value & 0xFFFFFFFF)

    def ascii(self, text: str) -> None:
        self._data += text.encode("ascii")

    def raw(self, data: bytes | bytearray) -> None:
        self._data += data

    def patch_u8(self, offset: int, value: int) -> None:
        self._data[offset] = value & 0xFF

    def patch_u16(self, offset: int, value: int) -> None:
        self._data[offset : offset + 2] = struct.pack("<H", value & 0xFFFF)

    def patch_u32(self, offset: int, value: int) -> None:
        self._data[offset : offset + 4] = struct.pack("<I", value & 0xFFFFFFFF)
