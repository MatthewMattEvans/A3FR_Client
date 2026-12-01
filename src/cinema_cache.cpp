#include "a3fr/cinema_cache.hpp"
#include "a3fr/http_client.hpp"
#include "a3fr/sandbox.hpp"
#include "a3fr/version.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

namespace a3fr::cinema {

namespace {

constexpr std::uint64_t kMaxMediaBytes = 250ULL * 1024ULL * 1024ULL; // 250 MB max per .ogv/.ogg (720p)
constexpr std::uint64_t kMaxCacheBytes = 750ULL * 1024ULL * 1024ULL; // 750 MB LRU disk quota
constexpr std::size_t   kMaxCacheFiles = 15;
constexpr const char*   kCacheSubdir   = "cinema";

std::mutex g_cinemaMutex;
std::atomic<bool> g_cancelFlag{false};

std::string HashKeyHex(const std::wstring& host, const std::wstring& path) {
    uint64_t h = 14695981039346656037ULL;
    auto feed = [&h](const std::wstring& s) {
        for (wchar_t ch : s) {
            h ^= static_cast<uint64_t>(ch & 0xFF);
            h *= 1099511628211ULL;
            h ^= static_cast<uint64_t>((ch >> 8) & 0xFF);
            h *= 1099511628211ULL;
        }
    };
    feed(host);
    feed(L"|");
    feed(path);

    char buf[17] = {};
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return std::string(buf);
}

// Verifies Ogg container magic bytes ("OggS").
bool HasOggMagic(const std::filesystem::path& filePath) {
    std::ifstream in(filePath, std::ios::binary);
    if (!in) {
        return false;
    }
    char hdr[4] = {};
    in.read(hdr, 4);
    return in.gcount() == 4 && hdr[0] == 'O' && hdr[1] == 'g' && hdr[2] == 'g' && hdr[3] == 'S';
}

const char* DetectAllowedExt(const std::wstring& path) {
    std::wstring lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    const auto qPos = lower.find(L'?');
    if (qPos != std::wstring::npos) {
        lower = lower.substr(0, qPos);
    }
    if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, L".ogv") == 0) {
        return ".ogv";
    }
    if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, L".ogg") == 0) {
        return ".ogg";
    }
    return nullptr;
}

void EnforceQuotaLocked(const std::filesystem::path& dir) {
    struct Entry {
        std::filesystem::path path;
        std::uint64_t size;
        std::filesystem::file_time_type mtime;
    };

    std::error_code ec;
    std::vector<Entry> entries;
    std::uint64_t totalBytes = 0;

    for (const auto& it : std::filesystem::directory_iterator(dir, ec)) {
        if (!it.is_regular_file(ec)) {
            continue;
        }
        const auto sz = it.file_size(ec);
        const auto mt = it.last_write_time(ec);
        if (ec) {
            ec.clear();
            continue;
        }
        totalBytes += sz;
        entries.push_back({it.path(), sz, mt});
    }

    if (totalBytes <= kMaxCacheBytes && entries.size() <= kMaxCacheFiles) {
        return;
    }

    std::sort(entries.begin(), entries.end(),
              [](const Entry& a, const Entry& b) { return a.mtime < b.mtime; });

    std::size_t remaining = entries.size();
    for (const auto& e : entries) {
        if (totalBytes <= kMaxCacheBytes && remaining <= kMaxCacheFiles) {
            break;
        }
        std::filesystem::remove(e.path, ec);
        if (!ec) {
            totalBytes = (totalBytes > e.size) ? (totalBytes - e.size) : 0;
            --remaining;
        }
    }
}

} // namespace

PrepareResult PrepareVideo(std::string_view rawUrl, const StatusCallback& onStatus) {
    PrepareResult out;
    g_cancelFlag.store(false, std::memory_order_release);

    if (rawUrl.empty() || rawUrl.size() > 512) {
        out.errorCode = "invalid_url";
        return out;
    }

    auto parseReady = [](const std::string& body, std::string& outPayload) -> bool {
        // Expected: "READY|<dur>|<ogvUrl>|<oggUrl>"
        if (body.rfind("READY|", 0) != 0) return false;
        const std::size_t p1 = body.find('|', 6);
        if (p1 == std::string::npos) return false;
        outPayload = body.substr(p1 + 1);
        return !outPayload.empty();
    };

    const auto resp = http::PostHttpsForm(
        kAllowedHost,
        L"/api/client-dll/cinema/prepare",
        {{"url", std::string(rawUrl)}},
        4096);

    const std::string body(resp.body.begin(), resp.body.end());
    if (!resp.ok) {
        if (body.rfind("ERR|", 0) == 0) {
            out.errorCode = body.substr(4);
        } else {
            out.errorCode = resp.errorCode.empty() ? "prepare_failed" : resp.errorCode;
        }
        return out;
    }

    if (parseReady(body, out.payload)) {
        out.ok = true;
        return out;
    }

    if (body.rfind("CONVERTING|", 0) != 0) {
        out.errorCode = (body.rfind("ERR|", 0) == 0) ? body.substr(4) : "bad_server_response";
        return out;
    }

    const std::string ytId = body.substr(11);
    if (ytId.size() != 11) {
        out.errorCode = "bad_video_id";
        return out;
    }
    const std::wstring statusPath = L"/api/client-dll/cinema/status/" + std::wstring(ytId.begin(), ytId.end());

    if (onStatus) {
        onStatus("converting");
    }

    // Poll every 3s for up to 10 minutes while server converts the YouTube video once (720p).
    for (int i = 0; i < 200; ++i) {
        if (g_cancelFlag.load(std::memory_order_acquire)) {
            out.errorCode = "cancelled";
            return out;
        }
        std::this_thread::sleep_for(std::chrono::seconds(3));

        const auto st = http::GetHttps(kAllowedHost, statusPath, 4096);
        const std::string stBody(st.body.begin(), st.body.end());
        if (st.ok && parseReady(stBody, out.payload)) {
            out.ok = true;
            return out;
        }
        if (stBody.rfind("ERR|", 0) == 0) {
            out.errorCode = stBody.substr(4);
            return out;
        }
    }

    out.errorCode = "conversion_timeout";
    return out;
}

