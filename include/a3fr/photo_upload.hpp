#pragma once

#include <string>
#include <string_view>

namespace a3fr::photo {

struct UploadResult {
    bool        ok = false;
    std::string payload; // "<photoId>|<publicUrl>"
    std::string errorCode;
    std::string errorDetail;
};

// Waits briefly for Arma 3 to finish writing fphone_*.png, compresses it to JPEG
// via WIC, uploads it over HTTPS using the ephemeral token, deletes the temporary PNG,
// and pre-populates the local image cache.
UploadResult UploadPhoneScreenshot(
    std::string_view filename,
    std::string_view token,
    std::string_view album,
    std::string_view cropSpec = {});

} // namespace a3fr::photo
