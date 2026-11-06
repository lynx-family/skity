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

#ifdef SKITY_SW_ACCEL
#include "src/render/sw/accel/sw_accel.hpp"
#endif
#include "src/base/fixed_types.hpp"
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
}  // namespace

#ifdef SKITY_SW_ACCEL
// Fast path: constant-color fills (no shader / color filter) on premul
// RGBA8888 targets go straight to the SIMD kernels; falls back to the
// legacy brush when anything is unsupported.
static bool TryAccelerateSolidFill(std::vector<Span> const& spans,
                                   const Paint& paint, bool stroke,
                                   Bitmap* bitmap) {
  if (!sw_accel::IsEnabled() || spans.empty() || paint.GetShader() ||
      paint.GetColorFilter() ||
      !sw_accel::SupportsSolidMode(paint.GetBlendMode()) ||
      bitmap->GetAlphaType() != AlphaType::kPremul_AlphaType ||
      bitmap->GetColorType() != ColorType::kRGBA) {
    return false;
  }
  // Until the series unifies coverage application with the scalar formula,
  // only full-coverage runs take the kernels: folding partial coverage into
  // the source color rounds differently than the #611 destination-coverage
  // semantics, so AA edge spans stay on the exact scalar path.
  for (const Span& span : spans) {
    if (span.cover != 255) {
      return false;
    }
  }
  // Resolve the fill/stroke color exactly like GenerateBrush's solid branch.
  const auto& bitmap_space = bitmap->GetPixmap()->GetColorSpace();
  Color4f color = stroke ? paint.GetStrokeColor(bitmap_space)
                         : paint.GetFillColor(bitmap_space);
  uint32_t src_pm = ColorToPMColor(Color4fToColor(color));
  return sw_accel::FillSolidSpans(
      paint.GetBlendMode(), src_pm, bitmap->GetPixelAddr(), bitmap->RowBytes(),
      static_cast<int32_t>(bitmap->Width()),
      static_cast<int32_t>(bitmap->Height()), spans.data(), spans.size());
}
#endif

static std::vector<Span> find_span_y(std::vector<Span> const& spans,
                                     int32_t y) {
  std::vector<Span> ret;

  for (Span const& span : spans) {
    if (span.y == y) {
      ret.emplace_back(span);
    }
  }

  return ret;
}

static std::vector<Span> spans_subtraction(std::vector<Span> const& subtrahend,
                                           std::vector<Span> const& minuend) {
  std::vector<Span> ret;

  for (Span const& span : subtrahend) {
    auto ms = find_span_y(minuend, span.y);

    // no spans in this line means minus zero
    if (ms.empty()) {
      ret.emplace_back(span);
      continue;
    }

    std::sort(ms.begin(), ms.end(),
              [](Span const& a, Span const& b) { return a.x < b.x; });

    int32_t curr_x = span.x;
    int32_t curr_len = span.len;

    for (Span const& m : ms) {
      if (m.x + m.len < curr_x || m.x > curr_x + curr_len) {
        continue;
      }

      if (m.x < curr_x) {
        if (m.x + m.len > curr_x + curr_len) {
          // complete subtracted
          curr_len = 0;
          break;
        }

        int32_t last = curr_x + curr_len;
        curr_x = m.x + m.len;
        curr_len = last - curr_x;

      } else {  // m.x > curr_x && m.x < curr_x + curr_len
        if (m.x + m.len < curr_x + curr_len) {
          int32_t last = curr_x + curr_len;
          int32_t x = curr_x;
          int32_t len = m.x - curr_x;

          ret.emplace_back(Span{x, span.y, len, span.cover});

          curr_x = m.x + m.len;
          curr_len = last - curr_x;
        } else {
          int32_t x = curr_x;

          int32_t len = m.x - curr_x;

          ret.emplace_back(Span{x, span.y, len, span.cover});

          curr_len = 0;
        }
      }

      if (curr_len <= 0) {
        break;
      }
    }

    if (curr_len > 0) {
      ret.emplace_back(Span{curr_x, span.y, curr_len, span.cover});
    }
  }

  return ret;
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
  if (bitmap == nullptr) {
    return {};
  }

  if (bitmap->Width() == 0 || bitmap->Height() == 0) {
    return {};
  }

  return std::make_unique<SWCanvas>(bitmap);
}

std::vector<Span> SWCanvas::State::PerformClip(const std::vector<Span>& spans) {
  if (this->op == Canvas::ClipOp::kDifference) {
    return spans_subtraction(spans, clip_spans_);
  }

  std::vector<Span> ret;

  for (Span const& span : spans) {
    auto sub_spans = FindSpan(span);

    if (sub_spans.empty()) {
      continue;
    }

    ret.insert(ret.end(), sub_spans.begin(), sub_spans.end());
  }

  return ret;
}

