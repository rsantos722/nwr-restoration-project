// Unit tests that run without game data (synthetic inputs), plus an optional
// whole-data sweep when NWR_DATA_DIR points at the original data directory.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include "formats/ai.hpp"
#include "formats/grd.hpp"
#include "formats/jpc.hpp"
#include "formats/jpeg.hpp"
#include "formats/obj.hpp"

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
void putf32(nwr::Bytes& b, std::size_t o, float v) {
    std::uint32_t u;
    std::memcpy(&u, &v, sizeof u);
    put32(b, o, u);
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

void test_obj_synthetic() {
    const std::size_t verts = 4 * 6, poly = 24, tail = 24;
    nwr::Bytes b(28 + verts + poly + tail, 0);
    put16(b, 0, 4);
    put16(b, 2, 1);
    put16(b, 4, 17);
    put16(b, 6, 19);
    put16(b, 8, 28);
    put16(b, 10, 0);
    put32(b, 12, 28 + verts);
    put32(b, 16, 28 + verts + poly);
    put32(b, 20, static_cast<std::uint32_t>(b.size()));
    put16(b, 24, 2424);
    put16(b, 26, 620);
    const int coords[4][3] = {{10, 20, 30}, {40, 50, 60}, {70, 80, 90}, {100, 110, 120}};
    for (int i = 0; i < 4; ++i) {
        put16(b, 28 + i * 6, static_cast<std::uint16_t>(coords[i][0]));
        put16(b, 30 + i * 6, static_cast<std::uint16_t>(coords[i][1]));
        put16(b, 32 + i * 6, static_cast<std::uint16_t>(coords[i][2]));
    }
    const std::size_t p = 28 + verts;
    put16(b, p, 0x4043);
    for (int k = 0; k < 4; ++k) put16(b, p + 2 + 2 * k, static_cast<std::uint16_t>(k));
    put16(b, p + 10, 1);
    for (int k = 0; k < 4; ++k) {
        b[p + 12 + 2 * k] = static_cast<std::uint8_t>(1 + 2 * k);
        b[p + 13 + 2 * k] = static_cast<std::uint8_t>(2 + 2 * k);
    }
    put16(b, p + 20, 255);
    put16(b, p + 22, 0);
    const std::size_t t = 28 + verts + poly;
    put16(b, t, 0);
    put16(b, t + 2, 1);
    put32(b, t + 4, static_cast<std::uint32_t>(-2));
    put32(b, t + 8, 3);
    put32(b, t + 12, 4);
    put16(b, t + 16, 0);
    put16(b, t + 18, 1);
    put16(b, t + 20, 7);
    put16(b, t + 22, 0);

    const nwr::Obj o = nwr::parse_obj(b);
    check(o.vertices.size() == 4 && o.vertices[1].x == 40 && o.vertices[3].z == 120, "obj vertices");
    check(o.polys.size() == 1 && o.polys[0].num_verts == 4 && o.polys[0].vert[3] == 3, "obj quad");
    check(o.polys[0].uv[2][0] == 5 && o.polys[0].uv[2][1] == 6, "obj uv");
    check(o.polys[0].aux == 255 && o.polys[0].flags == 0x4043, "obj material words");
    check(o.tail.size() == 1 && o.tail[0].x == -2 && o.tail[0].extra[2] == 7, "obj tail");
    check(o.header_extra[1] == 19 && o.trailer[0] == 2424, "obj header words");

    nwr::Bytes tri = b;
    put16(tri, p + 8, 0);  // fourth index repeats the first
    const nwr::Obj t2 = nwr::parse_obj(tri);
    check(t2.polys[0].num_verts == 3, "obj triangle detection");

    expect_throw([&] { nwr::parse_obj(nwr::Bytes(10, 0)); }, "obj rejects short header");
    {
        nwr::Bytes bad = b;
        put16(bad, 0, 0);
        expect_throw([&] { nwr::parse_obj(bad); }, "obj rejects empty mesh");
    }
    {
        nwr::Bytes bad = b;
        put16(bad, 2, 0);
        expect_throw([&] { nwr::parse_obj(bad); }, "obj rejects empty polygon list");
    }
    {
        nwr::Bytes bad = b;
        put32(bad, 20, static_cast<std::uint32_t>(bad.size() - 1));
        expect_throw([&] { nwr::parse_obj(bad); }, "obj rejects file size mismatch");
    }
    {
        nwr::Bytes bad = b;
        put32(bad, 12, static_cast<std::uint32_t>(28 + verts - 2));
        expect_throw([&] { nwr::parse_obj(bad); }, "obj rejects short vertex section");
    }
    {
        nwr::Bytes bad = b;
        put32(bad, 16, static_cast<std::uint32_t>(28 + verts + poly - 1));
        expect_throw([&] { nwr::parse_obj(bad); }, "obj rejects short polygon section");
    }
    {
        nwr::Bytes bad = b;
        bad.push_back(0);
        put32(bad, 20, static_cast<std::uint32_t>(bad.size()));
        expect_throw([&] { nwr::parse_obj(bad); }, "obj rejects partial tail record");
    }
    {
        nwr::Bytes bad = b;
        put32(bad, 12, static_cast<std::uint32_t>(28 + verts + poly + 1));
        expect_throw([&] { nwr::parse_obj(bad); }, "obj rejects non-ascending offsets");
    }
    {
        nwr::Bytes bad = b;
        put16(bad, p + 2, 9);
        expect_throw([&] { nwr::parse_obj(bad); }, "obj rejects vertex index out of range");
    }
}

void test_ai_synthetic() {
    nwr::Bytes b(2 * nwr::kAiRecordSize, 0);
    const float r0[14] = {1, 2, 3, 0.6f, 0.8f, 0, 100, 7, 8, 9, 10, 11, 0, 0};
    const float r1[14] = {4, 5, 6, 1, 0, 0, 120, 0, 0, 0, 0, 0, 0, 0};
    for (int k = 0; k < 14; ++k) {
        putf32(b, 4 * k, r0[k]);
        putf32(b, nwr::kAiRecordSize + 4 * k, r1[k]);
    }
    const nwr::AiLine line = nwr::parse_ai(b);
    check(line.points.size() == 2, "ai record count");
    check(line.points[0].f[0] == 1 && line.points[1].f[2] == 6, "ai positions");
    check(std::fabs(std::hypot(line.points[0].f[3], line.points[0].f[4]) - 1.0f) < 1e-6f,
          "ai lateral vector is unit length");
    check(std::fabs(nwr::kAiToGrdScale - 2.0f / 3.0f) < 1e-7f, "ai empirical .grd scale");

    expect_throw([&] { nwr::parse_ai(nwr::Bytes{}); }, "ai rejects empty file");
    expect_throw([&] { nwr::parse_ai(nwr::Bytes(nwr::kAiRecordSize - 1, 0)); }, "ai rejects truncated record");
    expect_throw([&] { nwr::parse_ai(nwr::Bytes(nwr::kAiRecordSize + 1, 0)); }, "ai rejects partial record");
    {
        nwr::Bytes bad = b;
        putf32(bad, 0, std::nanf(""));
        expect_throw([&] { nwr::parse_ai(bad); }, "ai rejects non-finite values");
    }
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

            const auto ai = nwr::parse_ai(nwr::read_file(dir + "/ai/" + t + ".bin"));
            nwr::GrdVertex vlo = g.vertices.front(), vhi = g.vertices.front();
            for (const auto& v : g.vertices) {
                vlo = {std::min(vlo.x, v.x), std::min(vlo.y, v.y), std::min(vlo.z, v.z)};
                vhi = {std::max(vhi.x, v.x), std::max(vhi.y, v.y), std::max(vhi.z, v.z)};
            }
            std::size_t outside = 0, raw_outside = 0, bad_norm = 0;
            for (const auto& p : ai.points) {
                const float x = p.f[0] * nwr::kAiToGrdScale, y = p.f[1] * nwr::kAiToGrdScale;
                if (x < vlo.x - 1 || x > vhi.x + 1 || y < vlo.y - 1 || y > vhi.y + 1) ++outside;
                if (p.f[0] < vlo.x - 1 || p.f[0] > vhi.x + 1 || p.f[1] < vlo.y - 1 || p.f[1] > vhi.y + 1)
                    ++raw_outside;
                if (std::fabs(std::hypot(p.f[3], p.f[4]) - 1.0f) > 1e-3f) ++bad_norm;
            }
            std::printf("       ai: %zu points, %zu outside grd bounds at x%.4f, %zu raw outside, %zu bad lateral norms\n",
                        ai.points.size(), outside, nwr::kAiToGrdScale, raw_outside, bad_norm);
            check(!ai.points.empty(), "AI line has at least one point");
            check(ai.points.size() == g.sector_count, "AI point count matches the .grd sector count");
            check(outside == 0, "2/3-scaled AI positions are inside the .grd vertex bounds");
            check(raw_outside > 0, "raw AI positions are not already inside the .grd vertex bounds");
            check(bad_norm == 0, "AI lateral vector is unit length on every record");
        } catch (const std::exception& e) {
            std::fprintf(stderr, "FAIL: %s: %s\n", t, e.what());
            ++failures;
        }
    }

    const char* models[] = {"stock01", "taurus01", "grdprx01"};
    for (const char* m : models) {
        try {
            const auto o = nwr::parse_obj(nwr::read_file(dir + "/" + m + ".obj"));
            std::printf("  %s.obj: %zu verts, %zu polys, %zu tail records\n", m, o.vertices.size(), o.polys.size(),
                        o.tail.size());
            check(!o.vertices.empty() && !o.polys.empty(), "car model has vertices and polygons");
            check(o.tail.size() * 24 == o.file_size - o.polygons_end, "car model tail is 24-byte records");
            check(o.polys.front().num_verts == 3 || o.polys.front().num_verts == 4,
                  "car polygon is a triangle or quad");
        } catch (const std::exception& e) {
            std::fprintf(stderr, "FAIL: %s.obj: %s\n", m, e.what());
            ++failures;
        }
    }
}

}  // namespace

int main() {
    expect_throw([] { nwr::decode_jpeg(nwr::Bytes{1, 2, 3}); }, "invalid JPEG rejected");
    expect_throw([] {
        nwr::JpcEntry e;
        e.jpeg_offset = 1;
        nwr::decode_jpc_entry(nwr::Bytes{}, e);
    }, "JPEG entry outside container rejected");
    test_mask();
    test_grd_synthetic();
    test_obj_synthetic();
    test_ai_synthetic();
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
