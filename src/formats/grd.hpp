// .grd: little-endian track geometry.
// Sections: [0] vertices, [1] polygons, [2] sectors, [3..4] u16 index lists, [5] nodes.
// Unparsed sections:
//   - Section 2 (sectors): variable-length records starting with a 20-byte header
//     (contains 0xCDCD MSVC debug-heap padding) + u16 polygon indices terminated by
//     0xFFFF; later record boundaries drift, so the header layout is incomplete.
//   - Sections 3-4: u16 polygon/vertex index lists, likely referenced by GrdNode::range.
// Handedness vs. the real circuits is not verified yet.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "bytes.hpp"

namespace nwr {

struct GrdVertex {
    std::int32_t x, y, z;  // z is up; integer world units
};

struct GrdPoly {
    std::array<std::uint8_t, 2> flags_a;  // bytes 0-1: 0/2/4 values, meaning TBD
    std::uint8_t num_verts;               // 3 or 4
    std::uint8_t flags_b;                 // 0x7f or 0x80 (shading/side?), meaning TBD
    std::uint16_t flags_c;                // 0, 0x09, 0x21, 0x23, 0xa1, 0xa2, meaning TBD
    std::array<std::uint16_t, 4> vert;    // indices into vertices
    std::uint16_t texture;                // index into the matching .jpc
    std::array<std::array<std::uint16_t, 2>, 4> uv;  // texel coordinates (u, v)
};

// 24-byte record in the final section; one per header count2. Probably track
// cells/visibility nodes along the racing surface (unverified).
struct GrdNode {
    float x, y, z, w;
    std::array<std::uint16_t, 4> range;
};

struct GrdSectionInfo {
    std::uint32_t offset;
    std::uint32_t size;
};

struct Grd {
    std::uint16_t sector_count = 0;  // header word 2; records in section 2
    std::uint16_t node_count = 0;    // header word 3; records in section 5
    std::vector<GrdVertex> vertices;
    std::vector<GrdPoly> polys;
    std::vector<GrdNode> nodes;
    std::array<GrdSectionInfo, 6> sections{};
};

Grd parse_grd(const Bytes& data);

}  // namespace nwr
