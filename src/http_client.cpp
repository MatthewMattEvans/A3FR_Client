#include "a3fr/http_client.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <string>

namespace a3fr::http {

namespace {

struct WinHttpHandle {
    HINTERNET h = nullptr;
    ~WinHttpHandle() {
        if (h) {
            WinHttpCloseHandle(h);
        }
    }
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET handle) : h(handle) {}
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
};

std::string WideToUtf8(const std::wstring& input) {
    if (input.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::string UrlEncode(const std::string& input) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(input.size() * 2);
    for (unsigned char c : input) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

} // namespace

Response GetHttps(const std::wstring& host, const std::wstring& path, std::size_t maxBytes) {
    Response res;

    WinHttpHandle session(WinHttpOpen(
        L"A3FR_Client/0.2",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0));
    if (!session.h) {
        res.errorCode = "winhttp_open_failed";
        return res;
    }

    WinHttpSetTimeouts(session.h, 5000, 5000, 10000, 10000);

    WinHttpHandle connect(WinHttpConnect(session.h, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connect.h) {
        res.errorCode = "connect_failed";
        return res;
    }

    WinHttpHandle request(WinHttpOpenRequest(
        connect.h,
        L"GET",
        path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE));
    if (!request.h) {
        res.errorCode = "request_open_failed";
        return res;
    }

    // Disallow redirects so requests can never leave the hardcoded host allowlist.
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        res.errorCode = "network_error";
        return res;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(
            request.h,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &status,
            &statusSize,
            WINHTTP_NO_HEADER_INDEX)) {
        res.errorCode = "header_error";
        return res;
    }
    res.statusCode = static_cast<int>(status);

    wchar_t ctBuf[256] = {};
    DWORD ctSize = sizeof(ctBuf);
    if (WinHttpQueryHeaders(
            request.h,
            WINHTTP_QUERY_CONTENT_TYPE,
            WINHTTP_HEADER_NAME_BY_INDEX,
            ctBuf,
            &ctSize,
            WINHTTP_NO_HEADER_INDEX)) {
        res.contentType = WideToUtf8(std::wstring(ctBuf, ctSize / sizeof(wchar_t)));
    }

    if (res.statusCode != 200) {
        res.errorCode = "http_" + std::to_string(res.statusCode);
        return res;
    }

    // Reject early if Content-Length exceeds maxBytes.
    DWORD contentLength = 0;
    DWORD clSize = sizeof(contentLength);
    if (WinHttpQueryHeaders(
            request.h,
            WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &contentLength,
            &clSize,
            WINHTTP_NO_HEADER_INDEX)) {
        if (contentLength > maxBytes) {
            res.errorCode = "too_large";
            return res;
        }
        res.body.reserve(contentLength);
    }

    uint8_t chunk[16384];
    while (true) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available)) {
            res.errorCode = "read_error";
            res.body.clear();
            return res;
        }
        if (available == 0) {
            break;
        }

        const DWORD toRead = (std::min)(available, static_cast<DWORD>(sizeof(chunk)));
        DWORD readBytes = 0;
        if (!WinHttpReadData(request.h, chunk, toRead, &readBytes)) {
            res.errorCode = "read_error";
            res.body.clear();
            return res;
        }
        if (readBytes == 0) {
            break;
        }
        if (res.body.size() + readBytes > maxBytes) {
            res.errorCode = "too_large";
            res.body.clear();
            return res;
        }
        res.body.insert(res.body.end(), chunk, chunk + readBytes);
    }

    res.ok = true;
    return res;
}

