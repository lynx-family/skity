// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <cstdint>

#ifdef SKITY_SW_ACCEL

#include <stdint.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <skity/effect/color_filter.hpp>
#include <skity/effect/image_filter.hpp>
#include <skity/effect/mask_filter.hpp>
#include <skity/effect/shader.hpp>
#include <skity/graphic/bitmap.hpp>
#include <skity/graphic/paint.hpp>
#include <skity/render/canvas.hpp>
#include <skity/text/font.hpp>
#include <skity/text/text_blob.hpp>
#include <vector>

#include "src/effect/color_filter_base.hpp"
#include "src/graphic/bitmap_sampler.hpp"
#include "src/graphic/blend_mode_priv.hpp"
#include "src/graphic/color_priv.hpp"
#include "src/render/sw/accel/sw_accel.hpp"
#include "src/render/sw/accel/sw_accel_blend.hpp"
#include "src/render/sw/sw_glyph_atlas.hpp"
#include "src/render/sw/sw_render_target.hpp"
#include "src/render/sw/sw_stack_blur.hpp"
#include "src/text/scaler_context_desc.hpp"

namespace {

using skity::BlendMode;
using skity::Span;
using skity::sw_accel::FillSolidSpans;

// The canvas settings of a legacy arm: it draws through the scalar paths of
// the same binary, on a single thread.
constexpr skity::SoftwareCanvasOptions kScalarCanvas{false, 1};

uint32_t NextRandom(uint32_t& state) {
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return state;
}

uint32_t RandomColor(uint32_t& state) {
  const uint32_t a = NextRandom(state) % 256;
  const uint32_t r = NextRandom(state) % (a + 1);
  const uint32_t g = NextRandom(state) % (a + 1);
  const uint32_t b = NextRandom(state) % (a + 1);
  return (a << 24) | (r << 16) | (g << 8) | b;
}

// Scalar twin of the full-coverage solid kernels: their truncating formula.
// Takes and returns memory words (0xAABBGGRR, ColorType::kRGBA layout) like
// the kernels do.
uint32_t ReferenceBlend(BlendMode mode, uint32_t src_pm, uint32_t dst_mem) {
  return skity::PMColorSwapRB(skity::sw_accel::CoeffBlendPM(
      src_pm, skity::PMColorSwapRB(dst_mem), mode));
}

// The scalar brush's chain for a partially covered pixel: blend the full
// color, then interpolate with dst by the coverage. Memory words in and out.
uint32_t ReferenceCover(BlendMode mode, uint32_t src_pm, uint32_t dst_mem,
                        uint8_t cover) {
  const uint32_t dst_pm = skity::PMColorSwapRB(dst_mem);
  return skity::PMColorSwapRB(skity::ApplyCoverage(
      skity::PorterDuffBlend(src_pm, dst_pm, mode), dst_pm, cover));
}

constexpr int32_t kWidth = 64;
constexpr int32_t kHeight = 5;

void FillReference(std::vector<uint32_t>& bitmap, int32_t width, int32_t height,
                   const std::vector<Span>& spans, BlendMode mode,
                   uint32_t src_pm) {
  for (const Span& span : spans) {
    int32_t x = span.x;
    int32_t y = span.y;
    int32_t len = span.len;
    if (y < 0 || y >= height || x >= width || len <= 0 || span.cover <= 0) {
      continue;
    }
    if (x < 0) {
      len += x;
      x = 0;
    }
    if (x + len > width) {
      len = width - x;
    }
    const int32_t cover = span.cover > 255 ? 255 : span.cover;
    for (int32_t i = 0; i < len; i++) {
      size_t idx = static_cast<size_t>(y) * width + x + i;
      bitmap[idx] = cover == 255 ? ReferenceBlend(mode, src_pm, bitmap[idx])
                                 : ReferenceCover(mode, src_pm, bitmap[idx],
                                                  static_cast<uint8_t>(cover));
    }
  }
}

// The accelerated words against the reference: bit-exact except kSoftLight,
// whose NEON Sqrt is an rsqrte approximation (+/-1 per channel). Only the
// full-coverage kernels take that liberty; partial coverage is the brush's
// own chain.
void ExpectSolidReference(const std::vector<uint32_t>& expect,
                          const std::vector<uint32_t>& actual, BlendMode mode,
                          const char* what) {
  if (mode != BlendMode::kSoftLight) {
    ASSERT_EQ(expect, actual) << what;
    return;
  }
  for (size_t i = 0; i < expect.size(); i++) {
    for (int shift = 0; shift < 32; shift += 8) {
      const int32_t d = static_cast<int32_t>((expect[i] >> shift) & 0xff) -
                        static_cast<int32_t>((actual[i] >> shift) & 0xff);
      ASSERT_LE(d < 0 ? -d : d, 1)
          << what << " pixel " << i << " shift " << shift;
    }
  }
}

std::vector<Span> RandomSpans(uint32_t& state) {
  std::vector<Span> spans;
  for (int y = 0; y < kHeight; y++) {
    int32_t x = static_cast<int32_t>(NextRandom(state) % 20) - 4;
    while (x < kWidth) {
      int32_t len = static_cast<int32_t>(NextRandom(state) % 30) + 1;
      spans.push_back(
          Span{x, y, len, static_cast<int32_t>(NextRandom(state) % 256)});
      x += len + static_cast<int32_t>(NextRandom(state) % 4) - 1;
    }
  }
  return spans;
}

std::vector<BlendMode> AllBlendModes() {
  std::vector<BlendMode> modes;
  for (int m = 0; m <= static_cast<int>(BlendMode::kLastMode); m++) {
    modes.push_back(static_cast<BlendMode>(m));
  }
  return modes;
}

}  // namespace

TEST(SWAccel, ValidatePasses) {
  EXPECT_TRUE(skity::sw_accel::Validate());
  EXPECT_TRUE(skity::sw_accel::Available());
}

TEST(SWAccel, SolidSpansMatchScalarReference) {
  uint32_t state = 0x9e3779b9u;
  // Every blend mode, kClear through kLuminosity: coeff modes in integer
  // SIMD, advanced modes in f32 SIMD against the WGSL-aligned scalar
  // reference. kSoftLight carries a +/-1 tolerance (Highway's NEON Sqrt is
  // an rsqrte approximation); everything else is bit-exact.
  std::vector<BlendMode> modes;
  for (int m = 0; m <= static_cast<int>(BlendMode::kLastMode); m++) {
    modes.push_back(static_cast<BlendMode>(m));
  }
  const uint32_t edge_colors[] = {0x00000000u, 0xffffffffu, 0x80404040u};

  for (int round = 0; round < 20; round++) {
    for (BlendMode mode : modes) {
      std::vector<uint32_t> actual(kWidth * kHeight);
      std::vector<uint32_t> expect(kWidth * kHeight);
      for (auto& px : expect) {
        px = RandomColor(state);
      }
      actual = expect;

      std::vector<Span> spans = RandomSpans(state);
      uint32_t src_pm =
          round % 3 == 0 ? edge_colors[round % 3] : RandomColor(state);
      ASSERT_TRUE(FillSolidSpans(
          mode, src_pm, reinterpret_cast<uint8_t*>(actual.data()), kWidth * 4,
          kWidth, kHeight, spans.data(), spans.size()));
      FillReference(expect, kWidth, kHeight, spans, mode, src_pm);
      ExpectSolidReference(expect, actual, mode, "round");
    }
  }
}

// The two ends of a kSrcOver source color are settled without the row: an
// opaque source is the result whatever the row holds, a fully transparent
// one (premul, so all zero) leaves the row as it is. Every other alpha
// blends by the scalar formula - the neighbors of the ends included - over
// row lengths around the vector sizes.
TEST(SWAccel, SolidSrcOverSettlesTheAlphaEndsWithoutTheRow) {
  const uint32_t alphas[] = {0u, 1u, 127u, 128u, 254u, 255u};
  const uint32_t colors[] = {0x000000u, 0x102030u, 0x808080u, 0xffffffu};
  const int32_t lengths[] = {1, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 33, 71};
  constexpr size_t kRow = 71;

  for (uint32_t a : alphas) {
    for (uint32_t rgb : colors) {
      // Premultiplied: no channel above the alpha.
      const uint32_t src_pm =
          (a << 24) | (std::min((rgb >> 16) & 0xffu, a) << 16) |
          (std::min((rgb >> 8) & 0xffu, a) << 8) | std::min(rgb & 0xffu, a);
      SCOPED_TRACE(testing::Message() << "src " << std::hex << src_pm);
      std::vector<uint32_t> row_a(kRow), row_b(kRow);
      for (size_t i = 0; i < kRow; i++) {
        row_a[i] = 0xff204060u ^ (static_cast<uint32_t>(i) * 0x01010101u);
        row_b[i] = i % 3 == 0 ? 0x00000000u : 0xffffffffu;
      }
      const std::vector<uint32_t> origins[2] = {row_a, row_b};
      const uint32_t source_mem = skity::PMColorSwapRB(src_pm);

      for (int32_t len : lengths) {
        SCOPED_TRACE(testing::Message() << "len " << len);
        std::vector<uint32_t>* rows[2] = {&row_a, &row_b};
        for (int which = 0; which < 2; which++) {
          *rows[which] = origins[which];
          const Span span{0, 0, len, 255};
          ASSERT_TRUE(FillSolidSpans(
              BlendMode::kSrcOver, src_pm,
              reinterpret_cast<uint8_t*>(rows[which]->data()), kRow * 4,
              static_cast<int32_t>(kRow), 1, &span, 1));
          for (size_t i = 0; i < kRow; i++) {
            const uint32_t origin = origins[which][i];
            if (static_cast<int32_t>(i) >= len) {
              EXPECT_EQ((*rows[which])[i], origin) << "past the span";
              continue;
            }
            EXPECT_EQ((*rows[which])[i],
                      ReferenceBlend(BlendMode::kSrcOver, src_pm, origin))
                << "pixel " << i << " row " << which;
            if (a == 255u) {
              EXPECT_EQ((*rows[which])[i], source_mem)
                  << "an opaque source is the result";
            } else if (a == 0u) {
              EXPECT_EQ((*rows[which])[i], origin)
                  << "a transparent source leaves the row";
            }
          }
        }
      }
    }
  }
}

TEST(SWAccel, SolidSpansClampOutOfBounds) {
  std::vector<uint32_t> actual(kWidth * kHeight, 0xff00ff00u);
  std::vector<uint32_t> expect = actual;
  // Out of bounds on every side; only the in-bounds slice may change.
  std::vector<Span> spans = {
      Span{-10, 2, 30, 255},
      Span{60, 2, 100, 255},
      Span{0, -3, 10, 255},
      Span{0, kHeight + 2, 10, 255},
  };
  ASSERT_TRUE(FillSolidSpans(BlendMode::kSrcOver, 0xffffffffu,
                             reinterpret_cast<uint8_t*>(actual.data()),
                             kWidth * 4, kWidth, kHeight, spans.data(),
                             spans.size()));
  FillReference(expect, kWidth, kHeight, spans, BlendMode::kSrcOver,
                0xffffffffu);
  EXPECT_EQ(expect, actual);
}

// Partial coverage for every mode: SrcOver through its cover kernel, the
// other modes through the brush's chain - long runs (several vector groups
// and a tail), runs shorter than a vector group, and the coverage edges.
// Partial spans are the scalar brush word for word.
TEST(SWAccel, SolidSpansPartialCoverageMatchesBrush) {
  constexpr int32_t kW = 1100;
  constexpr int32_t kH = 4;
  // 0 draws nothing; 300 clamps to full coverage.
  const int32_t covers[] = {0, 1, 2, 63, 64, 127, 128, 254, 255, 300};

  for (BlendMode mode : AllBlendModes()) {
    uint32_t state = 0x51ed270bu + static_cast<uint32_t>(mode);
    std::vector<uint32_t> expect(kW * kH);
    for (auto& px : expect) {
      px = RandomColor(state);
    }
    std::vector<uint32_t> actual = expect;

    std::vector<Span> spans;
    for (size_t c = 0; c < sizeof(covers) / sizeof(covers[0]); c++) {
      const int32_t cover = covers[c];
      const int32_t row = static_cast<int32_t>(c);
      // The whole row, a long run, a few pixels, and 1-3 pixel runs.
      spans.push_back(Span{0, row % kH, kW, cover});
      spans.push_back(Span{17, (row + 1) % kH, 700, cover});
      spans.push_back(Span{100 + row * 11, (row + 2) % kH, 7, cover});
      spans.push_back(Span{300 + row * 13, (row + 3) % kH, row % 4, cover});
    }
    const uint32_t src_pm = RandomColor(state);

    ASSERT_TRUE(FillSolidSpans(mode, src_pm,
                               reinterpret_cast<uint8_t*>(actual.data()),
                               kW * 4, kW, kH, spans.data(), spans.size()));
    FillReference(expect, kW, kH, spans, mode, src_pm);
    EXPECT_EQ(expect, actual) << static_cast<int>(mode);
  }
}

// Largest per-channel distance between two pixel words.
uint32_t ChannelDiff(uint32_t a, uint32_t b) {
  uint32_t max_diff = 0;
  for (int shift = 0; shift < 32; shift += 8) {
    const uint32_t x = (a >> shift) & 0xff;
    const uint32_t y = (b >> shift) & 0xff;
    max_diff = std::max(max_diff, x > y ? x - y : y - x);
  }
  return max_diff;
}

// The premul pixel words of a bitmap.
std::vector<uint32_t> Words(const skity::Bitmap& bitmap) {
  const uint32_t* base =
      reinterpret_cast<const uint32_t*>(bitmap.GetPixelAddr());
  return std::vector<uint32_t>(
      base, base + static_cast<size_t>(bitmap.Width()) * bitmap.Height());
}

// Antialiased solid fills through the canvas. Every edge span of a
// fractional shape carries partial coverage, and so does every span under an
// antialiased clip; either used to send the whole draw back to the scalar
// brush. The kernels take these draws now: the full-coverage interior
// rounds like every other accelerated fill (within 1 per channel of the
// brush, 2 for kSoftLight's approximate NEON Sqrt), the partial spans are
// the brush's own chain.
TEST(SWAccel, SolidCanvasAntialiasedFillFollowsScalarBrush) {
  constexpr int32_t kW = 96;
  constexpr int32_t kH = 48;
  auto draw = [&](skity::Canvas* canvas, BlendMode mode) {
    skity::Paint paint;
    paint.SetAntiAlias(true);
    paint.SetColor(skity::ColorSetARGB(255, 70, 130, 180));
    canvas->DrawRect(skity::Rect::MakeXYWH(0.f, 0.f, kW, kH), paint);
    paint.SetBlendMode(mode);
    paint.SetColor(skity::ColorSetARGB(140, 30, 200, 90));
    // A fractional rect (all four edges antialiased) and a circle.
    canvas->DrawRect(skity::Rect::MakeXYWH(3.3f, 2.6f, 40.4f, 30.2f), paint);
    canvas->DrawCircle(70.4f, 24.35f, 15.6f, paint);
    // An integer rect under an antialiased clip: partial spans only.
    canvas->Save();
    skity::Path clip;
    clip.AddRect(skity::Rect::MakeXYWH(6.6f, 5.4f, 30.2f, 20.8f));
    canvas->ClipPath(clip);
    canvas->DrawRect(skity::Rect::MakeXYWH(0.f, 0.f, 60.f, 40.f), paint);
    canvas->Restore();
  };

  for (BlendMode mode : AllBlendModes()) {
    skity::Bitmap scalar(kW, kH, skity::AlphaType::kPremul_AlphaType);
    draw(skity::Canvas::MakeSoftwareCanvas(&scalar, kScalarCanvas).get(), mode);
    skity::Bitmap accel(kW, kH, skity::AlphaType::kPremul_AlphaType);
    draw(skity::Canvas::MakeSoftwareCanvas(&accel).get(), mode);

    const std::vector<uint32_t> scalar_words = Words(scalar);
    const std::vector<uint32_t> accel_words = Words(accel);
    ASSERT_EQ(scalar_words.size(), accel_words.size());
    const uint32_t tolerance = mode == BlendMode::kSoftLight ? 2u : 1u;
    for (size_t i = 0; i < scalar_words.size(); i++) {
      ASSERT_LE(ChannelDiff(scalar_words[i], accel_words[i]), tolerance)
          << "mode " << static_cast<int>(mode) << " pixel " << i;
    }
  }
}

// A shape made of partial spans only - a half-pixel-tall rect - renders
// word for word like the scalar brush in every mode, including the modes
// whose kernels round differently from the brush at full coverage: AA edge
// pixels never pick up the kernels' rounding.
TEST(SWAccel, SolidCanvasPartialSpansMatchScalarBrush) {
  constexpr int32_t kW = 80;
  constexpr int32_t kH = 24;
  auto draw = [&](skity::Canvas* canvas, BlendMode mode) {
    skity::Paint paint;
    paint.SetAntiAlias(true);
    paint.SetColor(skity::ColorSetARGB(128, 40, 90, 200));
    canvas->DrawRect(skity::Rect::MakeXYWH(0.f, 0.f, kW, kH), paint);
    paint.SetBlendMode(mode);
    paint.SetColor(skity::ColorSetARGB(200, 250, 30, 120));
    // Half a pixel tall, starting at a fractional x: partial spans only.
    canvas->DrawRect(skity::Rect::MakeXYWH(4.5f, 10.25f, 60.f, 0.5f), paint);
    // A vertical hairline: one partial span per row.
    canvas->DrawRect(skity::Rect::MakeXYWH(30.25f, 2.f, 0.5f, 20.f), paint);
  };

  for (BlendMode mode : AllBlendModes()) {
    skity::Bitmap scalar(kW, kH, skity::AlphaType::kPremul_AlphaType);
    draw(skity::Canvas::MakeSoftwareCanvas(&scalar, kScalarCanvas).get(), mode);
    skity::Bitmap accel(kW, kH, skity::AlphaType::kPremul_AlphaType);
    draw(skity::Canvas::MakeSoftwareCanvas(&accel).get(), mode);
    EXPECT_EQ(Words(scalar), Words(accel)) << static_cast<int>(mode);
  }
}

TEST(SWAccel, SupportsSolidModeCoversEveryMode) {
  // The kernel table is complete: every BlendMode value is supported.
  for (int m = 0; m <= static_cast<int>(BlendMode::kLastMode); m++) {
    EXPECT_TRUE(skity::sw_accel::SupportsSolidMode(static_cast<BlendMode>(m)));
  }
}

// ---------------------------------------------------------------------------
// Gradient kernels
// ---------------------------------------------------------------------------

namespace {

constexpr float kTestNearlyZero = 1.0f / (1 << 12);

// Independent scalar mirror of the legacy gradient chain, written from the
// GradientColorBrush source (LerpColor + Color4fToColor + ColorToPMColor +
// the brush coverage fold). Produces the same memory word (0xAABBGGRR)
// FillGradientSpans stores for kSrc.
struct TestGradient {
  // The GradientParams types: 0 linear, 1 radial, 2 sweep, 3 conical general,
  // 4 conical on concentric circles, 5 conical on equal radii.
  int type = 0;
  float m[6] = {};
  skity::TileMode tile = skity::TileMode::kClamp;
  std::vector<float> offsets;  // empty = uniform stops
  std::vector<skity::Color4f> colors;
  // True when colors is premultiplied already (the non-zero interpolation
  // flag): the chain quantizes it without the trailing premul.
  bool premul_stops = false;

