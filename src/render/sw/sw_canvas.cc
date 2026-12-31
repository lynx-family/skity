// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/sw/sw_canvas.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <skity/effect/mask_filter.hpp>
#include <skity/effect/path_effect.hpp>
#include <skity/geometry/stroke.hpp>
#include <skity/graphic/bitmap.hpp>
#include <skity/text/font.hpp>
#include <skity/text/text_blob.hpp>
#include <skity/text/text_run.hpp>
#include <thread>

#ifdef SKITY_SW_ACCEL
#include "src/render/sw/accel/sw_accel.hpp"
#endif
#include "src/base/fixed_types.hpp"
#include "src/effect/color_filter_base.hpp"
#include "src/effect/gradient_fallback.hpp"
#include "src/effect/image_filter_base.hpp"
#include "src/effect/mask_filter_priv.hpp"
#include "src/effect/pixmap_shader.hpp"
#include "src/graphic/color_priv.hpp"
#include "src/graphic/color_transform.hpp"
#include "src/render/paint_order.hpp"
#include "src/render/sw/sw_glyph_atlas.hpp"
#include "src/render/sw/sw_raster.hpp"
#include "src/render/sw/sw_span_brush.hpp"
#include "src/render/sw/sw_stack_blur.hpp"
#include "src/render/text/glyph_position.hpp"
#include "src/text/scaler_context_cache.hpp"
#include "src/tracing.hpp"

