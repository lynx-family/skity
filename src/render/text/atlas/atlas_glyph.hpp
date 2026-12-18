// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_TEXT_ATLAS_ATLAS_GLYPH_HPP
#define SRC_RENDER_TEXT_ATLAS_ATLAS_GLYPH_HPP

#include <cstring>
#include <glm/glm.hpp>
#include <memory>
#include <skity/text/glyph.hpp>
#include <skity/text/typeface.hpp>

#include "src/base/hash.hpp"
#include "src/text/packed_glyph_id.hpp"
#include "src/text/scaler_context_desc.hpp"

namespace skity {

constexpr auto Atlas_Padding = 2;
constexpr glm::ivec4 INVALID_LOC = glm::ivec4{-1, -1, 0, 0};

struct AtlasConfig {
  explicit AtlasConfig(AtlasFormat format, bool enable_larger_atlas) {
    // Each texture holds 4 or 16 tiles. The format determines the tile size.
    max_num_bitmap_per_texture = enable_larger_atlas ? 16 : 4;
    col_mask = max_num_bitmap_per_texture == 4 ? 0x1 : 0x3;
    row_mask = max_num_bitmap_per_texture == 4 ? 0x2 : 0xC;
    row_shift = max_num_bitmap_per_texture == 4 ? 1 : 2;
    switch (format) {
      case AtlasFormat::A8: {
        max_bitmap_size = 512;
      } break;
      case AtlasFormat::RGBA32: {
        max_bitmap_size = 256;
      } break;
    }
    max_texture_size =
        max_bitmap_size * (max_num_bitmap_per_texture == 4 ? 2 : 4);
    max_num_bitmap_per_atlas =
        max_num_bitmap_per_texture * MAX_NUM_TEXTURE_PER_ATLAS;
  }

  std::uint16_t max_num_bitmap_per_texture;
  std::uint16_t max_num_bitmap_per_atlas;
  std::uint16_t col_mask;
  std::uint16_t row_mask;
  std::uint16_t row_shift;
  std::uint16_t max_bitmap_size;
  std::uint16_t max_texture_size;
  // Sync with the number of textures in fragment shader
  static constexpr std::uint16_t MAX_NUM_TEXTURE_PER_ATLAS = 4;
};

struct GlyphRegion {
  uint32_t index_in_group = 0;
  glm::ivec4 loc{0, 0, 0, 0};
  float scale = 1.f;
  float origin_x = 0.f;
  float origin_y = 0.f;
  GlyphFormat format = GlyphFormat::A8;
};

enum class AtlasGlyphStatus {
  kReady,
  kTooLarge,
  kNoImage,
  kInvalidImage,
  kPageFull
};

struct AtlasGlyphResult {
  AtlasGlyphStatus status = AtlasGlyphStatus::kNoImage;
  GlyphRegion region;
  // Actual physical bitmap dimensions, before atlas padding. They remain
  // available when a valid image is too large for a tile.
  uint32_t width = 0;
  uint32_t height = 0;

  bool IsReady() const { return status == AtlasGlyphStatus::kReady; }
};

struct GlyphKey {
  const PackedGlyphID packed_glyph_id;
  const ScalerContextDesc scaler_context_desc;

  // Physical texel radii distinguish atlas masks that share a scaler context.
  const Vec2 blur_radius;

  // So does the interior removal of an adjusted stroke
  // (Paint::IsAdjustStroke): the scaler rasterizes the same stroke with and
  // without it, but the atlas stores different masks.
  const uint32_t adjusted_stroke;

  GlyphKey(PackedGlyphID id, const ScalerContextDesc& desc, Vec2 radius = {},
           bool adjusted = false)
      : packed_glyph_id(id),
        scaler_context_desc(desc),
        blur_radius(radius),
        adjusted_stroke(adjusted ? 1u : 0u) {}

  GlyphKey(GlyphID id, const ScalerContextDesc& desc)
      : GlyphKey(PackedGlyphID(id), desc) {}

  struct Hash {
    std::size_t operator()(const GlyphKey& key) const {
      return skity::Hash32(&key, sizeof(GlyphKey));
    }
  };

  struct Equal {
    bool operator()(const GlyphKey& lhs, const GlyphKey& rhs) const {
      return std::memcmp(&lhs, &rhs, sizeof(GlyphKey)) == 0;
    }
  };
};

static_assert(sizeof(GlyphKey) == sizeof(GlyphKey::packed_glyph_id) +
                                      sizeof(GlyphKey::scaler_context_desc) +
                                      sizeof(GlyphKey::blur_radius) +
                                      sizeof(GlyphKey::adjusted_stroke),
              "GlyphKey must have no padding");

}  // namespace skity

#endif  // SRC_RENDER_TEXT_ATLAS_ATLAS_GLYPH_HPP
