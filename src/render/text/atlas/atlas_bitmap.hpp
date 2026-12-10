// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_TEXT_ATLAS_ATLAS_BITMAP_HPP
#define SRC_RENDER_TEXT_ATLAS_ATLAS_BITMAP_HPP

#include <memory>
#include <optional>
#include <skity/graphic/paint.hpp>
#include <skity/text/typeface.hpp>
#include <utility>
#include <vector>

#include "src/render/text/atlas/atlas_allocator.hpp"
#include "src/render/text/atlas/atlas_glyph.hpp"

namespace skity {

class AtlasBitmap {
 public:
  AtlasBitmap(uint32_t width, uint32_t height, uint32_t bytes_per_pixel);

  ~AtlasBitmap();

  // query cache
  GlyphRegion GetGlyphRegion(const GlyphKey& key);

  // add one glyph to memory atlas
  AtlasGlyphResult GenerateGlyphRegion(GlyphKey const& key,
                                       const GlyphBitmapData& bitmap);

  std::optional<glm::ivec4> DirtyRect() const { return dirty_rect_; }

  void SetAllClean() { dirty_rect_ = std::nullopt; }

  uint8_t* MemData() const { return mem_data_; }
  bool IsValid() const { return mem_data_ != nullptr; }
  bool Reset();

  void Touch(uint64_t frame) { last_used_frame_ = frame; }
  uint64_t LastUsedFrame() const { return last_used_frame_; }
  const auto& Entries() const { return entries_; }

  static AtlasGlyphResult ValidateImage(const GlyphBitmapData& bitmap,
                                        uint32_t width, uint32_t height,
                                        uint32_t bytes_per_pixel);

 private:
  friend class Atlas;
  // The same validated image may be tried on several tiles without rasterizing
  // or validating it again.
  AtlasGlyphResult InsertGlyph(uint32_t tile_index, const GlyphKey& key,
                               const GlyphBitmapData& bitmap,
                               const AtlasGlyphResult& image);

  uint32_t width_;
  uint32_t height_;
  uint32_t bytes_per_pixel_;
  std::unique_ptr<AtlasAllocator> allocator_;
  std::vector<std::pair<GlyphKey, GlyphRegion>> entries_;
  uint64_t last_used_frame_ = 0;
  uint8_t* mem_data_ = nullptr;
  std::optional<glm::ivec4> dirty_rect_ = std::nullopt;
};

}  // namespace skity

#endif  // SRC_RENDER_TEXT_ATLAS_ATLAS_BITMAP_HPP
