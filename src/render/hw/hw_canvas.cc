// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/hw_canvas.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <skity/effect/mask_filter.hpp>
#include <skity/effect/path_effect.hpp>
#include <skity/effect/shader.hpp>
#include <skity/geometry/matrix.hpp>
#include <skity/geometry/scalar.hpp>
#include <skity/geometry/stroke.hpp>
#include <skity/graphic/path.hpp>
#include <skity/text/font.hpp>
#include <skity/text/text_blob.hpp>

#include "src/effect/image_filter_base.hpp"
#include "src/gpu/gpu_surface_impl.hpp"
#include "src/logging.hpp"
#include "src/render/auto_canvas.hpp"
#include "src/render/canvas_state.hpp"
#include "src/render/hw/coverage/coverage_aa_renderer.hpp"
#include "src/render/hw/draw/hw_dynamic_blurred_rrect_draw.hpp"
#include "src/render/hw/draw/hw_dynamic_coverage_path_draw.hpp"
#include "src/render/hw/draw/hw_dynamic_path_clip.hpp"
#include "src/render/hw/draw/hw_dynamic_path_draw.hpp"
#include "src/render/hw/draw/hw_dynamic_rect_draw.hpp"
#include "src/render/hw/draw/hw_dynamic_rrect_draw.hpp"
#include "src/render/hw/draw/wgx_utils.hpp"
#include "src/render/hw/filters/hw_filters.hpp"
#include "src/render/hw/hw_blend_plan.hpp"
#include "src/render/hw/layer/hw_filter_layer.hpp"
#include "src/render/paint_order.hpp"
#include "src/render/shape.hpp"
#include "src/render/text/atlas_glyph_run.hpp"
#include "src/render/text/direct_glyph_run.hpp"
#include "src/render/text/glyph_run.hpp"
#include "src/text/glyph_drawable.hpp"
#include "src/tracing.hpp"
#include "src/utils/arena_allocator.hpp"
#include "src/utils/array_list.hpp"