namespace skity {
namespace {

// The thread count of a canvas created with thread_count 0: the hardware
// concurrency, or a single thread when it is unknown.
uint32_t AutoThreadCount() {
  uint32_t count = std::thread::hardware_concurrency();
  return count == 0 ? 1 : count;
}

constexpr ColorType ToColorType(BitmapFormat bitmap_format) {
  switch (bitmap_format) {
    case BitmapFormat::kBGRA8:
      return ColorType::kBGRA;
    case BitmapFormat::kRGBA8:
      return ColorType::kRGBA;
    case BitmapFormat::kGray8:
      return ColorType::kA8;
    case BitmapFormat::kUnknown:
      return ColorType::kUnknown;
  }
}

// A blend filter color recorded in a declared space resolves into the
// target (bitmap) space at draw time, mirroring the GPU uniform
// resolution; the CPU filter otherwise quantizes the declared bytes as
// sRGB (it has no target context at construction time). Composed filters
// are resolved entry by entry, like the GPU does.
std::shared_ptr<ColorFilter> ResolveColorFilterForTarget(
    const std::shared_ptr<ColorFilter>& filter,
    const std::shared_ptr<const ColorSpace>& target_space) {
  if (!filter) {
    return {};
  }
  auto* base = As_CFB(filter.get());
  if (base->GetType() == ColorFilterType::kBlend) {
    auto* blend = static_cast<BlendColorFilter*>(base);
    const auto& declared = blend->GetColorSpace();
    if (ColorSpaceEquals(declared, target_space)) {
      return filter;
    }
    Color4f resolved = blend->GetColor4f();
    auto steps = ColorTransformSteps::Resolve(declared, target_space);
    if (!steps.IsNoop()) {
      resolved = steps.Apply(resolved);
    }
    return ColorFilters::Blend(resolved, blend->GetBlendMode(), nullptr);
  }
  if (base->GetType() != ColorFilterType::kCompose) {
    return filter;
  }
  // The compose chain is a flat list applied innermost first. Rebuild it
  // from the outside in, replacing only the entries whose color moved;
  // unchanged entries alias the original chain, which keeps them alive.
  const auto& entries = static_cast<ComposeColorFilter*>(base)->GetFilters();
  if (entries.empty()) {
    return filter;
  }
  std::vector<std::shared_ptr<ColorFilter>> resolved;
  resolved.reserve(entries.size());
  bool changed = false;
  for (auto* entry : entries) {
    std::shared_ptr<ColorFilter> owner(filter, entry);
    auto replaced = ResolveColorFilterForTarget(owner, target_space);
    changed |= replaced != owner;
    resolved.push_back(std::move(replaced));
  }
  if (!changed) {
    return filter;
  }
  std::shared_ptr<ColorFilter> chain = resolved.back();
  for (size_t i = resolved.size() - 1; i-- > 0;) {
    chain = ColorFilters::Compose(chain, resolved[i]);
  }
  return chain;
}
}  // namespace

#ifdef SKITY_SW_ACCEL
// Fast path: constant-color fills (no shader) on premul RGBA8888 targets go
// straight to the SIMD kernels; falls back to the legacy brush when anything
// is unsupported. A color filter costs one call: it is folded into the
// source color.
static bool TryAccelerateSolidFill(std::vector<Span> const& spans,
                                   const Paint& paint, bool stroke,
                                   Bitmap* bitmap, bool accel_enabled) {
  if (!accel_enabled || spans.empty() || paint.GetShader() ||
      !sw_accel::SupportsSolidMode(paint.GetBlendMode()) ||
      bitmap->GetAlphaType() != AlphaType::kPremul_AlphaType ||
      bitmap->GetColorType() != ColorType::kRGBA) {
    return false;
  }
  // AA edge spans (partial coverage) are handled there too, with the brush's
  // write-side coverage, so antialiased fills take this path as well.
  // Resolve the fill/stroke color exactly like GenerateBrush's solid branch.
  const auto& bitmap_space = bitmap->GetPixmap()->GetColorSpace();
  Color4f color = stroke ? paint.GetStrokeColor(bitmap_space)
                         : paint.GetFillColor(bitmap_space);
  uint32_t src_pm = ColorToPMColor(Color4fToColor(color));
  // The solid brush filters that same color once (the color already carries
  // the paint alpha), so the kernels get the filtered color.
  if (auto filter =
          ResolveColorFilterForTarget(paint.GetColorFilter(), bitmap_space)) {
    src_pm = filter->FilterColor(src_pm);
  }
  return sw_accel::FillSolidSpans(
      paint.GetBlendMode(), src_pm, bitmap->GetPixelAddr(), bitmap->RowBytes(),
      static_cast<int32_t>(bitmap->Width()),
      static_cast<int32_t>(bitmap->Height()), spans.data(), spans.size());
}
#endif

#ifdef SKITY_SW_ACCEL
// Antialiasing changes nothing at whole pixels: the spans are the same with
// it on or off.
static bool AtWholePixels(const Rect& r) {
  return std::floor(r.Left()) == r.Left() && std::floor(r.Top()) == r.Top() &&
         std::floor(r.Right()) == r.Right() &&
         std::floor(r.Bottom()) == r.Bottom();
}

// The rectangle under the transform the path pipeline rasterizes with: the
// total matrix moved by the layer offset (its w row is the identity's, so
// CurrentTransform() folds nothing in), mapped as Matrix::MapRect maps a
// scale and translate, so the edges come out at the same values. False
// under any other transform.
static bool MapToScanRect(const Rect& rect, const Matrix& ctm,
                          const Vec2& global_offset, Rect* region) {
  if (!ctm.OnlyScaleAndTranslate()) {
    return false;
  }
  const Vec2 scale{ctm[0][0], ctm[1][1]};
  const Vec2 translate{ctm[3][0] - global_offset.x,
                       ctm[3][1] - global_offset.y};
  Vec2 p0 = scale * Vec2{rect.Left(), rect.Top()};
  Vec2 p1 = scale * Vec2{rect.Right(), rect.Bottom()};
  p0 += translate;
  p1 += translate;
  const Vec2 lo = Vec2::Min(p0, p1);
  const Vec2 hi = Vec2::Max(p0, p1);
  *region = Rect::MakeLTRB(lo.x, lo.y, hi.x, hi.y);
  return true;
}

// A rectangle already in device pixels, with whole-pixel edges, in a solid
// fill: its scan is one full-coverage span per row, which the solid kernels
// take as they are. A bounds clip narrows the rows; shaders, filters and
// clips with coverage leave the draw to the caller. True once the rectangle
// is drawn, and when the clip leaves nothing to draw.
bool SWCanvas::FillSolidDeviceRect(Rect region, const Paint& paint) {
  if (!AccelEnabled() || paint.GetShader() || paint.GetMaskFilter() ||
      paint.GetImageFilter() || paint.GetPathEffect() ||
      bitmap_->GetAlphaType() != AlphaType::kPremul_AlphaType ||
      bitmap_->GetColorType() != ColorType::kRGBA) {
    return false;
  }
  if (const auto& clip = state_stack_.back().clip; clip && !clip->opaque) {
    return false;
  }
  if (!region.Intersect(GetScanClipBounds())) {
    // Outside the clip: the path would draw nothing either.
    return true;
  }
  if (!AtWholePixels(region)) {
    return false;
  }
  if (!sw_accel::SupportsSolidMode(paint.GetBlendMode())) {
    return false;
  }
  const float left = region.Left();
  const float top = region.Top();
  const float right = region.Right();
  const float bottom = region.Bottom();
  // The color as the solid brush resolves it (the fill color with the
  // paint's alpha, through the color filter).
  const auto& bitmap_space = bitmap_->GetPixmap()->GetColorSpace();
  uint32_t src_pm =
      ColorToPMColor(Color4fToColor(paint.GetFillColor(bitmap_space)));
  if (auto filter =
          ResolveColorFilterForTarget(paint.GetColorFilter(), bitmap_space)) {
    src_pm = filter->FilterColor(src_pm);
  }
  // Rows go to the kernels in batches off the stack.
  constexpr int32_t kRows = 128;
  Span spans[kRows];
  const int32_t x = static_cast<int32_t>(left);
  const int32_t width = static_cast<int32_t>(right) - x;
  const int32_t y_bottom = static_cast<int32_t>(bottom);
  for (int32_t y = static_cast<int32_t>(top); y < y_bottom;) {
    int32_t count = 0;
    for (; y < y_bottom && count < kRows; y++, count++) {
      spans[count] = Span{x, y, width, 255};
    }
    if (!sw_accel::FillSolidSpans(paint.GetBlendMode(), src_pm,
                                  bitmap_->GetPixelAddr(), bitmap_->RowBytes(),
                                  static_cast<int32_t>(bitmap_->Width()),
                                  static_cast<int32_t>(bitmap_->Height()),
                                  spans, static_cast<size_t>(count))) {
      return false;
    }
  }
  return true;
}

// An integer-aligned rectangle in a solid fill needs no path: its scan is
// one full-coverage span per row, which the solid kernels take as they are.
// A bounds clip narrows the rows; everything else - strokes, shaders,
// filters, fractional or tilted edges, clips with coverage - takes the path.
bool SWCanvas::TryAccelerateSolidRect(const Rect& rect, const Paint& paint) {
  // The geometry first: it settles most draws either way.
  Rect region;
  // Antialiasing changes nothing at whole pixels. A stroke is not a fill of
  // the rectangle. Anything else takes the path before anything else is
  // looked at.
  if (!rect.IsFinite() ||
      !MapToScanRect(rect, GetTotalMatrix(), global_offset_, &region) ||
      !AtWholePixels(region) || paint.GetStyle() != Paint::kFill_Style) {
    return false;
  }
  return FillSolidDeviceRect(region, paint);
}

// A path that is nothing but a rectangle with whole-pixel edges under the
// transform fills one full-coverage span per row. The rows go into the
// raster as the walk of the rectangle would have given them, and the brush
// takes them from there: whatever the clip, the shader or the blend, the
// pixels are the walk's. Every other path, fractional or tilted edges and
// path effects take the walk.
bool SWCanvas::TryAccelerateRectPath(const Path& path, const Paint& paint) {
  // The type first: one look settles every other path. A path effect changes
  // the geometry before it is rasterized.
  if (path.GetIsAType() != Path::IsAType::kRect || !AccelEnabled() ||
      paint.GetPathEffect()) {
    return false;
  }
  // The geometry on the bounds: a rectangle path's bounds are the
  // rectangle. IsRect confirms it once the rows are worth writing.
  const Rect bounds = path.GetBounds();
  Rect region;
  if (!bounds.IsFinite() ||
      !MapToScanRect(bounds, GetTotalMatrix(), global_offset_, &region) ||
      !AtWholePixels(region)) {
    return false;
  }
  Rect rect;
  if (!path.IsRect(&rect) || rect.Left() != bounds.Left() ||
      rect.Top() != bounds.Top() || rect.Right() != bounds.Right() ||
      rect.Bottom() != bounds.Bottom()) {
    return false;
  }
  SWRaster raster;
  if (!raster.RasterIntRect(region, GetScanClipBounds())) {
    return false;
  }
  DoBrush(raster, paint, false);
  return true;
}
#endif

void SWCanvas::OnDrawRect(const Rect& rect, const Paint& paint) {
  SKITY_TRACE_EVENT(SWCanvas_OnDrawRect);

  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->DrawRect(rect, paint);
    return;
  }

#ifdef SKITY_SW_ACCEL
  if (TryAccelerateSolidRect(rect, paint)) {
    return;
  }
#endif
  Canvas::OnDrawRect(rect, paint);
}

