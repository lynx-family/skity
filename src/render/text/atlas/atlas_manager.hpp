// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_TEXT_ATLAS_ATLAS_MANAGER_HPP
#define SRC_RENDER_TEXT_ATLAS_ATLAS_MANAGER_HPP

#include <array>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <skity/graphic/paint.hpp>
#include <skity/text/font.hpp>
#include <unordered_map>
#include <vector>

#include "src/gpu/gpu_sampler.hpp"
#include "src/render/text/atlas/atlas_bitmap.hpp"
#include "src/render/text/atlas/atlas_texture.hpp"
#include "src/render/text/prepared_text_cache.hpp"

namespace skity {

class ArenaAllocator;
class GPUContextImpl;
class GPUCommandBuffer;
struct AtlasPinState;

struct AtlasStats {
  uint64_t glyph_hits = 0;
  uint64_t glyph_misses = 0;
  uint64_t no_image_or_too_large = 0;
  size_t live_bitmap_count = 0;
  size_t live_group_count = 0;
  size_t committed_gpu_bytes = 0;
  size_t allocated_gpu_bytes = 0;
  size_t cpu_backing_bytes = 0;
  uint64_t upload_calls = 0;
  // Submissions that include this atlas. A frame can include both formats.
  uint64_t blit_submits = 0;
  uint64_t upload_failures = 0;
  uint64_t recycled_tiles = 0;
  uint64_t reclaimed_groups = 0;
};

class Atlas {
 public:
  using ClockFn = std::function<uint64_t()>;

  Atlas(AtlasFormat format, GPUDevice* gpu_device, bool enable_larger_atlas,
        ClockFn clock = {});

  AtlasFormat GetFormat() const { return format_; }
  const AtlasConfig& GetConfig() const { return atlas_config_; }

  AtlasGlyphResult GetGlyphRegion(const Font& font,
                                  PackedGlyphID packed_glyph_id,
                                  const Paint& paint, bool load_sdf,
                                  float context_scale, const Matrix& transform,
                                  Vec2 blur_radius = {});

  // Standalone consumers have no frame submission to attach their copies to.
  bool UploadAtlas(uint32_t group_index);

  // Prepare texture bindings and seal new writes without copying pixels.
  bool PrepareForDraw(uint32_t group_index, ArenaAllocator& arena);
  Vec2 CalculateUV(uint32_t bitmap_index, uint32_t x, uint32_t y);

  // Borrow bindings while the group is pinned. Deferred draws must own a
  // snapshot, since later uploads can populate more texture slots.
  const AtlasTextureArray::Textures& GetGPUTexture(uint32_t group_index) const;
  const std::shared_ptr<GPUSampler>& GetGPUSampler(
      uint32_t group_index,
      GPUFilterMode filter_mode = GPUFilterMode::kNearest);
  std::array<std::shared_ptr<GPUSampler>,
             AtlasConfig::MAX_NUM_TEXTURE_PER_ATLAS>
  GetGPUSamplers(uint32_t group_index,
                 GPUFilterMode filter_mode = GPUFilterMode::kNearest);

  bool PinGroup(uint32_t group_index, ArenaAllocator& arena);
  bool PinTile(uint32_t tile_index, ArenaAllocator& arena);
  uint64_t Generation() const { return generation_; }
  bool UsePreparedTiles(uint32_t group_index, uint64_t tile_mask,
                        ArenaAllocator& arena);
  void ClearExtraRes();
  void PurgeIdleRes(uint64_t min_idle_frames = 1,
                    bool allow_purge_last_group = false);

  AtlasStats GetStats() const;
  uint32_t GroupPinCount(uint32_t group_index) const;
  uint32_t TilePinCount(uint32_t tile_index) const;
  size_t CommittedGPUTextureBytes() const { return stats_.committed_gpu_bytes; }
  size_t SoftLimitBytes() const { return soft_limit_bytes_; }
  size_t HardLimitBytes() const { return hard_limit_bytes_; }

 private:
  friend class AtlasManager;
  static constexpr uint32_t kInvalidTileIndex =
      std::numeric_limits<uint32_t>::max();

