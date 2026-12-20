# Changelog

## 1.1.1
- **Fix: playback stopping with "Can't play" after some time.** LiteWall now recovers automatically: if the media engine reports an error (GPU reset, sleep/resume, display change, driver hiccup, file temporarily unavailable) it restarts playback after 1.5 s, then 5 s, 15 s, and every 60 s after that. The status shows "Recovering...".
- Rebuilds playback after waking from sleep/hibernate.
- The error code is shown in the window ("Can't play (4)") and every error is written to `%APPDATA%\LiteWall\debug.log` with its code and HRESULT, to make bugs diagnosable.
- Late events from a previous playback session can no longer flag a healthy video as failed.
- Only a file the engine can never open (unsupported format on first load) stops retrying; choose another video or fix the file and press "Change video".

## 1.1.0
- **Video scaling:** Fill (crop, default), Stretch and Fit — fixes videos with a different resolution/aspect ratio not covering the screen. Setting is remembered.
- **Preview thumbnail** of the selected video in the window (loaded off the UI thread).
- **Microsoft Store / MSIX ready:** detects package mode, skips self-install, uses a Windows startup task and links to *Startup settings*.
- Proper uninstall: *Settings > Apps > LiteWall* or `--uninstall` (removes shortcut, startup entry, settings and files).
- Upgrading is automatic: running a newer `LiteWall.exe` replaces the running copy.
- Drag & drop now accepts video files only; stale engine events from a previous video are ignored.
- Hardening: only System32 DLLs are loaded dynamically; coalesced timer for fewer wake-ups.

## 1.0.0
- Video wallpapers via the Windows Media Foundation Media Engine (GPU decode, loop, muted).
- Minimal dark UI: select a video (or drag & drop), pause/resume, start-with-Windows switch.
- Remembers the selected video and plays it automatically on every launch.
- Self-installs to `%LOCALAPPDATA%\LiteWall`, adds a Start Menu shortcut and a per-user startup entry.
- Single instance; launching again brings the window forward.
- Auto-pause for fullscreen apps, locked screen and Battery Saver.
- Re-attaches to the desktop after Show Desktop / Explorer restart; waits quietly if the video file is missing.
- Windows 11 24H2 desktop layout supported (separate attach path).