static Rect ComputeBoundsIfStroke(Rect bounds, const Paint& paint) {
  if (paint.GetStyle() != Paint::kFill_Style) {
    float stroke_width = paint.GetStrokeWidth();
    bounds.SetLTRB(glm::floor(bounds.Left() - stroke_width),
                   glm::floor(bounds.Top() - stroke_width),
                   glm::floor(bounds.Right() + stroke_width),
                   glm::floor(bounds.Bottom() + stroke_width));
  }
  return bounds;
}

std::unique_ptr<Canvas> Canvas::MakeSoftwareCanvas(Bitmap* bitmap) {
  return MakeSoftwareCanvas(bitmap, SoftwareCanvasOptions{});
}

std::unique_ptr<Canvas> Canvas::MakeSoftwareCanvas(
    Bitmap* bitmap, const SoftwareCanvasOptions& options) {
  if (bitmap == nullptr) {
    return {};
  }

  if (bitmap->Width() == 0 || bitmap->Height() == 0) {
    return {};
  }

  return std::make_unique<SWCanvas>(bitmap, options);
}

void SWCanvas::LayerState::Init(SWCanvas* parent_canvas, Vec2 offset) {
  this->bitmap = std::make_unique<Bitmap>(
      static_cast<uint32_t>(std::ceil(rel_bounds.Width())),
      static_cast<uint32_t>(std::ceil(rel_bounds.Height())),
      AlphaType::kPremul_AlphaType);
  // Layers live in the target canvas' color space: content drawn into the
  // layer and the layer composited back must not gain conversions.
  this->bitmap->GetPixmap()->SetColorInfo(
      AlphaType::kPremul_AlphaType, ColorType::kRGBA,
      parent_canvas->bitmap_->GetPixmap()->GetColorSpace());

  this->canvas = parent_canvas->CreateSubCanvas(
      bitmap.get(), offset + Vec2{rel_bounds.Left(), rel_bounds.Top()});

  if (bitmap->GetPixelAddr() != nullptr) {
    std::memset(bitmap->GetPixelAddr(), 0,
                bitmap->RowBytes() * bitmap->Height());
  }
}

SWCanvas::SWCanvas(Bitmap* bitmap, const SoftwareCanvasOptions& options)
    : Canvas(),
      bitmap_(bitmap),
      accel_enabled_(options.enable_accelerator),
      thread_count_(options.thread_count != 0 ? options.thread_count
                                              : AutoThreadCount()) {
  state_stack_.emplace_back(State());
}

void SWCanvas::OnDrawLine(float x0, float y0, float x1, float y1,
                          Paint const& paint) {
  SKITY_TRACE_EVENT(SWCanvas_OnDrawLine);

  Path path;
  path.MoveTo(x0, y0);
  path.LineTo(x1, y1);

  this->OnDrawPath(path, paint);
}

void SWCanvas::PushClip(RasterClip clip, ClipOp op) {
  const auto& current = state_stack_.back().clip;
  if (!current) {
    // The first clip op of the state. A leading kDifference subtracts from
    // the whole surface (the implicit base of the clip stack).
    if (op == ClipOp::kDifference) {
      clip =
          DifferenceClip(MakeBoundsClip(Rect::MakeWH(Width(), Height())), clip);
    }
    state_stack_.back().clip =
        std::make_shared<const RasterClip>(std::move(clip));
    return;
  }
  RasterClip resolved = op == ClipOp::kIntersect
                            ? IntersectClip(*current, clip)
                            : DifferenceClip(*current, clip);
  state_stack_.back().clip =
      std::make_shared<const RasterClip>(std::move(resolved));
}

void SWCanvas::OnClipRect(const Rect& rect, ClipOp op) {
  SKITY_TRACE_EVENT(SWCanvas_OnClipRect);

  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->ClipRect(rect, op);
    return;
  }

  const Matrix ctm = CurrentTransform();
  Rect device_rect;
  ctm.MapRect(&device_rect, rect);

  if (op == ClipOp::kIntersect && ctm.OnlyScaleAndTranslate() &&
      device_rect.Left() == std::floor(device_rect.Left()) &&
      device_rect.Top() == std::floor(device_rect.Top()) &&
      device_rect.Right() == std::ceil(device_rect.Right()) &&
      device_rect.Bottom() == std::ceil(device_rect.Bottom())) {
    // Tier 0: an integer-aligned rect intersection is pure bounds; the
    // global clip bounds (updated by Canvas::ClipRect) already carry it.
    PushClip(MakeBoundsClip(device_rect), op);
    return;
  }

  // Tier 1: rasterize the mapped rect - antialiased edges for fractional
  // rects, exact subtractive coverage for kDifference, and correct coverage
  // under non-scale-and-translate transforms.
  Path path;
  path.AddRect(rect);
  ApplyClipPath(path, op);
}

void SWCanvas::ApplyClipPath(const Path& path, ClipOp op) {
  SWRaster raster;
  raster.RastePath(path, CurrentTransform(), GetScanClipBounds());

  PushClip(MakeRunsClip(raster.GetBounds(), raster.CurrentSpans()), op);
}

void SWCanvas::OnClipPath(const Path& path, ClipOp op) {
  SKITY_TRACE_EVENT(SWCanvas_OnClipPath);

  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->ClipPath(path, op);
    return;
  }

  ApplyClipPath(path, op);
}

void SWCanvas::DoBrush(const SWRaster& raster, const Paint& paint,
                       bool stroke) {
  SKITY_TRACE_EVENT(SWCanvas_DoBrush);

  std::vector<Span> clipped;
  std::vector<Span> const* spans = nullptr;
  if (const auto& clip = state_stack_.back().clip) {
    // The resolved clip composes its antialiased coverage into the fill
    // spans (multiplying at clip edges); the brush sees final coverages.
    clipped = ClipSpans(*clip, raster.CurrentSpans());
    if (clipped.empty()) {
      return;
    }
    spans = &clipped;
  } else {
    spans = &raster.CurrentSpans();
  }

#ifdef SKITY_SW_ACCEL
  if (TryAccelerateSolidFill(*spans, paint, stroke, bitmap_, AccelEnabled())) {
    return;
  }
#endif

  auto brush = GenerateBrush(*spans, paint, stroke, raster.GetBounds());
  brush->Brush();
}

