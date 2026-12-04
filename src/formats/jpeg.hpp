// Shared JPEG decoding for car skins and track texture containers.
#pragma once

#include "bytes.hpp"
#include "jpc.hpp"  // Image

namespace nwr {

// Decodes a complete JPEG file to ARGB. Requires NWR_HAVE_JPEG.
Image decode_jpeg(const std::uint8_t* data, std::size_t size);
inline Image decode_jpeg(const Bytes& data) {
    return decode_jpeg(data.data(), data.size());
}

}  // namespace nwr
