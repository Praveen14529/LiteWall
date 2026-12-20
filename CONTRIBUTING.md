# Contributing

Bug reports, ideas and pull requests are welcome.

- Build: `./scripts/build.sh` (see README). The code is plain C++17/Win32 without extra dependencies — please keep it that way.
- Keep the idle footprint tiny: no busy loops, no new background threads unless necessary.
- For bugs please include Windows version/build, GPU, the video format, and `debug.log` (create `%APPDATA%\LiteWall\debug.flag`).
- By contributing you agree your work is released under the MIT license.