void SWCanvas::OnDrawPath(const Path& path, const Paint& paint) {
  SKITY_TRACE_EVENT(SWCanvas_OnDrawPath);

  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->DrawPath(path, paint);
    return;
  }

  if (paint.GetMaskFilter() || paint.GetImageFilter()) {
    // post processing
    HandleFilter(path, paint);
    return;
  }

  bool need_fill = paint.GetStyle() != Paint::kStroke_Style;
  bool need_stroke = paint.GetStyle() != Paint::kFill_Style;

  auto draw_fill = [&]() {
#ifdef SKITY_SW_ACCEL
    if (TryAccelerateRectPath(path, paint)) {
      return;
    }
#endif

    SWRaster raster;

    Path temp;
    if (paint.GetPathEffect() &&
        paint.GetPathEffect()->FilterPath(&temp, path, false, paint)) {
      raster.RastePath(temp, CurrentTransform(), GetScanClipBounds());
    } else {
      raster.RastePath(path, CurrentTransform(), GetScanClipBounds());
    }

    DoBrush(raster, paint, false);
  };

  auto draw_stroke = [&]() {
    Stroke stroke(paint);

    Path temp;
    Path quad;
    Path outline;
    if (paint.GetPathEffect() &&
        paint.GetPathEffect()->FilterPath(&temp, path, true, paint)) {
      stroke.QuadPath(temp, &quad);
      stroke.StrokePath(quad, &outline);
    } else {
      stroke.QuadPath(path, &quad);
      stroke.StrokePath(quad, &outline);
    }

    SWRaster raster;
    raster.RastePath(outline, CurrentTransform(), GetScanClipBounds());

    DoBrush(raster, paint, true);
  };

  DrawFillStrokeInPaintOrder(paint.GetStyle(), need_fill, need_stroke,
                             draw_fill, draw_stroke);
}

void SWCanvas::OnDrawPaint(const Paint& paint) {
  SKITY_TRACE_EVENT(SWCanvas_OnDrawPaint);

  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->DrawPaint(paint);
    return;
  }

#ifdef SKITY_SW_ACCEL
  // The surface itself is an integer rectangle: a solid fill of it needs no
  // path, whatever the transform.
  if (FillSolidDeviceRect(Rect::MakeWH(Width(), Height()), paint)) {
    return;
  }
#endif

  skity::Rect bounds = skity::Rect::MakeWH(Width(), Height());

  Path path;
  path.AddRect(bounds);

  SWRaster raster;
  raster.RastePath(path, Matrix{}, GetScanClipBounds());

  std::vector<Span> clipped;
  std::vector<Span> const* spans = &raster.CurrentSpans();
  if (const auto& clip = state_stack_.back().clip) {
    clipped = ClipSpans(*clip, raster.CurrentSpans());
    if (clipped.empty()) {
      return;
    }
    spans = &clipped;
  }
#ifdef SKITY_SW_ACCEL
  if (TryAccelerateSolidFill(*spans, paint, false, bitmap_, AccelEnabled())) {
    return;
  }
#endif
  // The full-surface bounds keep the shader mapping of an unclipped
  // DrawPaint, exactly like GenerateBrush's layer branch expects.
  auto brush = GenerateBrush(*spans, paint, false, bounds);
  brush->Brush();
}

void SWCanvas::OnSaveLayer(const Rect& bounds, const Paint& paint) {
  SKITY_TRACE_EVENT(SWCanvas_OnSaveLayer);

  state_stack_.emplace_back(state_stack_.back());
  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->OnSave();
  }

  CurrentState()->has_layer = true;

  Paint work_paint{paint};
  work_paint.SetStyle(Paint::kFill_Style);
  auto layer_bounds = work_paint.ComputeFastBounds(bounds);

  SWCanvas* target_canvas = this;
  if (PeekLayerStack()) {
    target_canvas = static_cast<SWCanvas*>(PeekLayerStack()->canvas.get());
  }

  auto canvas_matrix = target_canvas->CurrentTransform();
  Rect device_bounds =
      Rect::MakeWH(target_canvas->Width(), target_canvas->Height());
  Rect scan_clip_bounds = target_canvas->GetScanClipBounds();
  if (!device_bounds.Intersect(scan_clip_bounds)) {
    device_bounds.SetEmpty();
  }

  Matrix device_to_local;
  if (canvas_matrix.Invert(&device_to_local)) {
    Rect local_clip_bounds;
    device_to_local.MapRect(&local_clip_bounds, device_bounds);
    if (!layer_bounds.Intersect(local_clip_bounds)) {
      layer_bounds.SetEmpty();
    }
  }

  Rect rel_bounds{};
  canvas_matrix.MapRect(&rel_bounds, layer_bounds);

  // No layer to restore. Outside a layer this state carries the decision
  // until the restore; inside one the enclosing layer's canvas owns the
  // matching save (see OnSave), so only that one is kept.
  auto abandon_layer = [this] {
    if (PeekLayerStack()) {
      state_stack_.pop_back();
    } else {
      CurrentState()->has_layer = false;
    }
  };

  if (layer_bounds.IsEmpty()) {
    // Nothing of the layer reaches the clip: drop its content until the
    // restore, the way a layer rejected by the base class does.
    abandon_layer();
    this->ClipRect(Rect::MakeEmpty());
    return;
  }

  // Layers are device-aligned. The layer bitmap starts on a whole device
  // pixel, so its content rasterizes on the same grid as a direct draw and
  // the composite is an exact 1:1 blit.
  rel_bounds = Rect::MakeLTRB(
      std::floor(rel_bounds.Left()), std::floor(rel_bounds.Top()),
      std::ceil(rel_bounds.Right()), std::ceil(rel_bounds.Bottom()));

  auto layer =
      GenerateLayer(rel_bounds, layer_bounds, target_canvas->global_offset_);
  if (layer == nullptr) {
    // The layer bitmap could not be allocated: keep drawing on the target.
    abandon_layer();
    return;
  }

  layer->paint = paint;
}

void SWCanvas::OnDrawBlob(const TextBlob* blob, float x, float y,
                          Paint const& paint) {
  SKITY_TRACE_EVENT(SWCanvas_OnDrawBlob);

  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->OnDrawBlob(blob, x, y, paint);
    return;
  }

  if (paint.GetImageFilter()) {
    auto bounds = blob->GetBoundsRect().MakeOffset(x, y);
    if (!bounds.IsEmpty()) {
      DrawFiltered(ComputeBoundsIfStroke(bounds.MakeOutset(1, 1), paint), paint,
                   [&](SWCanvas& canvas, const Paint& source) {
                     canvas.OnDrawBlob(blob, x, y, source);
                   });
    }
    return;
  }

  float advance_x = 0.f;
  for (const auto& run : blob->GetTextRun()) {
    const Font& font = run.GetFont();
    const auto& glyphs = run.GetGlyphInfo();
    if (!font.GetTypeface() || glyphs.empty()) {
      continue;
    }

    const auto& run_x = run.GetPosX();
    const size_t count =
        run_x.empty() ? glyphs.size() : std::min(glyphs.size(), run_x.size());
    std::vector<float> pos_x(count);
    std::vector<float> pos_y(count, y);
    if (run_x.empty()) {
      std::vector<const GlyphData*> metrics(count);
      font.LoadGlyphMetrics(glyphs.data(), count, metrics.data(), paint);
      for (size_t i = 0; i < count; ++i) {
        pos_x[i] = x + advance_x;
        advance_x += metrics[i]->AdvanceX();
      }
    } else {
      const auto& run_y = run.GetPosY();
      for (size_t i = 0; i < count; ++i) {
        pos_x[i] = x + run_x[i];
        if (i < run_y.size()) {
          pos_y[i] += run_y[i];
        }
      }
    }

    this->DrawGlyphsInternal(static_cast<uint32_t>(count), glyphs.data(),
                             pos_x.data(), pos_y.data(), font, paint);
  }
}

