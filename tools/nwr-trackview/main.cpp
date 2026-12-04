// nwr-trackview: loads one track (.grd + .jpc) and draws it with the spike
// software rasterizer, either in an SDL3 window or to a BMP file.
//
//   nwr-trackview [--data DIR] [--track ATL] [--size 640x480] [--shot out.bmp]
//                 [--cam x,y,z,yaw_deg,pitch_deg]
//
// Window controls: W/S move, A/D strafe, Q/E down/up, arrows turn, Shift fast,
// P prints the camera, Esc quits.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <string>
#include <vector>

#include "formats/grd.hpp"
#include "formats/jpc.hpp"
#include "render/soft_raster.hpp"

#ifdef NWR_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

namespace {

constexpr float kDeg = 3.14159265f / 180.0f;

struct Options {
    std::string data_dir;
    std::string track = "ATL";
    int width = 640, height = 480;
    std::string shot;
    bool have_cam = false;
    nwr::Camera cam;
};

// Bristol is "BRI" in the host page parameters but its files are "brn".
std::string track_stem(std::string code) {
    std::transform(code.begin(), code.end(), code.begin(), [](unsigned char c) { return std::tolower(c); });
    if (code == "bri") code = "brn";
    return code;
}

struct Scene {
    nwr::Grd grd;
    std::vector<nwr::Image> images;
    std::vector<nwr::Texture> textures;
    nwr::GrdVertex lo{}, hi{};
};

Scene load_scene(const Options& o) {
    Scene s;
    const std::string base = o.data_dir + "/track/" + track_stem(o.track);
    s.grd = nwr::parse_grd(nwr::read_file(base + ".grd"));
    const nwr::Bytes jb = nwr::read_file(base + ".jpc");
    const nwr::Jpc jpc = nwr::parse_jpc(jb);
    for (const auto& e : jpc.entries) s.images.push_back(nwr::decode_jpc_entry(jb, e));
    for (const auto& img : s.images) s.textures.push_back({img.width, img.height, img.argb.data()});

    s.lo = s.hi = s.grd.vertices.front();
    for (const auto& v : s.grd.vertices) {
        s.lo = {std::min(s.lo.x, v.x), std::min(s.lo.y, v.y), std::min(s.lo.z, v.z)};
        s.hi = {std::max(s.hi.x, v.x), std::max(s.hi.y, v.y), std::max(s.hi.z, v.z)};
    }
    std::printf("loaded %s: %zu vertices, %zu polygons, %zu textures\n", base.c_str(), s.grd.vertices.size(),
                s.grd.polys.size(), s.textures.size());
    return s;
}

nwr::Camera default_camera(const Scene& s) {
    const float cx = 0.5f * (s.lo.x + s.hi.x), cy = 0.5f * (s.lo.y + s.hi.y);
    const float extent = static_cast<float>(std::max(s.hi.x - s.lo.x, s.hi.y - s.lo.y));
    nwr::Camera c;
    c.pos = {cx, cy - 0.85f * extent, 0.55f * extent};
    c.yaw = 0;
    c.pitch = -32 * kDeg;
    c.near_z = 16;
    return c;
}

void render(const Scene& s, nwr::SoftRaster& r, const nwr::Camera& cam) {
    r.clear(0xFF5A7FB0);  // sky
    r.begin(cam);
    nwr::RasterVertex rv[4];
    for (const auto& p : s.grd.polys) {
        for (int k = 0; k < p.num_verts; ++k) {
            const auto& v = s.grd.vertices[p.vert[k]];
            rv[k] = {{static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)},
                     static_cast<float>(p.uv[k][0]), static_cast<float>(p.uv[k][1])};
        }
        const nwr::Texture* tex = p.texture < s.textures.size() ? &s.textures[p.texture] : nullptr;
        r.draw_poly(rv, p.num_verts, tex, 0xFFFF00FF);  // magenta marks a missing texture
    }
}

bool write_bmp(const std::string& path, const nwr::SoftRaster& r) {
    const int w = r.width(), h = r.height();
    const std::uint32_t row = static_cast<std::uint32_t>(w) * 3 + 3u & ~3u;
    const std::uint32_t data_size = row * h, file_size = 54 + data_size;
    std::uint8_t hdr[54] = {'B', 'M'};
    auto put32 = [&](int off, std::uint32_t v) { std::memcpy(hdr + off, &v, 4); };  // host is little-endian
    put32(2, file_size);
    put32(10, 54);
    put32(14, 40);
    put32(18, static_cast<std::uint32_t>(w));
    put32(22, static_cast<std::uint32_t>(h));
    hdr[26] = 1;
    hdr[28] = 24;
    put32(34, data_size);
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(hdr), sizeof hdr);
    std::vector<std::uint8_t> line(row, 0);
    for (int y = h - 1; y >= 0; --y) {
        const std::uint32_t* px = r.pixels() + static_cast<std::size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            line[3 * x] = px[x] & 0xFF;
            line[3 * x + 1] = (px[x] >> 8) & 0xFF;
            line[3 * x + 2] = (px[x] >> 16) & 0xFF;
        }
        f.write(reinterpret_cast<const char*>(line.data()), row);
    }
    return static_cast<bool>(f);
}

