// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/text/atlas/atlas_bitmap.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <skity/text/font.hpp>

namespace skity {

AtlasBitmap::AtlasBitmap(uint32_t width, uint32_t height,
                         uint32_t bytes_per_pixel)
    : width_(width),
      height_(height),
      bytes_per_pixel_(bytes_per_pixel),
      allocator_(std::make_unique<AtlasAllocator>(width, height)) {
  if (height && bytes_per_pixel &&
      width <= std::numeric_limits<size_t>::max() / bytes_per_pixel / height) {
    mem_data_ = static_cast<uint8_t*>(
        std::calloc(size_t(width) * height, bytes_per_pixel));
  }
}

AtlasBitmap::~AtlasBitmap() { std::free(mem_data_); }

bool AtlasBitmap::Reset() {
  if (!IsValid()) {
    return false;
  }
  entries_.clear();
  dirty_rect_ = std::nullopt;
  allocator_->Clear();
  std::memset(mem_data_, 0, size_t(width_) * height_ * bytes_per_pixel_);
  return true;
}

GlyphRegion AtlasBitmap::GetGlyphRegion(const GlyphKey& key) {
  for (const auto& entry : entries_) {
    if (GlyphKey::Equal{}(entry.first, key)) {
      return entry.second;
    }
  }
  return {0, INVALID_LOC, 1.f};
}

AtlasGlyphResult AtlasBitmap::ValidateImage(const GlyphBitmapData& bitmap,
                                            uint32_t width, uint32_t height,
                                            uint32_t bytes_per_pixel) {
  auto valid_dimension = [](float value) {
    return std::isfinite(value) && value >= 0.f && std::floor(value) == value &&
           static_cast<double>(value) <= std::numeric_limits<int32_t>::max();
  };
  if (!valid_dimension(bitmap.width) || !valid_dimension(bitmap.height) ||
      !std::isfinite(bitmap.origin_x) || !std::isfinite(bitmap.origin_y)) {
    return {AtlasGlyphStatus::kInvalidImage};
  }
  const uint32_t glyph_width = static_cast<uint32_t>(bitmap.width);
  const uint32_t glyph_height = static_cast<uint32_t>(bitmap.height);
  if (glyph_width == 0 || glyph_height == 0) {
    return {AtlasGlyphStatus::kNoImage};
  }
  GlyphFormat format;
  switch (bitmap.format) {
    case BitmapFormat::kGray8:
      format = GlyphFormat::A8;
      break;
    case BitmapFormat::kRGBA8:
      format = GlyphFormat::RGBA32;
      break;
    case BitmapFormat::kBGRA8:
      format = GlyphFormat::BGRA32;
      break;
    default:
      return {AtlasGlyphStatus::kInvalidImage};
  }
  const uint32_t image_bpp = format == GlyphFormat::A8 ? 1 : 4;
  const size_t data_row_size = static_cast<size_t>(glyph_width) * image_bpp;
  const size_t source_row_size = bitmap.RowBytes();
  if (!bitmap.buffer || image_bpp != bytes_per_pixel ||
      source_row_size < data_row_size ||
      source_row_size > std::numeric_limits<size_t>::max() / glyph_height) {
    return {AtlasGlyphStatus::kInvalidImage};
  }
  const bool too_large = width <= Atlas_Padding + 2 ||
                         height <= Atlas_Padding + 2 ||
                         glyph_width > width - Atlas_Padding - 2 ||
                         glyph_height > height - Atlas_Padding - 2;
  GlyphRegion region;
  region.format = format;
  return {too_large ? AtlasGlyphStatus::kTooLarge : AtlasGlyphStatus::kReady,
          region, glyph_width, glyph_height};
}

AtlasGlyphResult AtlasBitmap::GenerateGlyphRegion(
    GlyphKey const& key, const GlyphBitmapData& bitmap) {
  if (!IsValid()) {
    return {AtlasGlyphStatus::kInvalidImage};
  }
  auto image = ValidateImage(bitmap, width_, height_, bytes_per_pixel_);
  if (!image.IsReady()) {
    return image;
  }
  return InsertGlyph(0, key, bitmap, image);
}

AtlasGlyphResult AtlasBitmap::InsertGlyph(uint32_t tile_index,
                                          const GlyphKey& key,
                                          const GlyphBitmapData& bitmap,
                                          const AtlasGlyphResult& image) {
  const auto glyph_width = image.width;
  const auto glyph_height = image.height;
  glm::ivec4 region = allocator_->AllocateRegion(glyph_width + Atlas_Padding,
                                                 glyph_height + Atlas_Padding);
  if (region == INVALID_LOC) {
    return {AtlasGlyphStatus::kPageFull, {}, glyph_width, glyph_height};
  }

  // Upload the zeroed padding too. The GPU slot may still hold pixels from
  // before a reset, or be uninitialized on its first upload.
  const glm::ivec4 dirty_region = region;
  region.x += Atlas_Padding / 2;
  region.y += Atlas_Padding / 2;
  region.z -= Atlas_Padding;
  region.w -= Atlas_Padding;
  GlyphRegion glyph_region{
      tile_index,      region,          1.f,
      bitmap.origin_x, bitmap.origin_y, image.region.format};
  entries_.emplace_back(key, glyph_region);

  // Copy bitmap to memory storage
  size_t self_row_size = static_cast<size_t>(this->width_) * bytes_per_pixel_;
  const size_t data_row_size = size_t(glyph_width) * bytes_per_pixel_;
  const size_t source_row_size = bitmap.RowBytes();

  for (uint32_t i = 0; i < glyph_height; i++) {
    uint8_t* src = bitmap.buffer + source_row_size * i;
    uint8_t* dst = this->mem_data_ + self_row_size * (i + region.y) +
                   region.x * bytes_per_pixel_;

    std::memcpy(dst, src, data_row_size);
  }

  // calculate dirty rect
  if (!dirty_rect_.has_value()) {
    dirty_rect_ = {dirty_region.x, dirty_region.y,
                   dirty_region.x + dirty_region.z,
                   dirty_region.y + dirty_region.w};
  } else {
    dirty_rect_->x = std::min(dirty_rect_->x, dirty_region.x);
    dirty_rect_->y = std::min(dirty_rect_->y, dirty_region.y);
    dirty_rect_->z = std::max(dirty_rect_->z, dirty_region.x + dirty_region.z);
    dirty_rect_->w = std::max(dirty_rect_->w, dirty_region.y + dirty_region.w);
  }

  return {AtlasGlyphStatus::kReady, glyph_region, glyph_width, glyph_height};
}

}  // namespace skity
