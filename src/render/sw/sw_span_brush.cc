// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/sw/sw_span_brush.hpp"

#include <array>
#include <cmath>
#include <cstring>

#ifdef SKITY_SW_ACCEL
#include "src/render/sw/accel/sw_accel.hpp"
#endif

#include <skity/effect/color_filter.hpp>
#include <skity/graphic/bitmap.hpp>

#include "src/base/base_macros.hpp"
#include "src/effect/color_filter_base.hpp"
#include "src/geometry/geometry.hpp"
#include "src/graphic/color_priv.hpp"
#include "src/tracing.hpp"

// The SIMD nearest-sampling fast path below is the only image fast lane on
// accelerator-less builds (Android/iOS today); accelerator builds unify image
// sampling on the scalar chain instead, the semantics the accelerated image
// kernels are anchored to (same reasoning as the row blenders in
// blend_mode.cc).
#ifndef SKITY_SW_ACCEL
#ifdef SKITY_ARM_NEON
#include "src/graphic/color_priv_neon.hpp"
#elif defined(SKITY_X86_SSE2)
#include "src/graphic/color_priv_sse2.hpp"
#endif
#endif

namespace skity {

namespace {
float RemapFloatTile(float t, TileMode tile_mode) {
  if (tile_mode == TileMode::kClamp) {
    t = std::clamp(t, 0.0f, 1.0f);
  } else if (tile_mode == TileMode::kRepeat) {
    t = glm::fract(t);
  } else if (tile_mode == TileMode::kMirror) {
    float t1 = t - 1;
    float t2 = t1 - 2 * std::floor(t1 * 0.5) - 1;
    t = std::abs(t2);
  }
  return t;
}

// The solid color already carries the paint alpha: the solid brush must not
// fold it in a second time.
SWBrushArgs WithoutPaintAlpha(SWBrushArgs args) {
  args.global_alpha = 1.f;
  return args;
}
}  // namespace

void SWSpanBrush::Brush() {
  SKITY_TRACE_EVENT(SWSpanBrush_Brush);

  auto i_width = static_cast<int32_t>(bitmap_->Width());
  auto i_height = static_cast<int32_t>(bitmap_->Height());

  OnPreBrush();
  for (size_t i = 0; i < spans_size_; i++) {
    Span const& span = p_spans_[i];

    auto x = span.x;
    auto y = span.y;
    auto len = span.len;

    if (y < 0 || y >= i_height) {
      continue;
    }

    if (x >= i_width || x + len < 0) {
      continue;
    }

    if (x < 0) {
      len += x;
      x = 0;
    }

    if (x + len >= i_width) {
      len = i_width - x;
    }

    if (len <= 0) {
      continue;
    }

    BrushH(x, y, len, span.cover);
  }
  OnPostBrush();
}

void SWSpanBrush::BrushH(int32_t x, int32_t y, int32_t length,
                         uint8_t coverage) {
  const PMColor opacity =
      ColorSetARGB(global_alpha_, global_alpha_, global_alpha_, global_alpha_);

  // Sample once at x for a single pixel or when every pixel has the same color.
  if (length == 1 || PureColor()) {
    PMColor color = CalculateColor(x, y);

    if (global_alpha_ != 255) {
      color = PMColorMul(color, opacity);
    }

    if (color_filter_) {
      color = color_filter_->FilterColor(color);
    }
    render_target_.BlendPixelH(x, y, color, length, blend_, coverage);
  } else {
    // Produce the dense color row into the buffer shared by all spans of the
    // draw, then blend it in one call.
    if (row_colors_.size() < static_cast<size_t>(length)) {
      row_colors_.resize(static_cast<size_t>(length));
    }

    for (int32_t l = 0; l < length; l++) {
      PMColor color = CalculateColor(x + l, y);
      if (global_alpha_ != 255) {
        color = PMColorMul(color, opacity);
      }

      if (color_filter_) {
        color = color_filter_->FilterColor(color);
      }

      row_colors_[l] = color;
    }

    render_target_.BlendPixelH(x, y, row_colors_.data(), length, blend_,
                               coverage);
  }
}

SolidColorBrush::SolidColorBrush(const SWBrushArgs& args, Color4f color)
    : SWSpanBrush(WithoutPaintAlpha(args)), color_(Color4fToColor(color)) {
  color_ = ColorToPMColor(color_);
}

Color SolidColorBrush::CalculateColor(int32_t, int32_t) {
  SKITY_TRACE_EVENT(SolidColorBrush_CalculateColor);

  return color_;
}

Color GradientColorBrush::CalculateColor(int32_t x, int32_t y) {
  // for unsupport gradient type
  Color4f c = Color4f{};
  Color color = Color4fToColor(c);
  color = ColorToPMColor(color);
  return color;
}

namespace {

Matrix PointsToUnit(const Shader::GradientInfo& info,
                    Shader::GradientType type) {
  if (type == Shader::GradientType::kLinear) {
    Vec2 start = Vec2{(info.point[0])};
    Vec2 stop = Vec2{info.point[1]};
    Vec2 ss = stop - start;
    float length = ss.Length();
    float scale = length > 0 ? 1.0f / length : 0;
    Vec2 unit_ss = ss * scale;
    float sine = -unit_ss.y;
    float cosine = unit_ss.x;

    Matrix rotate;
    rotate.SetScaleX(cosine);
    rotate.SetSkewX(-sine);
    rotate.SetSkewY(sine);
    rotate.SetScaleY(cosine);

    return rotate *                       //
           Matrix::Scale(scale, scale) *  //
           Matrix::Translate(-start.x, -start.y);

  } else if (type == Shader::GradientType::kRadial) {
    float radius = info.radius[0];
    Vec2 center = FromPoint(info.point[0]);
    float scale = radius > 0 ? 1.0f / radius : 0;
    return Matrix::Scale(scale, scale) *
           Matrix::Translate(-center.x, -center.y);
  } else if (type == Shader::GradientType::kSweep) {
    Vec2 center = FromPoint(info.point[0]);
    return Matrix::Translate(-center.x, -center.y);
  }

  return Matrix{};
}

Matrix PointsToUnit(const Point& p0, const Point& p1) {
  Vec2 start = FromPoint(p0);
  Vec2 stop = FromPoint(p1);
  Vec2 ss = stop - start;
  float length = ss.Length();
  float scale = length > 0 ? 1.0f / length : 0;
  Vec2 unit_ss = ss * scale;
  float sine = -unit_ss.y;
  float cosine = unit_ss.x;

  Matrix rotate;
  rotate.SetScaleX(cosine);
  rotate.SetSkewX(-sine);
  rotate.SetSkewY(sine);
  rotate.SetScaleY(cosine);

  return rotate *                       //
         Matrix::Scale(scale, scale) *  //
         Matrix::Translate(-start.x, -start.y);
}

}  // namespace

GradientColorBrush::GradientColorBrush(const GradientBrushArgs& args)
    : SWSpanBrush(args.draw), info_(args.info), type_(args.type) {}

namespace {

Vec2 inline MapPoint(const Vec2& src, const Matrix& m) {
  return {src.x * m.GetScaleX() + src.y * m.GetSkewX() + m.GetTranslateX(),
          src.x * m.GetSkewY() + src.y * m.GetScaleY() + m.GetTranslateY()};
}

}  // namespace

Color4f GradientColorBrush::LerpColor(float current) {
  if (FloatNearlyZero(current)) {
    current = 0.0f;
  } else if (FloatNearlyZero(current - 1.0f)) {
    current = 1.0f;
  }

  if ((info_.tile_mode == TileMode::kDecal &&
       (current < 0.0 || current >= 1.0))) {
    return Colors::kTransparent;
  }

  current = RemapFloatTile(current, info_.tile_mode);

  int32_t color_count = info_.colors.size();
  int32_t stop_count = info_.color_offsets.size();

  int32_t start_index = 0;
  int32_t end_index = 1;

  float step = 1.f / (color_count - 1);

  if (stop_count > 0 && current <= info_.color_offsets[0]) {
    return info_.colors[0];
  }

  int32_t i = 0;
  float start = 0.f;
  float end = 0.f;

  for (i = 0; i < color_count - 1; i++) {
    if (stop_count > 0) {
      start = info_.color_offsets[i];
      end = info_.color_offsets[i + 1];
    } else {
      start = step * i;
      end = step * (i + 1);
    }

    // Half-open like the GPU's stop scan: at a hard stop the color is the
    // one after it, and t = 1 falls through to the last stop.
    if (current >= start && current < end) {
      start_index = i;
      end_index = i + 1;
      break;
    }
  }

  if (i == color_count - 1 && color_count > 0) {
    return info_.colors[color_count - 1];
  }

  float total = end - start;
  float value = current - start;

  float mix_value = 0.5f;
  if (total > 0) {
    mix_value = value / total;
  }

  return info_.colors[start_index] * (1 - mix_value) +
         info_.colors[end_index] * mix_value;
}

class LinearGradientColorBrush : public GradientColorBrush {
 public:
  explicit LinearGradientColorBrush(const GradientBrushArgs& args)
      : GradientColorBrush(args),
        points_to_unit_(PointsToUnit(info_, type_) * args.device_to_local) {}
  ~LinearGradientColorBrush() override = default;

