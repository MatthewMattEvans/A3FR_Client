#include "a3fr/sandbox.hpp"
#include "a3fr/version.hpp"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cwctype>

namespace a3fr::sandbox {

namespace {

std::wstring Utf8ToWide(std::string_view input) {
    if (input.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), out.data(), needed);
    return out;
}

bool IsSimpleToken(std::string_view s) {
    if (s.empty() || s.size() > 64) {
        return false;
    }
    return std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-';
    });
}

bool IsSafeFilename(std::string_view s) {
    if (s.empty() || s.size() > 128) {
        return false;
    }
    if (s.find("..") != std::string_view::npos) {
        return false;
    }
    return std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-' || c == '.';
    });
}

std::optional<std::filesystem::path> GetKnownFolder(REFKNOWNFOLDERID folderId) {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(folderId, 0, nullptr, &raw)) || !raw) {
        return std::nullopt;
    }
    std::filesystem::path result(raw);
    CoTaskMemFree(raw);
    return result;
}

// Ensures candidate resolves strictly inside baseDir without escaping via traversal or symlinks.
bool IsInsideDirectory(const std::filesystem::path& baseDir, const std::filesystem::path& candidate) {
    std::error_code ec;
    const auto canonBase = std::filesystem::weakly_canonical(baseDir, ec);
    if (ec) {
        return false;
    }
    const auto canonCand = std::filesystem::weakly_canonical(candidate, ec);
    if (ec) {
        return false;
    }

    auto bIt = canonBase.begin();
    auto cIt = canonCand.begin();
    for (; bIt != canonBase.end(); ++bIt, ++cIt) {
        if (cIt == canonCand.end() || *bIt != *cIt) {
            return false;
        }
    }
    return true;
}

} // namespace

std::optional<ValidatedUrl> ValidateHttpsUrl(std::string_view input) {
    if (input.empty() || input.size() > 1024) {
        return std::nullopt;
    }

    // Reject control characters and whitespace.
    for (unsigned char c : input) {
        if (c <= 0x20 || c == 0x7F) {
            return std::nullopt;
        }
    }

    std::wstring targetHost(kAllowedHost);
    std::string_view pathPart;
    constexpr std::string_view kHttpsPrefix = "https://";

    if (input.rfind(kHttpsPrefix, 0) == 0) {
        const std::string_view rest = input.substr(kHttpsPrefix.size());
        const std::size_t slashPos = rest.find('/');
        if (slashPos == std::string_view::npos) {
            return std::nullopt;
        }

        const std::string_view hostPart = rest.substr(0, slashPos);
        const std::wstring wHost = Utf8ToWide(hostPart);
        if (wHost.empty()) {
            return std::nullopt;
        }

        // Case-insensitive exact match against hardcoded official hosts only (no port/userinfo).
        std::wstring lowerHost = wHost;
        std::transform(lowerHost.begin(), lowerHost.end(), lowerHost.begin(),
                       [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
        const bool allowedHost =
            lowerHost == kAllowedHost ||
            lowerHost == L"www.fishersreborn.fr" ||
            lowerHost == L"cdn.fishersreborn.fr";
        if (!allowedHost) {
            return std::nullopt;
        }

        targetHost = std::move(lowerHost);
        pathPart = rest.substr(slashPos);
    } else if (!input.empty() && input.front() == '/') {
        pathPart = input;
    } else {
        return std::nullopt;
    }

    // Restrict to expected web prefixes and forbid path traversal.
    if (pathPart.find("..") != std::string_view::npos || pathPart.find('\\') != std::string_view::npos) {
        return std::nullopt;
    }
    const bool allowedPrefix =
        pathPart.rfind("/uploads/", 0) == 0 ||
        pathPart.rfind("/brand/", 0) == 0 ||
        pathPart.rfind("/api/client-dll/", 0) == 0;
    if (!allowedPrefix) {
        return std::nullopt;
    }

    const std::wstring wPath = Utf8ToWide(pathPart);
    if (wPath.empty()) {
        return std::nullopt;
    }

    return ValidatedUrl{std::move(targetHost), wPath};
}

std::optional<std::filesystem::path> GetCacheDir(std::string_view subdir) {
    if (!IsSimpleToken(subdir)) {
        return std::nullopt;
    }
    const auto localAppData = GetKnownFolder(FOLDERID_LocalAppData);
    if (!localAppData) {
        return std::nullopt;
    }

    const auto root = *localAppData / L"A3FR_Client" / L"cache";
    const auto target = root / Utf8ToWide(subdir);

    std::error_code ec;
    std::filesystem::create_directories(target, ec);
    if (ec) {
        return std::nullopt;
    }
    return target;
}

std::optional<std::filesystem::path> ResolveCacheFile(std::string_view subdir, std::string_view filename) {
    if (!IsSafeFilename(filename)) {
        return std::nullopt;
    }
    const auto dir = GetCacheDir(subdir);
    if (!dir) {
        return std::nullopt;
    }
    const auto candidate = *dir / Utf8ToWide(filename);
    if (!IsInsideDirectory(*dir, candidate)) {
        return std::nullopt;
    }
    return candidate;
}

bool IsValidPhoneScreenshotName(std::string_view filename) {
    constexpr std::string_view kPrefix = "fphone_";
    constexpr std::string_view kSuffix = ".png";
    if (filename.size() <= kPrefix.size() + kSuffix.size() || filename.size() > 64) {
        return false;
    }
    if (filename.rfind(kPrefix, 0) != 0) {
        return false;
    }
    if (filename.substr(filename.size() - kSuffix.size()) != kSuffix) {
        return false;
    }
    const std::string_view mid = filename.substr(
        kPrefix.size(), filename.size() - kPrefix.size() - kSuffix.size());
    return IsSimpleToken(mid);
}

std::optional<std::filesystem::path> ResolvePhoneScreenshot(std::string_view filename) {
    if (!IsValidPhoneScreenshotName(filename)) {
        return std::nullopt;
    }
    const auto docs = GetKnownFolder(FOLDERID_Documents);
    if (!docs) {
        return std::nullopt;
    }

    const std::wstring wFile = Utf8ToWide(filename);
    std::error_code ec;

    // 1. Default Arma 3 profile: Documents\Arma 3\Screenshots\fphone_*.png
    const auto defaultDir = *docs / L"Arma 3" / L"Screenshots";
    const auto defaultCandidate = defaultDir / wFile;
    if (IsInsideDirectory(defaultDir, defaultCandidate)) {
        ec.clear();
        if (std::filesystem::is_regular_file(defaultCandidate, ec) && !ec) {
            return defaultCandidate;
        }
    }

    // 2. Custom Arma 3 profiles: Documents\Arma 3 - Other Profiles\<profile>\Screenshots\fphone_*.png
    const auto profilesRoot = *docs / L"Arma 3 - Other Profiles";
    ec.clear();
    if (std::filesystem::is_directory(profilesRoot, ec) && !ec) {
        std::error_code iterEc;
        for (const auto& entry : std::filesystem::directory_iterator(profilesRoot, iterEc)) {
            if (iterEc) {
                break;
            }
            std::error_code entryEc;
            if (!entry.is_directory(entryEc) || entryEc) {
                continue;
            }
            const auto profScreenshots = entry.path() / L"Screenshots";
            const auto candidate = profScreenshots / wFile;
            if (IsInsideDirectory(profScreenshots, candidate)) {
                std::error_code fileEc;
                if (std::filesystem::is_regular_file(candidate, fileEc) && !fileEc) {
                    return candidate;
                }
            }
        }
    }

    return std::nullopt;
}

} // namespace a3fr::sandbox