std::vector<Span> SWCanvas::State::RecursiveClip(std::vector<Span> const& spans,
                                                 ClipOp clip_op) {
  if (this->op == clip_op) {
    if (clip_op == Canvas::ClipOp::kIntersect) {
      return PerformClip(spans);
    } else {
      return PerformMerge(spans);
    }
  } else {
    if (this->op == Canvas::ClipOp::kDifference) {
      return spans_subtraction(spans, clip_spans_);
    } else {
      return spans_subtraction(clip_spans_, spans);
    }
  }
}

std::vector<Span> SWCanvas::State::PerformMerge(
    std::vector<Span> const& spans) {
  // TODO(tangruiwen) this function is not correct need refact
  std::vector<Span> ret;
  ret.insert(ret.end(), spans.begin(), spans.end());
  ret.insert(ret.end(), clip_spans_.begin(), clip_spans_.end());

  std::sort(ret.begin(), ret.end(), [](Span const& a, Span const& b) {
    if (a.y < b.y) {
      return true;
    } else if (a.y == b.y) {
      if (a.x != b.x) {
        return a.x < b.x;
      } else {
        return a.cover > b.cover;
      }
    } else {
      return false;
    }
  });

  return ret;
}

std::vector<Span> SWCanvas::State::FindSpan(Span const& span) {
  std::vector<Span> ret;

  for (Span clip : clip_spans_) {
    if (clip.y != span.y) {
      continue;
    }

    if (clip.x < span.x) {
      if (clip.x + clip.len < span.x) {
        continue;
      }

      int32_t last = std::min(clip.x + clip.len, span.x + span.len);

      Span sub_span{};
      sub_span.x = span.x;
      sub_span.y = span.y;
      sub_span.len = last - span.x;
      sub_span.cover = std::min(clip.cover, span.cover);

      ret.emplace_back(sub_span);
    } else if (clip.x == span.x) {
      Span sub_span{};
      sub_span.x = span.x;
      sub_span.y = span.y;
      sub_span.len = std::min(span.len, clip.len);
      sub_span.cover = std::min(clip.cover, span.cover);

      ret.emplace_back(sub_span);
    } else if (clip.x > span.x) {
      if (span.x + span.len < clip.x) {
        continue;
      }

      Span sub_span{};
      sub_span.x = clip.x;
      sub_span.y = span.y;
      sub_span.len = std::min(span.x + span.len - clip.x + 1, clip.len);
      sub_span.cover = std::min(clip.cover, span.cover);

      ret.emplace_back(sub_span);
    }
  }

  return ret;
}

namespace {

// Ordinary axis-aligned layers stay on their target's pixel grid, as the
// hardware canvas keeps them. A fractional origin shifts what a layer rasters,
// and rounding only the bitmap size stretches it on the way back.
bool AlignLayerToPixelGrid(Paint const& paint, Matrix const& matrix,
                           Rect* device_bounds) {
  if (paint.GetImageFilter() || paint.GetMaskFilter() ||
      paint.GetColorFilter() || !matrix.OnlyScaleAndTranslate() ||
      device_bounds->IsEmpty()) {
    return false;
  }
  *device_bounds = Rect::MakeLTRB(
      std::floor(device_bounds->Left()), std::floor(device_bounds->Top()),
      std::ceil(device_bounds->Right()), std::ceil(device_bounds->Bottom()));
  return true;
}

}  // namespace

void SWCanvas::LayerState::Init(SWCanvas* parent_canvas, Vec2 offset) {
  this->bitmap = std::make_unique<Bitmap>(
      static_cast<uint32_t>(std::ceil(rel_bounds.Width())),
      static_cast<uint32_t>(std::ceil(rel_bounds.Height())),
      AlphaType::kPremul_AlphaType);

  this->canvas = parent_canvas->CreateSubCanvas(
      bitmap.get(), offset + Vec2{rel_bounds.Left(), rel_bounds.Top()});

  if (bitmap->GetPixelAddr() != nullptr) {
    std::memset(bitmap->GetPixelAddr(), 0,
                bitmap->RowBytes() * bitmap->Height());
  }
}

SWCanvas::SWCanvas(Bitmap* bitmap) : Canvas(), bitmap_(bitmap) {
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

void SWCanvas::OnClipRect(const Rect& rect, ClipOp op) {
  SKITY_TRACE_EVENT(SWCanvas_OnClipRect);

  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->ClipRect(rect, op);
    return;
  }

  if (op == ClipOp::kDifference ||
      !CurrentTransform().OnlyScaleAndTranslate()) {
    Canvas::OnClipRect(rect, op);
    return;
  }

  // We do nothing here because this clip is already handled in calculating
  // global clip bounds
}

