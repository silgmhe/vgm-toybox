# Generates dro_opl3.dro and dro_dual_opl2.dro next to this script.
#
# Why they exist: the DRO unit tests cover the format reader and loader without libvgm, while
# these two files go through libvgm's DROPlayer and the real PlaybackEngine path.
#   - dro_opl3.dro: v2, header says DualOPL2 but its initialization block writes 0x105 = 1, so
#     libvgm promotes it to OPL3. It has an FM note on bank 0 at 0.000 s, one on bank 1 at
#     0.512 s (through the port-1 selector), a long delay, and a bass-drum trigger at 0.768 s.
#   - dro_dual_opl2.dro: v1 with hardware 2 (DualOPL2 on v0/v1), patch + note on both YM3812s
#     at 0.000 s and 0.500 s, using a v1 two-byte delay and the 0x02/0x03 chip selectors.
#
#   .\make_dro_song.ps1
#   ..\..\..\build\plugin\vgm_mixer_test.exe dro_opl3.dro 2
#
$ErrorActionPreference = 'Stop'

function Add-U16($bytes, [uint16]$value) {
	$bytes.Add([byte]($value -band 0xFF))
	$bytes.Add([byte](($value -shr 8) -band 0xFF))
}

function Add-U32($bytes, [uint32]$value) {
	$bytes.Add([byte]($value -band 0xFF))
	$bytes.Add([byte](($value -shr 8) -band 0xFF))
	$bytes.Add([byte](($value -shr 16) -band 0xFF))
	$bytes.Add([byte](($value -shr 24) -band 0xFF))
}

function Add-Ascii($bytes, [string]$text) {
	foreach ($ch in $text.ToCharArray()) {
		$bytes.Add([byte][char]$ch)
	}
}

function Add-V2Register($data, $regIndex, [int]$port, [int]$register, [int]$value) {
	if (-not $regIndex.ContainsKey($register)) {
		throw ("register 0x{0:X2} is not in the v2 map" -f $register)
	}

	$code = $regIndex[$register]
	if ($port -ne 0) {
		$code = $code -bor 0x80
	}

	$data.Add([byte]$code)
	$data.Add([byte]$value)
}

function Add-V2ShortWait($data, [int]$code, [int]$milliseconds) {
	if ($milliseconds -lt 1 -or $milliseconds -gt 256) {
		throw ("a v2 short delay is 1..256 ms, not {0}" -f $milliseconds)
	}

	$data.Add([byte]$code)
	$data.Add([byte]($milliseconds - 1))
}

function Add-V2LongWait($data, [int]$code, [int]$milliseconds) {
	if ($milliseconds -lt 256 -or ($milliseconds % 256) -ne 0 -or $milliseconds -gt 65536) {
		throw ("a v2 long delay is a multiple of 256 in 256..65536 ms, not {0}" -f $milliseconds)
	}

	$data.Add([byte]$code)
	$data.Add([byte](($milliseconds / 256) - 1))
}

function Add-V1Register($data, [int]$register, [int]$value) {
	$data.Add([byte]$register)
	$data.Add([byte]$value)
}

function Add-V1ShortWait($data, [int]$milliseconds) {
	if ($milliseconds -lt 1 -or $milliseconds -gt 256) {
		throw ("a v1 short delay is 1..256 ms, not {0}" -f $milliseconds)
	}

	$data.Add(0x00)
	$data.Add([byte]($milliseconds - 1))
}

function Add-V1LongWait($data, [int]$milliseconds) {
	# 0x01 followed by a 16-bit count. The low byte is 0xF3/0x... here, outside the unescaped
	# register-write shape (0x00/0x20 low, 0x08/>=0x20 high), so it stays a delay.
	if ($milliseconds -lt 1 -or $milliseconds -gt 65536) {
		throw ("a v1 two-byte delay is 1..65536 ms, not {0}" -f $milliseconds)
	}

	$value = $milliseconds - 1
	$data.Add(0x01)
	$data.Add([byte]($value -band 0xFF))
	$data.Add([byte](($value -shr 8) -band 0xFF))
}

# --- dro_opl3.dro -----------------------------------------------------------------------------
$regMap = [byte[]]@(0x05, 0x20, 0x23, 0x40, 0x43, 0x60, 0x63, 0x80, 0x83,
					0xC0, 0xE0, 0xE3, 0xBD, 0xA0, 0xB0)
$regIndex = @{}
for ($i = 0; $i -lt $regMap.Count; $i++) {
	$regIndex[[int]$regMap[$i]] = $i
}

$v2Data = New-Object System.Collections.Generic.List[byte]

# Initialization block: everything before the first delay. 0x105 = 1 is what turns the header's
# DualOPL2 into OPL3 in libvgm's default detection mode.
Add-V2Register $v2Data $regIndex 1 0x05 0x01
foreach ($port in 0..1) {
	Add-V2Register $v2Data $regIndex $port 0x20 0x01
	Add-V2Register $v2Data $regIndex $port 0x23 0x01
	Add-V2Register $v2Data $regIndex $port 0x40 0x10
	Add-V2Register $v2Data $regIndex $port 0x43 0x00
	Add-V2Register $v2Data $regIndex $port 0x60 0xF0
	Add-V2Register $v2Data $regIndex $port 0x63 0xF0
	Add-V2Register $v2Data $regIndex $port 0x80 0x77
	Add-V2Register $v2Data $regIndex $port 0x83 0x77
	# 0xC0 = 0x3E: feedback 7, serial connection, and OPL3 register 0xC0 bits 4/5 (left/right
	# output enable). AdLibEmu's OPL3 core multiplies each channel by those bits, so clearing
	# them makes the chip silent even though the key-on and frequency are correct.
	Add-V2Register $v2Data $regIndex $port 0xC0 0x3E
	Add-V2Register $v2Data $regIndex $port 0xE0 0x00
	Add-V2Register $v2Data $regIndex $port 0xE3 0x01
}

