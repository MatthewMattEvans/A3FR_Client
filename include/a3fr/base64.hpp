#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace a3fr {

// Encodes binary bytes into standard RFC 4648 Base64.
std::string Base64Encode(const uint8_t* data, std::size_t size);

} // namespace a3fr
