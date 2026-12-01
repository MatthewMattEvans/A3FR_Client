# BattlEye Whitelisting Technical Dossier — `A3FR_Client_x64.dll`

## Release Summary
- **Extension Name**: `A3FR_Client_x64.dll`
- **Version**: `1.0.0` (`1.0.0.0`)
- **Project**: Arma 3 Fishers Reborn (`https://fishersreborn.fr`)
- **Architecture**: Windows x64 PE DLL (MSVC 2022 v143, C++17, `/MT`, 0 warnings)
- **File Size**: `444,416` bytes (~434 KB)
- **SHA-256 (Unsigned Release Build)**:
  `A892BC1963C50CC3A10EF66A3DBC60BBB4D48344E40198048FD9AF6F9504E0E5`
  *(Update this hash after SignPath Authenticode signing if submitting the signed binary.)*

## Binary Audit (`dumpbin`)

### Exported Symbols (4 official Arma 3 RVExtension entry points only)
- `RVExtension`
- `RVExtensionArgs`
- `RVExtensionRegisterCallback`
- `RVExtensionVersion`

### Imported DLLs (6 standard Microsoft Windows system libraries only)
- `WINHTTP.dll` (HTTPS client)
- `MFPlat.DLL` (Windows Media Foundation audio-only playback)
- `SHELL32.dll` (`SHGetKnownFolderPath` for `%LOCALAPPDATA%` and `Documents`)
- `ole32.dll` / `OLEAUT32.dll` (COM / WIC JPEG codec & Media Foundation)
- `KERNEL32.dll` (standard Win32 base)

### PE Hardening Flags (`0x4160`)
- `/HIGHENTROPYVA` (High Entropy Virtual Addresses)
- `/DYNAMICBASE` (ASLR)
- `/NXCOMPAT` (DEP)
- `/GUARD:CF` (Control Flow Guard)
- No packers, no obfuscation, complete `VS_VERSION_INFO` metadata.

### Security & Sandbox Guarantees
- **Zero sensitive APIs**: No `CreateProcess`, `ShellExecute`, `OpenProcess`, `ReadProcessMemory`, `WriteProcessMemory`, `VirtualAllocEx`, `CreateRemoteThread`, `SetWindowsHook`, `GetAsyncKeyState`, `BitBlt`, or DirectX hooks.
- **Network allowlist**: All image, photo upload, and cinema HTTPS requests are strictly restricted to `fishersreborn.fr`, `www.fishersreborn.fr`, and `cdn.fishersreborn.fr` with `WINHTTP_OPTION_REDIRECT_POLICY_NEVER`. Radio streams require `https://` and block `file://`, `localhost`, and private/link-local IP ranges.
- **Disk sandbox**: All reads/writes are strictly confined to `%LOCALAPPDATA%\A3FR_Client\cache\<images|cinema>\` (with path-traversal rejection) and Arma 3 `Screenshots\fphone_*.png` (deleted immediately after upload).

---

## Ready-to-Send Email Template for BattlEye (`contact@battleye.com`)

**Subject**: `Arma 3 Extension Whitelisting Request — A3FR_Client_x64.dll (v1.0.0)`

```text
Hello BattlEye Team,

We would like to request whitelisting for our open-source Arma 3 x64 client extension: A3FR_Client_x64.dll (v1.0.0), developed for the Arma 3 Fishers Reborn roleplay community (https://fishersreborn.fr).

Purpose:
- HTTPS image caching from fishersreborn.fr for our in-game phone UI
- In-game phone photo compression (Windows WIC) and token-authenticated HTTPS upload to fishersreborn.fr
- Audio-only HTTPS radio streaming via Windows Media Foundation
- Pre-converted .ogv/.ogg cinema media caching from fishersreborn.fr

Security & Build Details:
- Pure C++17 Windows x64 DLL (MSVC 2022, /MT, /GUARD:CF, /NXCOMPAT, /DYNAMICBASE, /HIGHENTROPYVA)
- Only 6 standard Microsoft system DLLs imported (WINHTTP, MFPlat, SHELL32, ole32, OLEAUT32, KERNEL32)
- Only the 4 standard Arma 3 RVExtension entry points exported
- Zero process spawning, zero hooks, zero memory access, zero obfuscation
- Full open-source repository (MIT License): <INSERT YOUR PUBLIC GITHUB REPO URL>
- SHA-256: <INSERT FINAL SIGNED OR UNSIGNED SHA-256>

Thank you for your time and review.

Best regards,
Arma 3 Fishers Reborn Team
https://fishersreborn.fr
```