  struct CachedGlyphRef {
    uint32_t tile_index;
    uint32_t entry_index;
  };
  struct PendingUpload {
    uint64_t sequence;
    uint32_t tile;
    glm::ivec4 bounds;
  };
  struct Group {
    Group(const AtlasConfig& config, AtlasFormat format, GPUDevice* device)
        : textures(config.max_texture_size, config.max_texture_size, format,
                   device) {}
    AtlasTextureArray textures;
    // Most recent writers first. A tile that rejected a wide glyph can still
    // have room for a narrow one.
    std::array<uint32_t, 3> writable_tiles{kInvalidTileIndex, kInvalidTileIndex,
                                           kInvalidTileIndex};
    uint32_t tile_count = 0;
    // New writes and sealed regions are disjoint sets of updates. A tile
    // can have both while two surfaces record against the same atlas.
    uint64_t dirty_tiles = 0;
    uint64_t pending_tiles = 0;
    std::vector<PendingUpload> pending;
    void Retire(uint64_t tiles, uint64_t through);
    uint64_t last_used_frame = 0;
    uint64_t last_used_ms = 0;
  };
  struct IdleGroup {
    Atlas* atlas;
    uint32_t index;
    uint64_t idle_frames;
    uint64_t idle_ms;

    static bool OlderFirst(const IdleGroup& a, const IdleGroup& b);
  };

  AtlasGlyphResult GenerateGlyphRegion(const Font& font, const GlyphKey& key,
                                       const Paint& paint, bool load_sdf);
  AtlasGlyphResult GenerateGlyphRegionInternal(
      const GlyphKey& key, const GlyphBitmapData& glyph_bitmap);
  AtlasGlyphResult GenerateBlurredGlyphRegion(const GlyphKey& key,
                                              const GlyphBitmapData& source);
  AtlasGlyphResult MakeGlyphResult(uint32_t tile_index, GlyphRegion region,
                                   float sdf_scale);
  AtlasGlyphResult AcquireWritableTile(const GlyphKey& key,
                                       const GlyphBitmapData& bitmap,
                                       const AtlasGlyphResult& image);
  void SealUploads(Group& group, uint32_t group_index);
  bool EncodeUploads(Group& group, uint32_t group_index, uint64_t tiles,
                     GPUBlitPass* pass, uint64_t& through);
  uint32_t FindColdTile(uint64_t min_age) const;
  uint32_t NextTileIndex() const;
  void EraseCachedGlyphs(const AtlasBitmap& bitmap);
  void CollectIdleGroups(std::vector<IdleGroup>& candidates, uint64_t now,
                         uint64_t min_frames, std::optional<uint64_t> min_ms);
  void ReclaimAtFrameEnd(uint64_t now);
  void ReleaseGroup(uint32_t group_index);

  AtlasFormat format_;
  GPUDevice* gpu_device_;
  const AtlasConfig atlas_config_;
  const uint32_t bytes_per_pixel_;
  const size_t single_texture_bytes_;
  const size_t soft_limit_bytes_;
  const size_t hard_limit_bytes_;
  ClockFn clock_;
  uint64_t current_frame_ = 0;
  uint64_t upload_sequence_ = 0;
  uint64_t generation_ = 0;
  AtlasStats stats_;
  std::vector<std::unique_ptr<AtlasBitmap>> atlas_bitmap_;
  std::vector<std::unique_ptr<Group>> groups_;
  uint32_t current_bitmap_index_ = kInvalidTileIndex;
  std::unordered_map<GlyphKey, CachedGlyphRef, GlyphKey::Hash, GlyphKey::Equal>
      glyph_cache_;
  std::array<std::shared_ptr<GPUSampler>, 2> samplers_{};
  std::shared_ptr<AtlasPinState> pin_state_;
};

class AtlasManager {
 public:
  AtlasManager(GPUDevice* gpu_device, GPUContextImpl* gpu_context,
               Atlas::ClockFn clock = {});
  Atlas* GetAtlas(AtlasFormat format);
  // Only a successful draw submission can retire this frame's updates.
  enum class FrameResult { kDiscarded, kSubmitFailed, kSubmitted };
  [[nodiscard]] bool EncodeUploads(ArenaAllocator& arena,
                                   GPUCommandBuffer& cmd);
  void FinishUploads(ArenaAllocator& arena, FrameResult result);
  PreparedTextCache& GetPreparedTextCache() { return prepared_text_; }
  void ClearExtraRes();
  void PurgeIdleRes(uint64_t min_idle_frames = 1,
                    bool allow_purge_last_group = false);
  size_t SoftLimitBytes() const;

 private:
  void ReclaimOverCombinedLimit(const std::array<uint64_t, 2>& now);

  std::unique_ptr<Atlas> atlas_[2];
  GPUDevice* gpu_device_;
  GPUContextImpl* gpu_context_;
  Atlas::ClockFn clock_;
  PreparedTextCache prepared_text_;
};

}  // namespace skity

#endif  // SRC_RENDER_TEXT_ATLAS_ATLAS_MANAGER_HPP
