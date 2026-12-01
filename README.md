# A3FR_Client_x64.dll

Native Windows x64 client extension for **Arma 3 Fishers Reborn** (`https://fishersreborn.fr`).

Designed from day one for **transparency, minimal attack surface, and BattlEye compliance**:
- Pure C++17 using only built-in Windows APIs (`WinHTTP`, `WIC`, `Media Foundation`).
- **Zero** external executables/subprocesses (`CreateProcess`, `ShellExecute` are never called).
- **Zero** DirectX/GPU hooks, memory inspection, keyboard/mouse hooks, or anti-cheat interference.
- Hardcoded HTTPS origin allowlist (`fishersreborn.fr`, `www.fishersreborn.fr`, `cdn.fishersreborn.fr`) with HTTP redirects disabled (`WINHTTP_OPTION_REDIRECT_POLICY_NEVER`).
- Strict filesystem sandbox restricted to `%LOCALAPPDATA%\A3FR_Client\cache\` and Arma 3 `Screenshots\fphone_*.png`.
- Compiled with `/MT` (static CRT), `/W4`, `/guard:cf`, `/DYNAMICBASE`, `/NXCOMPAT`, `/HIGHENTROPYVA`, no packers or obfuscation.

## Features
1. **HTTPS Image Cache (`fetch_image`)**: Downloads and locally caches phone avatars, wallpapers, gallery photos, and cinema thumbnails from `fishersreborn.fr` (magic-byte validated JPEG/PNG/WebP/GIF, 5 MB/file, 200 MB LRU cache).
2. **In-Game Phone Camera Upload (`upload_photo`)**: Reads Arma 3's native `screenshot` output (`fphone_*.png`), crops to the viewfinder, resizes (max 1600px) and compresses to JPEG 85% via Windows Imaging Component (WIC), uploads over HTTPS using a single-use 60-second server token, and deletes the temporary PNG immediately.
3. **In-Game Radio (`radio_play` / `radio_stop` / `radio_volume` / `radio_mute`)**: Audio-only HTTPS streaming via Windows Media Foundation (`IMFMediaEngine`, real-time mode) with private/local IP and `file://` blocking.
4. **3D Cinema Media Cache (`cinema_prepare` / `cinema_download` / `cinema_list` / `cinema_cancel`)**: Downloads pre-converted `.ogv` / `.ogg` media from `fishersreborn.fr` with `OggS` magic-byte verification into a local LRU cache (750 MB quota).

## Building from Source (Windows x64)
Requirements: Visual Studio 2022 (MSVC v143, Windows 10/11 SDK) and CMake 3.20+.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
.\build\Release\a3fr_smoke_test.exe
```

Output binary: `build\Release\A3FR_Client_x64.dll`.

## Code Signing Policy
Free code signing provided by [SignPath.io](https://signpath.io), certificate by [SignPath Foundation](https://signpath.org).

### Team Roles
- **Committers and reviewers**: Project maintainers with write access to this GitHub repository.
- **Approvers**: Repository owners (`MatthewMattEvans` / Arma 3 Fishers Reborn Lead Maintainers).

All official releases are built deterministically from this public repository via GitHub Actions (`.github/workflows/build.yml`).

## Privacy Policy
`A3FR_Client_x64.dll` does **not** collect, store, or transmit any personal data, analytics, or telemetry.
- All network requests are strictly initiated by explicit in-game actions (downloading cached UI/cinema assets from `fishersreborn.fr`, uploading an in-game screenshot explicitly taken by the player using a single-use server token, or streaming a radio station selected by the player).
- Local cache files are stored solely in `%LOCALAPPDATA%\A3FR_Client\cache\` and can be cleared at any time.

## License & BattlEye Compliance
- Licensed under the [MIT License](LICENSE).
- See [BATTLEYE_SUBMISSION.md](BATTLEYE_SUBMISSION.md) for the complete PE audit and BattlEye whitelisting dossier.
