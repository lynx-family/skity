// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/text/prepared_text_cache.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <new>
#include <skity/text/text_blob.hpp>
#include <utility>

#include "src/base/hash.hpp"
#include "src/render/text/atlas_glyph_run.hpp"
#include "src/render/text/direct_glyph_run.hpp"
#include "src/render/text/glyph_position.hpp"
#include "src/render/text/text_render_control.hpp"
#include "src/text/scaler_context_desc.hpp"

namespace skity {
namespace {

// A short run typically occupies about 256 bytes including its slot.
constexpr size_t kBytesPerSlot = 256;
constexpr size_t kWays = 16;
constexpr size_t kGrow = 4;
static_assert(kWays % kGrow == 0);
constexpr size_t kAllocationAllowance = 32;
constexpr uint64_t kIdleFrames = 60;
constexpr unsigned kMissLimit = 4;
constexpr uint64_t kCooldownFrames = 24;
constexpr size_t kMaxGlyphs = 64;

struct Key {
  float x, y, tx, ty, scale;
  Color foreground;

  bool operator==(const Key& other) const {
    return x == other.x && y == other.y && tx == other.tx && ty == other.ty &&
           scale == other.scale && foreground == other.foreground;
  }
};

bool Eligible(const TextBlob& blob, float x, float y, const Paint& paint,
              const GlyphRunBuildContext& build) {
  const auto& matrix = build.local_to_raster;
  if (blob.GetTextRun().size() != 1 || !build.options.direct ||
      !std::isfinite(x) || !std::isfinite(y) || !matrix.OnlyTranslate() ||
      !matrix.IsFinite() || !std::isfinite(build.device_scale) ||
      build.device_scale <= 0 || paint.GetStyle() != Paint::kFill_Style ||
      paint.GetBlendMode() != BlendMode::kSrcOver || paint.GetPathEffect() ||
      paint.GetShader() || paint.GetMaskFilter() || paint.GetColorFilter() ||
      paint.GetImageFilter()) {
    return false;
  }
  const auto& run = blob.GetTextRun().front();
  const auto count = run.GetGlyphInfo().size();
  const auto& font = run.GetFont();
  const auto& face = font.GetTypeface();
  return count && count <= kMaxGlyphs && run.GetPosX().size() == count &&
         run.GetPosY().size() == count && face && !face->ContainsColorTable() &&
         std::isfinite(font.GetSize()) && font.GetSize() > 0 &&
         TextRenderControl(!build.options.sdf)
             .CanUseDirect(font.GetSize() * build.device_scale, matrix, paint,
                           face);
}

}  // namespace

struct PreparedTextCache::Slot {
  // The only per-run allocation holds both geometry and positioning data.
  struct Glyph {
    GlyphRect quad{{}, {}, {}};
    DirectGlyphPlacement image;
  };
  std::weak_ptr<TextBlob> owner;
  const TextBlob* address = nullptr;  // Identity only, never dereferenced.
  Key key{};
  uint64_t last = 0;
  uint64_t ticket = 0;
  uint64_t generation = 0;
  uint64_t tiles = 0;
  Rect bounds = Rect::MakeEmpty();
  uint32_t group = 0;
  uint8_t mask = 0;
  uint8_t count = 0;
  std::unique_ptr<Glyph[]> glyphs;

  static size_t GlyphBytes(size_t n) {
    return n * sizeof(Glyph) + kAllocationAllowance;
  }

