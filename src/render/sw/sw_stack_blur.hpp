// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_SW_SW_STACK_BLUR_HPP
#define SRC_RENDER_SW_SW_STACK_BLUR_HPP

#include <skity/graphic/color.hpp>

#include "src/render/sw/sw_filter_context.hpp"

namespace skity {

class Bitmap;

// The fixed-point scale and shift a StackBlur pass of the given radius
// (0..254) turns a channel sum into a byte with: byte = (sum * mul) >> shr.
int32_t StackBlurMulSum(int32_t radius);
int32_t StackBlurShrSum(int32_t radius);

// My implement about
// Mario Kingemann's StackBlur
// http://underdestruction.com/2004/02/25/stackblur-2004/
//
// The blur is separable: the horizontal pass runs with radius_x and the
// vertical pass with radius_y, so anisotropic kernels (e.g. a 10x5 blur)
// stay anisotropic instead of folding to max(radius_x, radius_y).
class SWStackBlur final {
 public:
  SWStackBlur(Bitmap* src, Bitmap* dst, int32_t blur_radius);

  SWStackBlur(Bitmap* src, Bitmap* dst, int32_t blur_radius_x,
              int32_t blur_radius_y);

  ~SWStackBlur() = default;

  // Blurs src into dst. The context picks the accelerated or the scalar
  // passes; both give the same bytes.
  void Blur(const SWFilterContext& ctx);

 private:
  // The pass with radius <= 1 is the identity, but the horizontal one must
  // still copy the source into dst so the vertical pass (and the caller)
  // sees the unmodified rows.
  void CopySourceToDst();

  void BlurHorizontal(int32_t radius);
  void BlurVertical(int32_t radius);

 private:
  Bitmap* src_;
  Bitmap* dst_;
  int32_t blur_radius_x_;
  int32_t blur_radius_y_;
};

}  // namespace skity

#endif  // SRC_RENDER_SW_SW_STACK_BLUR_HPP
