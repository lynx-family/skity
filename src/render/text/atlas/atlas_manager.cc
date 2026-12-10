// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/text/atlas/atlas_manager.hpp"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <skity/text/font.hpp>
#include <tuple>
#include <unordered_set>

#include "src/geometry/math.hpp"
#include "src/gpu/gpu_context_impl.hpp"
#include "src/render/text/atlas/atlas_texture.hpp"
#include "src/render/text/sdf_gen.hpp"
#include "src/render/text/text_render_control.hpp"
#include "src/text/scaler_context_cache.hpp"
#include "src/text/scaler_context_container.hpp"
#include "src/tracing.hpp"
#include "src/utils/arena_allocator.hpp"

namespace skity {

struct AtlasPinState {
  std::vector<uint32_t> group_pins;
  std::unordered_map<ArenaAllocator*, std::unordered_set<uint32_t>>
      arena_groups;
};

namespace {

constexpr size_t kMiB = 1024 * 1024;
constexpr uint64_t kBurstFrames = 4;
constexpr uint64_t kBurstMs = 200;
constexpr uint64_t kNormalFrames = 60;
constexpr uint64_t kNormalMs = 2000;

uint64_t SteadyTimeMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// One finalizer per arena and atlas, including when the atlas dies first.
struct AtlasGroupPinGuard {
  std::shared_ptr<AtlasPinState> state;
  ArenaAllocator* arena;