void SWCanvas::OnClipPath(const Path& path, ClipOp op) {
  SKITY_TRACE_EVENT(SWCanvas_OnClipPath);

  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->ClipPath(path, op);
    return;
  }

  SWRaster raster;
  raster.RastePath(path, CurrentTransform(), GetScanClipBounds());

  if (state_stack_.back().HasClip()) {
    auto spans = state_stack_.back().RecursiveClip(raster.CurrentSpans(), op);
    state_stack_.back().clip_spans_ = spans;
    if (state_stack_.back().op != op) {
      state_stack_.back().op = Canvas::ClipOp::kIntersect;
    }
  } else {
    state_stack_.back().clip_spans_ = raster.CurrentSpans();
    state_stack_.back().op = op;
  }
}

void SWCanvas::DoBrush(const SWRaster& raster, const Paint& paint,
                       bool stroke) {
  SKITY_TRACE_EVENT(SWCanvas_DoBrush);

  std::vector<Span> clip_spans;
  std::vector<Span> const* spans = nullptr;
  if (state_stack_.back().HasClip()) {
    clip_spans = state_stack_.back().PerformClip(raster.CurrentSpans());
    if (clip_spans.empty()) {
      return;
    }
    spans = &clip_spans;
  } else {
    spans = &raster.CurrentSpans();
  }

#ifdef SKITY_SW_ACCEL
  if (TryAccelerateSolidFill(*spans, paint, stroke, bitmap_)) {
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

  skity::Rect bounds = skity::Rect::MakeWH(Width(), Height());

  Path path;
  path.AddRect(bounds);

  SWRaster raster;
  raster.RastePath(path, Matrix{}, GetScanClipBounds());

  std::unique_ptr<SWSpanBrush> brush;
  // no clip
  if (state_stack_.empty() || !state_stack_.back().HasClip()) {
#ifdef SKITY_SW_ACCEL
    if (TryAccelerateSolidFill(raster.CurrentSpans(), paint, false, bitmap_)) {
      return;
    }
#endif
    brush = GenerateBrush(raster.CurrentSpans(), paint, false, bounds);
    brush->Brush();
  } else {
    auto spans = state_stack_.back().PerformClip(raster.CurrentSpans());
#ifdef SKITY_SW_ACCEL
    if (TryAccelerateSolidFill(spans, paint, false, bitmap_)) {
      return;
    }
#endif
    brush = GenerateBrush(spans, paint, false, bounds);
    brush->Brush();
  }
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
  const bool aligned = AlignLayerToPixelGrid(paint, canvas_matrix, &rel_bounds);

  auto layer =
      GenerateLayer(rel_bounds, layer_bounds, target_canvas->global_offset_);

  layer->paint = paint;
  layer->pixel_aligned = aligned;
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
    // Color glyphs render from their own RGBA images, unchanged.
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

      Paint bitmap_paint;
      bitmap_paint.SetAlphaF(paint.GetAlphaF());
      this->DrawImage(Image::MakeImage(pixmap),
                      skity::Rect::MakeXYWH(x, y, w, h), &bitmap_paint);
    }
    return;
  }

  // Run-level eligibility for the A8 glyph mask path: solid-color fills of
  // outline fonts on premul RGBA targets with no active path clip (rect
  // clips are honored through the global clip bounds). Shader, color filter
  // and stroke text keep the path pipeline.
  const bool mask_eligible =
      paint.GetShader() == nullptr && paint.GetColorFilter() == nullptr &&
      bitmap_->GetAlphaType() == AlphaType::kPremul_AlphaType &&
      bitmap_->GetColorType() == ColorType::kRGBA &&
      !state_stack_.back().HasClip();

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
#ifdef SKITY_SW_ACCEL
          bool blended = false;
          if (sw_accel::IsEnabled()) {
            blended = sw_accel::BlendMaskRect(
                paint.GetBlendMode(), color_pm, bitmap_->GetPixelAddr(),
                bitmap_->RowBytes(), surface_w, surface_h, x0, y0, mask_ptr,
                mask.stride, x1 - x0, y1 - y0);
          }
          if (!blended)
