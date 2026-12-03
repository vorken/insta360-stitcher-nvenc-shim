# Insta360 Stitcher NVENC shim

A drop-in `nvEncodeAPI64.dll` proxy that restores NVENC hardware encoding in
Insta360 Stitcher 4.0 on the tested NVIDIA driver. Tested on one machine with
an RTX 3080 Laptop GPU and driver **617.42**.

This project is not affiliated with Insta360 or NVIDIA.

Public release: **v1.0**. The tested DLL retains its internal build label **1.1**.

## Install

1. Download **shim_v1.0.zip** from **Releases** and extract all files.
2. Close Insta360 Stitcher and Batch Stitcher, including running stitch jobs.
3. Double-click **Install.cmd** and accept the Windows administrator prompt.
4. Open Stitcher, run its hardware test, and enable **Use Hardware Encoding**
   when supported. The GUI test remains a separate check from the command-line
   sample tests reported below.

The installer normally finds the engine at:

```text
C:\Program Files (x86)\Insta360Stitcher\tools\ProStitcher
```

If that folder is absent, a folder chooser asks for the directory containing
`ProStitcher.exe`. The installer adds `nvEncodeAPI64.dll` and `nvenc-shim.ini`
beside that executable. **Keep the DLL filename exactly `nvEncodeAPI64.dll`:**
the engine loads that name. The repository name does not change shipped names.

The installer checks the engine build and DLL hash. A different DLL already
in the engine folder is left in place and installation stops. Existing
`nvenc-shim.ini` settings are preserved.

## Default settings

**HEVC/H.265 uses constant QP 15 on a fresh installation.** This overrides the
application's HEVC bitrate setting. H.264 uses the application's rate control.
Constant QP sets a quantizer; bitrate and file size depend on the footage.

The active default in `nvenc-shim.ini` is:

```ini
[h265]
rc = constqp
qp = 15
```

To use the application's HEVC bitrate again, comment out both `rc` and `qp`
in the installed INI. Changes apply to the next encoder process. Upgrades
preserve an existing INI, so they do not overwrite settings with this default.

## Uninstall

1. Close Stitcher and stop running stitch jobs.
2. Double-click **Uninstall.cmd** and accept the administrator prompt.

This removes the reviewed shim DLL and keeps the INI. The INI has no effect
without the shim. To remove the settings too, open an Administrator PowerShell
in the extracted folder and run:

```powershell
.\Uninstall-Shim.ps1 -DeleteSettings
```

## Check encoding

From a normal PowerShell in the extracted folder:

```powershell
# Default H.264 sample test
.\Test-HardwareEncode.ps1

# 8K HEVC using the installed settings (QP 15 on a fresh install)
.\Test-HardwareEncode.ps1 -Codec h265 -Width 7680 -Height 3840

# Explicit QP 10 for comparison
.\Test-HardwareEncode.ps1 -Codec h265 -Width 7680 -Height 3840 -Settings .\examples\h265-quantizer-10.ini
```

`RESULT: PASS` requires a successful NVENC session and a complete software
decode with matching codec, dimensions and delivered frame count. Tests use
the sample clip included with Stitcher. Logs and output paths are printed by
the script. A separate PowerShell execution policy may require unblocking
downloaded script files; the install/uninstall launchers set policy only for
their own PowerShell process.

## Tested scope

Build 1.1 passed short installed-engine tests for H.264 at 3840x1920 and HEVC
at 7680x3840 with QP 10: 31 delivered and decoded frames each, no reported
encoder failures. The QP 10 HEVC sample averaged **835.74 Mbit/s** for the
video stream, about **6.3 GB/min** at that sample's rate. This is not a bitrate
target or a quality comparison. See [test results](docs/TESTING.md) for the
separate QP 15 default check and validation limits.

Real footage, long runs, audio/HDR/10-bit, other drivers and GPU models, and
GUI hardware-test behavior have not been established by those short tests.

## How it works

The engine uses NVENC API 8.0 and requests retired preset GUIDs. The shim
loads NVIDIA's real encoder library from the Windows system directory,
maps preset queries to the newer `nvEncGetEncodePresetConfigEx` interface,
and disables lookahead that exceeds the engine's four-frame buffering.
Clearing the preset GUID during initialization is a compatibility workaround
for this engine's older structure layout. The default `hq` to P7 mapping is
a chosen mapping, not a claim of equivalent quality or speed.

The engine and its decoding/stitching implementation are unchanged. Technical
details and references are in [docs/HOW-IT-WORKS.md](docs/HOW-IT-WORKS.md).

## Build and license

Source and the reproducible build command are in [source/BUILD.txt](source/BUILD.txt).
The compiled DLL must keep the output name `nvEncodeAPI64.dll`.

Original project code, scripts, settings and documentation are available
under the [MIT license](LICENSE). NVIDIA's header retains its existing
license notice; compiler/runtime notices are in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

Related work: [luizhtss/nvenc_shim](https://github.com/luizhtss/nvenc_shim)
is another NVENC compatibility proxy for applications using older SDKs.
