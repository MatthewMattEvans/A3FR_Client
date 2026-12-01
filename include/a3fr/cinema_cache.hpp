#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace a3fr::cinema {

struct DownloadResult {
    bool        ok        = false;
    bool        fromCache = false;
    std::string localPath;
    std::string errorCode;
};

struct CacheStats {
    std::size_t   fileCount  = 0;
    std::uint64_t totalBytes = 0;
};

struct PrepareResult {
    bool        ok = false;
    std::string payload; // "<ogvUrl>|<oggUrl>"
    std::string errorCode;
};

using ProgressCallback = std::function<void(int percent, std::uint64_t downloaded, std::uint64_t total)>;
using StatusCallback   = std::function<void(std::string_view status)>;

// Requests server-side YouTube/.ogv preparation on fishersreborn.fr and polls until ready.
PrepareResult PrepareVideo(std::string_view rawUrl, const StatusCallback& onStatus);

// Fetches JSON list of pre-converted cinema videos from fishersreborn.fr.
PrepareResult FetchLibraryJson();

// Downloads an allowed HTTPS .ogv / .ogg cinema file from fishersreborn.fr into the
// local LRU cache, emitting throttled progress percentages.
DownloadResult DownloadMediaFile(std::string_view url, const ProgressCallback& onProgress);

// Signals any active cinema download to abort cleanly.
void CancelActiveDownload();

CacheStats GetCacheStats();
std::size_t ClearCache();

} // namespace a3fr::cinema