void SWCanvas::OnDrawGlyphs(uint32_t count, const GlyphID* glyphs,
                            const float* position_x, const float* position_y,
                            const Font& font, const Paint& paint) {
  if (count == 0) {
    return;
  }
  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->OnDrawGlyphs(count, glyphs, position_x,
                                           position_y, font, paint);
  } else {
    this->DrawGlyphsInternal(count, glyphs, position_x, position_y, font,
                             paint);
  }
}

void SWCanvas::DrawGlyphsInternal(uint32_t count, const GlyphID* glyphs,
                                  const float* position_x,
                                  const float* position_y, const Font& font,
                                  const Paint& paint) {
  SKITY_TRACE_EVENT(SWCanvas_DrawGlyphsInternal);

  bool need_fill = paint.GetStyle() != Paint::kStroke_Style;
  bool need_stroke = paint.GetStyle() != Paint::kFill_Style;

  if (paint.GetMaskFilter() || paint.GetImageFilter()) {
    HandleFilter(count, glyphs, position_x, position_y, font, paint);
    return;
  }

  bool draw_fill = need_fill || font.GetTypeface()->ContainsColorTable();
  auto fill_glyphs = [&]() {
    if (draw_fill) {
      FillGlyphs(count, glyphs, position_x, position_y, font, paint);
    }
  };
  auto stroke_glyphs = [&]() {
    if (need_stroke) {
      StrokeGlyphs(count, glyphs, position_x, position_y, font, paint);
    }
  };

  DrawFillStrokeInPaintOrder(paint.GetStyle(), draw_fill, need_stroke,
                             fill_glyphs, stroke_glyphs);
}