Response PostHttpsForm(
    const std::wstring& host,
    const std::wstring& path,
    const std::vector<std::pair<std::string, std::string>>& fields,
    std::size_t maxRespBytes) {
    Response res;

    std::string bodyStr;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i > 0) bodyStr.push_back('&');
        bodyStr.append(UrlEncode(fields[i].first));
        bodyStr.push_back('=');
        bodyStr.append(UrlEncode(fields[i].second));
    }

    WinHttpHandle session(WinHttpOpen(
        L"A3FR_Client/0.5",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0));
    if (!session.h) {
        res.errorCode = "winhttp_open_failed";
        return res;
    }

    WinHttpSetTimeouts(session.h, 5000, 5000, 15000, 20000);

    WinHttpHandle connect(WinHttpConnect(session.h, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connect.h) {
        res.errorCode = "connect_failed";
        return res;
    }

    WinHttpHandle request(WinHttpOpenRequest(
        connect.h,
        L"POST",
        path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE));
    if (!request.h) {
        res.errorCode = "request_open_failed";
        return res;
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    const std::wstring headers =
        L"Content-Type: application/x-www-form-urlencoded\r\n"
        L"Accept: text/plain\r\n";

    if (!WinHttpSendRequest(
            request.h,
            headers.c_str(),
            static_cast<DWORD>(headers.size()),
            bodyStr.empty() ? WINHTTP_NO_REQUEST_DATA : bodyStr.data(),
            static_cast<DWORD>(bodyStr.size()),
            static_cast<DWORD>(bodyStr.size()),
            0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        res.errorCode = "network_error";
        return res;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(
            request.h,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &status,
            &statusSize,
            WINHTTP_NO_HEADER_INDEX)) {
        res.errorCode = "header_error";
        return res;
    }
    res.statusCode = static_cast<int>(status);

    uint8_t chunk[4096];
    while (true) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available) || available == 0) break;
        const DWORD toRead = (std::min)(available, static_cast<DWORD>(sizeof(chunk)));
        DWORD readBytes = 0;
        if (!WinHttpReadData(request.h, chunk, toRead, &readBytes) || readBytes == 0) break;
        if (res.body.size() + readBytes > maxRespBytes) {
            res.errorCode = "resp_too_large";
            res.body.clear();
            return res;
        }
        res.body.insert(res.body.end(), chunk, chunk + readBytes);
    }

    if (res.statusCode < 200 || res.statusCode >= 300) {
        res.errorCode = "http_" + std::to_string(res.statusCode);
        return res;
    }

    res.ok = true;
    return res;
}

Response PostHttpsMultipart(
    const std::wstring& host,
    const std::wstring& path,
    const std::vector<std::pair<std::string, std::string>>& fields,
    const std::string& fileFieldName,
    const std::string& fileName,
    const std::string& fileMime,
    const std::vector<uint8_t>& fileBytes,
    std::size_t maxRespBytes) {
    Response res;

    const std::string boundary = "----A3FRClientBoundary9f8e7d6c5b4a";
    std::vector<uint8_t> payload;
    payload.reserve(fileBytes.size() + 1024);

    auto appendStr = [&payload](const std::string& s) {
        payload.insert(payload.end(), s.begin(), s.end());
    };

    for (const auto& [k, v] : fields) {
        appendStr("--" + boundary + "\r\n");
        appendStr("Content-Disposition: form-data; name=\"" + k + "\"\r\n\r\n");
        appendStr(v + "\r\n");
    }

    appendStr("--" + boundary + "\r\n");
    appendStr("Content-Disposition: form-data; name=\"" + fileFieldName + "\"; filename=\"" + fileName + "\"\r\n");
    appendStr("Content-Type: " + fileMime + "\r\n\r\n");
    payload.insert(payload.end(), fileBytes.begin(), fileBytes.end());
    appendStr("\r\n--" + boundary + "--\r\n");

    WinHttpHandle session(WinHttpOpen(
        L"A3FR_Client/0.3",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0));
    if (!session.h) {
        res.errorCode = "winhttp_open_failed";
        return res;
    }

    WinHttpSetTimeouts(session.h, 5000, 5000, 15000, 15000);

    WinHttpHandle connect(WinHttpConnect(session.h, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connect.h) {
        res.errorCode = "connect_failed";
        return res;
    }

    WinHttpHandle request(WinHttpOpenRequest(
        connect.h,
        L"POST",
        path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE));
    if (!request.h) {
        res.errorCode = "request_open_failed";
        return res;
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    const std::wstring headers =
        L"Content-Type: multipart/form-data; boundary=----A3FRClientBoundary9f8e7d6c5b4a\r\n"
        L"Accept: text/plain\r\n";

    if (!WinHttpSendRequest(
            request.h,
            headers.c_str(),
            static_cast<DWORD>(headers.size()),
            payload.data(),
            static_cast<DWORD>(payload.size()),
            static_cast<DWORD>(payload.size()),
            0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        res.errorCode = "network_error";
        return res;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(
            request.h,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &status,
            &statusSize,
            WINHTTP_NO_HEADER_INDEX)) {
        res.errorCode = "header_error";
        return res;
    }
    res.statusCode = static_cast<int>(status);

    uint8_t chunk[4096];
    while (true) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available) || available == 0) {
            break;
        }
        const DWORD toRead = (std::min)(available, static_cast<DWORD>(sizeof(chunk)));
        DWORD readBytes = 0;
        if (!WinHttpReadData(request.h, chunk, toRead, &readBytes) || readBytes == 0) {
            break;
        }
        if (res.body.size() + readBytes > maxRespBytes) {
            res.errorCode = "resp_too_large";
            res.body.clear();
            return res;
        }
        res.body.insert(res.body.end(), chunk, chunk + readBytes);
    }

    if (res.statusCode < 200 || res.statusCode >= 300) {
        res.errorCode = "http_" + std::to_string(res.statusCode);
        return res;
    }

    res.ok = true;
    return res;
}

