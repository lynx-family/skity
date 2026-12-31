// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// Multi-target entry for the SW accelerator. foreach_target.h re-includes
// the kernel body once per enabled SIMD target; the direct include after it
// compiles the static (baseline) target and finalizes the dispatch table.

#undef HWY_TARGET_INCLUDE
#define HWY_TARGET_INCLUDE "src/render/sw/accel/sw_accel_kernels.cc"
#include "src/render/sw/accel/sw_accel.hpp"

#include <hwy/foreach_target.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <vector>

#include "src/graphic/blend_mode_priv.hpp"
#include "src/graphic/color_priv.hpp"
#include "src/render/sw/accel/sw_accel_blend.hpp"
#include "src/render/sw/accel/sw_accel_kernels.cc"
#include "src/render/sw/sw_stack_blur.hpp"

namespace skity {
namespace sw_accel {

HWY_EXPORT(SolidRunClearKernel);
HWY_EXPORT(SolidRunSrcKernel);
HWY_EXPORT(SolidRunDstKernel);
HWY_EXPORT(SolidRunSrcOverKernel);
HWY_EXPORT(SolidRunSrcOverCoverKernel);
HWY_EXPORT(SolidRunDstOverKernel);
HWY_EXPORT(SolidRunSrcInKernel);
HWY_EXPORT(SolidRunDstInKernel);
HWY_EXPORT(SolidRunSrcOutKernel);
HWY_EXPORT(SolidRunDstOutKernel);
HWY_EXPORT(SolidRunSrcATopKernel);
HWY_EXPORT(SolidRunDstATopKernel);
HWY_EXPORT(SolidRunXorKernel);
HWY_EXPORT(SolidRunPlusKernel);
HWY_EXPORT(SolidRunModulateKernel);
HWY_EXPORT(SolidRunScreenKernel);
HWY_EXPORT(SolidRunOverlayKernel);
HWY_EXPORT(SolidRunDarkenKernel);
HWY_EXPORT(SolidRunLightenKernel);
HWY_EXPORT(SolidRunColorDodgeKernel);
HWY_EXPORT(SolidRunColorBurnKernel);
HWY_EXPORT(SolidRunHardLightKernel);
HWY_EXPORT(SolidRunSoftLightKernel);
HWY_EXPORT(SolidRunDifferenceKernel);
HWY_EXPORT(SolidRunExclusionKernel);
HWY_EXPORT(SolidRunMultiplyKernel);
HWY_EXPORT(SolidRunHueKernel);
HWY_EXPORT(SolidRunSaturationKernel);
HWY_EXPORT(SolidRunColorKernel);
HWY_EXPORT(SolidRunLuminosityKernel);
HWY_EXPORT(ApplyCoverRunKernel);
HWY_EXPORT(VariableRunSrcOverKernel);
HWY_EXPORT(VariableRunSrcOverCoverKernel);

HWY_EXPORT(GradientRunLinearSrcKernel);
HWY_EXPORT(GradientRunRadialSrcKernel);
HWY_EXPORT(GradientRunSweepSrcKernel);
HWY_EXPORT(GradientRunConicalGeneralSrcKernel);
HWY_EXPORT(GradientRunConicalRadialSrcKernel);
HWY_EXPORT(GradientRunConicalStripSrcKernel);
HWY_EXPORT(GradientRunLinearSrcOverKernel);
HWY_EXPORT(GradientRunRadialSrcOverKernel);
HWY_EXPORT(GradientRunSweepSrcOverKernel);
HWY_EXPORT(GradientRunConicalGeneralSrcOverKernel);
HWY_EXPORT(GradientRunConicalRadialSrcOverKernel);
HWY_EXPORT(GradientRunConicalStripSrcOverKernel);

HWY_EXPORT(VariableRunDstOverKernel);
HWY_EXPORT(VariableRunSrcInKernel);
HWY_EXPORT(VariableRunDstInKernel);
HWY_EXPORT(VariableRunSrcOutKernel);
HWY_EXPORT(VariableRunDstOutKernel);
HWY_EXPORT(VariableRunSrcATopKernel);
HWY_EXPORT(VariableRunDstATopKernel);
HWY_EXPORT(VariableRunXorKernel);
HWY_EXPORT(VariableRunPlusKernel);
HWY_EXPORT(VariableRunModulateKernel);
HWY_EXPORT(VariableRunScreenKernel);
HWY_EXPORT(VariableRunOverlayKernel);
HWY_EXPORT(VariableRunDarkenKernel);
HWY_EXPORT(VariableRunLightenKernel);
HWY_EXPORT(VariableRunColorDodgeKernel);
HWY_EXPORT(VariableRunColorBurnKernel);
HWY_EXPORT(VariableRunHardLightKernel);
HWY_EXPORT(VariableRunSoftLightKernel);
HWY_EXPORT(VariableRunDifferenceKernel);
HWY_EXPORT(VariableRunExclusionKernel);
HWY_EXPORT(VariableRunMultiplyKernel);

HWY_EXPORT(ImageRunNearestSrcKernel);
HWY_EXPORT(ImageRunLinearSrcKernel);
HWY_EXPORT(ImageRunNearestSrcOverKernel);
HWY_EXPORT(ImageRunLinearSrcOverKernel);
HWY_EXPORT(PrepareBlitRowKernel);
HWY_EXPORT(MaskRunSrcKernel);
HWY_EXPORT(MaskRunSrcOverKernel);
HWY_EXPORT(ApplyMaskRunKernel);
HWY_EXPORT(StackBlurHorizontalKernel);
HWY_EXPORT(StackBlurVerticalKernel);
HWY_EXPORT(TintShadowRowKernel);
HWY_EXPORT(MorphHorizontalKernel);
HWY_EXPORT(MorphVerticalKernel);
HWY_EXPORT(MatrixColorFilterRowKernel);
HWY_EXPORT(GammaColorFilterRowKernel);
HWY_EXPORT(MaskStyleKernel);

namespace {

using RunKernelFn = void (*)(uint8_t*, size_t, uint32_t);

// kSrcOver at partial span coverage: blend, then interpolate with dst.
using CoverKernelFn = void (*)(uint8_t*, size_t, uint32_t, uint32_t);

// dst = lerp(dst, blended, cover) for the staged partial-coverage path.
using ApplyCoverFn = void (*)(uint8_t*, const uint8_t*, size_t, uint32_t);

// dst = lerp(dst, blended, mask[i]) for the staged path under a glyph mask.
using ApplyMaskFn = void (*)(uint8_t*, const uint8_t*, const uint8_t*, size_t);

// Pixels per staged row chunk (the solid and gradient paths blend partial
// rows and fetched rows through stack buffers of this size).
constexpr int32_t kStagedChunk = 512;

// The modes whose full-coverage kernel is the brush's formula word for word
// (the startup check verifies it). Their partial spans can blend a staged
// copy of the row through the kernel and interpolate it with the row - the
// brush's own chain, in SIMD. The coeff modes that truncate, kColorDodge and
// kColorBurn (their division rounds a hair off the scalar float chain on
// rare inputs), and kSoftLight with its approximate Sqrt, run the brush's
// chain per pixel instead; kSrcOver has a fused cover kernel.
bool StagedAtEdges(BlendMode mode) {
  switch (mode) {
    case BlendMode::kDstOver:
    case BlendMode::kSrcIn:
    case BlendMode::kDstIn:
    case BlendMode::kSrcOut:
    case BlendMode::kDstOut:
    case BlendMode::kSrcATop:
    case BlendMode::kDstATop:
    case BlendMode::kXor:
    case BlendMode::kColorDodge:
    case BlendMode::kColorBurn:
    case BlendMode::kSoftLight:
    case BlendMode::kSrcOver:
      return false;
    default:
      return true;
  }
}

using GradientKernelFn = void (*)(uint8_t*, const GradientParams*, int32_t,
                                  int32_t, size_t, uint32_t);

// The fused kSrc / kSrcOver kernel of a gradient type, or null. The staged
// modes fetch their rows with the kSrc kernel of the same name.
GradientKernelFn SelectGradientKernel(const GradientParams& params,
                                      BlendMode mode) {
  const bool src = mode == BlendMode::kSrc;
  if (!src && mode != BlendMode::kSrcOver) {
    return nullptr;
  }
  switch (params.type) {
    case 0:  // linear
      return src ? HWY_DYNAMIC_DISPATCH(GradientRunLinearSrcKernel)
                 : HWY_DYNAMIC_DISPATCH(GradientRunLinearSrcOverKernel);
    case 1:  // radial
      return src ? HWY_DYNAMIC_DISPATCH(GradientRunRadialSrcKernel)
                 : HWY_DYNAMIC_DISPATCH(GradientRunRadialSrcOverKernel);
    case 2:  // sweep
      return src ? HWY_DYNAMIC_DISPATCH(GradientRunSweepSrcKernel)
                 : HWY_DYNAMIC_DISPATCH(GradientRunSweepSrcOverKernel);
    case 3:  // conical, general
      return src ? HWY_DYNAMIC_DISPATCH(GradientRunConicalGeneralSrcKernel)
                 : HWY_DYNAMIC_DISPATCH(GradientRunConicalGeneralSrcOverKernel);
    case 4:  // conical, concentric circles
      return src ? HWY_DYNAMIC_DISPATCH(GradientRunConicalRadialSrcKernel)
                 : HWY_DYNAMIC_DISPATCH(GradientRunConicalRadialSrcOverKernel);
    case 5:  // conical, equal radii
      return src ? HWY_DYNAMIC_DISPATCH(GradientRunConicalStripSrcKernel)
                 : HWY_DYNAMIC_DISPATCH(GradientRunConicalStripSrcOverKernel);
    default:
      return nullptr;
  }
}

// The staged path blends rows produced by the kSrc fetch kernels with the
// per-pixel-src engines. Mirrors the solid mode table one-for-one, with the
// constant src alpha replaced by each pixel's own.
using VariableKernelFn = void (*)(uint8_t*, const uint8_t*, size_t);
// The same with the brush's write-side coverage step after the blend.
using VariableCoverKernelFn = void (*)(uint8_t*, const uint8_t*, size_t,
                                       uint32_t);

VariableKernelFn SelectVariableKernel(BlendMode mode) {
  switch (mode) {
    case BlendMode::kDstOver:
      return HWY_DYNAMIC_DISPATCH(VariableRunDstOverKernel);
    case BlendMode::kSrcIn:
      return HWY_DYNAMIC_DISPATCH(VariableRunSrcInKernel);
    case BlendMode::kDstIn:
      return HWY_DYNAMIC_DISPATCH(VariableRunDstInKernel);
    case BlendMode::kSrcOut:
      return HWY_DYNAMIC_DISPATCH(VariableRunSrcOutKernel);
    case BlendMode::kDstOut:
      return HWY_DYNAMIC_DISPATCH(VariableRunDstOutKernel);
    case BlendMode::kSrcATop:
      return HWY_DYNAMIC_DISPATCH(VariableRunSrcATopKernel);
    case BlendMode::kDstATop:
      return HWY_DYNAMIC_DISPATCH(VariableRunDstATopKernel);
    case BlendMode::kXor:
      return HWY_DYNAMIC_DISPATCH(VariableRunXorKernel);
    case BlendMode::kPlus:
      return HWY_DYNAMIC_DISPATCH(VariableRunPlusKernel);
    case BlendMode::kModulate:
      return HWY_DYNAMIC_DISPATCH(VariableRunModulateKernel);
    case BlendMode::kScreen:
      return HWY_DYNAMIC_DISPATCH(VariableRunScreenKernel);
    case BlendMode::kOverlay:
      return HWY_DYNAMIC_DISPATCH(VariableRunOverlayKernel);
    case BlendMode::kDarken:
      return HWY_DYNAMIC_DISPATCH(VariableRunDarkenKernel);
    case BlendMode::kLighten:
      return HWY_DYNAMIC_DISPATCH(VariableRunLightenKernel);
    case BlendMode::kColorDodge:
      return HWY_DYNAMIC_DISPATCH(VariableRunColorDodgeKernel);
    case BlendMode::kColorBurn:
      return HWY_DYNAMIC_DISPATCH(VariableRunColorBurnKernel);
    case BlendMode::kHardLight:
      return HWY_DYNAMIC_DISPATCH(VariableRunHardLightKernel);
    case BlendMode::kSoftLight:
      return HWY_DYNAMIC_DISPATCH(VariableRunSoftLightKernel);
    case BlendMode::kDifference:
      return HWY_DYNAMIC_DISPATCH(VariableRunDifferenceKernel);
    case BlendMode::kExclusion:
      return HWY_DYNAMIC_DISPATCH(VariableRunExclusionKernel);
    case BlendMode::kMultiply:
      return HWY_DYNAMIC_DISPATCH(VariableRunMultiplyKernel);
    default:
      return nullptr;
  }
}

// Row preparation for the 1:1 image blit.
using PrepareBlitRowFn = void (*)(uint8_t*, const uint8_t*, size_t, bool,
                                  uint32_t);

using ImageKernelFn = void (*)(uint8_t*, const ImageParams*, int32_t, int32_t,
                               size_t, uint32_t);

// Device and texture coordinates up to this size keep the 1:1 test below
// exact: the matrix tolerances scale with the coordinate.
constexpr int32_t kMaxExactBlitCoord = 16384;

bool IsPowerOfTwo(int32_t v) { return v > 0 && (v & (v - 1)) == 0; }

// Whether the draw places every texel on exactly one device pixel (unit
// scale, no rotation or skew, an integer translation), so a span can read
// its source as one contiguous texture row instead of going through the uv
// math and the texel gather. The translation comes back in out_dx / out_dy.
bool CanBlit1To1(const ImageParams& p, int32_t& out_dx, int32_t& out_dy) {
  if (p.m01 != 0.f || p.m10 != 0.f) {
    return false;
  }
  if (p.tex_width > kMaxExactBlitCoord || p.tex_height > kMaxExactBlitCoord) {
    return false;
  }
  const float w = static_cast<float>(p.tex_width);
  const float h = static_cast<float>(p.tex_height);
  const float dx_f = p.m02 * w;
  const float dy_f = p.m12 * h;
  if (!std::isfinite(dx_f) || !std::isfinite(dy_f)) {
    return false;
  }
  const int32_t dx = static_cast<int32_t>(std::lround(dx_f));
  const int32_t dy = static_cast<int32_t>(std::lround(dy_f));
  if (std::abs(dx) > kMaxExactBlitCoord || std::abs(dy) > kMaxExactBlitCoord) {
    return false;
  }
  if (!p.bilinear) {
    // Nearest truncates u * w, which is then x + dx + 0.5 give or take the
    // matrix error: well inside the integer on both sides.
    if (std::abs(p.m00 * w - 1.f) > 1e-6f ||
        std::abs(p.m11 * h - 1.f) > 1e-6f ||
        std::abs(dx_f - static_cast<float>(dx)) > 1e-4f ||
        std::abs(dy_f - static_cast<float>(dy)) > 1e-4f) {
      return false;
    }
    out_dx = dx;
    out_dy = dy;
    return true;
  }
  // Bilinear samples at floor(u * w - 0.5) with the fraction of u * w - 0.5
  // as the weight. With power-of-two sizes and matrix entries that are the
  // exact reciprocals, u * w - 0.5 is an exact integer: the weight is zero
  // and the read is the one texel, bit for bit what the sampler returns.
  if (!IsPowerOfTwo(p.tex_width) || !IsPowerOfTwo(p.tex_height)) {
    return false;
  }
  if (p.m00 != 1.f / w || p.m11 != 1.f / h ||
      p.m02 != static_cast<float>(dx) / w ||
      p.m12 != static_cast<float>(dy) / h) {
    return false;
  }
  out_dx = dx;
  out_dy = dy;
  return true;
}

ImageKernelFn SelectImageKernel(const ImageParams& params, BlendMode mode) {
  if (mode == BlendMode::kSrc) {
    return params.bilinear ? HWY_DYNAMIC_DISPATCH(ImageRunLinearSrcKernel)
                           : HWY_DYNAMIC_DISPATCH(ImageRunNearestSrcKernel);
  }
  if (mode == BlendMode::kSrcOver) {
    return params.bilinear ? HWY_DYNAMIC_DISPATCH(ImageRunLinearSrcOverKernel)
                           : HWY_DYNAMIC_DISPATCH(ImageRunNearestSrcOverKernel);
  }
  return nullptr;
}

RunKernelFn SelectRunKernel(BlendMode mode) {
  switch (mode) {
    case BlendMode::kClear:
      return HWY_DYNAMIC_DISPATCH(SolidRunClearKernel);
    case BlendMode::kSrc:
      return HWY_DYNAMIC_DISPATCH(SolidRunSrcKernel);
    case BlendMode::kDst:
      return HWY_DYNAMIC_DISPATCH(SolidRunDstKernel);
    case BlendMode::kSrcOver:
      return HWY_DYNAMIC_DISPATCH(SolidRunSrcOverKernel);
    case BlendMode::kDstOver:
      return HWY_DYNAMIC_DISPATCH(SolidRunDstOverKernel);
    case BlendMode::kSrcIn:
      return HWY_DYNAMIC_DISPATCH(SolidRunSrcInKernel);
    case BlendMode::kDstIn:
      return HWY_DYNAMIC_DISPATCH(SolidRunDstInKernel);
    case BlendMode::kSrcOut:
      return HWY_DYNAMIC_DISPATCH(SolidRunSrcOutKernel);
    case BlendMode::kDstOut:
      return HWY_DYNAMIC_DISPATCH(SolidRunDstOutKernel);
    case BlendMode::kSrcATop:
      return HWY_DYNAMIC_DISPATCH(SolidRunSrcATopKernel);
    case BlendMode::kDstATop:
      return HWY_DYNAMIC_DISPATCH(SolidRunDstATopKernel);
    case BlendMode::kXor:
      return HWY_DYNAMIC_DISPATCH(SolidRunXorKernel);
    case BlendMode::kPlus:
      return HWY_DYNAMIC_DISPATCH(SolidRunPlusKernel);
    case BlendMode::kModulate:
      return HWY_DYNAMIC_DISPATCH(SolidRunModulateKernel);
    case BlendMode::kScreen:
      return HWY_DYNAMIC_DISPATCH(SolidRunScreenKernel);
    case BlendMode::kOverlay:
      return HWY_DYNAMIC_DISPATCH(SolidRunOverlayKernel);
    case BlendMode::kDarken:
      return HWY_DYNAMIC_DISPATCH(SolidRunDarkenKernel);
    case BlendMode::kLighten:
      return HWY_DYNAMIC_DISPATCH(SolidRunLightenKernel);
    case BlendMode::kColorDodge:
      return HWY_DYNAMIC_DISPATCH(SolidRunColorDodgeKernel);
    case BlendMode::kColorBurn:
      return HWY_DYNAMIC_DISPATCH(SolidRunColorBurnKernel);
    case BlendMode::kHardLight:
      return HWY_DYNAMIC_DISPATCH(SolidRunHardLightKernel);
    case BlendMode::kSoftLight:
      return HWY_DYNAMIC_DISPATCH(SolidRunSoftLightKernel);
    case BlendMode::kDifference:
      return HWY_DYNAMIC_DISPATCH(SolidRunDifferenceKernel);
    case BlendMode::kExclusion:
      return HWY_DYNAMIC_DISPATCH(SolidRunExclusionKernel);
    case BlendMode::kMultiply:
      return HWY_DYNAMIC_DISPATCH(SolidRunMultiplyKernel);
    case BlendMode::kHue:
      return HWY_DYNAMIC_DISPATCH(SolidRunHueKernel);
    case BlendMode::kSaturation:
      return HWY_DYNAMIC_DISPATCH(SolidRunSaturationKernel);
    case BlendMode::kColor:
      return HWY_DYNAMIC_DISPATCH(SolidRunColorKernel);
    case BlendMode::kLuminosity:
      return HWY_DYNAMIC_DISPATCH(SolidRunLuminosityKernel);
    default:
      return nullptr;
  }
}

// Scalar twin of the full-coverage solid kernels: their truncating formula,
// in memory words (0xAABBGGRR, ColorType::kRGBA) like the kernels use.
uint32_t ReferenceBlend(BlendMode mode, uint32_t src_pm, uint32_t dst_mem) {
  return PMColorSwapRB(CoeffBlendPM(src_pm, PMColorSwapRB(dst_mem), mode));
}

// The scalar brush's chain for a partially covered pixel: blend the full
// color, then interpolate with dst by the coverage. The bit-exact reference
// of the partial-coverage path - the SrcOver cover kernel, and the loop the
// other modes run per pixel.
uint32_t ReferenceBlendCover(BlendMode mode, uint32_t src_pm, uint32_t dst_mem,
                             uint8_t cover) {
  const uint32_t dst_pm = PMColorSwapRB(dst_mem);
  return PMColorSwapRB(
      ApplyCoverage(PorterDuffBlend(src_pm, dst_pm, mode), dst_pm, cover));
}

// Scalar mirror of the legacy gradient chain (GradientColorBrush::
// LerpColor through the rounding premul), evaluated at an explicit t and
// producing the premul memory word (0xAABBGGRR). BuildGradientLUT bakes it
// into the per-draw LUT; Validate() also uses it as the known answer.
uint32_t ReferenceGradientColor(const GradientParams& p, float t) {
  const float kEps = 1.0f / (1 << 12);  // skity kNearlyZero
  if (std::abs(t) <= kEps) {
    t = 0.0f;
  } else if (std::abs(t - 1.0f) <= kEps) {
    t = 1.0f;
  }

  float rgba[4] = {0.f, 0.f, 0.f, 0.f};
  const bool decal = p.tile_mode == static_cast<int32_t>(TileMode::kDecal);
  if (!(decal && (t < 0.0f || t >= 1.0f))) {
    if (p.tile_mode == static_cast<int32_t>(TileMode::kClamp)) {
      t = std::min(1.f, std::max(0.f, t));
    } else if (p.tile_mode == static_cast<int32_t>(TileMode::kRepeat)) {
      t = t - std::floor(t);
    } else if (p.tile_mode == static_cast<int32_t>(TileMode::kMirror)) {
      float t1 = t - 1;
      float t2 = t1 - 2 * std::floor(t1 * 0.5f) - 1;
      t = std::abs(t2);
    }
    // Stop scan: first matching segment, then the two early-outs. Half-open
    // like LerpColor and the GPU: a hard stop takes the color after it.
    int32_t start_index = 0;
    float start = 0.f;
    float end = 0.f;
    int32_t i = 0;
    for (i = 0; i < p.color_count - 1; i++) {
      start = p.seg_start[i];
      end = p.seg_end[i];
      if (t >= start && t < end) {
        start_index = i;
        break;
      }
    }
    const float* c0;
    const float* c1 = nullptr;
    if (p.use_offsets && t <= p.first_offset) {
      c0 = p.colors;
    } else if (i == p.color_count - 1) {
      c0 = p.colors + (p.color_count - 1) * 4;
    } else {
      c0 = p.colors + start_index * 4;
      c1 = p.colors + (start_index + 1) * 4;
    }
    if (c1 == nullptr) {
      for (int c = 0; c < 4; c++) rgba[c] = c0[c];
    } else {
      float total = end - start;
      float value = t - start;
      float mix = 0.5f;
      if (total > 0) {
        mix = value / total;
      }
      for (int c = 0; c < 4; c++) {
        rgba[c] = c0[c] * (1 - mix) + c1[c] * mix;
      }
    }
  }

  // Color4fToColor: truncating cast of clamp(v * 255, 0, 255).
  const auto to_u8 = [](float v) {
    return static_cast<uint32_t>(std::min(255.f, std::max(0.f, v * 255.f)));
  };
  uint32_t ch[4] = {to_u8(rgba[0]), to_u8(rgba[1]), to_u8(rgba[2]),
                    to_u8(rgba[3])};
  if (p.premul_stops) {
    // Premultiplied stop domain: the shader clamps RGB into [0, A] at the
    // output, folding out-of-gamut resolved stops back into range.
    for (int c = 0; c < 3; c++) {
      ch[c] = std::min(ch[c], ch[3]);
    }
  } else if (ch[3] != 255) {
    // ColorToPMColor: rounding premul against the alpha channel.
    for (int c = 0; c < 3; c++) {
      ch[c] = MulDiv255Round(ch[c], ch[3]);
    }
  }
  return ch[0] | (ch[1] << 8) | (ch[2] << 16) | (ch[3] << 24);
}

// Computes the gradient parameter t exactly like the legacy MapPoint path.
// NaN marks a pixel the legacy chain paints transparent before the stop
// lookup (a conical discriminant or xt below zero).
float ReferenceGradientT(const GradientParams& p, int32_t x, int32_t y) {
  const float fx = x + 0.5f;
  const float fy = y + 0.5f;
  const float u = fx * p.m00 + fy * p.m01 + p.m02;
  if (p.type == 0) {
    return u;
  }
  const float v = fx * p.m10 + fy * p.m11 + p.m12;
  if (p.type == 1) {
    return std::sqrt(u * u + v * v);
  }
  if (p.type == 2) {
    constexpr float k1Over2Pi = 0.1591549430918f;
    return (std::atan2(-v, -u) * k1Over2Pi + 0.5f + p.sweep_bias) *
           p.sweep_scale;
  }
  if (p.type == 4) {
    const float px = (u - p.conical_c0x) * p.conical_scale;
    const float py = (v - p.conical_c0y) * p.conical_scale;
    return (std::sqrt(px * px + py * py) - p.conical_bias) * p.conical_sign;
  }
  // Conical types 3 and 5: the case map applies after the device-to-local
  // map.
  const float u2 = u * p.n00 + v * p.n01 + p.n02;
  const float v2 = u * p.n10 + v * p.n11 + p.n12;
  if (p.type == 5) {
    const float disc = p.conical_r2 - v2 * v2;
    if (disc < 0.f) {
      return std::numeric_limits<float>::quiet_NaN();
    }
    return u2 + std::sqrt(disc);
  }
  // General two-point conical, in the legacy branch order.
  float xt = -1.f;
  if (p.conical_r1_kind == 0) {
    xt = (u2 * u2 + v2 * v2) / 2;
  } else {
    const float m = p.conical_r1sq - 1.f;
    const float delta = m * v2 * v2 + p.conical_r1sq * u2 * u2;
    if (p.conical_r1_kind == 1) {
      xt = (std::sqrt(delta) - u2) / m;
    } else if (delta > 0.f) {
      const float xt1 = (std::sqrt(delta) - u2) / m;
      const float xt2 = (-std::sqrt(delta) - u2) / m;
      xt = 1.f - p.conical_f < 0 ? std::min(xt1, xt2) : std::max(xt1, xt2);
    }
    if (xt < 0.f) {
      return std::numeric_limits<float>::quiet_NaN();
    }
  }
  float t = p.conical_f + (1.f - p.conical_f) * xt;
  if (p.conical_swap01 != 0) {
    t = 1.f - t;
  }
  return t;
}

// Scalar mirrors of the legacy image chain (PixmapBrush::CalculateColor via
// BitmapSampler::GetColor, then the premul / coverage folds and the blend),
// producing the premul memory word (0xAABBGGRR) for one destination pixel.
// ValidateImages() checks the dispatched kernels against them.
float ReferenceImageRemap(float t, int32_t tile_mode) {
  if (tile_mode == static_cast<int32_t>(TileMode::kClamp)) {
    return std::min(1.f, std::max(0.f, t));
  } else if (tile_mode == static_cast<int32_t>(TileMode::kRepeat)) {
    return t - std::floor(t);
  } else if (tile_mode == static_cast<int32_t>(TileMode::kMirror)) {
    float t1 = t - 1;
    float t2 = t1 - 2 * std::floor(t1 * 0.5f) - 1;
    return std::abs(t2);
  }
  return t;  // kDecal passes through; the decal early-out is a separate check.
}

uint32_t ReferenceImageColor(const ImageParams& p, int32_t x, int32_t y) {
  const float fx = x + 0.5f;
  const float fy = y + 0.5f;
  // MapPoint: (fx * sx + fy * skx) + tx, left-associative.
  const float u = (fx * p.m00 + fy * p.m01) + p.m02;
  const float v = (fx * p.m10 + fy * p.m11) + p.m12;
  // Decal early-out on the raw uv, before remapping (GetColor order).
  if ((p.x_tile_mode == static_cast<int32_t>(TileMode::kDecal) &&
       (u < 0.f || u >= 1.f)) ||
      (p.y_tile_mode == static_cast<int32_t>(TileMode::kDecal) &&
       (v < 0.f || v >= 1.f))) {
    return 0;
  }
  const float uu = ReferenceImageRemap(u, p.x_tile_mode);
  const float vv = ReferenceImageRemap(v, p.y_tile_mode);

  const auto texel = [&p](int32_t ix, int32_t iy) {
    uint32_t word;
    memcpy(&word,
           p.texels + static_cast<size_t>(iy) * p.tex_row_bytes +
               static_cast<size_t>(ix) * 4,
           4);
    return word;
  };

  float ch[4] = {0.f, 0.f, 0.f, 0.f};
  if (!p.bilinear) {
    // Nearest: truncating uint32 convert (the value is non-negative after
    // the remap), clamped to the last texel.
    const uint32_t ix =
        std::min<uint32_t>(static_cast<uint32_t>(uu * p.tex_width),
                           static_cast<uint32_t>(p.tex_width - 1));
    const uint32_t iy =
        std::min<uint32_t>(static_cast<uint32_t>(vv * p.tex_height),
                           static_cast<uint32_t>(p.tex_height - 1));
    const uint32_t word =
        texel(static_cast<int32_t>(ix), static_cast<int32_t>(iy));
    for (int c = 0; c < 4; c++) {
      // Bytes, not normalized floats: the scalar nearest sampler returns the
      // texel bytes directly (no float round-trip), and the trailing
      // unpremul fold below consumes byte values.
      ch[c] = static_cast<float>((word >> (c * 8)) & 0xff);
    }
  } else {
    const float tx = uu * p.tex_width;
    const float ty = vv * p.tex_height;
    const float txm = tx - 0.5f;
    const float tym = ty - 0.5f;
    const float a = txm - std::floor(txm);
    const float b = tym - std::floor(tym);
    int32_t i0 = static_cast<int32_t>(std::floor(txm));
    int32_t j0 = static_cast<int32_t>(std::floor(tym));
    int32_t i1 = i0 + 1;
    int32_t j1 = j0 + 1;
    const auto wrap = [](int32_t& t0, int32_t& t1, int32_t dim) {
      if (t0 < 0) {
        t0 += dim;
      }
      if (t1 >= dim) {
        t1 -= dim;
      }
    };
    if (p.x_tile_mode == static_cast<int32_t>(TileMode::kRepeat)) {
      wrap(i0, i1, p.tex_width);
    }
    if (p.y_tile_mode == static_cast<int32_t>(TileMode::kRepeat)) {
      wrap(j0, j1, p.tex_height);
    }
    i0 = std::min(std::max(i0, 0), p.tex_width - 1);
    i1 = std::min(std::max(i1, 0), p.tex_width - 1);
    j0 = std::min(std::max(j0, 0), p.tex_height - 1);
    j1 = std::min(std::max(j1, 0), p.tex_height - 1);
    const uint32_t c00 = texel(i0, j0);
    const uint32_t c10 = texel(i1, j0);
    const uint32_t c01 = texel(i0, j1);
    const uint32_t c11 = texel(i1, j1);
    const float w00 = (1.f - a) * (1.f - b);
    const float w10 = a * (1.f - b);
    const float w01 = (1.f - a) * b;
    const float w11 = a * b;
    for (int c = 0; c < 4; c++) {
      const float v00 = static_cast<float>((c00 >> (c * 8)) & 0xff) / 255.f;
      const float v10 = static_cast<float>((c10 >> (c * 8)) & 0xff) / 255.f;
      const float v01 = static_cast<float>((c01 >> (c * 8)) & 0xff) / 255.f;
      const float v11 = static_cast<float>((c11 >> (c * 8)) & 0xff) / 255.f;
      // SampleUnitLinear's combination in its exact expression order. The
      // products stay in separate statements like the kernel's combine (see
      // sw_accel_kernels.cc): contracting them into fma changes the
      // last-bit rounding against the glm-shaped scalar sampler.
      const float t0 = w00 * v00;
      const float t1 = w10 * v10;
      const float t2 = w01 * v01;
      const float t3 = w11 * v11;
      const float mixed = t0 + t1 + t2 + t3;
      // Color4fToColor: clamp(v * 255, 0, 255), truncating cast.
      ch[c] = static_cast<float>(
          static_cast<uint32_t>(std::min(255.f, std::max(0.f, mixed * 255.f))));
    }
  }
  uint32_t out[4];
  for (int c = 0; c < 4; c++) {
    out[c] = static_cast<uint32_t>(ch[c]);
  }
  // ColorToPMColor for unpremul textures: rounding premul of RGB by A.
  if (!p.src_premul) {
    for (int c = 0; c < 3; c++) {
      out[c] = MulDiv255Round(out[c], out[3]);
    }
  }
  return out[0] | (out[1] << 8) | (out[2] << 16) | (out[3] << 24);
}

// The image kernels' chain over memory words: the paint alpha folds into the
// sampled color (MulDiv255Round), the blend runs at full coverage, and the
// raw span cover interpolates the result with the destination (write-side,
// like BlendPixelH).
uint32_t ReferenceImageBlend(BlendMode mode, uint32_t src_mem, uint32_t dst_mem,
                             uint8_t global_alpha, uint8_t cover) {
  const uint32_t src_pm = PMColorSwapRB(src_mem);
  const uint32_t dst_pm = PMColorSwapRB(dst_mem);
  const uint32_t src =
      global_alpha == 255
          ? src_pm
          : PMColorMul(src_pm, ColorSetARGB(global_alpha, global_alpha,
                                            global_alpha, global_alpha));
  return PMColorSwapRB(
      ApplyCoverage(PorterDuffBlend(src, dst_pm, mode), dst_pm, cover));
}

bool ValidateImages() {
  // Image kernels against the scalar legacy chain: premul and unpremul
  // textures, both filters, every tile-mode pair, both supported blend modes
  // and two paint alpha / span coverage levels. The probe rows sweep across
  // and past the texture on both axes (negative uv, wrap seams, right/bottom
  // edges) so every tap branch runs; the bit-exact fuse must not trip on
  // rounding.
  constexpr int32_t kTexW = 7;
  constexpr int32_t kTexH = 5;
  constexpr size_t kRowBytes = static_cast<size_t>(kTexW) * 4;
  uint8_t texels[kTexH * kRowBytes];
  const auto texel_at = [&](int32_t x, int32_t y) -> uint32_t& {
    return *reinterpret_cast<uint32_t*>(texels +
                                        static_cast<size_t>(y) * kRowBytes +
                                        static_cast<size_t>(x) * 4);
  };
  for (int32_t y = 0; y < kTexH; y++) {
    for (int32_t x = 0; x < kTexW; x++) {
      // Premul-legal pseudo-random words (alpha in byte 3, RGB <= alpha).
      const uint32_t hash = static_cast<uint32_t>(y * kTexW + x) * 2654435761u;
      const uint32_t alpha = (hash >> 24) % 256;
      const uint32_t r = hash % (alpha + 1);
      const uint32_t g = (hash >> 8) % (alpha + 1);
      const uint32_t b = (hash >> 16) % (alpha + 1);
      texel_at(x, y) = r | (g << 8) | (b << 16) | (alpha << 24);
    }
  }

  const int32_t tiles[] = {static_cast<int32_t>(TileMode::kClamp),
                           static_cast<int32_t>(TileMode::kRepeat),
                           static_cast<int32_t>(TileMode::kMirror),
                           static_cast<int32_t>(TileMode::kDecal)};
  for (int alpha_type = 0; alpha_type < 2; alpha_type++) {
    for (int filter = 0; filter < 2; filter++) {
      for (int t = 0; t < 4; t++) {
        ImageParams p{};
        p.texels = texels;
        p.tex_row_bytes = kRowBytes;
        p.tex_width = kTexW;
        p.tex_height = kTexH;
        p.m00 = 0.13f;
        p.m01 = 0.007f;
        p.m02 = -0.2f;
        p.m10 = 0.21f;
        p.m11 = 0.011f;
        p.m12 = -0.35f;
        p.x_tile_mode = tiles[t];
        p.y_tile_mode = tiles[(t + 1) % 4];
        p.bilinear = filter == 1;
        p.src_premul = alpha_type == 1;
        for (BlendMode mode : {BlendMode::kSrc, BlendMode::kSrcOver}) {
          for (uint32_t alpha : {255u, 128u}) {
            // One value drives both the paint alpha and the span cover.
            ImageParams q = p;
            q.global_alpha = static_cast<uint8_t>(alpha);
            const uint8_t cover = static_cast<uint8_t>(alpha);
            for (int32_t y : {0, 3, 17}) {
              constexpr int32_t kCount = 37;
              uint32_t dst[kCount];
              uint32_t expect[kCount];
              for (int32_t i = 0; i < kCount; i++) {
                dst[i] = ColorToPMColor(
                    static_cast<uint32_t>(i * 2654435761u + 0x40404040u));
                expect[i] =
                    ReferenceImageBlend(mode, ReferenceImageColor(q, i, y),
                                        dst[i], q.global_alpha, cover);
              }
              ImageKernelFn kernel = SelectImageKernel(q, mode);
              kernel(reinterpret_cast<uint8_t*>(dst), &q, 0, y, kCount, cover);
              for (int32_t i = 0; i < kCount; i++) {
                if (dst[i] != expect[i]) {
                  return false;
                }
              }
            }
          }
        }
      }
    }
  }
  return true;
}

using MaskKernelFn = void (*)(uint8_t*, const uint8_t*, size_t, uint32_t);

MaskKernelFn SelectMaskKernel(BlendMode mode) {
  if (mode == BlendMode::kSrc) {
    return HWY_DYNAMIC_DISPATCH(MaskRunSrcKernel);
  }
  if (mode == BlendMode::kSrcOver) {
    return HWY_DYNAMIC_DISPATCH(MaskRunSrcOverKernel);
  }
  return nullptr;
}

// The modes whose mask blend takes the staged path: the row kernels that
// are the brush's formula, except the cross-channel HSL ones. Those run a
// scalar loop per pixel anyway, and staging their rows only adds a copy and
// an interpolation pass - glyph rows are short.
bool MaskStagedAtEdges(BlendMode mode) {
  return StagedAtEdges(mode) && mode < BlendMode::kHue;
}

// Scalar mirror of the glyph-mask blend chain: the real PorterDuffBlend on
// the full-coverage color, then the real ApplyCoverage weighted sum with
// the mask byte. Zero coverage is the identity. Over memory words.
uint32_t ReferenceMaskBlend(BlendMode mode, uint32_t src_pm, uint8_t coverage,
                            uint32_t dst_mem) {
  const uint32_t dst_pm = PMColorSwapRB(dst_mem);
  return PMColorSwapRB(
      ApplyCoverage(PorterDuffBlend(src_pm, dst_pm, mode), dst_pm, coverage));
}

bool ValidateMasks() {
  // Mask kernels against the scalar chain: both fused modes, a translucent
  // and an opaque source, and rows with every coverage edge (0, 1, 64, 128,
  // 200, 254, 255) longer than any vector plus a tail. Bit-exact.
  uint8_t mask[71];
  for (size_t i = 0; i < sizeof(mask); i++) {
    static const uint8_t kEdgeValues[] = {0, 1, 64, 128, 200, 254, 255};
    mask[i] = kEdgeValues[(i * 5) % 7];
  }
  for (BlendMode mode : {BlendMode::kSrc, BlendMode::kSrcOver}) {
    MaskKernelFn kernel = SelectMaskKernel(mode);
    for (uint32_t src_pm : {0xff204060u, 0x80304050u}) {
      uint32_t dst[71];
      uint32_t expect[71];
      for (size_t i = 0; i < 71; i++) {
        dst[i] = ColorToPMColor(static_cast<uint32_t>(i * 2654435761u));
        expect[i] = ReferenceMaskBlend(mode, src_pm, mask[i], dst[i]);
      }
      kernel(reinterpret_cast<uint8_t*>(dst), mask, 71, src_pm);
      for (size_t i = 0; i < 71; i++) {
        if (dst[i] != expect[i]) {
          return false;
        }
      }
    }
  }
  {
    // The staged path's per-pixel interpolation, against ApplyCoverage on
    // rows already blended at full coverage. The kernels that produce those
    // rows are checked against the brush's formula where Validate() checks
    // every mode that takes a staged path.
    const ApplyMaskFn apply_mask = HWY_DYNAMIC_DISPATCH(ApplyMaskRunKernel);
    uint32_t dst[71];
    uint32_t blended[71];
    uint32_t expect[71];
    for (size_t i = 0; i < 71; i++) {
      dst[i] = ColorToPMColor(static_cast<uint32_t>(i * 2654435761u));
      blended[i] = ColorToPMColor(static_cast<uint32_t>(i * 40503u + 7919u));
      expect[i] = PMColorSwapRB(ApplyCoverage(PMColorSwapRB(blended[i]),
                                              PMColorSwapRB(dst[i]), mask[i]));
    }
    apply_mask(reinterpret_cast<uint8_t*>(dst),
               reinterpret_cast<const uint8_t*>(blended), mask, 71);
    for (size_t i = 0; i < 71; i++) {
      if (dst[i] != expect[i]) {
        return false;
      }
    }
  }
  return true;
}

std::once_flag g_validate_once;
bool g_available = false;

bool ValidateGradients();
bool ValidateGradientModes();
bool ValidateStackBlur();
bool ValidateShadowTint();
bool ValidateMorphology();
bool ValidateColorFilterProgram();
bool ValidateMaskStyles();

void ValidateOnce() {
  // Same deterministic pattern shape as the unit tests: rows longer than a
  // vector plus tail, and alpha edges (0, 128, 255). Dispatches the kernels
  // directly - going through FillSolidSpans would re-enter this call_once.
  struct Entry {
    BlendMode mode;
    RunKernelFn kernel;
  };
  const Entry entries[] = {
      {BlendMode::kClear, HWY_DYNAMIC_DISPATCH(SolidRunClearKernel)},
      {BlendMode::kSrc, HWY_DYNAMIC_DISPATCH(SolidRunSrcKernel)},
      {BlendMode::kDst, HWY_DYNAMIC_DISPATCH(SolidRunDstKernel)},
      {BlendMode::kSrcOver, HWY_DYNAMIC_DISPATCH(SolidRunSrcOverKernel)},
      {BlendMode::kDstOver, HWY_DYNAMIC_DISPATCH(SolidRunDstOverKernel)},
      {BlendMode::kSrcIn, HWY_DYNAMIC_DISPATCH(SolidRunSrcInKernel)},
      {BlendMode::kDstIn, HWY_DYNAMIC_DISPATCH(SolidRunDstInKernel)},
      {BlendMode::kSrcOut, HWY_DYNAMIC_DISPATCH(SolidRunSrcOutKernel)},
      {BlendMode::kDstOut, HWY_DYNAMIC_DISPATCH(SolidRunDstOutKernel)},
      {BlendMode::kSrcATop, HWY_DYNAMIC_DISPATCH(SolidRunSrcATopKernel)},
      {BlendMode::kDstATop, HWY_DYNAMIC_DISPATCH(SolidRunDstATopKernel)},
      {BlendMode::kXor, HWY_DYNAMIC_DISPATCH(SolidRunXorKernel)},
      {BlendMode::kPlus, HWY_DYNAMIC_DISPATCH(SolidRunPlusKernel)},
      {BlendMode::kModulate, HWY_DYNAMIC_DISPATCH(SolidRunModulateKernel)},
      {BlendMode::kScreen, HWY_DYNAMIC_DISPATCH(SolidRunScreenKernel)},
      {BlendMode::kOverlay, HWY_DYNAMIC_DISPATCH(SolidRunOverlayKernel)},
      {BlendMode::kDarken, HWY_DYNAMIC_DISPATCH(SolidRunDarkenKernel)},
      {BlendMode::kLighten, HWY_DYNAMIC_DISPATCH(SolidRunLightenKernel)},
      {BlendMode::kColorDodge, HWY_DYNAMIC_DISPATCH(SolidRunColorDodgeKernel)},
      {BlendMode::kColorBurn, HWY_DYNAMIC_DISPATCH(SolidRunColorBurnKernel)},
      {BlendMode::kHardLight, HWY_DYNAMIC_DISPATCH(SolidRunHardLightKernel)},
      {BlendMode::kDifference, HWY_DYNAMIC_DISPATCH(SolidRunDifferenceKernel)},
      {BlendMode::kExclusion, HWY_DYNAMIC_DISPATCH(SolidRunExclusionKernel)},
      {BlendMode::kMultiply, HWY_DYNAMIC_DISPATCH(SolidRunMultiplyKernel)},
      // kSoftLight is deliberately absent: Highway's NEON Sqrt is an
      // rsqrte+NR approximation, so the kernel differs from std::sqrt by
      // ~1 ulp and a bit-exact fuse would trip; the unit tests cover it
      // with a +/-1 tolerance instead.
      {BlendMode::kHue, HWY_DYNAMIC_DISPATCH(SolidRunHueKernel)},
      {BlendMode::kSaturation, HWY_DYNAMIC_DISPATCH(SolidRunSaturationKernel)},
      {BlendMode::kColor, HWY_DYNAMIC_DISPATCH(SolidRunColorKernel)},
      {BlendMode::kLuminosity, HWY_DYNAMIC_DISPATCH(SolidRunLuminosityKernel)},
  };
  // Premul src colors (channel values bounded by alpha): the mixed
  // Porter-Duff sums are byte-safe only on premul operands, which is the
  // accelerator's guaranteed input domain.
  const uint32_t srcs[] = {0x00000000u, 0x80808080u, 0xffffffffu, 0xff204060u,
                           0x40302010u};
  // Arbitrary words folded to premul for the same reason.
  uint32_t dst[71];
  uint32_t out[71];
  for (size_t i = 0; i < 71; i++) {
    dst[i] = ColorToPMColor(static_cast<uint32_t>(i * 2654435761u));
    out[i] = dst[i];
  }
  for (const Entry& e : entries) {
    for (uint32_t src_pm : srcs) {
      // The kernels always blend at full coverage; the coverage-scaled
      // colors only widen the input set. Partial coverage is the brush's
      // own chain, checked below.
      for (int cover_int = 0; cover_int < 256; cover_int += 5) {
        const uint8_t cover = static_cast<uint8_t>(cover_int);
        const uint32_t scaled =
            cover == 255 ? src_pm : AlphaMulQ(src_pm, cover);
        e.kernel(reinterpret_cast<uint8_t*>(out), 71, scaled);
        for (size_t i = 0; i < 71; i++) {
          if (out[i] != ReferenceBlend(e.mode, scaled, dst[i])) {
            return;
          }
          out[i] = dst[i];
        }
      }
    }
  }
  {
    // Partial SrcOver coverage: the cover kernel must be the scalar brush,
    // word for word.
    const CoverKernelFn src_over_cover =
        HWY_DYNAMIC_DISPATCH(SolidRunSrcOverCoverKernel);
    for (uint32_t src_pm : srcs) {
      for (int cover_int = 0; cover_int < 256; cover_int += 5) {
        const uint8_t cover = static_cast<uint8_t>(cover_int);
        src_over_cover(reinterpret_cast<uint8_t*>(out), 71, src_pm, cover);
        for (size_t i = 0; i < 71; i++) {
          if (out[i] !=
              ReferenceBlendCover(BlendMode::kSrcOver, src_pm, dst[i], cover)) {
            return;
          }
          out[i] = dst[i];
        }
      }
    }
  }
  {
    // The staged partial-coverage path interpolates a copy of the row that
    // went through the mode's kernel: that is the brush's chain only where
    // the kernel is the brush's formula at full coverage. Check the premise
    // for every mode that takes the path, then the interpolation kernel.
    for (const Entry& e : entries) {
      if (!StagedAtEdges(e.mode)) {
        continue;
      }
      for (uint32_t src_pm : srcs) {
        e.kernel(reinterpret_cast<uint8_t*>(out), 71, src_pm);
        for (size_t i = 0; i < 71; i++) {
          if (out[i] != PMColorSwapRB(PorterDuffBlend(
                            src_pm, PMColorSwapRB(dst[i]), e.mode))) {
            return;
          }
          out[i] = dst[i];
        }
      }
    }
    const ApplyCoverFn apply_cover = HWY_DYNAMIC_DISPATCH(ApplyCoverRunKernel);
    uint32_t blended[71];
    for (size_t i = 0; i < 71; i++) {
      blended[i] =
          ColorToPMColor(static_cast<uint32_t>((i + 13) * 2246822519u));
    }
    for (int cover_int = 0; cover_int < 256; cover_int += 5) {
      const uint8_t cover = static_cast<uint8_t>(cover_int);
      memcpy(out, dst, sizeof(out));
      apply_cover(reinterpret_cast<uint8_t*>(out),
                  reinterpret_cast<const uint8_t*>(blended), 71, cover);
      for (size_t i = 0; i < 71; i++) {
        const uint32_t expect = PMColorSwapRB(ApplyCoverage(
            PMColorSwapRB(blended[i]), PMColorSwapRB(dst[i]), cover));
        if (out[i] != expect) {
          return;
        }
      }
    }
    // The staged SrcOver rows (gradient, image) get the same write-side
    // coverage through their per-pixel source.
    const VariableCoverKernelFn src_over_cover =
        HWY_DYNAMIC_DISPATCH(VariableRunSrcOverCoverKernel);
    for (int cover_int = 0; cover_int < 256; cover_int += 5) {
      const uint8_t cover = static_cast<uint8_t>(cover_int);
      memcpy(out, dst, sizeof(out));
      src_over_cover(reinterpret_cast<uint8_t*>(out),
                     reinterpret_cast<const uint8_t*>(blended), 71, cover);
      for (size_t i = 0; i < 71; i++) {
        const uint32_t dst_pm = PMColorSwapRB(dst[i]);
        const uint32_t expect = PMColorSwapRB(
            ApplyCoverage(PorterDuffBlend(PMColorSwapRB(blended[i]), dst_pm,
                                          BlendMode::kSrcOver),
                          dst_pm, cover));
        if (out[i] != expect) {
          return;
        }
      }
    }
    // The 1:1 image blit: SrcOver on a contiguous row is the same blend
    // without the coverage step, and a row of an unpremul texture or a
    // translucent paint goes through the brush's premul and alpha folds.
    const VariableKernelFn src_over =
        HWY_DYNAMIC_DISPATCH(VariableRunSrcOverKernel);
    memcpy(out, dst, sizeof(out));
    src_over(reinterpret_cast<uint8_t*>(out),
             reinterpret_cast<const uint8_t*>(blended), 71);
    for (size_t i = 0; i < 71; i++) {
      const uint32_t expect = PMColorSwapRB(
          PorterDuffBlend(PMColorSwapRB(blended[i]), PMColorSwapRB(dst[i]),
                          BlendMode::kSrcOver));
      if (out[i] != expect) {
        return;
      }
    }
    const PrepareBlitRowFn prepare_row =
        HWY_DYNAMIC_DISPATCH(PrepareBlitRowKernel);
    for (const bool src_premul : {true, false}) {
      for (const uint32_t alpha : {255u, 173u, 1u, 0u}) {
        prepare_row(reinterpret_cast<uint8_t*>(out),
                    reinterpret_cast<const uint8_t*>(blended), 71, src_premul,
                    alpha);
        for (size_t i = 0; i < 71; i++) {
          uint32_t pm = PMColorSwapRB(blended[i]);
          if (!src_premul) {
            pm = ColorToPMColor(pm);
          }
          if (alpha != 255) {
            pm = PMColorMul(pm, ColorSetARGB(alpha, alpha, alpha, alpha));
          }
          if (out[i] != PMColorSwapRB(pm)) {
            return;
          }
        }
      }
    }
  }
  // Every stage must pass before the accelerator is marked available: a
  // stage's `return false` keeps g_available false, so the renderer falls
  // back to the scalar path for the whole process.
  if (!ValidateGradients() || !ValidateImages() || !ValidateMasks() ||
      !ValidateGradientModes() || !ValidateStackBlur() ||
      !ValidateShadowTint() || !ValidateMorphology() ||
      !ValidateColorFilterProgram() || !ValidateMaskStyles()) {
    return;
  }
  g_available = true;
}

bool ValidateGradients() {
  // Gradient kernels against the scalar legacy chain through the LUT: every
  // tile mode, an offsets fixture and a uniform fixture; the row sweeps t
  // across and past [0, 1] so all remap branches run. The SrcOver variant
  // runs on a zeroed destination, where its output is exactly the fetched
  // word. Tolerance covers the LUT interpolation (about 2 per channel);
  // the fuse must not trip on rounding.
  const float colors4[16] = {0.05f, 0.62f, 0.91f, 1.f,   0.80f, 0.15f,
                             0.30f, 1.f,   0.33f, 0.90f, 0.12f, 0.60f,
                             0.95f, 0.05f, 0.55f, 1.f};
  const float seg4s[3] = {0.20f, 0.55f, 0.75f};
  const float seg4e[3] = {0.55f, 0.75f, 0.85f};
  const float colors3[12] = {0.9f, 0.1f,  0.1f, 0.4f, 0.1f, 0.9f,
                             0.1f, 0.85f, 0.1f, 0.1f, 0.9f, 1.f};
  const float seg3s[2] = {0.f, 0.5f};
  const float seg3e[2] = {0.5f, 1.f};
  const int32_t tiles[] = {static_cast<int32_t>(TileMode::kClamp),
                           static_cast<int32_t>(TileMode::kRepeat),
                           static_cast<int32_t>(TileMode::kMirror),
                           static_cast<int32_t>(TileMode::kDecal)};
  for (int32_t tile : tiles) {
    GradientParams lin{};
    lin.type = 0;
    lin.tile_mode = tile;
    lin.m00 = 0.09f;
    lin.m01 = 0.013f;
    lin.m02 = -0.35f;
    lin.use_offsets = true;
    lin.first_offset = 0.20f;
    lin.color_count = 4;
    lin.seg_start = seg4s;
    lin.seg_end = seg4e;
    lin.colors = colors4;
    uint32_t lin_lut[512];
    if (!BuildGradientLUT(lin, lin_lut)) {
      return false;
    }
    lin.lut = lin_lut;
    lin.lut_entries = 512;

    GradientParams rad{};
    rad.type = 1;
    rad.tile_mode = tile;
    // Paint-alpha fold: the radial fixtures run at half alpha and the linear
    // ones opaque, so every kernel variant meets the fold on every tile.
    rad.global_alpha = 128;
    rad.m00 = 0.075f;
    rad.m01 = 0.f;
    rad.m02 = -0.6f;
    rad.m10 = 0.f;
    rad.m11 = 0.07f;
    rad.m12 = -0.45f;
    rad.use_offsets = false;
    rad.color_count = 3;
    rad.seg_start = seg3s;
    rad.seg_end = seg3e;
    rad.colors = colors3;
    uint32_t rad_lut[512];
    if (!BuildGradientLUT(rad, rad_lut)) {
      return false;
    }
    rad.lut = rad_lut;
    rad.lut_entries = 512;

    // Sweep: bias / scale in the MakeSweepFull arc convention. The rows sweep
    // (u, v) through all four quadrants around the origin, so every Atan2
    // branch runs.
    GradientParams sw{};
    sw.type = 2;
    sw.tile_mode = tile;
    sw.m00 = 0.05f;
    sw.m01 = 0.011f;
    sw.m02 = -0.9f;
    sw.m10 = 0.017f;
    sw.m11 = 0.031f;
    sw.m12 = -0.55f;
    sw.sweep_bias = 0.1f;
    sw.sweep_scale = 1.3f;
    sw.use_offsets = false;
    sw.color_count = 3;
    sw.seg_start = seg3s;
    sw.seg_end = seg3e;
    sw.colors = colors3;
    uint32_t sw_lut[512];
    if (!BuildGradientLUT(sw, sw_lut)) {
      return false;
    }
    sw.lut = sw_lut;
    sw.lut_entries = 512;

    // Conical: one fixture per kernel case, classified like the software
    // brush classifies them. They share the offsets stop table and a device
    // matrix that maps the rows next to the circles.
    GradientParams con[6]{};
    for (GradientParams& c : con) {
      c.tile_mode = tile;
      c.m00 = 0.04f;
      c.m02 = -0.7f;
      c.m11 = 0.04f;
      c.m12 = -0.9f;
      c.use_offsets = true;
      c.first_offset = 0.20f;
      c.color_count = 4;
      c.seg_start = seg4s;
      c.seg_end = seg4e;
      c.colors = colors4;
    }
    // The brush's unit-x map between two points (PointsToUnit in
    // sw_span_brush.cc), reduced to the entries the kernels read.
    auto set_case_map = [](GradientParams& c, float ax, float ay, float bx,
                           float by) {
      const float dx = bx - ax;
      const float dy = by - ay;
      const float scale = 1.f / std::sqrt(dx * dx + dy * dy);
      const float ux = dx * scale;
      const float uy = dy * scale;
      c.n00 = ux * scale;
      c.n01 = uy * scale;
      c.n02 = -(ux * ax + uy * ay) * scale;
      c.n10 = -uy * scale;
      c.n11 = ux * scale;
      c.n12 = -(-uy * ax + ux * ay) * scale;
    };
    // General case, c0 = (0, 0) r0 = 0.25 and c1 = (1, 0) r1 = 0.75: f = -0.5,
    // the focal point at (-0.5, 0), r1 renormalized to 0.5 (two roots).
    con[0].type = 3;
    con[0].conical_f = 0.25f / (0.25f - 0.75f);
    con[0].conical_r1sq = 0.5f * 0.5f;
    con[0].conical_r1_kind = 2;
    set_case_map(con[0], -0.5f, 0.f, 1.f, 0.f);
    // General case with the ends swapped, r0 = 1 and r1 = 0: after the swap
    // r1 renormalizes to exactly 1 (the near-one root).
    con[1].type = 3;
    con[1].conical_r1sq = 1.f;
    con[1].conical_r1_kind = 0;
    con[1].conical_swap01 = 1;
    set_case_map(con[1], 1.f, 0.f, 0.f, 0.f);
    // General case, c0 = (0, 0) r0 = 3 and c1 = (1, 0) r1 = 1: f = 1.5, the
    // focal point at (1.5, 0), r1 renormalized to 2 (a single root).
    con[2].type = 3;
    con[2].conical_f = 3.f / (3.f - 1.f);
    con[2].conical_r1sq = 2.f * 2.f;
    con[2].conical_r1_kind = 1;
    set_case_map(con[2], 1.5f, 0.f, 1.f, 0.f);
    // Concentric circles around (0.3, -0.2), r0 = 0.2 growing to r1 = 0.6...
    con[3].type = 4;
    con[3].conical_scale = 2.5f;
    con[3].conical_sign = 1.f;
    con[3].conical_bias = 0.2f / 0.4f;
    con[3].conical_c0x = 0.3f;
    con[3].conical_c0y = -0.2f;
    con[3].global_alpha = 128;
    // ...and r0 = 0.6 shrinking to r1 = 0.2, at a third of the alpha.
    con[4].type = 4;
    con[4].conical_scale = 2.5f;
    con[4].conical_sign = -1.f;
    con[4].conical_bias = 0.6f / 0.4f;
    con[4].conical_c0x = 0.3f;
    con[4].conical_c0y = -0.2f;
    con[4].global_alpha = 81;
    // Equal radii r = 0.5, centers (0, 0) and (1, 0): the rows cross the
    // strip and its transparent sides.
    con[5].type = 5;
    con[5].conical_r2 = 0.5f * 0.5f;
    set_case_map(con[5], 0.f, 0.f, 1.f, 0.f);
    uint32_t con_luts[6][512];
    for (int i = 0; i < 6; i++) {
      if (!BuildGradientLUT(con[i], con_luts[i])) {
        return false;
      }
      con[i].lut = con_luts[i];
      con[i].lut_entries = 512;
    }

    struct GEntry {
      const GradientParams* p;
      GradientKernelFn k;
    };
    const GEntry gentries[] = {
        {&lin, HWY_DYNAMIC_DISPATCH(GradientRunLinearSrcKernel)},
        {&lin, HWY_DYNAMIC_DISPATCH(GradientRunLinearSrcOverKernel)},
        {&rad, HWY_DYNAMIC_DISPATCH(GradientRunRadialSrcKernel)},
        {&rad, HWY_DYNAMIC_DISPATCH(GradientRunRadialSrcOverKernel)},
        {&sw, HWY_DYNAMIC_DISPATCH(GradientRunSweepSrcKernel)},
        {&sw, HWY_DYNAMIC_DISPATCH(GradientRunSweepSrcOverKernel)},
        {&con[0], HWY_DYNAMIC_DISPATCH(GradientRunConicalGeneralSrcKernel)},
        {&con[0], HWY_DYNAMIC_DISPATCH(GradientRunConicalGeneralSrcOverKernel)},
        {&con[1], HWY_DYNAMIC_DISPATCH(GradientRunConicalGeneralSrcKernel)},
        {&con[1], HWY_DYNAMIC_DISPATCH(GradientRunConicalGeneralSrcOverKernel)},
        {&con[2], HWY_DYNAMIC_DISPATCH(GradientRunConicalGeneralSrcKernel)},
        {&con[2], HWY_DYNAMIC_DISPATCH(GradientRunConicalGeneralSrcOverKernel)},
        {&con[3], HWY_DYNAMIC_DISPATCH(GradientRunConicalRadialSrcKernel)},
        {&con[3], HWY_DYNAMIC_DISPATCH(GradientRunConicalRadialSrcOverKernel)},
        {&con[4], HWY_DYNAMIC_DISPATCH(GradientRunConicalRadialSrcKernel)},
        {&con[4], HWY_DYNAMIC_DISPATCH(GradientRunConicalRadialSrcOverKernel)},
        {&con[5], HWY_DYNAMIC_DISPATCH(GradientRunConicalStripSrcKernel)},
        {&con[5], HWY_DYNAMIC_DISPATCH(GradientRunConicalStripSrcOverKernel)},
    };
    uint32_t out[29];
    for (const GEntry& e : gentries) {
      for (int32_t y : {0, 3, 17}) {
        for (uint32_t cover : {255u, 128u}) {
          memset(out, 0, sizeof(out));
          e.k(reinterpret_cast<uint8_t*>(out), e.p, 0, y, 29, cover);
          for (int32_t i = 0; i < 29; i++) {
            const float t = ReferenceGradientT(*e.p, i, y);
            if (std::isnan(t)) {
              // Transparent before the stop lookup (conical): the kernel
              // zeroes the whole word.
              if (out[i] != 0) {
                return false;
              }
              continue;
            }
            if (e.p->tile_mode == static_cast<int32_t>(TileMode::kRepeat) &&
                std::abs(t - 1.f) <= 4.f / (1 << 12)) {
              // Left-limit convention at the kRepeat wrap seam (see
              // BuildGradientLUT).
              continue;
            }
            uint32_t expect = ReferenceGradientColor(*e.p, t);
            if (e.p->global_alpha != 255) {
              // Paint alpha first, the same MulDiv255Round fold as BrushH.
              const uint32_t a = e.p->global_alpha;
              expect = PMColorMul(expect, ColorSetARGB(a, a, a, a));
            }
            if (cover != 255) {
              uint32_t ch[4] = {expect & 0xff, (expect >> 8) & 0xff,
                                (expect >> 16) & 0xff, (expect >> 24) & 0xff};
              for (int c = 0; c < 4; c++) {
                ch[c] = (ch[c] * cover) >> 8;
              }
              expect = ch[0] | (ch[1] << 8) | (ch[2] << 16) | (ch[3] << 24);
            }
            for (int shift = 0; shift < 32; shift += 8) {
              const int32_t d = static_cast<int32_t>((out[i] >> shift) & 0xff) -
                                static_cast<int32_t>((expect >> shift) & 0xff);
              if ((d < 0 ? -d : d) > 4) {
                return false;
              }
            }
          }
        }
      }
    }
  }
  return true;
}

bool ValidateGradientModes() {
  // The variable-src engines behind the staged gradient path. Each engine is
  // driven with per-pixel src words cycling the premul patterns (sa varies
  // within one run, covering the 0/255 shortcut boundaries) and is compared
  // against the scalar blend of the very same words. The integer coeff
  // engines are bit-exact; the f32 advanced engines carry a +/-1 tolerance
  // because the scalar reference contracts its expressions into fma (even at
  // -O0) while the intrinsics stay uncontracted - the difference is final
  // rounding only. kSoftLight adds Highway's NEON Sqrt rsqrte+NR
  // approximation on top (+/-2).
  const uint32_t srcs[] = {0x00000000u, 0x80808080u, 0xffffffffu, 0xff204060u,
                           0x40302010u};
  uint32_t src[71];
  uint32_t dst[71];
  for (size_t i = 0; i < 71; i++) {
    src[i] = srcs[i % 5];
    dst[i] = ColorToPMColor(static_cast<uint32_t>(i * 2654435761u));
  }
  const BlendMode modes[] = {
      BlendMode::kDstOver,    BlendMode::kSrcIn,     BlendMode::kDstIn,
      BlendMode::kSrcOut,     BlendMode::kDstOut,    BlendMode::kSrcATop,
      BlendMode::kDstATop,    BlendMode::kXor,       BlendMode::kPlus,
      BlendMode::kModulate,   BlendMode::kScreen,    BlendMode::kOverlay,
      BlendMode::kDarken,     BlendMode::kLighten,   BlendMode::kColorDodge,
      BlendMode::kColorBurn,  BlendMode::kHardLight, BlendMode::kSoftLight,
      BlendMode::kDifference, BlendMode::kExclusion, BlendMode::kMultiply,
  };
  for (BlendMode mode : modes) {
    VariableKernelFn kernel = SelectVariableKernel(mode);
    if (kernel == nullptr) {
      return false;  // dispatch table incomplete - fail the fuse
    }
    uint32_t out[71];
    memcpy(out, dst, sizeof(out));
    kernel(reinterpret_cast<uint8_t*>(out),
           reinterpret_cast<const uint8_t*>(src), 71);
    const int32_t tolerance = mode == BlendMode::kSoftLight ? 2
                              : mode >= BlendMode::kOverlay ? 1
                                                            : 0;
    for (size_t i = 0; i < 71; i++) {
      const uint32_t expect =
          ReferenceBlend(mode, PMColorSwapRB(src[i]), dst[i]);
      for (int shift = 0; shift < 32; shift += 8) {
        const int32_t d = static_cast<int32_t>((out[i] >> shift) & 0xff) -
                          static_cast<int32_t>((expect >> shift) & 0xff);
        if ((d < 0 ? -d : d) > tolerance) {
          return false;
        }
      }
    }
  }
  return true;
}

// One output byte of a StackBlur pass along the row (horizontal) or the
// column, in its direct form: the triangular weight sum over the window
// clamped to the plane. Independent of the kernels' sliding ring.
uint8_t StackBlurByteRef(const uint8_t* plane, size_t row_bytes, int32_t width,
                         int32_t height, int32_t radius, int32_t x, int32_t y,
                         int32_t c, bool horizontal) {
  const int32_t length = horizontal ? width : height;
  uint64_t acc = 0;
  for (int32_t k = -radius; k <= radius; k++) {
    int32_t sx = x;
    int32_t sy = y;
    if (horizontal) {
      sx = std::min(std::max(x + k, 0), length - 1);
    } else {
      sy = std::min(std::max(y + k, 0), length - 1);
    }
    const uint64_t weight = static_cast<uint64_t>(radius + 1 - std::abs(k));
    acc += weight * plane[static_cast<size_t>(sy) * row_bytes +
                          static_cast<size_t>(sx) * 4 + static_cast<size_t>(c)];
  }
  return static_cast<uint8_t>(
      (acc * static_cast<uint64_t>(StackBlurMulSum(radius))) >>
      StackBlurShrSum(radius));
}

// The StackBlur kernels against the direct form, on strips: the strip gets
// the pass of the plane it read, and the rest of the plane keeps the bytes
// it had before.
bool ValidateStackBlur() {
  constexpr int32_t kW = 23;  // more columns than a 512-bit group
  constexpr int32_t kH = 11;  // four interleaved rows and a tail
  constexpr size_t kRowBytes = kW * 4;
  constexpr uint8_t kUntouched = 0xa5;
  uint8_t src[kW * kH * 4];
  for (size_t i = 0; i < sizeof(src); i++) {
    src[i] = static_cast<uint8_t>((i * 73 + 19) & 0xff);
  }
  uint8_t untouched[kW * kH * 4];
  memset(untouched, kUntouched, sizeof(untouched));
  uint8_t dst[kW * kH * 4];
  uint8_t before[kW * kH * 4];
  const auto check = [&](int32_t radius, const uint8_t* input,
                         const uint8_t* prior, bool horizontal, int32_t begin,
                         int32_t end) {
    for (int32_t y = 0; y < kH; y++) {
      for (int32_t x = 0; x < kW; x++) {
        const bool inside =
            horizontal ? y >= begin && y < end : x >= begin && x < end;
        for (int32_t c = 0; c < 4; c++) {
          const size_t i = static_cast<size_t>(y) * kRowBytes +
                           static_cast<size_t>(x) * 4 + c;
          const uint8_t expect =
              inside ? StackBlurByteRef(input, kRowBytes, kW, kH, radius, x, y,
                                        c, horizontal)
                     : prior[i];
          if (dst[i] != expect) {
            return false;
          }
        }
      }
    }
    return true;
  };
  const auto horiz = HWY_DYNAMIC_DISPATCH(StackBlurHorizontalKernel);
  const auto vert = HWY_DYNAMIC_DISPATCH(StackBlurVerticalKernel);

  for (int32_t radius : {2, 7, 19}) {
    const uint32_t mul = static_cast<uint32_t>(StackBlurMulSum(radius));
    const int32_t shr = StackBlurShrSum(radius);
    memset(dst, kUntouched, sizeof(dst));
    horiz(src, kRowBytes, dst, kRowBytes, kW, radius, mul, shr, 2, 9);
    if (!check(radius, src, untouched, true, 2, 9)) {
      return false;
    }
    // The vertical pass continues from the horizontal result, in place.
    memcpy(before, dst, sizeof(dst));
    vert(dst, kRowBytes, kH, radius, mul, shr, 3, 19);
    if (!check(radius, before, before, false, 3, 19)) {
      return false;
    }
  }
  return true;
}

// The drop-shadow tint kernel against the scalar chain it stands in for:
// blurred words with every coverage edge, shadow alphas that hit the
// zeroing branch and the pass-through, a row past the vector and across
// the tail.
bool ValidateShadowTint() {
  constexpr size_t kN = 73;
  uint32_t blurred[kN];
  for (size_t i = 0; i < kN; i++) {
    blurred[i] = ColorToPMColor(static_cast<uint32_t>(i * 2654435761u));
  }
  static const uint8_t kEdges[] = {0, 1, 64, 128, 254, 255};
  for (size_t e = 0; e < sizeof(kEdges); e++) {
    blurred[e] =
        (blurred[e] & 0x00ffffffu) | (static_cast<uint32_t>(kEdges[e]) << 24);
  }
  for (uint32_t color : {0xff204060u, 0x8070a0d0u, 0x01ffffffu, 0x00abcdefu}) {
    uint32_t row[kN];
    memcpy(row, blurred, sizeof(row));
    HWY_DYNAMIC_DISPATCH(TintShadowRowKernel)
    (reinterpret_cast<uint8_t*>(row), kN, PMColorSwapRB(color) & 0x00ffffffu,
     ColorGetA(color));
    for (size_t i = 0; i < kN; i++) {
      const auto coverage = static_cast<uint8_t>(blurred[i] >> 24);
      const auto alpha =
          static_cast<uint8_t>(MulDiv255Round(coverage, ColorGetA(color)));
      const uint32_t expect =
          alpha ? PMColorSwapRB(ColorSetA(color, alpha)) : 0u;
      if (row[i] != expect) {
        return false;
      }
    }
  }
  return true;
}

// Scalar mirrors of the two morph<> procs (MorphologyImageFilter::OnFilter):
// per-byte-channel clamped-window min / max, radius clamped to the pass
// extent - 1.
void ReferenceMorphX(const uint8_t* src, size_t src_stride, uint8_t* dst,
                     size_t dst_stride, int32_t width, int32_t height,
                     int32_t radius, bool dilate) {
  const int32_t r = std::min(radius, width - 1);
  for (int32_t y = 0; y < height; y++) {
    for (int32_t x = 0; x < width; x++) {
      uint8_t px[4];
      for (int32_t c = 0; c < 4; c++) {
        const int32_t start = dilate ? 0 : 255;
        int32_t acc = start;
        const int32_t lo = x - r > 0 ? x - r : 0;
        const int32_t hi = x + r < width - 1 ? x + r : width - 1;
        for (int32_t t = lo; t <= hi; t++) {
          const int32_t v =
              src[static_cast<size_t>(y) * src_stride +
                  static_cast<size_t>(t) * 4 + static_cast<size_t>(c)];
          acc = dilate ? (v > acc ? v : acc) : (v < acc ? v : acc);
        }
        px[c] = static_cast<uint8_t>(acc);
      }
      memcpy(dst + static_cast<size_t>(y) * dst_stride +
                 static_cast<size_t>(x) * 4,
             px, 4);
    }
  }
}

void ReferenceMorphY(const uint8_t* src, size_t src_stride, uint8_t* dst,
                     size_t dst_stride, int32_t width, int32_t height,
                     int32_t radius, bool dilate) {
  const int32_t r = std::min(radius, height - 1);
  for (int32_t y = 0; y < height; y++) {
    for (int32_t x = 0; x < width; x++) {
      uint8_t px[4];
      for (int32_t c = 0; c < 4; c++) {
        const int32_t start = dilate ? 0 : 255;
        int32_t acc = start;
        const int32_t lo = y - r > 0 ? y - r : 0;
        const int32_t hi = y + r < height - 1 ? y + r : height - 1;
        for (int32_t t = lo; t <= hi; t++) {
          const int32_t v =
              src[static_cast<size_t>(t) * src_stride +
                  static_cast<size_t>(x) * 4 + static_cast<size_t>(c)];
          acc = dilate ? (v > acc ? v : acc) : (v < acc ? v : acc);
        }
        px[c] = static_cast<uint8_t>(acc);
      }
      memcpy(dst + static_cast<size_t>(y) * dst_stride +
                 static_cast<size_t>(x) * 4,
             px, 4);
    }
  }
}

bool ValidateMorphology() {
  // The morphology kernels against the scalar morph<> reference: both
  // directions, erode and dilate, radii across the small-window brute-force
  // sweep and the dyadic levels (17 and 40 put the window past 128-bit and
  // 256-bit vector lengths), row lengths across the vector and tail, plus
  // radius >= extent clamping. Bit-exact by construction (min/max are
  // order-independent), so any mismatch trips the fuse.
  constexpr int32_t kW = 73;
  constexpr int32_t kH = 37;
  std::vector<uint8_t> src(static_cast<size_t>(kW) * kH * 4);
  for (size_t i = 0; i < src.size(); i++) {
    src[i] = static_cast<uint8_t>((i * 137 + 29) & 0xff);
  }
  // Channel edges first so the identity padding is exercised against both
  // extreme byte values.
  for (size_t i = 0; i < 8; i++) {
    src[i] = static_cast<uint8_t>(i & 1 ? 255 : 0);
  }
  std::vector<uint8_t> expect(src.size());
  std::vector<uint8_t> actual(src.size());
  for (int32_t dilate = 0; dilate <= 1; dilate++) {
    for (int32_t radius : {1, 2, 3, 5, 8, 17, 40, kW, kH}) {
      for (int32_t w : {2, 3, 7, 16, 31, kW}) {
        for (int32_t h : {2, 3, 5, kH}) {
          const size_t stride = static_cast<size_t>(w) * 4;
          ReferenceMorphX(src.data(), stride, expect.data(), stride, w, h,
                          radius, dilate != 0);
          memset(actual.data(), 0xcc, actual.size());
          HWY_DYNAMIC_DISPATCH(MorphHorizontalKernel)
          (src.data(), stride, actual.data(), stride, w, h, radius, dilate, 0,
           h);
          if (memcmp(expect.data(), actual.data(), stride * h) != 0) {
            return false;
          }

          ReferenceMorphY(src.data(), stride, expect.data(), stride, w, h,
                          radius, dilate != 0);
          memset(actual.data(), 0xcc, actual.size());
          HWY_DYNAMIC_DISPATCH(MorphVerticalKernel)
          (src.data(), stride, actual.data(), stride, w, h, radius, dilate, 0,
           stride);
          if (memcmp(expect.data(), actual.data(), stride * h) != 0) {
            return false;
          }
        }
      }
    }
  }
  return true;
}

bool ValidateColorFilterProgram() {
  // The Matrix / SRGBGamma row kernels against local scalar mirrors of the
  // OnFilterColor math (this TU has no SKITY_CPU, so the ColorFilter
  // classes are off limits; the kernels take the raw int16 matrix / table
  // bytes, and the real tables are shared by pointer identity). First the
  // truncating /255 two-term magic: the decomposition x / 255 =
  // hi + (hi + lo) / 255 is exact arithmetic, and the i32-range magic
  // (t * 32897) >> 23 is proven exhaustively over the whole reachable
  // t domain (first failure sits at t = 66299, past the 66044 bound).
  constexpr int64_t kMaxSum = 255ll * 32767 * 4;
  for (int64_t t = 0; t <= kMaxSum / 65536 + 65535; t++) {
    if ((t * 32897) >> 23 != t / 255) {
      return false;
    }
  }

  constexpr size_t kN = 73;  // spans the vector and the scalar tail
  uint32_t row[kN];
  for (size_t i = 0; i < kN; i++) {
    row[i] = static_cast<uint32_t>(i * 2654435761u + 0x1020304u);
  }
  const uint32_t* scale_table = GetUnPreMultiplyScaleTable();

  // int16 matrices as the filters quantize them: identity, a mild color
  // matrix with negative coefficients and offsets, and extreme magnitudes
  // that exercise the magic's full range and the clamps.
  const int16_t kMatrices[][20] = {
      {256, 0, 0, 0, 0, 0, 256, 0, 0, 0, 0, 0, 256, 0, 0, 0, 0, 0, 256, 0},
      {178, -51, 26,  0,  2550, -77, 230, -26, 0,   -5100,
       26,  -51, 204, 26, 1275, 0,   0,   0,   256, 0},
      {32767, 0, 0,     0,     -32767, 0,   -32767, 0,   0,    32767,
       0,     0, 16384, 16384, -32767, 128, 128,    128, -383, 32385},
  };
  for (const auto& matrix : kMatrices) {
    for (int32_t swap = 0; swap <= 1; swap++) {
      uint32_t out[kN];
      memcpy(out, row, sizeof(out));
      HWY_DYNAMIC_DISPATCH(MatrixColorFilterRowKernel)
      (out, kN, matrix, scale_table, swap);
      for (size_t i = 0; i < kN; i++) {
        const uint32_t src = swap != 0 ? PMColorSwapRB(row[i]) : row[i];
        // Scalar mirror: PMColorToColor, the int16 dot with truncating
        // /255 + offset + clamp, PremultiplyARGB.
        const uint32_t a = src >> 24;
        const uint32_t scale = scale_table[a];
        const uint32_t c[4] = {(scale * ((src >> 16) & 0xff) + (1 << 23)) >> 24,
                               (scale * ((src >> 8) & 0xff) + (1 << 23)) >> 24,
                               (scale * (src & 0xff) + (1 << 23)) >> 24, a};
        uint8_t dst_u8[4];
        for (size_t j = 0; j < 4; j++) {
          const int32_t mul = static_cast<int32_t>(c[0]) * matrix[j * 5] +
                              static_cast<int32_t>(c[1]) * matrix[j * 5 + 1] +
                              static_cast<int32_t>(c[2]) * matrix[j * 5 + 2] +
                              static_cast<int32_t>(c[3]) * matrix[j * 5 + 3];
          int32_t v = mul / 255 + matrix[j * 5 + 4];
          v = v < 0 ? 0 : (v > 255 ? 255 : v);
          dst_u8[j] = static_cast<uint8_t>(v);
        }
        uint32_t expect = static_cast<uint32_t>(dst_u8[3]) << 24;
        expect |= MulDiv255Round(dst_u8[0], dst_u8[3]) << 16;
        expect |= MulDiv255Round(dst_u8[1], dst_u8[3]) << 8;
        expect |= MulDiv255Round(dst_u8[2], dst_u8[3]);
        const uint32_t want = swap != 0 ? PMColorSwapRB(expect) : expect;
        if (out[i] != want) {
          return false;
        }
      }
    }
  }

  // Gamma kernel: an arbitrary non-monotonic test table; the real tables
  // are the same bytes the scalar path reads (shared pointer).
  uint8_t lut[256];
  for (size_t i = 0; i < 256; i++) {
    lut[i] = static_cast<uint8_t>((i * 37 + 11) ^ (i >> 3));
  }
  for (int32_t swap = 0; swap <= 1; swap++) {
    uint32_t out[kN];
    memcpy(out, row, sizeof(out));
    HWY_DYNAMIC_DISPATCH(GammaColorFilterRowKernel)
    (out, kN, lut, scale_table, swap);
    for (size_t i = 0; i < kN; i++) {
      const uint32_t src = swap != 0 ? PMColorSwapRB(row[i]) : row[i];
      const uint32_t a = src >> 24;
      const uint32_t scale = scale_table[a];
      const uint32_t r = lut[(scale * ((src >> 16) & 0xff) + (1 << 23)) >> 24];
      const uint32_t g = lut[(scale * ((src >> 8) & 0xff) + (1 << 23)) >> 24];
      const uint32_t b = lut[(scale * (src & 0xff) + (1 << 23)) >> 24];
      uint32_t expect = a << 24;
      expect |= MulDiv255Round(r, a) << 16;
      expect |= MulDiv255Round(g, a) << 8;
      expect |= MulDiv255Round(b, a);
      const uint32_t want = swap != 0 ? PMColorSwapRB(expect) : expect;
      if (out[i] != want) {
        return false;
      }
    }
  }
  return true;
}

// The inner style's scale for every pair of the raw and the blurred alpha:
// the scalar loop computes (1.f / 255.f) * raw * blurred in float and
// truncates it to the argument of AlphaMulQ; the table holds that result,
// evaluated once with the same expression.
const uint8_t* InnerMaskScaleTable() {
  static const std::array<uint8_t, 256 * 256> table = [] {
    std::array<uint8_t, 256 * 256> scales{};
    constexpr float kFactor = 1.f / 255.f;
    for (uint32_t raw = 0; raw < 256; raw++) {
      for (uint32_t blurred = 0; blurred < 256; blurred++) {
        scales[raw * 256 + blurred] =
            static_cast<uint8_t>(kFactor * raw * blurred);
      }
    }
    return scales;
  }();
  return table.data();
}

// The style kernel against the scalar loops it stands in for, on a small
// plane whose raw and blurred alphas both walk the byte range with steps
// that share no factor.
bool ValidateMaskStyles() {
  constexpr int32_t kW = 73;
  constexpr int32_t kH = 9;
  std::vector<uint8_t> raw(kW * kH * 4);
  std::vector<uint8_t> blurred(kW * kH * 4);
  for (int32_t y = 0; y < kH; y++) {
    for (int32_t x = 0; x < kW; x++) {
      const size_t i = (static_cast<size_t>(y) * kW + x) * 4;
      raw[i + 3] = static_cast<uint8_t>((x * 7 + y * 31) & 0xff);
      blurred[i + 3] = static_cast<uint8_t>((x * 13 + y * 5) & 0xff);
      for (int32_t c = 0; c < 3; c++) {
        raw[i + c] = static_cast<uint8_t>(raw[i + 3] * (c + 1) / 3);
        blurred[i + c] = static_cast<uint8_t>(blurred[i + 3] * (c + 1) / 3);
      }
    }
  }
  const uint8_t* inner_scale = InnerMaskScaleTable();
  std::vector<uint8_t> expect(blurred.size());
  std::vector<uint8_t> actual(blurred.size());
  for (BlurStyle style :
       {BlurStyle::kSolid, BlurStyle::kOuter, BlurStyle::kInner}) {
    for (size_t i = 0; i < blurred.size(); i += 4) {
      const uint32_t raw_word = raw[i] | (raw[i + 1] << 8) |
                                (raw[i + 2] << 16) |
                                (static_cast<uint32_t>(raw[i + 3]) << 24);
      const uint32_t blurred_word =
          blurred[i] | (blurred[i + 1] << 8) | (blurred[i + 2] << 16) |
          (static_cast<uint32_t>(blurred[i + 3]) << 24);
      uint32_t res = blurred_word;
      if (style == BlurStyle::kSolid) {
        if (raw[i + 3] > 0) {
          res = raw_word;
        }
      } else if (style == BlurStyle::kOuter) {
        if (raw[i + 3] > 0 && raw[i + 3] >= blurred[i + 3]) {
          res = 0;
        }
      } else if (raw[i + 3] > 0) {
        // AlphaMulQ on the Color word is the same per channel as on the
        // memory word.
        res = AlphaMulQ(blurred_word,
                        inner_scale[raw[i + 3] * 256 + blurred[i + 3]]);
      } else {
        res = 0;
      }
      memcpy(&expect[i], &res, 4);
    }
    actual = blurred;
    HWY_DYNAMIC_DISPATCH(MaskStyleKernel)
    (raw.data(), kW * 4, actual.data(), kW * 4, kW, kH,
     static_cast<int32_t>(style), inner_scale);
    if (expect != actual) {
      return false;
    }
  }
  return true;
}

}  // namespace

bool Validate() {
  // Run the check once through Available(); Validate itself triggers it.
  Available();
  return g_available;
}

bool Available() {
  std::call_once(g_validate_once, ValidateOnce);
  return g_available;
}

bool SupportsSolidMode(BlendMode mode) {
  // Every mode has a kernel: coeff modes in integer SIMD, separable advanced
  // modes in f32 SIMD (WGSL formulas), and the cross-channel HSL modes as
  // scalar loops behind the same table.
  return mode <= BlendMode::kLastMode;
}

bool FillSolidSpans(BlendMode mode, uint32_t src_pm, uint8_t* dst_base,
                    size_t row_bytes, int32_t width, int32_t height,
                    const Span* spans, size_t span_count) {
  // Callers gate on the canvas' accelerator setting (it lives in the skity
  // target, not this archive); only the Validate fuse is checked here.
  if (!Available()) {
    return false;
  }
  if (mode == BlendMode::kDst) {
    return true;
  }
  RunKernelFn kernel = SelectRunKernel(mode);
  if (kernel == nullptr) {
    return false;
  }
  // The casts resolve the Caller -> function pointer conversion before the
  // conditionals: MSVC rejects a conditional whose operands are a Highway
  // Caller and nullptr (no conversion either way).
  const CoverKernelFn src_over_cover =
      mode == BlendMode::kSrcOver
          ? static_cast<CoverKernelFn>(
                HWY_DYNAMIC_DISPATCH(SolidRunSrcOverCoverKernel))
          : nullptr;
  const ApplyCoverFn apply_cover =
      StagedAtEdges(mode)
          ? static_cast<ApplyCoverFn>(HWY_DYNAMIC_DISPATCH(ApplyCoverRunKernel))
          : nullptr;
  // The staged blend starts from a copy of the destination unless the mode
  // ignores it.
  const bool needs_dst_copy =
      mode != BlendMode::kClear && mode != BlendMode::kSrc;
  alignas(64) uint32_t blended[kStagedChunk];

  for (size_t i = 0; i < span_count; i++) {
    int32_t x = spans[i].x;
    int32_t y = spans[i].y;
    int32_t len = spans[i].len;
    if (y < 0 || y >= height || x >= width || len <= 0) {
      continue;
    }
    if (x < 0) {
      len += x;
      x = 0;
    }
    if (x + len > width) {
      len = width - x;
    }
    if (len <= 0) {
      continue;
    }
    int32_t cover = spans[i].cover;
    if (cover <= 0) {
      continue;
    }
    if (cover > 255) {
      cover = 255;
    }
    uint8_t* dst = dst_base + static_cast<size_t>(y) * row_bytes +
                   static_cast<size_t>(x) * 4;
    if (cover == 255) {
      kernel(dst, static_cast<size_t>(len), src_pm);
    } else if (src_over_cover != nullptr && len >= 4) {
      src_over_cover(dst, static_cast<size_t>(len), src_pm,
                     static_cast<uint32_t>(cover));
    } else if (apply_cover != nullptr && len >= 4) {
      // The brush's chain in SIMD: blend a staged copy of the row through
      // the mode's kernel, then interpolate the row toward it.
      for (int32_t off = 0; off < len; off += kStagedChunk) {
        const int32_t n = std::min(kStagedChunk, len - off);
        uint8_t* dst_chunk = dst + static_cast<size_t>(off) * 4;
        if (needs_dst_copy) {
          memcpy(blended, dst_chunk, static_cast<size_t>(n) * 4);
        }
        kernel(reinterpret_cast<uint8_t*>(blended), static_cast<size_t>(n),
               src_pm);
        apply_cover(dst_chunk, reinterpret_cast<const uint8_t*>(blended),
                    static_cast<size_t>(n), static_cast<uint32_t>(cover));
      }
    } else {
      // Partial coverage is the brush's own chain, per pixel: AA edge spans
      // are one to a few pixels (a kernel call would cost more than the
      // pixels), and the modes whose kernel rounds differently from the
      // brush stay on it at any length, so AA edges never pick up that
      // rounding.
      uint32_t* dst32 = reinterpret_cast<uint32_t*>(dst);
      for (int32_t k = 0; k < len; k++) {
        dst32[k] = ReferenceBlendCover(mode, src_pm, dst32[k],
                                       static_cast<uint8_t>(cover));
      }
    }
  }
  return true;
}

bool BuildGradientLUT(const GradientParams& params, uint32_t* lut) {
  if (params.color_count < 2 || params.seg_start == nullptr ||
      params.seg_end == nullptr || params.colors == nullptr) {
    return false;
  }
  const bool clamp = params.tile_mode == static_cast<int32_t>(TileMode::kClamp);
  for (int32_t i = 0; i < 512; i++) {
    // The last entry uses the left limit at t = 1: kRepeat is discontinuous
    // there (fract(1) wraps to colors[0]), and interpolating across the
    // jump would smear the wrap seam across the whole last cell. The limit
    // is taken at 1 - 2/4096, safely outside the chain's own nearly-zero
    // snap band (anything closer to 1 snaps back to exactly 1 and wraps).
    // Pixels whose t lands on 1 read this left limit instead of legacy's
    // wrapped colors[0].
    // kClamp is the exception: every pixel past the end of the gradient is
    // clamped to t = 1 and reads this entry alone, so it holds the chain's
    // exact color there, the last stop like the scalar brush. Its left
    // limit would stop one short of every end color channel (255 * (1 -
    // 1/2048) truncates to 254).
    const bool left_limit = i == 511 && !clamp;
    const float t =
        left_limit ? 1.0f - 2.f / (1 << 12) : static_cast<float>(i) / 511.f;
    lut[i] = ReferenceGradientColor(params, t);
  }
  return true;
}

namespace {

// Per-thread LUT cache. The entries that matter for an animated UI are very
// few (each gradient of the scene), so a flat array with round-robin
// eviction keeps it simple; the hash only fast-rejects, equality is
// verified against the full stop table.
struct GradientLUTCacheSlot {
  uint64_t hash = 0;
  // Identity of the stop table the LUT was built from.
  int32_t tile_mode = -1;
  bool use_offsets = false;
  bool premul_stops = false;
  float first_offset = 0.f;
  int32_t color_count = 0;
  std::vector<float> seg_start;
  std::vector<float> seg_end;
  std::vector<float> colors;
  std::vector<uint32_t> lut;
};

// Sized so a typical scene's gradients all stay resident (the example
// scene alone has five); 8 x 2KB of thread-local storage.
constexpr size_t kGradientLUTCacheSlots = 8;

uint64_t StopTableHash(const GradientParams& p) {
  uint64_t h = 1469598103934665603ull;  // FNV-1a
  const auto mix = [&h](const void* data, size_t bytes) {
    const auto* b = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < bytes; i++) {
      h ^= b[i];
      h *= 1099511628211ull;
    }
  };
  mix(&p.tile_mode, sizeof(p.tile_mode));
  mix(&p.use_offsets, sizeof(p.use_offsets));
  mix(&p.premul_stops, sizeof(p.premul_stops));
  mix(&p.first_offset, sizeof(p.first_offset));
  mix(&p.color_count, sizeof(p.color_count));
  const size_t segs =
      static_cast<size_t>(p.color_count > 0 ? p.color_count - 1 : 0);
  mix(p.seg_start, segs * sizeof(float));
  mix(p.seg_end, segs * sizeof(float));
  mix(p.colors, static_cast<size_t>(p.color_count) * 4 * sizeof(float));
  return h;
}

bool StopTableEqual(const GradientLUTCacheSlot& slot, const GradientParams& p) {
  const size_t segs = static_cast<size_t>(p.color_count - 1);
  return slot.tile_mode == p.tile_mode && slot.use_offsets == p.use_offsets &&
         slot.premul_stops == p.premul_stops &&
         slot.first_offset == p.first_offset &&
         slot.color_count == p.color_count && slot.seg_start.size() == segs &&
         memcmp(slot.seg_start.data(), p.seg_start, segs * sizeof(float)) ==
             0 &&
         memcmp(slot.seg_end.data(), p.seg_end, segs * sizeof(float)) == 0 &&
         memcmp(slot.colors.data(), p.colors,
                static_cast<size_t>(p.color_count) * 4 * sizeof(float)) == 0;
}

}  // namespace

const uint32_t* AcquireGradientLUT(const GradientParams& params) {
  if (params.color_count < 2 || params.seg_start == nullptr ||
      params.seg_end == nullptr || params.colors == nullptr) {
    return nullptr;
  }
  thread_local GradientLUTCacheSlot slots[kGradientLUTCacheSlots];
  thread_local size_t next = 0;

  const uint64_t hash = StopTableHash(params);
  for (GradientLUTCacheSlot& slot : slots) {
    if (slot.lut.empty() || slot.hash != hash ||
        !StopTableEqual(slot, params)) {
      continue;
    }
    return slot.lut.data();
  }
  GradientLUTCacheSlot& slot = slots[next];
  next = (next + 1) % kGradientLUTCacheSlots;
  slot.hash = hash;
  slot.tile_mode = params.tile_mode;
  slot.use_offsets = params.use_offsets;
  slot.premul_stops = params.premul_stops;
  slot.first_offset = params.first_offset;
  slot.color_count = params.color_count;
  const size_t segs = static_cast<size_t>(params.color_count - 1);
  slot.seg_start.assign(params.seg_start, params.seg_start + segs);
  slot.seg_end.assign(params.seg_end, params.seg_end + segs);
  slot.colors.assign(
      params.colors,
      params.colors + static_cast<size_t>(params.color_count) * 4);
  slot.lut.resize(512);
  if (!BuildGradientLUT(params, slot.lut.data())) {
    slot.lut.clear();
    return nullptr;
  }
  return slot.lut.data();
}

namespace {

// The brush's row kernels for kSrc / kSrcOver rows that are blended as a
// whole: the rows a color filter materializes, the rows read 1:1 from the
// texture, and a gradient's partially covered spans. A path fills only the
// ones its modes reach.
struct RowKernels {
  VariableKernelFn src_over = nullptr;
  VariableCoverKernelFn src_over_cover = nullptr;
  ApplyCoverFn apply_cover = nullptr;
};

// Filters one staged image row in place, the brush's own step between its
// premul / paint-alpha folds and the blend. A blend color filter composites
// its color over every pixel with its mode: a kernel at full coverage (a
// few coefficient modes round one level differently there, as elsewhere;
// kSrcOver takes the exact row kernel), the brush's formula per pixel on a
// partially covered span so an antialiased edge never picks that up. Any
// other filter runs the brush's row callback.
// `src_over` is the exact row SrcOver kernel and `filter_row` a run of
// the filter color as memory words for it, both for a kSrcOver blend filter.
void ApplyColorFilterRow(uint32_t* staged, int32_t n,
                         const ColorFilterParams& cf, bool partial,
                         VariableKernelFn src_over,
                         const uint32_t* filter_row) {
  if (cf.kind == ColorFilterKind::kBlend) {
    if (!partial) {
      if (cf.blend_mode == BlendMode::kSrcOver && src_over != nullptr) {
        // The exact row kernel where the solid one truncates.
        src_over(reinterpret_cast<uint8_t*>(staged),
                 reinterpret_cast<const uint8_t*>(filter_row),
                 static_cast<size_t>(n));
        return;
      }
      const RunKernelFn kernel = SelectRunKernel(cf.blend_mode);
      kernel(reinterpret_cast<uint8_t*>(staged), static_cast<size_t>(n),
             cf.blend_color_pm);
      return;
    }
    for (int32_t k = 0; k < n; k++) {
      staged[k] = PMColorSwapRB(PorterDuffBlend(
          cf.blend_color_pm, PMColorSwapRB(staged[k]), cf.blend_mode));
    }
    return;
  }
  if (cf.kind == ColorFilterKind::kCallback) {
    cf.callback(staged, static_cast<size_t>(n), cf.callback_ctx);
  }
}

// Whether the image path can serve this color filter.
bool ValidColorFilter(const ColorFilterParams& cf) {
  switch (cf.kind) {
    case ColorFilterKind::kNone:
      return true;
    case ColorFilterKind::kBlend:
      return SelectRunKernel(cf.blend_mode) != nullptr;
    case ColorFilterKind::kCallback:
      return cf.callback != nullptr;
  }
  return false;
}

// Blends one chunk of a fetched gradient or image row (memory words
// 0xAABBGGRR) into the destination with `mode`. A kSrc / kSrcOver chunk takes
// the brush's exact chain through the row kernels: the row blended at full
// coverage, interpolated toward by the coverage otherwise. Every other
// full-coverage chunk goes through the variable-src engines, or the scalar
// blend for the cross-channel HSL modes and kClear. A partially covered
// chunk follows the scalar brush: the row is blended at full coverage, then
// the destination is interpolated toward that by the coverage - the brush
// formula per pixel, so an antialiased edge never picks up an engine's
// rounding.
void BlendStagedChunk(BlendMode mode, uint8_t* dst, const uint32_t* staged,
                      int32_t n, uint32_t cover, VariableKernelFn variable,
                      const RowKernels& rows) {
  uint32_t* dst32 = reinterpret_cast<uint32_t*>(dst);
  const auto count = static_cast<size_t>(n);
  const uint8_t* staged_bytes = reinterpret_cast<const uint8_t*>(staged);
  if (mode == BlendMode::kSrc) {
    // The texture may be the destination itself.
    if (cover == 255) {
      memmove(dst, staged_bytes, count * 4);
    } else {
      rows.apply_cover(dst, staged_bytes, count, cover);
    }
    return;
  }
  if (mode == BlendMode::kSrcOver) {
    if (cover == 255) {
      rows.src_over(dst, staged_bytes, count);
    } else {
      rows.src_over_cover(dst, staged_bytes, count, cover);
    }
    return;
  }
  if (cover == 255) {
    if (mode == BlendMode::kClear) {
      memset(dst, 0, count * 4);
    } else if (variable != nullptr) {
      variable(dst, staged_bytes, count);
    } else {
      for (int32_t k = 0; k < n; k++) {
        dst32[k] = PMColorSwapRB(PorterDuffBlend(
            PMColorSwapRB(staged[k]), PMColorSwapRB(dst32[k]), mode));
      }
    }
    return;
  }
  for (int32_t k = 0; k < n; k++) {
    const uint32_t dst_pm = PMColorSwapRB(dst32[k]);
    dst32[k] = PMColorSwapRB(
        ApplyCoverage(PorterDuffBlend(PMColorSwapRB(staged[k]), dst_pm, mode),
                      dst_pm, static_cast<uint8_t>(cover)));
  }
}

}  // namespace

bool FillGradientSpans(const GradientParams& params, BlendMode mode,
                       uint8_t* dst_base, size_t row_bytes, int32_t width,
                       int32_t height, const Span* spans, size_t span_count) {
  // Same contract as FillSolidSpans: the caller checked the canvas'
  // accelerator setting.
  if (!Available()) {
    return false;
  }
  // r = d: nothing to write.
  if (mode == BlendMode::kDst) {
    return true;
  }
  const bool fused = mode == BlendMode::kSrc || mode == BlendMode::kSrcOver;
  const bool clear = mode == BlendMode::kClear;
  // The fused fetch-and-blend kernels serve the full-coverage kSrc / kSrcOver
  // spans.
  GradientKernelFn kernel = nullptr;
  if (fused) {
    kernel = SelectGradientKernel(params, mode);
    if (kernel == nullptr) {
      return false;
    }
  }
  // Every other span is fetched at full coverage into a staging buffer with
  // the type's kSrc kernel first: the remaining modes blend that row through
  // the variable-src engines (the cross-channel HSL modes as a scalar loop),
  // and a partially covered span of any mode gets the brush's write-side
  // coverage step. The paint alpha is folded into the color by the fetch.
  GradientKernelFn fetch_kernel = nullptr;
  if (!clear) {
    fetch_kernel = SelectGradientKernel(params, BlendMode::kSrc);
    if (fetch_kernel == nullptr) {
      return false;
    }
  }
  const bool hsl = !fused && !clear && mode >= BlendMode::kHue;
  VariableKernelFn variable = nullptr;
  if (!fused && !clear && !hsl) {
    variable = SelectVariableKernel(mode);
    if (variable == nullptr) {
      return false;
    }
  }
  // The brush's write-side coverage step for a partially covered kSrc /
  // kSrcOver span; the fully covered ones took the fused kernels above.
  RowKernels rows;
  if (mode == BlendMode::kSrc) {
    rows.apply_cover = HWY_DYNAMIC_DISPATCH(ApplyCoverRunKernel);
  } else if (mode == BlendMode::kSrcOver) {
    rows.src_over_cover = HWY_DYNAMIC_DISPATCH(VariableRunSrcOverCoverKernel);
  }
  // Stack staging for the dense color rows; long spans fetch and blend in
  // chunks so the buffer stays fixed-size. kClear blends to zero whatever
  // the source, so its rows are not fetched and the buffer stays zeroed.
  alignas(64) uint32_t staged[kStagedChunk];
  if (clear) {
    memset(staged, 0, sizeof(staged));
  }

  for (size_t i = 0; i < span_count; i++) {
    int32_t x = spans[i].x;
    int32_t y = spans[i].y;
    int32_t len = spans[i].len;
    if (y < 0 || y >= height || x >= width || len <= 0) {
      continue;
    }
    if (x < 0) {
      len += x;
      x = 0;
    }
    if (x + len > width) {
      len = width - x;
    }
    if (len <= 0) {
      continue;
    }
    int32_t cover = spans[i].cover;
    // Nothing of this span is painted: the brush's coverage step leaves the
    // destination as it is at zero coverage.
    if (cover <= 0) {
      continue;
    }
    if (cover > 255) {
      cover = 255;
    }
    uint8_t* dst = dst_base + static_cast<size_t>(y) * row_bytes +
                   static_cast<size_t>(x) * 4;
    if (cover == 255) {
      if (clear) {
        memset(dst, 0, static_cast<size_t>(len) * 4);
        continue;
      }
      if (fused) {
        kernel(dst, &params, x, y, static_cast<size_t>(len), 255u);
        continue;
      }
    }
    for (int32_t off = 0; off < len; off += kStagedChunk) {
      const int32_t n = std::min(kStagedChunk, len - off);
      if (fetch_kernel != nullptr) {
        fetch_kernel(reinterpret_cast<uint8_t*>(staged), &params, x + off, y,
                     static_cast<size_t>(n), 255u);
      }
      BlendStagedChunk(mode, dst + static_cast<size_t>(off) * 4, staged, n,
                       static_cast<uint32_t>(cover), variable, rows);
    }
  }
  return true;
}

bool SupportsGradientMode(BlendMode mode) {
  // Every mode is served: kSrc/kSrcOver through the fused kernels, the other
  // coeff modes through the variable-src engines, the separable advanced
  // modes in f32, and the cross-channel HSL modes as scalar loops.
  return mode <= BlendMode::kLastMode;
}

bool SupportsImageMode(BlendMode mode) {
  // Every mode is served: kSrc / kSrcOver through the fused fetch-and-blend
  // kernels, the other coeff modes as fetched rows through the variable-src
  // engines, the separable advanced modes in f32, and the cross-channel HSL
  // modes as scalar loops.
  return mode <= BlendMode::kLastMode;
}

bool FillImageSpans(const ImageParams& params, BlendMode mode,
                    uint8_t* dst_base, size_t row_bytes, int32_t width,
                    int32_t height, const Span* spans, size_t span_count) {
  // Same contract as FillSolidSpans: the caller checked the canvas'
  // accelerator setting.
  if (!Available() || !SupportsImageMode(mode) ||
      !ValidColorFilter(params.color_filter)) {
    return false;
  }
  // r = d: nothing to write.
  if (mode == BlendMode::kDst) {
    return true;
  }
  // The caller (PixmapBrush) validates its configuration before building the
  // params; re-check the invariants the kernel itself relies on (the u32
  // offset math needs the texture to fit, and non-finite matrix entries
  // would poison the uv lanes).
  if (params.texels == nullptr || params.tex_width < 1 ||
      params.tex_height < 1 ||
      params.tex_row_bytes < static_cast<size_t>(params.tex_width) * 4 ||
      params.tex_row_bytes * static_cast<size_t>(params.tex_height) >
          0xffffffffull) {
    return false;
  }
  const float matrix[6] = {params.m00, params.m01, params.m02,
                           params.m10, params.m11, params.m12};
  for (float entry : matrix) {
    if (!std::isfinite(entry)) {
      return false;
    }
  }
  // The paint's color filter runs on a materialized row, after the sampler's
  // premul and paint-alpha folds and before the blend, like the brush.
  const bool has_filter = params.color_filter.kind != ColorFilterKind::kNone;
  const bool clear = mode == BlendMode::kClear;
  // Without a filter, a sampled kSrc / kSrcOver span fetches and blends in
  // one fused kernel, bit-exact with the scalar brush at any coverage. Every
  // other draw
  // fetches its rows at full coverage into a staging buffer with the kSrc
  // kernel first - the sampled color with its premul and paint-alpha folds -
  // and blends that row the way the gradient path does: through the
  // variable-src engines at full coverage, with the brush's write-side
  // coverage step at partial coverage. kClear blends to zero whatever the
  // source, so its rows are neither fetched nor filtered and the buffer
  // stays zeroed.
  const bool fused =
      !has_filter && (mode == BlendMode::kSrc || mode == BlendMode::kSrcOver);
  const bool row_blended =
      mode == BlendMode::kSrc || mode == BlendMode::kSrcOver;
  ImageKernelFn kernel = nullptr;
  ImageKernelFn fetch_kernel = nullptr;
  if (fused) {
    kernel = SelectImageKernel(params, mode);
  } else if (!clear) {
    fetch_kernel = SelectImageKernel(params, BlendMode::kSrc);
  }
  if ((fused && kernel == nullptr) ||
      (!fused && !clear && fetch_kernel == nullptr)) {
    return false;
  }
  const bool hsl = !fused && !clear && !row_blended && mode >= BlendMode::kHue;
  VariableKernelFn variable = nullptr;
  if (!fused && !clear && !row_blended && !hsl) {
    variable = SelectVariableKernel(mode);
    if (variable == nullptr) {
      return false;
    }
  }
  // A draw that maps every texel onto one device pixel reads its source from
  // the texture rows directly (CanBlit1To1). The brush's kSrc / kSrcOver row
  // kernels serve those rows and the rows a color filter materializes.
  int32_t blit_dx = 0;
  int32_t blit_dy = 0;
  const bool can_blit = CanBlit1To1(params, blit_dx, blit_dy);
  RowKernels rows;
  if (can_blit || has_filter) {
    rows.src_over = HWY_DYNAMIC_DISPATCH(VariableRunSrcOverKernel);
    rows.src_over_cover = HWY_DYNAMIC_DISPATCH(VariableRunSrcOverCoverKernel);
    rows.apply_cover = HWY_DYNAMIC_DISPATCH(ApplyCoverRunKernel);
  }
  // A premul texture at full paint alpha is its own source row; otherwise
  // the row is premultiplied and scaled first.
  const PrepareBlitRowFn prepare_row =
      can_blit && !(params.src_premul && params.global_alpha == 255)
          ? HWY_DYNAMIC_DISPATCH(PrepareBlitRowKernel)
          : static_cast<PrepareBlitRowFn>(nullptr);

  alignas(64) uint32_t staged[kStagedChunk];
  if (clear) {
    memset(staged, 0, sizeof(staged));
  }
  // The filter color as a source row, for a kSrcOver blend filter.
  alignas(64) uint32_t filter_row[kStagedChunk];
  if (has_filter && params.color_filter.kind == ColorFilterKind::kBlend &&
      params.color_filter.blend_mode == BlendMode::kSrcOver) {
    const uint32_t word = PMColorSwapRB(params.color_filter.blend_color_pm);
    for (int32_t k = 0; k < kStagedChunk; k++) {
      filter_row[k] = word;
    }
  }

  for (size_t i = 0; i < span_count; i++) {
    int32_t x = spans[i].x;
    int32_t y = spans[i].y;
    int32_t len = spans[i].len;
    if (y < 0 || y >= height || x >= width || len <= 0) {
      continue;
    }
    if (x < 0) {
      len += x;
      x = 0;
    }
    if (x + len > width) {
      len = width - x;
    }
    if (len <= 0) {
      continue;
    }
    // The raw span cover, exactly what the scalar chain hands BlendPixelH
    // (the global-alpha fold happens inside the fetch, before the blend,
    // like PMColorMul in SWSpanBrush::BrushH). Zero coverage blends to a
    // no-op in BlendPixelH, so those spans are skipped here too.
    const int32_t cover = static_cast<int32_t>(spans[i].cover) & 0xff;
    if (cover == 0) {
      continue;
    }
    uint8_t* dst = dst_base + static_cast<size_t>(y) * row_bytes +
                   static_cast<size_t>(x) * 4;
    // The whole span inside the texture needs no tile addressing and reads
    // one texture row; a span that leaves it is sampled below.
    const bool blit = can_blit && x + blit_dx >= 0 &&
                      x + len + blit_dx <= params.tex_width &&
                      y + blit_dy >= 0 && y + blit_dy < params.tex_height &&
                      x + len <= kMaxExactBlitCoord && y < kMaxExactBlitCoord;
    // A sampled kSrc / kSrcOver span takes its fused kernel; a blitted one
    // the row kernels below, which skip the uv math and the texel gather.
    if (fused && !blit) {
      kernel(dst, &params, x, y, static_cast<size_t>(len),
             static_cast<uint32_t>(cover));
      continue;
    }
    const uint8_t* src_row =
        blit ? params.texels +
                   static_cast<size_t>(y + blit_dy) * params.tex_row_bytes +
                   static_cast<size_t>(x + blit_dx) * 4
             : nullptr;
    for (int32_t off = 0; off < len; off += kStagedChunk) {
      const int32_t n = std::min(kStagedChunk, len - off);
      uint8_t* chunk = dst + static_cast<size_t>(off) * 4;
      uint8_t* staged_bytes = reinterpret_cast<uint8_t*>(staged);
      const uint32_t* src = staged;
      if (blit) {
        const uint8_t* texels = src_row + static_cast<size_t>(off) * 4;
        if (prepare_row != nullptr) {
          prepare_row(staged_bytes, texels, static_cast<size_t>(n),
                      params.src_premul, params.global_alpha);
        } else if (has_filter) {
          // The filter runs on a row of its own, never on the texture.
          memcpy(staged_bytes, texels, static_cast<size_t>(n) * 4);
        } else {
          src = reinterpret_cast<const uint32_t*>(texels);
        }
      } else if (fetch_kernel != nullptr) {
        fetch_kernel(staged_bytes, &params, x + off, y, static_cast<size_t>(n),
                     255u);
      }
      if (has_filter && !clear) {
        ApplyColorFilterRow(staged, n, params.color_filter, cover != 255,
                            rows.src_over, filter_row);
      }
      BlendStagedChunk(mode, chunk, src, n, static_cast<uint32_t>(cover),
                       variable, rows);
    }
  }
  return true;
}

bool SupportsMaskMode(BlendMode mode) {
  // kSrc / kSrcOver through the fused mask kernels, kDst with nothing to
  // write, and the separable modes whose full-coverage kernel is the brush's
  // formula through the staged path. The others stay on the scalar mask
  // blend.
  return SelectMaskKernel(mode) != nullptr || mode == BlendMode::kDst ||
         MaskStagedAtEdges(mode);
}

bool BlendMaskRect(BlendMode mode, uint32_t src_pm, uint8_t* dst_base,
                   size_t row_bytes, int32_t dst_width, int32_t dst_height,
                   int32_t x, int32_t y, const uint8_t* mask,
                   size_t mask_stride, int32_t width, int32_t height) {
  // Same contract as FillSolidSpans: the caller checked the canvas'
  // accelerator setting.
  if (!Available()) {
    return false;
  }
  if (mask == nullptr || width < 0 || height < 0) {
    return false;
  }
  // r = d: nothing to write.
  if (mode == BlendMode::kDst) {
    return true;
  }
  MaskKernelFn fused = SelectMaskKernel(mode);
  // Every other served mode blends a copy of each row through its
  // full-coverage kernel and interpolates the row toward that copy by the
  // mask - the brush's chain for a solid fill at partial coverage, in SIMD.
  RunKernelFn staged = nullptr;
  ApplyMaskFn apply_mask = nullptr;
  if (fused == nullptr) {
    if (!MaskStagedAtEdges(mode)) {
      return false;
    }
    staged = SelectRunKernel(mode);
    if (staged == nullptr) {
      return false;
    }
    apply_mask = HWY_DYNAMIC_DISPATCH(ApplyMaskRunKernel);
  }
  // Clip the rect to the destination surface; the mask pointer follows the
  // clip so the caller can pass an unclipped rect with a full mask.
  const int32_t x0 = std::max(x, 0);
  const int32_t y0 = std::max(y, 0);
  const int32_t x1 = std::min(x + width, dst_width);
  const int32_t y1 = std::min(y + height, dst_height);
  if (x0 >= x1 || y0 >= y1) {
    return true;  // Fully outside; nothing to blend.
  }
  mask +=
      static_cast<size_t>(y0 - y) * mask_stride + static_cast<size_t>(x0 - x);
  const size_t count = static_cast<size_t>(x1 - x0);
  // The staged blend starts from a copy of the destination unless the mode
  // ignores it (kClear's kernel zeroes the row).
  const bool needs_dst_copy = mode != BlendMode::kClear;
  alignas(64) uint32_t blended[kStagedChunk];
  for (int32_t row = y0; row < y1; row++) {
    uint8_t* dst_row = dst_base + static_cast<size_t>(row) * row_bytes +
                       static_cast<size_t>(x0) * 4;
    if (fused != nullptr) {
      fused(dst_row, mask, count, src_pm);
    } else {
      for (size_t off = 0; off < count; off += kStagedChunk) {
        const size_t n =
            std::min(static_cast<size_t>(kStagedChunk), count - off);
        uint8_t* dst_chunk = dst_row + off * 4;
        if (needs_dst_copy) {
          memcpy(blended, dst_chunk, n * 4);
        }
        staged(reinterpret_cast<uint8_t*>(blended), n, src_pm);
        apply_mask(dst_chunk, reinterpret_cast<const uint8_t*>(blended),
                   mask + off, n);
      }
    }
    mask += mask_stride;
  }
  return true;
}

bool StackBlurHorizontal(const uint8_t* src, size_t src_row_bytes, uint8_t* dst,
                         size_t dst_row_bytes, int32_t width, int32_t height,
                         int32_t radius, int32_t y_begin, int32_t y_end) {
  // Same contract as FillSolidSpans: the caller checked the canvas'
  // accelerator setting.
  if (!Available()) {
    return false;
  }
  if (src == nullptr || dst == nullptr || width <= 0 || height <= 0 ||
      radius < 2 || radius > 254 ||
      src_row_bytes < static_cast<size_t>(width) * 4 ||
      dst_row_bytes < static_cast<size_t>(width) * 4) {
    return false;
  }
  const int32_t y0 = std::max<int32_t>(0, y_begin);
  const int32_t y1 = std::min<int32_t>(height, y_end);
  if (y0 >= y1) {
    return true;  // An empty strip: nothing to blur.
  }
  HWY_DYNAMIC_DISPATCH(StackBlurHorizontalKernel)
  (src, src_row_bytes, dst, dst_row_bytes, width, radius,
   static_cast<uint32_t>(StackBlurMulSum(radius)), StackBlurShrSum(radius), y0,
   y1);
  return true;
}

bool StackBlurVertical(uint8_t* dst, size_t row_bytes, int32_t width,
                       int32_t height, int32_t radius, int32_t x_begin,
                       int32_t x_end) {
  // Same contract as FillSolidSpans: the caller checked the canvas'
  // accelerator setting.
  if (!Available()) {
    return false;
  }
  if (dst == nullptr || width <= 0 || height <= 0 || radius < 2 ||
      radius > 254 || row_bytes < static_cast<size_t>(width) * 4) {
    return false;
  }
  const int32_t x0 = std::max<int32_t>(0, x_begin);
  const int32_t x1 = std::min<int32_t>(width, x_end);
  if (x0 >= x1) {
    return true;  // An empty strip: nothing to blur.
  }
  HWY_DYNAMIC_DISPATCH(StackBlurVerticalKernel)
  (dst, row_bytes, height, radius,
   static_cast<uint32_t>(StackBlurMulSum(radius)), StackBlurShrSum(radius), x0,
   x1);
  return true;
}

bool TintShadowRows(uint8_t* dst_base, size_t row_bytes, int32_t width,
                    int32_t height, uint32_t shadow_color) {
  // Same contract as FillSolidSpans: the caller checked the canvas'
  // accelerator setting.
  if (!Available()) {
    return false;
  }
  if (dst_base == nullptr || width <= 0 || height <= 0 ||
      row_bytes < static_cast<size_t>(width) * 4) {
    return false;
  }
  const uint32_t color_a = ColorGetA(shadow_color);
  // The color word's channels in memory order, without the alpha.
  const uint32_t rgb_word = PMColorSwapRB(shadow_color) & 0x00ffffffu;
  for (int32_t y = 0; y < height; y++) {
    HWY_DYNAMIC_DISPATCH(TintShadowRowKernel)
    (dst_base + static_cast<size_t>(y) * row_bytes, static_cast<size_t>(width),
     rgb_word, color_a);
  }
  return true;
}

bool MorphHorizontalRows(const uint8_t* src, size_t src_row_bytes, uint8_t* dst,
                         size_t dst_row_bytes, int32_t width, int32_t height,
                         int32_t radius, bool dilate, int32_t y_begin,
                         int32_t y_end) {
  // Same contract as FillSolidSpans: the caller checked the canvas'
  // accelerator setting.
  if (!Available()) {
    return false;
  }
  // width <= 1 degenerates to the identity (the radius clamps to 0), which
  // the caller's scalar procs already handle; the size guard keeps the
  // kernel's scratch buffers bounded.
  if (src == nullptr || dst == nullptr || width <= 1 || height <= 0 ||
      radius <= 0 || radius > (1 << 20) ||
      src_row_bytes < static_cast<size_t>(width) * 4 ||
      dst_row_bytes < static_cast<size_t>(width) * 4 ||
      static_cast<int64_t>(width) + 2 * radius > (1 << 27)) {
    return false;
  }
  const int32_t y0 = std::max<int32_t>(0, y_begin);
  const int32_t y1 = std::min<int32_t>(height, y_end);
  if (y0 >= y1) {
    return true;
  }
  if (radius > width - 1) {
    radius = width - 1;
  }
  HWY_DYNAMIC_DISPATCH(MorphHorizontalKernel)
  (src, src_row_bytes, dst, dst_row_bytes, width, height, radius,
   dilate ? 1 : 0, y0, y1);
  return true;
}

bool MorphVerticalRows(const uint8_t* src, size_t src_row_bytes, uint8_t* dst,
                       size_t dst_row_bytes, int32_t width, int32_t height,
                       int32_t radius, bool dilate, int32_t x_begin,
                       int32_t x_end) {
  // Same contract as FillSolidSpans: the caller checked the canvas'
  // accelerator setting.
  if (!Available()) {
    return false;
  }
  // height <= 1 degenerates to the identity along the pass direction.
  if (src == nullptr || dst == nullptr || width <= 0 || height <= 1 ||
      radius <= 0 || radius > (1 << 20) ||
      src_row_bytes < static_cast<size_t>(width) * 4 ||
      dst_row_bytes < static_cast<size_t>(width) * 4 ||
      static_cast<int64_t>(height) + 2 * radius > (1 << 27)) {
    return false;
  }
  const int32_t x0 = std::max<int32_t>(0, x_begin);
  const int32_t x1 = std::min<int32_t>(static_cast<int32_t>(width) * 4, x_end);
  if (x0 >= x1) {
    return true;
  }
  if (radius > height - 1) {
    radius = height - 1;
  }
  HWY_DYNAMIC_DISPATCH(MorphVerticalKernel)
  (src, src_row_bytes, dst, dst_row_bytes, width, height, radius,
   dilate ? 1 : 0, x0, x1);
  return true;
}

bool BlendColorFilterRow(uint32_t* words, size_t count, uint32_t color_pm,
                         BlendMode mode) {
  // Same contract as FillSolidSpans: the caller checked the canvas'
  // accelerator setting.
  if (!Available() || words == nullptr || count == 0) {
    return false;
  }
  if (mode == BlendMode::kSrcOver) {
    // The exact row SrcOver kernel, where the solid one truncates: a run
    // of the filter's color is its source, like the staged filter path.
    const VariableKernelFn src_over =
        HWY_DYNAMIC_DISPATCH(VariableRunSrcOverKernel);
    alignas(64) uint32_t color_row[kStagedChunk];
    const uint32_t word = PMColorSwapRB(color_pm);
    for (int32_t k = 0; k < kStagedChunk; k++) {
      color_row[k] = word;
    }
    for (size_t off = 0; off < count; off += kStagedChunk) {
      src_over(reinterpret_cast<uint8_t*>(words + off),
               reinterpret_cast<const uint8_t*>(color_row),
               std::min(static_cast<size_t>(kStagedChunk), count - off));
    }
    return true;
  }
  const RunKernelFn kernel = SelectRunKernel(mode);
  if (kernel == nullptr) {
    return false;
  }
  kernel(reinterpret_cast<uint8_t*>(words), count, color_pm);
  return true;
}

bool ApplyMatrixColorFilterRow(uint32_t* words, size_t count,
                               const int16_t* matrix) {
  // Same contract as FillSolidSpans: the caller checked the canvas'
  // accelerator setting.
  if (!Available() || words == nullptr || matrix == nullptr || count == 0) {
    return false;
  }
  // kRGBA memory words against the PMColor convention: the kernel swaps.
  HWY_DYNAMIC_DISPATCH(MatrixColorFilterRowKernel)
  (words, count, matrix, GetUnPreMultiplyScaleTable(), 1);
  return true;
}

bool ApplyGammaColorFilterRow(uint32_t* words, size_t count,
                              const uint8_t* lut) {
  // Same contract as FillSolidSpans: the caller checked the canvas'
  // accelerator setting.
  if (!Available() || words == nullptr || lut == nullptr || count == 0) {
    return false;
  }
  HWY_DYNAMIC_DISPATCH(GammaColorFilterRowKernel)
  (words, count, lut, GetUnPreMultiplyScaleTable(), 1);
  return true;
}

bool MaskFilterStyleRows(const uint8_t* raw, size_t raw_row_bytes,
                         uint8_t* blurred, size_t row_bytes, int32_t width,
                         int32_t height, BlurStyle style) {
  // Same contract as FillSolidSpans: the caller checked the canvas'
  // accelerator setting.
  if (!Available() || raw == nullptr || blurred == nullptr || width <= 0 ||
      height <= 0 || raw_row_bytes < static_cast<size_t>(width) * 4 ||
      row_bytes < static_cast<size_t>(width) * 4 ||
      (style != BlurStyle::kSolid && style != BlurStyle::kOuter &&
       style != BlurStyle::kInner)) {
    return false;
  }
  HWY_DYNAMIC_DISPATCH(MaskStyleKernel)
  (raw, raw_row_bytes, blurred, row_bytes, width, height,
   static_cast<int32_t>(style), InnerMaskScaleTable());
  return true;
}

}  // namespace sw_accel
}  // namespace skity
