#include "soft_raster.hpp"

#include <algorithm>
#include <cmath>

namespace nwr {

SoftRaster::SoftRaster(int width, int height)
    : w_(width), h_(height), color_(static_cast<std::size_t>(width) * height), depth_(color_.size()) {}

void SoftRaster::clear(std::uint32_t argb) {
    std::fill(color_.begin(), color_.end(), argb);
    std::fill(depth_.begin(), depth_.end(), 0.0f);
}

void SoftRaster::begin(const Camera& cam) {
    cam_ = cam;
    const float cp = std::cos(cam.pitch), sp = std::sin(cam.pitch);
    const float cy = std::cos(cam.yaw), sy = std::sin(cam.yaw);
    fwd_[0] = sy * cp;  fwd_[1] = cy * cp;  fwd_[2] = sp;
    right_[0] = cy;     right_[1] = -sy;    right_[2] = 0;
    // up = right x fwd
    up_[0] = right_[1] * fwd_[2] - right_[2] * fwd_[1];
    up_[1] = right_[2] * fwd_[0] - right_[0] * fwd_[2];
    up_[2] = right_[0] * fwd_[1] - right_[1] * fwd_[0];
    focal_ = (h_ * 0.5f) / std::tan(cam.fov_y * 0.5f);
}

void SoftRaster::draw_poly(const RasterVertex* v, int n, const Texture* tex, std::uint32_t flat_argb) {
    // To view space.
    ClipVert in[4];
    for (int i = 0; i < n; ++i) {
        const float dx = v[i].pos.x - cam_.pos.x, dy = v[i].pos.y - cam_.pos.y, dz = v[i].pos.z - cam_.pos.z;
        in[i] = {dx * right_[0] + dy * right_[1] + dz * right_[2], dx * up_[0] + dy * up_[1] + dz * up_[2],
                 dx * fwd_[0] + dy * fwd_[1] + dz * fwd_[2], v[i].u, v[i].v};
    }
    // Clip against the near plane (Sutherland-Hodgman, one plane).
    ClipVert out[5];
    int m = 0;
    for (int i = 0; i < n; ++i) {
        const ClipVert& a = in[i];
        const ClipVert& b = in[(i + 1) % n];
        const bool ain = a.z >= cam_.near_z, bin = b.z >= cam_.near_z;
        if (ain) out[m++] = a;
        if (ain != bin) {
            const float t = (cam_.near_z - a.z) / (b.z - a.z);
            out[m++] = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, cam_.near_z, a.u + (b.u - a.u) * t,
                        a.v + (b.v - a.v) * t};
        }
    }
    for (int i = 1; i + 1 < m; ++i) raster_triangle(out[0], out[i], out[i + 1], tex, flat_argb);
}

void SoftRaster::raster_triangle(const ClipVert& a, const ClipVert& b, const ClipVert& c, const Texture* tex,
                                 std::uint32_t flat_argb) {
    struct S {
        float x, y, iz, uz, vz;
    };
    auto project = [&](const ClipVert& p) {
        const float iz = 1.0f / p.z;
        return S{w_ * 0.5f + p.x * focal_ * iz, h_ * 0.5f - p.y * focal_ * iz, iz, p.u * iz, p.v * iz};
    };
    S p0 = project(a), p1 = project(b), p2 = project(c);
    float area = (p1.x - p0.x) * (p2.y - p0.y) - (p2.x - p0.x) * (p1.y - p0.y);
    if (std::fabs(area) < 1e-6f) return;
    if (area < 0) {  // no culling: the winding convention is not known yet
        std::swap(p1, p2);
        area = -area;
    }
    const int x0 = std::max(0, static_cast<int>(std::floor(std::min({p0.x, p1.x, p2.x}))));
    const int x1 = std::min(w_ - 1, static_cast<int>(std::ceil(std::max({p0.x, p1.x, p2.x}))));
    const int y0 = std::max(0, static_cast<int>(std::floor(std::min({p0.y, p1.y, p2.y}))));
    const int y1 = std::min(h_ - 1, static_cast<int>(std::ceil(std::max({p0.y, p1.y, p2.y}))));
    if (x0 > x1 || y0 > y1) return;
    const float inv_area = 1.0f / area;

    for (int y = y0; y <= y1; ++y) {
        const float py = y + 0.5f;
        for (int x = x0; x <= x1; ++x) {
            const float px = x + 0.5f;
            const float w0 = ((p1.x - px) * (p2.y - py) - (p2.x - px) * (p1.y - py)) * inv_area;
            const float w1 = ((p2.x - px) * (p0.y - py) - (p0.x - px) * (p2.y - py)) * inv_area;
            const float w2 = 1.0f - w0 - w1;
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;
            const float iz = w0 * p0.iz + w1 * p1.iz + w2 * p2.iz;
            const std::size_t idx = static_cast<std::size_t>(y) * w_ + x;
            if (iz <= depth_[idx]) continue;
            std::uint32_t col = flat_argb;
            if (tex && tex->argb) {
                const float z = 1.0f / iz;
                const float u = (w0 * p0.uz + w1 * p1.uz + w2 * p2.uz) * z;
                const float v = (w0 * p0.vz + w1 * p1.vz + w2 * p2.vz) * z;
                int tu = static_cast<int>(std::floor(u)) % tex->width;
                int tv = static_cast<int>(std::floor(v)) % tex->height;
                if (tu < 0) tu += tex->width;
                if (tv < 0) tv += tex->height;
                col = tex->argb[static_cast<std::size_t>(tv) * tex->width + tu];
                if ((col >> 24) == 0) continue;  // binary alpha test
            }
            depth_[idx] = iz;
            color_[idx] = col | 0xFF000000u;
        }
    }
}

}  // namespace nwr