void SWCanvas::FillGlyphs(uint32_t count, const GlyphID* glyphs,
                          const float* position_x, const float* position_y,
                          const Font& font, const Paint& paint) {
  if (font.GetTypeface()->ContainsColorTable()) {
    // Color glyphs render from their own RGBA images.
    std::vector<const GlyphData*> glyphs_data(count);
    font.LoadGlyphPath(glyphs, count, glyphs_data.data());
    for (uint32_t k = 0; k < count; k++) {
      float x = position_x[k] + glyphs_data[k]->GetHoriBearingX();
      float y = position_y[k] - glyphs_data[k]->GetHoriBearingY();

      float h = glyphs_data[k]->GetHeight();
      float w = glyphs_data[k]->GetWidth();

      const GlyphID id = glyphs_data[k]->Id();
      const auto& transform = CurrentTransform();
      const Matrix22 transform22{transform.GetScaleX(), transform.GetSkewX(),
                                 transform.GetSkewY(), transform.GetScaleY()};
      const auto desc =
          ScalerContextDesc::MakeTransformed(font, Paint(), 1.f, transform22);
      auto context = ScalerContextCache::GlobalScalerContextCache()
                         ->FindOrCreateScalerContext(desc, font.GetTypeface());
      auto glyph_image = context->PrepareOwnedImage(PackedGlyphID(id), Paint());
      const auto& glyph_bitmap = glyph_image.Image();
      if (!glyph_bitmap.buffer) {
        continue;
      }

      const size_t row_bytes = glyph_bitmap.RowBytes();

      auto pixmap = std::make_shared<Pixmap>(
          skity::Data::MakeWithCopy(
              glyph_bitmap.buffer,
              row_bytes * static_cast<size_t>(glyph_bitmap.height)),
          row_bytes, glyph_bitmap.width, glyph_bitmap.height,
          AlphaType::kPremul_AlphaType, ToColorType(glyph_bitmap.format));

      // The glyph is its own source color, as on the GPU: only the paint
      // alpha, color filter and blend mode apply to it.
      Paint bitmap_paint;
      bitmap_paint.SetAlphaF(paint.GetAlphaF());
      bitmap_paint.SetColorFilter(paint.GetColorFilter());
      bitmap_paint.SetBlendMode(paint.GetBlendMode());
      this->DrawImage(Image::MakeImage(pixmap),
                      skity::Rect::MakeXYWH(x, y, w, h), &bitmap_paint);
    }
    return;
  }

  // Run-level eligibility for the A8 glyph mask path: solid-color fills of
  // outline fonts on premul RGBA targets. Shader, color filter and stroke
  // text keep the path pipeline. Clips of every tier are supported: bounds
  // through the blit window, run-encoded clips through per-row staging.
  const bool mask_eligible =
      paint.GetShader() == nullptr && paint.GetColorFilter() == nullptr &&
      bitmap_->GetAlphaType() == AlphaType::kPremul_AlphaType &&
      bitmap_->GetColorType() == ColorType::kRGBA;
  const auto& raster_clip = state_stack_.back().clip;
  // Reused across the glyph rows of one run (staged clip coverage).
  std::vector<uint8_t> combined;

  const Matrix ctm = CurrentTransform();
  const Matrix22 transform22{ctm.GetScaleX(), ctm.GetSkewX(), ctm.GetSkewY(),
                             ctm.GetScaleY()};
  GlyphPositionRoundingSpec rounding_spec;
  rounding_spec.is_subpixel = font.IsSubpixel();
  rounding_spec.axis_alignment =
      ComputeAxisAlignmentForHorizontalText(font.IsBaselineSnap(), ctm);
  const ScalerContextDesc desc =
      mask_eligible
          ? ScalerContextDesc::MakeTransformed(font, paint, 1.f, transform22)
          : ScalerContextDesc{};
  const auto& bitmap_space = bitmap_->GetPixmap()->GetColorSpace();
  // The fill color with the paint alpha folded in (premultiplied), exactly
  // what the path pipeline hands BlendPixel for a solid fill.
  const PMColor color_pm =
      ColorToPMColor(Color4fToColor(paint.GetFillColor(bitmap_space)));
  const Rect clip = GetScanClipBounds();
  // The rasterizer's clip window: floor on the left/top, ceil on the
  // right/bottom (SWRaster::RastePath floors and ceils the intersected
  // scan bounds the same way).
  const int32_t clip_left = static_cast<int32_t>(std::floor(clip.Left()));
  const int32_t clip_top = static_cast<int32_t>(std::floor(clip.Top()));
  const int32_t clip_right = static_cast<int32_t>(std::ceil(clip.Right()));
  const int32_t clip_bottom = static_cast<int32_t>(std::ceil(clip.Bottom()));
  const int32_t surface_w = static_cast<int32_t>(bitmap_->Width());
  const int32_t surface_h = static_cast<int32_t>(bitmap_->Height());

  std::vector<uint32_t> path_glyphs;
  for (uint32_t k = 0; k < count; k++) {
    if (mask_eligible) {
      const Vec2 pen{position_x[k] * ctm.GetScaleX() +
                         position_y[k] * ctm.GetSkewX() + ctm.GetTranslateX(),
                     position_x[k] * ctm.GetSkewY() +
                         position_y[k] * ctm.GetScaleY() + ctm.GetTranslateY()};
      const auto position = QuantizeGlyphPosition(pen, 1.f, rounding_spec);
      const SWGlyphMask mask = SWGlyphAtlas::GetInstance()->GetGlyphMask(
          font, paint, desc,
          PackedGlyphID(glyphs[k], position.x_phase, position.y_phase));
      if (mask.IsReady()) {
        // The mask origin has the packed phase canceled inside, so the blit
        // lands on the integer physical-pixel grid (position + origin is
        // exact in float).
        const int32_t glyph_left = static_cast<int32_t>(
            std::lround(position.position.x + mask.origin_x));
        const int32_t glyph_top = static_cast<int32_t>(
            std::lround(position.position.y - mask.origin_y));
        int32_t x0 = std::max(glyph_left, clip_left);
        int32_t y0 = std::max(glyph_top, clip_top);
        int32_t x1 =
            std::min(glyph_left + static_cast<int32_t>(mask.width), clip_right);
        int32_t y1 = std::min(glyph_top + static_cast<int32_t>(mask.height),
                              clip_bottom);
        x0 = std::max(x0, 0);
        y0 = std::max(y0, 0);
        x1 = std::min(x1, surface_w);
        y1 = std::min(y1, surface_h);
        if (x0 < x1 && y0 < y1) {
          const uint8_t* mask_ptr =
              mask.mask + static_cast<size_t>(y0 - glyph_top) * mask.stride +
              static_cast<size_t>(x0 - glyph_left);
          const auto blend_rows = [&](int32_t x, int32_t y, const uint8_t* rows,
                                      size_t stride, int32_t width,
                                      int32_t height) {
#ifdef SKITY_SW_ACCEL
            bool blended = false;
            if (AccelEnabled()) {
              blended = sw_accel::BlendMaskRect(
                  paint.GetBlendMode(), color_pm, bitmap_->GetPixelAddr(),
                  bitmap_->RowBytes(), surface_w, surface_h, x, y, rows, stride,
                  width, height);
            }
            if (!blended)
#endif
            {
              BlendGlyphMaskRect(rows, stride, x, y, width, height,
                                 bitmap_->GetPixelAddr(), bitmap_->RowBytes(),
                                 surface_w, surface_h, color_pm,
                                 paint.GetBlendMode());
            }
          };
          if (raster_clip && raster_clip->HasRuns()) {
            // The clip coverage varies per pixel: compose it into the glyph
            // mask row by row (one staged clip row at a time) and blend the
            // combined coverage.
            combined.resize(static_cast<size_t>(x1 - x0));
            for (int32_t row = y0; row < y1; row++) {
              StageClipRow(*raster_clip, row, x0, x1, combined.data());
              const uint8_t* glyph_row =
                  mask_ptr + static_cast<size_t>(row - y0) * mask.stride;
              for (int32_t i = 0; i < x1 - x0; i++) {
                combined[i] = static_cast<uint8_t>(
                    MulDiv255Round(glyph_row[i], combined[i]));
              }
              blend_rows(x0, row, combined.data(), static_cast<size_t>(x1 - x0),
                         x1 - x0, 1);
            }
          } else {
            blend_rows(x0, y0, mask_ptr, mask.stride, x1 - x0, y1 - y0);
          }
        }
        continue;
      }
      if (mask.status == AtlasGlyphStatus::kNoImage) {
        continue;  // inkless glyph (space)
      }
      // kTooLarge / kInvalidImage: fall through to the path pipeline.
    }

    path_glyphs.push_back(k);
  }

  if (path_glyphs.empty()) {
    return;
  }
  // Paths are only materialized for the glyphs the mask path rejected.
  std::vector<GlyphID> path_ids;
  path_ids.reserve(path_glyphs.size());
  for (uint32_t k : path_glyphs) {
    path_ids.push_back(glyphs[k]);
  }
  std::vector<const GlyphData*> glyphs_data(path_glyphs.size());
  font.LoadGlyphPath(path_ids.data(), path_ids.size(), glyphs_data.data());
  for (size_t i = 0; i < path_glyphs.size(); i++) {
    const uint32_t k = path_glyphs[i];
    const auto& path = glyphs_data[i]->GetPath();
    auto transform = Matrix::Translate(position_x[k], position_y[k]);

    SWRaster raster;

    raster.RastePath(path, CurrentTransform() * transform, GetScanClipBounds());

    DoBrush(raster, paint, false);
  }
}

void SWCanvas::StrokeGlyphs(uint32_t count, const GlyphID* glyphs,
                            const float* position_x, const float* position_y,
                            const Font& font, const Paint& paint) {
  std::vector<const GlyphData*> glyphs_data(count);
  font.LoadGlyphPath(glyphs, count, glyphs_data.data());
  for (uint32_t k = 0; k < count; k++) {
    auto& path = glyphs_data[k]->GetPath();
    auto transform = Matrix::Translate(position_x[k], position_y[k]);

    Stroke stroke(paint);
    Path quad;
    Path outline;
    stroke.QuadPath(path, &quad);
    stroke.StrokePath(quad, &outline);

    SWRaster raster;

    raster.RastePath(outline, CurrentTransform() * transform,
                     GetScanClipBounds());

    DoBrush(raster, paint, true);
  }
}

