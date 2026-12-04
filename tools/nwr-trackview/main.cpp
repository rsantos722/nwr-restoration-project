// nwr-trackview: loads one track (.grd + .jpc) and draws it with the spike
// software rasterizer, either in an SDL3 window or to a BMP file.
//
//   nwr-trackview [--data DIR] [--track ATL] [--size 640x480] [--shot out.bmp]
//                 [--cam x,y,z,yaw_deg,pitch_deg]
//                 [--ai] [--ai-scale S] [--cars N] [--car-model NAME]
//                 [--skin FILE] [--car-scale S]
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

#include "formats/ai.hpp"
#include "formats/grd.hpp"
#include "formats/jpeg.hpp"
#include "formats/jpc.hpp"
#include "formats/obj.hpp"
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
    bool ai = false;
    float ai_scale = nwr::kAiToGrdScale;
    int cars = 0;
    std::string car_model = "stock01";
    std::string skin;
    // The supplied car meshes are ~596 units long; 0.5 gives roughly a 200 in
    // NASCAR body in .grd units. The file has no scale field.
    float car_scale = 0.5f;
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

    bool have_ai = false;
    nwr::AiLine ai;

    bool have_car = false;
    nwr::Obj car;
    nwr::Image car_skin;
    nwr::Texture car_texture;
    bool have_car_skin = false;
};

Scene load_scene(const Options& o) {
    Scene s;
    const std::string stem = track_stem(o.track);
    const std::string base = o.data_dir + "/track/" + stem;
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

    if (o.ai || o.cars > 0) {
        const std::string ai_path = o.data_dir + "/ai/" + stem + ".bin";
        s.ai = nwr::parse_ai(nwr::read_file(ai_path));
        s.have_ai = true;
        std::printf("loaded %s: %zu AI points (x %.4f)\n", ai_path.c_str(), s.ai.points.size(), o.ai_scale);
    }
    if (o.cars > 0) {
        const std::string car_path = o.data_dir + "/" + o.car_model + ".obj";
        s.car = nwr::parse_obj(nwr::read_file(car_path));
        s.have_car = true;
        std::printf("loaded %s: %zu vertices, %zu polygons\n", car_path.c_str(), s.car.vertices.size(),
                    s.car.polys.size());
        const std::string skin_path = o.skin.empty() ? o.data_dir + "/carskins/24_dupon.jpg" : o.skin;
        try {
            s.car_skin = nwr::decode_jpeg(nwr::read_file(skin_path));
            s.car_texture = {s.car_skin.width, s.car_skin.height, s.car_skin.argb.data()};
            s.have_car_skin = true;
            std::printf("loaded %s: %dx%d car skin\n", skin_path.c_str(), s.car_skin.width, s.car_skin.height);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "warning: %s: %s (cars drawn flat)\n", skin_path.c_str(), e.what());
        }
    }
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

nwr::Vec3 scaled_ai(const nwr::AiPoint& p, float scale) {
    return {p.f[0] * scale, p.f[1] * scale, p.f[2] * scale};
}

void draw_ai_line(const Scene& s, nwr::SoftRaster& r, float scale) {
    const float half_width = 15.0f;
    const float lift = 4.0f;
    for (std::size_t i = 0; i + 1 < s.ai.points.size(); ++i) {
        nwr::Vec3 a = scaled_ai(s.ai.points[i], scale);
        nwr::Vec3 b = scaled_ai(s.ai.points[i + 1], scale);
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len < 1e-3f) continue;
        const float nx = -dy / len * half_width, ny = dx / len * half_width;
        a.z += lift;
        b.z += lift;
        const nwr::RasterVertex quad[4] = {
            {{a.x + nx, a.y + ny, a.z}, 0, 0},
            {{b.x + nx, b.y + ny, b.z}, 0, 0},
            {{b.x - nx, b.y - ny, b.z}, 0, 0},
            {{a.x - nx, a.y - ny, a.z}, 0, 0},
        };
        r.draw_poly(quad, 4, nullptr, 0xFFFFC400);
    }
}