  // Sweep: the arc bias / scale pair of MakeSweepFull.
  float sweep_bias = 0.f;
  float sweep_scale = 0.f;
  // Conical: the case map and the scalars of the case, classified like the
  // scalar brush does.
  float n[6] = {};
  float conical_f = 0.f;
  float conical_r1sq = 0.f;
  int conical_r1_kind = 0;
  int conical_swap01 = 0;
  float conical_scale = 0.f;
  float conical_sign = 0.f;
  float conical_bias = 0.f;
  float conical_c0x = 0.f;
  float conical_c0y = 0.f;
  float conical_r2 = 0.f;
};

// The gradient parameter t of the legacy chain at one pixel center. NaN
// marks a pixel the legacy chain paints transparent before the stop lookup
// (a conical discriminant or xt below zero).
float TestGradientT(const TestGradient& g, float fx, float fy) {
  const float u = fx * g.m[0] + fy * g.m[1] + g.m[2];
  if (g.type == 0) {
    return u;
  }
  const float v = fx * g.m[3] + fy * g.m[4] + g.m[5];
  if (g.type == 1) {
    return std::sqrt(u * u + v * v);
  }
  if (g.type == 2) {
    constexpr float k1Over2Pi = 0.1591549430918f;
    return (std::atan2(-v, -u) * k1Over2Pi + 0.5f + g.sweep_bias) *
           g.sweep_scale;
  }
  if (g.type == 4) {
    const float px = (u - g.conical_c0x) * g.conical_scale;
    const float py = (v - g.conical_c0y) * g.conical_scale;
    return (std::sqrt(px * px + py * py) - g.conical_bias) * g.conical_sign;
  }
  const float u2 = u * g.n[0] + v * g.n[1] + g.n[2];
  const float v2 = u * g.n[3] + v * g.n[4] + g.n[5];
  if (g.type == 5) {
    const float disc = g.conical_r2 - v2 * v2;
    if (disc < 0.f) {
      return std::numeric_limits<float>::quiet_NaN();
    }
    return u2 + std::sqrt(disc);
  }
  // General two-point conical, in the legacy branch order.
  float xt = -1.f;
  if (g.conical_r1_kind == 0) {
    xt = (u2 * u2 + v2 * v2) / 2;
  } else {
    const float m = g.conical_r1sq - 1.f;
    const float delta = m * v2 * v2 + g.conical_r1sq * u2 * u2;
    if (g.conical_r1_kind == 1) {
      xt = (std::sqrt(delta) - u2) / m;
    } else if (delta > 0.f) {
      const float xt1 = (std::sqrt(delta) - u2) / m;
      const float xt2 = (-std::sqrt(delta) - u2) / m;
      xt = 1.f - g.conical_f < 0 ? std::min(xt1, xt2) : std::max(xt1, xt2);
    }
    if (xt < 0.f) {
      return std::numeric_limits<float>::quiet_NaN();
    }
  }
  float t = g.conical_f + (1.f - g.conical_f) * xt;
  if (g.conical_swap01 != 0) {
    t = 1.f - t;
  }
  return t;
}

float RemapTileRef(float t, skity::TileMode mode) {
  if (mode == skity::TileMode::kClamp) {
    t = std::min(1.f, std::max(0.f, t));
  } else if (mode == skity::TileMode::kRepeat) {
    t = t - std::floor(t);
  } else if (mode == skity::TileMode::kMirror) {
    float t1 = t - 1;
    float t2 = t1 - 2 * std::floor(t1 * 0.5f) - 1;
    t = std::abs(t2);
  }
  return t;
}

skity::Color4f LerpColorRef(const TestGradient& g, float t) {
  if (std::abs(t) <= kTestNearlyZero) {
    t = 0.0f;
  } else if (std::abs(t - 1.0f) <= kTestNearlyZero) {
    t = 1.0f;
  }
  if (g.tile == skity::TileMode::kDecal && (t < 0.0f || t >= 1.0f)) {
    return skity::Color4f{};
  }
  t = RemapTileRef(t, g.tile);
  const int32_t count = static_cast<int32_t>(g.colors.size());
  const bool has_off = !g.offsets.empty();
  if (has_off && t <= g.offsets[0]) {
    return g.colors[0];
  }
  const float step = 1.f / (count - 1);
  int32_t i = 0;
  float start = 0.f;
  float end = 0.f;
  for (i = 0; i < count - 1; i++) {
    start = has_off ? g.offsets[i] : step * i;
    end = has_off ? g.offsets[i + 1] : step * (i + 1);
    if (t >= start && t <= end) {
      break;
    }
  }
  if (i == count - 1) {
    return g.colors[count - 1];
  }
  float total = end - start;
  float value = t - start;
  float mix = 0.5f;
  if (total > 0) {
    mix = value / total;
  }
  return g.colors[i] * (1 - mix) + g.colors[i + 1] * mix;
}

uint32_t GradientWordAtRef(const TestGradient& g, float t) {
  const skity::Color4f c = LerpColorRef(g, t);
  const float rgba[4] = {c.r, c.g, c.b, c.a};
  uint32_t ch[4];
  for (int i = 0; i < 4; i++) {
    ch[i] =
        static_cast<uint32_t>(std::min(255.f, std::max(0.f, rgba[i] * 255.f)));
  }
  if (g.premul_stops) {
    for (int i = 0; i < 3; i++) {
      ch[i] = std::min(ch[i], ch[3]);
    }
  } else if (ch[3] != 255) {
    for (int i = 0; i < 3; i++) {
      ch[i] = skity::MulDiv255Round(ch[i], ch[3]);
    }
  }
  return ch[0] | (ch[1] << 8) | (ch[2] << 16) | (ch[3] << 24);
}

// The fetched word (premul, memory order 0xAABBGGRR) of the gradient at one
// pixel at full coverage; 0 where the chain paints transparent before the
// stop lookup.
uint32_t GradientWordRef(const TestGradient& g, int32_t x, int32_t y) {
  const float t = TestGradientT(g, x + 0.5f, y + 0.5f);
  if (std::isnan(t)) {
    return 0;  // transparent before the stop lookup
  }
  return GradientWordAtRef(g, t);
}

// The scalar brush's write-side coverage step on a kSrc pixel: the fetched
// word replaces the destination at full coverage and interpolates the
// destination toward itself otherwise.
uint32_t ApplyCoverRef(uint32_t src_mem, uint32_t dst_mem, uint8_t cover) {
  return skity::PMColorSwapRB(skity::ApplyCoverage(
      skity::PMColorSwapRB(src_mem), skity::PMColorSwapRB(dst_mem), cover));
}

skity::sw_accel::GradientParams ToParams(const TestGradient& g,
                                         std::vector<float>* seg_start,
                                         std::vector<float>* seg_end,
                                         std::vector<float>* colors,
                                         std::vector<uint32_t>* lut) {
  const int32_t count = static_cast<int32_t>(g.colors.size());
  const bool has_off = !g.offsets.empty();
  const float step = 1.f / (count - 1);
  seg_start->resize(static_cast<size_t>(count) - 1);
  seg_end->resize(static_cast<size_t>(count) - 1);
  for (int32_t i = 0; i < count - 1; i++) {
    (*seg_start)[i] = has_off ? g.offsets[i] : step * i;
    (*seg_end)[i] = has_off ? g.offsets[i + 1] : step * (i + 1);
  }
  colors->clear();
  for (const skity::Color4f& c : g.colors) {
    colors->push_back(c.r);
    colors->push_back(c.g);
    colors->push_back(c.b);
    colors->push_back(c.a);
  }
  skity::sw_accel::GradientParams p{};
  p.type = g.type;
  p.m00 = g.m[0];
  p.m01 = g.m[1];
  p.m02 = g.m[2];
  p.m10 = g.m[3];
  p.m11 = g.m[4];
  p.m12 = g.m[5];
  p.tile_mode = static_cast<int32_t>(g.tile);
  p.sweep_bias = g.sweep_bias;
  p.sweep_scale = g.sweep_scale;
  p.n00 = g.n[0];
  p.n01 = g.n[1];
  p.n02 = g.n[2];
  p.n10 = g.n[3];
  p.n11 = g.n[4];
  p.n12 = g.n[5];
  p.conical_f = g.conical_f;
  p.conical_r1sq = g.conical_r1sq;
  p.conical_r1_kind = g.conical_r1_kind;
  p.conical_swap01 = g.conical_swap01;
  p.conical_scale = g.conical_scale;
  p.conical_sign = g.conical_sign;
  p.conical_bias = g.conical_bias;
  p.conical_c0x = g.conical_c0x;
  p.conical_c0y = g.conical_c0y;
  p.conical_r2 = g.conical_r2;
  p.use_offsets = has_off;
  p.first_offset = has_off ? g.offsets.front() : 0.f;
  p.premul_stops = g.premul_stops;
  p.color_count = count;
  p.seg_start = seg_start->data();
  p.seg_end = seg_end->data();
  p.colors = colors->data();
  lut->resize(512);
  if (!skity::sw_accel::BuildGradientLUT(p, lut->data())) {
    return p;
  }
  p.lut = lut->data();
  p.lut_entries = static_cast<int32_t>(lut->size());
  return p;
}

TestGradient RandomGradient(uint32_t& state) {
  TestGradient g;
  g.type = NextRandom(state) % 2;
  for (float& v : g.m) {
    v = (static_cast<int32_t>(NextRandom(state) % 4001) - 2000) / 20000.f;
  }
  // Keep one entry big enough that t sweeps well past [0, 1] over a row.
  g.m[NextRandom(state) % (g.type == 1 ? 3 : 2)] +=
      (static_cast<int32_t>(NextRandom(state) % 4001) + 1000) / 20000.f;
  const skity::TileMode tiles[] = {
      skity::TileMode::kClamp, skity::TileMode::kRepeat,
      skity::TileMode::kMirror, skity::TileMode::kDecal};
  g.tile = tiles[NextRandom(state) % 4];
  const int32_t count = 2 + static_cast<int32_t>(NextRandom(state) % 5);
  const bool has_off = NextRandom(state) % 2 == 0;
  if (has_off) {
    float prev = static_cast<int32_t>(NextRandom(state) % 20) / 100.f;
    for (int32_t i = 0; i < count; i++) {
      // Strictly increasing (duplicate offsets / hard stops are baked into
      // the LUT like any other stop; their edge spreads over at most one
      // 1/255 grid cell, which the tolerance below absorbs).
      const float next = prev + 0.08f + (NextRandom(state) % 10) / 100.f;
      g.offsets.push_back(std::min(prev, 1.f));
      prev = std::min(next, 1.f);
    }
  }
  for (int32_t i = 0; i < count; i++) {
    const float a = 0.2f + (NextRandom(state) % 81) / 100.f;
    const float r = (NextRandom(state) % 256) / 255.f * a;
    const float gg = (NextRandom(state) % 256) / 255.f * a;
    const float b = (NextRandom(state) % 256) / 255.f * a;
    g.colors.push_back(skity::Color4f{r, gg, b, a});
  }
  return g;
}

// Random stops on a new gradient; shared by the sweep and conical
// generators.
void PushRandomStops(uint32_t* state, TestGradient* g) {
  const int32_t count = 2 + static_cast<int32_t>(NextRandom(*state) % 4);
  if (NextRandom(*state) % 2 == 0) {
    float prev = static_cast<int32_t>(NextRandom(*state) % 20) / 100.f;
    for (int32_t i = 0; i < count; i++) {
      const float next = prev + 0.08f + (NextRandom(*state) % 10) / 100.f;
      g->offsets.push_back(std::min(prev, 1.f));
      prev = std::min(next, 1.f);
    }
  }
  for (int32_t i = 0; i < count; i++) {
    const float a = 0.2f + (NextRandom(*state) % 81) / 100.f;
    const float r = (NextRandom(*state) % 256) / 255.f * a;
    const float gg = (NextRandom(*state) % 256) / 255.f * a;
    const float b = (NextRandom(*state) % 256) / 255.f * a;
    g->colors.push_back(skity::Color4f{r, gg, b, a});
  }
}

// A random device-to-local map whose entries stay below 0.1 per pixel, with
// one of the first two made 0.05..0.25 so t sweeps across [0, 1] on a row.
void RandomSmallMap(uint32_t* state, float m[6]) {
  for (int i = 0; i < 6; i++) {
    m[i] = (static_cast<int32_t>(NextRandom(*state) % 4001) - 2000) / 20000.f;
  }
  m[NextRandom(*state) % 2] +=
      (static_cast<int32_t>(NextRandom(*state) % 4001) + 1000) / 20000.f;
}

TestGradient RandomSweep(uint32_t& state) {
  TestGradient g;
  g.type = 2;
  RandomSmallMap(&state, g.m);
  // The mapped points stay near the sweep center, so a row sweeps its
  // angles across the quadrants.
  const skity::TileMode tiles[] = {
      skity::TileMode::kClamp, skity::TileMode::kRepeat,
      skity::TileMode::kMirror, skity::TileMode::kDecal};
  g.tile = tiles[NextRandom(state) % 4];
  g.sweep_bias =
      (static_cast<int32_t>(NextRandom(state) % 2001) - 1000) / 1000.f;
  g.sweep_scale = 0.5f + (NextRandom(state) % 150) / 100.f;
  PushRandomStops(&state, &g);
  return g;
}

// The scalar brush's unit-x map between two points (PointsToUnit in
// sw_span_brush.cc), as the six entries the kernels read.
void UnitXMapRef(float ax, float ay, float bx, float by, float n[6]) {
  const float dx = bx - ax;
  const float dy = by - ay;
  const float length = std::sqrt(dx * dx + dy * dy);
  const float scale = length > 0 ? 1.f / length : 0;
  const float ux = dx * scale;
  const float uy = dy * scale;
  skity::Matrix rotate;
  rotate.SetScaleX(ux);
  rotate.SetSkewX(uy);
  rotate.SetSkewY(-uy);
  rotate.SetScaleY(ux);
  const skity::Matrix m = rotate * skity::Matrix::Scale(scale, scale) *
                          skity::Matrix::Translate(-ax, -ay);
  n[0] = m.GetScaleX();
  n[1] = m.GetSkewX();
  n[2] = m.GetTranslateX();
  n[3] = m.GetSkewY();
  n[4] = m.GetScaleY();
  n[5] = m.GetTranslateY();
}

// Builds a conical TestGradient from two circles, classified exactly like
// the scalar brush (ConicalGradientColorBrush::OnPreBrush). Returns false
// for what the accelerator declines: a negative radius, or concentric
// circles of one radius (transparent on the scalar path).
bool MakeConicalTest(float c0x, float c0y, float r0, float c1x, float c1y,
                     float r1, const float m[6], skity::TileMode tile,
                     TestGradient* out) {
  if (r0 < 0.f || r1 < 0.f) {
    return false;
  }
  const float dcx = c1x - c0x;
  const float dcy = c1y - c0y;
  const float delta_center = std::sqrt(dcx * dcx + dcy * dcy);
  const float delta_radius = std::abs(r1 - r0);
  out->type = 0;
  for (int i = 0; i < 6; i++) {
    out->m[i] = m[i];
  }
  out->tile = tile;
  if (delta_center < kTestNearlyZero) {
    if (delta_radius < kTestNearlyZero) {
      return false;
    }
    out->type = 4;
    out->conical_scale = 1.f / delta_radius;
    out->conical_sign = r1 < r0 ? -1.f : 1.f;
    out->conical_bias = r0 / delta_radius;
    out->conical_c0x = c0x;
    out->conical_c0y = c0y;
    return true;
  }
  if (delta_radius < kTestNearlyZero) {
    out->type = 5;
    UnitXMapRef(c0x, c0y, c1x, c1y, out->n);
    const float r = r0 / delta_center;
    out->conical_r2 = r * r;
    return true;
  }
  const bool swap01 = r1 < kTestNearlyZero;
  if (swap01) {
    std::swap(c0x, c1x);
    std::swap(c0y, c1y);
    std::swap(r0, r1);
  }
  const float f = r0 / (r0 - r1);
  const float cfx = c0x * (1.f - f) + c1x * f;
  const float cfy = c0y * (1.f - f) + c1y * f;
  const float tail_x = c1x - cfx;
  const float tail_y = c1y - cfy;
  const float r1n = r1 / std::sqrt(tail_x * tail_x + tail_y * tail_y);
  out->type = 3;
  out->conical_f = f;
  out->conical_r1sq = r1n * r1n;
  out->conical_r1_kind =
      std::abs(r1n - 1.f) < kTestNearlyZero ? 0 : (r1n > 1.f ? 1 : 2);
  out->conical_swap01 = swap01 ? 1 : 0;
  UnitXMapRef(cfx, cfy, c1x, c1y, out->n);
  return true;
}

TestGradient RandomConical(uint32_t& state) {
  const skity::TileMode tiles[] = {
      skity::TileMode::kClamp, skity::TileMode::kRepeat,
      skity::TileMode::kMirror, skity::TileMode::kDecal};
  const skity::TileMode tile = tiles[NextRandom(state) % 4];
  for (;;) {
    float m[6];
    RandomSmallMap(&state, m);
    const float c0x =
        (static_cast<int32_t>(NextRandom(state) % 2001) - 1000) / 1000.f;
    const float c0y =
        (static_cast<int32_t>(NextRandom(state) % 2001) - 1000) / 1000.f;
    float r0 = 0.1f + (NextRandom(state) % 140) / 100.f;
    const float c1x =
        c0x + (static_cast<int32_t>(NextRandom(state) % 101) - 20) / 40.f;
    const float c1y =
        c0y + (static_cast<int32_t>(NextRandom(state) % 101) - 20) / 40.f;
    float r1 = 0.1f + (NextRandom(state) % 140) / 100.f;
    // Now and then the ends swap (r1 collapsed to zero).
    if (NextRandom(state) % 6 == 0) {
      r1 = 0.f;
    }
    TestGradient g;
    if (!MakeConicalTest(c0x, c0y, r0, c1x, c1y, r1, m, tile, &g)) {
      continue;
    }
    PushRandomStops(&state, &g);
    return g;
  }
}

// Runs `g` through FillGradientSpans with kSrc - one full-coverage span and
// one random partial span per row - and compares every pixel with the scalar
// mirror within the LUT tolerance of 4 per channel. A partially covered span
// is the brush's write-side coverage of the fetched word, so the comparison
// is exact where the LUT is. Pixels whose t lands in the
// nearly-zero snap band around 1 under kRepeat follow the left-limit
// convention (see BuildGradientLUT) and are skipped. `exact` and `total`
// count the bit-identical and the compared pixels.
void CheckGradientFetch(const TestGradient& g, uint32_t* state, int round,
                        int64_t* exact, int64_t* total) {
  constexpr int32_t kW = 40;
  constexpr int32_t kH = 9;
  std::vector<uint32_t> bitmap(kW * kH, 0xdeadbeefu);
  std::vector<float> seg_start, seg_end, colors;
  std::vector<uint32_t> lut;
  const skity::sw_accel::GradientParams p =
      ToParams(g, &seg_start, &seg_end, &colors, &lut);
  ASSERT_NE(nullptr, p.lut);
  std::vector<Span> spans;
  for (int32_t y = 0; y < kH; y++) {
    spans.push_back(Span{0, y, kW, 255});
    spans.push_back(Span{static_cast<int32_t>(NextRandom(*state) % 10), y,
                         static_cast<int32_t>(NextRandom(*state) % 30) + 1,
                         static_cast<int32_t>(NextRandom(*state) % 256)});
  }
  ASSERT_TRUE(skity::sw_accel::FillGradientSpans(
      p, BlendMode::kSrc, reinterpret_cast<uint8_t*>(bitmap.data()), kW * 4, kW,
      kH, spans.data(), spans.size()));
  // Apply in span order like the fill does.
  std::vector<uint32_t> expect(kW * kH, 0xdeadbeefu);
  for (const Span& span : spans) {
    if (span.y < 0 || span.y >= kH || span.x >= kW || span.len <= 0) {
      continue;
    }
    for (int32_t i = 0; i < span.len && span.x + i < kW; i++) {
      uint32_t& dst = expect[static_cast<size_t>(span.y) * kW + span.x + i];
      dst = ApplyCoverRef(GradientWordRef(g, span.x + i, span.y), dst,
                          static_cast<uint8_t>(span.cover & 0xff));
    }
  }
  for (size_t i = 0; i < expect.size(); i++) {
    if (g.tile == skity::TileMode::kRepeat) {
      const int32_t dx = static_cast<int32_t>(i % kW);
      const int32_t dy = static_cast<int32_t>(i / kW);
      const float tv = TestGradientT(g, dx + 0.5f, dy + 0.5f);
      if (!std::isnan(tv) && std::abs(tv - 1.f) <= 4.f / (1 << 12)) {
        continue;
      }
    }
    *total += 1;
    if (expect[i] == bitmap[i]) {
      *exact += 1;
      continue;
    }
    for (int shift = 0; shift < 32; shift += 8) {
      const int32_t d = static_cast<int32_t>((expect[i] >> shift) & 0xff) -
                        static_cast<int32_t>((bitmap[i] >> shift) & 0xff);
      ASSERT_LE(d < 0 ? -d : d, 4) << "round " << round << " pixel " << i;
    }
  }
}

}  // namespace

// Fetch-level accuracy: kSrc isolates the fetched (premul, coverage folded)
// words, compared against the independent scalar mirror above. The LUT
// interpolation keeps the difference within about 2 per channel, and t is
// bit-identical for linear and radial gradients.
TEST(SWAccel, GradientFetchMatchesScalarReference) {
  uint32_t state = 0x85ebca6bu;
  int64_t exact = 0;
  int64_t total = 0;
  for (int round = 0; round < 60; round++) {
    CheckGradientFetch(RandomGradient(state), &state, round, &exact, &total);
  }
  // Sanity: the overwhelming majority is exact.
  EXPECT_GT(exact * 100 / total, 80);
}

// Sweep: the vector Atan2 differs from std::atan2 by a few ulps, which now
// and then moves a pixel into the neighboring LUT cell, so fewer pixels come
// out exact than with linear / radial gradients.
TEST(SWAccel, GradientSweepMatchesScalarReference) {
  uint32_t state = 0x9e3779b9u;
  int64_t exact = 0;
  int64_t total = 0;
  for (int round = 0; round < 60; round++) {
    CheckGradientFetch(RandomSweep(state), &state, round, &exact, &total);
  }
  EXPECT_GT(exact * 100 / total, 40) << "exact " << exact << "/" << total;
}

// Conical: every kernel case on every tile mode - the general case in its
// three root classes, concentric circles growing and shrinking, and equal
// radii - plus random draws with the ends swap. Transparent lanes (a
// negative discriminant or xt) must come out as the zero word.
TEST(SWAccel, GradientConicalMatchesScalarReference) {
  uint32_t state = 0x2545f491u;
  int64_t exact = 0;
  int64_t total = 0;
  // The rows (40 pixels wide, v within 0.14 of the circles' axis) cross the
  // circles, which all sit around the origin.
  const float m[6] = {0.04f, 0.f, -0.7f, 0.f, 0.04f, -0.2f};
  const skity::TileMode tiles[] = {
      skity::TileMode::kClamp, skity::TileMode::kRepeat,
      skity::TileMode::kMirror, skity::TileMode::kDecal};
  // c0 = (0, 0) r0 = 0.25, c1 = (1, 0) r1 = 0.75: two roots. r0 = 1 with r1
  // = 0: the ends swap and r1 renormalizes to one. r0 = 3 with r1 = 1: one
  // root. Concentric r0 = 0.2 -> r1 = 0.6 and back. Equal radii r = 0.1: a
  // strip narrower than the rows, so its transparent sides are drawn too.
  const float circles[6][6] = {
      {0.f, 0.f, 0.25f, 1.f, 0.f, 0.75f}, {0.f, 0.f, 1.f, 1.f, 0.f, 0.f},
      {0.f, 0.f, 3.f, 1.f, 0.f, 1.f},     {0.f, 0.f, 0.2f, 0.f, 0.f, 0.6f},
      {0.f, 0.f, 0.6f, 0.f, 0.f, 0.2f},   {0.f, 0.f, 0.1f, 1.f, 0.f, 0.1f}};
  int round = 0;
  for (const auto& c : circles) {
    for (skity::TileMode tile : tiles) {
      TestGradient g;
      ASSERT_TRUE(
          MakeConicalTest(c[0], c[1], c[2], c[3], c[4], c[5], m, tile, &g));
      PushRandomStops(&state, &g);
      CheckGradientFetch(g, &state, round++, &exact, &total);
    }
  }
  for (; round < 104; round++) {
    CheckGradientFetch(RandomConical(state), &state, round, &exact, &total);
  }
  EXPECT_GT(exact * 100 / total, 40) << "exact " << exact << "/" << total;
}

