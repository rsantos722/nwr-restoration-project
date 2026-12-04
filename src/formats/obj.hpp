// .obj: car / parts mesh used by the 2001 client.
//
// Header (28 bytes):
//   u16 vertex_count, u16 polygon_count, 4 x u16 unknown,
//   u32 vertices_end, u32 polygons_end, u32 file_size, 2 x u16 unknown.
// Vertices are 3 x i16. Polygons are 24-byte records:
//   u16 flags, 4 x u16 vertex indices, u16 flags2,
//   4 x (u8 u, u8 v), u16 aux, u16 pad.
// Triangles repeat the first vertex in the fourth slot. The trailing section
// is a list of 24-byte records; their meaning is not established.
//
// The one supplied .obj with a 2-byte gap between the vertex and polygon
// sections (taurus01) stores a copy of the vertex count there; the parser
// follows the declared section offsets and ignores that padding.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "bytes.hpp"

namespace nwr {

struct ObjVertex {
    std::int16_t x, y, z;
};

struct ObjPoly {
    std::uint16_t flags = 0;
    std::array<std::uint16_t, 4> vert{};
    std::uint16_t flags2 = 0;
    std::array<std::array<std::uint8_t, 2>, 4> uv{};  // u, v in 0..255
    std::uint16_t aux = 0;  // 0..255 in stock/grdprx; 0xCDxx debug fill in parts of taurus
    std::uint16_t pad = 0;
    std::uint8_t num_verts = 0;  // 3 if vert[3] == vert[0], else 4
};

// 24-byte trailing record. Field meanings are unknown; kept verbatim so
// nwr-dump can show them and future work can refine them.
struct ObjTail {
    std::uint16_t vert0 = 0;
    std::uint16_t vert1 = 0;
    std::int32_t x = 0, y = 0, z = 0;
    std::array<std::uint16_t, 4> extra{};
};

struct Obj {
    std::array<std::uint16_t, 4> header_extra{};
    std::array<std::uint16_t, 2> trailer{};
    std::uint32_t vertices_end = 0;
    std::uint32_t polygons_end = 0;
    std::uint32_t file_size = 0;
    std::vector<ObjVertex> vertices;
    std::vector<ObjPoly> polys;
    std::vector<ObjTail> tail;
};

Obj parse_obj(const Bytes& data);

}  // namespace nwr
