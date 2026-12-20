# How LiteWall works

## 1. Putting a window behind the desktop icons
The desktop is drawn by Explorer's `Progman` window. Sending it the (undocumented, widely used) message
`0x052C` makes Explorer create a `WorkerW` window that sits *between the wallpaper and the icons*.

- **Classic layout (Windows 10, Windows 11 ≤ 23H2):** a top-level `WorkerW` holds `SHELLDLL_DefView` (the icons);
  the *next* top-level `WorkerW` is the one behind them. LiteWall creates a child window of it.
- **Windows 11 24H2+:** `SHELLDLL_DefView` stays inside `Progman`. LiteWall creates a child of `Progman` and
  places it directly *below* `SHELLDLL_DefView` in the Z-order.

A 1-second watcher re-checks that the window still has the right parent and is visible. A problem must persist
for two ticks before the video window is rebuilt, so short Explorer hiccups (desktop *Refresh*, *Show desktop*) do not interrupt playback.

## 2. Playing the video
`IMFMediaEngine` is created with `MF_MEDIA_ENGINE_PLAYBACK_HWND` ("rendering mode"): Media Foundation decodes on
the GPU and composes the frames into our window by itself. LiteWall never touches pixels. Loop is on, audio muted.
`IMFMediaEngineEx::UpdateVideoStream` sets the source/destination rectangles used for **Fill** (crop), **Stretch**
and **Fit** (letterbox).

## 3. Staying light
- Engine events arrive on MF worker threads and are only *posted* to the UI thread.
- Pause for: fullscreen/D3D-fullscreen/presentation (`SHQueryUserNotificationState`, ignoring the shell itself),
  locked screen, and Battery Saver. Pausing needs 3 consecutive ticks, resuming is immediate.
- `SetProcessWorkingSetSize(-1,-1)` after start-up and on pause hands unused pages back to Windows.
- The settings window exists only while it is open; closing it frees fonts, bitmaps and the thumbnail.
- The thumbnail comes from `IShellItemImageFactory` on a short-lived worker thread.

## Self-healing
Every engine instance gets its own callback object tagged with an *epoch*; events from an older engine are ignored.
On a media-engine error the app logs the code/HRESULT and schedules a restart (1.5 s → 5 s → 15 s → 60 s, repeating).
The back-off counter resets after 60 s of stable playback. A gap of more than 5 s between watcher ticks (sleep/resume)
triggers a proactive rebuild, because the GPU device is often reset by then.
Error codes: 1 aborted, 2 network, 3 decode, 4 source not supported, 5 encrypted (`MF_MEDIA_ENGINE_ERR_*`).

## 4. Install / uninstall (classic build)
First launch from anywhere copies the exe to `%LOCALAPPDATA%\LiteWall`, creates a Start Menu shortcut and an
*Installed apps* entry, enables the per-user startup entry (`--startup`), then starts the installed copy.
Running a newer exe later asks the running instance to quit and replaces the installed copy.

## 5. Store (MSIX) build
Detected with `GetCurrentPackageFullName`. The app then skips self-install and the `Run` key. Windows starts it at
sign-in through a **startup task** that launches `LiteWallStartup.exe` (an identical copy of the exe) — the file name tells the
app it was started silently, so it stays in the tray instead of opening its window.

## Known unknowns
- Behaviour on every Windows build / GPU driver combination is not verified — please file issues.
- Multi-monitor setups only use the primary monitor for now.
