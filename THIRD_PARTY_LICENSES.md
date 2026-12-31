# Third-Party Licenses & Components

Z-Player keeps third-party notices and license obligations documented here.

## Bundled / Integrated Components

- **RIFE v4.6** (`Practical-RIFE` by `hzwer`): MIT License.
  Official repository: https://github.com/hzwer/Practical-RIFE
- **RIFE model weights** (`flownet.bin` / `flownet.param` from `rife-ncnn-vulkan` by `nihui`): MIT License.
  Official repository: https://github.com/nihui/rife-ncnn-vulkan
- **LZMA SDK** (Igor Pavlov): Public Domain.
- **Windows System APIs** (Direct3D 11, Direct2D, DirectWrite, Media Foundation, WASAPI): Microsoft Windows OS components.

## Optional On-Demand External Modules

The following x64 components are **not bundled** inside `Z-Player.exe`. When chosen by the user, Z-Player downloads them directly from their official upstream releases into `%LOCALAPPDATA%\Z-Player\` and silently checks for updates in the background:

- **FFmpeg 8.1 x64 LGPL Shared** (BtbN builds: `avutil-60`, `swresample-6`, `swscale-9`, `avcodec-62`, `avformat-62`): LGPL-2.1 License.
  Official website: https://ffmpeg.org/
- **yt-dlp x64**: Public Domain (Unlicense).
  Official repository: https://github.com/yt-dlp/yt-dlp