  ~AtlasGroupPinGuard() {
    auto it = state->arena_groups.find(arena);
    for (uint32_t group : it->second) {
      --state->group_pins[group];
    }
    state->arena_groups.erase(it);
  }
};

bool valid_positive_float(float f) {
  return !(FloatIsNan(f) || !FloatIsFinite(f) || f < 0.f);
}

OwnedGlyphImage LoadGlyphBitmap(const Font& font, PackedGlyphID packed_glyph_id,
                                const Paint& paint,
                                const ScalerContextDesc& desc) {
  auto scaler_context =
      ScalerContextCache::GlobalScalerContextCache()->FindOrCreateScalerContext(
          desc, font.GetTypeface());
  return scaler_context->PrepareOwnedImage(packed_glyph_id, paint);
}

}  // namespace

/// AtlasManager
AtlasManager::AtlasManager(GPUDevice* gpu_device, GPUContextImpl* gpu_context,
                           Atlas::ClockFn clock)
    : gpu_device_(gpu_device),
      gpu_context_(gpu_context),
      clock_(clock ? std::move(clock) : SteadyTimeMs) {}

Atlas* AtlasManager::GetAtlas(AtlasFormat format) {
  size_t index = static_cast<size_t>(format);
  if (!atlas_[index]) {
    bool enable_larger_atlas =
        gpu_context_->GetLargerAtlasMask() & (1 << index);
    atlas_[index] = std::make_unique<Atlas>(format, gpu_device_,
                                            enable_larger_atlas, clock_);
  }
  return atlas_[index].get();
}

size_t AtlasManager::SoftLimitBytes() const {
  const size_t a = atlas_[0] ? atlas_[0]->SoftLimitBytes() : 0;
  const size_t b = atlas_[1] ? atlas_[1]->SoftLimitBytes() : 0;
  return std::max({a, b, (a + b) * 3 / 4});
}

void AtlasManager::ReclaimOverCombinedLimit(
    const std::array<uint64_t, 2>& now) {
  if (!atlas_[0] || !atlas_[1]) {
    return;
  }
  const size_t limit = SoftLimitBytes();
  auto committed = [&] {
    return atlas_[0]->CommittedGPUTextureBytes() +
           atlas_[1]->CommittedGPUTextureBytes();
  };
  if (committed() <= limit) {
    return;
  }

  std::vector<Atlas::IdleGroup> idle;
  bool active[2];
  for (size_t i = 0; i < 2; ++i) {
    const size_t start = idle.size();
    atlas_[i]->CollectIdleGroups(idle, now[i], kBurstFrames, kBurstMs);
    // Pinned and recently used groups both keep their format active.
    active[i] = idle.size() - start < atlas_[i]->stats_.live_group_count;
  }
  std::sort(idle.begin(), idle.end(), Atlas::IdleGroup::OlderFirst);
  const Atlas::IdleGroup* last_idle_group = nullptr;
  for (const auto& group : idle) {
    if (group.atlas->stats_.live_group_count == 1) {
      const size_t other = group.atlas == atlas_[0].get() ? 1 : 0;
      if (active[other]) {
        last_idle_group = &group;
      }
      continue;
    }
    group.atlas->ReleaseGroup(group.index);
    if (committed() <= limit) {
      return;
    }
  }
  // At most one completely idle format can have an active peer.
  if (last_idle_group) {
    last_idle_group->atlas->ReleaseGroup(last_idle_group->index);
  }
}

void AtlasManager::ClearExtraRes() {
  std::array<uint64_t, 2> now{};
  for (size_t i = 0; i < now.size(); ++i) {
    if (atlas_[i]) {
      now[i] = atlas_[i]->clock_();
      atlas_[i]->ReclaimAtFrameEnd(now[i]);
    }
  }
  // Both budget decisions use the same closing frame, even on empty flushes.
  ReclaimOverCombinedLimit(now);
  for (auto& atlas : atlas_) {
    if (atlas) {
      ++atlas->current_frame_;
    }
  }
}

void AtlasManager::PurgeIdleRes(uint64_t min_idle_frames,
                                bool allow_purge_last_group) {
  for (auto& atlas : atlas_) {
    if (atlas) {
      atlas->PurgeIdleRes(min_idle_frames, allow_purge_last_group);
    }
  }
}

Atlas::Atlas(AtlasFormat format, GPUDevice* gpu_device,
             bool enable_larger_atlas, ClockFn clock)
    : format_(format),
      gpu_device_(gpu_device),
      atlas_config_(format, enable_larger_atlas),
      bytes_per_pixel_(format == AtlasFormat::A8 ? 1 : 4),
      single_texture_bytes_(size_t(atlas_config_.max_texture_size) *
                            atlas_config_.max_texture_size * bytes_per_pixel_),
      soft_limit_bytes_(std::max(
          16 * kMiB,
          2 * AtlasConfig::MAX_NUM_TEXTURE_PER_ATLAS * single_texture_bytes_)),
      hard_limit_bytes_(std::max(
          32 * kMiB,
          4 * AtlasConfig::MAX_NUM_TEXTURE_PER_ATLAS * single_texture_bytes_)),
      clock_(clock ? std::move(clock) : SteadyTimeMs),
      pin_state_(std::make_shared<AtlasPinState>()) {}

AtlasGlyphResult Atlas::GetGlyphRegion(const Font& font,
                                       PackedGlyphID packed_glyph_id,
                                       const Paint& paint, bool load_sdf,
                                       float context_scale,
                                       const Matrix& transform,
                                       Vec2 blur_radius) {
  float font_size = font.GetSize();
  float sdf_scale = 1.0f;
  // TODO(jingle) consider transform for sdf text
  float text_size = font_size * context_scale;
  if (load_sdf) {
    if (text_size <= kSmallDFFontSize) {
      sdf_scale = text_size / kSmallDFFontSize;
      text_size = kSmallDFFontSize;
    } else if (text_size <= kMediumDFFontSize) {
      sdf_scale = text_size / kMediumDFFontSize;
      text_size = kMediumDFFontSize;
    } else {
      sdf_scale = text_size / kLargeDFFontSize;
      text_size = kLargeDFFontSize;
    }
  }

  Font raster_font(font);
  raster_font.SetSize(load_sdf ? text_size : font_size);

  Paint raster_paint = paint;
  bool needs_raw_a8 = load_sdf;
  if (load_sdf) {
    raster_paint.SetStyle(Paint::kFill_Style);
    raster_paint.SetColor(Color_TRANSPARENT);
  } else if (blur_radius.x > 0.f) {
    // Use an opaque foreground for color layers. MakeTransformed drops it
    // from the descriptor for non-Windows monochrome fonts.
    raster_paint.SetColor(Color_WHITE);
#if defined(SKITY_WIN)
    // Blurred masks bypass the foreground-dependent Windows A8 gamma table.
    needs_raw_a8 = true;
#endif
  }

  Matrix22 raster_transform =
      load_sdf ? Matrix22{}
               : Matrix22{transform.GetScaleX(), transform.GetSkewX(),
                          transform.GetSkewY(), transform.GetScaleY()};
  ScalerContextDesc scaler_context_desc = ScalerContextDesc::MakeTransformed(
      raster_font, raster_paint, load_sdf ? 1.f : context_scale,
      raster_transform);
  if (needs_raw_a8) {
    scaler_context_desc.scaler_flags |=
        ScalerContextDesc::kGenerateRawA8MaskFlag;
  }
  GlyphKey key(
      load_sdf ? PackedGlyphID(packed_glyph_id.GetGlyphID()) : packed_glyph_id,
      scaler_context_desc, blur_radius);

  const auto hit = glyph_cache_.find(key);
  if (hit != glyph_cache_.end()) {
    ++stats_.glyph_hits;
    const auto ref = hit->second;
    return MakeGlyphResult(
        ref.tile_index,
        atlas_bitmap_[ref.tile_index]->Entries()[ref.entry_index].second,
        sdf_scale);
  }

  auto result = GenerateGlyphRegion(font, key, paint, load_sdf);
  if (!result.IsReady()) {
    if (result.status == AtlasGlyphStatus::kNoImage ||
        result.status == AtlasGlyphStatus::kTooLarge) {
      ++stats_.no_image_or_too_large;
    }
    return result;
  }
  ++stats_.glyph_misses;
  const auto tile = current_bitmap_index_;
  const auto& entries = atlas_bitmap_[tile]->Entries();
  glyph_cache_.emplace(
      key, CachedGlyphRef{tile, static_cast<uint32_t>(entries.size() - 1)});
  return MakeGlyphResult(tile, entries.back().second, sdf_scale);
}

AtlasGlyphResult Atlas::MakeGlyphResult(uint32_t tile_index, GlyphRegion region,
                                        float sdf_scale) {
  atlas_bitmap_[tile_index]->Touch(current_frame_);
  auto& group = *groups_[tile_index / atlas_config_.max_num_bitmap_per_atlas];
  group.last_used_frame = current_frame_;
  group.last_used_ms = clock_();
  region.index_in_group = tile_index;
  region.scale = sdf_scale;
  return {AtlasGlyphStatus::kReady, region, static_cast<uint32_t>(region.loc.z),
          static_cast<uint32_t>(region.loc.w)};
}

AtlasGlyphResult Atlas::GenerateGlyphRegion(const Font& font,
                                            GlyphKey const& key,
                                            const Paint& paint, bool load_sdf) {
  SKITY_TRACE_EVENT(Atlas_GenerateGlyphRegion);
  //  generate text bitmap from typeface
  Font resized_font(font);
  resized_font.SetSize(key.scaler_context_desc.text_size);

  Paint fill_paint = paint;
  if (load_sdf) {
    // sdf generation algorithm utilize fill styled glyph as source
    fill_paint.SetStyle(Paint::kFill_Style);
  }

  auto glyph_image = LoadGlyphBitmap(resized_font, key.packed_glyph_id,
                                     fill_paint, key.scaler_context_desc);
  if (glyph_image.GetStatus() != OwnedGlyphImage::Status::kReady) {
    return {glyph_image.GetStatus() == OwnedGlyphImage::Status::kNoImage
                ? AtlasGlyphStatus::kNoImage
                : AtlasGlyphStatus::kInvalidImage};
  }
  auto bitmap_info = glyph_image.Image();

  if (key.blur_radius.x > 0.f) {
    return GenerateBlurredGlyphRegion(key, bitmap_info);
  }
  if (fill_paint.GetStyle() == Paint::kStroke_Style &&
      fill_paint.IsAdjustStroke()) {
    fill_paint.SetStyle(Paint::kFill_Style);
    ScalerContextDesc fill_desc = ScalerContextDesc::MakeTransformed(
        resized_font, fill_paint, key.scaler_context_desc.context_scale,
        key.scaler_context_desc.transform);
    auto fill_image = LoadGlyphBitmap(resized_font, key.packed_glyph_id,
                                      fill_paint, fill_desc);
    const auto& fill_bitmap = fill_image.Image();
    fill_paint.SetStyle(Paint::kStroke_Style);

    if (bitmap_info.buffer && fill_bitmap.buffer &&
        bitmap_info.format == BitmapFormat::kGray8 &&
        fill_bitmap.format == BitmapFormat::kGray8 &&
        valid_positive_float(bitmap_info.width) &&
        valid_positive_float(bitmap_info.height) &&
        valid_positive_float(fill_bitmap.width) &&
        valid_positive_float(fill_bitmap.height)) {
      size_t width = static_cast<size_t>(bitmap_info.width);
      size_t height = static_cast<size_t>(bitmap_info.height);
      size_t width_fill = static_cast<size_t>(fill_bitmap.width);
      size_t height_fill = static_cast<size_t>(fill_bitmap.height);

      // Presume size of stroked text be >= filled text
      if (width >= width_fill && height >= height_fill) {
        size_t width_offset = (width - width_fill) / 2;
        size_t height_offset = (height - height_fill) / 2;

        auto bitmap_fill_buffer = fill_bitmap.buffer;
        auto bitmap_stroke_buffer = bitmap_info.buffer;
        const size_t fill_row_bytes = fill_bitmap.RowBytes();
        const size_t stroke_row_bytes = bitmap_info.RowBytes();

        for (size_t h = 0; h < height_fill; ++h) {
          const uint8_t* fill_row = bitmap_fill_buffer + h * fill_row_bytes;
          uint8_t* stroke_row = bitmap_stroke_buffer +
                                (h + height_offset) * stroke_row_bytes +
                                width_offset;
          for (size_t w = 0; w < width_fill; ++w) {
            if (fill_row[w] == 0xff) {
              stroke_row[w] = 0;
            }
          }
        }
      }
    }
  }

  if (load_sdf && bitmap_info.buffer && bitmap_info.width > 0.f &&
      bitmap_info.height > 0.f) {
    size_t width = static_cast<size_t>(bitmap_info.width);
    size_t height = static_cast<size_t>(bitmap_info.height);
    sdf::Image<uint8_t> unfiltered_image(width, height);
    const size_t source_row_bytes = bitmap_info.RowBytes();
    for (size_t y = 0; y < height; ++y) {
      const uint8_t* source_row = bitmap_info.buffer + y * source_row_bytes;
      for (size_t x = 0; x < width; ++x) {
        unfiltered_image.Set(x, y, source_row[x]);
      }
    }

    sdf::Image<uint8_t> filtered_image =
        sdf::SdfGen::GenerateSdfImage(unfiltered_image);
    bitmap_info.width = filtered_image.GetWidth();
    bitmap_info.height = filtered_image.GetHeight();
    bitmap_info.row_bytes = 0;
    bitmap_info.buffer = filtered_image.GetRawData();

    return GenerateGlyphRegionInternal(key, bitmap_info);
  }

  return GenerateGlyphRegionInternal(key, bitmap_info);
}

AtlasGlyphResult Atlas::GenerateGlyphRegionInternal(
    const GlyphKey& key, const GlyphBitmapData& glyph_bitmap) {
  SKITY_TRACE_EVENT(Atlas_GenerateGlyphRegionInternal);
  const uint32_t side = atlas_config_.max_bitmap_size;
  if (current_bitmap_index_ != kInvalidTileIndex) {
    auto result = atlas_bitmap_[current_bitmap_index_]->GenerateGlyphRegion(
        key, glyph_bitmap);
    if (result.status != AtlasGlyphStatus::kPageFull) {
      return result;
    }
  } else {
    auto image =
        AtlasBitmap::ValidateImage(glyph_bitmap, side, side, bytes_per_pixel_);
    if (!image.IsReady()) {
      return image;
    }
  }

  // Publish the tile and charge its slot only after its first image fits.
  auto bitmap = std::make_unique<AtlasBitmap>(side, side, bytes_per_pixel_);
  if (!bitmap->IsValid()) {
    return {AtlasGlyphStatus::kInvalidImage};
  }
  auto result = bitmap->GenerateGlyphRegion(key, glyph_bitmap);
  if (!result.IsReady()) {
    return result;
  }

  const uint32_t tile = NextTileIndex();
  const uint32_t group = tile / atlas_config_.max_num_bitmap_per_atlas;
  if (group == groups_.size()) {
    groups_.emplace_back();
    pin_state_->group_pins.push_back(0);
  }
  if (!groups_[group]) {
    groups_[group] =
        std::make_unique<Group>(atlas_config_, format_, gpu_device_);
    ++stats_.live_group_count;
  }
  if (tile >= atlas_bitmap_.size()) {
    atlas_bitmap_.resize(size_t(tile) + 1);
  }
  atlas_bitmap_[tile] = std::move(bitmap);
  current_bitmap_index_ = tile;
  ++groups_[group]->tile_count;
  ++stats_.live_bitmap_count;
  // A texture can only exist for a committed slot and is released with its
  // group.
  if (tile % atlas_config_.max_num_bitmap_per_texture == 0) {
    stats_.committed_gpu_bytes += single_texture_bytes_;
  }
  return result;
}

uint32_t Atlas::NextTileIndex() const {
  const uint32_t capacity = atlas_config_.max_num_bitmap_per_atlas;
  uint32_t first_empty = groups_.size();
  for (uint32_t i = 0; i < groups_.size(); ++i) {
    if (!groups_[i]) {
      first_empty = std::min(first_empty, i);
    } else if (groups_[i]->tile_count < capacity) {
      return i * capacity + groups_[i]->tile_count;
    }
  }
  return first_empty * capacity;
}

bool Atlas::UploadAtlas(uint32_t group_index) {
  SKITY_TRACE_EVENT(Atlas_UploadAtlas);
  if (group_index >= groups_.size() || !groups_[group_index]) {
    return false;
  }
  auto& group = *groups_[group_index];
  const size_t start =
      size_t(group_index) * atlas_config_.max_num_bitmap_per_atlas;
  if (start >= atlas_bitmap_.size() || !group.tile_count) {
    return false;
  }
  for (uint32_t i = 0; i < group.tile_count; ++i) {
    auto& bitmap = *atlas_bitmap_[start + i];
    auto dirty = bitmap.DirtyRect();
    if (!dirty) {
      continue;
    }
    const uint32_t slot = i / atlas_config_.max_num_bitmap_per_texture;
    const uint32_t in_texture = i % atlas_config_.max_num_bitmap_per_texture;
    const uint32_t side = atlas_config_.max_bitmap_size;
    const uint32_t x = side * (in_texture & atlas_config_.col_mask);
    const uint32_t y = side * (in_texture >> atlas_config_.row_shift);
    ++stats_.upload_calls;
    if (!group.textures.UploadAtlas(
            slot, x, y + dirty->y, side, dirty->w - dirty->y,
            bitmap.MemData() + size_t(side) * dirty->y * bytes_per_pixel_)) {
      ++stats_.upload_failures;
      return false;
    }
    bitmap.SetAllClean();
  }
  return true;
}

Vec2 Atlas::CalculateUV(uint32_t bitmap_index, uint32_t x, uint32_t y) {
  uint32_t texture_index_in_atlas =
      ((bitmap_index % atlas_config_.max_num_bitmap_per_atlas) /
       atlas_config_.max_num_bitmap_per_texture);
  uint32_t bitmap_index_in_texture =
      bitmap_index % atlas_config_.max_num_bitmap_per_texture;

  uint32_t start_x = atlas_config_.max_bitmap_size *
                     (bitmap_index_in_texture & atlas_config_.col_mask);
  uint32_t start_y = atlas_config_.max_bitmap_size *
                     ((bitmap_index_in_texture & atlas_config_.row_mask) >>
                      atlas_config_.row_shift);

  uint32_t u = start_x + x;

  u |= (texture_index_in_atlas & 0x3) << 14;
  uint32_t v = start_y + y;

  return {static_cast<float>(u), static_cast<float>(v)};
}

std::array<std::shared_ptr<GPUTexture>, AtlasConfig::MAX_NUM_TEXTURE_PER_ATLAS>
Atlas::GetGPUTexture(uint32_t group_index) const {
  if (group_index >= groups_.size() || !groups_[group_index]) {
    return {};
  }
  return groups_[group_index]->textures.GetTextures();
}

std::shared_ptr<GPUSampler> Atlas::GetGPUSampler(uint32_t group_index,
                                                 GPUFilterMode filter_mode) {
  const auto filter_index = static_cast<size_t>(filter_mode);
  if (group_index >= groups_.size() || !groups_[group_index] || !gpu_device_ ||
      filter_index >= samplers_.size()) {
    return nullptr;
  }
  auto& sampler = samplers_[filter_index];
  if (!sampler) {
    GPUSamplerDescriptor desc;
    desc.mag_filter = desc.min_filter = filter_mode;
    sampler = gpu_device_->CreateSampler(desc);
  }
  return sampler;
}

std::array<std::shared_ptr<GPUSampler>, AtlasConfig::MAX_NUM_TEXTURE_PER_ATLAS>
Atlas::GetGPUSamplers(uint32_t group_index, GPUFilterMode filter_mode) {
  std::array<std::shared_ptr<GPUSampler>,
             AtlasConfig::MAX_NUM_TEXTURE_PER_ATLAS>
      samplers{};
  const auto textures = GetGPUTexture(group_index);
  for (size_t i = 0; i < textures.size(); ++i) {
    if (textures[i]) {
      samplers[i] = GetGPUSampler(group_index, filter_mode);
    }
  }
  return samplers;
}

bool Atlas::PinGroup(uint32_t group_index, ArenaAllocator& arena) {
  if (group_index >= groups_.size() || !groups_[group_index]) {
    return false;
  }
  auto [it, inserted] = pin_state_->arena_groups.try_emplace(&arena);
  if (inserted) {
    arena.Make<AtlasGroupPinGuard>(pin_state_, &arena);
  }
  if (it->second.insert(group_index).second) {
    ++pin_state_->group_pins[group_index];
  }
  return true;
}

uint32_t Atlas::GroupPinCount(uint32_t group_index) const {
  const auto& pins = pin_state_->group_pins;
  return group_index < pins.size() ? pins[group_index] : 0;
}

bool Atlas::IdleGroup::OlderFirst(const IdleGroup& a, const IdleGroup& b) {
  return std::tie(a.idle_frames, a.idle_ms) >
         std::tie(b.idle_frames, b.idle_ms);
}

void Atlas::CollectIdleGroups(std::vector<IdleGroup>& candidates, uint64_t now,
                              uint64_t min_frames,
                              std::optional<uint64_t> min_ms) {
  for (uint32_t i = 0; i < groups_.size(); ++i) {
    if (!groups_[i] || GroupPinCount(i)) {
      continue;
    }
    const auto& group = *groups_[i];
    const uint64_t frames = current_frame_ >= group.last_used_frame
                                ? current_frame_ - group.last_used_frame
                                : 0;
    const uint64_t ms =
        now >= group.last_used_ms ? now - group.last_used_ms : 0;
    if (frames >= min_frames || (frames >= 2 && min_ms && ms >= *min_ms)) {
      candidates.push_back({this, i, frames, ms});
    }
  }
}

void Atlas::ReleaseGroup(uint32_t group_index) {
  assert(!GroupPinCount(group_index));
  const uint32_t capacity = atlas_config_.max_num_bitmap_per_atlas;
  if (current_bitmap_index_ != kInvalidTileIndex &&
      current_bitmap_index_ / capacity == group_index) {
    current_bitmap_index_ = kInvalidTileIndex;
  }
  const uint32_t count = groups_[group_index]->tile_count;
  for (uint32_t i = 0; i < count; ++i) {
    auto& bitmap = atlas_bitmap_[size_t(group_index) * capacity + i];
    for (const auto& entry : bitmap->Entries()) {
      glyph_cache_.erase(entry.first);
    }
    bitmap.reset();
  }
  groups_[group_index].reset();
  while (!atlas_bitmap_.empty() && !atlas_bitmap_.back()) {
    atlas_bitmap_.pop_back();
  }
  while (!groups_.empty() && !groups_.back()) {
    groups_.pop_back();
    pin_state_->group_pins.pop_back();
  }
  const auto per_texture = atlas_config_.max_num_bitmap_per_texture;
  stats_.committed_gpu_bytes -=
      ((count + per_texture - 1) / per_texture) * single_texture_bytes_;
  stats_.live_bitmap_count -= count;
  --stats_.live_group_count;
  ++stats_.reclaimed_groups;
}

void Atlas::ReclaimAtFrameEnd(uint64_t now) {
  std::vector<IdleGroup> idle;
  if (stats_.live_group_count > 1 &&
      CommittedGPUTextureBytes() > soft_limit_bytes_) {
    CollectIdleGroups(idle, now, kBurstFrames, kBurstMs);
    std::sort(idle.begin(), idle.end(), IdleGroup::OlderFirst);
    for (const auto& group : idle) {
      if (stats_.live_group_count <= 1 ||
          CommittedGPUTextureBytes() <= soft_limit_bytes_) {
        break;
      }
      ReleaseGroup(group.index);
    }
    idle.clear();
  }

  if (stats_.live_group_count <= 1) {
    return;
  }
  CollectIdleGroups(idle, now, kNormalFrames, kNormalMs);
  std::sort(idle.begin(), idle.end(), IdleGroup::OlderFirst);
  for (const auto& group : idle) {
    if (stats_.live_group_count <= 1) {
      break;
    }
    ReleaseGroup(group.index);
  }
}

void Atlas::ClearExtraRes() {
  ReclaimAtFrameEnd(clock_());
  ++current_frame_;
}

void Atlas::PurgeIdleRes(uint64_t min_idle_frames,
                         bool allow_purge_last_group) {
  std::vector<IdleGroup> idle;
  CollectIdleGroups(idle, clock_(), min_idle_frames, std::nullopt);
  std::sort(idle.begin(), idle.end(), IdleGroup::OlderFirst);
  for (const auto& group : idle) {
    if (stats_.live_group_count <= 1 && !allow_purge_last_group) {
      break;
    }
    ReleaseGroup(group.index);
  }
}

AtlasStats Atlas::GetStats() const {
  AtlasStats result = stats_;
  result.cpu_backing_bytes = result.live_bitmap_count *
                             atlas_config_.max_bitmap_size *
                             atlas_config_.max_bitmap_size * bytes_per_pixel_;
  for (const auto& group : groups_) {
    if (group) {
      for (const auto& texture : group->textures.GetTextures()) {
        if (texture) {
          result.allocated_gpu_bytes += single_texture_bytes_;
        }
      }
    }
  }
  return result;
}

}  // namespace skity
