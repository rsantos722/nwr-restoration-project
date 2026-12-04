#include "grd.hpp"

#include <fstream>
#include <iterator>

namespace nwr {

Bytes read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw FormatError("cannot open " + path);
    return Bytes(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

namespace {
constexpr std::size_t kHeaderSize = 32;
constexpr std::size_t kVertexSize = 12;
constexpr std::size_t kPolySize = 32;
constexpr std::size_t kNodeSize = 24;
}  // namespace

Grd parse_grd(const Bytes& b) {
    require(b.size() >= kHeaderSize, "grd: file too small");
    Grd g;
    const std::uint16_t nverts = rd_u16(b, 0);
    const std::uint16_t npolys = rd_u16(b, 2);
    g.sector_count = rd_u16(b, 4);
    g.node_count = rd_u16(b, 6);

    std::array<std::uint32_t, 7> off{};
    for (int i = 0; i < 6; ++i) off[i] = rd_u32(b, 8 + 4 * i);
    off[6] = static_cast<std::uint32_t>(b.size());
    require(off[0] == kHeaderSize, "grd: unexpected header size");
    for (int i = 0; i < 6; ++i) {
        require(off[i] <= off[i + 1], "grd: section offsets not ascending");
        g.sections[i] = {off[i], off[i + 1] - off[i]};
    }
    require(g.sections[0].size == nverts * kVertexSize, "grd: vertex section size mismatch");
    require(g.sections[1].size == npolys * kPolySize, "grd: polygon section size mismatch");
    require(g.sections[5].size == g.node_count * kNodeSize, "grd: node section size mismatch");

    g.vertices.reserve(nverts);
    for (std::size_t i = 0; i < nverts; ++i) {
        const std::size_t p = off[0] + i * kVertexSize;
        g.vertices.push_back({rd_i32(b, p), rd_i32(b, p + 4), rd_i32(b, p + 8)});
    }

    g.polys.reserve(npolys);
    for (std::size_t i = 0; i < npolys; ++i) {
        const std::size_t p = off[1] + i * kPolySize;
        GrdPoly poly{};
        poly.flags_a = {b[p], b[p + 1]};
        poly.num_verts = b[p + 2];
        poly.flags_b = b[p + 3];
        poly.flags_c = rd_u16(b, p + 4);
        for (int k = 0; k < 4; ++k) poly.vert[k] = rd_u16(b, p + 6 + 2 * k);
        poly.texture = rd_u16(b, p + 14);
        for (int k = 0; k < 4; ++k) poly.uv[k] = {rd_u16(b, p + 16 + 4 * k), rd_u16(b, p + 18 + 4 * k)};
        require(poly.num_verts == 3 || poly.num_verts == 4, "grd: polygon vertex count not 3/4");
        for (int k = 0; k < poly.num_verts; ++k) require(poly.vert[k] < nverts, "grd: vertex index out of range");
        g.polys.push_back(poly);
    }

    g.nodes.reserve(g.node_count);
    for (std::size_t i = 0; i < g.node_count; ++i) {
        const std::size_t p = off[5] + i * kNodeSize;
        GrdNode n{};
        n.x = rd_f32(b, p);
        n.y = rd_f32(b, p + 4);
        n.z = rd_f32(b, p + 8);
        n.w = rd_f32(b, p + 12);
        for (int k = 0; k < 4; ++k) n.range[k] = rd_u16(b, p + 16 + 2 * k);
        g.nodes.push_back(n);
    }
    return g;
}

}  // namespace nwr