  bool Prepare(const TextRun& run, const Key& next, const Matrix& matrix,
               AtlasGlyphBatch& result) const {
    if (key.scale != next.scale || key.foreground != next.foreground) {
      return false;
    }
    result.group_index = group;
    result.format = GlyphFormat::A8;
    result.used_texture_mask = mask;
    result.direct_a8 = true;
    result.quads.clear();
    result.quads.reserve(count);
    if (next == key) {
      result.bounds = bounds;
      for (size_t i = 0; i < count; ++i) {
        result.quads.push_back(glyphs[i].quad);
      }
      return true;
    }
    // Translation only. Add the blob origin before the matrix translation
    // to preserve the rounding order of the normal draw.
    const auto& font = run.GetFont();
    const GlyphPositionRoundingSpec spec{
        font.IsSubpixel(),
        ComputeAxisAlignmentForHorizontalText(font.IsBaselineSnap(), matrix)};
    const auto& xs = run.GetPosX();
    const auto& ys = run.GetPosY();
    result.bounds = Rect::MakeEmpty();
    for (size_t i = 0; i < count; ++i) {
      const Vec2 raster{(next.x + xs[i]) + next.tx, (next.y + ys[i]) + next.ty};
      if (!std::isfinite(raster.x * next.scale) ||
          !std::isfinite(raster.y * next.scale)) {
        return false;
      }
      const auto pos = QuantizeGlyphPosition(raster, next.scale, spec);
      const auto& image = glyphs[i].image;
      if (pos.x_phase != image.x_phase || pos.y_phase != image.y_phase) {
        return false;
      }
      // Both UVs use the same texture index, so it cancels in the span.
      const auto& quad = glyphs[i].quad;
      const auto size = quad.texture_coord_br - quad.texture_coord_tl;
      const Rect rect = Rect::MakeXYWH(
          pos.position.x + image.origin_x, pos.position.y - image.origin_y,
          size.x / next.scale, size.y / next.scale);
      if (!rect.IsFinite() || rect.IsEmpty()) {
        return false;
      }
      result.quads.emplace_back(
          Vec4{rect.Left(), rect.Top(), rect.Right(), rect.Bottom()},
          quad.texture_coord_tl, quad.texture_coord_br);
      result.bounds.Join(rect);
    }
    return true;
  }
};

struct PreparedTextCache::Bucket {
  std::unique_ptr<Slot[]> slots;
  size_t size = 0;
};

PreparedTextCache::PreparedTextCache() = default;
PreparedTextCache::~PreparedTextCache() = default;

void PreparedTextCache::SetBudget(size_t bytes) {
  const size_t budget = std::min(bytes, kMaxBytes);
  if (budget_ != budget) {
    Clear();
    budget_ = budget;
  }
}

void PreparedTextCache::Clear() {
  buckets_.reset();
  std::vector<GlyphRect>().swap(scratch_);
  bucket_count_ = cursor_ = used_ = 0;
  last_lookup_ = resume_ = misses_ = 0;
  hit_ = false;
}

void PreparedTextCache::ResetSlot(Slot& slot) {
  if (slot.glyphs) {
    used_ -= Slot::GlyphBytes(slot.count);
  }
  slot = {};
}

PreparedTextCache::Slot* PreparedTextCache::SelectSlot(Bucket& bucket) {
  auto& slots = bucket.slots;
  auto& size = bucket.size;
  Slot* oldest_prepared = nullptr;
  Slot* pending = nullptr;
  Slot* empty = nullptr;
  for (size_t i = 0; i < size; ++i) {
    auto& slot = slots[i];
    if (slot.owner.expired()) {
      if (slot.glyphs) {
        return &slot;
      }
      if (!empty) {
        empty = &slot;
      }
    } else if (frame_ - slot.last > 1) {
      auto& candidate = slot.glyphs ? oldest_prepared : pending;
      if (!candidate || slot.last < candidate->last) {
        candidate = &slot;
      }
    }
  }
  // One-off labels leave only a registration. Reuse it before growing.
  if (empty || pending) {
    return empty ? empty : pending;
  }

  // Grow before evicting prepared labels that may return later this frame.
  const size_t bytes = kGrow * sizeof(Slot) + (size ? 0 : kAllocationAllowance);
  if (size == kWays || bytes > budget_ - used_) {
    return oldest_prepared;
  }
  std::unique_ptr<Slot[]> next(new (std::nothrow) Slot[size + kGrow]);
  if (!next) {
    return oldest_prepared;
  }
  for (size_t i = 0; i < size; ++i) {
    next[i] = std::move(slots[i]);
  }
  slots = std::move(next);
  used_ += bytes;
  size += kGrow;
  return &slots[size - kGrow];
}

void PreparedTextCache::EndFrame(uint64_t generation) {
  if (!buckets_) {
    return;
  }
  if (frame_ - last_lookup_ >= kIdleFrames) {
    Clear();
    return;
  }
  if (last_lookup_ == frame_) {
    misses_ = hit_ ? 0 : misses_ + 1;
    hit_ = false;
    if (misses_ >= kMissLimit) {
      resume_ = frame_ + 1 + kCooldownFrames;
      misses_ = 0;
    }
  }
  ++frame_;
  const size_t sweep = std::min<size_t>(32 / kWays, bucket_count_);
  for (size_t i = 0; i < sweep; ++i) {
    auto& bucket = buckets_[cursor_];
    cursor_ = (cursor_ + 1) % bucket_count_;
    bool occupied = false;
    for (size_t j = 0; j < bucket.size; ++j) {
      auto& slot = bucket.slots[j];
      if (slot.ticket &&
          (slot.owner.expired() || frame_ - slot.last > kIdleFrames ||
           (slot.glyphs && slot.generation != generation))) {
        ResetSlot(slot);
      }
      occupied |= slot.ticket != 0;
    }
    // Retain small buckets for transient text, but release idle expansions.
    if (!occupied && bucket.size > kGrow) {
      used_ -= bucket.size * sizeof(Slot) + kAllocationAllowance;
      bucket = {};
    }
  }
}

bool PreparedTextCache::TryRecord(const std::shared_ptr<TextBlob>& blob,
                                  float x, float y, const Paint& paint,
                                  const GlyphRunBuildContext& build,
                                  const GlyphDrawContext& draw,
                                  GlyphDrawTarget& target,
                                  PreparedTextCapture& capture) {
  // Aliasing a null owner yields a non-null pointer with no control block.
  if (!Enabled() || !blob || blob.use_count() == 0 ||
      !Eligible(*blob, x, y, paint, build)) {
    return false;
  }
  if (!buckets_) {
    const size_t slots = budget_ / kBytesPerSlot;
    if (slots < kGrow) {
      return false;
    }
    const size_t count = std::max<size_t>(1, slots / kWays);
    buckets_.reset(new (std::nothrow) Bucket[count]);
    if (!buckets_) {
      return false;
    }
    bucket_count_ = count;
    // Share one bounded replay buffer across all entries of this context.
    scratch_.reserve(std::min(kMaxGlyphs, slots));
    used_ = bucket_count_ * sizeof(Bucket) +
            scratch_.capacity() * sizeof(GlyphRect) + 2 * kAllocationAllowance;
  }
  last_lookup_ = frame_;
  const auto& run = blob->GetTextRun().front();
  const auto& matrix = build.local_to_raster;
  const Key key{
      x,
      y,
      matrix.GetTranslateX(),
      matrix.GetTranslateY(),
      build.device_scale,
      ScalerContextDesc::GetGlyphImageForegroundColor(run.GetFont(), paint)};
  // The address and the control block must both match for aliasing owners.
  const auto* address = blob.get();
  const size_t index = Hash32(&address, sizeof(address)) % bucket_count_;
  auto& bucket = buckets_[index];
  // Inspect other owners for eviction only after a miss.
  for (size_t i = 0; i < bucket.size; ++i) {
    auto& slot = bucket.slots[i];
    if (slot.address != address || slot.owner.owner_before(blob) ||
        blob.owner_before(slot.owner)) {
      continue;
    }
    if (!slot.glyphs && slot.last == frame_) {
      return false;
    }
    auto& atlas = *build.atlas_manager.GetAtlas(AtlasFormat::A8);
    capture.slot = index * kWays + i;
    capture.generation = atlas.Generation();
    if (slot.glyphs && slot.generation == capture.generation) {
      AtlasGlyphBatch batch;
      const bool borrow = slot.count <= scratch_.capacity();
      if (borrow) {
        batch.quads.swap(scratch_);
      }
      const bool ready = slot.Prepare(run, key, matrix, batch);
      bool pinned = false;
      if (ready) {
        slot.last = frame_;
        capture.ticket = slot.ticket;
        // Recording may reenter the context or clear the table. The batch
        // owns its buffer and no slot reference survives a callback.
        pinned =
            atlas.UsePreparedTiles(batch.group_index, slot.tiles, draw.arena);
        if (pinned && ReplayDirectA8(atlas, batch, paint, draw, target) &&
            atlas.Generation() == capture.generation) {
          hit_ = true;
        } else if (auto* stale = FindSlot(capture)) {
          ResetSlot(*stale);
        }
      }
      if (borrow && buckets_ && !scratch_.capacity()) {
        batch.quads.swap(scratch_);
      }
      if (ready) {
        return pinned;
      }
      // Keep a recent placement across a one-off incompatible draw.
      if (frame_ - slot.last <= 1) {
        return false;
      }
    }
    if (slot.glyphs) {
      used_ -= Slot::GlyphBytes(slot.count);
      slot.glyphs.reset();
    }
    slot.key = key;
    slot.last = frame_;
    slot.ticket = ++ticket_;
    capture.ticket = slot.ticket;
    const auto count = run.GetGlyphInfo().size();
    if (Slot::GlyphBytes(count) <= budget_ - used_) {
      capture.count = static_cast<uint32_t>(count);
    }
    return false;
  }
  if (auto* victim = SelectSlot(bucket)) {
    ResetSlot(*victim);
    victim->owner = blob;
    victim->address = address;
    victim->last = frame_;
    victim->ticket = ++ticket_;
  }
  return false;
}

PreparedTextCache::Slot* PreparedTextCache::FindSlot(
    const PreparedTextCapture& capture) {
  const size_t index = capture.slot / kWays;
  if (index >= bucket_count_ || capture.slot % kWays >= buckets_[index].size) {
    return nullptr;
  }
  auto& slot = buckets_[index].slots[capture.slot % kWays];
  return slot.ticket == capture.ticket ? &slot : nullptr;
}

void PreparedTextCache::BuildAndRecord(const GlyphRunInput& input,
                                       const Paint& paint,
                                       GlyphRunBuildContext& build,
                                       const GlyphDrawContext& draw,
                                       GlyphDrawTarget& target,
                                       PreparedTextCapture& capture) {
  std::array<DirectGlyphPlacement, kMaxGlyphs> images;
  capture.placements = capture.count <= images.size() ? images.data() : nullptr;
  build.capture = &capture;
  auto runs = GlyphRunBuilder::Build(input, paint, build);
  build.capture = nullptr;
  capture.placements = nullptr;
  if (!capture.run || runs.size() != 1 || runs.front() != capture.run) {
    for (auto* run : runs) {
      run->Record(draw, target);
    }
    return;
  }
  if (!capture.run->RecordChecked(draw, target) ||
      build.atlas_manager.GetAtlas(AtlasFormat::A8)->Generation() !=
          capture.generation) {
    return;
  }
  auto batch = std::move(*capture.run).TakeBatch();
  auto* slot = FindSlot(capture);
  const uint32_t count = capture.count;
  if (count > images.size() || !slot || slot->glyphs || slot->owner.expired() ||
      batch.quads.size() != count ||
      Slot::GlyphBytes(count) > budget_ - used_) {
    return;
  }
  slot->glyphs.reset(new (std::nothrow) Slot::Glyph[count]);
  if (!slot->glyphs) {
    return;
  }
  for (uint32_t i = 0; i < count; ++i) {
    slot->glyphs[i] = {batch.quads[i], images[i]};
  }
  slot->generation = capture.generation;
  slot->tiles = capture.tiles;
  slot->bounds = batch.bounds;
  slot->group = batch.group_index;
  slot->mask = batch.used_texture_mask;
  slot->count = static_cast<uint8_t>(count);
  used_ += Slot::GlyphBytes(count);
}

}  // namespace skity
