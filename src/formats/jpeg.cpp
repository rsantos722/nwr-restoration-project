#include "jpeg.hpp"

#ifdef NWR_HAVE_JPEG
#include <csetjmp>
#include <cstdio>
#include <memory>
#include <jpeglib.h>
#endif

namespace nwr {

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

Image decode_jpeg(const std::uint8_t* data, std::size_t size) {
    // Keep modified state on the heap so it remains valid after libjpeg longjmp.
    struct State {
        jpeg_decompress_struct cinfo{};
        JpegErr err{};
        std::vector<std::uint8_t> rgb;
        ~State() { jpeg_destroy_decompress(&cinfo); }
    };
    const auto state = std::make_unique<State>();
    auto& cinfo = state->cinfo;
    auto& err = state->err;
    auto& rgb = state->rgb;
    cinfo.err = jpeg_std_error(&err.mgr);
    err.mgr.error_exit = on_jpeg_error;
    if (setjmp(err.jump)) {
        throw FormatError("jpeg: decode failed");
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, data, static_cast<unsigned long>(size));
    jpeg_read_header(&cinfo, TRUE);
    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);
    rgb.resize(static_cast<std::size_t>(cinfo.output_width) * cinfo.output_height * 3);
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = rgb.data() + static_cast<std::size_t>(cinfo.output_scanline) * cinfo.output_width * 3;
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_decompress(&cinfo);

    Image img;
    img.width = static_cast<int>(cinfo.output_width);
    img.height = static_cast<int>(cinfo.output_height);
    const std::size_t n = static_cast<std::size_t>(img.width) * img.height;
    img.argb.resize(n);
    for (std::size_t i = 0; i < n; ++i)
        img.argb[i] = 0xFF000000u | (rgb[3 * i] << 16) | (rgb[3 * i + 1] << 8) | rgb[3 * i + 2];
    return img;
}
#else
Image decode_jpeg(const std::uint8_t*, std::size_t) {
    throw FormatError("built without JPEG support");
}
#endif

}  // namespace nwr
