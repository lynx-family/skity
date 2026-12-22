// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_TEXT_PREPARED_TEXT_CACHE_HPP
#define SRC_RENDER_TEXT_PREPARED_TEXT_CACHE_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace skity {

class AtlasGlyphRun;
class GlyphDrawTarget;
class Paint;
class TextBlob;
struct GlyphRect;
struct GlyphDrawContext;
struct GlyphRunBuildContext;
struct GlyphRunInput;

// Logical bearings and the subpixel phases of one A8 atlas image.
struct DirectGlyphPlacement {
  float origin_x, origin_y;
  uint8_t x_phase, y_phase;
};

// Valid for one synchronous Build/Record only. No run or arena escapes it.
struct PreparedTextCapture {
  uint32_t count = 0;
  size_t slot = 0;
  uint64_t ticket = 0;
  uint64_t generation = 0;
  uint64_t tiles = 0;
  AtlasGlyphRun* run = nullptr;
  DirectGlyphPlacement* placements = nullptr;
};

// Owned by the context's atlas manager, on the same thread as atlas mutation.
class PreparedTextCache {
 public:
  PreparedTextCache();
  ~PreparedTextCache();

  void SetBudget(size_t bytes);
  void Clear();
  void EndFrame(uint64_t generation);
  size_t BytesUsed() const { return used_; }
  bool Enabled() const { return budget_ && frame_ >= resume_; }

  // True means the normal Record path was attempted, including upload errors.
  // On a miss, only a nonzero capture.count requests collection during Build.
  bool TryRecord(const std::shared_ptr<TextBlob>& blob, float x, float y,
                 const Paint& paint, const GlyphRunBuildContext& build,
                 const GlyphDrawContext& draw, GlyphDrawTarget& target,
                 PreparedTextCapture& capture);
  void BuildAndRecord(const GlyphRunInput& input, const Paint& paint,
                      GlyphRunBuildContext& build, const GlyphDrawContext& draw,
                      GlyphDrawTarget& target, PreparedTextCapture& capture);

 private:
  // The index and glyph storage share this per-context limit.
  static constexpr size_t kMaxBytes = 256 * 1024;

  struct Slot;
  struct Bucket;
  Slot* SelectSlot(Bucket& bucket);
  void ResetSlot(Slot& slot);
  Slot* FindSlot(const PreparedTextCapture& capture);

  std::unique_ptr<Bucket[]> buckets_;
  std::vector<GlyphRect> scratch_;
  size_t bucket_count_ = 0;
  size_t cursor_ = 0;
  size_t budget_ = kMaxBytes;
  size_t used_ = 0;
  uint64_t frame_ = 1;
  uint64_t ticket_ = 0;
  uint64_t last_lookup_ = 0;
  uint64_t resume_ = 0;
  unsigned misses_ = 0;
  bool hit_ = false;
};

}  // namespace skity

#endif  // SRC_RENDER_TEXT_PREPARED_TEXT_CACHE_HPP
