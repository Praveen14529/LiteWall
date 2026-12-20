# Security policy

## Reporting a vulnerability
Please use GitHub's **Report a vulnerability** button (Security tab → *Advisories*) instead of a public issue.
I will reply as soon as I can.

## What LiteWall does (and does not do)

| Area | Behaviour |
|---|---|
| Network | **No network code.** It never connects to the internet. |
| Privilege | Runs as the normal user. No admin rights, no services, no drivers. |
| Files written | `%LOCALAPPDATA%\LiteWall\LiteWall.exe` (own copy), `%APPDATA%\LiteWall\video.txt` (path of the chosen video), optional `debug.log` if you create `debug.flag`. |
| Registry | `HKCU\Software\LiteWall` (settings), `HKCU\...\Run\LiteWall` (only if "Start with Windows" is on), `HKCU\...\Uninstall\LiteWall` (Installed apps entry). |
| Desktop | Sends the undocumented-but-widely-used `0x052C` message to `Progman` and parents a window behind the desktop icons. |
| Inputs | A video path (file picker, drag & drop, command line, or a second launch via `WM_COPYDATA`). The file is only handed to the Windows media engine. |
| DLLs | Statically linked C++ runtime; `SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)` for dynamic loads. |

## Trust & verification
- Source is a single file: `src/litewall.cpp`.
- Releases are built by GitHub Actions from the tagged commit; checksums are published next to the binaries.
- The binary is **not code-signed**; Microsoft Store builds are signed by the Store.
