// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/text/atlas_glyph_run.hpp"

#include "src/render/hw/draw/hw_dynamic_text_draw.hpp"
#include "src/render/hw/draw/wgx_utils.hpp"
#include "src/tracing.hpp"

namespace skity {

void AtlasGlyphBatchBuilder::Append(const GlyphRegion& region,
                                    GlyphFormat format, const Rect& bounds) {
  if (region.loc.z <= 0 || region.loc.w <= 0 || bounds.IsEmpty() ||
      !bounds.IsFinite()) {
    return;
  }

  const uint32_t group_size = atlas_.GetConfig().max_num_bitmap_per_atlas;
  const uint32_t group_index = region.index_in_group / group_size;
  const uint32_t bitmap_index = region.index_in_group % group_size;
  const bool same_group =
      !batches_.empty() && batches_.back().group_index == group_index;
  if (arena_) {
    const uint64_t tile_bit = uint64_t{1} << bitmap_index;
    if (!same_group || (last_batch_pinned_tiles_ & tile_bit) == 0) {
      if (!atlas_.PinTile(region.index_in_group, *arena_)) {
        return;
      }
      last_batch_pinned_tiles_ =
          same_group ? (last_batch_pinned_tiles_ | tile_bit) : tile_bit;
    }
  }
  if (!same_group || batches_.back().format != format) {
    batches_.push_back({group_index, format, {}});
  }

  const Vec2 uv_lt =
      atlas_.CalculateUV(bitmap_index, region.loc.x, region.loc.y);
  const Vec2 uv_rb = atlas_.CalculateUV(
      bitmap_index, region.loc.x + region.loc.z, region.loc.y + region.loc.w);
  auto& batch = batches_.back();
  batch.used_texture_mask |=
      1u << (bitmap_index / atlas_.GetConfig().max_num_bitmap_per_texture);
  batch.quads.emplace_back(
      Vec4{bounds.Left(), bounds.Top(), bounds.Right(), bounds.Bottom()}, uv_lt,
      uv_rb);
  batch.bounds.Join(bounds);
}

AtlasGlyphRun::AtlasGlyphRun(Atlas& atlas, AtlasGlyphBatch batch, Paint paint,
                             bool is_stroke, TextAtlasEffect effect)
    : atlas_(atlas),
      batch_(std::move(batch)),
      paint_(std::move(paint)),
      is_stroke_(is_stroke),
      effect_(effect) {}

void AtlasGlyphRun::Record(const GlyphDrawContext& context,
                           GlyphDrawTarget& target) const {
  RecordChecked(context, target);
}

bool AtlasGlyphRun::RecordChecked(const GlyphDrawContext& context,
                                  GlyphDrawTarget& target) const {
  SKITY_TRACE_EVENT(AtlasGlyphRun_Record);
  const auto params = GetDrawParams(context);
  return params && RecordAtlasBatch(atlas_, batch_, paint_, is_stroke_, effect_,
                                    *params, context, target);
}

bool RecordAtlasBatch(Atlas& atlas, const AtlasGlyphBatch& batch,
                      const Paint& paint, bool is_stroke,
                      TextAtlasEffect effect,
                      const AtlasGlyphDrawParams& params,
                      const GlyphDrawContext& context,
                      GlyphDrawTarget& target) {
  if (batch.quads.empty()) {
    return false;
  }

  if (context.defer_atlas_uploads) {
    if (!atlas.PrepareForDraw(batch.group_index, context.arena)) {
      return false;
    }
  } else if (!atlas.UploadAtlas(batch.group_index)) {
    return false;
  }
  const auto& textures = atlas.GetGPUTexture(batch.group_index);
  if (!textures[0]) {
    return false;
  }
  for (size_t i = 0; i < textures.size(); ++i) {
    if ((batch.used_texture_mask & (1u << i)) && !textures[i]) {
      return false;
    }
  }
  const auto& sampler = atlas.GetGPUSampler(batch.group_index, params.filter);
  if (!sampler) {
    return false;
  }

  const bool direct =
      batch.direct_a8 && paint.GetStyle() == Paint::kFill_Style &&
      paint.GetBlendMode() == BlendMode::kSrcOver && !paint.GetShader() &&
      !paint.GetColorFilter() && !paint.GetImageFilter() &&
      !paint.GetMaskFilter() && !paint.GetPathEffect();
  if (direct) {
    // A fill-only draw already selects its source color and color space.
    if (target.TryAppendDirect(
            {params, batch.quads, paint, textures, sampler})) {
      return true;
    }
  }

  Paint draw_paint = paint;
  if (effect != TextAtlasEffect::kSDFCoverage) {
    const auto color =
        is_stroke ? paint.GetStrokeColor() : paint.GetFillColor();
    // The copied color carries its recorded space with it: every setter
    // states the space explicitly.
    draw_paint.SetColor4f(Color4f{color.x, color.y, color.z, color.w},
                          paint.GetColorSpace());
  }
  const bool has_coverage = effect == TextAtlasEffect::kA8Coverage ||
                            effect == TextAtlasEffect::kSDFCoverage;
  std::optional<Matrix> layer_to_local;
  if (has_coverage && paint.GetShader()) {
    Matrix inverse;
    params.local_to_layer.InvertZ0Plane(&inverse);
    layer_to_local = inverse;
  }

  // Only a new draw takes a copy of the bindings, moved into its geometry.
  auto* draw = context.arena.Make<HWDynamicTextDraw>(
      params.draw_transform, params.quad_transform, batch.quads, draw_paint,
      textures, sampler, effect, is_stroke, layer_to_local);
  draw->SetDirectAppendEnabled(direct);
  target.SubmitAtlas({draw, paint.ComputeFastBounds(params.layer_bounds),
                      paint.GetBlendMode(), has_coverage,
                      has_coverage && IsPaintSourceOpaque(paint)});
  return true;
}

TextAtlasEffect MaskAtlasEffect(GlyphFormat format) {
  switch (format) {
    case GlyphFormat::A8:
      return TextAtlasEffect::kA8Coverage;
    case GlyphFormat::BGRA32:
      return TextAtlasEffect::kColorSwizzleRB;
    default:
      return TextAtlasEffect::kColor;
  }
}

}  // namespace skity
