#pragma once

#include "../hal/hal_k230.hpp"
#include <cstdint>
#include <vector>

namespace k230adult {

// Compute aspect-preserving letterbox transform matching K230 AI2D hardware padding
LetterboxTransform compute_letterbox(int src_w, int src_h, int dst_w, int dst_h);

// Bilinear letterbox resize + constant pad + RGB->NCHW uint8 planar conversion
// (bit-exact reference matching K230 AI2D hardware preprocessor)
void ai2d_letterbox_rgb_to_nchw_u8(const FrameRGB888& src,
                                   int dst_w, int dst_h,
                                   uint8_t pad_val,
                                   bool bgr_order,
                                   LetterboxTransform& out_xform,
                                   std::vector<uint8_t>& out_nchw);

} // namespace k230adult