 protected:
  Color CalculateColor(int32_t x, int32_t y) override {
    SKITY_TRACE_EVENT(LinearGradientColorBrush_CalculateColor);

    Vec2 src{x + 0.5f, y + 0.5f};
    Color4f c = LerpColor(MapPoint(src, points_to_unit_).x);
    Color color = FinalizeColor4f(c);
    return color;
  }

 private:
  Matrix points_to_unit_ = {};
};

class SweepGradientColorBrush : public GradientColorBrush {
 public:
  explicit SweepGradientColorBrush(const GradientBrushArgs& args)
      : GradientColorBrush(args),
        points_to_unit_(PointsToUnit(info_, type_) * args.device_to_local) {}
  ~SweepGradientColorBrush() override = default;

 protected:
  Color CalculateColor(int32_t x, int32_t y) override {
    SKITY_TRACE_EVENT(SweepGradientColorBrush_CalculateColor);

    Vec2 src{x + 0.5f, y + 0.5f};
    auto mapped = MapPoint(src, points_to_unit_);

    float angle = std::atan2(-mapped.y, -mapped.x);

    auto bias = info_.radius[0];
    auto scale = info_.radius[1];

    constexpr static float k1Over2Pi = 0.1591549430918;
    float t = (angle * k1Over2Pi + 0.5 + bias) * scale;
    Color4f c = LerpColor(t);
    Color color = FinalizeColor4f(c);
    return color;
  }

 private:
  Matrix points_to_unit_ = {};
};

class RadialGradientColorBrush : public GradientColorBrush {
 public:
  explicit RadialGradientColorBrush(const GradientBrushArgs& args)
      : GradientColorBrush(args),
        points_to_unit_(PointsToUnit(info_, type_) * args.device_to_local) {}
  ~RadialGradientColorBrush() override = default;

 protected:
  Color CalculateColor(int32_t x, int32_t y) override {
    SKITY_TRACE_EVENT(RadialGradientColorBrush_CalculateColor);

    Vec2 src{x + 0.5f, y + 0.5f};
    Color4f c = LerpColor(MapPoint(src, points_to_unit_).Length());
    Color color = FinalizeColor4f(c);
    return color;
  }

 private:
  Matrix points_to_unit_ = {};
};

class ConicalGradientColorBrush : public GradientColorBrush {
 public:
  explicit ConicalGradientColorBrush(const GradientBrushArgs& args)
      : GradientColorBrush(args),
        device_to_local_(args.device_to_local),
        points_to_unit_(PointsToUnit(info_, type_)) {}
  ~ConicalGradientColorBrush() override = default;

