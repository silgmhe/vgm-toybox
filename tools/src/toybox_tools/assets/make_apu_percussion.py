"""Generates apu_percussion.nsf: the 2A03's two sample-based voices, both audible and both moving.

Why it exists: the noise channel's sixteen period settings and the DPCM channel's sample slots
are numbered into notes so a panel can draw them and a MIDI port can send them - but nothing in
the corpus ever plays either for long enough to check. A file that holds one period and one
sample would pass either way; this one steps through four periods and two samples.

How it works: PLAY has no branches at all. It shifts the frame counter down and uses the result
as a table index, so every 64 frames the noise period advances through the table, and every 128
frames the DPCM address toggles between the two slots. Writing $4015 on every frame retriggers
the sample, which is also what keeps the noise's length counter from running out.

DPCM samples have to live at $C000 and up, because $4012 addresses them as ($C000 + value*64).
The ROM therefore runs to $C040 + 17 bytes - the file is 16 KB of mostly padding, which is the
price of testing a channel that reads its data from the top of the address space.

    uv run --project tools toybox-assets apu_percussion
    ../../../build/plugin/vgm_nsf_probe.exe apu_percussion.nsf --chips

Expect Noise on one of 43..58 and DPCM on 60 or 61.
"""

from __future__ import annotations

from .common import Writer


def _build_rom() -> tuple[bytes, int]:
    """Assemble the 6502 program, its tables and the two DPCM samples; return (rom, play addr)."""
    rom = bytearray()

    def emit(data: list[int]) -> None:
        rom.extend(data)

    def pad_to(offset: int) -> None:
        while len(rom) < offset:
            rom.append(0)

    # --- INIT at $8000 -------------------------------------------------------------------------
    emit([0xA9, 0x1F, 0x8D, 0x15, 0x40])    # LDA #$1F : STA $4015 - enable all five voices
    emit([0xA9, 0x1F, 0x8D, 0x0C, 0x40])    # LDA #$1F : STA $400C - noise, constant volume 15
    emit([0xA9, 0x0F, 0x8D, 0x0F, 0x40])    # LDA #$0F : STA $400F - noise length counter
    emit([0x60])                            # RTS

    # --- PLAY at $8010 -------------------------------------------------------------------------
    pad_to(0x10)
    play_address = 0x8000 + len(rom)

    emit([0xE6, 0x00])                      # INC $00     - frame counter
    emit([0xA5, 0x00])                      # LDA $00

    # noise period: (frame >> 6) & 7, one step every 64 frames
    for _ in range(6):
        emit([0x4A])                        # LSR A x6
    emit([0x29, 0x07])                      # AND #$07
    emit([0xAA])                            # TAX
    emit([0xBD, 0x60, 0x80])                # LDA noiseperiods,X   ($8060)
    emit([0x8D, 0x0E, 0x40])                # STA $400E
    emit([0xA9, 0x0F, 0x8D, 0x0F, 0x40])    # LDA #$0F : STA $400F - reload the length counter

    # DPCM slot: (frame >> 7) & 1, one step every 128 frames
    emit([0xA5, 0x00])                      # LDA $00
    for _ in range(7):
        emit([0x4A])                        # LSR A x7
    emit([0x29, 0x01])                      # AND #$01
    emit([0xAA])                            # TAX
    emit([0xBD, 0x68, 0x80])                # LDA dpcmaddr,X       ($8068)
    emit([0x8D, 0x12, 0x40])                # STA $4012 - sample address
    emit([0xA9, 0x01, 0x8D, 0x13, 0x40])    # LDA #$01 : STA $4013 - 17 bytes
    emit([0xA9, 0x0C, 0x8D, 0x10, 0x40])    # LDA #$0C : STA $4010 - 8.4 kHz, no loop
    emit([0xA9, 0x1F, 0x8D, 0x15, 0x40])    # LDA #$1F : STA $4015 - retrigger
    emit([0x60])                            # RTS

    # --- tables --------------------------------------------------------------------------------
    pad_to(0x60)
    emit([0x00, 0x05, 0x0A, 0x0F, 0x00, 0x05, 0x0A, 0x0F])  # noise periods, four distinct

    pad_to(0x68)
    emit([0x00, 0x01])                      # $4012 values: $C000 and $C040

    # --- the two DPCM samples, at $C000 and $C040 ----------------------------------------------
    # Different bytes on purpose: the scan keys a note on the address, FamiStudio keys it on the
    # sample's contents, and identical contents would let the two disagree without either noticing.
    pad_to(0x4000)
    emit([0xAA] * 17)                       # 10101010 - a square the DAC can follow
    pad_to(0x4040)
    emit([0xCC] * 17)                       # 11001100 - a wider one, so the two differ

    return bytes(rom), play_address


def generate() -> dict[str, bytes]:
    rom, play_address = _build_rom()

    header = Writer()
    header.ascii("NESM")
    header.u8(0x1A)
    header.u8(1)                            # version
    header.u8(1)                            # songs
    header.u8(1)                            # starting song
    header.u16(0x8000)                      # load address
    header.u16(0x8000)                      # init address
    header.u16(play_address)                # play address

    header.ascii("APU percussion")
    while len(header) < 0x6E:
        header.u8(0)
    header.u16(16666)                       # NTSC speed
    while len(header) < 0x78:
        header.u8(0)
    header.u16(19997)                       # PAL speed
    header.u8(0x00)                         # chip flags: the 2A03 only
    while len(header) < 0x80:
        header.u8(0)

    return {"apu_percussion.nsf": header.data() + rom}