# FM 1 (bank 0, channel 0) at A4: FNUM 0x244, block 4, key on.
Add-V2Register $v2Data $regIndex 0 0xA0 0x44
Add-V2Register $v2Data $regIndex 0 0xB0 0x32

Add-V2LongWait $v2Data 0x7B 512			# tick 512

# FM 10 (bank 1, channel 0) at A4.
Add-V2Register $v2Data $regIndex 1 0xA0 0x44
Add-V2Register $v2Data $regIndex 1 0xB0 0x32

Add-V2ShortWait $v2Data 0x7A 256		# tick 768

# Release both FM voices and hit the bass drum: 0xBD bit 5 enables rhythm, bit 4 is the hit.
Add-V2Register $v2Data $regIndex 0 0xB0 0x12
Add-V2Register $v2Data $regIndex 1 0xB0 0x12
Add-V2Register $v2Data $regIndex 0 0xBD 0x30

Add-V2ShortWait $v2Data 0x7A 100		# tick 868
Add-V2Register $v2Data $regIndex 0 0xBD 0x20

Add-V2ShortWait $v2Data 0x7A 132		# tick 1000, the end of a one-second song

$v2Image = New-Object System.Collections.Generic.List[byte]
Add-Ascii $v2Image 'DBRAWOPL'
Add-U16 $v2Image 2						# major at 0x08
Add-U16 $v2Image 0						# minor at 0x0A
Add-U32 $v2Image ([uint32]($v2Data.Count / 2))		# data length in pairs at 0x0C
Add-U32 $v2Image 1000					# length in ms at 0x10
$v2Image.Add(1)							# hardware at 0x14: DualOPL2; 0x105 promotes it to OPL3
$v2Image.Add(0)							# format at 0x15: interleaved
$v2Image.Add(0)							# compression at 0x16: none
$v2Image.Add(0x7A)						# cmdDlyShort at 0x17
$v2Image.Add(0x7B)						# cmdDlyLong at 0x18
$v2Image.Add([byte]$regMap.Count)		# regCmdCnt at 0x19
foreach ($reg in $regMap) {
	$v2Image.Add([byte]$reg)
}
foreach ($byte in $v2Data) {
	$v2Image.Add($byte)
}

$v2Path = Join-Path $PSScriptRoot 'dro_opl3.dro'
[System.IO.File]::WriteAllBytes($v2Path, $v2Image.ToArray())
"wrote {0} ({1} bytes, {2} pairs, 1000 ticks = 1.0 s)" -f $v2Path, $v2Image.Count, $v2Data.Count / 2

# --- dro_dual_opl2.dro ------------------------------------------------------------------------
$v1Data = New-Object System.Collections.Generic.List[byte]

# Flat register/value pairs: an array of arrays would depend on how PowerShell flattens nested
# arrays, while a flat list indexed by two is unambiguous.
$opl2Patch = @(
	0x20, 0x01, 0x23, 0x01,
	0x40, 0x10, 0x43, 0x00,
	0x60, 0xF0, 0x63, 0xF0,
	0x80, 0x77, 0x83, 0x77,
	0xC0, 0x0E,
	0xA0, 0x44, 0xB0, 0x32
)

function Add-V1Opl2Voice($data) {
	for ($i = 0; $i -lt $opl2Patch.Count; $i += 2) {
		Add-V1Register $data $opl2Patch[$i] $opl2Patch[$i + 1]
	}
}

# Chip 0 at tick 0.
Add-V1Opl2Voice $v1Data

Add-V1LongWait $v1Data 500				# tick 500: a v1 two-byte delay

# Chip 1 at tick 500: 0x03 selects the second chip for DualOPL2.
$v1Data.Add(0x03)
Add-V1Opl2Voice $v1Data

Add-V1ShortWait $v1Data 100				# tick 600

# Key off chip 1, then select chip 0 and key it off too.
Add-V1Register $v1Data 0xB0 0x12
$v1Data.Add(0x02)
Add-V1Register $v1Data 0xB0 0x12

Add-V1ShortWait $v1Data 200				# tick 800, the end of the song

$v1Image = New-Object System.Collections.Generic.List[byte]
Add-Ascii $v1Image 'DBRAWOPL'
Add-U16 $v1Image 0						# minor at 0x08
Add-U16 $v1Image 1						# major at 0x0A
Add-U32 $v1Image 800					# length in ms at 0x0C
Add-U32 $v1Image ([uint32]$v1Data.Count)	# data size at 0x10
Add-U32 $v1Image 2						# hardware at 0x14: v1 value 2 is DualOPL2
foreach ($byte in $v1Data) {
	$v1Image.Add($byte)
}

$v1Path = Join-Path $PSScriptRoot 'dro_dual_opl2.dro'
[System.IO.File]::WriteAllBytes($v1Path, $v1Image.ToArray())
"wrote {0} ({1} bytes, 800 ticks = 0.8 s)" -f $v1Path, $v1Image.Count
