#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace a3fr::http {

struct Response {
    bool                 ok          = false;
    int                  statusCode  = 0;
    std::string          contentType;
    std::vector<uint8_t> body;
    std::string          errorCode;
};

struct FileDownloadResult {
    bool          ok              = false;
    int           statusCode      = 0;
    std::uint64_t bytesDownloaded = 0;
    std::uint64_t totalBytes      = 0;
    std::string   errorCode;
};

using ProgressFn = std::function<void(std::uint64_t downloaded, std::uint64_t total)>;

// Performs a strict HTTPS GET (no redirects, TLS required, bounded response size).
Response GetHttps(const std::wstring& host, const std::wstring& path, std::size_t maxBytes);

// Streams a strict HTTPS GET directly to disk (no redirects, TLS required, bounded size).
FileDownloadResult DownloadHttpsToFile(
    const std::wstring& host,
    const std::wstring& path,
    const std::filesystem::path& destFile,
    std::uint64_t maxBytes,
    const std::atomic<bool>& cancelFlag,
    const ProgressFn& onProgress);

// Performs a strict HTTPS application/x-www-form-urlencoded POST (no redirects, TLS required).
Response PostHttpsForm(
    const std::wstring& host,
    const std::wstring& path,
    const std::vector<std::pair<std::string, std::string>>& fields,
    std::size_t maxRespBytes);

// Performs a strict HTTPS multipart/form-data POST (no redirects, TLS required).
Response PostHttpsMultipart(
    const std::wstring& host,
    const std::wstring& path,
    const std::vector<std::pair<std::string, std::string>>& fields,
    const std::string& fileFieldName,
    const std::string& fileName,
    const std::string& fileMime,
    const std::vector<uint8_t>& fileBytes,
    std::size_t maxRespBytes);

} // namespace a3fr::http