// Every mode must blend the very words the fetch produced: a kSrc run at
// full coverage captures the source row, so the fused, staged, HSL, kClear
// and kDst outputs must all equal the scalar reference of those words
// against the destination - bit-exactly for the integer coeff engines (the
// accelerator's truncating twin, which rounds a few modes differently from
// PorterDuffBlend) and the scalar HSL loops, within +/-1 per channel for the
// f32 advanced modes (the scalar reference contracts into fma while the
// intrinsics stay uncontracted - final rounding only; see
// ValidateGradientModes), +/-2 for SoftLight's approximate NEON Sqrt. A
// partially covered span is the scalar brush's chain whatever the mode, so
// there the bound is bit-exact: blend the same words at full coverage, then
// interpolate the destination by the cover. This locks the dispatch wiring,
// the chunked fetch -> blend handoff, the per-pixel-src engines and the
// write-side coverage end to end, including spans longer than the 512 pixel
// staging chunk.
TEST(SWAccel, GradientStagedModesBlendOwnFetch) {
  uint32_t state = 0xc2b2ae3du;
  constexpr int32_t kW = 1030;
  constexpr int32_t kH = 5;
  std::vector<BlendMode> modes;
  for (int m = 0; m <= static_cast<int>(BlendMode::kLastMode); m++) {
    modes.push_back(static_cast<BlendMode>(m));
  }

  for (int round = 0; round < 6; round++) {
    // Rounds 0-3 linear / radial, 4 sweep, 5 conical: the staged path must
    // fetch every gradient type with its own kernel.
    const TestGradient g = round < 4    ? RandomGradient(state)
                           : round == 4 ? RandomSweep(state)
                                        : RandomConical(state);
    std::vector<float> seg_start, seg_end, colors;
    std::vector<uint32_t> lut;
    const skity::sw_accel::GradientParams p =
        ToParams(g, &seg_start, &seg_end, &colors, &lut);
    ASSERT_NE(nullptr, p.lut);

    // The words every mode below blends.
    std::vector<Span> spans;
    for (int32_t y = 0; y < kH; y++) {
      spans.push_back(Span{0, y, kW, 255});
    }
    std::vector<uint32_t> fetched(kW * kH);
    ASSERT_TRUE(skity::sw_accel::FillGradientSpans(
        p, BlendMode::kSrc, reinterpret_cast<uint8_t*>(fetched.data()), kW * 4,
        kW, kH, spans.data(), spans.size()));

    for (const int32_t cover : {255, 137}) {
      for (Span& span : spans) {
        span.cover = cover;
      }
      for (BlendMode mode : modes) {
        std::vector<uint32_t> actual(kW * kH);
        for (auto& px : actual) {
          px = RandomColor(state);
        }
        const std::vector<uint32_t> dst = actual;
        ASSERT_TRUE(skity::sw_accel::FillGradientSpans(
            p, mode, reinterpret_cast<uint8_t*>(actual.data()), kW * 4, kW, kH,
            spans.data(), spans.size()));
        const int32_t tolerance = cover != 255                    ? 0
                                  : mode == BlendMode::kSoftLight ? 2
                                  : mode >= BlendMode::kOverlay   ? 1
                                                                  : 0;
        for (int32_t y = 0; y < kH; y++) {
          for (int32_t x = 0; x < kW; x++) {
            const size_t idx = static_cast<size_t>(y) * kW + x;
            // The reference takes the source as a PMColor word.
            const uint32_t src_pm = skity::PMColorSwapRB(fetched[idx]);
            uint32_t want;
            if (cover == 255) {
              want = ReferenceBlend(mode, src_pm, dst[idx]);
            } else {
              const uint32_t dst_pm = skity::PMColorSwapRB(dst[idx]);
              want = skity::PMColorSwapRB(skity::ApplyCoverage(
                  skity::PorterDuffBlend(src_pm, dst_pm, mode), dst_pm,
                  static_cast<uint8_t>(cover)));
            }
            const uint32_t got = actual[idx];
            if (tolerance == 0) {
              ASSERT_EQ(want, got)
                  << "round " << round << " cover " << cover << " mode "
                  << static_cast<int>(mode) << " pixel " << idx;
            } else {
              for (int shift = 0; shift < 32; shift += 8) {
                const int32_t d = static_cast<int32_t>((got >> shift) & 0xff) -
                                  static_cast<int32_t>((want >> shift) & 0xff);
                ASSERT_LE(d < 0 ? -d : d, tolerance)
                    << "round " << round << " cover " << cover << " mode "
                    << static_cast<int>(mode) << " pixel " << idx << " shift "
                    << shift;
              }
            }
          }
        }
      }
    }
  }
}

TEST(SWAccel, SupportsGradientModeCoversEveryMode) {
  // The staged path completes the table: every BlendMode value is served.
  for (int m = 0; m <= static_cast<int>(BlendMode::kLastMode); m++) {
    EXPECT_TRUE(
        skity::sw_accel::SupportsGradientMode(static_cast<BlendMode>(m)));
  }
}

namespace {

// A scene exercising every accelerated gradient type and configuration,
// the premultiplied-stop interpolation flag and the paint alpha.
void DrawGradientScene(skity::Canvas* canvas) {
  const skity::Vec4 lin_colors[] = {
      skity::Vec4{0.f, 1.f, 1.f, 0.f},
      skity::Vec4{0.f, 0.f, 1.f, 0.6f},
      skity::Vec4{1.f, 0.f, 0.f, 1.f},
  };
  const float lin_offsets[] = {0.15f, 0.55f, 0.9f};
  skity::Point pts[] = {{8.f, 8.f, 0.f, 1.f}, {70.f, 50.f, 0.f, 1.f}};

  skity::Paint paint;
  paint.SetAntiAlias(true);
  auto lin = skity::Shader::MakeLinear(pts, lin_colors, lin_offsets, 3,
                                       skity::TileMode::kMirror, 0);
  paint.SetShader(lin);
  canvas->DrawRect(skity::Rect::MakeXYWH(4, 4, 80, 60), paint);

  canvas->Save();
  canvas->Rotate(20.f, 40.f, 30.f);
  paint.SetShader(skity::Shader::MakeLinear(pts, lin_colors, nullptr, 3,
                                            skity::TileMode::kRepeat, 0));
  canvas->DrawRect(skity::Rect::MakeXYWH(10, 10, 70, 40), paint);
  canvas->Restore();

  // Third-stop configuration and decal tile.
  const skity::Vec4 hard_colors[] = {
      skity::Vec4{0.1f, 0.9f, 0.3f, 1.f},
      skity::Vec4{0.9f, 0.9f, 0.1f, 0.8f},
      skity::Vec4{0.2f, 0.2f, 0.9f, 1.f},
  };
  const float hard_offsets[] = {0.35f, 0.6f, 0.9f};
  paint.SetShader(skity::Shader::MakeLinear(pts, hard_colors, hard_offsets, 3,
                                            skity::TileMode::kDecal, 0));
  canvas->DrawCircle(40, 30, 24, paint);

  // Radial (uniform stops, no offsets).
  const skity::Vec4 rad_colors[] = {
      skity::Vec4{1.f, 1.f, 1.f, 1.f},
      skity::Vec4{0.f, 0.f, 0.f, 0.5f},
  };
  skity::Point center{60.f, 55.f, 0.f, 1.f};
  paint.SetShader(
      skity::Shader::MakeRadial(center, 30.f, rad_colors, nullptr, 2));
  canvas->DrawRect(skity::Rect::MakeXYWH(30, 30, 60, 40), paint);

  // Sweep (the vector Atan2 on the accel arm).
  const skity::Vec4 sweep_colors[] = {
      skity::Vec4{1.f, 0.f, 0.f, 1.f},
      skity::Vec4{0.f, 1.f, 0.f, 1.f},
  };
  paint.SetShader(skity::Shader::MakeSweep(center.x, center.y, 0.f, 360.f,
                                           sweep_colors, nullptr, 2));
  canvas->DrawRect(skity::Rect::MakeXYWH(0, 50, 40, 22), paint);

  // A two-point conical gradient, the general case.
  const skity::Vec4 conical_colors[] = {
      skity::Vec4{0.9f, 0.2f, 0.1f, 1.f},
      skity::Vec4{0.1f, 0.2f, 0.9f, 1.f},
  };
  paint.SetShader(skity::Shader::MakeTwoPointConical(
      skity::Point{10.f, 55.f, 0.f, 1.f}, 4.f,
      skity::Point{30.f, 62.f, 0.f, 1.f}, 18.f, conical_colors, nullptr, 2,
      skity::TileMode::kClamp, 0));
  canvas->DrawRect(skity::Rect::MakeXYWH(52, 50, 40, 22), paint);

  // The premultiplied-stop interpolation flag, on both accelerated types:
  // the LUT must change domain together with the scalar brush.
  const skity::Vec4 fade_colors[] = {
      skity::Vec4{1.f, 0.f, 0.f, 1.f},
      skity::Vec4{0.f, 0.f, 1.f, 0.f},
  };
  skity::Point fade_pts[] = {{0.f, 20.f, 0.f, 1.f}, {96.f, 20.f, 0.f, 1.f}};
  paint.SetShader(skity::Shader::MakeLinear(fade_pts, fade_colors, nullptr, 2,
                                            skity::TileMode::kClamp, 1));
  canvas->DrawRect(skity::Rect::MakeXYWH(0, 0, 96, 40), paint);

  paint.SetShader(skity::Shader::MakeRadial(center, 30.f, fade_colors, nullptr,
                                            2, skity::TileMode::kClamp, 1));
  canvas->DrawRect(skity::Rect::MakeXYWH(30, 30, 60, 40), paint);

  // The paint alpha, on both accelerated types: the kernels must fold it
  // into the fetched color like the scalar brush does.
  const skity::Vec4 alpha_colors[] = {
      skity::Vec4{0.2f, 0.4f, 0.9f, 1.f},
      skity::Vec4{0.9f, 0.3f, 0.1f, 0.3f},
  };
  paint.SetAlphaF(0.5f);
  paint.SetShader(skity::Shader::MakeLinear(fade_pts, alpha_colors, nullptr, 2,
                                            skity::TileMode::kClamp, 1));
  canvas->DrawRect(skity::Rect::MakeXYWH(0, 44, 96, 28), paint);

  paint.SetShader(skity::Shader::MakeRadial(center, 30.f, alpha_colors, nullptr,
                                            2, skity::TileMode::kClamp, 0));
  canvas->DrawRect(skity::Rect::MakeXYWH(0, 36, 48, 36), paint);
}

}  // namespace

// The premultiplied stop domain: a non-zero interpolation flag hands the
// accelerator a stop table that is premultiplied already. Its LUT quantizes
// the table as is - RGB clamped into [0, A] like the shader's output clamp -
// instead of running the trailing premul, so the same table bakes a different
// LUT per domain, and a fill through the premultiplied one matches its scalar
// mirror within the LUT interpolation tolerance.
TEST(SWAccel, GradientLUTPremultipliedStopDomain) {
  uint32_t state = 0x27d4eb2fu;
  constexpr int32_t kW = 48;
  constexpr int32_t kH = 5;
  std::vector<uint32_t> bitmap(kW * kH);
  std::vector<Span> spans;
  for (int32_t y = 0; y < kH; y++) {
    spans.push_back(Span{0, y, kW, 255});
  }
  const skity::TileMode tiles[] = {skity::TileMode::kClamp,
                                   skity::TileMode::kDecal};

  for (int round = 0; round < 12; round++) {
    TestGradient g = RandomGradient(state);
    g.type = round % 2;
    g.tile = tiles[(round / 2) % 2];
    g.premul_stops = true;
    std::vector<float> ss, se, co;
    std::vector<uint32_t> lut_pm;
    const skity::sw_accel::GradientParams pm =
        ToParams(g, &ss, &se, &co, &lut_pm);
    ASSERT_NE(nullptr, pm.lut);
    TestGradient unpremul = g;
    unpremul.premul_stops = false;
    skity::sw_accel::GradientParams up = pm;
    up.premul_stops = false;
    std::vector<uint32_t> lut_up(512);
    ASSERT_TRUE(skity::sw_accel::BuildGradientLUT(up, lut_up.data()));

    int32_t differing_entries = 0;
    for (int32_t i = 0; i < 512; i++) {
      // Same sampling grid as BuildGradientLUT: the last entry is t = 1 for
      // kClamp and the left limit there for the other tile modes.
      const float t = i == 511 && g.tile != skity::TileMode::kClamp
                          ? 1.0f - 2.f / (1 << 12)
                          : static_cast<float>(i) / 511.f;
      ASSERT_LE(
          ChannelDiff(lut_pm[static_cast<size_t>(i)], GradientWordAtRef(g, t)),
          1)
          << "premul entry " << i;
      ASSERT_LE(ChannelDiff(lut_up[static_cast<size_t>(i)],
                            GradientWordAtRef(unpremul, t)),
                1)
          << "unpremul entry " << i;
      differing_entries +=
          lut_pm[static_cast<size_t>(i)] != lut_up[static_cast<size_t>(i)];
    }
    // Semi-transparent stops read differently in the two domains.
    EXPECT_GT(differing_entries, 0) << "round " << round;

    for (auto& px : bitmap) {
      px = 0xdeadbeefu;
    }
    ASSERT_TRUE(skity::sw_accel::FillGradientSpans(
        pm, BlendMode::kSrc, reinterpret_cast<uint8_t*>(bitmap.data()), kW * 4,
        kW, kH, spans.data(), spans.size()));
    for (int32_t y = 0; y < kH; y++) {
      for (int32_t x = 0; x < kW; x++) {
        const uint32_t expect = GradientWordRef(g, x, y);
        const uint32_t got = bitmap[static_cast<size_t>(y) * kW + x];
        ASSERT_LE(ChannelDiff(expect, got), 4) << "x " << x << " y " << y;
      }
    }
  }
}

// Cache semantics for the stop domain: gradients whose stop tables are
// byte-identical but that the flag premultiplied on one side only must not
// share a cached LUT, whichever domain was cached first.
TEST(SWAccel, GradientLUTCacheKeysOnStopDomain) {
  uint32_t state = 0x1234568u;
  TestGradient g = RandomGradient(state);
  g.type = 0;
  g.tile = skity::TileMode::kClamp;
  std::vector<float> ss, se, co;
  std::vector<uint32_t> lut_pm;
  g.premul_stops = true;
  const skity::sw_accel::GradientParams pm =
      ToParams(g, &ss, &se, &co, &lut_pm);
  ASSERT_NE(nullptr, pm.lut);
  skity::sw_accel::GradientParams up = pm;
  up.premul_stops = false;
  std::vector<uint32_t> lut_up(512);
  ASSERT_TRUE(skity::sw_accel::BuildGradientLUT(up, lut_up.data()));

  for (int order = 0; order < 2; order++) {
    const skity::sw_accel::GradientParams& first = order == 0 ? pm : up;
    const skity::sw_accel::GradientParams& second = order == 0 ? up : pm;
    const uint32_t* a = skity::sw_accel::AcquireGradientLUT(first);
    const uint32_t* b = skity::sw_accel::AcquireGradientLUT(second);
    ASSERT_NE(nullptr, a);
    ASSERT_NE(nullptr, b);
    EXPECT_NE(a, b) << "order " << order;
    // Each pointer serves its own domain's LUT, bit-exact with a fresh build.
    const std::vector<uint32_t>& fresh_a = first.premul_stops ? lut_pm : lut_up;
    const std::vector<uint32_t>& fresh_b =
        second.premul_stops ? lut_pm : lut_up;
    EXPECT_EQ(0, memcmp(a, fresh_a.data(), 512 * sizeof(uint32_t)))
        << "order " << order;
    EXPECT_EQ(0, memcmp(b, fresh_b.data(), 512 * sizeof(uint32_t)))
        << "order " << order;
  }
}

// End-to-end: the same scene drawn with the accelerator off and on must
// match within the composed tolerance. The off arm renders the gradients
// through the scalar fallback brushes, so the only remaining difference
// source is the LUT interpolation, about 2 per channel; horizontal blending
// is scalar on every architecture (the legacy NEON run blender, which
// differed from the scalar formula by +/-1, was removed with M2-0).
// The test also asserts the canvas setting actually reaches the renderer:
// if the accelerator option were ignored, both arms would be pixel-identical
// and the differing-pixel assertion below would fail.
// The scalar brush's paint alpha fold (BrushH): MulDiv255Round per channel.
// Works on memory words too - every byte is scaled on its own.
uint32_t FoldPaintAlpha(uint32_t word, uint32_t alpha) {
  return skity::PMColorMul(word,
                           skity::ColorSetARGB(alpha, alpha, alpha, alpha));
}

// The paint alpha travels in GradientParams and the kernels fold it into
// every fetched color with the scalar brush's rounding. The fold is applied
// to the color the alpha-free kernel produces, for every alpha including
// the default (opaque) one.
TEST(SWAccel, GradientKernelsFoldPaintAlpha) {
  uint32_t state = 0xa5a5a5a5u;
  constexpr int32_t kW = 48;
  constexpr int32_t kH = 5;
  std::vector<uint32_t> bitmap(kW * kH);
  std::vector<Span> spans;
  for (int32_t y = 0; y < kH; y++) {
    spans.push_back(Span{0, y, kW, 255});
  }
  const skity::TileMode tiles[] = {skity::TileMode::kClamp,
                                   skity::TileMode::kDecal};
  const uint32_t alphas[] = {255u, 200u, 128u, 37u, 1u, 0u};

  for (int round = 0; round < 12; round++) {
    TestGradient g = RandomGradient(state);
    g.type = round % 2;
    g.tile = tiles[(round / 2) % 2];
    std::vector<float> ss, se, co;
    std::vector<uint32_t> lut;
    skity::sw_accel::GradientParams p = ToParams(g, &ss, &se, &co, &lut);
    ASSERT_NE(nullptr, p.lut);
    // A params struct built without an alpha draws opaque.
    ASSERT_EQ(255u, static_cast<uint32_t>(p.global_alpha));

    for (const uint32_t alpha : alphas) {
      p.global_alpha = static_cast<uint8_t>(alpha);
      for (auto& px : bitmap) {
        px = 0xdeadbeefu;
      }
      ASSERT_TRUE(skity::sw_accel::FillGradientSpans(
          p, BlendMode::kSrc, reinterpret_cast<uint8_t*>(bitmap.data()), kW * 4,
          kW, kH, spans.data(), spans.size()));
      for (int32_t y = 0; y < kH; y++) {
        for (int32_t x = 0; x < kW; x++) {
          const size_t i = static_cast<size_t>(y) * kW + x;
          const uint32_t expect =
              FoldPaintAlpha(GradientWordRef(g, x, y), alpha);
          ASSERT_LE(ChannelDiff(expect, bitmap[i]), 4)
              << "alpha " << alpha << " x " << x << " y " << y;
          // Premultiplied: no channel above the scaled alpha.
          for (int shift = 0; shift < 24; shift += 8) {
            ASSERT_LE((bitmap[i] >> shift) & 0xffu, (bitmap[i] >> 24) & 0xffu)
                << "alpha " << alpha << " x " << x << " y " << y;
          }
        }
      }
    }
  }
}

// The paint alpha is not part of the LUT: the bake ignores it, and the LUT
// cache serves one entry to every alpha of the same stop table.
TEST(SWAccel, GradientLUTIgnoresPaintAlpha) {
  uint32_t state = 0x1234569u;
  TestGradient g = RandomGradient(state);
  g.type = 0;
  std::vector<float> ss, se, co;
  std::vector<uint32_t> lut;
  skity::sw_accel::GradientParams p = ToParams(g, &ss, &se, &co, &lut);
  ASSERT_NE(nullptr, p.lut);

  skity::sw_accel::GradientParams half = p;
  half.global_alpha = 128;
  std::vector<uint32_t> half_lut(512);
  ASSERT_TRUE(skity::sw_accel::BuildGradientLUT(half, half_lut.data()));
  EXPECT_EQ(0, memcmp(lut.data(), half_lut.data(), 512 * sizeof(uint32_t)));

  const uint32_t* cached_opaque = skity::sw_accel::AcquireGradientLUT(p);
  const uint32_t* cached_half = skity::sw_accel::AcquireGradientLUT(half);
  ASSERT_NE(nullptr, cached_opaque);
  ASSERT_NE(nullptr, cached_half);
  EXPECT_EQ(cached_opaque, cached_half);
}

