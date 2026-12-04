// Little-endian byte reading helpers shared by the format parsers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace nwr {

using Bytes = std::vector<std::uint8_t>;

struct FormatError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

Bytes read_file(const std::string& path);

inline void require(bool cond, const char* what) {
    if (!cond) throw FormatError(what);
}

inline std::uint16_t rd_u16(const Bytes& b, std::size_t off) {
    require(off + 2 <= b.size(), "read past end (u16)");
    return static_cast<std::uint16_t>(b[off] | (b[off + 1] << 8));
}

inline std::uint32_t rd_u32(const Bytes& b, std::size_t off) {
    require(off + 4 <= b.size(), "read past end (u32)");
    return static_cast<std::uint32_t>(b[off]) | (static_cast<std::uint32_t>(b[off + 1]) << 8) |
           (static_cast<std::uint32_t>(b[off + 2]) << 16) | (static_cast<std::uint32_t>(b[off + 3]) << 24);
}

inline std::int32_t rd_i32(const Bytes& b, std::size_t off) {
    return static_cast<std::int32_t>(rd_u32(b, off));
}

inline std::int16_t rd_i16(const Bytes& b, std::size_t off) {
    const std::uint16_t u = rd_u16(b, off);
    std::int16_t s;
    std::memcpy(&s, &u, sizeof s);
    return s;
}

inline float rd_f32(const Bytes& b, std::size_t off) {
    std::uint32_t u = rd_u32(b, off);
    float f;
    std::memcpy(&f, &u, sizeof f);
    return f;
}

}  // namespace nwr
