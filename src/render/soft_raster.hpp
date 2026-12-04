// Minimal software rasterizer for the track viewer spike. It is not a model of
// the original renderer; it only proves the geometry and texture mapping are
// understood. Perspective-correct texturing, z-buffer, binary alpha test.
#pragma once

#include <cstdint>
#include <vector>

namespace nwr {

struct Texture {
    int width = 0, height = 0;
    const std::uint32_t* argb = nullptr;  // 0xAARRGGBB, alpha 0 = transparent
};

struct Vec3 {
    float x, y, z;
};

struct RasterVertex {
    Vec3 pos;  // world space, z up
    float u, v;  // texel coordinates
};

struct Camera {
    Vec3 pos{0, 0, 0};
    float yaw = 0;    // radians, 0 looks along +y
    float pitch = 0;  // radians, positive looks up
    float fov_y = 1.0f;
    float near_z = 8.0f;
};

class SoftRaster {
public:
    SoftRaster(int width, int height);

    void clear(std::uint32_t argb);
    void begin(const Camera& cam);
    // Draws a convex polygon (3 or 4 vertices) with an optional texture.
    void draw_poly(const RasterVertex* v, int n, const Texture* tex, std::uint32_t flat_argb);

    int width() const { return w_; }
    int height() const { return h_; }
    const std::uint32_t* pixels() const { return color_.data(); }

private:
    struct ClipVert {
        float x, y, z, u, v;  // view space
    };
    void raster_triangle(const ClipVert& a, const ClipVert& b, const ClipVert& c, const Texture* tex,
                         std::uint32_t flat_argb);

    int w_, h_;
    std::vector<std::uint32_t> color_;
    std::vector<float> depth_;  // stores 1/z; larger is closer
    Camera cam_{};
    float fwd_[3]{}, right_[3]{}, up_[3]{};
    float focal_ = 1;
};

}  // namespace nwr