// Cache semantics of AcquireGradientLUT: the key covers the stop table and
// tile mode but not the transform (animated gradients hit), and round-robin
// eviction under more gradients than cache slots never returns a mismatched
// table.
TEST(SWAccel, GradientLUTCacheKeysOnStopTableOnly) {
  uint32_t state = 0x1234567u;
  constexpr int32_t kW = 24;
  constexpr int32_t kH = 4;
  std::vector<uint32_t> bitmap(kW * kH);
  std::vector<Span> spans;
  for (int32_t y = 0; y < kH; y++) {
    spans.push_back(Span{0, y, kW, 255});
  }

  // Same stop table under two transforms must return the same cached entry.
  TestGradient ga = RandomGradient(state);
  ga.type = 0;
  TestGradient gb = ga;
  gb.m[0] = ga.m[0] * 3.f;
  gb.m[1] = -ga.m[1] + 0.05f;
  gb.m[2] = ga.m[2] + 0.4f;

  std::vector<float> ss, se, co;
  std::vector<uint32_t> fresh_lut;
  auto params_of = [&](const TestGradient& g, bool cached) {
    // ToParams builds a fresh LUT into fresh_lut; for the cached variant the
    // pointer comes from AcquireGradientLUT instead.
    skity::sw_accel::GradientParams p = ToParams(g, &ss, &se, &co, &fresh_lut);
    if (cached) {
      p.lut = skity::sw_accel::AcquireGradientLUT(p);
    }
    return p;
  };

  const skity::sw_accel::GradientParams pa = params_of(ga, true);
  const skity::sw_accel::GradientParams pb = params_of(gb, true);
  ASSERT_NE(nullptr, pa.lut);
  ASSERT_NE(nullptr, pb.lut);
  // Same stop table -> one cache entry, and its content matches a fresh
  // build bit-exactly.
  EXPECT_EQ(pa.lut, pb.lut);
  EXPECT_EQ(0, memcmp(pa.lut, fresh_lut.data(), 512 * sizeof(uint32_t)));

  // Fill with the cached entry and compare against the scalar reference.
  for (const TestGradient* g : {&ga, &gb}) {
    const skity::sw_accel::GradientParams p = params_of(*g, true);
    ASSERT_NE(nullptr, p.lut);
    for (auto& px : bitmap) {
      px = 0xdeadbeefu;
    }
    ASSERT_TRUE(skity::sw_accel::FillGradientSpans(
        p, BlendMode::kSrc, reinterpret_cast<uint8_t*>(bitmap.data()), kW * 4,
        kW, kH, spans.data(), spans.size()));
    for (int32_t y = 0; y < kH; y++) {
      for (int32_t x = 0; x < kW; x++) {
        const uint32_t expect = GradientWordRef(*g, x, y);
        const uint32_t got = bitmap[static_cast<size_t>(y) * kW + x];
        for (int shift = 0; shift < 32; shift += 8) {
          const int32_t d = static_cast<int32_t>((expect >> shift) & 0xff) -
                            static_cast<int32_t>((got >> shift) & 0xff);
          ASSERT_LE(d < 0 ? -d : d, 4) << "x " << x << " y " << y;
        }
      }
    }
  }

  // More distinct gradients than cache slots, drawn round-robin twice: the
  // second pass runs entirely on evicted-and-rebuilt entries; every fill
  // must still match its own reference.
  std::vector<TestGradient> many;
  for (int i = 0; i < 12; i++) {
    TestGradient g = RandomGradient(state);
    g.type = i % 2;
    many.push_back(g);
  }
  for (int round = 0; round < 2; round++) {
    for (const TestGradient& g : many) {
      const skity::sw_accel::GradientParams p = params_of(g, true);
      ASSERT_NE(nullptr, p.lut);
      for (auto& px : bitmap) {
        px = 0xdeadbeefu;
      }
      ASSERT_TRUE(skity::sw_accel::FillGradientSpans(
          p, BlendMode::kSrc, reinterpret_cast<uint8_t*>(bitmap.data()), kW * 4,
          kW, kH, spans.data(), spans.size()));
      for (int32_t y = 0; y < kH; y++) {
        for (int32_t x = 0; x < kW; x++) {
          const uint32_t expect = GradientWordRef(g, x, y);
          const uint32_t got = bitmap[static_cast<size_t>(y) * kW + x];
          for (int shift = 0; shift < 32; shift += 8) {
            const int32_t d = static_cast<int32_t>((expect >> shift) & 0xff) -
                              static_cast<int32_t>((got >> shift) & 0xff);
            ASSERT_LE(d < 0 ? -d : d, 4)
                << "round " << round << " x " << x << " y " << y;
          }
        }
      }
    }
  }
}

