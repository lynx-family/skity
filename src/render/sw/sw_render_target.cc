// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/sw/sw_render_target.hpp"

#include <algorithm>

#include "src/graphic/blend_mode_priv.hpp"
#include "src/graphic/color_priv.hpp"

namespace skity {

static bool IsOpaquePixel(const Pixmap& pixmap, const uint8_t* pixels,
                          uint32_t x, uint32_t y) {
  const uint8_t* row = pixels + y * pixmap.RowBytes();
  switch (pixmap.GetColorType()) {
    case ColorType::kRGBA:
    case ColorType::kBGRA:
      return row[static_cast<size_t>(x) * 4 + 3] == 255;
    case ColorType::kA8:
      return row[x] == 255;
    case ColorType::kRGB565:
      return true;
    default:
      return false;
  }
}

void SWRenderTarget::BlendPixel(uint32_t x, uint32_t y, Color src,
                                BlendMode blend, uint8_t coverage) {
  if (!pixel_addr_ || coverage == 0) {
    return;
  }

  if (x >= bitmap_->Width() || y >= bitmap_->Height()) {
    return;
  }

  if (blend == BlendMode::kDstOver &&
      IsOpaquePixel(*bitmap_->GetPixmap(), pixel_addr_, x, y)) {
    return;
  }
  if (coverage == 255 && FastBlend(x, y, src, blend)) {
    return;
  }
  const bool unpremul = bitmap_->GetAlphaType() == kUnpremul_AlphaType;
  Color dst = bitmap_->GetPixel(x, y);
  PMColor dst_pm = unpremul ? ColorToPMColor(dst) : dst;
  PMColor result =
      ApplyCoverage(PorterDuffBlend(src, dst_pm, blend), dst_pm, coverage);
  // A round trip through premultiplied color can lose straight RGB precision.
  if (result == dst_pm) {
    return;
  }
  if (unpremul && result != Color_TRANSPARENT) {
    // Erasing scales the destination alpha and preserves its straight RGB.
    if (blend == BlendMode::kClear || blend == BlendMode::kDstIn ||
        blend == BlendMode::kDstOut) {
      result = ColorSetA(dst, ColorGetA(result));
    } else {
      result = PMColorToColor(result);
    }
  }
  bitmap_->SetPixel(x, y, result);
}

void SWRenderTarget::BlendPixel(uint32_t x, uint32_t y, Color4f color,
                                BlendMode blend) {
  this->BlendPixel(x, y, Color4fToColor(color), blend);
}

// Horizontal blending is deliberately scalar on every architecture. The
// SIMD row blenders (#615-era NEON / SSE2) differed from the scalar
// PorterDuffBlend chain by +/-1 on a fraction of (sa, d) combinations,
// which made arm and x86 legacy output disagree and the SIMD accelerator
// - anchored to the scalar semantics - differ from the unaccelerated path
// on the same machine. Unifying on the scalar formula makes all three
// bit-identical for coeff modes; the accelerated path is the fast lane,
// this one only has to agree with it.
void SWRenderTarget::BlendPixelH(uint32_t x, uint32_t y,
                                 const PMColor* pm_colors, uint32_t len,
                                 BlendMode blend, uint8_t coverage) {
#if !defined(SKITY_SW_ACCEL) && \
    (defined(SKITY_ARM_NEON) || defined(SKITY_X86_SSE2))
  if (auto* dst = GetBlendDestination(x, y, len, blend)) {
    PorterDuffBlendRow(pm_colors, dst, len, blend, bitmap_->GetColorType(),
                       coverage);
    return;
  }
#endif

  if (BlendRowDirect(x, y, len)) {
    if (coverage == 0) {
      return;
    }
    uint32_t* dst32 = reinterpret_cast<uint32_t*>(
        pixel_addr_ + static_cast<size_t>(y) * bitmap_->RowBytes() +
        static_cast<size_t>(x) * 4);
    for (uint32_t i = 0; i < len; i++) {
      BlendPixelDirect(dst32 + i, x + i, y, pm_colors[i], blend, coverage);
    }
    return;
  }

  for (uint32_t i = 0; i < len; i++) {
    BlendPixel(x + i, y, pm_colors[i], blend, coverage);
  }
}

void SWRenderTarget::BlendPixelH(uint32_t x, uint32_t y, PMColor pm_color,
                                 uint32_t len, BlendMode blend,
                                 uint8_t coverage) {
#if !defined(SKITY_SW_ACCEL) && \
    (defined(SKITY_ARM_NEON) || defined(SKITY_X86_SSE2))
  if (auto* dst = GetBlendDestination(x, y, len, blend)) {
    PorterDuffBlendRow(pm_color, dst, len, blend, bitmap_->GetColorType(),
                       coverage);
    return;
  }
#endif

  if (BlendRowDirect(x, y, len)) {
    if (coverage == 0) {
      return;
    }
    uint32_t* dst32 = reinterpret_cast<uint32_t*>(
        pixel_addr_ + static_cast<size_t>(y) * bitmap_->RowBytes() +
        static_cast<size_t>(x) * 4);
    for (uint32_t i = 0; i < len; i++) {
      BlendPixelDirect(dst32 + i, x + i, y, pm_color, blend, coverage);
    }
    return;
  }

  for (uint32_t i = 0; i < len; i++) {
    BlendPixel(x + i, y, pm_color, blend, coverage);
  }
}

// Premul ColorType::kRGBA rows blend straight against the pixel buffer: the
// brush has already clamped its spans, so the per-pixel GetPixel/SetPixel and
// bounds machinery only remains for the formats this lane cannot serve
// (unpremul or non-RGBA surfaces, rows that leave the surface).
bool SWRenderTarget::BlendRowDirect(uint32_t x, uint32_t y,
                                    uint32_t len) const {
  return pixel_addr_ != nullptr && len != 0 &&
         bitmap_->GetColorType() == ColorType::kRGBA &&
         bitmap_->GetAlphaType() == kPremul_AlphaType &&
         y < bitmap_->Height() && x < bitmap_->Width() &&
         len <= bitmap_->Width() - x &&
         // Rows in a caller-supplied pixmap may have unaligned padding.
         (reinterpret_cast<uintptr_t>(pixel_addr_) +
          static_cast<size_t>(y) * bitmap_->RowBytes()) %
                 alignof(uint32_t) ==
             0;
}

void SWRenderTarget::BlendPixelDirect(uint32_t* dst, uint32_t x, uint32_t y,
                                      PMColor src, BlendMode blend,
                                      uint8_t coverage) {
  // The chain BlendPixel applies on a premul surface. FastBlend keeps writing
  // through SetPixel, which stores its shortcuts verbatim.
  if (coverage == 255 && FastBlend(x, y, src, blend)) {
    return;
  }
  const PMColor dst_pm = PMColorSwapRB(*dst);
  const PMColor result =
      ApplyCoverage(PorterDuffBlend(src, dst_pm, blend), dst_pm, coverage);
  if (result != dst_pm) {
    *dst = PMColorSwapRB(result);
  }
}

#if !defined(SKITY_SW_ACCEL) && \
    (defined(SKITY_ARM_NEON) || defined(SKITY_X86_SSE2))
uint32_t* SWRenderTarget::GetBlendDestination(uint32_t x, uint32_t y,
                                              uint32_t len,
                                              BlendMode blend) const {
  if (!pixel_addr_ || IsAdvancedBlendMode(blend) ||
      (bitmap_->GetColorType() != ColorType::kRGBA &&
       bitmap_->GetColorType() != ColorType::kBGRA) ||
      bitmap_->GetAlphaType() != kPremul_AlphaType) {
    return nullptr;
  }
  auto* dst = bitmap_->GetPixmap()->WritableAddr8(x, y);
  // Rows in a caller-supplied pixmap may have unaligned padding.
  if (!dst || len > bitmap_->Width() - x ||
      reinterpret_cast<uintptr_t>(dst) % alignof(uint32_t) != 0) {
    return nullptr;
  }
  return reinterpret_cast<uint32_t*>(dst);
}
#endif

bool SWRenderTarget::FastBlend(uint32_t x, uint32_t y, Color color,
                               BlendMode blend) {
  const auto alpha = ColorGetA(color);
  if (blend == BlendMode::kClear ||
      (blend == BlendMode::kDstIn && alpha == 0) ||
      (blend == BlendMode::kDstOut && alpha == 255)) {
    bitmap_->SetPixel(x, y, Color_TRANSPARENT);
    return true;
  }
  if (blend == BlendMode::kSrc ||
      (blend == BlendMode::kSrcOver && alpha == 255)) {
    bitmap_->SetPixel(
        x, y,
        alpha != 255 && bitmap_->GetAlphaType() == kUnpremul_AlphaType
            ? PMColorToColor(color)
            : color);
    return true;
  }
  return blend == BlendMode::kDst ||
         (blend == BlendMode::kSrcOver && alpha == 0) ||
         (blend == BlendMode::kDstIn && alpha == 255) ||
         (blend == BlendMode::kDstOut && alpha == 0);
}

void BlendGlyphMaskRect(const uint8_t* mask, size_t mask_stride, int32_t x,
                        int32_t y, int32_t width, int32_t height,
                        uint8_t* dst_base, size_t row_bytes, int32_t dst_width,
                        int32_t dst_height, PMColor src_pm, BlendMode blend) {
  if (mask == nullptr || dst_base == nullptr || width <= 0 || height <= 0) {
    return;
  }
  // Clip to the destination surface, shifting the mask pointer along - the
  // same bounds handling the accelerated BlendMaskRect applies.
  const int32_t x0 = std::max(x, 0);
  const int32_t y0 = std::max(y, 0);
  const int32_t x1 = std::min(x + width, dst_width);
  const int32_t y1 = std::min(y + height, dst_height);
  if (x0 >= x1 || y0 >= y1) {
    return;
  }
  mask +=
      static_cast<size_t>(y0 - y) * mask_stride + static_cast<size_t>(x0 - x);
  const size_t count = static_cast<size_t>(x1 - x0);
  for (int32_t row = y0; row < y1; row++) {
    uint32_t* dst32 = reinterpret_cast<uint32_t*>(
        dst_base + static_cast<size_t>(row) * row_bytes +
        static_cast<size_t>(x0) * 4);
    const uint8_t* mask_row =
        mask + static_cast<size_t>(row - y0) * mask_stride;
    for (size_t i = 0; i < count; i++) {
      const uint8_t coverage = mask_row[i];
      if (coverage == 0) {
        continue;
      }
      const uint32_t dst_pm = PMColorSwapRB(dst32[i]);
      const uint32_t result = ApplyCoverage(
          PorterDuffBlend(src_pm, dst_pm, blend), dst_pm, coverage);
      if (result != dst_pm) {
        dst32[i] = PMColorSwapRB(result);
      }
    }
  }
}

}  // namespace skity
