// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/text/atlas/atlas_manager.hpp"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <glm/integer.hpp>
#include <skity/text/font.hpp>
#include <tuple>

#include "src/geometry/math.hpp"
#include "src/gpu/gpu_context_impl.hpp"
#include "src/gpu/gpu_device.hpp"
#include "src/render/text/atlas/atlas_texture.hpp"
#include "src/render/text/sdf_gen.hpp"
#include "src/render/text/text_render_control.hpp"
#include "src/text/scaler_context_cache.hpp"
#include "src/text/scaler_context_container.hpp"
#include "src/tracing.hpp"
#include "src/utils/arena_allocator.hpp"

namespace skity {

struct AtlasPinState {
  struct ArenaGroupPin {
    bool full_group = false;
    bool texture_failed = false;
    uint64_t tile_mask = 0;
    uint64_t upload_tiles = 0;
    uint64_t encoded_through = 0;

    uint64_t AddTiles(uint64_t mask, uint64_t pending_tiles) {
      // A pin outlives the draw. Only pick up writes already pending when
      // this draw uses the tile, even if the arena pinned it earlier.
      upload_tiles |= mask & pending_tiles;
      // Only newly pinned tiles need their shared counts incremented.
      const uint64_t added = mask & ~tile_mask;
      tile_mask |= mask;
      return added;
    }
  };

  explicit AtlasPinState(uint32_t capacity) : group_capacity(capacity) {}

  uint32_t group_capacity;
  std::vector<uint32_t> group_pins;
  std::vector<uint32_t> full_group_pins;
  std::vector<uint32_t> tile_pins;
  std::unordered_map<ArenaAllocator*,
                     std::unordered_map<uint32_t, ArenaGroupPin>>
      arena_groups;
};

namespace {

constexpr size_t kMiB = 1024 * 1024;
constexpr uint64_t kMinRecycleAge = 2;
constexpr uint64_t kBurstFrames = 4;
constexpr uint64_t kBurstMs = 200;
constexpr uint64_t kNormalFrames = 60;
constexpr uint64_t kNormalMs = 2000;

uint64_t SteadyTimeMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

uint32_t PopFirstTile(uint64_t& mask) {
  assert(mask);
#if defined(__clang__) || defined(__GNUC__)
  const auto index = __builtin_ctzll(mask);
#else
  const auto index = glm::findLSB(mask);
#endif
  mask &= mask - 1;
  return static_cast<uint32_t>(index);
}

// One finalizer per arena and atlas, including when the atlas dies first.
struct AtlasGroupPinGuard {
  std::shared_ptr<AtlasPinState> state;
  ArenaAllocator* arena;