void SWCanvas::OnDrawImageRect(std::shared_ptr<Image> image, const Rect& src,
                               const Rect& dst, const SamplingOptions& sampling,
                               Paint const* paint) {
  SKITY_TRACE_EVENT(SWCanvas_OnDrawImageRect);

  if (!image) {
    return;
  }

  if (src.Width() == 0 || src.Height() == 0 || dst.Width() == 0 ||
      dst.Height() == 0) {
    return;
  }

  Paint work_paint = (paint == nullptr) ? Paint() : *paint;
  work_paint.SetStyle(Paint::kFill_Style);
  Matrix local_matrix;

  if (IsDrawingLayer()) {
    local_matrix = Matrix::Scale(1.f / src.Width(), 1.f / src.Height()) *
                   Matrix::Translate(-src.Left(), -src.Top());
  } else {
    local_matrix =
        Matrix::Translate(dst.Left(), dst.Top()) *
        Matrix::Scale(dst.Width() / src.Width(), dst.Height() / src.Height()) *
        Matrix::Translate(-src.Left(), -src.Top());
  }

  auto shader = Shader::MakeShader(std::move(image), sampling, TileMode::kDecal,
                                   TileMode::kDecal, local_matrix);
  work_paint.SetShader(std::move(shader));

  Path path;
  path.AddRect(dst);

  this->OnDrawPath(path, work_paint);
}

void SWCanvas::OnSave() {
  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->Save();
    return;
  }

  state_stack_.emplace_back(state_stack_.back());
}

void SWCanvas::OnRestore() {
  if (state_stack_.size() == 1) {
    return;
  }

  if (PeekLayerStack()) {
    auto sub_canvas = static_cast<SWCanvas*>(PeekLayerStack()->canvas.get());

    if (sub_canvas->state_stack_.size() > 1) {
      sub_canvas->Restore();

      return;
    }
  }

  if (state_stack_.back().has_layer) {
    OnLayerRestore();
  }

  state_stack_.pop_back();
}

void SWCanvas::OnRestoreToCount(int saveCount) {
  if (saveCount < 1) {
    // invalid count
    return;
  }

  while (state_stack_.size() > static_cast<size_t>(saveCount)) {
    this->OnRestore();
  }
}

void SWCanvas::OnFlush() {}

uint32_t SWCanvas::OnGetWidth() const { return bitmap_->Width(); }

uint32_t SWCanvas::OnGetHeight() const { return bitmap_->Height(); }

std::unique_ptr<SWSpanBrush> SWCanvas::GenerateBrush(
    std::vector<Span> const& spans, skity::Paint const& paint, bool stroke,
    Rect const& bounds) {
  // Brushes keep a raw ColorFilter*; the resolved filter outlives the call
  // through this member (brushes are consumed synchronously).
  resolved_color_filter_ = ResolveColorFilterForTarget(
      paint.GetColorFilter(), bitmap_->GetPixmap()->GetColorSpace());
  auto color_filter = resolved_color_filter_;
  // What every brush of this draw shares.
  const SWBrushArgs draw_args{&spans,
                              bitmap_,
                              color_filter.get(),
                              paint.GetBlendMode(),
                              paint.GetAlphaF(),
                              AccelEnabled()};
  auto shader = paint.GetShader();
  if (shader) {
    const auto* image_ptr = paint.GetShader()->AsImage();
    Shader::GradientInfo info{};
    Shader::GradientType type = shader->AsGradient(&info);

    // Gradient stops resolve from their declared space (all stops share
    // one, default sRGB) into the target (bitmap) color space, so
    // interpolation happens in the space the surface encodes.
    {
      ColorTransformSteps stop_steps = ColorTransformSteps::Resolve(
          info.color_space, bitmap_->GetPixmap()->GetColorSpace());
      if (!stop_steps.IsNoop()) {
        for (auto& stop : info.colors) {
          stop = stop_steps.Apply(stop);
        }
      }
    }

    // A non-zero interpolation flag premultiplies the resolved stops before
    // interpolation (the GPU uploads premultiplied stops for that flag);
    // the brushes then skip the trailing premultiply so both domains land
    // on canonical premul outputs.
    if (info.gradientFlags != 0) {
      for (auto& stop : info.colors) {
        stop.r *= stop.a;
        stop.g *= stop.a;
        stop.b *= stop.a;
      }
    }

    if (type == Shader::kLinear || type == Shader::kRadial ||
        type == Shader::kConical || type == Shader::kSweep) {
      Color4f fallback_color;
      if (NeedsFallbackToSolidColor(type, info, fallback_color)) {
        fallback_color.a *= paint.GetAlphaF();
        return std::make_unique<SolidColorBrush>(draw_args, fallback_color);
      }
      Matrix device_to_local;
      shader->GetLocalMatrix().Invert(&device_to_local);

      if (IsDrawingLayer()) {
        device_to_local =
            device_to_local *
            Matrix::Scale(1.0f / bounds.Width(), 1.0f / bounds.Height()) *
            Matrix::Translate(-bounds.Left(), -bounds.Top());
      } else {
        Matrix layer_to_local;
        CurrentTransform().Invert(&layer_to_local);
        device_to_local = device_to_local * layer_to_local;
      }

      GradientBrushArgs args;
      args.draw = draw_args;
      args.info = info;
      args.type = type;
      args.device_to_local = device_to_local;
      return GradientColorBrush::MakeGradientColorBrush(args);
    } else if (image_ptr) {
      const auto& image = *image_ptr;
      assert(image->GetPixmap());
      auto pixmap_shader =
          std::static_pointer_cast<PixmapShader>(paint.GetShader());

      auto pixmap = *(image->GetPixmap());

      uint32_t img_width = pixmap->Width();
      uint32_t img_height = pixmap->Height();

      Matrix inverse;
      shader->GetLocalMatrix().Invert(&inverse);

      Matrix matrix =
          Matrix::Scale(1.f / img_width, 1.f / img_height) * inverse;

      if (IsDrawingLayer()) {
        matrix = matrix *
                 Matrix::Scale(1.0f / bounds.Width(), 1.0f / bounds.Height()) *
                 Matrix::Translate(-bounds.Left(), -bounds.Top());
      } else {
        Matrix layer_to_local;
        CurrentTransform().Invert(&layer_to_local);
        matrix = matrix * layer_to_local;
      }

      PixmapBrushArgs args;
      args.draw = draw_args;
      args.pixmap = std::move(pixmap);
      args.points_to_unit = matrix;
      args.sampling = *pixmap_shader->GetSamplingOptions();
      args.x_tile_mode = pixmap_shader->GetXTileMode();
      args.y_tile_mode = pixmap_shader->GetYTileMode();
      args.target_space = bitmap_->GetPixmap()->GetColorSpace();
      return std::make_unique<PixmapBrush>(std::move(args));
    }
  }

  // Recorded paint colors resolve into the target (bitmap) color space at
  // draw time, mirroring the GPU geometry uniform resolution. The per-slot
  // getters resolve each color with its OWN recorded space: a stroke pass of
  // a stroke-and-fill paint must not resolve through the fill color's space.
  const auto& bitmap_space = bitmap_->GetPixmap()->GetColorSpace();
  Color4f color = stroke ? paint.GetStrokeColor(bitmap_space)
                         : paint.GetFillColor(bitmap_space);

  return std::make_unique<SolidColorBrush>(draw_args, color);
}

