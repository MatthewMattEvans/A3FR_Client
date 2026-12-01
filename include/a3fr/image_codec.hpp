#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace a3fr::codec {

struct CropRect {
    bool  enabled = false;
    float x       = 0.0f; // normalized [0..1]
    float y       = 0.0f;
    float w       = 1.0f;
    float h       = 1.0f;
};

struct EncodeResult {
    bool                 ok = false;
    std::vector<uint8_t> jpegBytes;
    uint32_t             width  = 0;
    uint32_t             height = 0;
    std::string          errorCode;
};

// Decodes an image file via Windows Imaging Component (WIC), optionally crops to a
// normalized viewfinder rect, downscales if larger than maxDim, and encodes as JPEG.
EncodeResult CompressFileToJpeg(
    const std::filesystem::path& filePath,
    uint32_t maxDim = 1600,
    float quality = 0.85f,
    const CropRect& crop = {});

} // namespace a3fr::codec
