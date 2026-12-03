<#
    Removes the NVENC shim from the Insta360 Stitcher engine folder. After
    this the engine behaves exactly as before the shim was installed.
    The settings file nvenc-shim.ini is kept: it may hold settings of your own
    and does nothing without the shim. -DeleteSettings removes it too.
    The program folder needs an Administrator PowerShell.
#>
param(
    [string]$EngineDir = 'C:\Program Files (x86)\Insta360Stitcher\tools\ProStitcher',
    [switch]$DeleteSettings,
    # Option of the first version, now the default; kept so that commands
    # written for it still run.
    [switch]$KeepSettings,
    [switch]$Force
)
$ErrorActionPreference = 'Stop'
if ($DeleteSettings -and $KeepSettings) { throw 'Use either -DeleteSettings or -KeepSettings, not both.' }

# The shim builds that were reviewed. Another nvEncodeAPI64.dll is removed only with -Force.
$reviewedShims = @(
    '9970ceb14b6974a16f6baf8ada017ad7ab043e32ef4d325e7cc8de1dcb8db891',   # 1.1
    '38c5f5ac1b5a01389f0b2a49adec1a5fb9611668464f81a88b733464e4add9a3'    # 1.0
)

try {
    $target = Join-Path $EngineDir 'nvEncodeAPI64.dll'
    if (Test-Path -LiteralPath $target) {
        $hash = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLower()
        if ($reviewedShims -notcontains $hash -and -not $Force) {
            throw "nvEncodeAPI64.dll in '$EngineDir' is not a reviewed shim (sha256 $hash). -Force removes it anyway."
        }
        Remove-Item -LiteralPath $target
        Write-Host "Removed: $target"
    } else {
        Write-Host "No shim found in '$EngineDir'."
    }

    $targetIni = Join-Path $EngineDir 'nvenc-shim.ini'
    if (Test-Path -LiteralPath $targetIni) {
        if ($DeleteSettings) {
            Remove-Item -LiteralPath $targetIni
            Write-Host "Removed: $targetIni"
        } else {
            Write-Host "Kept: $targetIni (it does nothing without the shim; -DeleteSettings removes it)"
        }
    }
} catch [System.UnauthorizedAccessException], [System.Security.SecurityException] {
    throw "Windows refused the change in '$EngineDir'. Start this in an Administrator PowerShell."
}
Write-Host 'The engine is back to its original behaviour.'