 protected:
  Color CalculateColor(int32_t x, int32_t y) override {
    SKITY_TRACE_EVENT(ConicalGradientColorBrush_CalculateColor);

    Color4f c = CalculateConical(x, y);
    Color color = FinalizeColor4f(c);
    return color;
  }

  void OnPreBrush() override {
    SKITY_TRACE_EVENT(ConicalGradientColorBrush_OnPreBrush);

    c0_ = info_.point[0];
    c1_ = info_.point[1];
    r0_ = info_.radius[0];
    r1_ = info_.radius[1];
    delta_center_ = (c1_ - c0_).Length();
    delta_radius_ = std::abs(r1_ - r0_);

    if (r0_ < 0 || r1_ < 0) {
      return;
    }

    radial_ = delta_center_ < kNearlyZero;
    strip_ = delta_radius_ < kNearlyZero;

    if (radial_) {
      if (!strip_) {
        // t runs from 0 on the r0 circle to 1 on the r1 circle, so a radius
        // that shrinks (r1 < r0) walks the stops the other way round.
        scale_ = 1.0 / delta_radius_;
        scale_sign_ = r1_ < r0_ ? -1.f : 1.f;
        bias_ = r0_ / delta_radius_;
      }
    } else if (strip_) {
      c0c1_transform_ = PointsToUnit(c0_, c1_);
    } else {
      swap_01_ = r1_ < kNearlyZero;
      if (swap_01_) {
        std::swap(c0_, c1_);
        std::swap(r0_, r1_);
      }
      f_ = r0_ / (r0_ - r1_);
      cf_ = c0_ * (1.f - f_) + c1_ * f_;
      r1_ = r1_ / (c1_ - cf_).Length();
      r1_square_ = r1_ * r1_;

      cfc1_tranform_ = PointsToUnit(cf_, c1_);
    }
  }
  void OnPostBrush() override {}

 private:
  Color4f CalculateConical(int32_t x, int32_t y) {
    if (r0_ < 0 || r1_ < 0) {
      return Colors::kTransparent;
    }

    float t = 0;
    Vec2 p{x + 0.5f, y + 0.5f};
    p = MapPoint(p, device_to_local_);
    if (radial_) {
      // degenerate case 1: codes from shader
      if (strip_) {
        return Colors::kTransparent;
      }
      Vec2 pt = (p - FromPoint(c0_)) * scale_;
      t = (pt.Length() - bias_) * scale_sign_;
    } else if (strip_) {
      // degenerate case 2: codes from shader
      float r = r0_ / delta_center_;
      float r_2 = r * r;

      p = MapPoint(p, c0c1_transform_);
      t = r_2 - p.y * p.y;
      if (t < 0.0) {
        return Colors::kTransparent;
      }
      t = p.x + sqrt(t);
    } else {
      // general case: codes from https://skia.org/docs/dev/design/conical/
      p = MapPoint(p, cfc1_tranform_);

      float xt = -1.f;
      if (std::abs(r1_ - 1.f) < kNearlyZero) {
        xt = (p.x * p.x + p.y * p.y) / 2;
      } else if (r1_ > 1.f) {
        float m = r1_square_ - 1.f;
        float delta = m * p.y * p.y + r1_square_ * p.x * p.x;
        xt = (std::sqrt(delta) - p.x) / m;
      } else {
        float m = r1_square_ - 1.f;
        float delta = m * p.y * p.y + r1_square_ * p.x * p.x;
        if (delta > 0) {
          float xt1 = (std::sqrt(delta) - p.x) / m;
          float xt2 = (-std::sqrt(delta) - p.x) / m;
          xt = 1.f - f_ < 0 ? std::min(xt1, xt2) : std::max(xt1, xt2);
        }
      }

      if (xt < 0) {
        return Colors::kTransparent;
      }

      t = f_ + (1.f - f_) * xt;
      if (swap_01_) {
        t = 1.0 - t;
      }
    }

    return LerpColor(t);
  }

 private:
  Matrix device_to_local_ = {};
  Matrix points_to_unit_ = {};
  // All filed names are from https://skia.org/docs/dev/design/conical/
  Point c0_ = {};
  Point c1_ = {};
  float r0_ = {};
  float r1_ = {};
  float r1_square_ = {};
  float delta_center_ = {};
  float delta_radius_ = {};
  bool radial_ = {};
  bool strip_ = {};
  float scale_ = {};
  float scale_sign_ = {};
  float bias_ = {};
  Matrix c0c1_transform_ = {};
  bool swap_01_ = {};
  float f_ = {};
  Point cf_ = {};
  Matrix cfc1_tranform_ = {};
};

#ifdef SKITY_SW_ACCEL
// Gradient fill through the SIMD accelerator: precomputes the stop table in
// OnPreBrush and hands the whole span list to sw_accel::FillGradientSpans in
// one pass. kSrc/kSrcOver are fused fetch+blend kernels bit-exact with the
// scalar brush up to the LUT interpolation; every other mode goes through
// the staged row handoff. All four gradient types are served: sweep
// evaluates Highway's vector Atan2, conical runs the scalar brush's cases
// through the same LUT. A color filter is baked into a table of this draw:
// the paint alpha and the filter are applied to every entry, in the brush's
// order. Configurations the kernels do not serve (unpremul or non-RGBA
// surfaces, a filter that paints the transparent pixels of a decal or
// conical gradient, and what BuildParams declines - hard stops, degenerate
// gradients) keep the legacy path.
class AcceleratedGradientColorBrush : public GradientColorBrush {
 public:
  explicit AcceleratedGradientColorBrush(const GradientBrushArgs& args)
      : GradientColorBrush(args),
        device_to_local_(args.device_to_local),
        global_alpha(args.draw.global_alpha) {
    // The scalar twin that renders when the accelerator is disabled, trips
    // its Validate fuse, or rejects this configuration at draw time. The
    // factory only creates this brush for the four gradient types, so the
    // fallback is always the matching real legacy brush - falling through
    // to the base SWSpanBrush loop would call GradientColorBrush's
    // transparent unsupported-type stub instead and draw nothing.
    switch (args.type) {
      case Shader::GradientType::kRadial:
        fallback_ = std::make_unique<RadialGradientColorBrush>(args);
        break;
      case Shader::GradientType::kSweep:
        fallback_ = std::make_unique<SweepGradientColorBrush>(args);
        break;
      case Shader::GradientType::kConical:
        fallback_ = std::make_unique<ConicalGradientColorBrush>(args);
        break;
      default:
        fallback_ = std::make_unique<LinearGradientColorBrush>(args);
        break;
    }
  }

