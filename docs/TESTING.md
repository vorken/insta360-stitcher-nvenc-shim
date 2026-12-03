# Test results

Release **v1.0**, DLL internal build **1.1**. Tested on **one machine**:
Windows 11, Insta360 Stitcher 4.0, RTX 3080 Laptop GPU, NVIDIA driver 617.42.
All results below were captured on 3 December 2026 using the installed engine.

| Case | Resolution | Frames | MP4 bytes | Video Mbit/s | Result |
|---|---|---:|---:|---:|---|
| H.264 | 3840x1920 | 31 | 5,088,050 | 39.38 | PASS |
| HEVC QP 10 | 7680x3840 | 31 | 107,951,291 | 835.74 | PASS |
| HEVC QP 15 default | 7680x3840 | 31 | 63,847,378 | 494.29 | PASS |

Each test used the application-provided sample, a one-second trim and the
P7/high-quality mapping. Each engine and helper exited 0, NVENC delivered
31 frames with no picture failures, and the output decoded completely in
software with the expected codec and dimensions.

The QP 15 test used the installed INI directly, without a `-Settings` override.
Driver-reported frame-average QP was 15 throughout; the QP 10 comparison
reported 10 throughout. These are frame averages, not a fidelity measurement.

QP 10 averaged about **836 Mbit/s**, approximately **6.3 GB/min** at that
sample's rate. QP 15 averaged about **494 Mbit/s**, approximately **3.7 GB/min**.
Constant QP is not a bitrate target; other footage produces different rates.

Exact rates, output hashes and configuration identifiers are recorded in
[TEST-RESULTS.json](TEST-RESULTS.json). Corresponding shim logs are in
[test-logs](test-logs); local capture/package paths are replaced in those
copies. No application executable, driver library or sample video is included.

The same DLL/source passed 73 simulated-driver scenarios, normally and under
AddressSanitizer. The helper's saved 125-case suite passed in Windows
PowerShell 5.1 and PowerShell 7; independent checks covered all 56 log formats
and the prior failure cases. Setup launchers are checked separately with OS
actions mocked, including elevation cancellation and quoted paths.

These short tests do not establish GUI hardware-test behavior, real-footage
processing, long-duration stability, audio/HDR/10-bit, speed, or visual accuracy.
No broader GPU/driver compatibility claim follows from one machine.
