// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_TEXT_DIRECT_GLYPH_RUN_HPP
#define SRC_RENDER_TEXT_DIRECT_GLYPH_RUN_HPP

#include <vector>

#include "src/render/text/atlas/atlas_glyph.hpp"
#include "src/render/text/glyph_run.hpp"

namespace skity {

struct AtlasGlyphBatch;
class Atlas;
bool ReplayDirectA8(Atlas& atlas, const AtlasGlyphBatch& batch,
                    const Paint& paint, const GlyphDrawContext& context,
                    GlyphDrawTarget& target);

struct PreparedDirectGlyph {
  AtlasGlyphResult atlas;
  Rect bounds;
};

bool TryAppendBlurredGlyphRun(const GlyphRunInput& input, const Paint& paint,
                              const GlyphRunBuildContext& context, Vec2 radius,
                              GlyphSubRunList& runs);

// Rejected spans retain their order within each paint pass. Direct owns pass
// preparation; the caller supplies the policy for all other representations.
using GlyphRunFallback = void (*)(const GlyphRunInput&, const Paint&,
                                  AtlasFormat, const GlyphRunBuildContext&,
                                  GlyphSubRunList&, const GlyphData* const*,
                                  bool retry_image);

void AppendDirectGlyphRuns(const GlyphRunInput& input, const Paint& paint,
                           AtlasFormat format,
                           const GlyphRunBuildContext& context,
                           GlyphSubRunList& runs,
                           GlyphRunFallback append_fallback);

std::vector<PreparedDirectGlyph> PrepareDirectGlyphs(
    const GlyphRunInput& input, const Paint& paint, AtlasFormat format,
    const GlyphRunBuildContext& context, Vec2 blur_radius = {});

void AppendPreparedDirectGlyphRuns(const GlyphRunInput& input,
                                   const PreparedDirectGlyph* glyphs,
                                   const Paint& paint, AtlasFormat format,
                                   bool is_stroke,
                                   const GlyphRunBuildContext& context,
                                   GlyphSubRunList& runs);

}  // namespace skity

#endif  // SRC_RENDER_TEXT_DIRECT_GLYPH_RUN_HPP
