// ai/*.bin: 56-byte records, fourteen little-endian floats. On every supplied
// track the record count equals the .grd sector count, so one record maps to
// one track sector.
//
// Observed across every supplied track:
//   f[0..2]  position (x, y, z); z is up
//   f[3..4]  unit lateral vector (z component is 0)
//   f[5]     always 0
//   f[6]     varies with the circuit (126 at Bristol, 202 at Pocono); unverified
//   f[7..11] unknown
//   f[12..13] always 0
//
// The file has no header and no scale field. In all ten supplied tracks the
// positions overlay the .grd road surface after multiplying by 2/3 about the
// origin (f[0..2] * 2/3), while raw or mirrored positions do not. That is an
// empirical conversion, not a documented field; nwr-trackview exposes it as
// --ai-scale so it can be overridden.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "bytes.hpp"

namespace nwr {

inline constexpr std::size_t kAiRecordSize = 56;
inline constexpr float kAiToGrdScale = 2.0f / 3.0f;

struct AiPoint {
    std::array<float, 14> f{};
};

struct AiLine {
    std::vector<AiPoint> points;
};

AiLine parse_ai(const Bytes& data);

}  // namespace nwr
