// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/draw/hw_dynamic_text_draw.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

#include "src/logging.hpp"
#include "src/render/hw/draw/step/color_step.hpp"
#include "src/render/hw/draw/wgx_utils.hpp"
#include "src/render/text/atlas_glyph_run.hpp"

namespace skity {
namespace {

void AppendColorSpan(TextGeometryData& data, TextGeometryData::ColorSpan span) {
  if (span.count == 0) {
    return;
  }
  auto& last = data.additional_spans.empty() ? data.first_span
                                             : data.additional_spans.back();
  // A no-op transform preserves the exact RGBA bits, including signed zero.
  if (last.count == 0) {
    last = std::move(span);
  } else if (std::memcmp(&last.color, &span.color, sizeof(Color4f)) == 0 &&
             ColorSpaceEquals(last.space, span.space)) {
    last.count += span.count;
  } else {
    data.additional_spans.push_back(std::move(span));
  }
}

void AppendGlyphs(TextGeometryData& data, const AtlasGlyphBatch& batch,
                  const Matrix& glyph_transform, const Paint& paint) {
  data.used_texture_mask |= batch.used_texture_mask;
  const auto& glyph_rects = batch.quads;
  auto& quads = data.quads;
  if (glyph_transform.IsIdentity()) {
    quads.insert(quads.end(), glyph_rects.begin(), glyph_rects.end());
  } else {
    const auto required = quads.size() + glyph_rects.size();
    if (required > quads.capacity()) {
      quads.reserve(std::max(required, 2 * quads.capacity()));
    }
    for (const auto& glyph_rect : glyph_rects) {
      const Rect rect = glyph_transform.MapRect(glyph_rect.GetBounds());
      quads.emplace_back(
          Vec4{rect.Left(), rect.Top(), rect.Right(), rect.Bottom()},
          glyph_rect.texture_coord_tl, glyph_rect.texture_coord_br);
    }
  }
  AppendColorSpan(
      data, {glyph_rects.size(), paint.GetColor4f(), paint.GetColorSpace()});
}

}  // namespace

HWDynamicTextDraw::HWDynamicTextDraw(Matrix draw_transform,
                                     const Matrix& glyph_transform,
                                     const AtlasGlyphBatch& batch,
                                     const Paint& paint,
                                     TextGeometryData::BatchedTexture textures,
                                     std::shared_ptr<GPUSampler> sampler,
                                     TextAtlasEffect effect, bool is_stroke,
                                     std::optional<Matrix> layer_to_local)
    : HWDynamicDraw(std::move(draw_transform)),
      geometry_data_{std::move(textures), std::move(sampler), effect,
                     std::move(layer_to_local)},
      first_paint_(paint),
      shader_local_matrix_(
          paint.GetShader() ? paint.GetShader()->GetLocalMatrix() : Matrix{}),
      is_stroke_(is_stroke) {
  AppendGlyphs(geometry_data_, batch, glyph_transform, paint);
}

void HWDynamicTextDraw::OnGenerateDrawStep(ArrayList<HWDrawStep*, 2>& steps,
                                           HWDrawContext* context) {
  if (geometry_data_.quads.empty()) {
    return;
  }

  auto* arena = context->arena_allocator;
  Paint paint = first_paint_;
  const bool color_atlas =
      geometry_data_.effect == TextAtlasEffect::kColor ||
      geometry_data_.effect == TextAtlasEffect::kColorSwizzleRB;
  if (color_atlas) {
    // Color glyphs provide their own source color, ignoring the paint shader.
    paint.SetShader(nullptr);
  }
  auto* fragment =
      GenShadingFragment(context, paint, is_stroke_,
                         /*has_color=*/false, &shader_local_matrix_);
  ConfigureShadingFragment(context, paint, GetBlendPlan(), fragment);

  auto* geometry = arena->Make<WGSLTextGeometry>(geometry_data_);
  steps.emplace_back(
      arena->Make<ColorStep>(geometry, fragment, CoverageType::kNone));
}

Matrix HWDynamicTextDraw::CalcTransform(const Matrix& canvas_transform,
                                        const Matrix& text_transform) {
  // Only support linear text transforms for now
  if (canvas_transform.GetScaleX() == text_transform.GetScaleX() &&
      canvas_transform.GetScaleY() == text_transform.GetScaleY() &&
      canvas_transform.GetSkewX() == text_transform.GetSkewX() &&
      canvas_transform.GetSkewY() == text_transform.GetSkewY()) {
    const Vec2 origin{0, 0};
    Vec2 dst_canvas{0, 0};
    Vec2 dst_text{0, 0};
    canvas_transform.MapPoints(&dst_canvas, &origin, 1);
    text_transform.MapPoints(&dst_text, &origin, 1);
    return Matrix::Translate(dst_text.x - dst_canvas.x,
                             dst_text.y - dst_canvas.y);
  }

  // TODO(jingle) Add debug check to detect general transforms
  DEBUG_CHECK(false);
  return Matrix{};
}

bool HWDynamicTextDraw::CanMergeText(
    const Matrix& transform, TextAtlasEffect effect,
    const TextGeometryData::BatchedTexture& textures,
    const std::shared_ptr<GPUSampler>& sampler,
    const std::optional<Matrix>& layer_to_local, const Paint& other) const {
  const auto& data = geometry_data_;
  if (GetTransform() != transform || data.effect != effect ||
      data.sampler != sampler || data.textures != textures ||
      data.layer_to_local != layer_to_local) {
    return false;
  }

  const auto& paint = first_paint_;
  const bool color_atlas = effect == TextAtlasEffect::kColor ||
                           effect == TextAtlasEffect::kColorSwizzleRB;
  return (color_atlas || (!paint.GetShader() && !other.GetShader())) &&
         paint.GetColorFilter() == other.GetColorFilter();
}

bool HWDynamicTextDraw::TryAppendDirect(const DirectGlyphDraw& draw) {
  if (!direct_append_ ||
      !CanMergeText(draw.params.draw_transform, TextAtlasEffect::kA8Coverage,
                    draw.textures, draw.sampler, std::nullopt, draw.paint)) {
    return false;
  }
  AppendGlyphs(geometry_data_, draw.batch, draw.params.quad_transform,
               draw.paint);
  return true;
}

bool HWDynamicTextDraw::OnMergeIfPossible(HWDraw* draw) {
  auto other = static_cast<HWDynamicTextDraw*>(draw);
  auto& data = geometry_data_;
  auto& other_data = other->geometry_data_;
  if (!CanMergeText(other->GetTransform(), other_data.effect,
                    other_data.textures, other_data.sampler,
                    other_data.layer_to_local, other->first_paint_)) {
    return false;
  }

  data.used_texture_mask |= other_data.used_texture_mask;
  data.quads.insert(data.quads.end(), other_data.quads.begin(),
                    other_data.quads.end());
  AppendColorSpan(data, std::move(other_data.first_span));
  for (auto& span : other_data.additional_spans) {
    AppendColorSpan(data, std::move(span));
  }
  return true;
}

Matrix HWDynamicTextDraw::CalcSDFTransform(const Matrix& transform,
                                           const float scale) {
  return transform * Matrix::Scale(1.f / scale, 1.f / scale);
}

}  // namespace skity
