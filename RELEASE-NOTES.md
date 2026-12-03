# v1.0

Initial public release of Insta360 Stitcher NVENC shim.

- Windows 64-bit `nvEncodeAPI64.dll` proxy, source and MIT license.
- `Install.cmd` and `Uninstall.cmd` handle the administrator prompt.
- HEVC constant QP 15 on fresh installation; existing INI settings preserved.
- H.264 and 8K HEVC/QP10/QP15 short-sample tests passed on one RTX 3080
  Laptop GPU with NVIDIA driver 617.42.

Download `shim_v1.0.zip`, extract it, close Stitcher, and run `Install.cmd`.
To remove the shim, close Stitcher and run `Uninstall.cmd`.

The public release is v1.0. Its tested DLL retains internal build label 1.1.
The filename stays `nvEncodeAPI64.dll`, as required by the engine.

This project is not affiliated with Insta360 or NVIDIA.
