# Loads the MSVC developer environment into the current PowerShell process so CMake can use
# Ninja on Windows, the same generator macOS and Linux use. GitHub's Windows runners do not
# start with Visual Studio's environment initialised: vswhere locates the installation and
# vcvars (a batch file, so cmd.exe runs it) dumps the environment, which is then imported.
param(
    [Parameter(Mandatory)]
    [ValidateSet('x64', 'x86', 'arm64')]
    [string]$Arch
)

$ErrorActionPreference = 'Stop'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) {
    throw "vswhere.exe not found at $vswhere"
}

$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    $vsPath = & $vswhere -latest -products * -property installationPath
}
if (-not $vsPath) {
    throw 'No Visual Studio installation with the C++ tools was found'
}

# arm64 comes in two shapes: the ARM64 build tools running natively on an arm64 host
# (vcvarsarm64.bat), or the x64_arm64 cross tools on an x64 host (vcvarsall.bat).
$isArmHost = $env:PROCESSOR_ARCHITECTURE -eq 'ARM64' -or $env:PROCESSOR_ARCHITEW6432 -eq 'ARM64'
if ($Arch -eq 'arm64' -and $isArmHost) {
    $vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvarsarm64.bat'
    $vcvarsArgs = ''
} elseif ($Arch -eq 'arm64') {
    $vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvarsall.bat'
    $vcvarsArgs = ' x64_arm64'
} elseif ($Arch -eq 'x86') {
    $vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars32.bat'
    $vcvarsArgs = ''
} else {
    $vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
    $vcvarsArgs = ''
}
if (-not (Test-Path -LiteralPath $vcvars)) {
    throw "'$vcvars' not found - is the C++ workload (and, for arm64, the ARM64 build tools) installed?"
}

# A temporary batch file avoids quoting the path through cmd /c.
$tempDir = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { [System.IO.Path]::GetTempPath() }
$envBat = Join-Path $tempDir 'init-msvc-env.bat'
@(
    '@echo off'
    "call `"$vcvars`"$vcvarsArgs >nul"
    'if errorlevel 1 exit /b 1'
    'set'
) | Set-Content -LiteralPath $envBat -Encoding ASCII

# Native tools write diagnostics to stderr, which Windows PowerShell turns into a terminating
# error under ErrorActionPreference = 'Stop'; the exit code is the real answer.
$previousPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
try {
    $lines = & cmd.exe /c "`"$envBat`""
    $exitCode = $LASTEXITCODE
} finally {
    $ErrorActionPreference = $previousPreference
}
if ($exitCode -ne 0) {
    throw "Failed to initialize the MSVC environment via '$vcvars'"
}
foreach ($line in $lines) {
    if ($line -match '^([^=]+)=(.*)$') {
        [System.Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
    }
}
if (-not (Get-Command 'cl.exe' -ErrorAction SilentlyContinue)) {
    throw 'cl.exe is not available after initializing the MSVC environment'
}
