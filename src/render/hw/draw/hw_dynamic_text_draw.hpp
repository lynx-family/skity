// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_HW_DRAW_HW_DYNAMIC_TEXT_DRAW_HPP
#define SRC_RENDER_HW_DRAW_HW_DYNAMIC_TEXT_DRAW_HPP

#include <optional>
#include <skity/graphic/paint.hpp>
#include <vector>

#include "src/render/hw/draw/geometry/wgsl_text_geometry.hpp"
#include "src/render/hw/draw/hw_dynamic_draw.hpp"

namespace skity {

struct DirectGlyphDraw;

class HWDynamicTextDraw : public HWDynamicDraw {
 public:
  HWDynamicTextDraw(Matrix draw_transform, const Matrix& glyph_transform,
                    const std::vector<GlyphRect>& glyph_rects,
                    const Paint& paint,
                    TextGeometryData::BatchedTexture textures,
                    std::shared_ptr<GPUSampler> sampler, TextAtlasEffect effect,
                    bool is_stroke,
                    std::optional<Matrix> layer_to_local = std::nullopt);

  ~HWDynamicTextDraw() override = default;

  HWDrawType GetDrawType() const override { return HWDrawType::kText; }

  bool OnMergeIfPossible(HWDraw* draw) override;
  void SetDirectAppendEnabled(bool enabled) { direct_append_ = enabled; }
  bool TryAppendDirect(const DirectGlyphDraw& draw);

  static Matrix CalcTransform(const Matrix& canvas_transform,
                              const Matrix& text_transform);

  static Matrix CalcSDFTransform(const Matrix& transform, const float scale);

 protected:
  void OnGenerateDrawStep(ArrayList<HWDrawStep*, 2>& steps,
                          HWDrawContext* context) override;

 private:
  bool CanMergeText(const Matrix& transform, TextAtlasEffect effect,
                    const TextGeometryData::BatchedTexture& textures,
                    const std::shared_ptr<GPUSampler>& sampler,
                    const std::optional<Matrix>& layer_to_local,
                    const Paint& paint) const;

  TextGeometryData geometry_data_;
  Paint first_paint_;
  // Paint copies share a mutable Shader; preserve its matrix at draw recording.
  Matrix shader_local_matrix_;
  bool is_stroke_;
  bool direct_append_ = false;
};

}  // namespace skity

#endif  // SRC_RENDER_HW_DRAW_HW_DYNAMIC_TEXT_DRAW_HPP