template <typename Draw>
void SWCanvas::DrawFiltered(const Rect& bounds, const Paint& paint, Draw draw) {
  if (bounds.IsEmpty()) {
    return;
  }
  auto mask_filter = paint.GetMaskFilter();
  auto image_filter = As_IFB(paint.GetImageFilter().get());

  float radius_x = 0.f;
  float radius_y = 0.f;
  if (mask_filter) {
    radius_x = mask_filter->GetBlurRadius();
    radius_y = radius_x;
  } else if (image_filter->GetType() == ImageFilterType::kDilate ||
             image_filter->GetType() == ImageFilterType::kErode) {
    auto* morph = static_cast<MorphologyImageFilter*>(image_filter);
    radius_x = morph->GetRadiusX();
    radius_y = morph->GetRadiusY();
  } else {
    radius_x = ConvertSigmaToStackBlurRadius(image_filter->GetSigmaX());
    radius_y = ConvertSigmaToStackBlurRadius(image_filter->GetSigmaY());
  }
  auto filter_bounds =
      ImageFilterBase::ApproximateFilteredBounds(bounds, radius_x, radius_y);
  Bitmap bitmap(float_saturate2int(filter_bounds.Width()),
                float_saturate2int(filter_bounds.Height()), kPremul_AlphaType);
  if (!ImageFilterBase::InheritColorSpace(bitmap, *bitmap_)) {
    return;
  }
  // Layer canvases share their parent's transform and settings: the layer
  // is drawn, and then filtered, with the settings of the canvas the result
  // goes to.
  auto* target = parent_canvas_ ? parent_canvas_ : this;
  const SoftwareCanvasOptions options{target->AccelEnabled(),
                                      target->ThreadCount()};
  SWCanvas surface(&bitmap, options);
  // A layer composite arrives through the drawing-layer path, whose shader
  // maps the layer bitmap (device space) over the device bounds of its
  // rect. The filter surface has to read that shader the same way.
  surface.drawing_layer_ = IsDrawingLayer();
  surface.Translate(-filter_bounds.Left(), -filter_bounds.Top());
  Paint source = paint;
  source.SetImageFilter(nullptr);
  source.SetMaskFilter(nullptr);
  source.SetColorFilter(nullptr);
  source.SetBlendMode(BlendMode::kSrcOver);
  draw(surface, source);

  // Source opacity is already in the bitmap. Filter its colors and blend with
  // the destination once, after evaluating the image filter.
  Paint result;
  result.SetAntiAlias(paint.IsAntiAlias());
  result.SetColorFilter(paint.GetColorFilter());
  result.SetBlendMode(paint.GetBlendMode());
  const SWFilterContext ctx{target->AccelEnabled(), target->ThreadCount()};
  if (mask_filter) {
    result.SetImageFilter(paint.GetImageFilter());
    MaskFilterOnFilter(target, bitmap, filter_bounds, result, mask_filter.get(),
                       ctx);
  } else {
    image_filter->OnFilter(target, bitmap, filter_bounds, result, ctx);
  }
}

void SWCanvas::HandleFilter(const Path& path, const Paint& paint) {
  DrawFiltered(ComputeBoundsIfStroke(path.GetBounds(), paint), paint,
               [&](SWCanvas& canvas, const Paint& source) {
                 canvas.DrawPath(path, source);
               });
}

void SWCanvas::HandleFilter(uint32_t count, const GlyphID* glyphs,
                            const float* position_x, const float* position_y,
                            const Font& font, const Paint& paint) {
  std::vector<Rect> glyph_bounds(count);
  font.GetWidthsBounds(glyphs, count, nullptr, glyph_bounds.data(), paint);
  Rect bounds = Rect::MakeEmpty();
  for (uint32_t i = 0; i < count; ++i) {
    bounds.Join(glyph_bounds[i].MakeOffset(position_x[i], position_y[i]));
  }
  // Same 1px outset as the blob path above: the glyph masks are blitted
  // from the scaler's own bitmaps, whose antialiased edge row can sit
  // outside the reported glyph bounds (CoreText's do), and a layer sized
  // to the bare bounds would clip it.
  DrawFiltered(ComputeBoundsIfStroke(bounds.MakeOutset(1, 1), paint), paint,
               [&](SWCanvas& canvas, const Paint& source) {
                 canvas.DrawGlyphsInternal(count, glyphs, position_x,
                                           position_y, font, source);
               });
}

SWCanvas::LayerState* SWCanvas::PeekLayerStack() {
  if (layer_stack_.empty()) {
    return nullptr;
  }

  return layer_stack_.back().get();
}

std::unique_ptr<SWCanvas::LayerState> SWCanvas::PopLayerStack() {
  auto layer = std::move(layer_stack_.back());

  layer_stack_.pop_back();

  return layer;
}

SWCanvas::LayerState* SWCanvas::GenerateLayer(Rect const& rel_bounds,
                                              Rect const& log_bounds,
                                              Vec2 const& offset) {
  layer_stack_.emplace_back(
      std::make_unique<LayerState>(rel_bounds, log_bounds));

  layer_stack_.back()->Init(this, offset);

  if (layer_stack_.back()->bitmap->GetPixelAddr() == nullptr) {
    // The bitmap allocation failed: drop the layer so the caller keeps
    // drawing on its target instead of losing the content.
    layer_stack_.pop_back();
    return nullptr;
  }

  return layer_stack_.back().get();
}

void SWCanvas::OnLayerRestore() {
  auto layer = PopLayerStack();

  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->OnRestore();
  }

  SetDrawingLayer(layer->paint.GetMaskFilter() == nullptr);
  this->DrawImage(Image::MakeImage(layer->bitmap->GetPixmap()),
                  layer->log_bounds, &layer->paint);
  SetDrawingLayer(false);
}

std::unique_ptr<SWCanvas> SWCanvas::CreateSubCanvas(Bitmap* bitmap,
                                                    const Vec2& global_offset) {
  // The layer canvas draws with the settings of its parent.
  auto sub_canvas = std::make_unique<SWCanvas>(
      bitmap, SoftwareCanvasOptions{AccelEnabled(), ThreadCount()});
  sub_canvas->SetTracingCanvasState(false);
  sub_canvas->parent_canvas_ = this;
  sub_canvas->global_offset_ = global_offset;

  return sub_canvas;
}

}  // namespace skity