TEST(SWAccel, GradientCanvasAccelMatchesLegacy) {
  constexpr int32_t kW = 96;
  constexpr int32_t kH = 72;
  const uint32_t background = skity::ColorSetA(skity::Color_GRAY, 255);

  skity::Bitmap legacy(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto legacy_canvas =
      skity::Canvas::MakeSoftwareCanvas(&legacy, kScalarCanvas);
  legacy_canvas->DrawColor(background);
  DrawGradientScene(legacy_canvas.get());

  skity::Bitmap accel(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto accel_canvas = skity::Canvas::MakeSoftwareCanvas(&accel);
  accel_canvas->DrawColor(background);
  DrawGradientScene(accel_canvas.get());

  const uint32_t* lp = reinterpret_cast<const uint32_t*>(legacy.GetPixelAddr());
  const uint32_t* ap = reinterpret_cast<const uint32_t*>(accel.GetPixelAddr());
  // The arms are two legitimate rounding implementations of the same
  // gradient, so cross-compiler bit-exactness does not hold: the legacy
  // brush's scalar chain rounds differently than the vector chain on many
  // gradient pixels (~+/-2), and pixels straddling a repeat / mirror /
  // decal fold can jump by the full inter-period delta when a 1-ulp t
  // difference flips which side they sample. Statistical gates catch a
  // wholesale-wrong arm while tolerating both classes: the mean per-channel
  // difference and the fraction of pixels with a large difference. The
  // precision contract is carried by the reference-level tests
  // (GradientFetch..., bound 1) and the golden images.
  int64_t exact = 0;
  int64_t large = 0;
  int64_t total_diff = 0;
  int64_t differing = 0;
  int64_t legacy_gradient_pixels = 0;
  for (size_t i = 0; i < static_cast<size_t>(kW) * kH; i++) {
    // The off arm must paint the gradients through the scalar fallback.
    // A broken fallback (e.g. falling into the transparent unsupported-type
    // base) would leave the flat gray background here.
    if (lp[i] != background) {
      legacy_gradient_pixels++;
    }
    if (lp[i] == ap[i]) {
      exact++;
      continue;
    }
    differing++;
    int pixel_max = 0;
    for (int shift = 0; shift < 32; shift += 8) {
      const int32_t d = static_cast<int32_t>((lp[i] >> shift) & 0xff) -
                        static_cast<int32_t>((ap[i] >> shift) & 0xff);
      total_diff += d < 0 ? -d : d;
      pixel_max = std::max(pixel_max, d < 0 ? -d : d);
    }
    if (pixel_max > 8) {
      large++;
    }
  }
  const int64_t pixel_count = static_cast<int64_t>(kW) * kH;
  EXPECT_LE(total_diff / (pixel_count * 4), 2) << "mean per-channel difference";
  EXPECT_LE(large * 100 / pixel_count, 1)
      << "percent of pixels with a channel difference over 8";
  // Non-noop guard for the canvas setting: the LUT fetch and the scalar
  // chain round differently on real gradient interiors, so the arms must
  // differ somewhere. Pixel-identical arms mean the setting never reached
  // the renderer.
  EXPECT_GT(differing, 0) << "accel and legacy arms are pixel-identical; "
                             "the canvas setting did not reach the renderer";
  EXPECT_GT(legacy_gradient_pixels, pixel_count / 4)
      << "the scalar gradient fallback did not paint";
}

namespace {

// Advanced-blend gradient draws: every mode here rides the staged path on
// the accel arm (the fused modes are covered by DrawGradientScene). Modes
// with divisions (ColorDodge/ColorBurn) and the sqrt-approximated SoftLight
// stay out of this +/-4 canvas comparison - their branch thresholds could
// flip on the LUT's rounding headroom; GradientStagedModesBlendOwnFetch
// covers them bit-exactly instead.
void DrawGradientAdvancedScene(skity::Canvas* canvas) {
  skity::Point pts[] = {{4.f, 4.f, 0.f, 1.f}, {74.f, 52.f, 0.f, 1.f}};
  const skity::Vec4 colors[] = {
      skity::Vec4{0.9f, 0.1f, 0.2f, 1.f},
      skity::Vec4{0.1f, 0.8f, 0.3f, 0.7f},
      skity::Vec4{0.2f, 0.3f, 0.9f, 1.f},
  };
  const skity::BlendMode modes[] = {
      skity::BlendMode::kMultiply,   skity::BlendMode::kScreen,
      skity::BlendMode::kOverlay,    skity::BlendMode::kDarken,
      skity::BlendMode::kDifference, skity::BlendMode::kPlus,
  };
  // Integer-aligned rects without antialiasing: the software brush hands
  // only full-coverage span lists to the accelerator, so an AA edge would
  // send the whole draw back to the scalar brush on the accel arm.
  skity::Paint paint;
  for (int row = 0; row < 3; row++) {
    for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
      paint.SetBlendMode(modes[m]);
      paint.SetShader(skity::Shader::MakeLinear(pts, colors, nullptr, 3,
                                                skity::TileMode::kClamp, 0));
      canvas->DrawRect(
          skity::Rect::MakeXYWH(4.f + m * 15.f, 4.f + row * 22.f, 18.f, 20.f),
          paint);
    }
  }
}

}  // namespace

// End-to-end staged path: gradient draws under advanced blend modes go
// through the fetch -> dense row -> variable-src engine handoff on the accel
// arm and through the scalar brush chain on the legacy arm; the arms must
// agree within the LUT tolerance and must not be pixel-identical.
TEST(SWAccel, GradientAdvancedModesAccelMatchesLegacy) {
  constexpr int32_t kW = 96;
  constexpr int32_t kH = 72;
  const uint32_t background = skity::ColorSetA(skity::Color_GRAY, 255);

  skity::Bitmap legacy(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto legacy_canvas =
      skity::Canvas::MakeSoftwareCanvas(&legacy, kScalarCanvas);
  legacy_canvas->DrawColor(background);
  DrawGradientAdvancedScene(legacy_canvas.get());

  skity::Bitmap accel(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto accel_canvas = skity::Canvas::MakeSoftwareCanvas(&accel);
  accel_canvas->DrawColor(background);
  DrawGradientAdvancedScene(accel_canvas.get());

  const uint32_t* lp = reinterpret_cast<const uint32_t*>(legacy.GetPixelAddr());
  const uint32_t* ap = reinterpret_cast<const uint32_t*>(accel.GetPixelAddr());
  int64_t differing = 0;
  int64_t painted = 0;
  for (size_t i = 0; i < static_cast<size_t>(kW) * kH; i++) {
    if (lp[i] != background) {
      painted++;
    }
    if (lp[i] == ap[i]) {
      continue;
    }
    differing++;
    for (int shift = 0; shift < 32; shift += 8) {
      const int32_t d = static_cast<int32_t>((lp[i] >> shift) & 0xff) -
                        static_cast<int32_t>((ap[i] >> shift) & 0xff);
      ASSERT_LE(d < 0 ? -d : d, 4) << "pixel " << i << " shift " << shift;
    }
  }
  EXPECT_GT(painted, static_cast<int64_t>(kW) * kH / 4)
      << "the scalar gradient fallback did not paint";
  EXPECT_GT(differing, 0) << "accel and legacy arms are pixel-identical; "
                             "the staged path was never taken";
}

// ---------------------------------------------------------------------------
// Image spans
// ---------------------------------------------------------------------------

// Reference through the REAL legacy chain: BitmapSampler::GetColor (the same
// scalar sampler PixmapBrush::CalculateColor calls), the premul fold and the
// brush's PMColorMul global-alpha fold. Returns the PMColor word
// (0xAARRGGBB); the raw span cover is applied by ImageBlendRef through the
// real ApplyCoverage weighted sum, like BlendPixelH.
uint32_t ImagePixelRef(skity::Bitmap* texture, const float m[6],
                       skity::TileMode x_tile, skity::TileMode y_tile,
                       skity::FilterMode filter, int32_t x, int32_t y,
                       uint8_t global_alpha) {
  skity::SamplingOptions options{filter, skity::MipmapMode::kNone};
  skity::BitmapSampler sampler(*texture, options, x_tile, y_tile);
  const float fx = x + 0.5f;
  const float fy = y + 0.5f;
  const skity::Vec2 uv{(fx * m[0] + fy * m[1]) + m[2],
                       (fx * m[3] + fy * m[4]) + m[5]};
  skity::Color color = sampler.GetColor(uv);
  if (texture->GetAlphaType() == skity::AlphaType::kUnpremul_AlphaType) {
    color = skity::ColorToPMColor(color);
  }
  if (global_alpha != 255) {
    color = skity::PMColorMul(
        color, skity::ColorSetARGB(global_alpha, global_alpha, global_alpha,
                                   global_alpha));
  }
  return color;
}

// The reference blend: the real PorterDuffBlend plus the real ApplyCoverage
// weighted sum on the raw cover (BlendPixelH's general chain; its FastBlend
// and identity shortcuts produce the same values). Produces the memory word
// (0xAABBGGRR).
uint32_t ImageBlendRef(skity::BlendMode mode, uint32_t src_pm, uint32_t dst_mem,
                       uint8_t cover) {
  const uint32_t dst_pm = skity::PMColorSwapRB(dst_mem);
  const uint32_t result = skity::ApplyCoverage(
      skity::PorterDuffBlend(src_pm, dst_pm, mode), dst_pm, cover);
  if (result == dst_pm) {
    return dst_mem;
  }
  return skity::PMColorSwapRB(result);
}

skity::sw_accel::ImageParams MakeImageParams(
    skity::Bitmap* texture, const float m[6], skity::TileMode x_tile,
    skity::TileMode y_tile, skity::FilterMode filter, uint8_t global_alpha) {
  skity::sw_accel::ImageParams p{};
  p.texels = texture->GetPixelAddr();
  p.tex_row_bytes = texture->RowBytes();
  p.tex_width = static_cast<int32_t>(texture->Width());
  p.tex_height = static_cast<int32_t>(texture->Height());
  p.m00 = m[0];
  p.m01 = m[1];
  p.m02 = m[2];
  p.m10 = m[3];
  p.m11 = m[4];
  p.m12 = m[5];
  p.x_tile_mode = static_cast<int32_t>(x_tile);
  p.y_tile_mode = static_cast<int32_t>(y_tile);
  p.bilinear = filter == skity::FilterMode::kLinear;
  p.src_premul = texture->GetAlphaType() == skity::AlphaType::kPremul_AlphaType;
  p.global_alpha = global_alpha;
  return p;
}

TEST(SWAccel, ImageSpansMatchLegacySamplerChain) {
  // Two 12x9 textures - a premul one with alpha edges (including zero) and
  // an unpremul one with arbitrary bytes - across both filters, every
  // tile-mode pair, two transforms, both supported blend modes, two global
  // alphas and the full random coverage range. The reference runs the
  // actual scalar chain (BitmapSampler + PMColorMul + PorterDuffBlend +
  // ApplyCoverage on the raw cover), so the SIMD kernels must agree to the
  // bit, including the partial-coverage weighted sum.
  skity::Bitmap premul_tex(12, 9, skity::AlphaType::kPremul_AlphaType);
  skity::Bitmap unpremul_tex(12, 9, skity::AlphaType::kUnpremul_AlphaType);
  uint32_t state = 0x1234567u;
  for (uint32_t y = 0; y < 9; y++) {
    for (uint32_t x = 0; x < 12; x++) {
      const uint32_t hash = NextRandom(state);
      const uint32_t alpha = ((x * 7 + y * 5) % 8) * 36;
      premul_tex.SetPixel(x, y,
                          skity::ColorSetARGB(alpha, hash % (alpha + 1),
                                              (hash >> 8) % (alpha + 1),
                                              (hash >> 16) % (alpha + 1)));
      unpremul_tex.SetPixel(
          x, y,
          skity::ColorSetARGB((hash >> 24) % 256, hash % 256, (hash >> 8) % 256,
                              (hash >> 16) % 256));
    }
  }

  const skity::TileMode tiles[] = {
      skity::TileMode::kClamp, skity::TileMode::kRepeat,
      skity::TileMode::kMirror, skity::TileMode::kDecal};
  const skity::FilterMode filters[] = {skity::FilterMode::kNearest,
                                       skity::FilterMode::kLinear};
  const float matrices[2][6] = {
      {0.08f, 0.004f, -0.1f, 0.11f, 0.006f, -0.25f},
      {0.9f, -0.35f, 0.15f, 0.4f, 0.85f, -0.4f},
  };
  const std::vector<Span> spans = RandomSpans(state);

  for (skity::Bitmap* tex : {&premul_tex, &unpremul_tex}) {
    for (skity::FilterMode filter : filters) {
      for (int t = 0; t < 4; t++) {
        for (const auto& m : matrices) {
          for (uint8_t global_alpha : {255, 128}) {
            for (skity::BlendMode mode :
                 {skity::BlendMode::kSrc, skity::BlendMode::kSrcOver}) {
              const auto params = MakeImageParams(
                  tex, m, tiles[t], tiles[(t + 1) % 4], filter, global_alpha);
              std::vector<uint32_t> expect(kWidth * kHeight);
              for (auto& px : expect) {
                px = RandomColor(state);
              }
              std::vector<uint32_t> actual = expect;

              for (const Span& span : spans) {
                int32_t x = span.x;
                int32_t y = span.y;
                int32_t len = span.len;
                if (y < 0 || y >= kHeight || x >= kWidth || len <= 0) {
                  continue;
                }
                if (x < 0) {
                  len += x;
                  x = 0;
                }
                if (x + len > kWidth) {
                  len = kWidth - x;
                }
                if (len <= 0) {
                  continue;
                }
                for (int32_t i = 0; i < len; i++) {
                  const size_t idx = static_cast<size_t>(y) * kWidth + x + i;
                  expect[idx] = ImageBlendRef(
                      mode,
                      ImagePixelRef(tex, m, tiles[t], tiles[(t + 1) % 4],
                                    filter, x + i, y, global_alpha),
                      expect[idx], span.cover);
                }
              }

              ASSERT_TRUE(skity::sw_accel::FillImageSpans(
                  params, mode, reinterpret_cast<uint8_t*>(actual.data()),
                  kWidth * 4, kWidth, kHeight, spans.data(), spans.size()));
              for (size_t i = 0; i < expect.size(); i++) {
                ASSERT_EQ(expect[i], actual[i])
                    << "tex " << (tex == &premul_tex ? "premul" : "unpremul")
                    << " filter " << static_cast<int>(filter) << " tile " << t
                    << " mode " << static_cast<int>(mode) << " ga "
                    << static_cast<int>(global_alpha) << " pixel " << i;
              }
            }
          }
        }
      }
    }
  }
}

// Every mode must blend the very words the fetch produced: a kSrc run at
// full coverage captures the sampled rows, so the fused, staged, HSL, kClear
// and kDst outputs must all equal the scalar reference of those words against
// the destination. The fused kSrc / kSrcOver kernels are the brush's own
// rounding (PorterDuffBlend), bit-exact. The staged modes go through the
// integer coeff engines (their truncating scalar twin, which rounds a few
// modes differently from PorterDuffBlend) and the scalar HSL loops,
// bit-exact with those, within +/-1 per channel for the f32 advanced modes,
// +/-2 for SoftLight's approximate Sqrt. A partially covered span is the
// scalar brush's chain whatever the mode, so there the bound is bit-exact:
// blend the same words at full coverage, then interpolate the destination by
// the cover. The texture is drawn across a span longer than the 512 pixel
// staging chunk, with both filters and the decal axis, so the chunked fetch
// -> blend handoff and the transparent decal rows are covered too.
TEST(SWAccel, ImageStagedModesBlendOwnFetch) {
  uint32_t state = 0x51ee1e55u;
  constexpr int32_t kW = 1030;
  constexpr int32_t kH = 5;
  skity::Bitmap texture(37, 5, skity::AlphaType::kPremul_AlphaType);
  for (uint32_t y = 0; y < 5; y++) {
    for (uint32_t x = 0; x < 37; x++) {
      const uint32_t alpha = ((x * 7 + y * 5) % 8) * 36;
      const uint32_t hash = NextRandom(state);
      texture.SetPixel(x, y,
                       skity::ColorSetARGB(alpha, hash % (alpha + 1),
                                           (hash >> 8) % (alpha + 1),
                                           (hash >> 16) % (alpha + 1)));
    }
  }
  std::vector<BlendMode> modes;
  for (int m = 0; m <= static_cast<int>(BlendMode::kLastMode); m++) {
    modes.push_back(static_cast<BlendMode>(m));
  }
  const float m[6] = {0.0303f, 0.004f, -0.1f, 0.f, 0.19f, 0.05f};

  for (skity::FilterMode filter :
       {skity::FilterMode::kNearest, skity::FilterMode::kLinear}) {
    for (skity::TileMode tile :
         {skity::TileMode::kClamp, skity::TileMode::kRepeat,
          skity::TileMode::kDecal}) {
      const skity::sw_accel::ImageParams p =
          MakeImageParams(&texture, m, tile, tile, filter, 255);
      std::vector<Span> spans;
      for (int32_t y = 0; y < kH; y++) {
        spans.push_back(Span{0, y, kW, 255});
      }

      // The words every mode below blends.
      std::vector<uint32_t> fetched(kW * kH);
      ASSERT_TRUE(skity::sw_accel::FillImageSpans(
          p, BlendMode::kSrc, reinterpret_cast<uint8_t*>(fetched.data()),
          kW * 4, kW, kH, spans.data(), spans.size()));

      for (const int32_t cover : {255, 137}) {
        for (Span& span : spans) {
          span.cover = cover;
        }
        for (BlendMode mode : modes) {
          std::vector<uint32_t> actual(kW * kH);
          for (auto& px : actual) {
            px = RandomColor(state);
          }
          const std::vector<uint32_t> dst = actual;
          ASSERT_TRUE(skity::sw_accel::FillImageSpans(
              p, mode, reinterpret_cast<uint8_t*>(actual.data()), kW * 4, kW,
              kH, spans.data(), spans.size()));
          const int32_t tolerance = cover != 255                    ? 0
                                    : mode == BlendMode::kSoftLight ? 2
                                    : mode >= BlendMode::kOverlay   ? 1
                                                                    : 0;
          for (int32_t y = 0; y < kH; y++) {
            for (int32_t x = 0; x < kW; x++) {
              const size_t idx = static_cast<size_t>(y) * kW + x;
              // The reference takes the source as a PMColor word.
              const uint32_t src_pm = skity::PMColorSwapRB(fetched[idx]);
              uint32_t want;
              const uint32_t dst_pm = skity::PMColorSwapRB(dst[idx]);
              if (cover == 255 && mode != BlendMode::kSrc &&
                  mode != BlendMode::kSrcOver) {
                want = ReferenceBlend(mode, src_pm, dst[idx]);
              } else if (cover == 255) {
                want = skity::PMColorSwapRB(
                    skity::PorterDuffBlend(src_pm, dst_pm, mode));
              } else {
                want = skity::PMColorSwapRB(skity::ApplyCoverage(
                    skity::PorterDuffBlend(src_pm, dst_pm, mode), dst_pm,
                    static_cast<uint8_t>(cover)));
              }
              const uint32_t got = actual[idx];
              // Streamed only when an assertion fails.
              auto where = [&](int shift) {
                return testing::Message()
                       << "filter " << static_cast<int>(filter) << " tile "
                       << static_cast<int>(tile) << " cover " << cover
                       << " mode " << static_cast<int>(mode) << " pixel " << idx
                       << " shift " << shift;
              };
              if (tolerance == 0) {
                ASSERT_EQ(want, got) << where(0);
              } else {
                for (int shift = 0; shift < 32; shift += 8) {
                  const int32_t d =
                      static_cast<int32_t>((got >> shift) & 0xff) -
                      static_cast<int32_t>((want >> shift) & 0xff);
                  ASSERT_LE(d < 0 ? -d : d, tolerance) << where(shift);
                }
              }
            }
          }
        }
      }
    }
  }
}

// A draw at unit scale with an integer translation reads each span as one
// contiguous texture row instead of sampling. Every texel then lands on
// exactly one device pixel, so kSrc / kSrcOver must still be the scalar
// chain bit for bit: nearest at any texture size, bilinear at power-of-two
// sizes (where the sampler's weight is exactly zero), for premul and unpremul
// textures, at full and partial paint alpha, at full and partial span
// coverage. The other modes keep the bounds of the sampled path
// (ImageStagedModesBlendOwnFetch). A span that leaves the texture takes the
// sampling kernel instead; the negative offsets cover that mix.
TEST(SWAccel, ImageOneToOneBlitsMatchLegacyChain) {
  struct Shape {
    uint32_t width;
    uint32_t height;
    skity::FilterMode filter;
  };
  const Shape shapes[] = {
      {37, 23, skity::FilterMode::kNearest},
      {256, 64, skity::FilterMode::kLinear},
      {64, 16, skity::FilterMode::kLinear},
      // Not power-of-two under bilinear filtering: the sampler stays.
      {37, 23, skity::FilterMode::kLinear},
  };
  const int32_t offsets[][2] = {{0, 0}, {5, -3}, {-11, 7}, {-40, 0}};
  const skity::TileMode tile = skity::TileMode::kClamp;
  uint32_t state = 0x1b117fu;

  for (const Shape& shape : shapes) {
    skity::Bitmap premul_tex(shape.width, shape.height,
                             skity::AlphaType::kPremul_AlphaType);
    skity::Bitmap unpremul_tex(shape.width, shape.height,
                               skity::AlphaType::kUnpremul_AlphaType);
    for (uint32_t y = 0; y < shape.height; y++) {
      for (uint32_t x = 0; x < shape.width; x++) {
        const uint32_t alpha = ((x * 7 + y * 5) % 8) * 36;
        const uint32_t hash = NextRandom(state);
        premul_tex.SetPixel(x, y,
                            skity::ColorSetARGB(alpha, hash % (alpha + 1),
                                                (hash >> 8) % (alpha + 1),
                                                (hash >> 16) % (alpha + 1)));
        unpremul_tex.SetPixel(
            x, y,
            skity::ColorSetARGB((hash >> 24) % 256, hash % 256,
                                (hash >> 8) % 256, (hash >> 16) % 256));
      }
    }
    const float w = static_cast<float>(shape.width);
    const float h = static_cast<float>(shape.height);

    for (skity::Bitmap* tex : {&premul_tex, &unpremul_tex}) {
      for (const auto& offset : offsets) {
        const float m[6] = {
            1.f / w, 0.f,     static_cast<float>(offset[0]) / w,
            0.f,     1.f / h, static_cast<float>(offset[1]) / h};
        for (const uint8_t global_alpha : {255, 150}) {
          const skity::sw_accel::ImageParams p =
              MakeImageParams(tex, m, tile, tile, shape.filter, global_alpha);
          // The source word of every surface pixel, through the real
          // sampler, once per configuration.
          std::vector<uint32_t> src(kWidth * kHeight);
          for (int32_t y = 0; y < kHeight; y++) {
            for (int32_t x = 0; x < kWidth; x++) {
              src[static_cast<size_t>(y) * kWidth + x] = ImagePixelRef(
                  tex, m, tile, tile, shape.filter, x, y, global_alpha);
            }
          }
          const std::vector<Span> random_spans = RandomSpans(state);

          for (BlendMode mode : AllBlendModes()) {
            // Pass 0 at full coverage, pass 1 with partial spans.
            for (int pass = 0; pass < 2; pass++) {
              std::vector<Span> spans = random_spans;
              for (Span& span : spans) {
                span.cover = pass == 0 ? 255 : 1 + span.cover % 254;
              }
              std::vector<uint32_t> actual(kWidth * kHeight);
              for (auto& px : actual) {
                px = RandomColor(state);
              }
              // The spans may overlap: every span is applied before the
              // comparison. A full-coverage span of a staged mode blends
              // through the engines' scalar twin, within the engines'
              // rounding; a partial span, and kSrc / kSrcOver at any
              // coverage, is the brush's chain bit for bit. The rounding
              // bounds add up over the spans touching a pixel.
              const bool fused =
                  mode == BlendMode::kSrc || mode == BlendMode::kSrcOver;
              std::vector<uint32_t> expect = actual;
              std::vector<int32_t> tolerance(kWidth * kHeight, 0);
              ASSERT_TRUE(skity::sw_accel::FillImageSpans(
                  p, mode, reinterpret_cast<uint8_t*>(actual.data()),
                  kWidth * 4, kWidth, kHeight, spans.data(), spans.size()));
              for (const Span& span : spans) {
                int32_t x = span.x;
                int32_t y = span.y;
                int32_t len = span.len;
                if (y < 0 || y >= kHeight || x >= kWidth || len <= 0) {
                  continue;
                }
                if (x < 0) {
                  len += x;
                  x = 0;
                }
                if (x + len > kWidth) {
                  len = kWidth - x;
                }
                if (len <= 0) {
                  continue;
                }
                const uint8_t cover = static_cast<uint8_t>(span.cover);
                const int32_t span_tolerance =
                    cover != 255 || fused           ? 0
                    : mode == BlendMode::kSoftLight ? 2
                    : mode >= BlendMode::kOverlay   ? 1
                                                    : 0;
                for (int32_t i = 0; i < len; i++) {
                  const size_t idx = static_cast<size_t>(y) * kWidth + x + i;
                  expect[idx] =
                      cover == 255 && !fused
                          ? ReferenceBlend(mode, src[idx], expect[idx])
                          : ImageBlendRef(mode, src[idx], expect[idx], cover);
                  tolerance[idx] += span_tolerance;
                }
              }
              for (size_t idx = 0; idx < expect.size(); idx++) {
                const uint32_t got = actual[idx];
                // Streamed only when an assertion fails.
                auto where = [&](int shift) {
                  return testing::Message()
                         << "shape " << shape.width << "x" << shape.height
                         << " filter " << static_cast<int>(shape.filter)
                         << " tex "
                         << (tex == &premul_tex ? "premul" : "unpremul")
                         << " offset " << offset[0] << "," << offset[1]
                         << " ga " << static_cast<int>(global_alpha) << " mode "
                         << static_cast<int>(mode) << " pass " << pass
                         << " pixel " << idx << " shift " << shift;
                };
                if (tolerance[idx] == 0) {
                  ASSERT_EQ(expect[idx], got) << where(0);
                } else {
                  for (int shift = 0; shift < 32; shift += 8) {
                    const int32_t d =
                        static_cast<int32_t>((got >> shift) & 0xff) -
                        static_cast<int32_t>((expect[idx] >> shift) & 0xff);
                    ASSERT_LE(d < 0 ? -d : d, tolerance[idx]) << where(shift);
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}

// The paint's color filter runs on the materialized rows: after the
// sampler's premul and paint-alpha folds, before the blend, the brush's
// order. A blend filter composites its color over the row - a kernel at full
// coverage, the brush's formula per pixel on a partially covered span - and
// any other filter is the row callback. So every mode must equal the
// reference of the filtered words: bit-exact on partial spans, and on full
// spans within the engines' rounding of the filter (the solid kernels'
// scalar twin; kSrcOver takes the exact row kernel) and of the blend. The
// draws are 1:1 and sampled, so both kinds of source row are filtered.
void ScaleRowAlpha(uint32_t* row, size_t count, const void* ctx) {
  const auto scale = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(ctx));
  for (size_t i = 0; i < count; i++) {
    row[i] = skity::PMColorSwapRB(
        skity::PMColorMul(skity::PMColorSwapRB(row[i]),
                          skity::ColorSetARGB(scale, scale, scale, scale)));
  }
}

TEST(SWAccel, ImageRowsTakeTheColorFilter) {
  using skity::sw_accel::ColorFilterKind;
  using skity::sw_accel::ColorFilterParams;
  // Translucent filter colors, premultiplied like the brush stores them. The
  // first one's alpha is the single value at which the coeff engine's
  // truncating SrcOver agrees with the exact one on every input; the second
  // one tells the two apart.
  const uint32_t filter_colors[] = {
      skity::ColorToPMColor(skity::ColorSetARGB(0x80, 0x60, 0x80, 0xa0)),
      skity::ColorToPMColor(skity::ColorSetARGB(0x66, 0x60, 0x80, 0xa0))};
  const auto blend = [](skity::BlendMode mode, uint32_t color) {
    ColorFilterParams cf{};
    cf.kind = ColorFilterKind::kBlend;
    cf.blend_color_pm = color;
    cf.blend_mode = mode;
    return cf;
  };
  const ColorFilterParams callback_cf = [] {
    ColorFilterParams cf{};
    cf.kind = ColorFilterKind::kCallback;
    cf.callback = &ScaleRowAlpha;
    cf.callback_ctx =
        reinterpret_cast<const void*>(static_cast<uintptr_t>(0x5a));
    return cf;
  }();
  const ColorFilterParams filters[] = {
      blend(skity::BlendMode::kSrcOver, filter_colors[0]),
      blend(skity::BlendMode::kSrcOver, filter_colors[1]),
      // A coefficient mode whose engine truncates.
      blend(skity::BlendMode::kSrcIn, filter_colors[0]),
      blend(skity::BlendMode::kModulate, filter_colors[0]),
      blend(skity::BlendMode::kPlus, filter_colors[0]),
      callback_cf,
  };
  // The filter's result for one sampled pixel, as the brush computes it.
  auto filter_word = [](const ColorFilterParams& filter, uint32_t src_pm,
                        bool full) {
    if (filter.kind != ColorFilterKind::kBlend) {
      uint32_t word = skity::PMColorSwapRB(src_pm);
      filter.callback(&word, 1, filter.callback_ctx);
      return skity::PMColorSwapRB(word);
    }
    if (full && filter.blend_mode != skity::BlendMode::kSrcOver) {
      // The solid kernels' scalar twin, which truncates a few modes.
      return skity::sw_accel::CoeffBlendPM(filter.blend_color_pm, src_pm,
                                           filter.blend_mode);
    }
    return skity::PorterDuffBlend(filter.blend_color_pm, src_pm,
                                  filter.blend_mode);
  };

  skity::Bitmap texture(37, 23, skity::AlphaType::kPremul_AlphaType);
  uint32_t state = 0x7e11a2u;
  for (uint32_t y = 0; y < 23; y++) {
    for (uint32_t x = 0; x < 37; x++) {
      const uint32_t alpha = ((x * 7 + y * 5) % 8) * 36;
      const uint32_t hash = NextRandom(state);
      texture.SetPixel(x, y,
                       skity::ColorSetARGB(alpha, hash % (alpha + 1),
                                           (hash >> 8) % (alpha + 1),
                                           (hash >> 16) % (alpha + 1)));
    }
  }
  const float w = static_cast<float>(texture.Width());
  const float h = static_cast<float>(texture.Height());
  const skity::TileMode tile = skity::TileMode::kClamp;
  // A 1:1 draw, a sampled one, and the 1:1 one at full alpha, where a
  // premultiplied texture row is the filter's input as is.
  const float matrices[2][6] = {{1.f / w, 0.f, -3.f / w, 0.f, 1.f / h, 2.f / h},
                                {0.08f, 0.004f, -0.1f, 0.11f, 0.006f, -0.25f}};
  struct Scene {
    const float* m;
    uint8_t alpha;
  };
  const Scene scenes[] = {
      {matrices[0], 150}, {matrices[1], 150}, {matrices[0], 255}};
  const std::vector<Span> random_spans = RandomSpans(state);

  for (const Scene& scene : scenes) {
    const float* m = scene.m;
    const skity::sw_accel::ImageParams base = MakeImageParams(
        &texture, m, tile, tile, skity::FilterMode::kNearest, scene.alpha);
    std::vector<uint32_t> src(kWidth * kHeight);
    for (int32_t y = 0; y < kHeight; y++) {
      for (int32_t x = 0; x < kWidth; x++) {
        src[static_cast<size_t>(y) * kWidth + x] =
            ImagePixelRef(&texture, m, tile, tile, skity::FilterMode::kNearest,
                          x, y, scene.alpha);
      }
    }
    for (const ColorFilterParams& filter : filters) {
      skity::sw_accel::ImageParams p = base;
      p.color_filter = filter;
      for (BlendMode mode : AllBlendModes()) {
        // Pass 0 at full coverage, pass 1 with partial spans.
        for (int pass = 0; pass < 2; pass++) {
          std::vector<Span> spans = random_spans;
          for (Span& span : spans) {
            span.cover = pass == 0 ? 255 : 1 + span.cover % 254;
          }
          std::vector<uint32_t> actual(kWidth * kHeight);
          for (auto& px : actual) {
            px = RandomColor(state);
          }
          std::vector<uint32_t> expect = actual;
          std::vector<int32_t> tolerance(kWidth * kHeight, 0);
          ASSERT_TRUE(skity::sw_accel::FillImageSpans(
              p, mode, reinterpret_cast<uint8_t*>(actual.data()), kWidth * 4,
              kWidth, kHeight, spans.data(), spans.size()));
          for (const Span& span : spans) {
            int32_t x = span.x;
            int32_t y = span.y;
            int32_t len = span.len;
            if (y < 0 || y >= kHeight || x >= kWidth || len <= 0) {
              continue;
            }
            if (x < 0) {
              len += x;
              x = 0;
            }
            if (x + len > kWidth) {
              len = kWidth - x;
            }
            if (len <= 0) {
              continue;
            }
            const uint8_t cover = static_cast<uint8_t>(span.cover);
            const bool row_blended =
                mode == BlendMode::kSrc || mode == BlendMode::kSrcOver;
            const int32_t span_tolerance = cover != 255 || row_blended     ? 0
                                           : mode == BlendMode::kSoftLight ? 2
                                           : mode >= BlendMode::kOverlay   ? 1
                                                                           : 0;
            for (int32_t i = 0; i < len; i++) {
              const size_t idx = static_cast<size_t>(y) * kWidth + x + i;
              const uint32_t filtered =
                  filter_word(filter, src[idx], cover == 255);
              expect[idx] =
                  cover == 255 && !row_blended
                      ? ReferenceBlend(mode, filtered, expect[idx])
                      : ImageBlendRef(mode, filtered, expect[idx], cover);
              tolerance[idx] += span_tolerance;
            }
          }
          for (size_t idx = 0; idx < expect.size(); idx++) {
            const uint32_t got = actual[idx];
            // Streamed only when an assertion fails.
            auto where = [&](int shift) {
              return testing::Message()
                     << " alpha " << static_cast<int>(scene.alpha)
                     << " filter kind " << static_cast<int>(filter.kind)
                     << " blend color " << filter.blend_color_pm
                     << " blend mode " << static_cast<int>(filter.blend_mode)
                     << " ctx " << filter.callback_ctx << " mode "
                     << static_cast<int>(mode) << " pass " << pass << " pixel "
                     << idx << " shift " << shift;
            };
            if (tolerance[idx] == 0) {
              ASSERT_EQ(expect[idx], got) << where(0);
            } else {
              for (int shift = 0; shift < 32; shift += 8) {
                const int32_t d =
                    static_cast<int32_t>((got >> shift) & 0xff) -
                    static_cast<int32_t>((expect[idx] >> shift) & 0xff);
                ASSERT_LE(d < 0 ? -d : d, tolerance[idx]) << where(shift);
              }
            }
          }
        }
      }
    }
  }
}

void DrawImageScene(skity::Canvas* canvas) {
  // Every draw exercises a different gate: premul nearest/linear and an
  // unpremul texture through the accelerator, tile-mode shader rects, a
  // non-sRGB-tagged texture and a cubic sample through the scalar sampler,
  // and a translucent paint folding span coverage with global alpha. The
  // scene must render identically with the accelerator on and off.
  skity::Bitmap tex_a(8, 8, skity::AlphaType::kPremul_AlphaType);
  skity::Bitmap tex_b(8, 8, skity::AlphaType::kUnpremul_AlphaType);
  const skity::Color blocks[] = {skity::Color_RED, skity::Color_GREEN,
                                 skity::Color_BLUE, skity::Color_YELLOW};
  for (uint32_t y = 0; y < 8; y++) {
    for (uint32_t x = 0; x < 8; x++) {
      tex_a.SetPixel(x, y, blocks[(y / 4) * 2 + x / 4]);
      const bool red = ((x / 2) + (y / 2)) % 2 == 0;
      tex_b.SetPixel(x, y, red ? skity::Color_RED : skity::Color_BLUE);
    }
  }
  skity::Bitmap tex_c(4, 4, skity::AlphaType::kPremul_AlphaType);
  ASSERT_TRUE(tex_c.GetPixmap()->SetColorInfo(skity::kPremul_AlphaType,
                                              skity::ColorType::kRGBA,
                                              skity::ColorSpace::SRGBLinear()));
  for (uint32_t y = 0; y < 4; y++) {
    for (uint32_t x = 0; x < 4; x++) {
      tex_c.SetPixel(x, y, skity::ColorSetARGB(255, 64, 64, 64));
    }
  }
  auto image_a = skity::Image::MakeImage(tex_a.GetPixmap());
  auto image_b = skity::Image::MakeImage(tex_b.GetPixmap());
  auto image_c = skity::Image::MakeImage(tex_c.GetPixmap());

  skity::Paint paint;
  paint.SetColor(skity::Color_WHITE);
  canvas->DrawPaint(paint);

  const skity::SamplingOptions linear{skity::FilterMode::kLinear,
                                      skity::MipmapMode::kNone};
  const skity::SamplingOptions nearest{skity::FilterMode::kNearest,
                                       skity::MipmapMode::kNone};
  skity::SamplingOptions cubic{};
  cubic.cubic = skity::CubicResampler{0.f, 0.5f};

  canvas->DrawImageRect(image_a, skity::Rect::MakeWH(8.f, 8.f),
                        skity::Rect::MakeXYWH(2.f, 2.f, 44.f, 40.f), linear);
  canvas->DrawImageRect(image_b, skity::Rect::MakeWH(8.f, 8.f),
                        skity::Rect::MakeXYWH(50.f, 2.f, 40.f, 24.f), nearest);

  paint.SetShader(skity::Shader::MakeShader(
      image_a, nearest, skity::TileMode::kRepeat, skity::TileMode::kMirror));
  canvas->DrawRect(skity::Rect::MakeXYWH(2.f, 44.f, 30.f, 24.f), paint);
  paint.SetShader(skity::Shader::MakeShader(
      image_a, linear, skity::TileMode::kDecal, skity::TileMode::kClamp));
  canvas->DrawRect(skity::Rect::MakeXYWH(34.f, 44.f, 30.f, 24.f), paint);
  paint.SetShader(nullptr);

  // 1:1 at integer offsets, where the rows come straight from the texture:
  // nearest on any size, linear on the power-of-two one, and an unpremul
  // texture under paint alpha.
  canvas->DrawImage(image_a, 52.f, 30.f);
  canvas->DrawImage(image_a, 70.f, 30.f, linear);
  paint.SetAlphaF(0.5f);
  canvas->DrawImage(image_b, 84.f, 30.f, nearest, &paint);
  paint.SetAlphaF(1.f);
  // The same 1:1 draws under a color filter: a blend filter, which the
  // kernels composite over the row themselves, and a matrix filter, which
  // runs the brush's FilterColor on the row.
  paint.SetColorFilter(skity::ColorFilters::Blend(
      skity::ColorSetARGB(0x80, 0x30, 0xc0, 0x50), skity::BlendMode::kSrcOver));
  canvas->DrawImage(image_a, 66.f, 30.f);
  const float swap_rb[20] = {0.f, 0.f, 1.f, 0.f, 0.f,  //
                             0.f, 1.f, 0.f, 0.f, 0.f,  //
                             1.f, 0.f, 0.f, 0.f, 0.f,  //
                             0.f, 0.f, 0.f, 1.f, 0.f};
  paint.SetColorFilter(skity::ColorFilters::Matrix(swap_rb));
  canvas->DrawImage(image_a, 84.f, 38.f, nearest, &paint);
  paint.SetColorFilter(nullptr);

  canvas->DrawImageRect(image_c, skity::Rect::MakeWH(4.f, 4.f),
                        skity::Rect::MakeXYWH(66.f, 48.f, 26.f, 20.f), linear);

  paint.SetAlphaF(0.5f);
  canvas->DrawImageRect(image_b, skity::Rect::MakeWH(8.f, 8.f),
                        skity::Rect::MakeXYWH(20.f, 10.f, 16.f, 16.f), nearest);
  paint.SetAlphaF(1.f);

  canvas->DrawImageRect(image_a, skity::Rect::MakeWH(8.f, 8.f),
                        skity::Rect::MakeXYWH(50.f, 28.f, 40.f, 18.f), cubic);
}

TEST(SWAccel, ImageCanvasAccelMatchesLegacy) {
  constexpr int32_t kW = 96;
  constexpr int32_t kH = 72;

  skity::Bitmap legacy(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto legacy_canvas =
      skity::Canvas::MakeSoftwareCanvas(&legacy, kScalarCanvas);
  DrawImageScene(legacy_canvas.get());

  skity::Bitmap accel(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto accel_canvas = skity::Canvas::MakeSoftwareCanvas(&accel);
  DrawImageScene(accel_canvas.get());

  const uint32_t* lp = reinterpret_cast<const uint32_t*>(legacy.GetPixelAddr());
  const uint32_t* ap = reinterpret_cast<const uint32_t*>(accel.GetPixelAddr());
  for (size_t i = 0; i < static_cast<size_t>(kW) * kH; i++) {
    ASSERT_EQ(lp[i], ap[i])
        << "pixel " << i << " (x " << (i % kW) << ", y " << (i / kW) << ")"
        << std::hex << ": legacy " << lp[i] << " accel " << ap[i];
  }
}

// ---------------------------------------------------------------------------
// Glyph masks
// ---------------------------------------------------------------------------

// The contract both mask blends implement, spelled out once: the scalar
// path pipeline's destination-coverage chain for a solid fill, with the
// mask byte as the pixel coverage. Over memory words (0xAABBGGRR).
uint32_t MaskPixelRef(skity::BlendMode mode, uint32_t src_pm, uint8_t coverage,
                      uint32_t dst_mem) {
  const uint32_t dst_pm = skity::PMColorSwapRB(dst_mem);
  return skity::PMColorSwapRB(skity::ApplyCoverage(
      skity::PorterDuffBlend(src_pm, dst_pm, mode), dst_pm, coverage));
}

// The modes BlendMaskRect is expected to serve, spelled out so a shrunk
// dispatch table cannot pass together with the test: the two fused modes,
// kDst, and the separable modes whose full-coverage kernel is the brush's
// formula. Everything else stays on the scalar chain.
bool MaskServedExpected(skity::BlendMode mode) {
  switch (mode) {
    case skity::BlendMode::kClear:
    case skity::BlendMode::kSrc:
    case skity::BlendMode::kDst:
    case skity::BlendMode::kSrcOver:
    case skity::BlendMode::kPlus:
    case skity::BlendMode::kModulate:
    case skity::BlendMode::kScreen:
    case skity::BlendMode::kOverlay:
    case skity::BlendMode::kDarken:
    case skity::BlendMode::kLighten:
    case skity::BlendMode::kHardLight:
    case skity::BlendMode::kDifference:
    case skity::BlendMode::kExclusion:
    case skity::BlendMode::kMultiply:
      return true;
    default:
      return false;
  }
}

// The mask kernels must agree to the bit with BlendGlyphMaskRect, and both
// with the contract above, in every mode the accelerator serves: an opaque
// and a translucent source (the paint alpha is part of the premul color),
// coverage edges on rows longer than two staged chunks, and a rect that
// leaves the surface at the top and on the right. A mode it does not serve
// gets false with the pixels untouched.
TEST(SWAccel, MaskRectMatchesScalarChain) {
  constexpr int32_t kMaskW = 1100;
  constexpr int32_t kMaskH = 3;
  constexpr int32_t kDstW = 1088;
  constexpr int32_t kDstH = 8;
  constexpr int32_t kY = -1;
  std::vector<uint8_t> mask(kMaskW * kMaskH);
  uint32_t state = 0x9e3779b9u;
  for (auto& value : mask) {
    static const uint8_t kEdges[] = {0, 1, 64, 128, 200, 254, 255};
    value = kEdges[(NextRandom(state)) % 7];
  }

  for (skity::BlendMode mode : AllBlendModes()) {
    EXPECT_EQ(MaskServedExpected(mode), skity::sw_accel::SupportsMaskMode(mode))
        << "mode " << static_cast<int>(mode);
    const bool served = MaskServedExpected(mode);
    for (uint32_t src_pm : {0xff204060u, 0x80304050u, 0x01010203u}) {
      for (int32_t x0 : {0, -4, 100}) {
        std::vector<uint32_t> initial(kDstW * kDstH);
        for (auto& px : initial) {
          px = RandomColor(state);
        }
        // The contract, pixel by pixel, where the clipped rect lands.
        std::vector<uint32_t> expect = initial;
        for (int32_t y = std::max(kY, 0); y < std::min(kY + kMaskH, kDstH);
             y++) {
          for (int32_t x = std::max(x0, 0); x < std::min(x0 + kMaskW, kDstW);
               x++) {
            const uint8_t coverage =
                mask[static_cast<size_t>(y - kY) * kMaskW + (x - x0)];
            expect[static_cast<size_t>(y) * kDstW + x] =
                MaskPixelRef(mode, src_pm, coverage,
                             initial[static_cast<size_t>(y) * kDstW + x]);
          }
        }
        std::vector<uint32_t> scalar = initial;
        skity::BlendGlyphMaskRect(mask.data(), kMaskW, x0, kY, kMaskW, kMaskH,
                                  reinterpret_cast<uint8_t*>(scalar.data()),
                                  kDstW * 4, kDstW, kDstH, src_pm, mode);
        std::vector<uint32_t> kernel = initial;
        EXPECT_EQ(served,
                  skity::sw_accel::BlendMaskRect(
                      mode, src_pm, reinterpret_cast<uint8_t*>(kernel.data()),
                      kDstW * 4, kDstW, kDstH, x0, kY, mask.data(), kMaskW,
                      kMaskW, kMaskH))
            << "mode " << static_cast<int>(mode);
        for (size_t i = 0; i < expect.size(); i++) {
          ASSERT_EQ(expect[i], scalar[i])
              << "scalar mode " << static_cast<int>(mode) << " src " << std::hex
              << src_pm << std::dec << " x0 " << x0 << " pixel " << i;
          ASSERT_EQ(served ? expect[i] : initial[i], kernel[i])
              << "kernel mode " << static_cast<int>(mode) << " src " << std::hex
              << src_pm << std::dec << " x0 " << x0 << " pixel " << i;
        }
      }
    }
  }
}

void DrawTextScene(skity::Canvas* canvas) {
  skity::Paint paint;
  paint.SetTypeface(skity::Typeface::GetDefaultTypeface());
  paint.SetTextSize(24.f);
  paint.SetAntiAlias(true);
  paint.SetColor(skity::Color_BLACK);
  auto blob =
      skity::TextBlobBuilder().BuildTextBlob("Hello glyph atlas", paint);
  ASSERT_TRUE(blob);
  // Solid fill through the mask atlas.
  canvas->DrawTextBlob(blob.get(), 4.f, 28.f, paint);
  // Translucent fill: the paint alpha is part of the premul color.
  paint.SetAlphaF(0.5f);
  canvas->DrawTextBlob(blob.get(), 4.f, 56.f, paint);
  paint.SetAlphaF(1.f);

  // Under a run-encoded path clip: the glyph coverage composes with the
  // staged clip row per pixel, so the curve edge cuts through the glyphs.
  skity::Path clip_path;
  clip_path.MoveTo(0.f, 104.f);
  clip_path.QuadTo(64.f, 72.f, 128.f, 104.f);
  clip_path.Close();
  canvas->Save();
  canvas->ClipPath(clip_path, skity::Canvas::ClipOp::kIntersect);
  canvas->DrawTextBlob(blob.get(), 4.f, 100.f, paint);
  canvas->Restore();

  // Under a difference clip: a hole straight through the glyph rows.
  skity::Path hole;
  hole.AddRect(skity::Rect::MakeXYWH(60.f, 104.f, 24.f, 24.f));
  canvas->Save();
  canvas->ClipPath(hole, skity::Canvas::ClipOp::kDifference);
  canvas->DrawTextBlob(blob.get(), 4.f, 124.f, paint);
  canvas->Restore();
}

// Canvas-level A/B: the same text scene with the SIMD mask blend on and off
// must be pixel-identical (both arms take the glyph atlas; only the blend
// kernel differs, also for the rows composed with a staged clip). The glyph
// atlas is process-wide, so both arms share the cached masks.
TEST(SWAccel, TextCanvasAccelMatchesLegacy) {
  auto typeface = skity::Typeface::GetDefaultTypeface();
  if (typeface == nullptr) {
    GTEST_SKIP() << "no default typeface on this host";
  }
  constexpr int32_t kW = 128;
  constexpr int32_t kH = 128;

  skity::Bitmap legacy(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto legacy_canvas =
      skity::Canvas::MakeSoftwareCanvas(&legacy, kScalarCanvas);
  legacy_canvas->DrawColor(skity::ColorSetARGB(255, 240, 240, 240));
  DrawTextScene(legacy_canvas.get());

  skity::Bitmap accel(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto accel_canvas = skity::Canvas::MakeSoftwareCanvas(&accel);
  accel_canvas->DrawColor(skity::ColorSetARGB(255, 240, 240, 240));
  DrawTextScene(accel_canvas.get());

  // Anti-degenerate: the atlas must have actually served the glyphs (a
  // broken eligibility gate would silently run both arms through the path
  // pipeline and the test would still pass).
  skity::Font font(typeface, 24.f);
  const skity::GlyphID glyph = typeface->UnicharToGlyph('H');
  const auto desc =
      skity::ScalerContextDesc::MakeCanonicalized(font, skity::Paint());
  const auto cached = skity::SWGlyphAtlas::GetInstance()->GetGlyphMask(
      font, skity::Paint(), desc, skity::PackedGlyphID(glyph));
  ASSERT_TRUE(cached.IsReady()) << "the glyph atlas did not serve the scene";

  const uint32_t* lp = reinterpret_cast<const uint32_t*>(legacy.GetPixelAddr());
  const uint32_t* ap = reinterpret_cast<const uint32_t*>(accel.GetPixelAddr());
  for (size_t i = 0; i < static_cast<size_t>(kW) * kH; i++) {
    ASSERT_EQ(lp[i], ap[i])
        << "pixel " << i << " (x " << (i % kW) << ", y " << (i / kW) << ")"
        << std::hex << ": legacy " << lp[i] << " accel " << ap[i];
  }
}

// Text in every blend mode over a backdrop with varied color and alpha: the
// glyph mask blend takes the kernels in the served modes and the scalar
// chain in the others, and both arms must come out pixel-identical.
TEST(SWAccel, TextCanvasAccelMatchesLegacyInEveryMode) {
  auto typeface = skity::Typeface::GetDefaultTypeface();
  if (typeface == nullptr) {
    GTEST_SKIP() << "no default typeface on this host";
  }
  constexpr int32_t kW = 160;
  constexpr int32_t kH = 40;
  skity::Paint text;
  text.SetTypeface(typeface);
  text.SetTextSize(24.f);
  text.SetAntiAlias(true);
  text.SetColor(skity::ColorSetARGB(0xc0, 0x30, 0x80, 0xe0));
  auto blob =
      skity::TextBlobBuilder().BuildTextBlob("Glyphs in every mode", text);
  ASSERT_TRUE(blob);

  for (skity::BlendMode mode : AllBlendModes()) {
    SCOPED_TRACE(testing::Message() << "mode " << static_cast<int>(mode));
    const auto draw = [&](skity::Canvas* c) {
      for (int32_t x = 0; x < kW; x++) {
        const auto v = static_cast<uint8_t>(x * 255 / (kW - 1));
        skity::Paint backdrop;
        backdrop.SetColor(skity::ColorSetARGB(static_cast<uint8_t>(60 + x), v,
                                              static_cast<uint8_t>(255 - v),
                                              static_cast<uint8_t>(v / 2)));
        c->DrawRect(skity::Rect::MakeXYWH(x, 0.f, 1.f, static_cast<float>(kH)),
                    backdrop);
      }
      skity::Paint paint = text;
      paint.SetBlendMode(mode);
      c->DrawTextBlob(blob.get(), 2.f, 28.f, paint);
    };
    skity::Bitmap legacy(kW, kH, skity::AlphaType::kPremul_AlphaType);
    draw(skity::Canvas::MakeSoftwareCanvas(&legacy, kScalarCanvas).get());
    skity::Bitmap accel(kW, kH, skity::AlphaType::kPremul_AlphaType);
    draw(skity::Canvas::MakeSoftwareCanvas(&accel).get());

    const uint32_t* lp =
        reinterpret_cast<const uint32_t*>(legacy.GetPixelAddr());
    const uint32_t* ap =
        reinterpret_cast<const uint32_t*>(accel.GetPixelAddr());
    for (size_t i = 0; i < static_cast<size_t>(kW) * kH; i++) {
      ASSERT_EQ(lp[i], ap[i])
          << "pixel " << i << " (x " << (i % kW) << ", y " << (i / kW) << ")"
          << std::hex << ": legacy " << lp[i] << " accel " << ap[i];
    }
  }
  // A staged mode takes the kernels; the HSL ones stay on the scalar chain.
  EXPECT_TRUE(skity::sw_accel::SupportsMaskMode(skity::BlendMode::kPlus));
  EXPECT_FALSE(skity::sw_accel::SupportsMaskMode(skity::BlendMode::kColor));
}

// ---------------------------------------------------------------------------
// Drop-shadow tint
// ---------------------------------------------------------------------------

// The drop-shadow tint pass, one pixel: the coverage is the word's fourth
// byte, the new alpha is MulDiv255Round(coverage, the shadow alpha), the
// color channels are the shadow color's and a zero alpha writes zero.
uint32_t TintedShadowRef(uint32_t blurred, uint32_t shadow) {
  const auto coverage = static_cast<uint8_t>(blurred >> 24);
  const auto alpha =
      static_cast<uint8_t>(skity::MulDiv255Round(coverage, ColorGetA(shadow)));
  return alpha ? skity::PMColorSwapRB(skity::ColorSetA(shadow, alpha)) : 0u;
}

// Every coverage meets every shadow alpha: a row holds the coverages
// 0..255 under random color bytes, and each shadow alpha tints a copy.
TEST(SWAccel, DropShadowTintCoversEveryCoverageAndAlpha) {
  ASSERT_TRUE(skity::sw_accel::Available());
  constexpr int32_t kCoverages = 256;
  constexpr size_t kRowBytes = kCoverages * 4;
  uint32_t state = 0x160f53b1u;
  std::vector<uint32_t> blurred(kCoverages);
  for (int32_t coverage = 0; coverage < kCoverages; coverage++) {
    blurred[coverage] = (static_cast<uint32_t>(coverage) << 24) |
                        (NextRandom(state) & 0xffffffu);
  }
  for (uint32_t alpha = 0; alpha < 256; alpha++) {
    const uint32_t shadow = skity::ColorSetARGB(
        alpha, NextRandom(state) & 0xffu, NextRandom(state) & 0xffu,
        NextRandom(state) & 0xffu);
    SCOPED_TRACE(testing::Message() << "shadow " << std::hex << shadow
                                    << std::dec << " alpha " << alpha);
    std::vector<uint32_t> row = blurred;
    ASSERT_TRUE(
        skity::sw_accel::TintShadowRows(reinterpret_cast<uint8_t*>(row.data()),
                                        kRowBytes, kCoverages, 1, shadow));
    for (int32_t coverage = 0; coverage < kCoverages; coverage++) {
      ASSERT_EQ(row[coverage], TintedShadowRef(blurred[coverage], shadow))
          << "coverage " << coverage;
    }
  }
}

// Whole rows of random blurred words, longer than a vector and across
// the tail, with several shadows; and the same through padded rows.
TEST(SWAccel, DropShadowTintMatchesScalarChain) {
  ASSERT_TRUE(skity::sw_accel::Available());
  constexpr int32_t kW = 73;
  constexpr int32_t kH = 9;
  constexpr size_t kPadding = 8;
  constexpr uint8_t kUntouched = 0xa5;
  uint32_t state = 0x160f53b1u;
  for (uint32_t color :
       {0xff204060u, 0x8070a0d0u, 0x01ffffffu, 0x00abcdefu, 0xff000000u}) {
    SCOPED_TRACE(testing::Message() << "color " << std::hex << color);
    const size_t row_bytes = kW * 4 + kPadding;
    std::vector<uint8_t> plane(row_bytes * kH, kUntouched);
    for (int32_t y = 0; y < kH; y++) {
      for (int32_t x = 0; x < kW; x++) {
        uint32_t px = RandomColor(state);
        // The tint reads the alpha byte only, so any word stands in for
        // a blurred one; a zero one now and then hits the zero write.
        if (NextRandom(state) % 16 == 0) {
          px &= 0x00ffffffu;
        }
        memcpy(&plane[y * row_bytes + x * 4], &px, 4);
      }
    }
    const std::vector<uint8_t> before = plane;
    ASSERT_TRUE(skity::sw_accel::TintShadowRows(plane.data(), row_bytes, kW, kH,
                                                color));
    for (int32_t y = 0; y < kH; y++) {
      // The padding is not a pixel: nothing writes it.
      for (size_t i = kW * 4; i < row_bytes; i++) {
        ASSERT_EQ(plane[y * row_bytes + i], kUntouched)
            << "padding byte " << i << " of row " << y;
      }
      for (int32_t x = 0; x < kW; x++) {
        uint32_t got = 0;
        uint32_t was = 0;
        memcpy(&got, &plane[y * row_bytes + x * 4], 4);
        memcpy(&was, &before[y * row_bytes + x * 4], 4);
        ASSERT_EQ(got, TintedShadowRef(was, color))
            << "pixel " << y * kW + x << " (x " << x << ", y " << y << ")";
      }
    }
  }
}

// What the entry refuses: nothing is written, and false comes back.
TEST(SWAccel, DropShadowTintEntryRefusesWhatItCannotRun) {
  ASSERT_TRUE(skity::sw_accel::Available());
  constexpr int32_t kW = 16;
  constexpr int32_t kH = 2;
  constexpr size_t kRowBytes = kW * 4;
  std::vector<uint8_t> plane(kRowBytes * kH, 0x5a);

  EXPECT_FALSE(
      skity::sw_accel::TintShadowRows(nullptr, kRowBytes, kW, kH, 0xff204060u));
  EXPECT_FALSE(skity::sw_accel::TintShadowRows(plane.data(), kRowBytes, 0, kH,
                                               0xff204060u));
  EXPECT_FALSE(skity::sw_accel::TintShadowRows(plane.data(), kRowBytes, kW, 0,
                                               0xff204060u));
  EXPECT_FALSE(skity::sw_accel::TintShadowRows(plane.data(), kRowBytes - 4, kW,
                                               kH, 0xff204060u));
  for (uint8_t b : plane) {
    ASSERT_EQ(b, 0x5a);
  }
}

void DrawDropShadowScene(skity::Canvas* canvas) {
  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetColor(skity::ColorSetARGB(255, 30, 90, 200));
  skity::Path path;
  path.AddRect(skity::Rect::MakeXYWH(12.f, 12.f, 60.f, 40.f));
  path.AddCircle(58.f, 42.f, 22.f);
  // A shadow per style of offset and blur: down and right, up and tight,
  // a fully and a barely opaque color.
  const struct {
    float dx;
    float dy;
    float sigma_x;
    float sigma_y;
    skity::Color color;
  } kShadows[] = {
      {6.f, -5.f, 4.f, 4.f, skity::ColorSetARGB(160, 20, 40, 60)},
      {-4.f, 3.f, 1.5f, 6.f, skity::ColorSetARGB(255, 0, 0, 0)},
      {0.f, 0.f, 0.f, 0.f, skity::ColorSetARGB(1, 255, 255, 255)},
  };
  for (const auto& shadow : kShadows) {
    paint.SetImageFilter(
        skity::ImageFilters::DropShadow(shadow.dx, shadow.dy, shadow.sigma_x,
                                        shadow.sigma_y, shadow.color, nullptr));
    canvas->DrawPath(path, paint);
  }
  // The content pass on top exercises the unfiltered DrawImage composite
  // over the freshly tinted shadow.
  paint.SetImageFilter(nullptr);
  canvas->DrawPath(path, paint);
}

// Canvas-level A/B: the drop shadow with the accelerator on and off must
// be pixel-identical, blur and tint both.
TEST(SWAccel, DropShadowCanvasAccelMatchesLegacy) {
  constexpr int32_t kW = 96;
  constexpr int32_t kH = 72;

  skity::Bitmap legacy(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto legacy_canvas =
      skity::Canvas::MakeSoftwareCanvas(&legacy, kScalarCanvas);
  DrawDropShadowScene(legacy_canvas.get());

  skity::Bitmap accel(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto accel_canvas = skity::Canvas::MakeSoftwareCanvas(&accel);
  DrawDropShadowScene(accel_canvas.get());

  const uint32_t* lp = reinterpret_cast<const uint32_t*>(legacy.GetPixelAddr());
  const uint32_t* ap = reinterpret_cast<const uint32_t*>(accel.GetPixelAddr());
  for (size_t i = 0; i < static_cast<size_t>(kW) * kH; i++) {
    ASSERT_EQ(lp[i], ap[i])
        << "pixel " << i << " (x " << (i % kW) << ", y " << (i / kW) << ")"
        << std::hex << ": legacy " << lp[i] << " accel " << ap[i];
  }
}

// ---------------------------------------------------------------------------
// Morphology
// ---------------------------------------------------------------------------

// The scalar morphology pass, per byte channel: the min (dilate: the max)
// over the radius pixels on either side along the pass, clamped to the
// edge, with the radius clamped to the extent of the pass minus one.
void ReferenceMorph(const uint8_t* src, size_t src_stride, uint8_t* dst,
                    size_t dst_stride, int32_t width, int32_t height,
                    int32_t radius, bool vertical, bool dilate) {
  const int32_t extent = vertical ? height : width;
  const int32_t r = radius < extent - 1 ? radius : extent - 1;
  for (int32_t y = 0; y < height; y++) {
    for (int32_t x = 0; x < width; x++) {
      uint8_t px[4];
      for (int32_t c = 0; c < 4; c++) {
        int32_t acc = dilate ? 0 : 255;
        const int32_t center = vertical ? y : x;
        const int32_t lo = center - r > 0 ? center - r : 0;
        const int32_t hi = center + r < extent - 1 ? center + r : extent - 1;
        for (int32_t t = lo; t <= hi; t++) {
          const size_t tx =
              vertical ? static_cast<size_t>(x) : static_cast<size_t>(t);
          const size_t ty =
              vertical ? static_cast<size_t>(t) : static_cast<size_t>(y);
          const int32_t v = src[ty * src_stride + tx * 4 + c];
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

// Both passes against the scalar chain: erode and dilate, radii across the
// small-window sweep and the doubling levels (17 and 40 put the window
// past every vector length), sizes across the vector and the tail, a
// radius past the extent, byte data with both extremes. Bit-exact.
TEST(SWAccel, MorphRowsMatchScalarChain) {
  ASSERT_TRUE(skity::sw_accel::Available());
  constexpr int32_t kW = 73;
  constexpr int32_t kH = 37;
  uint32_t state = 0x2f6a91c7u;
  std::vector<uint8_t> src(static_cast<size_t>(kW) * kH * 4);
  for (auto& b : src) {
    b = static_cast<uint8_t>(NextRandom(state) & 0xff);
    if (NextRandom(state) % 16 == 0) {
      b = NextRandom(state) & 1 ? 0 : 255;
    }
  }

  std::vector<uint8_t> expect(src.size());
  std::vector<uint8_t> actual(src.size());
  for (bool dilate : {false, true}) {
    for (int32_t radius : {1, 2, 3, 5, 7, 15, 40, kW, kH + 5}) {
      for (int32_t w : {2, 3, 9, 16, 31, kW}) {
        for (int32_t h : {2, 5, kH}) {
          SCOPED_TRACE(testing::Message() << "dilate " << dilate << " radius "
                                          << radius << " " << w << "x" << h);
          const size_t stride = static_cast<size_t>(w) * 4;
          ReferenceMorph(src.data(), stride, expect.data(), stride, w, h,
                         radius, false, dilate);
          std::fill(actual.begin(), actual.end(), 0xcc);
          ASSERT_TRUE(skity::sw_accel::MorphHorizontalRows(
              src.data(), stride, actual.data(), stride, w, h, radius, dilate,
              0, h));
          for (int32_t y = 0; y < h; y++) {
            for (size_t i = 0; i < stride; i++) {
              ASSERT_EQ(expect[static_cast<size_t>(y) * stride + i],
                        actual[static_cast<size_t>(y) * stride + i])
                  << "horizontal byte " << i << " row " << y;
            }
          }

          ReferenceMorph(src.data(), stride, expect.data(), stride, w, h,
                         radius, true, dilate);
          std::fill(actual.begin(), actual.end(), 0xcc);
          ASSERT_TRUE(skity::sw_accel::MorphVerticalRows(
              src.data(), stride, actual.data(), stride, w, h, radius, dilate,
              0, w * 4));
          for (int32_t y = 0; y < h; y++) {
            for (size_t i = 0; i < stride; i++) {
              ASSERT_EQ(expect[static_cast<size_t>(y) * stride + i],
                        actual[static_cast<size_t>(y) * stride + i])
                  << "vertical byte " << i << " row " << y;
            }
          }
        }
      }
    }
  }

  // The range parameters on padded rows: rows [1, h) and byte columns
  // [4, stride) are rewritten, everything else keeps its fill.
  constexpr int32_t w = 21;
  constexpr int32_t h = 11;
  constexpr size_t stride = static_cast<size_t>(w) * 4;
  constexpr size_t kPadding = 8;
  constexpr size_t row_bytes = stride + kPadding;
  constexpr uint8_t kUntouched = 0xcc;
  std::vector<uint8_t> padded_src(row_bytes * h, kUntouched);
  std::vector<uint8_t> padded_dst(row_bytes * h, kUntouched);
  for (int32_t y = 0; y < h; y++) {
    memcpy(&padded_src[y * row_bytes], &src[y * stride], stride);
  }
  ReferenceMorph(padded_src.data(), row_bytes, expect.data(), stride, w, h, 3,
                 false, true);
  ASSERT_TRUE(skity::sw_accel::MorphHorizontalRows(padded_src.data(), row_bytes,
                                                   padded_dst.data(), row_bytes,
                                                   w, h, 3, true, 1, h));
  for (int32_t y = 0; y < h; y++) {
    for (size_t i = 0; i < row_bytes; i++) {
      const bool written = y != 0 && i < stride;
      const uint8_t want =
          written ? expect[static_cast<size_t>(y) * stride + i] : kUntouched;
      ASSERT_EQ(want, padded_dst[static_cast<size_t>(y) * row_bytes + i])
          << "row range byte " << i << " row " << y;
    }
  }
  ReferenceMorph(padded_src.data(), row_bytes, expect.data(), stride, w, h, 3,
                 true, false);
  std::fill(padded_dst.begin(), padded_dst.end(), kUntouched);
  ASSERT_TRUE(skity::sw_accel::MorphVerticalRows(
      padded_src.data(), row_bytes, padded_dst.data(), row_bytes, w, h, 3,
      false, 4, static_cast<int32_t>(stride)));
  for (int32_t y = 0; y < h; y++) {
    for (size_t i = 0; i < row_bytes; i++) {
      const bool written = i >= 4 && i < stride;
      const uint8_t want =
          written ? expect[static_cast<size_t>(y) * stride + i] : kUntouched;
      ASSERT_EQ(want, padded_dst[static_cast<size_t>(y) * row_bytes + i])
          << "column range byte " << i << " row " << y;
    }
  }

  // What the entries refuse: nothing is written, and false comes back. A
  // radius of 0 and a pass one pixel long are the identity, which the
  // caller's scalar pass already is.
  std::fill(padded_dst.begin(), padded_dst.end(), kUntouched);
  EXPECT_FALSE(skity::sw_accel::MorphHorizontalRows(
      nullptr, row_bytes, padded_dst.data(), row_bytes, w, h, 3, true, 0, h));
  EXPECT_FALSE(skity::sw_accel::MorphHorizontalRows(
      padded_src.data(), row_bytes, nullptr, row_bytes, w, h, 3, true, 0, h));
  EXPECT_FALSE(skity::sw_accel::MorphHorizontalRows(
      padded_src.data(), stride - 4, padded_dst.data(), row_bytes, w, h, 3,
      true, 0, h));
  EXPECT_FALSE(skity::sw_accel::MorphHorizontalRows(
      padded_src.data(), row_bytes, padded_dst.data(), stride - 4, w, h, 3,
      true, 0, h));
  EXPECT_FALSE(skity::sw_accel::MorphHorizontalRows(
      padded_src.data(), row_bytes, padded_dst.data(), row_bytes, w, h, 0, true,
      0, h));
  EXPECT_FALSE(skity::sw_accel::MorphHorizontalRows(
      padded_src.data(), row_bytes, padded_dst.data(), row_bytes, w, 0, 3, true,
      0, h));
  EXPECT_FALSE(skity::sw_accel::MorphHorizontalRows(
      padded_src.data(), row_bytes, padded_dst.data(), row_bytes, 1, h, 3, true,
      0, h));
  EXPECT_FALSE(skity::sw_accel::MorphVerticalRows(
      nullptr, row_bytes, padded_dst.data(), row_bytes, w, h, 3, true, 0,
      static_cast<int32_t>(stride)));
  EXPECT_FALSE(skity::sw_accel::MorphVerticalRows(
      padded_src.data(), stride - 4, padded_dst.data(), row_bytes, w, h, 3,
      true, 0, static_cast<int32_t>(stride)));
  EXPECT_FALSE(skity::sw_accel::MorphVerticalRows(
      padded_src.data(), row_bytes, padded_dst.data(), row_bytes, w, 0, 3, true,
      0, static_cast<int32_t>(stride)));
  EXPECT_FALSE(skity::sw_accel::MorphVerticalRows(
      padded_src.data(), row_bytes, padded_dst.data(), row_bytes, w, 1, 3, true,
      0, static_cast<int32_t>(stride)));
  for (uint8_t b : padded_dst) {
    ASSERT_EQ(b, kUntouched);
  }
  // An empty range is nothing to do.
  EXPECT_TRUE(skity::sw_accel::MorphHorizontalRows(padded_src.data(), row_bytes,
                                                   padded_dst.data(), row_bytes,
                                                   w, h, 3, true, 0, 0));
  EXPECT_TRUE(skity::sw_accel::MorphVerticalRows(
      padded_src.data(), row_bytes, padded_dst.data(), row_bytes, w, h, 3, true,
      static_cast<int32_t>(stride), 0));
  for (uint8_t b : padded_dst) {
    ASSERT_EQ(b, kUntouched);
  }
}

void DrawMorphologyScene(skity::Canvas* canvas) {
  skity::Paint bg;
  bg.SetColor(skity::ColorSetARGB(255, 28, 28, 34));
  canvas->DrawRect(skity::Rect::MakeWH(96, 72), bg);

  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetColor(skity::ColorSetARGB(255, 220, 60, 60));
  paint.SetImageFilter(skity::ImageFilters::Dilate(3.f, 5.f));
  canvas->DrawRect(skity::Rect::MakeXYWH(8, 8, 40, 28), paint);

  paint.SetImageFilter(skity::ImageFilters::Erode(4.f, 2.f));
  paint.SetColor(skity::ColorSetARGB(255, 40, 180, 90));
  canvas->DrawCircle(62, 44, 18, paint);

  // A radius of 0.5 truncates to an identity pass along x; only the pass
  // along y filters.
  paint.SetImageFilter(skity::ImageFilters::Dilate(0.5f, 3.f));
  paint.SetColor(skity::ColorSetARGB(200, 200, 160, 30));
  canvas->DrawRect(skity::Rect::MakeXYWH(52, 8, 36, 20), paint);
}

// Canvas-level A/B: erode and dilate with the accelerator on and off must
// be pixel-identical.
TEST(SWAccel, MorphologyCanvasAccelMatchesLegacy) {
  constexpr int32_t kW = 96;
  constexpr int32_t kH = 72;

  skity::Bitmap legacy(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto legacy_canvas =
      skity::Canvas::MakeSoftwareCanvas(&legacy, kScalarCanvas);
  DrawMorphologyScene(legacy_canvas.get());

  skity::Bitmap accel(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto accel_canvas = skity::Canvas::MakeSoftwareCanvas(&accel);
  DrawMorphologyScene(accel_canvas.get());

  const uint32_t* lp = reinterpret_cast<const uint32_t*>(legacy.GetPixelAddr());
  const uint32_t* ap = reinterpret_cast<const uint32_t*>(accel.GetPixelAddr());
  for (size_t i = 0; i < static_cast<size_t>(kW) * kH; i++) {
    ASSERT_EQ(lp[i], ap[i])
        << "pixel " << i << " (x " << (i % kW) << ", y " << (i / kW) << ")"
        << std::hex << ": legacy " << lp[i] << " accel " << ap[i];
  }
}

// ---------------------------------------------------------------------------
// Color filter rows
// ---------------------------------------------------------------------------

// A row of memory words. The color filters unpremultiply through a table
// and take any bytes; the blends mix the operands, which is byte-exact
// only on premul ones (the accelerator's input domain), so the blend row
// keeps every channel under the alpha.
std::vector<uint32_t> ColorFilterRow(uint32_t& state, size_t count,
                                     bool premul_only) {
  std::vector<uint32_t> row(count);
  for (auto& w : row) {
    w = NextRandom(state);
    if (premul_only || NextRandom(state) % 4 == 0) {
      const uint32_t a = NextRandom(state) % 256;
      const auto channel = [&]() {
        return a == 0 ? 0u : NextRandom(state) % (a + 1);
      };
      w = (a << 24) | (channel() << 16) | (channel() << 8) | channel();
    }
  }
  return row;
}

// The matrix and gamma row kernels against the filters' own scalar call:
// coefficient sets that stress the int16 quantization, the truncating /255
// and both clamp directions, rows past the vector and across the tail.
// Bit-exact. The words are kRGBA memory, the scalar call takes a PMColor.
TEST(SWAccel, ColorFilterMatrixGammaRowsMatchScalar) {
  ASSERT_TRUE(skity::sw_accel::Available());
  constexpr size_t kN = 73;
  uint32_t state = 0x5d3a81cfu;
  const std::vector<uint32_t> row = ColorFilterRow(state, kN, false);
  const auto scalar = [](const skity::ColorFilter& filter, uint32_t word) {
    return skity::PMColorSwapRB(filter.FilterColor(skity::PMColorSwapRB(word)));
  };

  const float kMatrices[][20] = {
      {1.f, 0.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f,
       0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f},
      {0.7f, -0.2f, 0.1f, 0.f,  10.f, -0.3f, 0.9f, -0.1f, 0.f, -20.f,
       0.1f, -0.2f, 0.8f, 0.1f, 5.f,  0.f,   0.f,  0.f,   1.f, 0.f},
      {128.4f, 0.f, 0.f,   0.f,   -16000.f, 0.f,  -128.4f, 0.f,  0.f,   16000.f,
       0.f,    0.f, 64.2f, 64.2f, -8000.f,  0.5f, 0.5f,    0.5f, -1.5f, 127.f},
  };
  for (const auto& coefficients : kMatrices) {
    // Constructed directly: the factory folds the identity to nullptr.
    const skity::MatrixColorFilter filter(coefficients);
    SCOPED_TRACE(testing::Message()
                 << "matrix " << std::hex
                 << *reinterpret_cast<const uint32_t*>(coefficients));
    std::vector<uint32_t> actual = row;
    ASSERT_TRUE(skity::sw_accel::ApplyMatrixColorFilterRow(
        actual.data(), kN, filter.GetMatrixI16()));
    for (size_t i = 0; i < kN; i++) {
      ASSERT_EQ(scalar(filter, row[i]), actual[i])
          << "matrix filter word " << i << std::hex << " want "
          << scalar(filter, row[i]) << " actual " << actual[i];
    }
  }

  const std::shared_ptr<skity::ColorFilter> gammas[] = {
      skity::ColorFilters::LinearToSRGBGamma(),
      skity::ColorFilters::SRGBToLinearGamma()};
  for (const auto& filter : gammas) {
    ASSERT_NE(filter, nullptr);
    const auto* gamma =
        static_cast<const skity::SRGBGammaColorFilter*>(As_CFB(filter.get()));
    std::vector<uint32_t> actual = row;
    ASSERT_TRUE(skity::sw_accel::ApplyGammaColorFilterRow(actual.data(), kN,
                                                          gamma->GetTable()));
    for (size_t i = 0; i < kN; i++) {
      ASSERT_EQ(scalar(*filter, row[i]), actual[i])
          << "gamma filter word " << i << std::hex << " want "
          << scalar(*filter, row[i]) << " actual " << actual[i];
    }
  }
}

// The blend stage gives the top-level blend color filter's words (see
// ImageRowsTakeTheColorFilter): SrcOver through the exact row kernel,
// PorterDuffBlend itself; every other mode through the solid kernels,
// whose scalar twin truncates a few coefficient modes, and whose Sqrt for
// kSoftLight is an approximation.
TEST(SWAccel, BlendColorFilterRowMatchesScalar) {
  ASSERT_TRUE(skity::sw_accel::Available());
  constexpr size_t kN = 73;
  uint32_t state = 0x5d3a81cfu;
  const std::vector<uint32_t> row = ColorFilterRow(state, kN, true);
  // Premul colors, as a blend color filter's word always is: the scalar
  // PorterDuffBlend adds whole words, so a channel over its alpha would
  // carry into the next one.
  for (BlendMode mode : AllBlendModes()) {
    for (uint32_t color :
         {0xff204060u, 0x80407030u, 0x01010101u, 0xffffffffu, 0x00000000u}) {
      SCOPED_TRACE(testing::Message() << "mode " << static_cast<int>(mode)
                                      << " color " << std::hex << color);
      std::vector<uint32_t> actual = row;
      ASSERT_TRUE(
          skity::sw_accel::BlendColorFilterRow(actual.data(), kN, color, mode));
      std::vector<uint32_t> expect(kN);
      for (size_t i = 0; i < kN; i++) {
        const uint32_t src_pm = skity::PMColorSwapRB(row[i]);
        expect[i] = skity::PMColorSwapRB(
            mode == BlendMode::kSrcOver
                ? skity::PorterDuffBlend(color, src_pm, mode)
                : skity::sw_accel::CoeffBlendPM(color, src_pm, mode));
      }
      ExpectSolidReference(expect, actual, mode, "blend color filter row");
    }
  }
}

// What the entries refuse: nothing is written, and false comes back.
TEST(SWAccel, ColorFilterRowsRefuseWhatTheyCannotRun) {
  ASSERT_TRUE(skity::sw_accel::Available());
  std::vector<uint32_t> row(16, 0x8040c020u);
  const std::vector<uint32_t> before = row;
  int16_t matrix[20] = {};
  uint8_t lut[256] = {};

  EXPECT_FALSE(skity::sw_accel::BlendColorFilterRow(nullptr, 16, 0xff204060u,
                                                    BlendMode::kSrcOver));
  EXPECT_FALSE(skity::sw_accel::BlendColorFilterRow(row.data(), 0, 0xff204060u,
                                                    BlendMode::kSrcOver));
  EXPECT_FALSE(skity::sw_accel::ApplyMatrixColorFilterRow(nullptr, 16, matrix));
  EXPECT_FALSE(
      skity::sw_accel::ApplyMatrixColorFilterRow(row.data(), 16, nullptr));
  EXPECT_FALSE(
      skity::sw_accel::ApplyMatrixColorFilterRow(row.data(), 0, matrix));
  EXPECT_FALSE(skity::sw_accel::ApplyGammaColorFilterRow(nullptr, 16, lut));
  EXPECT_FALSE(
      skity::sw_accel::ApplyGammaColorFilterRow(row.data(), 16, nullptr));
  EXPECT_FALSE(skity::sw_accel::ApplyGammaColorFilterRow(row.data(), 0, lut));
  ASSERT_EQ(row, before);
}

void DrawColorFilterScene(skity::Canvas* canvas) {
  // A texture with every alpha and unrelated channels.
  skity::Bitmap tex(48, 48, skity::AlphaType::kPremul_AlphaType);
  uint32_t state = 0x2468ace0u;
  for (uint32_t y = 0; y < tex.Height(); y++) {
    for (uint32_t x = 0; x < tex.Width(); x++) {
      const uint32_t a = NextRandom(state) % 256;
      const auto channel = [&]() {
        return static_cast<uint8_t>(a == 0 ? 0 : NextRandom(state) % (a + 1));
      };
      const uint8_t r = channel();
      const uint8_t g = channel();
      const uint8_t b = channel();
      tex.SetPixel(x, y, skity::ColorSetARGB(static_cast<uint8_t>(a), r, g, b));
    }
  }
  auto image = skity::Image::MakeImage(tex.GetPixmap());
  const skity::SamplingOptions linear{skity::FilterMode::kLinear,
                                      skity::MipmapMode::kNone};

  const float kTint[20] = {0.7f,  -0.2f, 0.1f,  0.f,  10.f,  -0.3f, 0.9f,
                           -0.1f, 0.f,   -20.f, 0.1f, -0.2f, 0.8f,  0.1f,
                           5.f,   0.f,   0.f,   0.f,  1.f,   0.f};
  const float kGray[20] = {0.3f, 0.6f, 0.1f, 0.f,  0.f,  0.3f, 0.6f,
                           0.1f, 0.f,  0.f,  0.3f, 0.6f, 0.1f, 0.f,
                           0.f,  0.f,  0.f,  0.f,  1.f,  0.f};
  const std::shared_ptr<skity::ColorFilter> kFilters[] = {
      skity::ColorFilters::Matrix(kTint),
      skity::ColorFilters::LinearToSRGBGamma(),
      skity::ColorFilters::SRGBToLinearGamma(),
      skity::ColorFilters::Compose(skity::ColorFilters::Matrix(kGray),
                                   skity::ColorFilters::LinearToSRGBGamma()),
      skity::ColorFilters::Compose(
          skity::ColorFilters::Blend(skity::ColorSetARGB(255, 40, 200, 120),
                                     skity::BlendMode::kMultiply),
          skity::ColorFilters::Matrix(kTint)),
      skity::ColorFilters::Compose(
          skity::ColorFilters::LinearToSRGBGamma(),
          skity::ColorFilters::Compose(
              skity::ColorFilters::Matrix(kGray),
              skity::ColorFilters::Blend(
                  skity::ColorSetARGB(128, 255, 255, 255),
                  skity::BlendMode::kSrcOver))),
  };

  skity::Paint paint;
  int32_t slot = 0;
  for (const auto& filter : kFilters) {
    ASSERT_NE(filter, nullptr);
    const float x = 4.f + 60.f * (slot % 3);
    const float y = 4.f + 60.f * (slot / 3);
    // Scaled with linear sampling, in place, and as the color filter image
    // filter (which draws the layer through the same brush).
    paint.SetColorFilter(filter);
    canvas->DrawImageRect(image, skity::Rect::MakeWH(48.f, 48.f),
                          skity::Rect::MakeXYWH(x, y, 56.f, 56.f), linear);
    canvas->Save();
    canvas->Translate(x, y);
    paint.SetImageFilter(skity::ImageFilters::ColorFilter(filter));
    canvas->DrawImage(image, 0.f, 0.f, linear, &paint);
    canvas->Restore();
    paint.SetColorFilter(nullptr);
    paint.SetImageFilter(nullptr);
    slot++;
  }
}

// Canvas-level A/B: images under matrix, gamma and composed color filters
// must be pixel-identical with the accelerator on and off.
TEST(SWAccel, ColorFilterCanvasAccelMatchesLegacy) {
  constexpr int32_t kW = 184;
  constexpr int32_t kH = 124;

  skity::Bitmap legacy(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto legacy_canvas =
      skity::Canvas::MakeSoftwareCanvas(&legacy, kScalarCanvas);
  DrawColorFilterScene(legacy_canvas.get());

  skity::Bitmap accel(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto accel_canvas = skity::Canvas::MakeSoftwareCanvas(&accel);
  DrawColorFilterScene(accel_canvas.get());

  const uint32_t* lp = reinterpret_cast<const uint32_t*>(legacy.GetPixelAddr());
  const uint32_t* ap = reinterpret_cast<const uint32_t*>(accel.GetPixelAddr());
  for (size_t i = 0; i < static_cast<size_t>(kW) * kH; i++) {
    ASSERT_EQ(lp[i], ap[i])
        << "pixel " << i << " (x " << (i % kW) << ", y " << (i / kW) << ")"
        << std::hex << ": legacy " << lp[i] << " accel " << ap[i];
  }
}

// ---------------------------------------------------------------------------
// Mask filter styles
// ---------------------------------------------------------------------------

// The mask filter's scalar style pass over a blurred bitmap, with the raw
// layer as the mask: the loops of MaskFilterOnFilter.
void ScalarMaskStyle(skity::Bitmap* raw, skity::Bitmap* blurred,
                     skity::BlurStyle style) {
  for (uint32_t y = 0; y < raw->Height(); ++y) {
    for (uint32_t x = 0; x < raw->Width(); ++x) {
      const skity::Color raw_color = raw->GetPixel(x, y);
      const uint32_t raw_a = ColorGetA(raw_color);
      const skity::Color blur_c = blurred->GetPixel(x, y);
      const uint32_t blur_a = ColorGetA(blur_c);
      if (style == skity::BlurStyle::kSolid) {
        if (raw_a > 0) {
          blurred->SetPixel(x, y, raw_color);
        }
      } else if (style == skity::BlurStyle::kOuter) {
        if (raw_a > 0 && raw_a >= blur_a) {
          blurred->SetPixel(x, y, skity::Color_TRANSPARENT);
        }
      } else if (raw_a > 0) {
        constexpr float kFactor = 1.f / 255.f;
        blurred->SetPixel(x, y,
                          skity::AlphaMulQ(blur_c, kFactor * raw_a * blur_a));
      } else {
        blurred->SetPixel(x, y, skity::Color_TRANSPARENT);
      }
    }
  }
}

// Every pair of alphas meets the style kernels: a layer whose raw alpha is
// the column and whose blurred alpha is the row. Then a small random one
// with padded rows. Bit-exact with the scalar loops.
TEST(SWAccel, MaskFilterStylesMatchScalarLoops) {
  ASSERT_TRUE(skity::sw_accel::Available());
  uint32_t state = 0x51ed270bu;
  const skity::BlurStyle kStyles[] = {skity::BlurStyle::kSolid,
                                      skity::BlurStyle::kOuter,
                                      skity::BlurStyle::kInner};
  const struct {
    uint32_t w;
    uint32_t h;
    size_t padding;
  } kLayers[] = {{256, 256, 0}, {73, 9, 8}};
  constexpr uint8_t kUntouched = 0xcc;

  for (const auto& layer : kLayers) {
    const size_t pixels = static_cast<size_t>(layer.w) * layer.h * 4;
    const size_t stride = static_cast<size_t>(layer.w) * 4 + layer.padding;
    // The two layers as kRGBA memory words [R, G, B, A], premul.
    std::vector<uint8_t> raw_pixels(pixels), blurred_pixels(pixels);
    for (size_t i = 0; i < pixels; i += 4) {
      for (std::vector<uint8_t>* plane : {&raw_pixels, &blurred_pixels}) {
        uint32_t a;
        if (layer.w == 256) {
          // The raw alpha is the column, the blurred alpha the row.
          a = plane == &raw_pixels ? (i / 4) % layer.w : (i / 4) / layer.w;
        } else {
          a = NextRandom(state) % 256;
        }
        const auto channel = [&]() {
          return static_cast<uint8_t>(a == 0 ? 0 : NextRandom(state) % (a + 1));
        };
        (*plane)[i] = channel();
        (*plane)[i + 1] = channel();
        (*plane)[i + 2] = channel();
        (*plane)[i + 3] = static_cast<uint8_t>(a);
      }
    }
    skity::Bitmap raw(layer.w, layer.h, skity::AlphaType::kPremul_AlphaType);
    memcpy(raw.GetPixelAddr(), raw_pixels.data(), pixels);

    // The padded planes the kernel reads and writes.
    std::vector<uint8_t> raw_rows(stride * layer.h, kUntouched);
    std::vector<uint8_t> actual_rows(stride * layer.h, kUntouched);
    for (uint32_t y = 0; y < layer.h; y++) {
      memcpy(&raw_rows[y * stride], &raw_pixels[y * layer.w * 4], layer.w * 4);
    }

    for (skity::BlurStyle style : kStyles) {
      SCOPED_TRACE(testing::Message() << "style " << static_cast<int>(style)
                                      << " " << layer.w << "x" << layer.h);
      skity::Bitmap expect(layer.w, layer.h,
                           skity::AlphaType::kPremul_AlphaType);
      memcpy(expect.GetPixelAddr(), blurred_pixels.data(), pixels);
      ScalarMaskStyle(&raw, &expect, style);

      std::fill(actual_rows.begin(), actual_rows.end(), kUntouched);
      for (uint32_t y = 0; y < layer.h; y++) {
        memcpy(&actual_rows[y * stride], &blurred_pixels[y * layer.w * 4],
               layer.w * 4);
      }
      ASSERT_TRUE(skity::sw_accel::MaskFilterStyleRows(
          raw_rows.data(), stride, actual_rows.data(), stride, layer.w, layer.h,
          style));
      for (uint32_t y = 0; y < layer.h; y++) {
        // The padding is not a pixel: nothing writes it.
        for (size_t i = layer.w * 4; i < stride; i++) {
          ASSERT_EQ(actual_rows[y * stride + i], kUntouched)
              << "padding byte " << i << " of row " << y;
        }
        for (uint32_t x = 0; x < layer.w; x++) {
          const skity::Color want = expect.GetPixel(x, y);
          const uint8_t* got = &actual_rows[y * stride + x * 4];
          ASSERT_EQ(skity::ColorSetARGB(got[3], got[0], got[1], got[2]), want)
              << "x=" << x << " y=" << y;
        }
      }
    }
  }
}

// What the entry refuses: nothing is written, and false comes back. The
// normal style has no pass to run.
TEST(SWAccel, MaskFilterStyleRowsRefuseWhatTheyCannotRun) {
  ASSERT_TRUE(skity::sw_accel::Available());
  constexpr int32_t kW = 16;
  constexpr int32_t kH = 2;
  constexpr size_t kStride = kW * 4;
  std::vector<uint8_t> raw(kStride * kH, 0x5a);
  std::vector<uint8_t> blurred(kStride * kH, 0x5a);

  EXPECT_FALSE(skity::sw_accel::MaskFilterStyleRows(
      nullptr, kStride, blurred.data(), kStride, kW, kH,
      skity::BlurStyle::kOuter));
  EXPECT_FALSE(skity::sw_accel::MaskFilterStyleRows(
      raw.data(), kStride, nullptr, kStride, kW, kH, skity::BlurStyle::kOuter));
  EXPECT_FALSE(skity::sw_accel::MaskFilterStyleRows(
      raw.data(), kStride, blurred.data(), kStride, 0, kH,
      skity::BlurStyle::kOuter));
  EXPECT_FALSE(skity::sw_accel::MaskFilterStyleRows(
      raw.data(), kStride, blurred.data(), kStride, kW, 0,
      skity::BlurStyle::kOuter));
  EXPECT_FALSE(skity::sw_accel::MaskFilterStyleRows(
      raw.data(), kStride - 4, blurred.data(), kStride, kW, kH,
      skity::BlurStyle::kOuter));
  EXPECT_FALSE(skity::sw_accel::MaskFilterStyleRows(
      raw.data(), kStride, blurred.data(), kStride - 4, kW, kH,
      skity::BlurStyle::kOuter));
  EXPECT_FALSE(skity::sw_accel::MaskFilterStyleRows(
      raw.data(), kStride, blurred.data(), kStride, kW, kH,
      skity::BlurStyle::kNormal));
  for (uint8_t b : blurred) {
    ASSERT_EQ(b, 0x5a);
  }
}

// ---------------------------------------------------------------------------
// StackBlur kernels
// ---------------------------------------------------------------------------

// One blurred byte in the direct form of a StackBlur pass along the row
// (horizontal) or the column: the triangular weight sum over the window
// clamped to the plane, whose rows are row_bytes apart.
uint8_t StackBlurByteRef(const uint8_t* plane, size_t row_bytes, int32_t width,
                         int32_t height, int32_t radius, int32_t x, int32_t y,
                         int32_t c, bool horizontal) {
  const int32_t length = horizontal ? width : height;
  uint64_t acc = 0;
  for (int32_t k = -radius; k <= radius; k++) {
    const int64_t at = static_cast<int64_t>(horizontal ? x : y) + k;
    const int64_t clamped =
        std::min<int64_t>(std::max<int64_t>(at, 0), length - 1);
    const size_t px = static_cast<size_t>(horizontal ? clamped : x);
    const size_t py = static_cast<size_t>(horizontal ? y : clamped);
    acc += static_cast<uint64_t>(radius + 1 - std::abs(k)) *
           plane[py * row_bytes + px * 4 + static_cast<size_t>(c)];
  }
  return static_cast<uint8_t>(
      (acc * static_cast<uint64_t>(skity::StackBlurMulSum(radius))) >>
      skity::StackBlurShrSum(radius));
}

// True when dst holds the pass of src over the strip [begin, end) of its
// rows (horizontal) or its columns, and keeps `untouched` everywhere else.
// A mismatch is reported through `at`.
bool StackBlurStripMatches(const uint8_t* src, const uint8_t* dst,
                           int32_t width, int32_t height, int32_t radius,
                           bool horizontal, int32_t begin, int32_t end,
                           uint8_t untouched, size_t* at) {
  const size_t row_bytes = static_cast<size_t>(width) * 4;
  for (int32_t y = 0; y < height; y++) {
    for (int32_t x = 0; x < width; x++) {
      const bool inside =
          horizontal ? y >= begin && y < end : x >= begin && x < end;
      for (int32_t c = 0; c < 4; c++) {
        const uint8_t expect =
            inside ? StackBlurByteRef(src, row_bytes, width, height, radius, x,
                                      y, c, horizontal)
                   : untouched;
        const size_t i = static_cast<size_t>(y) * row_bytes +
                         static_cast<size_t>(x) * 4 + static_cast<size_t>(c);
        if (dst[i] != expect) {
          *at = i;
          return false;
        }
      }
    }
  }
  return true;
}

// Both kernels against the direct form of the pass, on planes from one
// pixel to more than a vector group per axis and with radii from the
// smallest to the clamp, over the whole plane and over a strip of it.
TEST(SWAccel, StackBlurKernelsMatchTheDirectSum) {
  ASSERT_TRUE(skity::sw_accel::Available());
  const struct {
    int32_t w;
    int32_t h;
  } kSizes[] = {{1, 1},   {1, 17},  {19, 1},  {7, 5}, {37, 23},
                {96, 80}, {140, 3}, {3, 140}, {38, 9}};
  const int32_t kRadii[] = {2, 3, 7, 19, 100, 254};
  constexpr uint8_t kUntouched = 0xa5;

  for (const auto& size : kSizes) {
    const size_t row_bytes = static_cast<size_t>(size.w) * 4;
    std::vector<uint8_t> src(row_bytes * size.h);
    for (size_t i = 0; i < src.size(); i++) {
      src[i] = static_cast<uint8_t>((i * 73 + 19) & 0xff);
    }
    std::vector<uint8_t> dst(src.size());
    size_t at = 0;

    for (int32_t radius : kRadii) {
      SCOPED_TRACE(testing::Message()
                   << size.w << "x" << size.h << " radius " << radius);
      // Rows [1, h - 1): the first and the last row stay untouched (every
      // row does on a plane too flat for a strip).
      std::fill(dst.begin(), dst.end(), kUntouched);
      ASSERT_TRUE(skity::sw_accel::StackBlurHorizontal(
          src.data(), row_bytes, dst.data(), row_bytes, size.w, size.h, radius,
          1, size.h - 1));
      EXPECT_TRUE(StackBlurStripMatches(src.data(), dst.data(), size.w, size.h,
                                        radius, true, 1, size.h - 1, kUntouched,
                                        &at))
          << "horizontal strip at byte " << at;

      // All the rows.
      std::fill(dst.begin(), dst.end(), kUntouched);
      ASSERT_TRUE(skity::sw_accel::StackBlurHorizontal(
          src.data(), row_bytes, dst.data(), row_bytes, size.w, size.h, radius,
          0, size.h));
      EXPECT_TRUE(StackBlurStripMatches(src.data(), dst.data(), size.w, size.h,
                                        radius, true, 0, size.h, kUntouched,
                                        &at))
          << "horizontal pass at byte " << at;

      // Columns [2, w - 1) in place: the vertical pass reads the plane it
      // writes, so the strip is the pass of the plane the entry started
      // from, and the columns outside it keep their bytes.
      std::copy(src.begin(), src.end(), dst.begin());
      ASSERT_TRUE(skity::sw_accel::StackBlurVertical(
          dst.data(), row_bytes, size.w, size.h, radius, 2, size.w - 1));
      std::vector<uint8_t> expected(src);
      for (int32_t y = 0; y < size.h; y++) {
        for (int32_t x = 2; x < size.w - 1; x++) {
          for (int32_t c = 0; c < 4; c++) {
            expected[static_cast<size_t>(y) * row_bytes + x * 4 + c] =
                StackBlurByteRef(src.data(), row_bytes, size.w, size.h, radius,
                                 x, y, c, false);
          }
        }
      }
      EXPECT_TRUE(dst == expected) << "vertical strip";

      // All the columns.
      std::copy(src.begin(), src.end(), dst.begin());

      std::copy(src.begin(), src.end(), dst.begin());
      ASSERT_TRUE(skity::sw_accel::StackBlurVertical(
          dst.data(), row_bytes, size.w, size.h, radius, 0, size.w));
      EXPECT_TRUE(StackBlurStripMatches(src.data(), dst.data(), size.w, size.h,
                                        radius, false, 0, size.w, kUntouched,
                                        &at))
          << "vertical pass at byte " << at;
    }
  }
}

// What the entries refuse: nothing is written, and false comes back. An
// empty strip is nothing to do, and true comes back.
TEST(SWAccel, StackBlurEntriesRefuseWhatTheyCannotRun) {
  ASSERT_TRUE(skity::sw_accel::Available());
  constexpr int32_t kW = 16;
  constexpr int32_t kH = 1;
  constexpr size_t kRowBytes = kW * 4;
  uint8_t src[kRowBytes] = {};
  uint8_t dst[kRowBytes];
  const uint8_t kFill = 0x5a;
  std::fill(dst, dst + kRowBytes, kFill);

  EXPECT_FALSE(skity::sw_accel::StackBlurHorizontal(
      nullptr, kRowBytes, dst, kRowBytes, kW, kH, 4, 0, kH));
  EXPECT_FALSE(skity::sw_accel::StackBlurHorizontal(
      src, kRowBytes, nullptr, kRowBytes, kW, kH, 4, 0, kH));
  EXPECT_FALSE(skity::sw_accel::StackBlurHorizontal(
      src, kRowBytes, dst, kRowBytes, 0, kH, 4, 0, kH));
  EXPECT_FALSE(skity::sw_accel::StackBlurHorizontal(
      src, kRowBytes, dst, kRowBytes, kW, 0, 4, 0, kH));
  EXPECT_FALSE(skity::sw_accel::StackBlurHorizontal(
      src, kRowBytes, dst, kRowBytes, kW, kH, 1, 0, kH));
  EXPECT_FALSE(skity::sw_accel::StackBlurHorizontal(
      src, kRowBytes, dst, kRowBytes, kW, kH, 255, 0, kH));
  EXPECT_FALSE(skity::sw_accel::StackBlurHorizontal(
      src, kRowBytes - 4, dst, kRowBytes, kW, kH, 4, 0, kH));
  EXPECT_FALSE(skity::sw_accel::StackBlurHorizontal(
      src, kRowBytes, dst, kRowBytes - 4, kW, kH, 4, 0, kH));

  EXPECT_FALSE(
      skity::sw_accel::StackBlurVertical(nullptr, kRowBytes, kW, kH, 4, 0, kW));
  EXPECT_FALSE(
      skity::sw_accel::StackBlurVertical(dst, kRowBytes, 0, kH, 4, 0, kW));
  EXPECT_FALSE(
      skity::sw_accel::StackBlurVertical(dst, kRowBytes, kW, 0, 4, 0, kW));
  EXPECT_FALSE(
      skity::sw_accel::StackBlurVertical(dst, kRowBytes, kW, kH, 1, 0, kW));
  EXPECT_FALSE(
      skity::sw_accel::StackBlurVertical(dst, kRowBytes, kW, kH, 255, 0, kW));
  EXPECT_FALSE(
      skity::sw_accel::StackBlurVertical(dst, kRowBytes - 4, kW, kH, 4, 0, kW));

  for (size_t i = 0; i < kRowBytes; i++) {
    ASSERT_EQ(dst[i], kFill) << "byte " << i;
  }

  EXPECT_TRUE(skity::sw_accel::StackBlurHorizontal(src, kRowBytes, dst,
                                                   kRowBytes, kW, kH, 4, 0, 0));
  EXPECT_TRUE(skity::sw_accel::StackBlurHorizontal(
      src, kRowBytes, dst, kRowBytes, kW, kH, 4, -3, 0));
  EXPECT_TRUE(
      skity::sw_accel::StackBlurVertical(dst, kRowBytes, kW, kH, 4, 5, 5));
  EXPECT_TRUE(skity::sw_accel::StackBlurVertical(dst, kRowBytes, kW, kH, 4, kW,
                                                 kW + 2));
  for (size_t i = 0; i < kRowBytes; i++) {
    ASSERT_EQ(dst[i], kFill) << "byte " << i << " after an empty strip";
  }
}

void DrawBlurScene(skity::Canvas* canvas) {
  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetColor(skity::ColorSetARGB(255, 30, 90, 200));

  // A blurred circle through each mask filter style.
  const skity::BlurStyle styles[] = {
      skity::BlurStyle::kNormal, skity::BlurStyle::kSolid,
      skity::BlurStyle::kOuter, skity::BlurStyle::kInner};
  for (size_t i = 0; i < 4; i++) {
    paint.SetMaskFilter(skity::MaskFilter::MakeBlur(styles[i], 4.f + i));
    canvas->DrawCircle(24.f + 48.f * i, 28.f, 14.f, paint);
  }

  // Image filters: a blur with a sigma per axis, a drop shadow, and two
  // blurs composed.
  paint.SetMaskFilter(nullptr);
  paint.SetImageFilter(skity::ImageFilters::Blur(4.f, 1.5f));
  canvas->DrawRect(skity::Rect::MakeXYWH(8.f, 48.f, 40.f, 24.f), paint);
  paint.SetImageFilter(skity::ImageFilters::DropShadow(
      4.f, 6.f, 3.f, 3.f, skity::ColorSetARGB(160, 200, 40, 20), nullptr));
  canvas->DrawRect(skity::Rect::MakeXYWH(72.f, 48.f, 40.f, 24.f), paint);
  paint.SetImageFilter(
      skity::ImageFilters::Compose(skity::ImageFilters::Blur(2.f, 2.f),
                                   skity::ImageFilters::Blur(3.f, 0.f)));
  canvas->DrawRect(skity::Rect::MakeXYWH(8.f, 84.f, 100.f, 20.f), paint);
}

// Canvas-level A/B: the same blurred scene with the accelerator on and off
// must be pixel-identical. The off arm now reaches the blur: the filter
// gets the canvas' settings.
TEST(SWAccel, BlurCanvasAccelMatchesLegacy) {
  constexpr int32_t kW = 160;
  constexpr int32_t kH = 112;

  skity::Bitmap legacy(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto legacy_canvas =
      skity::Canvas::MakeSoftwareCanvas(&legacy, kScalarCanvas);
  legacy_canvas->DrawColor(skity::ColorSetARGB(255, 240, 240, 240));
  DrawBlurScene(legacy_canvas.get());

  skity::Bitmap accel(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto accel_canvas = skity::Canvas::MakeSoftwareCanvas(&accel);
  accel_canvas->DrawColor(skity::ColorSetARGB(255, 240, 240, 240));
  DrawBlurScene(accel_canvas.get());

  const uint32_t* lp = reinterpret_cast<const uint32_t*>(legacy.GetPixelAddr());
  const uint32_t* ap = reinterpret_cast<const uint32_t*>(accel.GetPixelAddr());
  for (size_t i = 0; i < static_cast<size_t>(kW) * kH; i++) {
    ASSERT_EQ(lp[i], ap[i])
        << "pixel " << i << " (x " << (i % kW) << ", y " << (i / kW) << ")"
        << std::hex << ": legacy " << lp[i] << " accel " << ap[i];
  }
}

// The three styles over layers with many alphas: translucent fills, AA
// edges, a blur of radius 1 (a copy) and a layer of two shapes the mask
// filter is applied to on restore.
void DrawMaskStyleScene(skity::Canvas* canvas) {
  const skity::BlurStyle styles[] = {skity::BlurStyle::kSolid,
                                     skity::BlurStyle::kOuter,
                                     skity::BlurStyle::kInner};
  skity::Paint paint;
  paint.SetAntiAlias(true);
  for (size_t i = 0; i < 3; i++) {
    paint.SetColor(skity::ColorSetARGB(140, 200, 60, 30));
    paint.SetMaskFilter(skity::MaskFilter::MakeBlur(styles[i], 1.f));
    canvas->DrawRect(skity::Rect::MakeXYWH(10.f + 50.f * i, 8.f, 28.f, 20.f),
                     paint);
    paint.SetColor(skity::ColorSetARGB(90, 20, 160, 220));
    paint.SetMaskFilter(skity::MaskFilter::MakeBlur(styles[i], 7.f));
    canvas->DrawCircle(24.f + 50.f * i, 54.f, 16.f, paint);
  }

  paint.SetMaskFilter(nullptr);
  skity::Paint layer_paint;
  layer_paint.SetMaskFilter(
      skity::MaskFilter::MakeBlur(skity::BlurStyle::kInner, 5.f));
  canvas->SaveLayer(skity::Rect::MakeWH(160.f, 112.f), layer_paint);
  paint.SetColor(skity::ColorSetARGB(120, 40, 40, 40));
  canvas->DrawCircle(40.f, 92.f, 14.f, paint);
  canvas->DrawRect(skity::Rect::MakeXYWH(70.f, 80.f, 30.f, 24.f), paint);
  canvas->Restore();
}

// Canvas-level A/B over the style pass: the same scene with the accelerator
// on and off must be pixel-identical.
TEST(SWAccel, MaskStylesCanvasAccelMatchesLegacy) {
  constexpr int32_t kW = 160;
  constexpr int32_t kH = 112;

  skity::Bitmap legacy(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto legacy_canvas =
      skity::Canvas::MakeSoftwareCanvas(&legacy, kScalarCanvas);
  legacy_canvas->DrawColor(skity::ColorSetARGB(255, 240, 240, 240));
  DrawMaskStyleScene(legacy_canvas.get());

  skity::Bitmap accel(kW, kH, skity::AlphaType::kPremul_AlphaType);
  auto accel_canvas = skity::Canvas::MakeSoftwareCanvas(&accel);
  accel_canvas->DrawColor(skity::ColorSetARGB(255, 240, 240, 240));
  DrawMaskStyleScene(accel_canvas.get());

  const uint32_t* lp = reinterpret_cast<const uint32_t*>(legacy.GetPixelAddr());
  const uint32_t* ap = reinterpret_cast<const uint32_t*>(accel.GetPixelAddr());
  for (size_t i = 0; i < static_cast<size_t>(kW) * kH; i++) {
    ASSERT_EQ(lp[i], ap[i])
        << "pixel " << i << " (x " << (i % kW) << ", y " << (i / kW) << ")"
        << std::hex << ": legacy " << lp[i] << " accel " << ap[i];
  }
}

#endif  // SKITY_SW_ACCEL