FileDownloadResult DownloadHttpsToFile(
    const std::wstring& host,
    const std::wstring& path,
    const std::filesystem::path& destFile,
    std::uint64_t maxBytes,
    const std::atomic<bool>& cancelFlag,
    const ProgressFn& onProgress) {
    FileDownloadResult res;

    WinHttpHandle session(WinHttpOpen(
        L"A3FR_Client/0.5",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0));
    if (!session.h) {
        res.errorCode = "winhttp_open_failed";
        return res;
    }

    WinHttpSetTimeouts(session.h, 5000, 5000, 15000, 30000);

    WinHttpHandle connect(WinHttpConnect(session.h, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connect.h) {
        res.errorCode = "connect_failed";
        return res;
    }

    WinHttpHandle request(WinHttpOpenRequest(
        connect.h,
        L"GET",
        path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE));
    if (!request.h) {
        res.errorCode = "request_open_failed";
        return res;
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        res.errorCode = "network_error";
        return res;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(
            request.h,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &status,
            &statusSize,
            WINHTTP_NO_HEADER_INDEX)) {
        res.errorCode = "header_error";
        return res;
    }
    res.statusCode = static_cast<int>(status);
    if (res.statusCode != 200) {
        res.errorCode = "http_" + std::to_string(res.statusCode);
        return res;
    }

    wchar_t clBuf[64] = {};
    DWORD clSize = sizeof(clBuf);
    if (WinHttpQueryHeaders(
            request.h,
            WINHTTP_QUERY_CONTENT_LENGTH,
            WINHTTP_HEADER_NAME_BY_INDEX,
            clBuf,
            &clSize,
            WINHTTP_NO_HEADER_INDEX)) {
        try {
            res.totalBytes = std::stoull(std::wstring(clBuf));
        } catch (...) {
            res.totalBytes = 0;
        }
        if (res.totalBytes > maxBytes) {
            res.errorCode = "too_large";
            return res;
        }
    }

    std::ofstream out(destFile, std::ios::binary | std::ios::trunc);
    if (!out) {
        res.errorCode = "disk_open_failed";
        return res;
    }

    uint8_t chunk[32768];
    while (true) {
        if (cancelFlag.load(std::memory_order_acquire)) {
            out.close();
            std::error_code ec;
            std::filesystem::remove(destFile, ec);
            res.errorCode = "cancelled";
            return res;
        }

        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available)) {
            out.close();
            std::error_code ec;
            std::filesystem::remove(destFile, ec);
            res.errorCode = "read_error";
            return res;
        }
        if (available == 0) {
            break;
        }

        const DWORD toRead = (std::min)(available, static_cast<DWORD>(sizeof(chunk)));
        DWORD readBytes = 0;
        if (!WinHttpReadData(request.h, chunk, toRead, &readBytes)) {
            out.close();
            std::error_code ec;
            std::filesystem::remove(destFile, ec);
            res.errorCode = "read_error";
            return res;
        }
        if (readBytes == 0) {
            break;
        }

        if (res.bytesDownloaded + readBytes > maxBytes) {
            out.close();
            std::error_code ec;
            std::filesystem::remove(destFile, ec);
            res.errorCode = "too_large";
            return res;
        }

        out.write(reinterpret_cast<const char*>(chunk), static_cast<std::streamsize>(readBytes));
        if (!out) {
            out.close();
            std::error_code ec;
            std::filesystem::remove(destFile, ec);
            res.errorCode = "disk_write_failed";
            return res;
        }

        res.bytesDownloaded += readBytes;
        if (onProgress) {
            onProgress(res.bytesDownloaded, res.totalBytes);
        }
    }

    out.flush();
    out.close();
    res.ok = true;
    return res;
}

} // namespace a3fr::http