  ~AcceleratedGradientColorBrush() override = default;

  void Brush() override {
    // Brush() runs before the base class would call OnPreBrush(), so the
    // params (including the LUT build) are constructed here, once, lazily -
    // and only when the accelerator would actually run, so the legacy
    // fallback arm never pays for them. Antialiased edges (partially covered
    // spans) stay on the kernels too: FillGradientSpans gives them the
    // brush's own write-side coverage step.
    if (!params_built_ && sw_accel::Available()) {
      params_built_ = true;
      use_accel_ = BuildParams();
    }
    if (use_accel_) {
      Bitmap* bitmap = CurrentBitmap();
      if (sw_accel::FillGradientSpans(
              params_, GetBlendMode(), bitmap->GetPixelAddr(),
              bitmap->RowBytes(), static_cast<int32_t>(bitmap->Width()),
              static_cast<int32_t>(bitmap->Height()), GetSpans(),
              GetSpanSize())) {
        return;
      }
      // Disabled or unavailable at draw time; nothing has been written yet.
    }
    fallback_->Brush();
  }

 private:
  bool BuildParams() {
    if (!sw_accel::Available()) {
      return false;
    }
    const auto& offsets = info_.color_offsets;
    const int32_t count = static_cast<int32_t>(info_.colors.size());
    // A short offsets table would read out of bounds below (the legacy scan
    // has the same assumption); keep such gradients on the scalar path.
    if (count < 2 ||
        (!offsets.empty() && offsets.size() < info_.colors.size())) {
      return false;
    }
    // A hard stop (two stops on one position) is a color jump inside one
    // LUT cell: the interpolated LUT would smear it across the cell and
    // keep the color before it beyond the end of a clamped gradient. The
    // scalar path resolves it exactly.
    for (size_t i = 1; i < offsets.size(); i++) {
      if (offsets[i] == offsets[i - 1]) {
        return false;
      }
    }
    const Matrix m = PointsToUnit(info_, type_) * device_to_local_;
    params_.type = type_ == Shader::GradientType::kRadial ? 1 : 0;
    params_.m00 = m.GetScaleX();
    params_.m01 = m.GetSkewX();
    params_.m02 = m.GetTranslateX();
    params_.m10 = m.GetSkewY();
    params_.m11 = m.GetScaleY();
    params_.m12 = m.GetTranslateY();
    const float values[6] = {params_.m00, params_.m01, params_.m02,
                             params_.m10, params_.m11, params_.m12};
    // Degenerate transforms make t non-finite.
    bool finite = true;
    for (float v : values) {
      finite = finite && std::isfinite(v);
    }
    if (type_ == Shader::GradientType::kSweep) {
      // Sweep bias / scale ride GradientInfo::radius (MakeSweepFull: bias =
      // -t0, scale = 1 / (t1 - t0)).
      params_.type = 2;
      params_.sweep_bias = info_.radius[0];
      params_.sweep_scale = info_.radius[1];
      finite = finite && std::isfinite(params_.sweep_bias) &&
               std::isfinite(params_.sweep_scale);
    } else if (type_ == Shader::GradientType::kConical) {
      if (!ClassifyConical(&finite)) {
        return false;
      }
    }
    if (!finite) {
      return false;
    }
    params_.tile_mode = static_cast<int32_t>(info_.tile_mode);
    // The paint alpha, as the same byte the scalar brush folds in BrushH.
    // The kernels apply it to the fetched color; it is never baked into the
    // cached table, so the cache stays keyed on the stop table and an
    // animated alpha reuses one entry.
    params_.global_alpha = static_cast<uint8_t>(255 * global_alpha);
    params_.use_offsets = !offsets.empty();
    params_.premul_stops = info_.gradientFlags != 0;
    if (params_.use_offsets) {
      params_.first_offset = offsets.front();
    }
    params_.color_count = count;
    // Segment table with the legacy values: declared offsets, or the uniform
    // step grid (LerpColor computes step * i with the same float ops).
    const float step = 1.f / (count - 1);
    seg_start_.resize(static_cast<size_t>(count) - 1);
    seg_end_.resize(static_cast<size_t>(count) - 1);
    for (int32_t i = 0; i < count - 1; i++) {
      if (params_.use_offsets) {
        seg_start_[i] = offsets[i];
        seg_end_[i] = offsets[i + 1];
      } else {
        seg_start_[i] = step * i;
        seg_end_[i] = step * (i + 1);
      }
    }
    params_.seg_start = seg_start_.data();
    params_.seg_end = seg_end_.data();
    params_.colors = &info_.colors.front().e[0];
    ColorFilter* filter = GetColorFilter();
    // The kernels paint the pixels outside a decal range or a conical
    // gradient's cone transparent without consulting the table. The brush
    // filters that transparent color like any other, so a filter that does
    // not leave it transparent cannot run on the table.
    if (filter != nullptr &&
        (info_.tile_mode == TileMode::kDecal ||
         type_ == Shader::GradientType::kConical) &&
        filter->FilterColor(0) != 0) {
      return false;
    }
    // Fetch the baked stop chain from the per-thread LUT cache (keyed on
    // the stop table only - animated transforms reuse one entry). The
    // pointer is valid for this draw, which is exactly its lifetime here.
    const uint32_t* base_lut = sw_accel::AcquireGradientLUT(params_);
    if (base_lut == nullptr) {
      return false;
    }
    params_.lut = base_lut;
    params_.lut_entries = 512;
    if (filter != nullptr) {
      // The brush folds the paint alpha into every color and filters the
      // result (BrushH); the table takes both, once per entry instead of
      // once per pixel, and stays private to this draw so the cache keeps
      // its key on the stop table.
      const uint8_t alpha = params_.global_alpha;
      const PMColor opacity = ColorSetARGB(alpha, alpha, alpha, alpha);
      for (size_t i = 0; i < filtered_lut_.size(); i++) {
        PMColor color = PMColorSwapRB(base_lut[i]);
        if (alpha != 255) {
          color = PMColorMul(color, opacity);
        }
        filtered_lut_[i] = PMColorSwapRB(filter->FilterColor(color));
      }
      params_.lut = filtered_lut_.data();
      params_.global_alpha = 255;
    }
    return true;
  }

