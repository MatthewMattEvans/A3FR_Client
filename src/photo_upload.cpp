#include "a3fr/photo_upload.hpp"
#include "a3fr/http_client.hpp"
#include "a3fr/image_codec.hpp"
#include "a3fr/media_cache.hpp"
#include "a3fr/sandbox.hpp"
#include "a3fr/version.hpp"

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace a3fr::photo {

namespace {

constexpr std::size_t kMaxUploadRespBytes = 8192;
constexpr int         kPollMaxAttempts    = 60; // 60 * 100ms = 6 seconds (large 4K PNG flush)

// Polls default and custom Arma 3 profile screenshot folders until file size stabilizes.
std::optional<std::filesystem::path> WaitForStableScreenshot(std::string_view filename) {
    std::error_code ec;
    std::filesystem::path foundPath;
    std::uintmax_t prevSize = 0;
    int stableTicks = 0;

    for (int i = 0; i < kPollMaxAttempts; ++i) {
        if (foundPath.empty()) {
            const auto resolved = sandbox::ResolvePhoneScreenshot(filename);
            if (resolved) {
                foundPath = *resolved;
            }
        }
        if (!foundPath.empty() && std::filesystem::is_regular_file(foundPath, ec) && !ec) {
            const auto sz = std::filesystem::file_size(foundPath, ec);
            if (!ec && sz > 0) {
                if (sz == prevSize) {
                    ++stableTicks;
                    if (stableTicks >= 2) {
                        return foundPath;
                    }
                } else {
                    prevSize = sz;
                    stableTicks = 0;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!foundPath.empty() && prevSize > 0) {
        return foundPath;
    }
    return std::nullopt;
}

codec::CropRect ParseCropSpec(std::string_view spec) {
    codec::CropRect rect;
    if (spec.empty()) {
        return rect;
    }
    float vals[4] = {};
    int idx = 0;
    std::size_t start = 0;
    while (idx < 4) {
        const auto pos = spec.find(',', start);
        const auto tok = (pos == std::string_view::npos) ? spec.substr(start) : spec.substr(start, pos - start);
        if (tok.empty()) {
            return rect;
        }
        try {
            vals[idx] = std::stof(std::string(tok));
        } catch (...) {
            return rect;
        }
        ++idx;
        if (pos == std::string_view::npos) {
            break;
        }
        start = pos + 1;
    }
    if (idx == 4 && vals[2] > 0.05f && vals[3] > 0.05f) {
        rect.enabled = true;
        rect.x = vals[0];
        rect.y = vals[1];
        rect.w = vals[2];
        rect.h = vals[3];
    }
    return rect;
}

} // namespace

UploadResult UploadPhoneScreenshot(
    std::string_view filename,
    std::string_view token,
    std::string_view album,
    std::string_view cropSpec) {
    UploadResult out;

    if (token.empty() || token.size() > 128) {
        out.errorCode = "invalid_token";
        return out;
    }

    if (!sandbox::IsValidPhoneScreenshotName(filename)) {
        out.errorCode = "invalid_filename";
        return out;
    }

    const auto screenshotPath = WaitForStableScreenshot(filename);
    if (!screenshotPath) {
        out.errorCode = "screenshot_not_found";
        return out;
    }

    const auto crop = ParseCropSpec(cropSpec);
    const auto encoded = codec::CompressFileToJpeg(*screenshotPath, 1600, 0.85f, crop);

    // Always delete the temporary Arma screenshot immediately after reading it.
    std::error_code rmEc;
    std::filesystem::remove(*screenshotPath, rmEc);

    if (!encoded.ok) {
        out.errorCode = encoded.errorCode.empty() ? "encode_failed" : encoded.errorCode;
        return out;
    }

    std::vector<std::pair<std::string, std::string>> fields;
    fields.emplace_back("token", std::string(token));
    if (!album.empty()) {
        fields.emplace_back("album", std::string(album));
    }

    const auto resp = http::PostHttpsMultipart(
        kAllowedHost,
        L"/api/client-dll/photo-upload",
        fields,
        "photo",
        "capture.jpg",
        "image/jpeg",
        encoded.jpegBytes,
        kMaxUploadRespBytes);

    if (!resp.ok) {
        out.errorCode = resp.errorCode.empty() ? "upload_failed" : resp.errorCode;
        return out;
    }

    // Expected plain-text server response: "OK|<photoId>|<publicUrl>"
    const std::string body(resp.body.begin(), resp.body.end());
    if (body.rfind("OK|", 0) != 0) {
        out.errorCode = "server_rejected";
        out.errorDetail = body.substr(0, 120);
        return out;
    }

    const std::string rest = body.substr(3);
    const auto sep = rest.find('|');
    if (sep == std::string::npos) {
        out.errorCode = "bad_server_response";
        return out;
    }

    const std::string publicUrl = rest.substr(sep + 1);
    if (!publicUrl.empty()) {
        media::PutImageInCache(publicUrl, encoded.jpegBytes);
    }

    out.ok = true;
    out.payload = rest;
    return out;
}

} // namespace a3fr::photo
