// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_SW_SW_SPAN_BRUSH_HPP
#define SRC_RENDER_SW_SW_SPAN_BRUSH_HPP

#include <algorithm>
#include <array>
#include <skity/effect/shader.hpp>
#include <skity/geometry/matrix.hpp>
#include <skity/graphic/blend_mode.hpp>
#include <skity/graphic/color.hpp>
#include <skity/graphic/color_space.hpp>
#include <skity/graphic/sampling_options.hpp>
#include <skity/graphic/tile_mode.hpp>
#include <vector>

#ifdef SKITY_SW_ACCEL
#include "src/render/sw/accel/sw_accel.hpp"
#endif

#include "src/graphic/bitmap_sampler.hpp"
#include "src/render/sw/sw_render_target.hpp"
#include "src/render/sw/sw_subpixel.hpp"

namespace skity {

class Bitmap;
class ColorFilter;
enum class BlendMode;

// What a draw hands to the brush that paints it. The spans and the filter
// are not owned: both outlive the brush, which is used synchronously.
struct SWBrushArgs {
  // The spans to fill; null means none.
  const std::vector<Span>* spans = nullptr;
  // The target, premultiplied.
  Bitmap* bitmap = nullptr;
  // The color filter resolved into the target's color space, if any.
  ColorFilter* color_filter = nullptr;
  BlendMode blend = BlendMode::kDefault;
  // The paint alpha (Paint::GetAlphaF()); the gradient and image brushes
  // fold it into every color.
  float global_alpha = 1.f;
  // Whether the canvas has the SIMD accelerator enabled. Off keeps the draw
  // on the scalar paths.
  bool accel_enabled = true;
};

class SWSpanBrush {
 public:
  explicit SWSpanBrush(const SWBrushArgs& args)
      : p_spans_(args.spans != nullptr ? args.spans->data() : nullptr),
        spans_size_(args.spans != nullptr ? args.spans->size() : 0),
        bitmap_(args.bitmap),
        color_filter_(args.color_filter),
        blend_(args.blend),
        global_alpha_(static_cast<uint8_t>(255 * args.global_alpha)),
        render_target_(args.bitmap) {}

  virtual ~SWSpanBrush() = default;

  // Virtual so accelerated brushes can take the whole span list in one pass
  // (the per-span BrushH extension point alone is too fine-grained for them).
  virtual void Brush();

 protected:
  // premultiplied color
  virtual Color CalculateColor(int32_t x, int32_t y) = 0;

  virtual bool PureColor() const { return false; }

  const Span* GetSpans() const { return p_spans_; }

  size_t GetSpanSize() const { return spans_size_; }

  Bitmap* CurrentBitmap() const { return bitmap_; }

  uint8_t GetGlobalAlpha() const { return global_alpha_; }

  BlendMode GetBlendMode() const { return blend_; }

  // The paint's color filter, resolved into the target's color space.
  ColorFilter* GetColorFilter() const { return color_filter_; }

  SWRenderTarget& GetRenderTarget() { return render_target_; }

  virtual void BrushH(int32_t x, int32_t y, int32_t length, uint8_t coverage);

  virtual void OnPreBrush() {}
  virtual void OnPostBrush() {}

 private:
  const Span* p_spans_;
  size_t spans_size_;
  Bitmap* bitmap_;
  ColorFilter* color_filter_;
  BlendMode blend_;
  uint8_t global_alpha_;
  SWRenderTarget render_target_;
  // Dense color row shared by every span of one draw: produced per span and
  // handed to the target in a single blend call, so the scalar path never
  // materializes a heap buffer per span.
  std::vector<PMColor> row_colors_;
};

class SolidColorBrush : public SWSpanBrush {
 public:
  SolidColorBrush(const SWBrushArgs& args, Color4f color);

  ~SolidColorBrush() override = default;

 protected:
  Color CalculateColor(int32_t x, int32_t y) override;

  bool PureColor() const override { return true; }

 private:
  Color color_;
};

// A gradient draw: the stops and geometry as the shader describes them, and
// the matrix from device space into the gradient's parameter space.
struct GradientBrushArgs {
  SWBrushArgs draw;
  Shader::GradientInfo info;
  Shader::GradientType type = Shader::GradientType::kLinear;
  Matrix device_to_local;
};

class GradientColorBrush : public SWSpanBrush {
 public:
  // Picks the brush for args.type; the accelerated one only when the draw
  // allows the accelerator and the configuration is supported (linear and
  // radial gradients without a color filter).
  static std::unique_ptr<GradientColorBrush> MakeGradientColorBrush(
      const GradientBrushArgs& args);

  explicit GradientColorBrush(const GradientBrushArgs& args);

  ~GradientColorBrush() override = default;

 protected:
  Color CalculateColor(int32_t x, int32_t y) override;

  Color4f LerpColor(float current);

  // Quantizes the interpolated stop color. A non-zero interpolation flag
  // means GenerateBrush already premultiplied the stop table, so the
  // interpolated value is premultiplied already: clamp RGB into [0, A]
  // (the shader's output clamp, which also folds out-of-gamut resolved
  // stops back into the canonical premul range) and quantize. The default
  // domain quantizes first and runs the trailing rounding premul.
  Color FinalizeColor4f(const Color4f& color) const {
    if (info_.gradientFlags == 0) {
      return ColorToPMColor(Color4fToColor(color));
    }
    Color4f c = color;
    c.a = std::clamp(c.a, 0.f, 1.f);
    c.r = std::clamp(c.r, 0.f, c.a);
    c.g = std::clamp(c.g, 0.f, c.a);
    c.b = std::clamp(c.b, 0.f, c.a);
    return Color4fToColor(c);
  }

  Shader::GradientInfo info_ = {};
  Shader::GradientType type_ = {};
};

// An image draw: the texture, how device pixels map into it, and how it is
// sampled.
struct PixmapBrushArgs {
  SWBrushArgs draw;
  std::shared_ptr<Pixmap> pixmap;
  Matrix points_to_unit;
  SamplingOptions sampling;
  TileMode x_tile_mode = TileMode::kClamp;
  TileMode y_tile_mode = TileMode::kClamp;
  // The target color space; the texture is converted into it when it
  // differs from the texture's own.
  std::shared_ptr<const ColorSpace> target_space;
};

class PixmapBrush : public SWSpanBrush {
 public:
  // Takes the texture out of args.pixmap.
  explicit PixmapBrush(PixmapBrushArgs args);

  ~PixmapBrush() override = default;

 protected:
  // Hands the whole span list to the SIMD accelerator when the draw is one
  // of the supported configurations; falls back to the per-span legacy path
  // otherwise.
  void Brush() override;

  Color CalculateColor(int32_t x, int32_t y) override;

  void BrushH(int32_t x, int32_t y, int32_t length, uint8_t coverage) override;

 private:
  std::unique_ptr<Bitmap> texture_;
  Matrix points_to_unit_ = {};
  [[maybe_unused]] bool use_fast_nearest_ = false;
  TileMode x_tile_mode_ = TileMode::kClamp;
  TileMode y_tile_mode_ = TileMode::kClamp;
  BitmapSampler bitmap_sampler_;
#ifdef SKITY_SW_ACCEL
  // Precomputed accelerator params, filled by the constructor when the draw
  // matches the accelerated configurations (see sw_accel.hpp).
  sw_accel::ImageParams accel_params_ = {};
  bool accel_ok_ = false;
#endif
};

}  // namespace skity

#endif  // SRC_RENDER_SW_SW_SPAN_BRUSH_HPP
