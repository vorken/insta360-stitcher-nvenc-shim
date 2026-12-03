# MIT licensed; see LICENSE. Interactive entry point for Install/Uninstall.cmd.
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][ValidateSet('Install','Uninstall')][string]$Action,
    [string]$EngineDir='',
    [switch]$Elevated
)
$ErrorActionPreference='Stop'

function Test-Administrator {
    $identity=[Security.Principal.WindowsIdentity]::GetCurrent()
    $principal=New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Get-EngineFolder([string]$Selected) {
    if ($Selected) {
        $candidate=[IO.Path]::GetFullPath($Selected)
        if (-not (Test-Path -LiteralPath (Join-Path $candidate 'ProStitcher.exe') -PathType Leaf)) {
            throw 'The selected folder does not contain ProStitcher.exe.'
        }
        return $candidate
    }
    $candidate='C:\Program Files (x86)\Insta360Stitcher\tools\ProStitcher'
    if (Test-Path -LiteralPath (Join-Path $candidate 'ProStitcher.exe') -PathType Leaf) { return $candidate }
    Add-Type -AssemblyName System.Windows.Forms
    $picker=New-Object System.Windows.Forms.FolderBrowserDialog
    try {
        $picker.Description='Select the folder containing Insta360 Stitcher tools\ProStitcher\ProStitcher.exe'
        $picker.ShowNewFolderButton=$false
        if ($picker.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { throw 'Folder selection was cancelled.' }
        return Get-EngineFolder $picker.SelectedPath
    } finally { $picker.Dispose() }
}

function Assert-Package {
    $manifest=Join-Path $PSScriptRoot 'SHA256SUMS.txt'
    if (-not (Test-Path -LiteralPath $manifest -PathType Leaf)) { throw 'SHA256SUMS.txt is missing. Extract the complete release ZIP.' }
    $required=@('Install-Shim.ps1','Uninstall-Shim.ps1','nvEncodeAPI64.dll','nvenc-shim.ini')
    $seen=@{}
    foreach ($line in [IO.File]::ReadAllLines($manifest)) {
        if ($line -notmatch '^([a-f0-9]{64}) \*\./(.+)$') { throw 'The package manifest is not valid.' }
        $hash=$Matches[1];$relative=$Matches[2]
        if ($required -notcontains $relative) { continue }
        if ($seen.ContainsKey($relative)) { throw "Duplicate manifest entry: $relative" }
        $path=Join-Path $PSScriptRoot $relative
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Package file missing: $relative. Extract all ZIP files first." }
        if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLower() -cne $hash) { throw "Package file failed its checksum: $relative" }
        $seen[$relative]=$true
    }
    foreach ($name in $required) { if (-not $seen.ContainsKey($name)) { throw "Manifest entry missing: $name" } }
}

function Invoke-Setup {
    Assert-Package
    $folder=Get-EngineFolder $EngineDir
    $running=@(Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -match '^(ProStitcher|Insta360.?Stitcher|BatchStitcher)$' })
    if ($running.Count) { throw 'Close Stitcher and stop running stitch jobs before setup.' }
    $admin=Test-Administrator
    if ($Elevated -and -not $admin) { throw 'Administrator access was not granted.' }
    if (-not $admin) {
        # Base64 passes literal paths safely through Windows command-line parsing,
        # including spaces, apostrophes and non-ASCII characters. No shell command
        # is assembled from unquoted path data.
        $scriptLiteral="'"+$PSCommandPath.Replace("'","''")+"'"
        $folderLiteral="'"+$folder.Replace("'","''")+"'"
        $command="& $scriptLiteral -Action $Action -EngineDir $folderLiteral -Elevated; exit `$LASTEXITCODE"
        $encoded=[Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($command))
        $windowsPowerShell=Join-Path ([Environment]::GetFolderPath('System')) 'WindowsPowerShell\v1.0\powershell.exe'
        $child=Start-Process -FilePath $windowsPowerShell -Verb RunAs -WindowStyle Hidden `
            -ArgumentList @('-NoLogo','-NoProfile','-STA','-ExecutionPolicy','Bypass','-EncodedCommand',$encoded) -Wait -PassThru
        return [int]$child.ExitCode
    }
    $script=Join-Path $PSScriptRoot ($Action+'-Shim.ps1')
    & $script -EngineDir $folder
    Add-Type -AssemblyName System.Windows.Forms
    $message=if ($Action -eq 'Install') {
        "Installation complete.`r`n`r`n$folder`r`n`r`nExisting INI settings were preserved. A new INI uses HEVC QP 15.`r`nOpen Stitcher and run its hardware test."
    } else {
        "Removal complete.`r`n`r`nThe shim DLL was removed. INI settings were kept."
    }
    [void][System.Windows.Forms.MessageBox]::Show($message,'Insta360 Stitcher NVENC shim',
        [System.Windows.Forms.MessageBoxButtons]::OK,[System.Windows.Forms.MessageBoxIcon]::Information)
    return 0
}

# Dot-sourcing exposes functions for offline action tests without executing setup.
if ($MyInvocation.InvocationName -ne '.') {
    try { exit (Invoke-Setup) }
    catch {
        Write-Host ('Setup stopped: '+$_.Exception.Message)
        if ($Elevated) {
            Add-Type -AssemblyName System.Windows.Forms
            [void][System.Windows.Forms.MessageBox]::Show(('Setup stopped: '+$_.Exception.Message),
                'Insta360 Stitcher NVENC shim',[System.Windows.Forms.MessageBoxButtons]::OK,
                [System.Windows.Forms.MessageBoxIcon]::Error)
        }
        exit 1
    }
}