PrepareResult FetchLibraryJson() {
    PrepareResult out;
    const auto res = http::GetHttps(kAllowedHost, L"/api/client-dll/cinema/list", 131072);
    if (!res.ok) {
        out.errorCode = res.errorCode.empty() ? "list_failed" : res.errorCode;
        return out;
    }
    out.ok = true;
    out.payload.assign(res.body.begin(), res.body.end());
    return out;
}

DownloadResult DownloadMediaFile(std::string_view url, const ProgressCallback& onProgress) {
    DownloadResult out;
    g_cancelFlag.store(false, std::memory_order_release);

    const auto validated = sandbox::ValidateHttpsUrl(url);
    if (!validated) {
        out.errorCode = "blocked_url";
        return out;
    }

    const char* ext = DetectAllowedExt(validated->path);
    if (!ext) {
        out.errorCode = "unsupported_format";
        return out;
    }

    const auto cacheDir = sandbox::GetCacheDir(kCacheSubdir);
    if (!cacheDir) {
        out.errorCode = "cache_dir_failed";
        return out;
    }

    const std::string key = HashKeyHex(validated->host, validated->path);
    const auto destPath = sandbox::ResolveCacheFile(kCacheSubdir, key + ext);
    if (!destPath) {
        out.errorCode = "cache_path_failed";
        return out;
    }

    // 1. Check local LRU cache first.
    {
        std::lock_guard<std::mutex> lock(g_cinemaMutex);
        std::error_code ec;
        if (std::filesystem::is_regular_file(*destPath, ec) && !ec) {
            if (HasOggMagic(*destPath)) {
                const auto sz = std::filesystem::file_size(*destPath, ec);
                std::filesystem::last_write_time(*destPath, std::filesystem::file_time_type::clock::now(), ec);
                if (onProgress) {
                    onProgress(100, sz, sz);
                }
                out.ok = true;
                out.fromCache = true;
                out.localPath = destPath->u8string();
                return out;
            }
            std::filesystem::remove(*destPath, ec);
        }
    }

    // 2. Stream HTTPS download to temporary file with throttled progress callbacks.
    auto tmpPath = *destPath;
    tmpPath += L".tmp";

    int lastPct = -1;
    auto lastEmit = std::chrono::steady_clock::now();

    const auto dl = http::DownloadHttpsToFile(
        validated->host,
        validated->path,
        tmpPath,
        kMaxMediaBytes,
        g_cancelFlag,
        [&](std::uint64_t downloaded, std::uint64_t total) {
            if (!onProgress) {
                return;
            }
            const int pct = (total > 0)
                ? static_cast<int>((std::min<std::uint64_t>(100, (downloaded * 100) / total)))
                : 0;
            const auto now = std::chrono::steady_clock::now();
            const bool timeDue = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastEmit).count() >= 400;
            if (pct >= lastPct + 5 || timeDue) {
                lastPct = pct;
                lastEmit = now;
                onProgress(pct, downloaded, total);
            }
        });

    if (!dl.ok) {
        out.errorCode = dl.errorCode.empty() ? "download_failed" : dl.errorCode;
        return out;
    }

    if (!HasOggMagic(tmpPath)) {
        std::error_code ec;
        std::filesystem::remove(tmpPath, ec);
        out.errorCode = "invalid_ogg_media";
        return out;
    }

    {
        std::lock_guard<std::mutex> lock(g_cinemaMutex);
        std::error_code ec;
        std::filesystem::rename(tmpPath, *destPath, ec);
        if (ec) {
            std::filesystem::remove(tmpPath, ec);
            out.errorCode = "cache_commit_failed";
            return out;
        }
        EnforceQuotaLocked(*cacheDir);
    }

    if (onProgress) {
        onProgress(100, dl.bytesDownloaded, dl.totalBytes > 0 ? dl.totalBytes : dl.bytesDownloaded);
    }

    out.ok = true;
    out.fromCache = false;
    out.localPath = destPath->u8string();
    return out;
}

void CancelActiveDownload() {
    g_cancelFlag.store(true, std::memory_order_release);
}

CacheStats GetCacheStats() {
    CacheStats stats;
    const auto cacheDir = sandbox::GetCacheDir(kCacheSubdir);
    if (!cacheDir) {
        return stats;
    }
    std::lock_guard<std::mutex> lock(g_cinemaMutex);
    std::error_code ec;
    for (const auto& it : std::filesystem::directory_iterator(*cacheDir, ec)) {
        if (!it.is_regular_file(ec)) {
            continue;
        }
        const auto sz = it.file_size(ec);
        if (!ec) {
            ++stats.fileCount;
            stats.totalBytes += sz;
        }
    }
    return stats;
}

std::size_t ClearCache() {
    const auto cacheDir = sandbox::GetCacheDir(kCacheSubdir);
    if (!cacheDir) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(g_cinemaMutex);
    std::error_code ec;
    std::size_t removed = 0;
    for (const auto& it : std::filesystem::directory_iterator(*cacheDir, ec)) {
        if (!it.is_regular_file(ec)) {
            continue;
        }
        if (std::filesystem::remove(it.path(), ec) && !ec) {
            ++removed;
        }
    }
    return removed;
}

} // namespace a3fr::cinema
