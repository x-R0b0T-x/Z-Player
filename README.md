<div align="center">
  <img src="assets/zplayer-logo-512.png" alt="Z-Player Logo" width="190" />
  <h1>Z-Player</h1>
  <p><strong>Free, Ultra-Light &amp; Portable 60 / 90 / 120 FPS GPU Media Player for Windows 11 / 10</strong></p>
  <p><em>Real-time AI frame interpolation (RIFE v4.6 &amp; adaptive MEMC), zero black bars, YouTube/web playback, and auto-updating x64 modules in a single executable.</em></p>

  <p>
    <a href="https://github.com/x-R0b0T-x/Z-Player/releases/latest"><img alt="Download Z-Player v1.1 Portable ZIP" src="https://img.shields.io/badge/DOWNLOAD_v1.1-PORTABLE_WINDOWS_x64-38BDF8?style=for-the-badge&logo=windows&logoColor=06080C&labelColor=0D111A"></a>
    &nbsp;
    <a href="https://github.com/x-R0b0T-x/Z-Player/stargazers"><img alt="GitHub Stars" src="https://img.shields.io/github/stars/x-R0b0T-x/Z-Player?style=for-the-badge&logo=github&color=34D399&labelColor=0D111A"></a>
  </p>

  <p>
    <img alt="Windows 11/10 x64" src="https://img.shields.io/badge/Platform-Windows_11%2F10_x64-0078D4?style=flat-square&logo=windows&logoColor=white">
    <img alt="Portable 10.7 MB" src="https://img.shields.io/badge/Portable_EXE-~10.7_MB-38BDF8?style=flat-square&labelColor=0D111A">
    <img alt="60/90/120+ FPS" src="https://img.shields.io/badge/Output-60_%2F_90_%2F_120%2B_FPS-10B981?style=flat-square&labelColor=0D111A">
    <img alt="RIFE v4.6 + MEMC" src="https://img.shields.io/badge/Interpolation-RIFE_v4.6_%2B_MEMC-38BDF8?style=flat-square&labelColor=0D111A">
    <img alt="Direct3D 11" src="https://img.shields.io/badge/GPU-Direct3D_11-60CDFF?style=flat-square&labelColor=0D111A">
    <img alt="60+ Formats" src="https://img.shields.io/badge/Formats-60%2B_Video_%26_Audio-34D399?style=flat-square&labelColor=0D111A">
    <img alt="EN / FR" src="https://img.shields.io/badge/Languages-English_%7C_Français-00C2FF?style=flat-square&labelColor=0D111A">
    <img alt="MIT License" src="https://img.shields.io/badge/License-MIT-94A3B8?style=flat-square&labelColor=0D111A">
  </p>
</div>

---

## Screenshots

<div align="center">
  <table>
    <tr>
      <td align="center" width="50%">
        <img src="assets/screenshots/01-home.png" alt="Z-Player Minimalist Compact Home" width="100%" /><br />
        <sub><strong>Ultra-Clean Compact Home (Right-Click Driven UI)</strong></sub>
      </td>
      <td align="center" width="50%">
        <img src="assets/screenshots/02-playback-rife.png" alt="Z-Player Real-Time 60/120 FPS RIFE Playback" width="100%" /><br />
        <sub><strong>Real-Time RIFE v4.6 Playback (Zero Black Bars)</strong></sub>
      </td>
    </tr>
    <tr>
      <td align="center" width="50%">
        <img src="assets/screenshots/03-settings.png" alt="Z-Player Settings and 60+ File Format Associations" width="100%" /><br />
        <sub><strong>60+ Video &amp; Audio Format Associations + Bilingual UI</strong></sub>
      </td>
      <td align="center" width="50%">
        <img src="assets/screenshots/04-about.png" alt="Z-Player About Modal with Official Links" width="100%" /><br />
        <sub><strong>Obsidian About Panel with Official Module Links</strong></sub>
      </td>
    </tr>
  </table>
</div>

---

## Highlights

