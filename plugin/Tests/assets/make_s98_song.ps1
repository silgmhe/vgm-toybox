# Generates s98_opna.s98 next to this script: a two-second S98 v1 OPNA song.
#
# Why it exists: the S98 path had only unit tests for the loader, while the interesting
# integration is what a real OPNA rip does - it uploads its ADPCM-B sample through port 1
# register 0x08 (not a VGM data block), keys a Delta-T note from that RAM, and plays an FM note
# over it. The title tag, the loop point and the 100 Hz tick grid are exercised by the same file.
#
#   .\make_s98_song.ps1
#   ..\..\..\build\plugin\vgm_mixer_test.exe s98_opna.s98 2
#
$ErrorActionPreference = 'Stop'

$bytes = New-Object System.Collections.Generic.List[byte]

function Add-U32([uint32]$v) {
	$bytes.Add([byte]($v -band 0xFF))
	$bytes.Add([byte](($v -shr 8) -band 0xFF))
	$bytes.Add([byte](($v -shr 16) -band 0xFF))
	$bytes.Add([byte](($v -shr 24) -band 0xFF))
}

function Add-Ascii([string]$text) {
	foreach ($ch in $text.ToCharArray()) { $bytes.Add([byte][char]$ch) }
}

# Device 0, port 0 is command byte 0x00; port 1 is 0x01.
function Add-Opna([byte]$port, [byte]$reg, [byte]$value) {
	$bytes.Add([byte]($port -band 1))
	$bytes.Add($reg)
	$bytes.Add($value)
}

# 0xFF advances one tick; 0xFE advances (varint + 2) ticks. A single variable-length wait is
# enough for every gap in this song.
function Add-WaitTicks([int]$ticks) {
	if ($ticks -le 0) { return }
	if ($ticks -eq 1) { $bytes.Add(0xFF); return }
	if ($ticks -gt 129) { throw ("wait of {0} ticks is too long for one 0xFE" -f $ticks) }

	$value = $ticks - 2
	$bytes.Add(0xFE)
	$bytes.Add([byte]$value)
}

# --- S98 v1 header (0x40 bytes: 0x20 header + NUL-terminated title tag at 0x20) -----------------
Add-Ascii 'S98'
$bytes.Add([byte][char]'1')
Add-U32 10          # tickMult: 10 / 1000 = 100 Hz, 10 ms per tick
Add-U32 1000        # tickDiv (v1 ignores it and uses the default, but name it anyway)
Add-U32 0           # compression (unused)
Add-U32 0x20        # tagOfs: title string
Add-U32 0x40        # dataOfs
Add-U32 0           # loopOfs - patched after the upload section
Add-U32 0           # reserved at 0x1C

# The title tag lives between 0x20 and 0x40.
Add-Ascii 'S98 OPNA test'
while ($bytes.Count -lt 0x40) { $bytes.Add(0) }

# --- ADPCM-B upload at tick 0 (control 0x68 = REC|MEMDATA + SPOFF) ------------------------------
Add-Opna 1 0x00 0x68        # external-memory write mode
Add-Opna 1 0x01 0x00        # DRAM x1: page shift = 5 - 3 = 2
Add-Opna 1 0x02 0x00        # start page 0 -> byte 0
Add-Opna 1 0x03 0x00
Add-Opna 1 0x04 0x10        # end page 0x10 -> 67 bytes
Add-Opna 1 0x05 0x00

# 64 bytes alternating positive/negative nibbles: a clearly non-silent Delta-T recording.
for ($i = 0; $i -lt 64; $i++) {
	$value = if (($i -band 1) -eq 0) { 0x77 } else { 0x88 }
	Add-Opna 1 0x08 ([byte]$value)
}

Add-Opna 1 0x09 0x00        # DELTA-N 0x4000: the reference playback rate
Add-Opna 1 0x0A 0x40
Add-Opna 1 0x0B 0x60        # moderate output level: leaves headroom under the FM note

# The loop point is the start of the note section: looping re-triggers the notes without
# re-uploading the sample (the chip's RAM is not cleared by a loop).
$loopOfs = $bytes.Count
$bytes[0x18] = [byte]($loopOfs -band 0xFF)
$bytes[0x19] = [byte](($loopOfs -shr 8) -band 0xFF)
$bytes[0x1A] = [byte](($loopOfs -shr 16) -band 0xFF)
$bytes[0x1B] = [byte](($loopOfs -shr 24) -band 0xFF)

# --- note section (tick 0 .. 200 = 2 seconds) ---------------------------------------------------
# YM2608 FM channel 1 at A4: f-number 0x21D, block 4 (same patch the unit tests use).
Add-Opna 0 0x40 0x7F        # channel 1, operator 1 total level
Add-Opna 0 0x4C 0x00        # channel 1, operator 4 total level (carrier)
Add-Opna 0 0x50 0x1F        # attack rate: all four operators reach full level
Add-Opna 0 0x54 0x1F
Add-Opna 0 0x58 0x1F
Add-Opna 0 0x5C 0x1F
Add-Opna 0 0x80 0x0F        # SL 0, fast release
Add-Opna 0 0x84 0x0F
Add-Opna 0 0x88 0x0F
Add-Opna 0 0x8C 0x0F
Add-Opna 0 0xA0 0x1D        # f-number low
Add-Opna 0 0xA4 0x22        # block 4, f-number high
Add-Opna 0 0xB0 0x00        # algorithm 0
Add-Opna 0 0x28 0xF0        # key on channel 1, all operators

Add-WaitTicks 20            # tick 20 (0.20 s): start the Delta-T voice from external memory
Add-Opna 1 0x01 0xC0        # pan L+R (bits 7-6 = 3): control2=0 routes to OUTD_NONE in the core
Add-Opna 1 0x00 0xA0

Add-WaitTicks 70            # tick 90 (0.90 s): level 0 ends the Delta-T note
Add-Opna 1 0x0B 0x00

Add-WaitTicks 10            # tick 100 (1.00 s): release the FM note
Add-Opna 0 0x28 0x00

Add-WaitTicks 100           # tick 200 (2.00 s): one full pass before looping
$bytes.Add(0xFD)

$out = Join-Path $PSScriptRoot 's98_opna.s98'
[System.IO.File]::WriteAllBytes($out, $bytes.ToArray())
"wrote {0} ({1} bytes, 200 ticks = 2.0 s, loop at 0x{2:X})" -f $out, $bytes.Count, $loopOfs
