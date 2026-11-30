#include "ai2d_pipeline.hpp"

#include <algorithm>
#include <cmath>

namespace k230adult {

LetterboxTransform compute_letterbox(int src_w, int src_h, int dst_w, int dst_h) {
    LetterboxTransform xf{};
    xf.src_w = std::max(1, src_w);
    xf.src_h = std::max(1, src_h);
    xf.dst_w = std::max(1, dst_w);
    xf.dst_h = std::max(1, dst_h);

    const float sx = static_cast<float>(xf.dst_w) / static_cast<float>(xf.src_w);
    const float sy = static_cast<float>(xf.dst_h) / static_cast<float>(xf.src_h);
    xf.scale = std::min(sx, sy);

    const int new_w = std::max(1, static_cast<int>(std::lround(xf.src_w * xf.scale)));
    const int new_h = std::max(1, static_cast<int>(std::lround(xf.src_h * xf.scale)));
    const int dw = std::max(0, xf.dst_w - new_w);
    const int dh = std::max(0, xf.dst_h - new_h);

    xf.pad_left   = dw / 2;
    xf.pad_right  = dw - xf.pad_left;
    xf.pad_top    = dh / 2;
    xf.pad_bottom = dh - xf.pad_top;
    return xf;
}

void ai2d_letterbox_rgb_to_nchw_u8(const FrameRGB888& src,
                                   int dst_w, int dst_h,
                                   uint8_t pad_val,
                                   bool bgr_order,
                                   LetterboxTransform& out_xform,
                                   std::vector<uint8_t>& out_nchw) {
    out_xform = compute_letterbox(src.width, src.height, dst_w, dst_h);
    const size_t plane = static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h);
    out_nchw.assign(plane * 3, pad_val);

    const int active_w = dst_w - out_xform.pad_left - out_xform.pad_right;
    const int active_h = dst_h - out_xform.pad_top - out_xform.pad_bottom;
    if (active_w <= 0 || active_h <= 0 || !src.valid()) return;

    uint8_t* c0 = out_nchw.data();
    uint8_t* c1 = out_nchw.data() + plane;
    uint8_t* c2 = out_nchw.data() + plane * 2;

    const float inv_sx = static_cast<float>(src.width) / static_cast<float>(active_w);
    const float inv_sy = static_cast<float>(src.height) / static_cast<float>(active_h);

    for (int y = 0; y < active_h; ++y) {
        const float fy = std::clamp((y + 0.5f) * inv_sy - 0.5f, 0.0f, static_cast<float>(src.height - 1));
        const int y0 = static_cast<int>(fy);
        const int y1 = std::min(y0 + 1, src.height - 1);
        const float wy = fy - y0;

        const uint8_t* row0 = src.data.data() + static_cast<size_t>(y0) * src.width * 3;
        const uint8_t* row1 = src.data.data() + static_cast<size_t>(y1) * src.width * 3;
        const size_t dst_row = static_cast<size_t>(y + out_xform.pad_top) * dst_w + out_xform.pad_left;

        for (int x = 0; x < active_w; ++x) {
            const float fx = std::clamp((x + 0.5f) * inv_sx - 0.5f, 0.0f, static_cast<float>(src.width - 1));
            const int x0 = static_cast<int>(fx);
            const int x1 = std::min(x0 + 1, src.width - 1);
            const float wx = fx - x0;

            const float w00 = (1.0f - wx) * (1.0f - wy);
            const float w10 = wx * (1.0f - wy);
            const float w01 = (1.0f - wx) * wy;
            const float w11 = wx * wy;

            const uint8_t* p00 = row0 + x0 * 3;
            const uint8_t* p10 = row0 + x1 * 3;
            const uint8_t* p01 = row1 + x0 * 3;
            const uint8_t* p11 = row1 + x1 * 3;

            const uint8_t r = static_cast<uint8_t>(std::clamp(
                p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11, 0.0f, 255.0f));
            const uint8_t g = static_cast<uint8_t>(std::clamp(
                p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11, 0.0f, 255.0f));
            const uint8_t b = static_cast<uint8_t>(std::clamp(
                p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11, 0.0f, 255.0f));

            const size_t dst_idx = dst_row + static_cast<size_t>(x);
            if (bgr_order) {
                c0[dst_idx] = b;
                c1[dst_idx] = g;
                c2[dst_idx] = r;
            } else {
                c0[dst_idx] = r;
                c1[dst_idx] = g;
                c2[dst_idx] = b;
            }
        }
    }
}

} // namespace k230adult
