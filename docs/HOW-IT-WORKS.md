# Compatibility path

The tested engine is `tools\ProStitcher\ProStitcher.exe` from Insta360
Stitcher 4.0. Its SHA-256 is
`994be893e9107957f3c9fe8c9f5051ab933fea523fbb612305fcc600f7230d87`.

On driver 617.42, the engine's legacy preset query was refused. A preset-only
GUID replacement was insufficient: current preset initialization expects
tuning information absent from API 8.0's initialization layout. Current
preset lookahead also exceeded the engine's four bitstream buffers.

The app-local proxy exports `NvEncodeAPICreateInstance` and
`NvEncodeAPIGetMaxSupportedVersion`, loading the real library by its Windows
system-directory path. It obtains a supported function table and installs
hooks only when every required function is present on both sides.

For the engine's API 8.x layout, the shim maps preset queries to P1-P7 plus
tuning through `nvEncGetEncodePresetConfigEx`, clears the initialization
preset when a configuration was supplied, and removes lookahead. A null
configuration is forwarded without that adaptation. Per-codec overrides
come from `nvenc-shim.ini` or `NVENC_SHIM_INI`.

The `hq` to P7/high-quality mapping is specific to this shim. NVIDIA's
migration tables vary by codec, rate control, resolution and architecture;
they are not a universal HQ=P7 equivalence. Clearing the initialization
preset is a demonstrated workaround, rather than NVIDIA's general migration
recommendation to retain a preset with a copied configuration.

The default log is `%LOCALAPPDATA%\Insta360Stitcher\nvenc-shim.log`.
`NVENC_SHIM_LOG` chooses another file. `NVENC_SHIM_TRACE=1` adds buffer,
resource and picture traces. No NVIDIA driver library or Stitcher executable
is included in this project.

References:

- [NVIDIA NVENC programming guide](https://docs.nvidia.com/video-technologies/video-codec-sdk/13.1/nvenc-video-encoder-api-prog-guide/index.html)
- [NVIDIA preset migration guide](https://docs.nvidia.com/video-technologies/video-codec-sdk/13.1/nvenc-preset-migration-guide/index.html)
- [SDK 8.0 header as shipped by FFmpeg n3.4](https://github.com/FFmpeg/FFmpeg/blob/n3.4/compat/nvenc/nvEncodeAPI.h)
- [Related NVENC compatibility shim](https://github.com/luizhtss/nvenc_shim)
