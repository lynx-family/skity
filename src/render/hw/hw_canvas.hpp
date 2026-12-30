// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_HW_HW_CANVAS_HPP
#define SRC_RENDER_HW_HW_CANVAS_HPP

#include <map>
#include <memory>
#include <skity/geometry/point.hpp>
#include <skity/render/canvas.hpp>
#include <skity/text/text_run.hpp>
#include <string>
#include <vector>

#include "src/render/hw/hw_pipeline_lib.hpp"
#include "src/render/hw/hw_stage_buffer.hpp"
#include "src/render/hw/hw_static_buffer.hpp"
#include "src/render/hw/layer/hw_root_layer.hpp"
#include "src/render/shape.hpp"
#include "src/render/text/glyph_run.hpp"
#include "src/utils/arena_allocator.hpp"
#include "src/utils/vector_cache.hpp"

namespace skity {

class GPUSurfaceImpl;
class GPUCommandBuffer;
class CoverageAARenderer;

/**
 * @class HWCanvas
 *  Base class for all hardware canvas implementation, use MSAA for anti-alias
 */
class HWCanvas : public Canvas, private GlyphDrawTarget {
 public:
  explicit HWCanvas(GPUSurfaceImpl* surface);

  ~HWCanvas() override;

  void BeginNewFrame(HWRootLayer* root_layer);

 protected:
  void OnDrawLine(float x0, float y0, float x1, float y1,
                  Paint const& paint) override;

  void OnDrawRect(Rect const& rect, Paint const& paint) override;

  void OnDrawRRect(RRect const& rrect, Paint const& paint) override;

  void OnClipRect(const Rect& rect, ClipOp op) override;

  void OnClipPath(const Path& path, ClipOp op) override;

  void OnDrawPath(const Path& path, const Paint& paint) override;

  void OnDrawPaint(const Paint& paint) override;

  void OnSaveLayer(const Rect& bounds, const Paint& paint) override;

  void OnDrawBlob(const std::shared_ptr<TextBlob>& blob, float x, float y,
                  const Paint& paint) override;
  void OnDrawBlob(const TextBlob* blob, float x, float y,
                  Paint const& paint) override;

  void OnDrawImageRect(std::shared_ptr<Image> image, const Rect& src,
                       const Rect& dst, const SamplingOptions& sampling,
                       Paint const* paint) override;

  void OnDrawGlyphs(uint32_t count, const GlyphID* glyphs,
                    const float* position_x, const float* position_y,
                    const Font& font, const Paint& paint) override;

  void OnSave() override;

  void OnRestore() override;

  void OnRestoreToCount(int saveCount) override;

  void OnFlush() override;

  uint32_t OnGetWidth() const override;

  uint32_t OnGetHeight() const override;

 private:
  enum class AnalyticalAAMode {
    kNone,
    kContour,
    kCoverage,
  };

  void Init();

  uint32_t GetCanvasSampleCount();

  void UploadMesh(GPUCommandBuffer* command_buffer);

  HWLayer* CurrentLayer();

  HWLayer* GenLayer(const Paint& paint, Rect layer_bounds,
                    const Matrix& local_to_layer);

  bool GetGlyphTransforms(const Matrix& transform, Matrix* glyph_transform,
                          Matrix* glyph_to_layer);
  template <typename VisitRuns>
  bool TryDrawBlurredText(const Paint& paint, VisitRuns visit_runs);
  void DrawBlobWithPaint(const TextBlob& blob, float x, float y,
                         const Paint& paint);
  void DrawGlyphsInternal(const GlyphRunInput& input, const Paint& paint,
                          const Matrix& transform);

  bool TryPromoteInitialClear(const Paint& paint, const Rect* rect = nullptr);

  bool TryAppendDirect(const DirectGlyphDraw& draw) override;

  void SubmitAtlas(const GlyphAtlasDraw& operation) override;

  void SubmitPath(const Path& path, const Paint& paint,
                  const Matrix& local_to_layer) override;

  void SubmitDrawable(const GlyphDrawable& drawable, const Paint& paint,
                      const Matrix& glyph_to_local,
                      const Matrix& local_to_layer) override;

  void DrawShape(const Shape& shape, const Paint& paint, bool is_local = true);

  bool TryDrawBlurredRRect(const Shape& shape, const Paint& paint);

  void DrawRectShape(const Rect& rect, const Paint& paint,
                     bool is_local = true);

  void DrawRectInternal(const Rect& rect, const Paint& paint,
                        const Matrix& transform);

  void DrawPathInternal(const Path& path, const Paint& paint,
                        const Matrix& transform);

  AnalyticalAAMode SelectAnalyticalAA(const Paint& paint,
                                      const Matrix& transform) const;

  void DrawRRectInternal(const RRect& rrect, const Paint& paint,
                         const Matrix& transform);

  const Matrix& CurrentMatrix() const {
    return GetCanvasState()->CurrentLayerMatrix();
  }

  void SetupLayerSpaceBoundsForDraw(HWDraw* draw, Rect bounds,
                                    const Matrix& local_to_layer) {
    draw->SetLayerSpaceBounds(
        CurrentLayer()->CalculateLayerSpaceBounds(bounds, local_to_layer));
  }

  void SetupBlendPlanForDraw(HWDraw* draw, const Paint& paint,
                             bool has_fragment_mask = false);

  bool CanUseFragmentMask(const Paint& paint) const;

  bool NeesOffScreenLayer(const Paint& paint) const;

  bool NeedsFallbackToPathDraw(const RRect& rrect, const Paint& paint,
                               const Matrix& transform) const;

 private:
  GPUSurfaceImpl* surface_ = nullptr;
  float ctx_scale_ = 1.f;
  bool enable_msaa_ = false;
  bool check_initial_clear_ = false;
  HWStageBuffer* gpu_buffer_ = {};

  HWPipelineLib* pipeline_lib_ = {};
  std::unique_ptr<VectorCache<float>> vertex_vector_cache_;
  std::unique_ptr<VectorCache<uint32_t>> index_vector_cache_;
  HWRootLayer* root_layer_;

  ArrayList<HWLayer*, 8> layer_stack_ = {};
  ArenaAllocator* arena_allocator_ = {};
  HWStaticBuffer* static_buffer_ = {};
  std::unique_ptr<CoverageAARenderer> coverage_aa_renderer_;
};

}  // namespace skity

#endif  // SRC_RENDER_HW_HW_CANVAS_HPP
