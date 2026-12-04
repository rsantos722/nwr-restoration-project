#include "jpc.hpp"

#include <cstdio>

#ifdef NWR_HAVE_JPEG
#include <jpeglib.h>
#include <csetjmp>
#endif

namespace nwr {

namespace {

constexpr std::size_t kEntrySize = 12;

// Walks JPEG markers from SOI to EOI. Returns the size including EOI, and
// fills in SOF0 dimensions. Entropy-coded data is skipped by scanning for a
// marker that is not a stuffed 0xFF00 or a restart marker.
std::size_t scan_jpeg(const Bytes& b, std::size_t start, std::size_t limit, JpcEntry& e) {
    require(start + 4 <= limit && b[start] == 0xFF && b[start + 1] == 0xD8, "jpc: missing JPEG SOI");
    std::size_t p = start + 2;
    while (p + 2 <= limit) {
        require(b[p] == 0xFF, "jpc: bad JPEG marker");
        const std::uint8_t m = b[p + 1];
        if (m == 0xD9) return p + 2 - start;
        require(p + 4 <= limit, "jpc: truncated JPEG segment");
        const std::size_t len = (b[p + 2] << 8) | b[p + 3];
        if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            require(p + 9 < limit, "jpc: truncated SOF");
            e.height = static_cast<std::uint16_t>((b[p + 5] << 8) | b[p + 6]);
            e.width = static_cast<std::uint16_t>((b[p + 7] << 8) | b[p + 8]);
            e.components = b[p + 9];
        }
        p += 2 + len;
        if (m == 0xDA) {  // start of scan: skip entropy-coded segment
            while (p + 1 < limit) {
                if (b[p] == 0xFF && b[p + 1] != 0x00 && !(b[p + 1] >= 0xD0 && b[p + 1] <= 0xD7)) break;
                ++p;
            }
        }
    }
    throw FormatError("jpc: JPEG without EOI");
}

}  // namespace

Jpc parse_jpc(const Bytes& b) {
    require(b.size() >= 8, "jpc: file too small");
    const std::uint32_t count = rd_u32(b, 0);
    const std::uint32_t table = rd_u32(b, 4);
    require(table <= b.size() && table + count * kEntrySize <= b.size(), "jpc: bad mask table offset");

    Jpc j;
    std::size_t p = 8;
    for (std::uint32_t i = 0; i < count; ++i) {
        JpcEntry e;
        e.jpeg_offset = static_cast<std::uint32_t>(p);
        e.jpeg_size = static_cast<std::uint32_t>(scan_jpeg(b, p, table, e));
        p += e.jpeg_size;

        const std::size_t t = table + i * kEntrySize;
        e.mask_size = rd_u32(b, t);
        e.mask_flags = rd_u32(b, t + 8);
        if (e.mask_size) {
            e.mask_offset = table + rd_u32(b, t + 4);
            require(e.mask_offset + e.mask_size <= b.size(), "jpc: mask out of range");
        }
        j.entries.push_back(e);
    }
    require(p == table, "jpc: JPEG data does not end at mask table");
    return j;
}

std::vector<std::uint8_t> decode_mask(const std::uint8_t* runs, std::size_t n, std::size_t pixel_count) {
    std::vector<std::uint8_t> out;
    out.reserve(pixel_count);
    bool opaque = false;
    for (std::size_t i = 0; i < n; ++i) {
        out.insert(out.end(), runs[i], opaque ? 0xFF : 0x00);
        opaque = !opaque;
    }
    require(out.size() == pixel_count, "jpc: mask runs do not cover image");
    return out;
}

#ifdef NWR_HAVE_JPEG
namespace {
struct JpegErr {
    jpeg_error_mgr mgr;
    std::jmp_buf jump;
};
void on_jpeg_error(j_common_ptr c) {
    std::longjmp(reinterpret_cast<JpegErr*>(c->err)->jump, 1);
}
}  // namespace

Image decode_jpc_entry(const Bytes& b, const JpcEntry& e) {
    Image img;
    jpeg_decompress_struct cinfo{};
    JpegErr err{};
    cinfo.err = jpeg_std_error(&err.mgr);
    err.mgr.error_exit = on_jpeg_error;
    std::vector<std::uint8_t> rgb;
    if (setjmp(err.jump)) {
        jpeg_destroy_decompress(&cinfo);
        throw FormatError("jpc: JPEG decode failed");
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, b.data() + e.jpeg_offset, e.jpeg_size);
    jpeg_read_header(&cinfo, TRUE);
    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);
    img.width = static_cast<int>(cinfo.output_width);
    img.height = static_cast<int>(cinfo.output_height);
    rgb.resize(static_cast<std::size_t>(img.width) * img.height * 3);
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = rgb.data() + static_cast<std::size_t>(cinfo.output_scanline) * img.width * 3;
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);

    const std::size_t n = static_cast<std::size_t>(img.width) * img.height;
    std::vector<std::uint8_t> alpha;
    if (e.mask_size) alpha = decode_mask(b.data() + e.mask_offset, e.mask_size, n);
    img.argb.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t a = alpha.empty() ? 0xFF : alpha[i];
        img.argb[i] = (a << 24) | (rgb[3 * i] << 16) | (rgb[3 * i + 1] << 8) | rgb[3 * i + 2];
    }
    return img;
}
#else
Image decode_jpc_entry(const Bytes&, const JpcEntry&) {
    throw FormatError("built without JPEG support");
}
#endif

}  // namespace nwr
