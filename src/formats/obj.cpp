#include "obj.hpp"

namespace nwr {

namespace {
constexpr std::size_t kHeaderSize = 28;
constexpr std::size_t kVertexSize = 6;
constexpr std::size_t kPolySize = 24;
constexpr std::size_t kTailSize = 24;
}  // namespace

Obj parse_obj(const Bytes& b) {
    require(b.size() >= kHeaderSize, "obj: file too small");
    Obj o;
    const std::uint16_t nverts = rd_u16(b, 0);
    const std::uint16_t npolys = rd_u16(b, 2);
    for (int i = 0; i < 4; ++i) o.header_extra[i] = rd_u16(b, 4 + 2 * i);
    o.vertices_end = rd_u32(b, 12);
    o.polygons_end = rd_u32(b, 16);
    o.file_size = rd_u32(b, 20);
    o.trailer[0] = rd_u16(b, 24);
    o.trailer[1] = rd_u16(b, 26);

    require(nverts > 0 && npolys > 0, "obj: empty mesh");
    require(o.vertices_end >= kHeaderSize && o.vertices_end <= o.polygons_end &&
                o.polygons_end <= o.file_size,
            "obj: section offsets not ascending");
    require(o.file_size == b.size(), "obj: file size field does not match file length");

    const std::size_t vertex_bytes = o.vertices_end - kHeaderSize;
    const std::size_t poly_bytes = o.polygons_end - o.vertices_end;
    const std::size_t tail_bytes = o.file_size - o.polygons_end;
    require(vertex_bytes >= static_cast<std::size_t>(nverts) * kVertexSize,
            "obj: vertex section too small");
    require(poly_bytes >= static_cast<std::size_t>(npolys) * kPolySize,
            "obj: polygon section too small");
    require(tail_bytes % kTailSize == 0, "obj: trailing section is not 24-byte records");

    o.vertices.reserve(nverts);
    for (std::size_t i = 0; i < nverts; ++i) {
        const std::size_t p = kHeaderSize + i * kVertexSize;
        o.vertices.push_back({rd_i16(b, p), rd_i16(b, p + 2), rd_i16(b, p + 4)});
    }

    o.polys.reserve(npolys);
    for (std::size_t i = 0; i < npolys; ++i) {
        const std::size_t p = o.vertices_end + i * kPolySize;
        ObjPoly poly;
        poly.flags = rd_u16(b, p);
        for (int k = 0; k < 4; ++k) poly.vert[k] = rd_u16(b, p + 2 + 2 * k);
        poly.flags2 = rd_u16(b, p + 10);
        for (int k = 0; k < 4; ++k) poly.uv[k] = {b[p + 12 + 2 * k], b[p + 13 + 2 * k]};
        poly.aux = rd_u16(b, p + 20);
        poly.pad = rd_u16(b, p + 22);
        poly.num_verts = poly.vert[3] == poly.vert[0] ? 3 : 4;
        for (int k = 0; k < poly.num_verts; ++k)
            require(poly.vert[k] < nverts, "obj: polygon vertex index out of range");
        o.polys.push_back(poly);
    }

    const std::size_t ntail = tail_bytes / kTailSize;
    o.tail.reserve(ntail);
    for (std::size_t i = 0; i < ntail; ++i) {
        const std::size_t p = o.polygons_end + i * kTailSize;
        ObjTail t;
        t.vert0 = rd_u16(b, p);
        t.vert1 = rd_u16(b, p + 2);
        t.x = rd_i32(b, p + 4);
        t.y = rd_i32(b, p + 8);
        t.z = rd_i32(b, p + 12);
        for (int k = 0; k < 4; ++k) t.extra[k] = rd_u16(b, p + 16 + 2 * k);
        o.tail.push_back(t);
    }
    return o;
}

}  // namespace nwr
