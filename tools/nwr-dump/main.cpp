// nwr-dump: prints structure and statistics for NASCAR Web Racing asset files.
//   nwr-dump <file.grd|file.jpc|file.jpm> [...]
#include <algorithm>
#include <cstdio>
#include <exception>
#include <map>
#include <string>

#include "formats/grd.hpp"
#include "formats/jpc.hpp"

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

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <file.grd|file.jpc|file.jpm> [...]\n", argv[0]);
        return 2;
    }
    int rc = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string path = argv[i];
        try {
            if (ends_with(path, ".grd")) dump_grd(path);
            else if (ends_with(path, ".jpc") || ends_with(path, ".jpm")) dump_jpc(path);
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