- **Real-Time 60 / 90 / 120+ FPS GPU Frame Interpolation**: Watch any 24 / 25 / 30 FPS video in silky-smooth motion using **RIFE v4.6** neural AI interpolation (Direct3D 11 compute shaders) or adaptive **MEMC** optical flow. Automatically detects your GPU, monitors frame times/VRAM, switches smoothly when needed, and pauses interpolation during fast seeks or speed changes.
- **Ultra-Light Portable Single EXE (~10.7 MB)**: Zero installer, zero bloat, zero external runtimes required for core MP4/Media Foundation playback. Ready to run from any folder or USB drive, including custom `desktop.ini` folder icon support.
- **Smart MPC-BE-Style Resizing & Normal View Default**: Videos opened from Windows Explorer always start in normal view, automatically fitted to the monitor work area without ever overflowing (including tall 9:16 vertical videos), with smooth aspect-ratio-preserving resizing and zero distortion.
- **10-Band Real-Time Graphic Equalizer**: Built-in ISO 10-band peaking biquad equalizer (31 Hz to 16 kHz, +-12 dB) with 5 presets (`Flat`, `Bass`, `Vocal`, `Rock`, `Electro`) accessible right before the `CC/ST` button, saved in `Z-Player.ini`.
- **System Tray Minimize (Notification Area)**: On first close (`X`), Z-Player lets you choose between minimizing to the Windows notification area (ideal for background music & live radio) or exiting, remembers your choice, and lets you change it anytime in Settings.
- **Secure On-Demand x64 FFmpeg & yt-dlp + Verified Updates**: Keep the executable tiny. Download official **FFmpeg 8.1 LGPL x64** and **yt-dlp x64** straight into `%LOCALAPPDATA%\Z-Player\` from Settings. `yt-dlp` updates use native HTTPS WinHTTP (no `curl.exe`), cryptographic SHA-256 verification against official `SHA2-256SUMS`, PE64 validation, atomic replacement, visual red/green update indicators, and a clean restart prompt.
- **Pitch-Preserving Speed & Frame-Accurate Seeking**: Speed up or slow down playback (`Ctrl + Up / Down`) without distorting audio pitch. Scrub or tap Left/Right arrows with tight audio/video sync.
- **60+ Video & Audio Formats + Custom File Icons**: Complete file association manager (video and audio columns with codec details) and Obsidian-styled file icons for MP4, MKV, AVI, MOV, WebM, MP3, FLAC, WAV, Opus, AAC, and more.
- **Multi-Track MKV Audio & Subtitles**: Instant track switcher with ISO language names and support for SRT, ASS/SSA, WebVTT, and synchronized **LRC** lyrics.
- **Live Internet Radio & Real-Time Audio Visualizer**: Save favorite stations and listen with a live audio-reactive spectrum visualizer and automatic cover/radio artwork.
- **Minimalist Obsidian Blade Interface**: Compact startup home, clean right-click context menu (Open, URL, Recent Media & History, Favorites & Radio, Settings, About), English (default) and French languages.

---

## Quick Start

1. Download **`Z-Player-v1.1-Portable-Windows-x64.zip`** from the [Releases](https://github.com/x-R0b0T-x/Z-Player/releases/latest) page.
2. Extract the **`Z-Player`** folder anywhere on your PC (includes `Z-Player.exe` and `desktop.ini` for the custom folder icon).
3. Launch **`Z-Player.exe`**. Drop any video, audio file, link, or subtitle onto the window, or **right-click** anywhere to access all menus and settings.
4. *(Optional)* Right-click -> **Settings** to download **FFmpeg x64** (for MKV/extra codecs) or **yt-dlp x64** (for YouTube/web streaming & downloads).

---

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Space` | Play / Pause |
| `F` / `F11` / `Double-click` | Toggle fullscreen |
| `1` | Toggle compact mode |
| `Left` / `Right` | Seek -5 s / +5 s (`Shift`: +-1 s, `Alt`: +-20 s) |
| `Ctrl + Left` / `Ctrl + Right` | Previous / Next chapter |
| `Ctrl + Up` / `Ctrl + Down` | Speed +-5% (pitch preserved) |
| `Ctrl + R` | Reset playback speed to `1.0x` |
| `Up` / `Down` / `Mouse Wheel` | Volume +-5% (`M`: Mute) |
| `C` | Toggle subtitles ON / OFF |
| `F1` / `F2` | Subtitle delay -100 ms / +100 ms |
| `A` | Cycle audio tracks |
| `Ctrl + U` | Open / Download YouTube or web URL |
| `Ctrl + P` | Open Settings |
| `B` / `Ctrl + B` | Open Favorites & Live Radio |
| `I` / `E` | Toggle / Cycle interpolation engine (`Auto`, `RIFE`, `MEMC`, `Off`) |
| `Tab` / `Ctrl + J` | Toggle real-time FPS & GPU telemetry HUD |
| `S` | Save PNG snapshot to Desktop |
| `,` / `.` | Step frame backward / forward |

