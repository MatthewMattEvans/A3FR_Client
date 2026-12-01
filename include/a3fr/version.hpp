#pragma once

#include <cstddef>

namespace a3fr {

inline constexpr const char* kExtensionName    = "A3FR_Client";
inline constexpr const char* kExtensionVersion = "1.0.0";
inline constexpr int         kProtocolVersion  = 1;

// Arma 3 ExtensionCallback buffer is ~10 KB; 8 KB leaves safe headroom.
inline constexpr std::size_t kMaxChunkBytes    = 8192;

// Allowed remote host (hardcoded for BattlEye compliance).
inline constexpr const wchar_t* kAllowedHost   = L"fishersreborn.fr";

} // namespace a3fr