  // Splits a two-point conical gradient into the kernels' cases with the
  // scalar brush's float expression order (ConicalGradientColorBrush's
  // OnPreBrush), so both classify a gradient alike. Every parameter goes
  // through keep(), which flags a non-finite one. Returns false for the
  // gradients the scalar brush paints transparent: a negative radius, or
  // concentric circles of one radius.
  bool ClassifyConical(bool* finite) {
    auto keep = [finite](float v) { *finite = *finite && std::isfinite(v); };
    Point c0 = info_.point[0];
    Point c1 = info_.point[1];
    float r0 = info_.radius[0];
    float r1 = info_.radius[1];
    if (r0 < 0 || r1 < 0) {
      return false;
    }
    const float delta_center = (c1 - c0).Length();
    const float delta_radius = std::abs(r1 - r0);
    auto set_case_map = [&](const Point& a, const Point& b) {
      const Matrix case_m = PointsToUnit(a, b);
      params_.n00 = case_m.GetScaleX();
      params_.n01 = case_m.GetSkewX();
      params_.n02 = case_m.GetTranslateX();
      params_.n10 = case_m.GetSkewY();
      params_.n11 = case_m.GetScaleY();
      params_.n12 = case_m.GetTranslateY();
      keep(params_.n00);
      keep(params_.n01);
      keep(params_.n02);
      keep(params_.n10);
      keep(params_.n11);
      keep(params_.n12);
    };
    if (delta_center < kNearlyZero) {
      if (delta_radius < kNearlyZero) {
        return false;
      }
      params_.type = 4;
      params_.conical_scale = 1.0 / delta_radius;
      params_.conical_sign = r1 < r0 ? -1.f : 1.f;
      params_.conical_bias = r0 / delta_radius;
      params_.conical_c0x = c0.x;
      params_.conical_c0y = c0.y;
    } else if (delta_radius < kNearlyZero) {
      params_.type = 5;
      set_case_map(c0, c1);
      const float r = r0 / delta_center;
      params_.conical_r2 = r * r;
      keep(params_.conical_r2);
    } else {
      params_.type = 3;
      const bool swap01 = r1 < kNearlyZero;
      if (swap01) {
        std::swap(c0, c1);
        std::swap(r0, r1);
      }
      const float f = r0 / (r0 - r1);
      const Point cf = c0 * (1.f - f) + c1 * f;
      const float r1n = r1 / (c1 - cf).Length();
      params_.conical_f = f;
      params_.conical_r1sq = r1n * r1n;
      params_.conical_r1_kind =
          std::abs(r1n - 1.f) < kNearlyZero ? 0 : (r1n > 1.f ? 1 : 2);
      params_.conical_swap01 = swap01 ? 1 : 0;
      set_case_map(cf, c1);
    }
    keep(params_.conical_scale);
    keep(params_.conical_sign);
    keep(params_.conical_bias);
    keep(params_.conical_c0x);
    keep(params_.conical_c0y);
    keep(params_.conical_f);
    keep(params_.conical_r1sq);
    return true;
  }

