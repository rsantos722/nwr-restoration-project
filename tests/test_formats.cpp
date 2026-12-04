// Unit tests that run without game data (synthetic inputs), plus an optional
// whole-data sweep when NWR_DATA_DIR points at the original data directory.
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <vector>

#include "formats/grd.hpp"
#include "formats/jpc.hpp"

namespace {

int failures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

template <typename F>
void expect_throw(F&& f, const char* what) {
    try {
        f();
    } catch (const nwr::FormatError&) {
        return;
    }
    check(false, what);
}

void test_mask() {
    const std::uint8_t runs[] = {2, 3, 1};  // 2 transparent, 3 opaque, 1 transparent
    const auto m = nwr::decode_mask(runs, 3, 6);
    check(m == std::vector<std::uint8_t>({0, 0, 255, 255, 255, 0}), "mask alternates starting transparent");

    const std::uint8_t long_run[] = {255, 0, 45};  // 300 transparent split as 255,0,45
    const auto l = nwr::decode_mask(long_run, 3, 300);
    check(l.size() == 300 && l[299] == 0, "long run continues across zero-length run");

    expect_throw([&] { nwr::decode_mask(runs, 3, 7); }, "mask size mismatch throws");
}

void put16(nwr::Bytes& b, std::size_t o, std::uint16_t v) {
    b[o] = v & 0xFF;
    b[o + 1] = v >> 8;
}
void put32(nwr::Bytes& b, std::size_t o, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b[o + i] = (v >> (8 * i)) & 0xFF;
}

void test_grd_synthetic() {
    // 3 vertices, 1 triangle, 0 sectors, 1 node.
    const std::size_t hdr = 32, verts = 36, polys = 32, nodes = 24;
    nwr::Bytes b(hdr + verts + polys + nodes, 0);
    put16(b, 0, 3);
    put16(b, 2, 1);
    put16(b, 4, 0);
    put16(b, 6, 1);
    put32(b, 8, hdr);
    put32(b, 12, hdr + verts);
    put32(b, 16, hdr + verts + polys);  // empty sector/list sections
    put32(b, 20, hdr + verts + polys);
    put32(b, 24, hdr + verts + polys);
    put32(b, 28, hdr + verts + polys);
    put32(b, hdr + 12, 100);  // v1.x
    put32(b, hdr + 32, 7);    // v2.z
    const std::size_t p = hdr + verts;
    b[p + 2] = 3;
    b[p + 3] = 0x80;
    put16(b, p + 6, 0);
    put16(b, p + 8, 1);
    put16(b, p + 10, 2);
    put16(b, p + 14, 5);   // texture
    put16(b, p + 20, 63);  // uv[1].u

    const nwr::Grd g = nwr::parse_grd(b);
    check(g.vertices.size() == 3 && g.vertices[1].x == 100 && g.vertices[2].z == 7, "grd vertices");
    check(g.polys.size() == 1 && g.polys[0].num_verts == 3 && g.polys[0].texture == 5, "grd polygon");
    check(g.polys[0].uv[1][0] == 63, "grd uv");
    check(g.nodes.size() == 1, "grd nodes");

    nwr::Bytes bad = b;
    put16(bad, p + 10, 9);  // vertex index out of range
    expect_throw([&] { nwr::parse_grd(bad); }, "grd rejects bad vertex index");
}

void test_real_data(const std::string& dir) {
    const char* tracks[] = {"atl", "brn", "dar", "las", "mar", "pho", "poc", "sea", "tal", "wat"};
    for (const char* t : tracks) {
        const std::string base = dir + "/track/" + t;
        try {
            const auto g = nwr::parse_grd(nwr::read_file(base + ".grd"));
            const auto jb = nwr::read_file(base + ".jpc");
            const auto j = nwr::parse_jpc(jb);
            std::size_t bad_tex = 0;
            for (const auto& p : g.polys) bad_tex += p.texture >= j.entries.size();
            for (const auto& e : j.entries)
                if (e.mask_size) nwr::decode_mask(jb.data() + e.mask_offset, e.mask_size, std::size_t(e.width) * e.height);
            std::printf("  %s: %zu verts, %zu polys, %zu textures, %zu bad texture refs\n", t, g.vertices.size(),
                        g.polys.size(), j.entries.size(), bad_tex);
            check(bad_tex == 0, "every polygon texture index exists in the .jpc");
        } catch (const std::exception& e) {
            std::fprintf(stderr, "FAIL: %s: %s\n", t, e.what());
            ++failures;
        }
    }
}

}  // namespace

int main() {
    test_mask();
    test_grd_synthetic();
    if (const char* dir = std::getenv("NWR_DATA_DIR")) {
        std::printf("data sweep: %s\n", dir);
        test_real_data(dir);
    } else {
        std::printf("NWR_DATA_DIR not set; skipping data sweep\n");
    }
    if (failures) std::fprintf(stderr, "%d failure(s)\n", failures);
    else std::printf("all tests passed\n");
    return failures ? 1 : 0;
}
