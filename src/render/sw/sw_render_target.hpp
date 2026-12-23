// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_SW_SW_RENDER_TARGET_HPP
#define SRC_RENDER_SW_SW_RENDER_TARGET_HPP

#include <skity/graphic/bitmap.hpp>
#include <skity/graphic/blend_mode.hpp>
#include <skity/macros.hpp>

namespace skity {

class SWRenderTarget {
 public:
  explicit SWRenderTarget(Bitmap* bitmap)
      : bitmap_(bitmap),
        pixel_addr_(bitmap && !bitmap->read_only_ ? bitmap->GetPixelAddr()
                                                  : nullptr) {}

  // blend pixel with premultiplied color
  void BlendPixel(uint32_t x, uint32_t y, Color color,
                  BlendMode blend = BlendMode::kDefault,
                  uint8_t coverage = 255);

  void BlendPixel(uint32_t x, uint32_t y, Color4f color,
                  BlendMode blend = BlendMode::kDefault);

  void BlendPixelH(uint32_t x, uint32_t y, const PMColor* pm_colors,
                   uint32_t len, BlendMode blend = BlendMode::kDefault,
                   uint8_t coverage = 255);

  void BlendPixelH(uint32_t x, uint32_t y, PMColor pm_color, uint32_t len,
                   BlendMode blend = BlendMode::kDefault,
                   uint8_t coverage = 255);

 private:
  bool FastBlend(uint32_t x, uint32_t y, Color color, BlendMode blend);

  // True when a row can blend straight against the pixel buffer (premul
  // ColorType::kRGBA, in bounds); the per-pixel path stays for everything
  // else (unpremul or non-RGBA surfaces, rows that leave the surface).
  bool BlendRowDirect(uint32_t x, uint32_t y, uint32_t len) const;

  // One pixel of that row lane: BlendPixel's shortcut and formula applied to
  // an already resolved destination word.
  void BlendPixelDirect(uint32_t* dst, uint32_t x, uint32_t y, PMColor src,
                        BlendMode blend, uint8_t coverage);

#if !defined(SKITY_SW_ACCEL) && \
    (defined(SKITY_ARM_NEON) || defined(SKITY_X86_SSE2))
  uint32_t* GetBlendDestination(uint32_t x, uint32_t y, uint32_t len,
                                BlendMode blend) const;
#endif

  Bitmap* bitmap_;
  uint8_t* pixel_addr_;
};

// Scalar glyph-mask blend: one coverage byte per pixel applied through the
// chain BlendPixel uses for a solid fill - ApplyCoverage(PorterDuffBlend(src,
// dst, blend), dst, coverage) - so text and shapes of one color round
// identically; a zero mask byte leaves the destination untouched. Supports
// every blend mode and is the reference the accelerated BlendMaskRect must
// match bit-exactly. The rect is clipped to the surface, and the surface
// must be premul ColorType::kRGBA (the caller gates eligibility).
void BlendGlyphMaskRect(const uint8_t* mask, size_t mask_stride, int32_t x,
                        int32_t y, int32_t width, int32_t height,
                        uint8_t* dst_base, size_t row_bytes, int32_t dst_width,
                        int32_t dst_height, PMColor src_pm, BlendMode blend);

}  // namespace skity

#endif  // SRC_RENDER_SW_SW_RENDER_TARGET_HPP
