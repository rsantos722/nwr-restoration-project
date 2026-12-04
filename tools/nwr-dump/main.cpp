// nwr-dump: prints structure and statistics for NASCAR Web Racing asset files.
//   nwr-dump <file.grd|file.jpc|file.jpm|file.obj|file.bin> [...]
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <map>
#include <string>

#include "formats/ai.hpp"
#include "formats/grd.hpp"
#include "formats/jpc.hpp"
#include "formats/obj.hpp"

namespace {

bool ends_with(const std::string& s, const char* suffix) {
    const std::string x(suffix);
    if (s.size() < x.size()) return false;
    std::string tail = s.substr(s.size() - x.size());
    std::transform(tail.begin(), tail.end(), tail.begin(), [](unsigned char c) { return std::tolower(c); });
    return tail == x;
}

void dump_grd(const std::string& path) {
    const nwr::Bytes b = nwr::read_file(path);
    const nwr::Grd g = nwr::parse_grd(b);
    std::printf("%s: grd, %zu bytes\n", path.c_str(), b.size());
    std::printf("  vertices %zu, polygons %zu, sectors %u, nodes %u\n", g.vertices.size(), g.polys.size(),
                g.sector_count, g.node_count);
    const char* names[6] = {"vertices", "polygons", "sectors", "lists_a", "lists_b", "nodes"};
    for (int i = 0; i < 6; ++i)
        std::printf("  section %d %-9s offset 0x%06x size %u\n", i, names[i], g.sections[i].offset,
                    g.sections[i].size);

    nwr::GrdVertex lo{INT32_MAX, INT32_MAX, INT32_MAX}, hi{INT32_MIN, INT32_MIN, INT32_MIN};
    for (const auto& v : g.vertices) {
        lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
        hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
    }
    std::printf("  bounds x[%d..%d] y[%d..%d] z[%d..%d]\n", lo.x, hi.x, lo.y, hi.y, lo.z, hi.z);

    std::map<int, int> nverts, textures, flags_c;
    for (const auto& p : g.polys) {
        nverts[p.num_verts]++;
        textures[p.texture]++;
        flags_c[p.flags_c]++;
    }
    std::printf("  polygon sizes:");
    for (auto [k, v] : nverts) std::printf(" %d-gon x%d", k, v);
    std::printf("\n  textures referenced: %zu (max index %d)\n", textures.size(),
                textures.empty() ? -1 : textures.rbegin()->first);
    std::printf("  flags_c histogram:");
    for (auto [k, v] : flags_c) std::printf(" 0x%02x:%d", k, v);
    std::printf("\n");
    if (!g.nodes.empty()) {
        const auto& n = g.nodes.front();
        std::printf("  node[0] (%.1f, %.1f, %.1f, %.1f) ranges %u %u %u %u\n", n.x, n.y, n.z, n.w, n.range[0],
                    n.range[1], n.range[2], n.range[3]);
    }
}

void dump_jpc(const std::string& path) {
    const nwr::Bytes b = nwr::read_file(path);
    const nwr::Jpc j = nwr::parse_jpc(b);
    std::printf("%s: jpc, %zu bytes, %zu textures\n", path.c_str(), b.size(), j.entries.size());
    for (std::size_t i = 0; i < j.entries.size(); ++i) {
        const auto& e = j.entries[i];
        std::printf("  [%3zu] %4ux%-4u c%u jpeg@0x%06x %6u bytes", i, e.width, e.height, e.components, e.jpeg_offset,
                    e.jpeg_size);
        if (e.mask_size) {
            const auto m = nwr::decode_mask(b.data() + e.mask_offset, e.mask_size,
                                            static_cast<std::size_t>(e.width) * e.height);
            const auto opaque = std::count(m.begin(), m.end(), 0xFF);
            std::printf("  mask %u runs, %.1f%% opaque, flags %u", e.mask_size, 100.0 * opaque / m.size(),
                        e.mask_flags);
        }
        std::printf("\n");
    }
}

void dump_obj(const std::string& path) {
    const nwr::Bytes b = nwr::read_file(path);
    const nwr::Obj o = nwr::parse_obj(b);
    std::printf("%s: obj, %zu bytes\n", path.c_str(), b.size());
    std::printf("  header vertices %zu, polygons %zu, extra %u %u %u %u, trailer %u %u\n", o.vertices.size(),
                o.polys.size(), o.header_extra[0], o.header_extra[1], o.header_extra[2], o.header_extra[3],
                o.trailer[0], o.trailer[1]);
    std::printf("  sections vertices [0x%06x..0x%06x] polygons [0x%06x..0x%06x] tail [0x%06x..0x%06x]\n",
                28u, o.vertices_end, o.vertices_end, o.polygons_end, o.polygons_end, o.file_size);

    nwr::ObjVertex lo{INT16_MAX, INT16_MAX, INT16_MAX}, hi{INT16_MIN, INT16_MIN, INT16_MIN};
    int u_lo = 255, u_hi = 0, v_lo = 255, v_hi = 0;
    std::map<int, int> sizes, aux_values;
    for (const auto& v : o.vertices) {
        lo = {static_cast<std::int16_t>(std::min(lo.x, v.x)), static_cast<std::int16_t>(std::min(lo.y, v.y)),
              static_cast<std::int16_t>(std::min(lo.z, v.z))};
        hi = {static_cast<std::int16_t>(std::max(hi.x, v.x)), static_cast<std::int16_t>(std::max(hi.y, v.y)),
              static_cast<std::int16_t>(std::max(hi.z, v.z))};
    }
    for (const auto& p : o.polys) {
        sizes[p.num_verts]++;
        aux_values[p.aux]++;
        for (int k = 0; k < p.num_verts; ++k) {
            u_lo = std::min(u_lo, static_cast<int>(p.uv[k][0]));
            u_hi = std::max(u_hi, static_cast<int>(p.uv[k][0]));
            v_lo = std::min(v_lo, static_cast<int>(p.uv[k][1]));
            v_hi = std::max(v_hi, static_cast<int>(p.uv[k][1]));
        }
    }
    std::printf("  bounds x[%d..%d] y[%d..%d] z[%d..%d]\n", lo.x, hi.x, lo.y, hi.y, lo.z, hi.z);
    std::printf("  polygon sizes:");
    for (auto [k, v] : sizes) std::printf(" %d-gon x%d", k, v);
    std::printf("\n  uv range u[%d..%d] v[%d..%d], aux distinct values %zu\n", u_lo, u_hi, v_lo, v_hi, aux_values.size());
    std::printf("  tail %zu records (%zu bytes)\n", o.tail.size(), b.size() - o.polygons_end);
    if (!o.tail.empty()) {
        const auto& t = o.tail.front();
        std::printf("  tail[0] verts %u %u pos (%d, %d, %d) extra %u %u %u %u\n", t.vert0, t.vert1, t.x, t.y, t.z,
                    t.extra[0], t.extra[1], t.extra[2], t.extra[3]);
    }
}

void dump_ai(const std::string& path) {
    const nwr::Bytes b = nwr::read_file(path);
    const nwr::AiLine line = nwr::parse_ai(b);
    std::printf("%s: ai, %zu bytes, %zu records (56 bytes each)\n", path.c_str(), b.size(), line.points.size());
    float lo[3] = {line.points.front().f[0], line.points.front().f[1], line.points.front().f[2]};
    float hi[3] = {lo[0], lo[1], lo[2]};
    float field6_lo = line.points.front().f[6], field6_hi = field6_lo;
    float norm_lo = 1e30f, norm_hi = -1e30f;
    for (const auto& p : line.points) {
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], p.f[k]);
            hi[k] = std::max(hi[k], p.f[k]);
        }
        field6_lo = std::min(field6_lo, p.f[6]);
        field6_hi = std::max(field6_hi, p.f[6]);
        const float n = std::sqrt(p.f[3] * p.f[3] + p.f[4] * p.f[4]);
        norm_lo = std::min(norm_lo, n);
        norm_hi = std::max(norm_hi, n);
    }
    std::printf("  position x[%.1f..%.1f] y[%.1f..%.1f] z[%.1f..%.1f]\n", lo[0], hi[0], lo[1], hi[1], lo[2], hi[2]);
    std::printf("  scaled by %.4f: x[%.1f..%.1f] y[%.1f..%.1f] z[%.1f..%.1f]\n", nwr::kAiToGrdScale,
                lo[0] * nwr::kAiToGrdScale, hi[0] * nwr::kAiToGrdScale, lo[1] * nwr::kAiToGrdScale,
                hi[1] * nwr::kAiToGrdScale, lo[2] * nwr::kAiToGrdScale, hi[2] * nwr::kAiToGrdScale);
    std::printf("  lateral |n| %.4f..%.4f, field6 %.1f..%.1f (unverified)\n", norm_lo, norm_hi, field6_lo, field6_hi);
    const auto& p = line.points.front();
    std::printf(
        "  record[0] pos (%.2f, %.2f, %.2f) n (%.4f, %.4f) f5 %.1f f6 %.1f f7..f11 %.1f %.1f %.1f %.1f %.1f\n",
        p.f[0], p.f[1], p.f[2], p.f[3], p.f[4], p.f[5], p.f[6], p.f[7], p.f[8], p.f[9], p.f[10], p.f[11]);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <file.grd|file.jpc|file.jpm|file.obj|file.bin> [...]\n", argv[0]);
        return 2;
    }
    int rc = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string path = argv[i];
        try {
            if (ends_with(path, ".grd")) dump_grd(path);
            else if (ends_with(path, ".jpc") || ends_with(path, ".jpm")) dump_jpc(path);
            else if (ends_with(path, ".obj")) dump_obj(path);
            else if (ends_with(path, ".bin")) dump_ai(path);
            else {
                std::fprintf(stderr, "%s: unknown file type\n", path.c_str());
                rc = 1;
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s: error: %s\n", path.c_str(), e.what());
            rc = 1;
        }
    }
    return rc;
}
