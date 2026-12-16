// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/text/prepared_text_cache.hpp"

#include <algorithm>
#include <cmath>
#include <new>
#include <skity/text/text_blob.hpp>
#include <utility>

#include "src/base/hash.hpp"
#include "src/render/text/atlas_glyph_run.hpp"
#include "src/render/text/direct_glyph_run.hpp"
#include "src/render/text/text_render_control.hpp"
#include "src/text/scaler_context_desc.hpp"

namespace skity {
namespace {

constexpr size_t kWays = 8;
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

struct PreparedTextCache::Entry {
  uint64_t generation;
  uint64_t tiles;
  AtlasGlyphBatch batch;

  size_t Bytes() const {
    return sizeof(Entry) + batch.quads.capacity() * sizeof(GlyphRect) +
           2 * kAllocationAllowance;
  }
};

struct PreparedTextCache::Slot {
  std::weak_ptr<TextBlob> owner;
  std::unique_ptr<Entry> entry;
  Key key{};
  uint64_t last = 0;
  uint64_t ticket = 0;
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
  slots_.reset();
  used_ = bucket_count_ = cursor_ = 0;
  last_lookup_ = resume_ = misses_ = 0;
  hit_ = false;
}

void PreparedTextCache::ResetSlot(Slot& slot) {
  if (slot.entry) {
    used_ -= slot.entry->Bytes();
  }
  slot = {};
}

void PreparedTextCache::EndFrame(uint64_t generation) {
  if (!slots_) {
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
  const size_t sweep = std::min<size_t>(4, bucket_count_) * kWays;
  for (size_t i = 0; i < sweep; ++i) {
    auto& slot = slots_[cursor_];
    if (slot.ticket &&
        (slot.owner.expired() || frame_ - slot.last > kIdleFrames ||
         (slot.entry && slot.entry->generation != generation))) {
      ResetSlot(slot);
    }
    cursor_ = (cursor_ + 1) % (bucket_count_ * kWays);
  }
}

void PreparedTextCache::Publish(const PreparedTextCapture& capture,
                                std::unique_ptr<Entry> entry) {
  // Recording may re-enter the context, purge the table or replace this slot.
  if (!entry || entry->Bytes() > budget_ - used_ ||
      capture.slot >= bucket_count_ * kWays) {
    return;
  }
  auto& slot = slots_[capture.slot];
  if (slot.ticket == capture.ticket && !slot.entry && !slot.owner.expired()) {
    used_ += entry->Bytes();
    slot.entry = std::move(entry);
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
  if (!slots_) {
    // Reserve at most a quarter of the budget for the fixed-size index.
    const size_t buckets = budget_ / (4 * kWays * sizeof(Slot));
    if (!buckets) {
      return false;
    }
    slots_.reset(new (std::nothrow) Slot[buckets * kWays]);
    if (!slots_) {
      return false;
    }
    bucket_count_ = buckets;
    used_ = buckets * kWays * sizeof(Slot) + kAllocationAllowance;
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
  auto* address = blob.get();
  const size_t base =
      (Hash32(&address, sizeof(address)) % bucket_count_) * kWays;
  Slot* victim = nullptr;
  bool victim_expired = false;
  for (size_t i = base; i < base + kWays; ++i) {
    auto& slot = slots_[i];
    if (!slot.owner.owner_before(blob) && !blob.owner_before(slot.owner) &&
        slot.owner.lock().get() == address) {
      if (!(slot.key == key)) {
        // A moving draw must not displace a recently used stable placement.
        victim = frame_ - slot.last > 1 ? &slot : nullptr;
        break;
      }
      const auto last = slot.last;
      slot.last = frame_;
      if (!slot.entry && last == frame_) {
        return false;
      }
      auto& atlas = *build.atlas_manager.GetAtlas(AtlasFormat::A8);
      capture.slot = i;
      capture.ticket = slot.ticket;
      capture.generation = atlas.Generation();
      if (slot.entry) {
        // Keep the payload local across callbacks. No reference to the index
        // may survive a call into the device or draw target.
        auto entry = std::move(slot.entry);
        used_ -= entry->Bytes();
        if (entry->generation == capture.generation &&
            atlas.UsePreparedTiles(entry->batch.group_index, entry->tiles,
                                   draw.arena)) {
          if (ReplayDirectA8(atlas, entry->batch, paint, draw, target) &&
              atlas.Generation() == capture.generation) {
            hit_ = true;
            Publish(capture, std::move(entry));
          }
          return true;
        }
      }
      capture.count = static_cast<uint32_t>(run.GetGlyphInfo().size());
      return false;
    }
    if (slot.owner.expired()) {
      // Reusing a dead entry also returns its bytes to the cache budget.
      if (!victim_expired || !victim->entry) {
        victim = &slot;
        victim_expired = true;
      }
    } else if (!victim_expired && frame_ - slot.last > 1 &&
               (!victim || slot.last < victim->last)) {
      victim = &slot;
    }
  }
  if (victim) {
    ResetSlot(*victim);
    victim->owner = blob;
    victim->key = key;
    victim->last = frame_;
    victim->ticket = ++ticket_;
  }
  return false;
}

void PreparedTextCache::BuildAndRecord(const GlyphRunInput& input,
                                       const Paint& paint,
                                       GlyphRunBuildContext& build,
                                       const GlyphDrawContext& draw,
                                       GlyphDrawTarget& target,
                                       PreparedTextCapture& capture) {
  build.capture = &capture;
  auto runs = GlyphRunBuilder::Build(input, paint, build);
  build.capture = nullptr;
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
  // The submitted draw already owns its instances. Transfer the existing
  // allocation only if every glyph contributed a valid, pinned quad.
  auto batch = std::move(*capture.run).TakeBatch();
  Entry entry{capture.generation, capture.tiles, std::move(batch)};
  if (entry.batch.quads.size() == capture.count &&
      entry.Bytes() <= budget_ - used_) {
    Publish(capture,
            std::unique_ptr<Entry>(new (std::nothrow) Entry(std::move(entry))));
  }
}

}  // namespace skity
