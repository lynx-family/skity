// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_TEXT_ATLAS_GLYPH_RUN_HPP
#define SRC_RENDER_TEXT_ATLAS_GLYPH_RUN_HPP

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "src/render/hw/draw/geometry/wgsl_text_geometry.hpp"
#include "src/render/text/atlas/atlas_manager.hpp"
#include "src/render/text/glyph_run.hpp"

namespace skity {

// Quads and bounds share the coordinate space chosen by the raster strategy.
// Reusing locations after a flush requires generation validation and new pins.
struct AtlasGlyphBatch {
  uint32_t group_index;
  GlyphFormat format;
  std::vector<GlyphRect> quads;
  Rect bounds = Rect::MakeEmpty();
  uint8_t used_texture_mask = 0;
  bool direct_a8 = false;
};

// Only adjacent glyphs with compatible bindings may share a batch. A repeated
// group later in the input starts a new batch, preserving compositing order.
class AtlasGlyphBatchBuilder {
 public:
  explicit AtlasGlyphBatchBuilder(Atlas& atlas, ArenaAllocator* arena = nullptr)
      : atlas_(atlas), arena_(arena) {}

  void Append(const GlyphRegion& region, GlyphFormat format,
              const Rect& bounds);

  uint64_t LastBatchTiles() const { return last_batch_pinned_tiles_; }

  std::vector<AtlasGlyphBatch> TakeBatches() {
    last_batch_pinned_tiles_ = 0;
    return std::move(batches_);
  }

 private:
  Atlas& atlas_;
  ArenaAllocator* arena_;
  std::vector<AtlasGlyphBatch> batches_;
  uint64_t last_batch_pinned_tiles_ = 0;
};

// CPU quad mapping and GPU vertex mapping are separate: mapping a quad to an
// axis-aligned rectangle is not equivalent to transforming its four vertices.
struct AtlasGlyphDrawParams {
  Matrix draw_transform;
  Matrix quad_transform;
  Matrix local_to_layer;
  Rect layer_bounds;
  GPUFilterMode filter = GPUFilterMode::kLinear;
};

// The target may consume this view synchronously, never retain it.
struct DirectGlyphDraw {
  const AtlasGlyphDrawParams& params;
  const std::vector<GlyphRect>& quads;
  const Paint& paint;
  const TextGeometryData::BatchedTexture& textures;
  const std::shared_ptr<GPUSampler>& sampler;
};

class AtlasGlyphRun : public GlyphSubRun {
 public:
  void Record(const GlyphDrawContext& context,
              GlyphDrawTarget& target) const final;
  bool RecordChecked(const GlyphDrawContext& context,
                     GlyphDrawTarget& target) const;
  AtlasGlyphBatch TakeBatch() && { return std::move(batch_); }

 protected:
  AtlasGlyphRun(Atlas& atlas, AtlasGlyphBatch batch, Paint paint,
                bool is_stroke, TextAtlasEffect effect);

  const Rect& GeometryBounds() const { return batch_.bounds; }

  virtual std::optional<AtlasGlyphDrawParams> GetDrawParams(
      const GlyphDrawContext& context) const = 0;

 private:
  Atlas& atlas_;
  AtlasGlyphBatch batch_;
  const Paint paint_;
  const bool is_stroke_;
  const TextAtlasEffect effect_;
};

// Borrows geometry for this call only. A submitted draw owns its instances.
bool RecordAtlasBatch(Atlas& atlas, const AtlasGlyphBatch& batch,
                      const Paint& paint, bool is_stroke,
                      TextAtlasEffect effect,
                      const AtlasGlyphDrawParams& params,
                      const GlyphDrawContext& context, GlyphDrawTarget& target);

TextAtlasEffect MaskAtlasEffect(GlyphFormat format);

}  // namespace skity

#endif  // SRC_RENDER_TEXT_ATLAS_GLYPH_RUN_HPP