void draw_cars(const Scene& s, nwr::SoftRaster& r, const Options& o) {
    const std::size_t count = s.ai.points.size();
    if (!s.have_car || count < 2) return;
    const int n = std::min<int>(o.cars, static_cast<int>(count - 1));
    const nwr::Texture* tex = s.have_car_skin ? &s.car_texture : nullptr;
    const float tex_w = s.have_car_skin ? static_cast<float>(s.car_texture.width) / 256.0f : 1.0f;
    const float tex_h = s.have_car_skin ? static_cast<float>(s.car_texture.height) / 256.0f : 1.0f;
    nwr::RasterVertex rv[4];
    for (int c = 0; c < n; ++c) {
        const std::size_t idx = n == 1 ? 0 : static_cast<std::size_t>(c) * (count - 1) / n;
        const nwr::Vec3 p = scaled_ai(s.ai.points[idx], o.ai_scale);
        const nwr::Vec3 q = scaled_ai(s.ai.points[idx + 1], o.ai_scale);
        float dx = q.x - p.x, dy = q.y - p.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len > 1e-3f) {
            dx /= len;
            dy /= len;
        } else {
            dx = 0;
            dy = 1;
        }
        const nwr::Vec3 right{dy, -dx, 0};
        const nwr::Vec3 fwd{dx, dy, 0};
        const nwr::Vec3 origin{p.x, p.y, p.z + 2.0f};
        for (const auto& poly : s.car.polys) {
            for (int k = 0; k < poly.num_verts; ++k) {
                const auto& v = s.car.vertices[poly.vert[k]];
                const float x = v.x * o.car_scale, y = v.y * o.car_scale, z = v.z * o.car_scale;
                rv[k] = {{origin.x + right.x * x + fwd.x * y, origin.y + right.y * x + fwd.y * y,
                          origin.z + z},
                         poly.uv[k][0] * tex_w, poly.uv[k][1] * tex_h};
            }
            r.draw_poly(rv, poly.num_verts, tex, 0xFFB03030);
        }
    }
}

void render(const Scene& s, nwr::SoftRaster& r, const nwr::Camera& cam, const Options& o) {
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
    if (s.have_ai && o.ai) draw_ai_line(s, r, o.ai_scale);
    if (s.have_car && o.cars > 0) draw_cars(s, r, o);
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

        render(s, r, cam, o);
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
                 "          [--ai] [--ai-scale S] [--cars N] [--car-model NAME]\n"
                 "          [--skin FILE] [--car-scale S]\n"
                 "  DIR defaults to $NWR_DATA_DIR, then unpacked/NASCAR/NASCARHiQ/data\n"
                 "  tracks: ATL BRI DAR LAS MAR PHO POC SEA TAL WAT\n"
                 "  --ai draws ai/<track>.bin; --ai-scale defaults to 0.6667 (empirical .grd scale)\n"
                 "  --cars N places N static cars on the AI line (implies loading the AI file)\n"
                 "  --car-model defaults to stock01; --skin defaults to DIR/carskins/24_dupon.jpg\n"
                 "  --car-scale defaults to 0.5\n",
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
        else if (a == "--ai") o.ai = true;
        else if (a == "--ai-scale" && has_val) {
            if (std::sscanf(argv[++i], "%f", &o.ai_scale) != 1 || !std::isfinite(o.ai_scale) || o.ai_scale <= 0)
                return usage(argv[0]);
        } else if (a == "--cars" && has_val) {
            if (std::sscanf(argv[++i], "%d", &o.cars) != 1 || o.cars <= 0) return usage(argv[0]);
        } else if (a == "--car-model" && has_val) o.car_model = argv[++i];
        else if (a == "--skin" && has_val) o.skin = argv[++i];
        else if (a == "--car-scale" && has_val) {
            if (std::sscanf(argv[++i], "%f", &o.car_scale) != 1 || !std::isfinite(o.car_scale) || o.car_scale <= 0)
                return usage(argv[0]);
        } else if (a == "--size" && has_val) {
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
            render(s, r, cam, o);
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