  ~AtlasGroupPinGuard() {
    auto it = state->arena_groups.find(arena);
    if (it == state->arena_groups.end()) {
      return;
    }
    for (const auto& [group, pin] : it->second) {
      --state->group_pins[group];
      if (pin.full_group) {
        --state->full_group_pins[group];
      }
      uint64_t mask = pin.tile_mask;
      const size_t base = size_t(group) * state->group_capacity;
      while (mask) {
        --state->tile_pins[base + PopFirstTile(mask)];
      }
    }
    state->arena_groups.erase(it);
  }
};

AtlasPinState::ArenaGroupPin& GetOrCreateGroupPin(
    const std::shared_ptr<AtlasPinState>& state, uint32_t group_index,
    ArenaAllocator& arena) {
  auto [arena_it, arena_inserted] = state->arena_groups.try_emplace(&arena);
  if (arena_inserted) {
    arena.Make<AtlasGroupPinGuard>(state, &arena);
  }
  auto [group_it, group_inserted] = arena_it->second.try_emplace(group_index);
  if (group_inserted) {
    ++state->group_pins[group_index];
  }
  return group_it->second;
}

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
  const auto& a8 = atlas_[static_cast<size_t>(AtlasFormat::A8)];
  prepared_text_.EndFrame(a8 ? a8->Generation() : 0);
  for (auto& atlas : atlas_) {
    if (atlas) {
      ++atlas->current_frame_;
    }
  }
}

void AtlasManager::PurgeIdleRes(uint64_t min_idle_frames,
                                bool allow_purge_last_group) {
  prepared_text_.Clear();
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
      pin_state_(std::make_shared<AtlasPinState>(
          atlas_config_.max_num_bitmap_per_atlas)) {
  assert(atlas_config_.max_num_bitmap_per_atlas <= 64);
}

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
  const auto tile = result.region.index_in_group;
  const uint32_t capacity = atlas_config_.max_num_bitmap_per_atlas;
  auto& group = *groups_[tile / capacity];
  // Every successful insertion reaches here, including writes to the current
  // tile and the first glyph in a new or recycled tile.
  group.dirty_tiles |= uint64_t{1} << (tile % capacity);
  if (tile != current_bitmap_index_) {
    auto& writers = group.writable_tiles;
    // Move this tile to the front, dropping the oldest if it is new.
    auto pos = std::find(writers.begin(), writers.end() - 1, tile);
    std::move_backward(writers.begin(), pos, pos + 1);
    writers.front() = tile;
    current_bitmap_index_ = tile;
  }
  const auto& entries = atlas_bitmap_[tile]->Entries();
  glyph_cache_.emplace(
      key, CachedGlyphRef{tile, static_cast<uint32_t>(entries.size() - 1)});
  return MakeGlyphResult(tile, result.region, sdf_scale);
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
  auto image =
      AtlasBitmap::ValidateImage(glyph_bitmap, side, side, bytes_per_pixel_);
  if (!image.IsReady()) {
    return image;
  }
  if (current_bitmap_index_ != kInvalidTileIndex) {
    const auto& group = *groups_[current_bitmap_index_ /
                                 atlas_config_.max_num_bitmap_per_atlas];
    for (uint32_t tile : group.writable_tiles) {
      if (tile == kInvalidTileIndex) {
        break;
      }
      auto result =
          atlas_bitmap_[tile]->InsertGlyph(tile, key, glyph_bitmap, image);
      if (result.status != AtlasGlyphStatus::kPageFull) {
        return result;
      }
    }
  }
  return AcquireWritableTile(key, glyph_bitmap, image);
}

uint32_t Atlas::FindColdTile(uint64_t min_age) const {
  uint32_t oldest = kInvalidTileIndex;
  if (current_frame_ < min_age) {
    return oldest;
  }
  const uint64_t cutoff = current_frame_ - min_age;
  uint64_t oldest_frame = std::numeric_limits<uint64_t>::max();
  const uint32_t capacity = atlas_config_.max_num_bitmap_per_atlas;
  for (uint32_t group = 0; group < groups_.size(); ++group) {
    if (!groups_[group] || pin_state_->full_group_pins[group]) {
      continue;
    }
    for (uint32_t i = 0; i < groups_[group]->tile_count; ++i) {
      const uint32_t tile = group * capacity + i;
      if (pin_state_->tile_pins[tile]) {
        continue;
      }
      const uint64_t frame = atlas_bitmap_[tile]->LastUsedFrame();
      if (frame <= cutoff && frame < oldest_frame) {
        oldest = tile;
        oldest_frame = frame;
      }
    }
  }
  return oldest;
}

AtlasGlyphResult Atlas::AcquireWritableTile(const GlyphKey& key,
                                            const GlyphBitmapData& glyph_bitmap,
                                            const AtlasGlyphResult& image) {
  const uint32_t tile = NextTileIndex();
  const size_t extra_bytes =
      tile % atlas_config_.max_num_bitmap_per_texture == 0
          ? single_texture_bytes_
          : 0;
  if (stats_.live_bitmap_count >= atlas_config_.max_num_bitmap_per_atlas) {
    // Oldest-first still selects an age >= 2 tile before any age 1 tile.
    const bool over_limit =
        CommittedGPUTextureBytes() + extra_bytes > hard_limit_bytes_;
    const uint32_t cold = FindColdTile(over_limit ? 1 : kMinRecycleAge);
    if (cold != kInvalidTileIndex) {
      auto& bitmap = *atlas_bitmap_[cold];
      EraseCachedGlyphs(bitmap);
      if (!bitmap.Reset()) {
        return {AtlasGlyphStatus::kInvalidImage};
      }
      // Reset discards any pending upload, even if the replacement fails.
      const uint32_t capacity = atlas_config_.max_num_bitmap_per_atlas;
      auto& group = *groups_[cold / capacity];
      const uint64_t bit = uint64_t{1} << (cold % capacity);
      group.dirty_tiles &= ~bit;
      group.Retire(bit, upload_sequence_);
      ++stats_.recycled_tiles;
      return bitmap.InsertGlyph(cold, key, glyph_bitmap, image);
    }
  }

  // Publish the tile and charge its slot only after its first image fits.
  const uint32_t side = atlas_config_.max_bitmap_size;
  auto bitmap = std::make_unique<AtlasBitmap>(side, side, bytes_per_pixel_);
  if (!bitmap->IsValid()) {
    return {AtlasGlyphStatus::kInvalidImage};
  }
  auto result = bitmap->InsertGlyph(tile, key, glyph_bitmap, image);
  if (!result.IsReady()) {
    return result;
  }

  const uint32_t group = tile / atlas_config_.max_num_bitmap_per_atlas;
  if (group == groups_.size()) {
    groups_.emplace_back();
    pin_state_->group_pins.push_back(0);
    pin_state_->full_group_pins.push_back(0);
    pin_state_->tile_pins.resize(
        groups_.size() * atlas_config_.max_num_bitmap_per_atlas, 0);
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
  ++groups_[group]->tile_count;
  ++stats_.live_bitmap_count;
  // A texture can only exist for a committed slot and is released with its
  // group.
  stats_.committed_gpu_bytes += extra_bytes;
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

void Atlas::Group::Retire(uint64_t tiles, uint64_t through) {
  if (!(pending_tiles & tiles)) {
    return;
  }
  if (!(pending_tiles & ~tiles) && pending.back().sequence <= through) {
    pending.clear();
    pending_tiles = 0;
    return;
  }
  pending_tiles = 0;
  pending.erase(
      std::remove_if(pending.begin(), pending.end(),
                     [&](const PendingUpload& upload) {
                       const uint64_t bit = uint64_t{1} << upload.tile;
                       if ((tiles & bit) && upload.sequence <= through) {
                         return true;
                       }
                       pending_tiles |= bit;
                       return false;
                     }),
      pending.end());
}

void Atlas::SealUploads(Group& group, uint32_t group_index) {
  // Preserve each original upload boundary. A single bounding box across
  // multiple draws can span a large, otherwise untouched part of the tile.
  const auto& config = atlas_config_;
  const size_t base = size_t(group_index) * config.max_num_bitmap_per_atlas;
  uint64_t writes = group.dirty_tiles;
  while (writes) {
    const uint32_t i = PopFirstTile(writes);
    auto& bitmap = *atlas_bitmap_[base + i];
    const auto bounds = bitmap.DirtyRect();
    assert(bounds);
    group.pending.push_back({++upload_sequence_, i, *bounds});
    group.pending_tiles |= uint64_t{1} << i;
    // The new writes now belong to pending until a successful submission.
    bitmap.SetAllClean();
    group.dirty_tiles = writes;
  }
}

bool Atlas::PrepareForDraw(uint32_t group_index, ArenaAllocator& arena) {
  if (group_index >= groups_.size() || !groups_[group_index]) {
    return false;
  }
  auto& group = *groups_[group_index];
  if (!group.dirty_tiles && !group.pending_tiles) {
    return true;
  }
  auto& pin = GetOrCreateGroupPin(pin_state_, group_index, arena);
  // Materialize the same slot array the original group upload would bind.
  const uint32_t per_texture = atlas_config_.max_num_bitmap_per_texture;
  for (uint32_t i = 0; i < group.tile_count; i += per_texture) {
    if (!group.textures.EnsureTexture(i / per_texture)) {
      pin.texture_failed = true;
      ++stats_.upload_failures;
      return false;
    }
  }
  // A run can append new glyphs after its first pin of the same tile.
  // Include those writes without taking on other surfaces' pending tiles.
  pin.upload_tiles |= pin.full_group ? group.dirty_tiles | group.pending_tiles
                                     : pin.tile_mask & group.dirty_tiles;
  SealUploads(group, group_index);
  return true;
}

bool Atlas::EncodeUploads(Group& group, uint32_t group_index, uint64_t tiles,
                          GPUBlitPass* pass, uint64_t& through) {
  const auto& config = atlas_config_;
  const size_t base = size_t(group_index) * config.max_num_bitmap_per_atlas;
  const uint32_t side = config.max_bitmap_size;
  for (const auto& upload : group.pending) {
    if (!(tiles & (uint64_t{1} << upload.tile))) {
      continue;
    }
    const auto& bitmap = *atlas_bitmap_[base + upload.tile];
    const uint32_t slot = upload.tile / config.max_num_bitmap_per_texture;
    const uint32_t local = upload.tile % config.max_num_bitmap_per_texture;
    const uint32_t x = side * (local & config.col_mask);
    const uint32_t y = side * (local >> config.row_shift);
    const auto& rect = upload.bounds;
    ++stats_.upload_calls;
    if (!group.textures.UploadAtlas(
            pass, slot, x, y + rect.y, side, rect.w - rect.y,
            bitmap.MemData() + size_t(side) * rect.y * bytes_per_pixel_)) {
      return false;
    }
    through = upload.sequence;
  }
  return true;
}

bool AtlasManager::EncodeUploads(ArenaAllocator& arena, GPUCommandBuffer& cmd) {
  SKITY_TRACE_EVENT(Atlas_UploadAtlas);
  std::shared_ptr<GPUBlitPass> pass;
  for (auto& atlas : atlas_) {
    if (!atlas) {
      continue;
    }
    auto& arenas = atlas->pin_state_->arena_groups;
    const auto it = arenas.find(&arena);
    if (it == arenas.end()) {
      continue;
    }
    for (auto& [index, pin] : it->second) {
      if (pin.texture_failed) {
        if (pass) {
          pass->End();
        }
        return false;
      }
      auto& group = *atlas->groups_[index];
      // A different surface may have submitted the same updates first.
      const auto needed = pin.upload_tiles & group.pending_tiles;
      if (!needed) {
        continue;
      }
      if (!pass) {
        pass = cmd.BeginBlitPass();
      }
      if (!pass || !atlas->EncodeUploads(group, index, needed, pass.get(),
                                         pin.encoded_through)) {
        if (pass) {
          pass->End();
        }
        ++atlas->stats_.upload_failures;
        return false;
      }
    }
  }
  if (pass) {
    pass->End();
  }
  return true;
}

void AtlasManager::FinishUploads(ArenaAllocator& arena, FrameResult result) {
  for (auto& atlas : atlas_) {
    if (!atlas) {
      continue;
    }
    auto& arenas = atlas->pin_state_->arena_groups;
    const auto it = arenas.find(&arena);
    if (it == arenas.end()) {
      continue;
    }
    bool encoded = false;
    for (auto& [index, pin] : it->second) {
      if (pin.encoded_through) {
        encoded = true;
        if (result == FrameResult::kSubmitted) {
          atlas->groups_[index]->Retire(pin.upload_tiles, pin.encoded_through);
        }
      }
      pin.upload_tiles = 0;
      pin.encoded_through = 0;
      pin.texture_failed = false;
    }
    if (encoded && result != FrameResult::kDiscarded) {
      ++atlas->stats_.blit_submits;
      if (result == FrameResult::kSubmitFailed) {
        ++atlas->stats_.upload_failures;
      }
    }
  }
}

bool Atlas::UploadAtlas(uint32_t group_index) {
  SKITY_TRACE_EVENT(Atlas_UploadAtlas);
  if (group_index >= groups_.size() || !groups_[group_index]) {
    return false;
  }
  auto& group = *groups_[group_index];
  if (!group.dirty_tiles && !group.pending_tiles) {
    return true;
  }
  auto cmd = gpu_device_ ? gpu_device_->CreateCommandBuffer() : nullptr;
  if (!cmd) {
    ++stats_.upload_failures;
    return false;
  }
  cmd->SetLabel("AtlasTexture Upload CommandBuffer");
  auto pass = cmd->BeginBlitPass();
  if (!pass) {
    ++stats_.upload_failures;
    return false;
  }
  uint64_t through = 0;
  SealUploads(group, group_index);
  const auto tiles = group.pending_tiles;
  const bool complete =
      EncodeUploads(group, group_index, tiles, pass.get(), through);
  pass->End();
  // Standalone uploads still submit the successful prefix on a copy failure.
  if (through) {
    ++stats_.blit_submits;
    if (!cmd->Submit()) {
      ++stats_.upload_failures;
      return false;
    }
    group.Retire(tiles, through);
  }
  if (!complete) {
    ++stats_.upload_failures;
  }
  return complete;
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

const AtlasTextureArray::Textures& Atlas::GetGPUTexture(
    uint32_t group_index) const {
  if (group_index >= groups_.size() || !groups_[group_index]) {
    static const AtlasTextureArray::Textures kEmpty{};
    return kEmpty;
  }
  return groups_[group_index]->textures.GetTextures();
}

const std::shared_ptr<GPUSampler>& Atlas::GetGPUSampler(
    uint32_t group_index, GPUFilterMode filter_mode) {
  const auto filter_index = static_cast<size_t>(filter_mode);
  if (group_index >= groups_.size() || !groups_[group_index] || !gpu_device_ ||
      filter_index >= samplers_.size()) {
    static const std::shared_ptr<GPUSampler> kEmpty;
    return kEmpty;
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
  const auto& textures = GetGPUTexture(group_index);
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
  auto& pin = GetOrCreateGroupPin(pin_state_, group_index, arena);
  if (!pin.full_group) {
    pin.full_group = true;
    ++pin_state_->full_group_pins[group_index];
  }
  return true;
}

bool Atlas::PinTile(uint32_t tile_index, ArenaAllocator& arena) {
  const uint32_t capacity = atlas_config_.max_num_bitmap_per_atlas;
  const uint32_t group_index = tile_index / capacity;
  const uint32_t local_tile = tile_index % capacity;
  if (group_index >= groups_.size() || !groups_[group_index] ||
      local_tile >= 64) {
    return false;
  }
  auto& pin = GetOrCreateGroupPin(pin_state_, group_index, arena);
  if (pin.AddTiles(uint64_t{1} << local_tile,
                   groups_[group_index]->pending_tiles)) {
    ++pin_state_->tile_pins[tile_index];
  }
  return true;
}

bool Atlas::UsePreparedTiles(uint32_t group_index, uint64_t tile_mask,
                             ArenaAllocator& arena) {
  if (!tile_mask || group_index >= groups_.size() || !groups_[group_index]) {
    return false;
  }
  auto& group = *groups_[group_index];
  if (group.tile_count < 64 && (tile_mask >> group.tile_count) != 0) {
    return false;
  }
  const size_t base =
      size_t(group_index) * atlas_config_.max_num_bitmap_per_atlas;
  // Check the entire dependency set before changing any pin or usage state.
  uint64_t remaining = tile_mask;
  while (remaining) {
    const size_t tile = base + PopFirstTile(remaining);
    if (tile >= atlas_bitmap_.size() || !atlas_bitmap_[tile]) {
      return false;
    }
  }

  auto& pin = GetOrCreateGroupPin(pin_state_, group_index, arena);
  const uint64_t added = pin.AddTiles(tile_mask, group.pending_tiles);
  while (tile_mask) {
    const uint32_t local = PopFirstTile(tile_mask);
    if (added & (uint64_t{1} << local)) {
      ++pin_state_->tile_pins[base + local];
    }
    // An arena can stay pinned across another surface's frame boundary.
    atlas_bitmap_[base + local]->Touch(current_frame_);
  }
  group.last_used_frame = current_frame_;
  group.last_used_ms = clock_();
  return true;
}

uint32_t Atlas::GroupPinCount(uint32_t group_index) const {
  const auto& pins = pin_state_->group_pins;
  return group_index < pins.size() ? pins[group_index] : 0;
}

uint32_t Atlas::TilePinCount(uint32_t tile_index) const {
  const uint32_t capacity = atlas_config_.max_num_bitmap_per_atlas;
  const uint32_t group_index = tile_index / capacity;
  if (group_index >= pin_state_->group_pins.size()) {
    return 0;
  }
  return pin_state_->full_group_pins[group_index] +
         pin_state_->tile_pins[tile_index];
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

void Atlas::EraseCachedGlyphs(const AtlasBitmap& bitmap) {
  // Invalidate the old UVs before a tile or group slot can be reused.
  ++generation_;
  for (const auto& entry : bitmap.Entries()) {
    glyph_cache_.erase(entry.first);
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
    EraseCachedGlyphs(*bitmap);
    bitmap.reset();
  }
  groups_[group_index].reset();
  while (!atlas_bitmap_.empty() && !atlas_bitmap_.back()) {
    atlas_bitmap_.pop_back();
  }
  while (!groups_.empty() && !groups_.back()) {
    groups_.pop_back();
    pin_state_->group_pins.pop_back();
    pin_state_->full_group_pins.pop_back();
  }
  pin_state_->tile_pins.resize(groups_.size() * capacity);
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
