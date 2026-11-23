// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_SW_ACCEL_SW_ACCEL_BLEND_HPP
#define SRC_RENDER_SW_ACCEL_SW_ACCEL_BLEND_HPP

#include "src/graphic/blend_mode_priv.hpp"
#include "src/graphic/color_priv.hpp"

namespace skity {
namespace sw_accel {

// Scalar twin of the coeff kernels' uniform truncating formula
// (s * src_scale) >> 8 + (d * dst_scale) >> 8, where the scales follow the
// kernel table: kOne = 256, kInvSrcA = 256 - sa, kSrcA = sa + 1,
// kInvDstA = 256 - da, kDstA = da + 1, kZero = 0. Modes whose kernel bodies
// already match the scalar formulas exactly (Plus / Modulate / Screen / Dst)
// delegate to PorterDuffBlend.
inline uint32_t CoeffBlendPM(uint32_t s, uint32_t d, BlendMode mode) {
  const uint32_t sa = ColorGetA(s);
  const uint32_t da = ColorGetA(d);
  uint32_t src_scale = 0;
  uint32_t dst_scale = 0;
  switch (mode) {
    case BlendMode::kClear:
      return 0;
    case BlendMode::kSrc:
      return s;
    case BlendMode::kDst:
      return d;
    case BlendMode::kSrcOver:
      src_scale = 256;
      dst_scale = 256 - sa;
      break;
    case BlendMode::kDstOver:
      src_scale = 256 - da;
      dst_scale = 256;
      break;
    case BlendMode::kSrcIn:
      src_scale = da + 1;
      dst_scale = 0;
      break;
    case BlendMode::kDstIn:
      src_scale = 0;
      dst_scale = sa + 1;
      break;
    case BlendMode::kSrcOut:
      src_scale = 256 - da;
      dst_scale = 0;
      break;
    case BlendMode::kDstOut:
      src_scale = 0;
      dst_scale = 256 - sa;
      break;
    case BlendMode::kSrcATop:
      src_scale = da + 1;
      dst_scale = 256 - sa;
      break;
    case BlendMode::kDstATop:
      src_scale = 256 - da;
      dst_scale = sa + 1;
      break;
    case BlendMode::kXor:
      src_scale = 256 - da;
      dst_scale = 256 - sa;
      break;
    default:
      return PorterDuffBlend(s, d, mode);
  }
  return AlphaMulQ(s, src_scale) + AlphaMulQ(d, dst_scale);
}

}  // namespace sw_accel
}  // namespace skity

#endif  // SRC_RENDER_SW_ACCEL_SW_ACCEL_BLEND_HPP
