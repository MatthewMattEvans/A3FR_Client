# Security & PE Binary Audit — `A3FR_Client_x64.dll`

Technical reference for BattlEye review and release verification of `A3FR_Client_x64.dll` (`v1.0.0`).

## Build Overview
- **Binary**: `A3FR_Client_x64.dll` (`1.0.0.0`)
- **Target**: Windows x64 (`MSVC 2022 v143`, C++17, `/MT`, `/W4`)
- **Build pipeline**: Reproducible GitHub Actions build (`.github/workflows/build.yml`)
- **Checksum**: Published alongside each release as `A3FR_Client_x64.dll.sha256`

## Exported Symbols
Only the four standard Arma 3 extension entry points are exported:
- `RVExtension`
- `RVExtensionArgs`
- `RVExtensionRegisterCallback`
- `RVExtensionVersion`

## Linked System Libraries
The binary links exclusively against six standard Microsoft Windows libraries (static CRT, no third-party DLLs):
- `WINHTTP.dll` — HTTPS client
- `MFPlat.DLL` — Media Foundation audio-only stream playback
- `SHELL32.dll` — Known folder resolution (`%LOCALAPPDATA%`, `Documents`)
- `ole32.dll` / `OLEAUT32.dll` — COM / Windows Imaging Component (WIC) JPEG encoding
- `KERNEL32.dll` — Win32 base

## PE Hardening Flags (`0x4160`)
- `/HIGHENTROPYVA`
- `/DYNAMICBASE`
- `/NXCOMPAT`
- `/GUARD:CF`

No packers, no obfuscation, complete `VS_VERSION_INFO` resource metadata.

## Sandbox & Security Boundaries
- **No process spawning or hooks**: Does not call `CreateProcess`, `ShellExecute`, `OpenProcess`, `ReadProcessMemory`, `WriteProcessMemory`, `VirtualAllocEx`, `CreateRemoteThread`, `SetWindowsHook`, `GetAsyncKeyState`, `BitBlt`, or any DirectX/GPU hook APIs.
- **Network allowlist**: Image cache, photo upload, cinema, and admin Rewatch clip endpoints (`/api/client-dll/rewatch/*`) are restricted to `fishersreborn.fr`, `www.fishersreborn.fr`, and `cdn.fishersreborn.fr` over TLS with redirects disabled (`WINHTTP_OPTION_REDIRECT_POLICY_NEVER`). Audio streams require `https://` and reject `file://`, `localhost`, and private/link-local IP ranges.
- **Filesystem sandbox**: Disk access is confined to `%LOCALAPPDATA%\A3FR_Client\cache\<images|cinema>\` (with path-traversal rejection) and Arma 3 `Screenshots\fphone_*.png` (removed immediately after upload). Rewatch clip data is kept strictly in internal extension RAM and cleared on `rewatch_unload` / `shutdown`.
