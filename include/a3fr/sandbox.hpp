#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace a3fr::sandbox {

struct ValidatedUrl {
    std::wstring host;
    std::wstring path;
};

// Accepts only HTTPS URLs targeting the hardcoded allowed domain (fishersreborn.fr)
// or relative paths starting with "/uploads/" or "/api/client-dll/".
std::optional<ValidatedUrl> ValidateHttpsUrl(std::string_view input);

// Returns %LOCALAPPDATA%\A3FR_Client\cache\<subdir>, creating it if needed.
// Subdir must be a simple alphanumeric token (e.g. "images", "cinema").
std::optional<std::filesystem::path> GetCacheDir(std::string_view subdir);

// Resolves a filename inside a sandboxed cache directory, rejecting traversal or symlinks.
std::optional<std::filesystem::path> ResolveCacheFile(std::string_view subdir, std::string_view filename);

// Resolves an Arma 3 Fishers Phone screenshot ("fphone_<alnum>.png") inside the Arma screenshots dir.
std::optional<std::filesystem::path> ResolvePhoneScreenshot(std::string_view filename);

// Returns true if the filename matches "fphone_<safe_chars>.png".
bool IsValidPhoneScreenshotName(std::string_view filename);

} // namespace a3fr::sandbox
