<#
    Puts the NVENC shim next to the Insta360 Stitcher engine.
    Changes: adds nvEncodeAPI64.dll to the engine folder and, if absent,
    nvenc-shim.ini. No registry, service, scheduled task, driver or application
    file is touched. Uninstall-Shim.ps1 reverses it; it keeps nvenc-shim.ini
    and removes that file too when given -DeleteSettings.
    -Force overrides only the check of the engine build. A different
    nvEncodeAPI64.dll that is already in the folder is never replaced.
    The program folder needs an Administrator PowerShell.
#>
param(
    [string]$EngineDir = 'C:\Program Files (x86)\Insta360Stitcher\tools\ProStitcher',
    [switch]$Force
)
$ErrorActionPreference = 'Stop'

# The engine build the shim was tested with, and the reviewed shim build.
$testedEngine = '994be893e9107957f3c9fe8c9f5051ab933fea523fbb612305fcc600f7230d87'
$reviewedShim = '9970ceb14b6974a16f6baf8ada017ad7ab043e32ef4d325e7cc8de1dcb8db891'

function Get-Sha256([string]$Path) {
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLower()
}

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$source = Join-Path $here 'nvEncodeAPI64.dll'
$sourceIni = Join-Path $here 'nvenc-shim.ini'
$engine = Join-Path $EngineDir 'ProStitcher.exe'
if (-not (Test-Path -LiteralPath $engine)) { throw "No ProStitcher.exe in '$EngineDir'." }
if (-not (Test-Path -LiteralPath $source)) { throw 'nvEncodeAPI64.dll is missing next to this script.' }

$shimHash = Get-Sha256 $source
if ($shimHash -ne $reviewedShim) {
    throw "nvEncodeAPI64.dll next to this script is not the reviewed build (sha256 $shimHash). Nothing is installed."
}

$engineHash = Get-Sha256 $engine
if ($engineHash -ne $testedEngine -and -not $Force) {
    throw "This engine was not the one tested with the shim (sha256 $engineHash). Inspect it first; -Force installs anyway."
}

try {
    $target = Join-Path $EngineDir 'nvEncodeAPI64.dll'
    if (Test-Path -LiteralPath $target) {
        $existing = Get-Sha256 $target
        if ($existing -ne $shimHash) {
            throw "A different nvEncodeAPI64.dll is already in '$EngineDir' (sha256 $existing). It is left alone."
        }
        Write-Host "The shim is already installed: $target"
    } else {
        Copy-Item -LiteralPath $source -Destination $target
        if ((Get-Sha256 $target) -ne $shimHash) {
            Remove-Item -LiteralPath $target
            throw 'The installed copy does not match; it was removed again.'
        }
        Write-Host "Installed: $target"
    }

    $targetIni = Join-Path $EngineDir 'nvenc-shim.ini'
    if (Test-Path -LiteralPath $targetIni) {
        Write-Host "Kept the existing settings: $targetIni"
    } elseif (Test-Path -LiteralPath $sourceIni) {
        Copy-Item -LiteralPath $sourceIni -Destination $targetIni
        Write-Host "Installed settings file (HEVC constant QP 15): $targetIni"
    }
} catch [System.UnauthorizedAccessException], [System.Security.SecurityException] {
    throw "Windows refused the write into '$EngineDir'. Start this in an Administrator PowerShell."
}

Write-Host ''
Write-Host 'Engine   sha256' $engineHash
Write-Host 'Shim     sha256' $shimHash
Write-Host 'Next: in Stitcher run the hardware test again and tick "Use Hardware Encoding".'
Write-Host 'Optional check: Test-HardwareEncode.ps1 (no administrator rights needed).'
Write-Host "The shim logs to $env:LOCALAPPDATA\Insta360Stitcher\nvenc-shim.log"
