#include "a3fr/media_cache.hpp"
#include "a3fr/base64.hpp"
#include "a3fr/http_client.hpp"
#include "a3fr/sandbox.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <vector>

namespace a3fr::media {

namespace {

constexpr std::size_t   kMaxImageBytes  = 5u * 1024u * 1024u;   // 5 MB per image
constexpr std::uint64_t kMaxCacheBytes  = 200u * 1024u * 1024u; // 200 MB LRU disk quota
constexpr std::size_t   kMaxCacheFiles  = 500;
constexpr const char*   kCacheSubdir    = "images";

std::mutex g_cacheMutex;

struct ImageFormat {
    const char* mime;
    const char* ext;
};

// Detects image format from file magic bytes rather than trusting URLs or headers.
ImageFormat DetectImageFormat(const std::vector<uint8_t>& bytes) {
    if (bytes.size() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) {
        return {"image/jpeg", ".jpg"};
    }
    if (bytes.size() >= 8 &&
        bytes[0] == 0x89 && bytes[1] == 0x50 && bytes[2] == 0x4E && bytes[3] == 0x47 &&
        bytes[4] == 0x0D && bytes[5] == 0x0A && bytes[6] == 0x1A && bytes[7] == 0x0A) {
        return {"image/png", ".png"};
    }
    if (bytes.size() >= 12 &&
        bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F' &&
        bytes[8] == 'W' && bytes[9] == 'E' && bytes[10] == 'B' && bytes[11] == 'P') {
        return {"image/webp", ".webp"};
    }
    if (bytes.size() >= 6 &&
        bytes[0] == 'G' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == '8' &&
        (bytes[4] == '7' || bytes[4] == '9') && bytes[5] == 'a') {
        return {"image/gif", ".gif"};
    }
    return {nullptr, nullptr};
}

// Stable 64-bit FNV-1a hash for deterministic cache filenames.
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

bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return false;
    }
    const auto sz = in.tellg();
    if (sz <= 0 || static_cast<std::size_t>(sz) > kMaxImageBytes) {
        return false;
    }
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<std::size_t>(sz));
    return static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), sz));
}

bool WriteFileAtomic(const std::filesystem::path& dest, const std::vector<uint8_t>& bytes) {
    auto tmp = dest;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, dest, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

// Evicts oldest cached files when file count or total disk usage exceeds quota.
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

std::string BuildDataUri(const char* mime, const std::vector<uint8_t>& bytes) {
    std::string uri;
    const std::string b64 = Base64Encode(bytes.data(), bytes.size());
    uri.reserve(24 + b64.size());
    uri.append("data:");
    uri.append(mime);
    uri.append(";base64,");
    uri.append(b64);
    return uri;
}

} // namespace

FetchResult FetchImageDataUri(std::string_view url) {
    FetchResult out;

    const auto validated = sandbox::ValidateHttpsUrl(url);
    if (!validated) {
        out.errorCode = "blocked_url";
        return out;
    }

    const std::string key = HashKeyHex(validated->host, validated->path);
    const auto cacheDir = sandbox::GetCacheDir(kCacheSubdir);

    // 1. Try local disk cache first.
    if (cacheDir) {
        static constexpr const char* kExts[] = {".jpg", ".png", ".webp", ".gif"};
        std::lock_guard<std::mutex> lock(g_cacheMutex);
        for (const char* ext : kExts) {
            const auto candidate = sandbox::ResolveCacheFile(kCacheSubdir, key + ext);
            if (!candidate) {
                continue;
            }
            std::error_code ec;
            if (!std::filesystem::is_regular_file(*candidate, ec)) {
                continue;
            }
            std::vector<uint8_t> bytes;
            if (ReadFileBytes(*candidate, bytes)) {
                const auto fmt = DetectImageFormat(bytes);
                if (fmt.mime) {
                    // Touch mtime to maintain LRU ordering.
                    std::filesystem::last_write_time(*candidate, std::filesystem::file_time_type::clock::now(), ec);
                    out.ok = true;
                    out.fromCache = true;
                    out.dataUri = BuildDataUri(fmt.mime, bytes);
                    return out;
                }
            }
            // Corrupted cache file: discard and re-fetch.
            std::filesystem::remove(*candidate, ec);
        }
    }

    // 2. Download over HTTPS via WinHTTP.
    const auto resp = http::GetHttps(validated->host, validated->path, kMaxImageBytes);
    if (!resp.ok) {
        out.errorCode = resp.errorCode.empty() ? "network_error" : resp.errorCode;
        return out;
    }

    const auto fmt = DetectImageFormat(resp.body);
    if (!fmt.mime) {
        out.errorCode = "invalid_image";
        return out;
    }

    // 3. Persist to local LRU cache (best effort).
    if (cacheDir) {
        const auto dest = sandbox::ResolveCacheFile(kCacheSubdir, key + fmt.ext);
        if (dest) {
            std::lock_guard<std::mutex> lock(g_cacheMutex);
            WriteFileAtomic(*dest, resp.body);
            EnforceQuotaLocked(*cacheDir);
        }
    }

    out.ok = true;
    out.fromCache = false;
    out.dataUri = BuildDataUri(fmt.mime, resp.body);
    return out;
}

void PutImageInCache(std::string_view url, const std::vector<uint8_t>& imageBytes) {
    if (imageBytes.empty() || imageBytes.size() > kMaxImageBytes) {
        return;
    }
    const auto validated = sandbox::ValidateHttpsUrl(url);
    if (!validated) {
        return;
    }
    const auto fmt = DetectImageFormat(imageBytes);
    if (!fmt.mime) {
        return;
    }
    const auto cacheDir = sandbox::GetCacheDir(kCacheSubdir);
    if (!cacheDir) {
        return;
    }
    const std::string key = HashKeyHex(validated->host, validated->path);
    const auto dest = sandbox::ResolveCacheFile(kCacheSubdir, key + fmt.ext);
    if (!dest) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    WriteFileAtomic(*dest, imageBytes);
    EnforceQuotaLocked(*cacheDir);
}

CacheStats GetCacheStats() {
    CacheStats stats;
    const auto cacheDir = sandbox::GetCacheDir(kCacheSubdir);
    if (!cacheDir) {
        return stats;
    }

    std::lock_guard<std::mutex> lock(g_cacheMutex);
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

    std::lock_guard<std::mutex> lock(g_cacheMutex);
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

} // namespace a3fr::media
