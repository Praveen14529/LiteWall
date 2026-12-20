<p align="center">
  <img src="assets/logo.png" width="110" alt="LiteWall logo">
</p>

<h1 align="center">LiteWall</h1>
<p align="center"><b>A tiny, GPU-accelerated live video wallpaper for Windows 10 / 11.</b><br>
~65 KB · no runtime · no network code · MIT licensed</p>

<p align="center">
  <a href="https://github.com/YOUR_GITHUB_USERNAME/LiteWall/actions/workflows/build.yml"><img src="https://github.com/YOUR_GITHUB_USERNAME/LiteWall/actions/workflows/build.yml/badge.svg" alt="build"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue" alt="MIT"></a>
  <img src="https://img.shields.io/badge/platform-Windows%2010%20%7C%2011-0078D4" alt="Windows">
</p>

<!-- TODO: take a screenshot of the app + a short GIF of the desktop, save as docs/screenshot.png, then uncomment:
<p align="center"><img src="docs/screenshot.png" width="420" alt="LiteWall window"></p>
-->

## Why LiteWall?

Most live-wallpaper tools ship a full UI framework, a web engine or their own video
pipeline. LiteWall does the opposite: it hands the actual work to the **Windows
Media Foundation Media Engine**, which decodes on the GPU and draws straight into a
window that sits behind your desktop icons. LiteWall itself just stays out of the way.

- **Small:** one ~65 KB `.exe`, only Windows' own DLLs, no installer framework.
- **Light:** hardware decoding, nothing polling in a loop (one coalesced 1 s timer), memory trimmed when idle.
- **Smart pausing:** pauses for fullscreen apps/games, locked screen and Battery Saver; resumes instantly.
- **Remembers your video** and plays it automatically after every launch / sign-in.
- **Scaling modes:** *Fill* (crop, no distortion), *Stretch*, *Fit* (black bars) — any video resolution works.
- **Preview thumbnail** of the selected video in the window.
- **Auditable:** ~1,400 lines of plain C++/Win32 in a single file. No telemetry, no network code.

## Install

Download from the [**Releases**](../../releases) page:

| File | What it is |
|---|---|
| `LiteWall.exe` | Portable installer/launcher. Run it once: it copies itself to `%LOCALAPPDATA%\LiteWall`, adds a Start Menu shortcut, an *Installed apps* entry and (optionally) starts with Windows. |
| `LiteWall-x64.msix` | Unsigned MSIX used for the Microsoft Store submission. Not meant to be double-clicked; install LiteWall from the Store or use the exe. |
| `*.sha256` | Checksums. Verify with `Get-FileHash .\LiteWall.exe -Algorithm SHA256`. |

> **SmartScreen / antivirus note:** the exe is not code-signed (certificates cost money), so Windows may show
> *"Windows protected your PC"* → **More info → Run anyway**. The source is here, the build runs in public CI,
> and you can compile it yourself (below).

## Use

1. Open **LiteWall** (Start Menu). Click **Select video** or drop a video file on the window.
2. Pick how it fills the screen: **Fill / Stretch / Fit**.
3. Close the window — the wallpaper keeps playing. Re-open it from the tray icon or the Start Menu.
4. Tray icon → right-click for Pause / Resume, Select video, Start with Windows, Exit.

MP4 (H.264) is the safest format. WebM / MKV depend on the codecs installed in Windows. Audio is always muted.

## Performance

<!-- TODO: measure on your machine (Task Manager > Details > LiteWall.exe) and fill this in, or delete the section. -->
| Video | CPU | RAM (working set) | GPU |
|---|---|---|---|
| _1080p H.264 30 fps_ | _TBD_ | _TBD_ | _TBD_ |

Memory use is dominated by Windows' own media pipeline inside the process, not by LiteWall's code.

## Build from source

```bash
sudo apt install g++-mingw-w64-x86-64-posix curl   # Linux / WSL / CI
./scripts/build.sh                                  # -> dist/LiteWall.exe
```

The only external file needed is `mfmediaengine.h` from the mingw-w64 project; `build.sh`
downloads it from a pinned commit and verifies its SHA-256. See
[`docs/HOW_IT_WORKS.md`](docs/HOW_IT_WORKS.md) for the internals.

## Privacy & security

- No network code at all. No telemetry. See [`docs/PRIVACY.md`](docs/PRIVACY.md) and [`SECURITY.md`](SECURITY.md).
- It writes only: its own copy in `%LOCALAPPDATA%\LiteWall`, the video path in `%APPDATA%\LiteWall`, settings under `HKCU\Software\LiteWall`, a Start Menu shortcut, an *Installed apps* entry and (if enabled) a per-user startup entry.
- Uninstall: *Settings → Apps → LiteWall*, or `LiteWall.exe --uninstall`.

## Limitations / roadmap

- Primary monitor only (multi-monitor is planned).
- Video files only (no shaders / web pages).
- Windows 11 24H2 uses a different desktop layout; a dedicated code path exists, so please report issues with your Windows build number.
- Roadmap: multi-monitor, per-monitor video, playlist, optional "pause when on battery".

## Status & feedback

Early release (v1.1). Built with AI assistance (Claude) and reviewed/tested by me. <!-- keep this line only if it is true -->
Bug reports are very welcome — please include your Windows version and, if possible, `debug.log`
(create an empty file `%APPDATA%\LiteWall\debug.flag`, restart LiteWall, reproduce, attach `debug.log`).

## License

MIT — see [`LICENSE`](LICENSE). Third-party notices: [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md).