---

## Changelog

<h3 align="center">Changes since v1.0 (v1.1 - 2027-01-01)</h3>

**Added**
- **10-Band Real-Time Equalizer**: Added an `EQ` button right before `ST`/`CC` with 10 ISO bands (`31 Hz` to `16 kHz`, +-12 dB), 5 presets (`Flat`, `Bass`, `Vocal`, `Rock`, `Electro`), click-free biquad DSP, and `Z-Player.ini` persistence.
- **System Tray (Notification Area)**: Prompt on first click on the close button (`X`) to minimize Z-Player to the notification area or exit, with saved preference (editable in Settings) and right-click tray menu (`Open`, `Play / Pause`, `Exit`).
- **Hover Glow & Restart Prompt**: Added a subtle smooth `#38BDF8` luminous hover halo on interface buttons and a clean restart confirmation modal after module updates.

**Improved**
- **Simplified Transport Bar & Cleaner Logo**: Removed redundant `-5s`, `+5s`, and `1x` buttons while keeping Play/Pause and all keyboard shortcuts intact; removed the background circle behind the Z-Player logo in audio view.
- **Draggable Modals & Visual Update Status**: Settings and About dialogs can now be dragged freely by their headers; About includes a dedicated Changelog tab; module cards display red alerts when an update is available and confirm when already up to date.

**Fixed**
- **Smart Video Resizing, Normal View Default & Responsive Audio**: Videos opened from Windows Explorer always start in normal view and fit strictly inside the monitor work area (fixing tall vertical 9:16 videos), with MPC-BE-style aspect-preserving resizing and a `600x480` overlap-free audio layout.
- **Secure `yt-dlp` Updater (Sophos Intercept X Compatible)**: Replaced `curl.exe` in `yt-dlp` updates with native HTTPS WinHTTP, official `SHA2-256SUMS` CNG verification, PE64 checks, and atomic `ReplaceFileW`.

### v1.0 (2026-12-31)
- Initial portable Windows x64 release with Direct3D 11 real-time RIFE v4.6 and MEMC interpolation, 60+ formats, MKV multi-track audio/subtitles, YouTube/web playback, Internet radio, audio visualizer, and EN/FR UI.

---

## Third-Party Licenses & Credits

- **RIFE v4.6** ([Practical-RIFE](https://github.com/hzwer/Practical-RIFE) by `hzwer`): MIT License
- **RIFE weights** ([rife-ncnn-vulkan](https://github.com/nihui/rife-ncnn-vulkan) by `nihui`): MIT License
- **FFmpeg x64** ([ffmpeg.org](https://ffmpeg.org/)): LGPL-2.1 (optional external module downloaded on demand)
- **yt-dlp x64** ([yt-dlp](https://github.com/yt-dlp/yt-dlp)): Public Domain / Unlicense (optional external module downloaded on demand)
- **LZMA SDK** (Igor Pavlov): Public Domain

See [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) for full details and [LICENSE](LICENSE) for Z-Player's MIT license.

---

<p align="center">
  <sub><strong>Keywords:</strong> 60fps video player · 120fps media player · real-time frame interpolation · RIFE video player · MEMC optical flow · smooth 24fps to 60fps · Direct3D 11 GPU player · lightweight portable Windows 11/10 video player · YouTube player yt-dlp · FFmpeg x64 auto-update · MKV multi-track player · zero black bars video player</sub>
</p>