#endif
          {
            BlendGlyphMaskRect(mask_ptr, mask.stride, x0, y0, x1 - x0, y1 - y0,
                               bitmap_->GetPixelAddr(), bitmap_->RowBytes(),
                               surface_w, surface_h, color_pm,
                               paint.GetBlendMode());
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

    if (type == Shader::kLinear || type == Shader::kRadial ||
        type == Shader::kConical || type == Shader::kSweep) {
      Color4f fallback_color;
      if (NeedsFallbackToSolidColor(type, info, fallback_color)) {
        fallback_color.a *= paint.GetAlphaF();
        return std::make_unique<SolidColorBrush>(
            spans, bitmap_, paint.GetColorFilter().get(), paint.GetBlendMode(),
            fallback_color);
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

      return GradientColorBrush::MakeGradientColorBrush(
          spans, bitmap_, paint.GetColorFilter().get(), paint.GetBlendMode(),
          info, type, device_to_local);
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

      return std::make_unique<PixmapBrush>(
          spans, bitmap_, paint.GetColorFilter().get(), paint.GetBlendMode(),
          paint.GetAlphaF(), std::move(pixmap), matrix,
          *pixmap_shader->GetSamplingOptions(), pixmap_shader->GetXTileMode(),
          pixmap_shader->GetYTileMode(), bitmap_->GetPixmap()->GetColorSpace());
    }
  }

  // Recorded paint colors resolve into the target (bitmap) color space at
  // draw time, mirroring the GPU geometry uniform resolution. The per-slot
  // getters resolve each color with its OWN recorded space: a stroke pass of
  // a stroke-and-fill paint must not resolve through the fill color's space.
  const auto& bitmap_space = bitmap_->GetPixmap()->GetColorSpace();
  Color4f color = stroke ? paint.GetStrokeColor(bitmap_space)
                         : paint.GetFillColor(bitmap_space);

  return std::make_unique<SolidColorBrush>(spans, bitmap_,
                                           paint.GetColorFilter().get(),
                                           paint.GetBlendMode(), color);
}

template <typename Draw>
void SWCanvas::DrawFiltered(const Rect& bounds, const Paint& paint, Draw draw) {
  if (bounds.IsEmpty()) {
    return;
  }
  auto mask_filter = paint.GetMaskFilter();
  auto image_filter = As_IFB(paint.GetImageFilter().get());

  const float radius_x =
      mask_filter ? mask_filter->GetBlurRadius() : image_filter->GetRadiusX();
  const float radius_y =
      mask_filter ? mask_filter->GetBlurRadius() : image_filter->GetRadiusY();
  auto filter_bounds =
      ImageFilterBase::ApproximateFilteredBounds(bounds, radius_x, radius_y);
  Bitmap bitmap(float_saturate2int(filter_bounds.Width()),
                float_saturate2int(filter_bounds.Height()), kPremul_AlphaType);
  if (!ImageFilterBase::InheritColorSpace(bitmap, *bitmap_)) {
    return;
  }
  SWCanvas surface(&bitmap);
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
  // Layer canvases share their parent's transform.
  auto* target = parent_canvas_ ? parent_canvas_ : this;
  if (mask_filter) {
    result.SetImageFilter(paint.GetImageFilter());
    MaskFilterOnFilter(target, bitmap, filter_bounds, result,
                       mask_filter.get());
  } else {
    image_filter->OnFilter(target, bitmap, filter_bounds, result);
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

  return layer_stack_.back().get();
}

void SWCanvas::OnLayerRestore() {
  auto layer = PopLayerStack();

  if (PeekLayerStack()) {
    PeekLayerStack()->canvas->OnRestore();
  }

  SWCanvas* target =
      PeekLayerStack() ? static_cast<SWCanvas*>(PeekLayerStack()->canvas.get())
                       : this;
  SetDrawingLayer(layer->paint.GetMaskFilter() == nullptr);
  if (layer->pixel_aligned) {
    target->DrawAlignedLayer(*layer);
  } else {
    this->DrawImage(Image::MakeImage(layer->bitmap->GetPixmap()),
                    layer->log_bounds, &layer->paint);
  }
  SetDrawingLayer(false);
}

// Draws in the target's own pixels, not through the local matrix, whose inverse
// would move the bounds off the grid by a rounding error.
void SWCanvas::DrawAlignedLayer(LayerState const& layer) {
  if (layer.rel_bounds.IsEmpty()) {
    return;
  }
  Paint work_paint = layer.paint;
  work_paint.SetStyle(Paint::kFill_Style);
  const float width = layer.rel_bounds.Width();
  const float height = layer.rel_bounds.Height();
  work_paint.SetShader(
      Shader::MakeShader(Image::MakeImage(layer.bitmap->GetPixmap()),
                         SamplingOptions(), TileMode::kDecal, TileMode::kDecal,
                         Matrix::Scale(1.f / width, 1.f / height)));

  Path path;
  path.AddRect(layer.rel_bounds);
  SWRaster raster;
  raster.RastePath(path, Matrix{}, GetScanClipBounds());
  DoBrush(raster, work_paint, false);
}

std::unique_ptr<SWCanvas> SWCanvas::CreateSubCanvas(Bitmap* bitmap,
                                                    const Vec2& global_offset) {
  auto sub_canvas = std::make_unique<SWCanvas>(bitmap);
  sub_canvas->SetTracingCanvasState(false);
  sub_canvas->parent_canvas_ = this;
  sub_canvas->global_offset_ = global_offset;

  return sub_canvas;
}

}  // namespace skity