void print_camera(const nwr::Camera& c) {
    std::printf("--cam %.0f,%.0f,%.0f,%.1f,%.1f\n", c.pos.x, c.pos.y, c.pos.z, c.yaw / kDeg, c.pitch / kDeg);
}

#ifdef NWR_HAVE_SDL3
int run_window(const Scene& s, const Options& o, nwr::Camera cam) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    const std::string title = "nwr-trackview - " + o.track;
    if (!SDL_CreateWindowAndRenderer(title.c_str(), o.width * 2, o.height * 2, SDL_WINDOW_RESIZABLE, &win, &ren)) {
        std::fprintf(stderr, "SDL_CreateWindowAndRenderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderLogicalPresentation(ren, o.width, o.height, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, o.width, o.height);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
    nwr::SoftRaster r(o.width, o.height);

    Uint64 last = SDL_GetTicks();
    bool running = true;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) running = false;
            if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE) running = false;
            if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_P) print_camera(cam);
        }
        const Uint64 now = SDL_GetTicks();
        const float dt = std::min(0.1f, (now - last) / 1000.0f);
        last = now;
        const bool* k = SDL_GetKeyboardState(nullptr);
        const float speed = (k[SDL_SCANCODE_LSHIFT] ? 8000.0f : 1500.0f) * dt;
        const float turn = 1.5f * dt;
        if (k[SDL_SCANCODE_LEFT]) cam.yaw -= turn;
        if (k[SDL_SCANCODE_RIGHT]) cam.yaw += turn;
        if (k[SDL_SCANCODE_UP]) cam.pitch = std::min(1.5f, cam.pitch + turn);
        if (k[SDL_SCANCODE_DOWN]) cam.pitch = std::max(-1.5f, cam.pitch - turn);
        const float fx = std::sin(cam.yaw), fy = std::cos(cam.yaw);
        const float mv = (k[SDL_SCANCODE_W] ? 1.0f : 0.0f) - (k[SDL_SCANCODE_S] ? 1.0f : 0.0f);
        const float st = (k[SDL_SCANCODE_D] ? 1.0f : 0.0f) - (k[SDL_SCANCODE_A] ? 1.0f : 0.0f);
        cam.pos.x += (fx * mv + fy * st) * speed;
        cam.pos.y += (fy * mv - fx * st) * speed;
        cam.pos.z += ((k[SDL_SCANCODE_E] ? 1.0f : 0.0f) - (k[SDL_SCANCODE_Q] ? 1.0f : 0.0f)) * speed;

        render(s, r, cam);
        SDL_UpdateTexture(tex, nullptr, r.pixels(), o.width * 4);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tex, nullptr, nullptr);
        SDL_RenderPresent(ren);
    }
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
#endif

int usage(const char* argv0) {
    std::fprintf(stderr,
                 "usage: %s [--data DIR] [--track ATL] [--size WxH] [--shot out.bmp] [--cam x,y,z,yaw,pitch]\n"
                 "  DIR defaults to $NWR_DATA_DIR, then unpacked/NASCAR/NASCARHiQ/data\n"
                 "  tracks: ATL BRI DAR LAS MAR PHO POC SEA TAL WAT\n",
                 argv0);
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    Options o;
    if (const char* env = std::getenv("NWR_DATA_DIR")) o.data_dir = env;
    else o.data_dir = "unpacked/NASCAR/NASCARHiQ/data";
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool has_val = i + 1 < argc;
        if (a == "--data" && has_val) o.data_dir = argv[++i];
        else if (a == "--track" && has_val) o.track = argv[++i];
        else if (a == "--shot" && has_val) o.shot = argv[++i];
        else if (a == "--size" && has_val) {
            if (std::sscanf(argv[++i], "%dx%d", &o.width, &o.height) != 2) return usage(argv[0]);
        } else if (a == "--cam" && has_val) {
            float yaw = 0, pitch = 0;
            if (std::sscanf(argv[++i], "%f,%f,%f,%f,%f", &o.cam.pos.x, &o.cam.pos.y, &o.cam.pos.z, &yaw, &pitch) != 5)
                return usage(argv[0]);
            o.cam.yaw = yaw * kDeg;
            o.cam.pitch = pitch * kDeg;
            o.cam.near_z = 16;
            o.have_cam = true;
        } else return usage(argv[0]);
    }

    try {
        const Scene s = load_scene(o);
        const nwr::Camera cam = o.have_cam ? o.cam : default_camera(s);
        if (!o.shot.empty()) {
            nwr::SoftRaster r(o.width, o.height);
            render(s, r, cam);
            if (!write_bmp(o.shot, r)) {
                std::fprintf(stderr, "cannot write %s\n", o.shot.c_str());
                return 1;
            }
            print_camera(cam);
            std::printf("wrote %s\n", o.shot.c_str());
            return 0;
        }
#ifdef NWR_HAVE_SDL3
        return run_window(s, o, cam);
#else
        std::fprintf(stderr, "built without SDL3; use --shot\n");
        return 1;
#endif
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