namespace skity {

namespace {

bool IsFillWithoutPathEffect(const Paint& paint) {
  return paint.GetStyle() == Paint::kFill_Style && !paint.GetPathEffect();
}

std::optional<Vec2> ExtractBlurredRRectSigma(const Paint& paint) {
  if (!IsFillWithoutPathEffect(paint) || paint.GetShader() ||
      paint.GetColorFilter() || paint.GetBlendMode() != BlendMode::kSrcOver) {
    return std::nullopt;
  }

  const auto& mask_filter = paint.GetMaskFilter();
  const auto& image_filter = paint.GetImageFilter();
  if ((mask_filter != nullptr) == (image_filter != nullptr)) {
    return std::nullopt;
  }

  if (mask_filter != nullptr) {
    if (mask_filter->GetBlurStyle() != BlurStyle::kNormal) {
      return std::nullopt;
    }
    const float sigma = ConvertRadiusToSigma(mask_filter->GetBlurRadius());
    return Vec2{sigma, sigma};
  }

  const auto* base = As_IFB(image_filter.get());
  if (base->GetType() != ImageFilterType::kBlur) {
    return std::nullopt;
  }
  return Vec2{base->GetSigmaX(), base->GetSigmaY()};
}

bool IsPixelAlignedEdge(float edge) {
  return std::abs(edge - std::round(edge)) <= kNearlyZero;
}

bool IsPixelAligned(const Rect& physical_rect) {
  return IsPixelAlignedEdge(physical_rect.Left()) &&
         IsPixelAlignedEdge(physical_rect.Top()) &&
         IsPixelAlignedEdge(physical_rect.Right()) &&
         IsPixelAlignedEdge(physical_rect.Bottom());
}

LayerRTOrigin ResolveLayerRTOrigin(GPUBackendType backend_type) {
  if (backend_type == GPUBackendType::kOpenGL ||
      backend_type == GPUBackendType::kWebGL2) {
    return LayerRTOrigin::kBottomLeft;
  }

  return LayerRTOrigin::kTopLeft;
}

template <typename Visitor>
bool VisitBlobRuns(const TextBlob& blob, float x, float y, const Paint& paint,
                   Visitor visit) {
  float advance_x = 0;
  for (auto const& run : blob.GetTextRun()) {
    auto const& glyphs = run.GetGlyphInfo();
    const Font& font = run.GetFont();
    if (!font.GetTypeface() || glyphs.empty()) {
      continue;
    }

    std::vector<float> pos_x(glyphs.size());
    std::vector<float> pos_y(glyphs.size(), y);
    if (run.GetPosX().empty()) {
      std::vector<const GlyphData*> metrics(glyphs.size());
      font.LoadGlyphMetrics(glyphs.data(), glyphs.size(), metrics.data(),
                            paint);
      for (size_t i = 0; i < glyphs.size(); ++i) {
        pos_x[i] = x + advance_x;
        advance_x += metrics[i]->AdvanceX();
      }
    } else {
      // Explicit positions are relative to the blob baseline. A horizontal
      // run may omit some or all of the Y offsets.
      for (size_t i = 0; i < glyphs.size(); ++i) {
        pos_x[i] = x + run.GetPosX()[i];
        if (i < run.GetPosY().size()) {
          pos_y[i] += run.GetPosY()[i];
        }
      }
    }

    const GlyphRunInput input{static_cast<uint32_t>(glyphs.size()),
                              glyphs.data(),
                              Point{0, 0, 0, 1},
                              pos_x.data(),
                              pos_y.data(),
                              font};
    if (!visit(input)) {
      return false;
    }
  }
  return true;
}

}  // namespace

HWCanvas::HWCanvas(GPUSurfaceImpl* surface)
    : Canvas(Rect::MakeWH(surface->GetWidth(), surface->GetHeight())),
      surface_(surface),
      ctx_scale_(surface->ContentScale()),
      enable_msaa_(surface->GetSampleCount() > 1),
      gpu_buffer_(surface->GetStageBuffer()),
      arena_allocator_(surface_->GetArenaAllocator()),
      static_buffer_(surface_->GetStaticBuffer()) {
  Init();
}

HWCanvas::~HWCanvas() {}

void HWCanvas::BeginNewFrame(HWRootLayer* root_layer) {
  SKITY_TRACE_EVENT(HWCanvas_BeginNewFrame);

  root_layer_ = root_layer;
  root_layer_->SetColorSpace(surface_->GetColorSpace());
  root_layer_->SetScale(Vec2{ctx_scale_, ctx_scale_});
  check_initial_clear_ = root_layer_->CanPromoteInitialClear();

  layer_stack_.clear();

  layer_stack_.emplace_back(root_layer_);

  if (coverage_aa_renderer_) {
    coverage_aa_renderer_->BeginFrame();
  }
}

void HWCanvas::Init() {
  SKITY_TRACE_EVENT(HWCanvas_Init);

  enable_msaa_ = surface_->GetSampleCount() > 1;
  pipeline_lib_ = surface_->GetGPUContext()->GetPipelineLib();

  vertex_vector_cache_ = std::make_unique<VectorCache<float>>();
  index_vector_cache_ = std::make_unique<VectorCache<uint32_t>>();
  if (surface_->IsCoverageAAEnabled()) {
    coverage_aa_renderer_ = std::make_unique<CoverageAARenderer>();
  }
  layer_stack_.SetArenaAllocator(arena_allocator_);
}

uint32_t HWCanvas::OnGetWidth() const { return surface_->GetWidth(); }

uint32_t HWCanvas::OnGetHeight() const { return surface_->GetHeight(); }

void HWCanvas::OnClipRect(const Rect& rect, ClipOp op) {
  SKITY_TRACE_EVENT(HWCanvas_OnClipRect);

  if (CurrentLayer() == nullptr) {
    return;
  }

  if (op == ClipOp::kDifference || !CurrentMatrix().OnlyScaleAndTranslate()) {
    Canvas::OnClipRect(rect, op);
    return;
  }

  CurrentLayer()->AddRectClip(rect, CurrentMatrix());
}

void HWCanvas::OnClipPath(const Path& path, ClipOp op) {
  SKITY_TRACE_EVENT(HWCanvas_OnClipPath);

  auto layer = CurrentLayer();

  if (layer == nullptr) {
    return;
  }

  HWDraw* clip = arena_allocator_->Make<HWDynamicPathClip>(
      CurrentMatrix(), path, op, layer->GetBounds(),
      surface_->GetGPUContext()->IsEnableGPUTessellation());

  if (clip == nullptr) {
    return;
  }

  clip->SetSampleCount(GetCanvasSampleCount());

  if (op != Canvas::ClipOp::kDifference) {
    CurrentLayer()->AddRectClip(path.GetBounds(), CurrentMatrix());
  }

  layer->AddClip(clip);
}

void HWCanvas::OnDrawLine(float x0, float y0, float x1, float y1,
                          Paint const& paint) {
  SKITY_TRACE_EVENT(HWCanvas_OnDrawLine);

  if (paint.GetStyle() != Paint::kStroke_Style) {
    return;
  }

  Path path;
  path.MoveTo(x0, y0);
  path.LineTo(x1, y1);

  this->OnDrawPath(path, paint);
}

void HWCanvas::OnDrawPath(const Path& path, const Paint& paint) {
  SKITY_TRACE_EVENT(HWCanvas_OnDrawPath);
  const auto type = path.GetIsAType();
  const bool simple_shapes =
      surface_->GetGPUContext()->IsEnableSimpleShapePipeline();
  if (type == Path::IsAType::kRect) {
    const Rect rect = path.GetBounds();
    // Empty contours before AddRect can enlarge the path bounds.
    if (check_initial_clear_ && path.CountPoints() == 4 &&
        TryPromoteInitialClear(paint, &rect)) {
      return;
    }

    DrawRectShape(rect, paint);
    return;
  }

  DEBUG_ASSERT(type != Path::IsAType::kRect);
  if (simple_shapes &&
      (type == Path::IsAType::kOval || type == Path::IsAType::kSimpleRRect)) {
    RRect rrect;
    if (type == Path::IsAType::kOval) {
      rrect.SetOval(path.GetBounds());
    } else {
      path.IsSimpleRRect(&rrect);
    }
    DrawShape(Shape(&rrect), paint);
    return;
  }
  DrawShape(Shape(&path), paint);
}

void HWCanvas::OnDrawRRect(RRect const& rrect, Paint const& paint) {
  SKITY_TRACE_EVENT(HWCanvas_OnDrawRRect);
  const bool draw_as_rect = rrect.IsRect() && IsFillWithoutPathEffect(paint);
  if (draw_as_rect) {
    DrawShape(Shape(&rrect.GetRect()), paint);
    return;
  }
  DrawShape(Shape(&rrect), paint);
}

void HWCanvas::DrawRectShape(const Rect& rect, const Paint& paint,
                             bool is_local) {
  if (IsFillWithoutPathEffect(paint)) {
    const Rect sorted = rect.MakeSorted();
    DrawShape(Shape(&sorted), paint, is_local);
    return;
  }

  const RRect rrect = RRect::MakeRect(rect);
  DrawShape(Shape(&rrect), paint, is_local);
}

void HWCanvas::DrawShape(const Shape& shape, const Paint& paint,
                         bool is_local) {
  if (CurrentLayer() == nullptr) {
    return;
  }

  // Early fail if shader is image and texture is not ready.
  if (const auto* image_ptr =
          paint.GetShader() ? paint.GetShader()->AsImage() : nullptr;
      image_ptr && (*image_ptr)->IsTextureBackend() &&
      !(*image_ptr)->IsLazy() && (*image_ptr)->GetTexture() == nullptr) {
    return;
  }

  // Early fail if path is empty.
  if (shape.IsPath() && shape.GetPath()->GetSegmentMasks() == 0) {
    return;
  }

  if (is_local && (paint.GetMaskFilter() || paint.GetImageFilter()) &&
      TryDrawBlurredRRect(shape, paint)) {
    return;
  }

  if (is_local && QuickReject(paint.ComputeFastBounds(shape.GetBounds()))) {
    return;
  }

  bool has_layer = false;
  Matrix current_matrix = is_local ? CurrentMatrix() : Matrix{};
  Paint working_paint{paint};

  if (NeesOffScreenLayer(paint)) {
    Paint restore_paint{working_paint};
    restore_paint.SetAlphaF(1.0);

    working_paint.SetImageFilter(nullptr);
    working_paint.SetMaskFilter(nullptr);
    working_paint.SetColorFilter(nullptr);

    auto layer_bounds = working_paint.ComputeFastBounds(shape.GetBounds());

    auto result = GenLayer(restore_paint, layer_bounds, current_matrix);
    if (!result) {
      return;
    }
    CurrentLayer()->AddDraw(result);
    layer_stack_.push_back(result);
    has_layer = true;
    current_matrix = Matrix{};
    working_paint.SetBlendMode(BlendMode::kSrcOver);
  }

  if (shape.IsRect()) {
    DrawRectInternal(*shape.GetRect(), working_paint, current_matrix);
  } else if (shape.IsRRect()) {
    DrawRRectInternal(*shape.GetRRect(), working_paint, current_matrix);
  } else {
    DrawPathInternal(*shape.GetPath(), working_paint, current_matrix);
  }

  if (has_layer) {
    layer_stack_.pop_back();
  }
}

bool HWCanvas::TryDrawBlurredRRect(const Shape& shape, const Paint& paint) {
  const auto sigma = ExtractBlurredRRectSigma(paint);
  if (!sigma || !shape.IsRect()) {
    return false;
  }

  const Rect& src_rect = *shape.GetRect();
  if (!src_rect.IsFinite() || src_rect.IsEmpty()) {
    return false;
  }

  auto* layer = CurrentLayer();
  const Matrix& transform = CurrentMatrix();
  const auto params = WGSLBlurredRRectGeometry::ComputeRectParams(
      src_rect, *sigma, layer->GetLayerPhysicalMatrix(transform));
  if (!params) {
    return false;
  }

  if (QuickReject(params->quad_rect)) {
    return true;
  }

  Color4f blur_color = paint.GetFillColor(layer->GetColorSpace());
  // Clamp extended out-of-gamut RGB in the unpremultiplied domain before
  // premultiplying alpha, matching WGXBlendColorFilter and image decoding so
  // output stays in canonical RGB <= A range.
  blur_color.r = std::clamp(blur_color.r, 0.f, 1.f);
  blur_color.g = std::clamp(blur_color.g, 0.f, 1.f);
  blur_color.b = std::clamp(blur_color.b, 0.f, 1.f);
  const auto instance = WGSLBlurredRRectGeometry::MakeRectInstance(
      *params, transform, blur_color);

  Paint blur_paint(paint);
  blur_paint.SetMaskFilter(nullptr);
  blur_paint.SetImageFilter(nullptr);
  auto* draw = arena_allocator_->Make<HWDynamicBlurredRRectDraw>(
      transform, instance, blur_paint);
  draw->SetSampleCount(GetCanvasSampleCount());
  SetupLayerSpaceBoundsForDraw(draw, params->quad_rect, transform);
  // Pass original paint (with filter) so source_is_opaque stays false and
  // opaque/translucent blur draws share the same HWBlendPlan for batching.
  SetupBlendPlanForDraw(draw, paint, /*has_fragment_mask=*/true);
  layer->AddDraw(draw);
  return true;
}

void HWCanvas::OnDrawPaint(const Paint& paint) {
  SKITY_TRACE_EVENT(HWCanvas_OnDrawPaint);

  if (CurrentLayer() == nullptr) {
    return;
  }

  if (check_initial_clear_ && TryPromoteInitialClear(paint)) {
    return;
  }

  auto rect = CurrentLayer()->GetBounds();
  Matrix layer_to_local;
  bool has_layer_to_local = CurrentMatrix().InvertZ0Plane(&layer_to_local);
  if (!has_layer_to_local) {
    auto* canvas_state = GetCanvasState();
    Matrix total_to_local;
    if (canvas_state->GetTotalMatrix().InvertZ0Plane(&total_to_local)) {
      // layer-to-local = world-to-local * layer-to-world. Factor the inverse
      // this way to avoid rejecting a valid but very small determinant.
      layer_to_local =
          total_to_local * canvas_state->CurrentLayerState().GetWorldMatrix();
      has_layer_to_local = true;
    }
  }

  if (has_layer_to_local) {
    layer_to_local.MapRect(&rect, rect);
    DrawRectShape(rect, paint);
    return;
  }

  DrawRectShape(rect, paint, /*is_local=*/false);
}

void HWCanvas::OnSaveLayer(const Rect& bounds, const Paint& paint) {
  SKITY_TRACE_EVENT(HWCanvas_OnSaveLayer);

  if (CurrentLayer() == nullptr) {
    return;
  }

  Paint restore_paint{paint};
  restore_paint.SetStyle(Paint::kFill_Style);
  auto layer = GenLayer(restore_paint, bounds, CurrentMatrix());
  if (!layer) {
    this->OnSave();
    this->OnClipRect(bounds, ClipOp::kIntersect);
    GetCanvasState()->MarkLayerFallback();
    return;
  }

  CurrentLayer()->AddDraw(layer);
  layer_stack_.emplace_back(layer);
}

bool HWCanvas::TryPromoteInitialClear(const Paint& paint, const Rect* rect) {
  // Once a draw is recorded, later rectangles skip promotion for this frame.
  if (!root_layer_->CanPromoteInitialClear()) {
    check_initial_clear_ = false;
    return false;
  }
  if (layer_stack_.size() != 1 || paint.GetStyle() != Paint::kFill_Style ||
      paint.GetShader() || paint.GetPathEffect() || paint.GetColorFilter() ||
      paint.GetMaskFilter() || paint.GetImageFilter()) {
    return false;
  }

  auto* state = root_layer_->GetState();
  const auto& bounds = root_layer_->GetBounds();
  const Rect target =
      Rect::MakeWH(root_layer_->GetWidth(), root_layer_->GetHeight());
  if (state->LastClipDraw() || !state->CurrentClipBounds().Contains(target) ||
      !GetGlobalClipBounds().Contains(bounds)) {
    return false;
  }

  if (rect) {
    Rect mapped;
    if (!rect->IsFinite() || !CurrentMatrix().MapRect(&mapped, *rect) ||
        !mapped.Contains(bounds)) {
      return false;
    }
  } else if (CurrentMatrix().HasPersp()) {
    return false;
  }

  const auto mode = paint.GetBlendMode();
  if (mode == BlendMode::kClear) {
    root_layer_->SetInitialClearColor({});
    return true;
  }
  const auto color = paint.GetFillColor(surface_->GetColorSpace());
  if (mode == BlendMode::kSrc ||
      (mode == BlendMode::kSrcOver && color.a == 1.f)) {
    root_layer_->SetInitialClearColor(
        {color.r * color.a, color.g * color.a, color.b * color.a, color.a});
    return true;
  }
  return false;
}

void HWCanvas::OnDrawRect(Rect const& rect, Paint const& paint) {
  SKITY_TRACE_EVENT(HWCanvas_OnDrawRect);

  if (!rect.IsFinite()) {
    return;
  }
  if (check_initial_clear_ && TryPromoteInitialClear(paint, &rect)) {
    return;
  }
  DrawRectShape(rect, paint);
}

void HWCanvas::OnDrawBlob(const std::shared_ptr<TextBlob>& blob, float x,
                          float y, const Paint& paint) {
  if (!CurrentLayer()) {
    return;
  }
  auto* gpu = surface_->GetGPUContext();
  auto& manager = *gpu->GetAtlasManager();
  auto& cache = manager.GetPreparedTextCache();
  if (cache.Enabled() && CurrentLayer() == root_layer_ &&
      !NeesOffScreenLayer(paint)) {
    GlyphRunBuildContext build{manager, *arena_allocator_, ctx_scale_,
                               CurrentMatrix()};
    const GlyphDrawContext draw{*arena_allocator_, Matrix{},
                                build.local_to_raster,
                                gpu->IsEnableTextLinearFilter()};
    PreparedTextCapture capture;
    if (cache.TryRecord(blob, x, y, paint, build, draw, *this, capture)) {
      return;
    }
    if (capture.count) {
      AutoCanvasRestore restore(this, false);
      VisitBlobRuns(*blob, x, y, paint, [&](const GlyphRunInput& input) {
        cache.BuildAndRecord(input, paint, build, draw, *this, capture);
        return true;
      });
      return;
    }
  }
  OnDrawBlob(blob.get(), x, y, paint);
}

void HWCanvas::OnDrawBlob(const TextBlob* blob, float x, float y,
                          Paint const& paint) {
  SKITY_TRACE_EVENT(HWCanvas_OnDrawBlob);

  if (CurrentLayer() == nullptr) {
    return;
  }

  if (!TryDrawBlurredText(paint, [&](const Paint& glyph_paint, auto visit) {
        return VisitBlobRuns(*blob, x, y, glyph_paint, visit);
      })) {
    DrawBlobWithPaint(*blob, x, y, paint);
  }
}

void HWCanvas::DrawBlobWithPaint(const TextBlob& blob, float x, float y,
                                 const Paint& paint) {
  AutoCanvasRestore restore(this, false);
  Matrix current_matrix = CurrentMatrix();
  Paint working_paint(paint);

  if (NeesOffScreenLayer(paint)) {
    Paint restore_paint(paint);
    restore_paint.SetAlphaF(1.0f);

    working_paint.SetMaskFilter(nullptr);
    working_paint.SetImageFilter(nullptr);
    working_paint.SetColorFilter(nullptr);
    auto bounds = blob.GetBoundsRect().MakeOffset(x, y);
    // Expand outward a little to prevent incomplete display of text content
    bounds = bounds.MakeOutset(1, 1);
    auto layer_bounds = working_paint.ComputeFastBounds(bounds);
    // Drawable glyphs replay Canvas operations, including nested layers. Keep
    // Canvas state and the render layer stack in sync for filtered text too.
    SaveLayer(layer_bounds, restore_paint);
    current_matrix = CurrentMatrix();
    working_paint.SetBlendMode(BlendMode::kSrcOver);
  }

  VisitBlobRuns(blob, x, y, working_paint, [&](const GlyphRunInput& input) {
    DrawGlyphsInternal(input, working_paint, current_matrix);
    return true;
  });
}

void HWCanvas::OnDrawGlyphs(uint32_t count, const GlyphID* glyphs,
                            const float* position_x, const float* position_y,
                            const Font& font, const Paint& paint) {
  SKITY_TRACE_EVENT(HWCanvas_OnDrawGlyphs);

  if (!CurrentLayer() || !count || !glyphs || !position_x || !position_y ||
      !font.GetTypeface()) {
    return;
  }
  const GlyphRunInput input{count,      glyphs,     Point{0, 0, 0, 1},
                            position_x, position_y, font};
  if (paint.GetMaskFilter() &&
      paint.GetMaskFilter()->GetBlurStyle() == BlurStyle::kNormal) {
    if (TryDrawBlurredText(
            paint, [&](const Paint&, auto visit) { return visit(input); })) {
      return;
    }
    // Use the same complete ink bounds and layer fallback as positioned blobs.
    std::vector<TextRun> runs;
    runs.emplace_back(font, std::vector<GlyphID>(glyphs, glyphs + count),
                      std::vector<float>(position_x, position_x + count),
                      std::vector<float>(position_y, position_y + count));
    DrawBlobWithPaint(TextBlob(std::move(runs)), 0.f, 0.f, paint);
    return;
  }
  DrawGlyphsInternal(input, paint, CurrentMatrix());
}

bool HWCanvas::GetGlyphTransforms(const Matrix& transform,
                                  Matrix* glyph_transform,
                                  Matrix* glyph_to_layer) {
  *glyph_transform = transform;
  if (CurrentLayer() != root_layer_) {
    // Glyph rasterization already applies the surface density. Include the
    // layer's remaining scale and origin, then map glyph quads back to layer
    // coordinates before projection into its render target.
    Matrix layer_to_glyph = Matrix::Scale(1.f / ctx_scale_, 1.f / ctx_scale_) *
                            CurrentLayer()->GetLayerPhysicalMatrix(Matrix{});
    if (!layer_to_glyph.Invert(glyph_to_layer)) {
      return false;
    }
    *glyph_transform = layer_to_glyph * transform;
  }

  return true;
}

template <typename VisitRuns>
bool HWCanvas::TryDrawBlurredText(const Paint& paint, VisitRuns visit_runs) {
  const auto filter = paint.GetMaskFilter();
  // TODO(jingle): Support kSolid, kOuter, and kInner in the glyph atlas path.
  if (!filter || filter->GetBlurStyle() != BlurStyle::kNormal ||
      !IsFillWithoutPathEffect(paint) || paint.GetImageFilter() ||
      paint.GetColorFilter() || paint.GetShader() ||
      paint.GetBlendMode() != BlendMode::kSrcOver) {
    return false;
  }
  const Matrix transform = CurrentMatrix();
  Matrix glyph_transform, glyph_to_layer;
  if (!GetGlyphTransforms(transform, &glyph_transform, &glyph_to_layer) ||
      !glyph_transform.OnlyScaleAndTranslate() || !glyph_transform.IsFinite()) {
    return false;
  }
  const float sx = std::abs(glyph_transform.GetScaleX()) * ctx_scale_;
  const float sy = std::abs(glyph_transform.GetScaleY()) * ctx_scale_;
  const Vec2 radius{filter->GetBlurRadius() * sx, filter->GetBlurRadius() * sy};
  // Bound miss-time convolution and atlas pressure. Wider kernels can use
  // the existing downsampled layer blur.
  constexpr float kMaxGlyphBlurRadius = 32.f;
  if (!(radius.x > 0.f && radius.x <= kMaxGlyphBlurRadius && radius.y > 0.f &&
        radius.y <= kMaxGlyphBlurRadius)) {
    return false;
  }

  Paint glyph_paint = paint;
  glyph_paint.SetMaskFilter(nullptr);
  const GlyphRunBuildContext build_context{
      *surface_->GetGPUContext()->GetAtlasManager(), *arena_allocator_,
      ctx_scale_, glyph_transform};
  GlyphSubRunList pending;
  pending.SetArenaAllocator(arena_allocator_);
  // Record only after all runs are ready: a fallback must filter the original
  // blob once, including glyphs that were already found in the atlas.
  if (!visit_runs(glyph_paint, [&](const GlyphRunInput& input) {
        const float size = input.font.GetSize() * std::max(sx, sy);
        if (!(size > 0.f && size < glyph_paint.GetFontThreshold())) {
          return false;
        }
        return TryAppendBlurredGlyphRun(input, glyph_paint, build_context,
                                        radius, pending);
      })) {
    return false;
  }
  const GlyphDrawContext draw_context{
      *arena_allocator_, glyph_to_layer, transform,
      surface_->GetGPUContext()->IsEnableTextLinearFilter()};
  for (const auto* run : pending) {
    run->Record(draw_context, *this);
  }
  return true;
}

void HWCanvas::DrawGlyphsInternal(const GlyphRunInput& input,
                                  const Paint& paint, const Matrix& transform) {
  SKITY_TRACE_EVENT(HWCanvas_DrawGlyphsInternal);
  Matrix glyph_transform, glyph_to_layer;
  if (!GetGlyphTransforms(transform, &glyph_transform, &glyph_to_layer)) {
    return;
  }
  const GlyphRunBuildContext build_context{
      *surface_->GetGPUContext()->GetAtlasManager(), *arena_allocator_,
      ctx_scale_, glyph_transform};
  const GlyphDrawContext draw_context{
      *arena_allocator_, glyph_to_layer, transform,
      surface_->GetGPUContext()->IsEnableTextLinearFilter()};
  auto glyph_runs = GlyphRunBuilder::Build(input, paint, build_context);
  for (const auto* run : glyph_runs) {
    run->Record(draw_context, *this);
  }
}

bool HWCanvas::TryAppendDirect(const DirectGlyphDraw& draw) {
  auto* layer = CurrentLayer();
  if (!layer || layer != root_layer_) {
    return false;
  }
  const auto& caps = surface_->GetGPUContext()->GetGPUDevice()->GetCaps();
  auto plan = ResolveHWBlendPlan(BlendMode::kSrcOver, true,
                                 IsPaintSourceOpaque(draw.paint), caps,
                                 layer->SupportsTextureCopyDstRead());
  return plan && plan->dst_read_strategy == DstReadStrategy::kNonRequired &&
         layer->TryAppendDirect(draw, *plan, GetCanvasSampleCount());
}

void HWCanvas::SubmitAtlas(const GlyphAtlasDraw& operation) {
  const auto& caps = surface_->GetGPUContext()->GetGPUDevice()->GetCaps();
  auto plan = ResolveHWBlendPlan(operation.blend_mode, operation.has_coverage,
                                 operation.source_opaque, caps,
                                 CurrentLayer()->SupportsTextureCopyDstRead());
  if (!plan.has_value()) {
    plan = ResolveLegacyCoverageBlendPlan(
        operation.blend_mode, caps,
        CurrentLayer()->SupportsTextureCopyDstRead());
  }
  const bool requires_non_overlapping_draws =
      !operation.has_coverage &&
      plan->dst_read_strategy == DstReadStrategy::kNativeBlend &&
      !caps.supports_native_advanced_blend_coherent;
  // Keep one draw per atlas batch. Overlapping glyphs within a batch may blend
  // incorrectly with texture-copy destination reads or non-coherent native
  // advanced blending. Per-glyph overlap splitting remains deferred.
  auto* draw = operation.draw;
  draw->SetSampleCount(GetCanvasSampleCount());
  SetupLayerSpaceBoundsForDraw(draw, operation.layer_bounds, Matrix{});
  draw->SetBlendPlan(*plan);
  draw->SetRequiresNonOverlappingDraws(requires_non_overlapping_draws);
  CurrentLayer()->AddDraw(draw);
}

void HWCanvas::SubmitPath(const Path& path, const Paint& paint,
                          const Matrix& local_to_layer) {
  DrawPathInternal(path, paint, local_to_layer);
}

void HWCanvas::SubmitDrawable(const GlyphDrawable& drawable, const Paint& paint,
                              const Matrix& glyph_to_local,
                              const Matrix& local_to_layer) {
  const Rect bounds = glyph_to_local.MapRect(drawable.GetBounds());
  if (!bounds.IsFinite() || bounds.IsEmpty()) {
    return;
  }
  AutoCanvasRestore restore(this, true);
  SetMatrix(GetCanvasState()->CurrentLayerState().GetWorldMatrix() *
            local_to_layer);
  // Apply the caller's alpha, filters and blend once to the completed glyph.
  // Keep paint effects in text-local units, outside the canonical strike's
  // scale and placement. Only the recorded content receives that transform.
  SaveLayer(bounds, paint);
  Concat(glyph_to_local);
  drawable.Draw(this);
}

void HWCanvas::DrawPathInternal(const Path& path, const Paint& paint,
                                const Matrix& transform) {
  SKITY_TRACE_EVENT(HWCanvas_DrawPathInternal);

  bool need_fill = paint.GetStyle() != Paint::kStroke_Style;
  bool need_stroke = paint.GetStyle() != Paint::kFill_Style;
  auto* layer = CurrentLayer();
  auto analytical_aa = SelectAnalyticalAA(paint, transform);
  bool needs_stroke_outline = analytical_aa != AnalyticalAAMode::kNone;
  bool enable_gpu_tessellation =
      surface_->GetGPUContext()->IsEnableGPUTessellation();

  auto add_draw = [&](const Path& path, const Paint& paint, bool is_stroke) {
    bool use_gpu_tessellation = enable_gpu_tessellation && !paint.IsAntiAlias();
    HWDraw* draw = nullptr;
    if (analytical_aa == AnalyticalAAMode::kCoverage) {
      DEBUG_CHECK(!is_stroke);
      // Coverage AA tiles and fixed-point line coordinates are defined in
      // physical pixels. A save layer records draws in logical coordinates
      // but may render to a scaled texture, so tile in physical space and map
      // the tile quads back to layer space for projection.
      Matrix layer_to_physical = layer->GetLayerPhysicalMatrix(Matrix{});
      Matrix physical_to_layer;
      layer_to_physical.Invert(&physical_to_layer);
      auto* coverage_draw = arena_allocator_->Make<HWDynamicCoveragePathDraw>(
          layer_to_physical * transform, physical_to_layer, path, paint,
          surface_->GetCoverageAAMode() ==
              CoverageAAMode::kConflationCorrection);
      // Coverage draws are not mergeable yet. If OnMergeIfPossible() is
      // implemented, register only the draw retained by HWLayer::AddDraw();
      // otherwise the renderer would also prepare a merged-away draw.
      coverage_aa_renderer_->AddDraw(coverage_draw);
      draw = coverage_draw;
    } else {
      draw = arena_allocator_->Make<HWDynamicPathDraw>(
          transform, path, paint, is_stroke, use_gpu_tessellation);
    }
    draw->SetSampleCount(GetCanvasSampleCount());
    auto bounds = is_stroke ? paint.ComputeFastBounds(path.GetBounds())
                            : path.GetBounds();
    Rect layer_bounds = layer->CalculateLayerSpaceBounds(bounds, transform);
    if (analytical_aa == AnalyticalAAMode::kContour) {
      layer_bounds = layer_bounds.MakeOutset(1.f, 1.f);
    } else if (analytical_aa == AnalyticalAAMode::kCoverage) {
      // Coverage can write to every pixel intersecting the geometry bounds.
      layer_bounds.RoundOut();
    }
    draw->SetLayerSpaceBounds(layer_bounds);
    SetupBlendPlanForDraw(draw, paint,
                          analytical_aa != AnalyticalAAMode::kNone);
    layer->AddDraw(draw);
  };

  auto draw_fill = [&]() {
    Paint work_paint(paint);
    work_paint.SetStyle(Paint::kFill_Style);
    work_paint.SetAntiAlias(analytical_aa != AnalyticalAAMode::kNone);
    Path effect_path;
    const Path* dst = &path;

    if (paint.GetPathEffect() && paint.GetPathEffect()->FilterPath(
                                     &effect_path, path, false, work_paint)) {
      dst = &effect_path;
    }

    add_draw(*dst, work_paint, false);
  };

  auto draw_stroke = [&]() {
    Paint work_paint(paint);
    work_paint.SetStyle(Paint::kStroke_Style);
    work_paint.SetAntiAlias(analytical_aa != AnalyticalAAMode::kNone);
    Path effect_path;
    Path outline;
    const Path* dst = &path;

    if (paint.GetPathEffect() && paint.GetPathEffect()->FilterPath(
                                     &effect_path, path, true, work_paint)) {
      dst = &effect_path;
    }

    if (needs_stroke_outline) {
      // The outline draws as a fill: carry the stroke color's recorded
      // space across, or the plain setter would reinterpret it as sRGB.
      work_paint.SetColor4f(work_paint.GetStrokeColor(),
                            work_paint.GetColorSpace());
      Stroke stroke(work_paint);
      Path quad;
      stroke.QuadPath(*dst, &quad);
      stroke.StrokePath(quad, &outline);
      dst = &outline;
      work_paint.SetStyle(Paint::kFill_Style);
      add_draw(*dst, work_paint, false);
    } else {
      add_draw(*dst, work_paint, true);
    }
  };

  DrawFillStrokeInPaintOrder(paint.GetStyle(), need_fill, need_stroke,
                             draw_fill, draw_stroke);
}

HWCanvas::AnalyticalAAMode HWCanvas::SelectAnalyticalAA(
    const Paint& paint, const Matrix& transform) const {
  if (enable_msaa_ || !paint.IsAntiAlias()) {
    return AnalyticalAAMode::kNone;
  }

  if (surface_->IsCoverageAAEnabled()) {
    if (!transform.HasPersp() && CanUseFragmentMask(paint)) {
      return AnalyticalAAMode::kCoverage;
    }
  } else if (surface_->GetGPUContext()->IsEnableContourAA() &&
             CanUseFragmentMask(paint)) {
    return AnalyticalAAMode::kContour;
  }

  return AnalyticalAAMode::kNone;
}

void HWCanvas::DrawRectInternal(const Rect& rect, const Paint& paint,
                                const Matrix& transform) {
  SKITY_TRACE_EVENT(HWCanvas_DrawRectInternal);
  DEBUG_ASSERT(IsFillWithoutPathEffect(paint));
  if (rect.IsEmpty()) {
    return;
  }

  bool fallback_to_path = transform.HasPersp();

  auto* layer = CurrentLayer();
  const Matrix to_physical = layer->GetLayerPhysicalMatrix(transform);
  Rect physical_rect;
  const bool rect_stays_rect = to_physical.MapRect(&physical_rect, rect);
  const auto analytical_aa = SelectAnalyticalAA(paint, transform);
  if (analytical_aa != AnalyticalAAMode::kNone &&
      (!rect_stays_rect || !IsPixelAligned(physical_rect))) {
    fallback_to_path = true;
  }

  if (fallback_to_path) {
    Path path;
    path.AddRect(rect);
    path.SetConvexityType(Path::ConvexityType::kConvex);
    DrawPathInternal(path, paint, transform);
    return;
  }

  auto* draw = arena_allocator_->Make<HWDynamicRectDraw>(
      transform, rect, paint, layer->GetColorSpace());
  draw->SetSampleCount(GetCanvasSampleCount());
  draw->SetLayerSpaceBounds(physical_rect);
  SetupBlendPlanForDraw(draw, paint);
  if (draw->GetDstReadStrategy() == DstReadStrategy::kNativeBlend) {
    const auto& caps = surface_->GetGPUContext()->GetGPUDevice()->GetCaps();
    draw->SetRequiresNonOverlappingDraws(
        !caps.supports_native_advanced_blend_coherent);
  }
  layer->AddDraw(draw);
}

bool HWCanvas::NeedsFallbackToPathDraw(const RRect& rrect, const Paint& paint,
                                       const Matrix& transform) const {
  if (!surface_->GetGPUContext()->IsEnableSimpleShapePipeline()) {
    return true;
  }

  if (paint.GetPathEffect() != nullptr) {
    return true;
  }

  if (!CanUseFragmentMask(paint)) {
    return true;
  }

  Rect rect = rrect.GetRect();
  rect.Sort();

  if (rect.Width() == 0 || rect.Height() == 0) {
    return true;
  }

  if (paint.GetStyle() != Paint::kFill_Style) {
    if (rect.Width() < paint.GetStrokeWidth() ||
        rect.Height() < paint.GetStrokeWidth()) {
      return true;
    }
  }

  if (transform.HasPersp() || rrect.IsComplex()) {
    return true;
  }

  if (rrect.IsRect() && paint.GetStyle() != Paint::kStroke_Style) {
    return true;
  }

  return false;
}

void HWCanvas::DrawRRectInternal(const RRect& rrect, const Paint& paint,
                                 const Matrix& transform) {
  DEBUG_ASSERT(!rrect.IsRect() || !IsFillWithoutPathEffect(paint));
  if (NeedsFallbackToPathDraw(rrect, paint, transform)) {
    Path path;
    path.AddRRect(rrect);
    path.SetConvexityType(Path::ConvexityType::kConvex);
    DrawPathInternal(path, paint, transform);
    return;
  }

  SKITY_TRACE_EVENT(HWCanvas_DrawRRectInternal);
  DEBUG_CHECK(paint.GetPathEffect() == nullptr);

  bool need_fill = paint.GetStyle() != Paint::kStroke_Style;
  bool need_stroke = paint.GetStyle() != Paint::kFill_Style;

  auto* layer = CurrentLayer();
  auto draw_op_handler = [&](const RRect& rrect, const Paint& paint,
                             bool use_stroke) {
    HWDraw* draw = arena_allocator_->Make<HWDynamicRRectDraw>(
        transform, rrect, paint, layer->GetScale(), layer->GetColorSpace());
    if (draw == nullptr) {
      return;
    }

    draw->SetSampleCount(GetCanvasSampleCount());
    auto bounds = use_stroke ? paint.ComputeFastBounds(rrect.GetBounds())
                             : rrect.GetBounds();
    SetupLayerSpaceBoundsForDraw(draw, bounds, transform);
    SetupBlendPlanForDraw(draw, paint,
                          /*has_fragment_mask=*/true);
    layer->AddDraw(draw);
  };

  auto draw_fill = [&]() {
    Paint work_paint(paint);
    work_paint.SetStyle(Paint::kFill_Style);
    draw_op_handler(rrect, work_paint, false);
  };

  auto draw_stroke = [&]() {
    Paint work_paint(paint);
    work_paint.SetStyle(Paint::kStroke_Style);
    draw_op_handler(rrect, work_paint, true);
  };

  DrawFillStrokeInPaintOrder(paint.GetStyle(), need_fill, need_stroke,
                             draw_fill, draw_stroke);
}

void HWCanvas::OnSave() {
  SKITY_TRACE_EVENT(HWCanvas_OnSave);

  if (CurrentLayer() == nullptr) {
    return;
  }

  CurrentLayer()->GetState()->Save();
}

void HWCanvas::OnDrawImageRect(std::shared_ptr<Image> image, const Rect& src,
                               const Rect& dst, const SamplingOptions& sampling,
                               Paint const* paint) {
  SKITY_TRACE_EVENT(HWCanvas_OnDrawImageRect);

  if (!image || (image->IsTextureBackend() && !image->IsLazy() &&
                 image->GetTexture() == nullptr)) {
    return;
  }

  if (CurrentLayer() == nullptr) {
    return;
  }

  if (src.Width() == 0 || src.Height() == 0 || dst.Width() == 0 ||
      dst.Height() == 0) {
    return;
  }

  Paint work_paint = (paint == nullptr) ? Paint() : *paint;
  work_paint.SetStyle(Paint::kFill_Style);
  Matrix local_matrix =
      Matrix::Translate(dst.Left(), dst.Top()) *
      Matrix::Scale(dst.Width() / src.Width(), dst.Height() / src.Height()) *
      Matrix::Translate(-src.Left(), -src.Top());
  auto shader = Shader::MakeShader(std::move(image), sampling, TileMode::kDecal,
                                   TileMode::kDecal, local_matrix);
  work_paint.SetShader(std::move(shader));

  OnDrawRect(dst, work_paint);
}

void HWCanvas::OnRestore() {
  SKITY_TRACE_EVENT(HWCanvas_OnRestore);

  if (CurrentLayer() == nullptr) {
    return;
  }

  if (layer_stack_.size() > 1 &&
      layer_stack_.back()->GetState()->GetSelfDepth() == 1) {
    layer_stack_.pop_back();
    return;
  }
  CurrentLayer()->Restore();
}

void HWCanvas::OnRestoreToCount(int saveCount) {
  SKITY_TRACE_EVENT(HWCanvas_OnRestoreToCount);

  if (CurrentLayer() == nullptr) {
    return;
  }

  while (layer_stack_.size() > 1) {
    if (saveCount >= layer_stack_.back()->GetState()->GetStartDepth()) {
      break;
    }

    layer_stack_.pop_back();
  }

  // TODO(tt) handle save layer
  CurrentLayer()->RestoreToCount(saveCount);
}

void HWCanvas::OnFlush() {
  SKITY_TRACE_EVENT(HWCanvas_OnFlush);

  if (layer_stack_.empty()) {
    return;
  }
  if (root_layer_->IsValid()) {
    HWRenderTargetCache::Pool pool(
        surface_->GetGPUContext()->GetRenderTargetCache());

    HWDrawContext draw_context;
    draw_context.ctx_scale = ctx_scale_;
    draw_context.stageBuffer = gpu_buffer_;
    draw_context.static_buffer = static_buffer_;
    draw_context.pipelineLib = pipeline_lib_;
    draw_context.gpuContext = surface_->GetGPUContext();
    draw_context.pool = &pool;
    draw_context.mvp = FromGLM(glm::ortho(
        root_layer_->GetBounds().Left(), root_layer_->GetBounds().Right(),
        root_layer_->GetBounds().Bottom(), root_layer_->GetBounds().Top()));
    draw_context.vertex_vector_cache = vertex_vector_cache_.get();
    draw_context.index_vector_cache = index_vector_cache_.get();
    draw_context.total_clip_depth = root_layer_->GetState()->GetDrawDepth() + 1;
    draw_context.arena_allocator = arena_allocator_;
    draw_context.target_space = surface_->GetColorSpace();
    root_layer_->SetScale(Vec2{ctx_scale_, ctx_scale_});
    draw_context.scale = root_layer_->GetScale();

    auto cmd = surface_->GetGPUContext()->GetGPUDevice()->CreateCommandBuffer();

    if (coverage_aa_renderer_) {
      coverage_aa_renderer_->PrepareFrame(&draw_context, cmd.get());
    }

    auto state = root_layer_->Prepare(&draw_context);

    if (cmd == nullptr) {
      // Command-buffer creation fails once the GPU context is unusable (e.g.
      // a lost Vulkan device); drop the frame instead of dereferencing null.
      LOGE(
          "HWCanvas::OnFlush: failed to create GPU command buffer, discarding "
          "frame");
    } else if (state & HWDrawState::kDrawStateError) {
      LOGE(
          "HWCanvas::OnFlush: GPU resource allocation failed, discarding "
          "frame");
    } else {
      // currently root layer must contain stencil attachment
      root_layer_->GenerateCommand(&draw_context, state);

      UploadMesh(cmd.get());

      cmd->HoldResource(gpu_buffer_->GetGPUBufferOwner());
      cmd->HoldResource(gpu_buffer_->GetGPUIndexBufferOwner());
      cmd->HoldResource(static_buffer_->GetGPUBufferOwner());
      cmd->HoldResource(static_buffer_->GetGPUIndexBufferOwner());

      root_layer_->Draw(nullptr, cmd.get());

      cmd->Submit(surface_->GetSubmitInfo());
    }
  }

  check_initial_clear_ = false;
  layer_stack_.clear();
}

uint32_t HWCanvas::GetCanvasSampleCount() {
  if (!enable_msaa_) {
    return 1;
  }

  return surface_->GetSampleCount();
}

void HWCanvas::UploadMesh(GPUCommandBuffer* command_buffer) {
  SKITY_TRACE_EVENT(HWCanvas_UploadMesh);
  gpu_buffer_->Flush(command_buffer);
  static_buffer_->Flush(command_buffer);
}

HWLayer* HWCanvas::CurrentLayer() {
  if (layer_stack_.empty()) {
    return nullptr;
  }

  return layer_stack_.back();
}

HWLayer* HWCanvas::GenLayer(const Paint& paint, Rect layer_bounds,
                            const Matrix& local_to_layer) {
  SKITY_TRACE_EVENT(HWCanvas_GenLayer);
  const Rect content_bounds = layer_bounds;
  Rect clip_bounds = CurrentLayer()->GetState()->CurrentClipBounds();
  auto state = CurrentLayer()->GetState();

  Matrix world_matrix = GetCanvasState()->GetTotalMatrix();

  auto layer_matrix = CurrentLayer()->GetLayerPhysicalMatrix(local_to_layer);
  Rect transformed_bounds;
  layer_matrix.MapRect(&transformed_bounds, layer_bounds);
  if (!transformed_bounds.Intersect(clip_bounds)) {
    transformed_bounds.SetEmpty();
  }

  // In some cases, our layer size needs to exceed clip bounds, such as this
  // scene: the drawing content is not on the layer, but the edge blur effect
  // needs to be drawn to the layer. Therefore, if the image filter or mask
  // filter exists, we do not adjust the layer bounds.
  if (paint.GetImageFilter() == nullptr && paint.GetMaskFilter() == nullptr) {
    Matrix layer_matrix_invert{};
    Rect new_layer_bounds;
    // MapRect projects points from z = 0, so invert that same plane.
    if (layer_matrix.InvertZ0Plane(&layer_matrix_invert)) {
      layer_matrix_invert.MapRect(&new_layer_bounds, transformed_bounds);
      if (!layer_bounds.Intersect(new_layer_bounds)) {
        layer_bounds.SetEmpty();
      }
    }
  }

  Vec2 scale;
  if (world_matrix.HasPersp()) {
    Vec2 src_layer_bounds_pts[4] = {
        {layer_bounds.Left(), layer_bounds.Top()},
        {layer_bounds.Right(), layer_bounds.Top()},
        {layer_bounds.Right(), layer_bounds.Bottom()},
        {layer_bounds.Left(), layer_bounds.Bottom()},
    };
    Vec2 dst_layer_bounds_pts[4];
    world_matrix.MapPoints(dst_layer_bounds_pts, src_layer_bounds_pts, 4);
    auto top_edge_length_squared =
        (dst_layer_bounds_pts[1] - dst_layer_bounds_pts[0]).LengthSquared();
    auto bottom_edge_length_squared =
        (dst_layer_bounds_pts[2] - dst_layer_bounds_pts[3]).LengthSquared();
    auto left_edge_length_squared =
        (dst_layer_bounds_pts[3] - dst_layer_bounds_pts[0]).LengthSquared();
    auto right_edge_length_squared =
        (dst_layer_bounds_pts[2] - dst_layer_bounds_pts[1]).LengthSquared();

    float sx = layer_bounds.Width() > 0
                   ? std::sqrt(std::max(top_edge_length_squared,
                                        bottom_edge_length_squared)) /
                         layer_bounds.Width()
                   : 1.f;
    float sy = layer_bounds.Height() > 0
                   ? std::sqrt(std::max(left_edge_length_squared,
                                        right_edge_length_squared)) /
                         layer_bounds.Height()
                   : 1.f;
    scale = {sx * ctx_scale_, sy * ctx_scale_};
  } else {
    float sx = Vec2{world_matrix.GetScaleX(), world_matrix.GetSkewY()}.Length();
    float sy = Vec2{world_matrix.GetSkewX(), world_matrix.GetScaleY()}.Length();
    scale = {sx * ctx_scale_, sy * ctx_scale_};
  }

  float width_f = layer_bounds.Width() * scale.x;
  float height_f = layer_bounds.Height() * scale.y;
  std::optional<Matrix> aligned_raster_matrix;

  // Keep ordinary axis-aligned layers on their parent's pixel grid. Rounding
  // only the texture size stretches fractional bounds and changes the scale
  // and subpixel phase used to rasterize text inside the layer.
  if (paint.GetImageFilter() == nullptr && paint.GetMaskFilter() == nullptr &&
      paint.GetColorFilter() == nullptr &&
      layer_matrix.OnlyScaleAndTranslate() && layer_matrix.IsFinite() &&
      layer_matrix.GetScaleX() != 0.f && layer_matrix.GetScaleY() != 0.f &&
      !transformed_bounds.IsEmpty()) {
    Matrix inverse;
    if (layer_matrix.InvertZ0Plane(&inverse)) {
      auto aligned_bounds =
          Rect::MakeLTRB(std::floor(transformed_bounds.Left()),
                         std::floor(transformed_bounds.Top()),
                         std::ceil(transformed_bounds.Right()),
                         std::ceil(transformed_bounds.Bottom()));
      inverse.MapRect(&layer_bounds, aligned_bounds);
      transformed_bounds = aligned_bounds;
      width_f = aligned_bounds.Width();
      height_f = aligned_bounds.Height();
      const float sx = layer_matrix.GetScaleX();
      const float sy = layer_matrix.GetScaleY();
      scale = {std::abs(sx), std::abs(sy)};
      // Rasterize the child in its local orientation. The layer back draw
      // already applies any reflection in the parent's transform.
      const float origin_x =
          sx > 0.f ? aligned_bounds.Left() : aligned_bounds.Right();
      const float origin_y =
          sy > 0.f ? aligned_bounds.Top() : aligned_bounds.Bottom();
      aligned_raster_matrix =
          Matrix::Scale(sx > 0.f ? 1.f : -1.f, sy > 0.f ? 1.f : -1.f) *
          Matrix::Translate(-origin_x, -origin_y) * layer_matrix;
    }
  }

  // check if size is inf or nan
  if (std::isinf(width_f) || std::isnan(width_f) || std::isinf(height_f) ||
      std::isnan(height_f)) {
    return nullptr;
  }

  uint32_t width = std::abs(std::round(width_f));
  uint32_t height = std::abs(std::round(height_f));

  if (width == 0 || height == 0) {
    return nullptr;
  }

  auto max_texture_size =
      surface_->GetGPUContext()->GetGPUDevice()->GetMaxTextureSize();

  if (width > max_texture_size || height > max_texture_size) {
    // will generate GPU validation if the layer size exceeds the maximum
    // texture size
    return nullptr;
  }

  HWSubLayer* layer = nullptr;

  auto hw_filter = HWFilters::ConvertPaintToHWFilter(paint, scale);
  if (hw_filter) {
    layer = arena_allocator_->Make<HWFilterLayer>(
        local_to_layer, state->GetCurrentDepth() + 1, layer_bounds, width,
        height, hw_filter);
  } else {
    layer = arena_allocator_->Make<HWSubLayer>(local_to_layer,
                                               state->GetCurrentDepth() + 1,
                                               layer_bounds, width, height);
  }
  if (aligned_raster_matrix) {
    layer->SetRasterMatrix(*aligned_raster_matrix);
    layer->SetContentBounds(content_bounds);
  }
  layer->SetArenaAllocator(arena_allocator_);
  layer->SetColorFormat(surface_->GetGPUFormat());
  // Offscreen layers inherit the surface's color space (the working space);
  // per-layer space overrides are a future extension.
  layer->SetColorSpace(surface_->GetColorSpace());
  layer->SetAlpha(paint.GetAlphaF());

  if (surface_->GetGPUContext()->GetGPUDevice()->CanUseMSAA()) {
    layer->SetSampleCount(GetCanvasSampleCount());
  }
  layer->SetWorldMatrix(world_matrix);
  layer->SetScale(scale);
  layer->SetLayerSpaceBounds(transformed_bounds);
  layer->SetEnableMergingDrawCall(
      surface_->GetGPUContext()->IsEnableMergingDrawCall());
  SetupBlendPlanForDraw(layer, paint);
  layer->SetRTOrigin(
      ResolveLayerRTOrigin(surface_->GetGPUContext()->GetBackendType()));

  return layer;
}

bool HWCanvas::NeesOffScreenLayer(const Paint& paint) const {
  if (paint.GetImageFilter() != nullptr) {
    return true;
  }

  if (paint.GetMaskFilter() != nullptr) {
    return true;
  }

  if (paint.GetColorFilter() != nullptr) {
    // Color Filter can be handled by dynamic generated WGSL shader
    // So don't need offscreen layer
    return false;
  }

  return false;
}

void HWCanvas::SetupBlendPlanForDraw(HWDraw* draw, const Paint& paint,
                                     bool has_fragment_mask) {
  const auto& caps = surface_->GetGPUContext()->GetGPUDevice()->GetCaps();
  const bool source_is_opaque = has_fragment_mask && IsPaintSourceOpaque(paint);
  auto plan = ResolveHWBlendPlan(paint.GetBlendMode(), has_fragment_mask,
                                 source_is_opaque, caps,
                                 CurrentLayer()->SupportsTextureCopyDstRead());
  DEBUG_CHECK(plan.has_value());
  draw->SetBlendPlan(*plan);
}

bool HWCanvas::CanUseFragmentMask(const Paint& paint) const {
  DEBUG_CHECK(!layer_stack_.empty());

  const auto& caps = surface_->GetGPUContext()->GetGPUDevice()->GetCaps();
  auto supports_style = [&](Paint::Style style) {
    Paint work_paint(paint);
    work_paint.SetStyle(style);
    return ResolveHWBlendPlan(paint.GetBlendMode(), /*has_fragment_mask=*/true,
                              IsPaintSourceOpaque(work_paint), caps,
                              layer_stack_.back()->SupportsTextureCopyDstRead())
        .has_value();
  };

  bool result = true;
  if (paint.GetStyle() != Paint::kFill_Style) {
    result = result && supports_style(Paint::kStroke_Style);
  }
  if (paint.GetStyle() != Paint::kStroke_Style) {
    result = result && supports_style(Paint::kFill_Style);
  }
  return result;
}

}  // namespace skity