  Matrix device_to_local_ = {};
  float global_alpha = 1.f;
  // Matching real legacy brush; renders whenever the kernels do not.
  std::unique_ptr<GradientColorBrush> fallback_;
  sw_accel::GradientParams params_ = {};
  std::vector<float> seg_start_;
  std::vector<float> seg_end_;
  // The cached table's colors with the paint alpha and the color filter
  // applied; used as params_.lut only when the draw has a filter.
  std::array<uint32_t, 512> filtered_lut_{};
  bool params_built_ = false;
  bool use_accel_ = false;
};
#endif

std::unique_ptr<GradientColorBrush> GradientColorBrush::MakeGradientColorBrush(
    const GradientBrushArgs& args) {
#ifdef SKITY_SW_ACCEL
  if (args.draw.accel_enabled &&
      sw_accel::SupportsGradientMode(args.draw.blend) &&
      (args.type == Shader::GradientType::kLinear ||
       args.type == Shader::GradientType::kRadial ||
       args.type == Shader::GradientType::kSweep ||
       args.type == Shader::GradientType::kConical) &&
      args.info.colors.size() >= 2 &&
      args.draw.bitmap->GetAlphaType() == AlphaType::kPremul_AlphaType &&
      args.draw.bitmap->GetColorType() == ColorType::kRGBA) {
    return std::make_unique<AcceleratedGradientColorBrush>(args);
  }
#endif
  switch (args.type) {
    case Shader::GradientType::kLinear:
      return std::make_unique<LinearGradientColorBrush>(args);
    case Shader::GradientType::kRadial:
      return std::make_unique<RadialGradientColorBrush>(args);
    case Shader::GradientType::kConical:
      return std::make_unique<ConicalGradientColorBrush>(args);
    case Shader::GradientType::kSweep:
      return std::make_unique<SweepGradientColorBrush>(args);
    default:
      return std::make_unique<GradientColorBrush>(args);
  }
}

#ifdef SKITY_SW_ACCEL
namespace {

// The brush's color filter over one materialized image row, in place over
// its memory words, one stage at a time: a blend stage rides the solid
// kernels, a matrix or gamma stage its row kernel, a composition walks its
// stages innermost first, and anything the accelerator cannot run goes
// through FilterColor, the brush's own call. Every stage hands the next
// one the bytes the scalar chain would.
void ApplyColorFilterStages(uint32_t* row, size_t count,
                            const ColorFilter* filter) {
  const ColorFilterBase* base = As_CFB(filter);
  switch (base->GetType()) {
    case ColorFilterType::kBlend: {
      auto* blend = static_cast<const BlendColorFilter*>(base);
      if (sw_accel::BlendColorFilterRow(row, count, blend->GetPMColor(),
                                        blend->GetBlendMode())) {
        return;
      }
      break;
    }
    case ColorFilterType::kMatrix:
      if (sw_accel::ApplyMatrixColorFilterRow(
              row, count,
              static_cast<const MatrixColorFilter*>(base)->GetMatrixI16())) {
        return;
      }
      break;
    case ColorFilterType::kLinearToSRGBGamma:
    case ColorFilterType::kSRGBToLinearGamma:
      if (sw_accel::ApplyGammaColorFilterRow(
              row, count,
              static_cast<const SRGBGammaColorFilter*>(base)->GetTable())) {
        return;
      }
      break;
    case ColorFilterType::kCompose:
      for (const ColorFilter* stage :
           static_cast<const ComposeColorFilter*>(base)->GetFilters()) {
        ApplyColorFilterStages(row, count, stage);
      }
      return;
    default:
      break;
  }
  for (size_t i = 0; i < count; i++) {
    row[i] = PMColorSwapRB(filter->FilterColor(PMColorSwapRB(row[i])));
  }
}

// The callback contract works on destination-order memory words; the
// stage walk takes the filter as its context.
void ApplyImageRowFilter(uint32_t* row, size_t count, const void* ctx) {
  ApplyColorFilterStages(row, count, static_cast<const ColorFilter*>(ctx));
}

}  // namespace
#endif

PixmapBrush::PixmapBrush(PixmapBrushArgs args)
    : SWSpanBrush(args.draw),
      texture_(new Bitmap(std::move(args.pixmap))),
      points_to_unit_(args.points_to_unit),
#if !defined(SKITY_SW_ACCEL) && \
    (defined(SKITY_ARM_NEON) || defined(SKITY_X86_SSE2))
      use_fast_nearest_(
          !args.sampling.UseCubic() &&
          args.sampling.filter == FilterMode::kNearest &&
          !args.draw.color_filter && texture_->GetPixelAddr() &&
          texture_->Width() && texture_->Height() &&
          // Each integer index must be exactly representable as a float.
          std::max(texture_->Width(), texture_->Height()) <= (1u << 24) &&
          (texture_->GetColorType() == ColorType::kRGBA ||
           texture_->GetColorType() == ColorType::kBGRA) &&
          ColorSpaceEquals(texture_->GetPixmap()->GetColorSpace(),
                           args.target_space)),
#endif
      x_tile_mode_(args.x_tile_mode),
      y_tile_mode_(args.y_tile_mode),
      bitmap_sampler_(*texture_.get(), args.sampling, args.x_tile_mode,
                      args.y_tile_mode, args.target_space) {
#ifdef SKITY_SW_ACCEL
  // Accelerated configurations: kRGBA textures without a color transform,
  // nearest/linear filtering, any blend mode and color filter, a finite
  // transform and a texture whose byte offsets fit the kernel's u32 math.
  // Cubic sampling, exotic texture formats and degenerate textures keep the
  // scalar sampler path.
  const bool offsets_fit =
      texture_->RowBytes() >= static_cast<size_t>(texture_->Width()) * 4 &&
      texture_->RowBytes() * texture_->Height() <= 0xffffffffull;
  const float matrix[6] = {
      args.points_to_unit.GetScaleX(),     args.points_to_unit.GetSkewX(),
      args.points_to_unit.GetTranslateX(), args.points_to_unit.GetSkewY(),
      args.points_to_unit.GetScaleY(),     args.points_to_unit.GetTranslateY()};
  bool finite = true;
  for (float entry : matrix) {
    finite = finite && std::isfinite(entry);
  }
  accel_ok_ = args.draw.accel_enabled &&
              sw_accel::SupportsImageMode(args.draw.blend) &&
              texture_->Width() >= 1 && texture_->Height() >= 1 &&
              offsets_fit && finite && !args.sampling.UseCubic() &&
              texture_->GetColorType() == ColorType::kRGBA &&
              bitmap_sampler_.ColorTransformIsNoop();
  if (accel_ok_) {
    accel_params_.texels = texture_->GetPixelAddr();
    accel_params_.tex_row_bytes = texture_->RowBytes();
    accel_params_.tex_width = static_cast<int32_t>(texture_->Width());
    accel_params_.tex_height = static_cast<int32_t>(texture_->Height());
    accel_params_.m00 = matrix[0];
    accel_params_.m01 = matrix[1];
    accel_params_.m02 = matrix[2];
    accel_params_.m10 = matrix[3];
    accel_params_.m11 = matrix[4];
    accel_params_.m12 = matrix[5];
    accel_params_.x_tile_mode = static_cast<int32_t>(args.x_tile_mode);
    accel_params_.y_tile_mode = static_cast<int32_t>(args.y_tile_mode);
    accel_params_.bilinear = args.sampling.filter == FilterMode::kLinear;
    accel_params_.src_premul =
        texture_->GetAlphaType() == AlphaType::kPremul_AlphaType;
    accel_params_.global_alpha =
        static_cast<uint8_t>(255 * args.draw.global_alpha);
    // The brush filters every sampled color (BrushH); the kernels filter
    // the materialized row instead. A blend filter is a constant color
    // composited over the row, which the kernels do themselves; any other
    // filter runs through the stage walk above, a row kernel per matrix
    // and gamma stage.
    if (args.draw.color_filter != nullptr) {
      auto* base = As_CFB(args.draw.color_filter);
      if (base->GetType() == ColorFilterType::kBlend) {
        auto* blend = static_cast<BlendColorFilter*>(base);
        accel_params_.color_filter.kind = sw_accel::ColorFilterKind::kBlend;
        accel_params_.color_filter.blend_color_pm = blend->GetPMColor();
        accel_params_.color_filter.blend_mode = blend->GetBlendMode();
      } else {
        accel_params_.color_filter.kind = sw_accel::ColorFilterKind::kCallback;
        accel_params_.color_filter.callback = &ApplyImageRowFilter;
        accel_params_.color_filter.callback_ctx = args.draw.color_filter;
      }
    }
  }
#endif
}

Color PixmapBrush::CalculateColor(int32_t x, int32_t y) {
  SKITY_TRACE_EVENT(PixmapBrush_CalculateColor);

  auto uv = MapPoint(Vec2{x + 0.5f, y + 0.5f}, points_to_unit_);
  Color color = bitmap_sampler_.GetColor(uv);
  if (texture_->GetAlphaType() == kUnpremul_AlphaType) {
    color = ColorToPMColor(color);
  }

  return color;
}

#if !defined(SKITY_SW_ACCEL) && \
    (defined(SKITY_ARM_NEON) || defined(SKITY_X86_SSE2))
namespace {

#ifdef SKITY_ARM_NEON
constexpr int kNearestBatch = 8;

float32x4_t Floor4(float32x4_t value) {
#if defined(__aarch64__)
  return vrndmq_f32(value);
#else
  const auto truncated = vcvtq_f32_s32(vcvtq_s32_f32(value));
  const auto below = vcltq_f32(value, truncated);
  const auto floor = vsubq_f32(
      truncated, vreinterpretq_f32_u32(vandq_u32(
                     below, vreinterpretq_u32_f32(vdupq_n_f32(1.f)))));
  // Floats of magnitude 2^23 or greater are already integers.
  return vbslq_f32(vcltq_f32(vabsq_f32(value), vdupq_n_f32(0x1p23f)), floor,
                   value);
#endif
}

void NearestIndices(int x, float y, float scale, float skew, float translate,
                    TileMode tile, uint32_t size, uint32_t indices[4]) {
  const int32x4_t lanes = {0, 1, 2, 3};
  const auto px = vaddq_f32(vcvtq_f32_s32(vaddq_s32(vdupq_n_s32(x), lanes)),
                            vdupq_n_f32(0.5f));
  auto t = vaddq_f32(vmulq_n_f32(px, scale), vdupq_n_f32(y * skew));
  t = vaddq_f32(t, vdupq_n_f32(translate));
  if (tile == TileMode::kRepeat) {
    t = vsubq_f32(t, Floor4(t));
  } else if (tile == TileMode::kMirror) {
    // Mirror is symmetric. A positive offset avoids rounding at negative folds.
    const auto offset = vabsq_f32(vsubq_f32(t, vdupq_n_f32(1.f)));
    const auto period = Floor4(vmulq_n_f32(offset, 0.5f));
    t = vabsq_f32(vsubq_f32(vsubq_f32(offset, vmulq_n_f32(period, 2.f)),
                            vdupq_n_f32(1.f)));
  }
  const auto scaled = vmaxq_f32(vmulq_n_f32(t, size), vdupq_n_f32(0.f));
  auto index = vcvtq_u32_f32(vminq_f32(scaled, vdupq_n_f32(size - 1)));
  if (tile == TileMode::kDecal) {
    index = vorrq_u32(index, vorrq_u32(vcltq_f32(t, vdupq_n_f32(0.f)),
                                       vcgeq_f32(t, vdupq_n_f32(1.f))));
  }
  vst1q_u32(indices, index);
}

void PrepareNearestColors(PMColor* colors, const Bitmap& texture,
                          uint8_t alpha) {
  auto* bytes = reinterpret_cast<uint8_t*>(colors);
  auto src = vld4_u8(bytes);
  if (texture.GetAlphaType() == kUnpremul_AlphaType) {
    for (int c = 0; c < 3; ++c) {
      src.val[c] = MulDiv255RoundNeon(src.val[c], src.val[3]);
    }
  }
  if (alpha != 255) {
    for (int c = 0; c < 4; ++c) {
      src.val[c] = MulDiv255RoundNeon(src.val[c], vdup_n_u8(alpha));
    }
  }
  if (texture.GetColorType() == ColorType::kRGBA) {
    std::swap(src.val[0], src.val[2]);
  }
  vst4_u8(bytes, src);
}
#else
constexpr int kNearestBatch = 4;

__m128 Floor4(__m128 value) {
  const auto truncated = _mm_cvtepi32_ps(_mm_cvttps_epi32(value));
  const auto below = _mm_cmplt_ps(value, truncated);
  const auto floor = _mm_sub_ps(truncated, _mm_and_ps(below, _mm_set1_ps(1.f)));
  // Bypass integer conversion for large floats, which have no fractional bits.
  const auto small = _mm_cmplt_ps(_mm_andnot_ps(_mm_set1_ps(-0.f), value),
                                  _mm_set1_ps(0x1p23f));
  return _mm_or_ps(_mm_and_ps(small, floor), _mm_andnot_ps(small, value));
}

void NearestIndices(int x, float y, float scale, float skew, float translate,
                    TileMode tile, uint32_t size, uint32_t indices[4]) {
  const auto positions =
      _mm_add_epi32(_mm_set1_epi32(x), _mm_setr_epi32(0, 1, 2, 3));
  const auto px = _mm_add_ps(_mm_cvtepi32_ps(positions), _mm_set1_ps(0.5f));
  auto t =
      _mm_add_ps(_mm_mul_ps(px, _mm_set1_ps(scale)), _mm_set1_ps(y * skew));
  t = _mm_add_ps(t, _mm_set1_ps(translate));
  if (tile == TileMode::kRepeat) {
    t = _mm_sub_ps(t, Floor4(t));
  } else if (tile == TileMode::kMirror) {
    const auto offset =
        _mm_andnot_ps(_mm_set1_ps(-0.f), _mm_sub_ps(t, _mm_set1_ps(1.f)));
    const auto period = Floor4(_mm_mul_ps(offset, _mm_set1_ps(0.5f)));
    t = _mm_sub_ps(_mm_sub_ps(offset, _mm_mul_ps(period, _mm_set1_ps(2.f))),
                   _mm_set1_ps(1.f));
    t = _mm_andnot_ps(_mm_set1_ps(-0.f), t);
  }
  const auto scaled =
      _mm_max_ps(_mm_mul_ps(t, _mm_set1_ps(size)), _mm_setzero_ps());
  auto index = _mm_cvttps_epi32(_mm_min_ps(scaled, _mm_set1_ps(size - 1)));
  if (tile == TileMode::kDecal) {
    const auto outside = _mm_or_ps(_mm_cmplt_ps(t, _mm_setzero_ps()),
                                   _mm_cmpge_ps(t, _mm_set1_ps(1.f)));
    index = _mm_or_si128(index, _mm_castps_si128(outside));
  }
  _mm_storeu_si128(reinterpret_cast<__m128i*>(indices), index);
}

void PrepareNearestColors(PMColor* colors, const Bitmap& texture,
                          uint8_t alpha) {
  auto* pixels = reinterpret_cast<__m128i*>(colors);
  auto src = _mm_loadu_si128(pixels);
  if (texture.GetAlphaType() == kUnpremul_AlphaType) {
    // Multiply RGB by the pixel alpha and leave alpha itself intact.
    const auto weights =
        _mm_or_si128(sse2::Alpha(src), _mm_set1_epi32(0xff000000));
    src = sse2::MulDiv255Round(src, weights);
  }
  if (alpha != 255) {
    src = sse2::MulDiv255Round(src, _mm_set1_epi8(alpha));
  }
  if (texture.GetColorType() == ColorType::kRGBA) {
    src = sse2::SwapRB(src);
  }
  _mm_storeu_si128(pixels, src);
}
#endif

void SampleNearestFour(int x, int y, const Bitmap& texture, const Matrix& m,
                       TileMode tx, TileMode ty, PMColor* colors) {
  uint32_t xs[4], ys[4];
  NearestIndices(x, y + 0.5f, m.GetScaleX(), m.GetSkewX(), m.GetTranslateX(),
                 tx, texture.Width(), xs);
  NearestIndices(x, y + 0.5f, m.GetSkewY(), m.GetScaleY(), m.GetTranslateY(),
                 ty, texture.Height(), ys);
  const size_t stride = texture.GetPixmap()->RowBytes();
  const auto* pixels = texture.GetPixelAddr();
  for (int i = 0; i < 4; ++i) {
    if (xs[i] == UINT32_MAX || ys[i] == UINT32_MAX) {
      colors[i] = Color_TRANSPARENT;
    } else {
      // A caller-supplied row can start at an unaligned address.
      std::memcpy(colors + i, pixels + ys[i] * stride + xs[i] * sizeof(PMColor),
                  sizeof(PMColor));
    }
  }
}
}  // namespace
#endif

void PixmapBrush::BrushH(int32_t x, int32_t y, int32_t length,
                         uint8_t coverage) {
  SKITY_TRACE_EVENT(PixmapBrush_BrushH);

#if !defined(SKITY_SW_ACCEL) && \
    (defined(SKITY_ARM_NEON) || defined(SKITY_X86_SSE2))
  if (use_fast_nearest_) {
    PMColor colors[kNearestBatch];
    while (length >= kNearestBatch) {
      for (int i = 0; i < kNearestBatch; i += 4) {
        SampleNearestFour(x + i, y, *texture_, points_to_unit_, x_tile_mode_,
                          y_tile_mode_, colors + i);
      }
      PrepareNearestColors(colors, *texture_, GetGlobalAlpha());
      GetRenderTarget().BlendPixelH(x, y, colors, kNearestBatch, GetBlendMode(),
                                    coverage);
      x += kNearestBatch;
      length -= kNearestBatch;
    }
  }
#endif
  if (length > 0) {
    SWSpanBrush::BrushH(x, y, length, coverage);
  }
}

void PixmapBrush::Brush() {
#ifdef SKITY_SW_ACCEL
  // The whole span list goes through the SIMD fetch + blend kernels in one
  // pass when the draw matches the accelerated configurations built by the
  // constructor; the kernel reproduces the scalar chain bit-exactly. The
  // scalar fallback (including the accelerator-less builds' NEON/SSE2
  // nearest fast lane in BrushH) keeps the draw when the canvas has the
  // accelerator off or the kernel rejects the configuration at draw time.
  if (accel_ok_ && sw_accel::Available()) {
    Bitmap* bitmap = CurrentBitmap();
    // The kernels write premul RGBA memory directly; other target formats
    // go through BlendPixelH's format-aware scalar path.
    if (bitmap->GetColorType() == ColorType::kRGBA &&
        bitmap->GetAlphaType() == AlphaType::kPremul_AlphaType &&
        sw_accel::FillImageSpans(accel_params_, GetBlendMode(),
                                 bitmap->GetPixelAddr(), bitmap->RowBytes(),
                                 static_cast<int32_t>(bitmap->Width()),
                                 static_cast<int32_t>(bitmap->Height()),
                                 GetSpans(), GetSpanSize())) {
      return;
    }
    // Disabled or unavailable at draw time; nothing has been written yet.
  }
#endif
  SWSpanBrush::Brush();
}

}  // namespace skity
