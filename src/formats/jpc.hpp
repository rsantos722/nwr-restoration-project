// .jpc / .jpm: texture containers (concatenated baseline JPEGs + run-length
// transparency masks). .jpm is the single-texture case.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "bytes.hpp"

namespace nwr {

struct JpcEntry {
    std::uint32_t jpeg_offset = 0;  // absolute offset of the JPEG SOI
    std::uint32_t jpeg_size = 0;
    std::uint16_t width = 0;        // from the JPEG SOF0 marker
    std::uint16_t height = 0;
    std::uint8_t components = 0;
    std::uint32_t mask_offset = 0;  // absolute offset of mask runs, 0 if none
    std::uint32_t mask_size = 0;
    std::uint32_t mask_flags = 0;   // 4 on every masked entry seen so far
};

struct Jpc {
    std::vector<JpcEntry> entries;
};

Jpc parse_jpc(const Bytes& data);

// Expands mask runs into one byte per pixel (0 = transparent, 255 = opaque).
// Runs alternate transparent/opaque starting with transparent; a run longer
// than 255 is split as 255, 0, 255, ... Throws if runs don't cover w*h.
std::vector<std::uint8_t> decode_mask(const std::uint8_t* runs, std::size_t n, std::size_t pixel_count);

struct Image {
    int width = 0, height = 0;
    std::vector<std::uint32_t> argb;  // 0xAARRGGBB
};

// Decodes one entry (JPEG + mask) to ARGB. Requires NWR_HAVE_JPEG.
Image decode_jpc_entry(const Bytes& data, const JpcEntry& e);

}  // namespace nwr
