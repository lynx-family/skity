// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <cmath>
#include <skity/text/text_blob.hpp>
#include <vector>

#include "src/render/hw/hw_draw.hpp"
#include "src/render/text/atlas/atlas_manager.hpp"
#include "src/render/text/atlas_glyph_run.hpp"
#include "src/render/text/direct_glyph_run.hpp"
#include "test/ut/gpu/fake_gpu_context.hpp"
#include "test/ut/text/glyph_test_typeface.hpp"
#include "test/ut/text/recording_glyph_draw_target.hpp"

namespace skity::test {
namespace {

class PreparedTextCacheTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(gpu.Init());
    manager = gpu.GetAtlasManager();
    cache = &manager->GetPreparedTextCache();
    atlas = manager->GetAtlas(AtlasFormat::A8);
    surface = Surface(1.f);
    font.SetSubpixel(true);
    font.SetBaselineSnap(true);
    blob = MakeBlob({0, 1});
    paint.SetAntiAlias(true);
  }

  std::unique_ptr<GPUSurface> Surface(float scale) {
    GPUSurfaceDescriptor desc;
    desc.width = desc.height = 320;
    desc.content_scale = scale;
    return gpu.CreateSurface(&desc);
  }

  std::shared_ptr<TextBlob> MakeBlob(std::vector<GlyphID> ids) {
    std::vector<float> x(ids.size()), y(ids.size(), .125f);
    for (size_t i = 0; i < ids.size(); ++i) {
      x[i] = 2.f * i;
    }
    return std::make_shared<TextBlob>(
        std::vector<TextRun>{TextRun(font, ids, x, y)});
  }

  void Draw(Canvas* canvas, float x = 8, float tx = .375f) {
    canvas->Save();
    canvas->Translate(tx, -.25f);
    canvas->DrawTextBlob(blob, x, 40, paint);
    canvas->Restore();
  }

  void Finish(Canvas* canvas, GPUSurface& s) {
    canvas->Flush();
    s.Flush();
  }

  void Frame(float x = 8, float tx = .375f) {
    auto* canvas = surface->LockCanvas();
    Draw(canvas, x, tx);
    Finish(canvas, *surface);
  }

  // A cache hit still issues a draw, but performs no per-glyph lookups.
  uint64_t Lookups() const {
    auto stats = atlas->GetStats();
    return stats.glyph_hits + stats.glyph_misses;
  }

  FakeGPUContext gpu;
  AtlasManager* manager;
  PreparedTextCache* cache;
  Atlas* atlas;
  std::unique_ptr<GPUSurface> surface;
  Font font{std::make_shared<GlyphTestTypeface>(
                std::vector<TestGlyphSpec>{{}, {}, {0, 0}}),
            20};
  Paint paint;
  std::shared_ptr<TextBlob> blob;
};

TEST_F(PreparedTextCacheTest, DefaultBudgetIsLazyAndBounded) {
  EXPECT_TRUE(cache->Enabled());
  EXPECT_EQ(cache->BytesUsed(), 0u);
  std::vector<std::shared_ptr<TextBlob>> labels;
  for (int i = 0; i < 160; ++i) {
    labels.push_back(MakeBlob(std::vector<GlyphID>(64, 0)));
  }
  for (int frame = 0; frame < 2; ++frame) {
    auto* canvas = surface->LockCanvas();
    for (const auto& label : labels) {
      canvas->DrawTextBlob(label, 8.f, 40.f, paint);
      ASSERT_LE(cache->BytesUsed(), 256u * 1024);
    }
    Finish(canvas, *surface);
  }
  const size_t used = cache->BytesUsed();
  EXPECT_GT(used, 128u * 1024);
  // Raising the budget above the context limit must leave the cache intact.
  cache->SetBudget(512u * 1024);
  EXPECT_EQ(cache->BytesUsed(), used);
}

TEST_F(PreparedTextCacheTest, ReplaysAtExactPositionAndDensity) {
  for (float scale : {1.f, 1.25f, 1.5f, 2.f, 3.f}) {
    SCOPED_TRACE(scale);
    surface = Surface(scale);
    cache->Clear();
    const auto before = Lookups();
    Frame();
    size_t index = cache->BytesUsed();
    EXPECT_GT(index, 0u);
    Frame();
    EXPECT_GT(cache->BytesUsed(), index);
    const auto uploads = atlas->GetStats().upload_calls;
    Frame();
    EXPECT_EQ(Lookups() - before, 4u);
    EXPECT_EQ(atlas->GetStats().upload_calls, uploads);
    EXPECT_EQ(gpu.device()->last_instance_counts(), std::vector<uint32_t>{2});
    Frame(std::nextafter(8.f, 9.f));
    EXPECT_EQ(Lookups() - before, 6u);
    Frame(9.f, -.625f);
    EXPECT_EQ(Lookups() - before, 8u);
  }
}

TEST_F(PreparedTextCacheTest, OnlyUpgradesBetweenFlushesAndChecksOwner) {
  auto* canvas = surface->LockCanvas();
  Draw(canvas);
  const size_t index = cache->BytesUsed();
  Draw(canvas);
  EXPECT_EQ(cache->BytesUsed(), index);
  Finish(canvas, *surface);
  Frame();
  EXPECT_GT(cache->BytesUsed(), index);
  const auto count = Lookups();
  auto original = blob;
  blob = std::shared_ptr<TextBlob>(original.get(), [](TextBlob*) {});
  Frame();
  EXPECT_EQ(Lookups(), count + 2);
  blob = std::shared_ptr<TextBlob>(std::shared_ptr<TextBlob>{}, original.get());
  Frame();
  EXPECT_EQ(Lookups(), count + 4);
  std::weak_ptr<TextBlob> weak = original;
  blob = MakeBlob({0, 1});
  original.reset();
  EXPECT_TRUE(weak.expired());
  Frame();
  EXPECT_EQ(Lookups(), count + 6);
}

TEST_F(PreparedTextCacheTest, ReclaimsNewerExpiredEntryBeforeOlderLiveEntries) {
  // A single eight-way bucket fills from the last empty slot down to way 0.
  cache->SetBudget(3 * 1024);
  std::vector<std::shared_ptr<TextBlob>> live;
  for (int i = 0; i < 7; ++i) {
    live.push_back(MakeBlob({0}));
  }
  auto draw_live = [&](Canvas* canvas) {
    for (const auto& label : live) {
      canvas->DrawTextBlob(label, 8, 40, paint);
    }
  };
  size_t live_bytes = 0;
  for (int i = 0; i < 2; ++i) {
    auto* canvas = surface->LockCanvas();
    draw_live(canvas);
    live_bytes = cache->BytesUsed();
    Draw(canvas);
    Finish(canvas, *surface);
  }
  ASSERT_GT(cache->BytesUsed(), live_bytes);

  // Refresh only way 0, then drop its owner after the frame-end sweep.
  Frame();
  blob = MakeBlob({1});
  auto* canvas = surface->LockCanvas();
  Draw(canvas);
  EXPECT_EQ(cache->BytesUsed(), live_bytes);
  const auto before = Lookups();
  draw_live(canvas);
  EXPECT_EQ(Lookups(), before);
  Finish(canvas, *surface);
}

TEST_F(PreparedTextCacheTest, ReclaimsExpiredEntryBeforeEmptySlot) {
  cache->SetBudget(3 * 1024);
  auto* canvas = surface->LockCanvas();
  // Leave a hole after the blob in scan order once the first owner expires.
  auto first = MakeBlob({0});
  canvas->DrawTextBlob(first, 8, 40, paint);
  Draw(canvas);
  first.reset();
  const auto index = cache->BytesUsed();
  Finish(canvas, *surface);
  Frame();
  ASSERT_GT(cache->BytesUsed(), index);

  blob = MakeBlob({1});
  canvas = surface->LockCanvas();
  Draw(canvas);
  EXPECT_EQ(cache->BytesUsed(), index);
  Finish(canvas, *surface);
}

TEST_F(PreparedTextCacheTest, ReplayedBatchMatchesDirectRunAndStaysOwned) {
  ArenaAllocator arena;
  const auto& run = blob->GetTextRun().front();
  GlyphRunInput input{2,
                      run.GetGlyphInfo().data(),
                      {0, 0, 0, 1},
                      run.GetPosX().data(),
                      run.GetPosY().data(),
                      font};
  const auto transform = Matrix::Translate(-.375f, 47.125f);
  GlyphRunBuildContext build{*manager, arena, 1.25f, transform};
  PreparedTextCapture capture;
  capture.count = input.count;
  build.capture = &capture;
  auto runs = GlyphRunBuilder::Build(input, paint, build);
  ASSERT_EQ(runs.size(), 1u);
  ASSERT_NE(capture.run, nullptr);
  GlyphDrawContext draw{arena, {}, transform, false};
  const auto cold = RecordAtlasGlyphRun(*capture.run, draw);
  auto batch = std::move(*capture.run).TakeBatch();
  ASSERT_EQ(batch.quads.size(), 2u);
  const auto* original = batch.quads.data();
  const auto lookups = Lookups();
  class AppendingTarget final : public RecordingGlyphDrawTarget {
   public:
    explicit AppendingTarget(const GlyphRect* expected) : expected_(expected) {}
    bool TryAppendDirect(const DirectGlyphDraw& incoming) override {
      EXPECT_EQ(incoming.quads.data(), expected_);
      ++appends;
      return true;
    }
    int appends = 0;

   private:
    const GlyphRect* expected_;
  } appending(original);
  ASSERT_TRUE(ReplayDirectA8(*atlas, batch, paint, draw, appending));
  EXPECT_EQ(appending.appends, 1);
  EXPECT_TRUE(appending.atlas_draws.empty());

  for (bool linear : {false, true}) {
    draw.linear_filter = linear;
    RecordingGlyphDrawTarget target;
    ASSERT_TRUE(ReplayDirectA8(*atlas, batch, paint, draw, target));
    ASSERT_EQ(target.atlas_draws.size(), 1u);
    const auto& hot = target.atlas_draws.front();
    EXPECT_EQ(hot.draw->GetTransform(), cold.draw->GetTransform());
    EXPECT_EQ(hot.layer_bounds, cold.layer_bounds);
    EXPECT_EQ(hot.blend_mode, cold.blend_mode);
    EXPECT_EQ(hot.has_coverage, cold.has_coverage);
    EXPECT_EQ(hot.source_opaque, cold.source_opaque);
    EXPECT_EQ(batch.quads.data(), original);
    EXPECT_EQ(batch.quads.size(), 2u);
    EXPECT_EQ(Lookups(), lookups);
  }
}

TEST_F(PreparedTextCacheTest, SharesIndependentPinsAndRebuildsAfterEviction) {
  Frame();
  Frame();
  auto other = Surface(1.f);
  Draw(surface->LockCanvas());
  auto* canvas = other->LockCanvas();
  Draw(canvas);
  EXPECT_EQ(atlas->TilePinCount(0), 2u);
  EXPECT_EQ(Lookups(), 4u);
  Finish(canvas, *other);
  EXPECT_EQ(atlas->TilePinCount(0), 1u);
  atlas->PurgeIdleRes(0, true);
  EXPECT_EQ(atlas->GetStats().live_group_count, 1u);
  surface.reset();
  EXPECT_EQ(atlas->TilePinCount(0), 0u);
  const auto generation = atlas->Generation();
  atlas->PurgeIdleRes(0, true);
  ASSERT_GT(atlas->Generation(), generation);
  surface = std::move(other);
  Frame();
  EXPECT_EQ(Lookups(), 6u);
  EXPECT_EQ(gpu.device()->last_instance_counts(), std::vector<uint32_t>{2});
  Frame();
  EXPECT_EQ(Lookups(), 6u);
  manager->PurgeIdleRes(1, true);
  EXPECT_EQ(cache->BytesUsed(), 0u);
}

TEST_F(PreparedTextCacheTest, RebuildsTheSameBlobForEachNewContext) {
  Frame();
  Frame();
  const auto original_bytes = cache->BytesUsed();
  ASSERT_GT(original_bytes, 0u);
  for (size_t budget : {128u * 1024, 256u * 1024}) {
    FakeGPUContext other;
    ASSERT_TRUE(other.Init());
    auto* other_manager = other.GetAtlasManager();
    auto& other_cache = other_manager->GetPreparedTextCache();
    other_cache.SetBudget(budget);
    EXPECT_EQ(other_cache.BytesUsed(), 0u);
    GPUSurfaceDescriptor desc;
    desc.width = desc.height = 320;
    desc.content_scale = 1.f;
    auto target = other.CreateSurface(&desc);
    ASSERT_TRUE(target);
    for (int i = 0; i < 3; ++i) {
      auto* canvas = target->LockCanvas();
      Draw(canvas);
      Finish(canvas, *target);
      EXPECT_EQ(other.device()->last_instance_counts(),
                std::vector<uint32_t>{2});
      Frame();
    }
    const auto stats = other_manager->GetAtlas(AtlasFormat::A8)->GetStats();
    EXPECT_EQ(stats.glyph_hits + stats.glyph_misses, 4u);
    EXPECT_GT(other_cache.BytesUsed(), 0u);
    EXPECT_LE(other_cache.BytesUsed(), budget);
    other_cache.SetBudget(0);
    EXPECT_EQ(other_cache.BytesUsed(), 0u);
    EXPECT_EQ(cache->BytesUsed(), original_bytes);
    EXPECT_EQ(Lookups(), 4u);
  }
}

TEST_F(PreparedTextCacheTest, ColorSamplerAndDensityAreEvaluatedOnEachDraw) {
  Frame();
  Frame();
  paint.SetColor(0x80FF0080);
  gpu.SetEnableTextLinearFilter(!gpu.IsEnableTextLinearFilter());
  Frame();
#if defined(SKITY_WIN)
  EXPECT_EQ(Lookups(), 6u);
#else
  EXPECT_EQ(Lookups(), 4u);
#endif
  auto other = Surface(2.f);
  auto before = Lookups();
  auto* canvas = other->LockCanvas();
  Draw(canvas);
  Finish(canvas, *other);
  EXPECT_EQ(Lookups(), before + 2);
  EXPECT_EQ(gpu.device()->last_instance_counts(), std::vector<uint32_t>{2});
}

TEST_F(PreparedTextCacheTest, ReplaysDefaultPaintAcrossAntiAliasChanges) {
  paint = Paint{};
  ASSERT_FALSE(paint.IsAntiAlias());
  Frame();
  const auto index = cache->BytesUsed();
  ASSERT_GT(index, 0u);
  Frame();
  const auto prepared = cache->BytesUsed();
  ASSERT_GT(prepared, index);
  const auto uploads = atlas->GetStats().upload_calls;
  for (bool aa : {false, true, false}) {
    SCOPED_TRACE(aa);
    paint.SetAntiAlias(aa);
    Frame();
    EXPECT_EQ(Lookups(), 4u);
    EXPECT_EQ(atlas->GetStats().upload_calls, uploads);
    EXPECT_EQ(cache->BytesUsed(), prepared);
    EXPECT_EQ(gpu.device()->last_instance_counts(), std::vector<uint32_t>{2});
  }
}

TEST_F(PreparedTextCacheTest, BypassesUnsupportedStatesAndInputs) {
  auto* canvas = surface->LockCanvas();
  auto draw = [&] { canvas->DrawTextBlob(blob, 0, 40, paint); };
  canvas->DrawTextBlob(blob.get(), 0, 40, paint);
  canvas->Save();
  canvas->Scale(1.0001f, 1);
  draw();
  canvas->Restore();
  canvas->SaveLayer(Rect::MakeWH(100, 100), Paint{});
  draw();
  canvas->Restore();
  paint.SetStyle(Paint::kStroke_Style);
  draw();
  paint.SetStyle(Paint::kFill_Style);
  paint.SetFontThreshold(10.f);
  draw();
  paint.SetFontThreshold(256.f);
  blob = MakeBlob(std::vector<GlyphID>(65));
  draw();
  blob = std::make_shared<TextBlob>(
      std::vector<TextRun>{TextRun(font, {0, 1}, {0.f, 10.f})});
  draw();
  blob = std::make_shared<TextBlob>(std::vector<TextRun>{
      TextRun(font, {0}, {1.f}, {0.f}), TextRun(font, {1}, {2.f}, {1.f})});
  draw();
  EXPECT_EQ(cache->BytesUsed(), 0u);
  Finish(canvas, *surface);
}

TEST_F(PreparedTextCacheTest, AntiAliasChangesNeverReplayMixedPathFallback) {
  auto face = std::make_shared<GlyphTestTypeface>(
      std::vector<TestGlyphSpec>{{}, {600.f, 20.f, true}});
  font = Font(face, 20);
  blob = MakeBlob({0, 1});
  paint = Paint{};
  Frame();
  const auto index = cache->BytesUsed();
  ASSERT_GT(index, 0u);
  Frame();
  paint.SetAntiAlias(true);
  Frame();
  EXPECT_GT(face->state->path_requests, 0u);
  EXPECT_EQ(face->state->image_requests[1], 3u);
  EXPECT_EQ(cache->BytesUsed(), index);
}

TEST_F(PreparedTextCacheTest, NoPartialBatchForSpacesOrMultipleGroups) {
  blob = MakeBlob({0, 2, 1});
  Frame();
  size_t index = cache->BytesUsed();
  Frame();
  Frame();
  EXPECT_EQ(cache->BytesUsed(), index);
  EXPECT_EQ(gpu.device()->last_instance_counts(), std::vector<uint32_t>{2});
  cache->Clear();
  TestGlyphSpec spec{256, 256};
  spec.fixed_image = true;
  font = Font(
      std::make_shared<GlyphTestTypeface>(std::vector<TestGlyphSpec>(17, spec)),
      20);
  blob =
      MakeBlob({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 0});
  Frame();
  Frame();
  EXPECT_EQ(cache->BytesUsed(), index);
  auto before = Lookups();
  Frame();
  EXPECT_EQ(Lookups(), before + 18);
  EXPECT_EQ(gpu.device()->last_instance_counts().size(), 3u);
}

TEST_F(PreparedTextCacheTest, NoPublicationOnSamplerOrUploadFailure) {
  auto& io = gpu.device()->GetState();
  gpu.SetEnableTextLinearFilter(false);
  Frame();
  size_t index = cache->BytesUsed();
  gpu.SetEnableTextLinearFilter(true);
  io.fail_sampler = true;
  Frame();
  EXPECT_EQ(cache->BytesUsed(), index);
  io.fail_sampler = false;
  Frame();
  EXPECT_GT(cache->BytesUsed(), index);
  // Make a previously unused glyph dirty before the next cache hit.
  auto result = atlas->GetGlyphRegion(font, PackedGlyphID(1), paint, false, 2.f,
                                      Matrix{});
  ASSERT_TRUE(result.IsReady());
  auto before = Lookups();
  io.fail_blit_pass = true;
  Frame();
  EXPECT_EQ(atlas->GetStats().upload_failures, 1u);
  EXPECT_EQ(Lookups(), before);
  EXPECT_EQ(cache->BytesUsed(), index);
  io.fail_blit_pass = false;
  Frame();
  EXPECT_EQ(Lookups(), before + 2);
  EXPECT_EQ(gpu.device()->last_instance_counts(), std::vector<uint32_t>{2});
}

TEST_F(PreparedTextCacheTest, PurgeDuringSubmissionCannotRepublishOldData) {
  class PurgingTarget final : public RecordingGlyphDrawTarget {
   public:
    explicit PurgingTarget(AtlasManager& manager) : manager_(manager) {}
    void SubmitAtlas(const GlyphAtlasDraw& operation) override {
      RecordingGlyphDrawTarget::SubmitAtlas(operation);
      manager_.GetPreparedTextCache().SetBudget(0);
      manager_.GetPreparedTextCache().SetBudget(4096);
    }

   private:
    AtlasManager& manager_;
  } target(*manager);

  ArenaAllocator arena;
  GlyphRunBuildContext build{*manager, arena, 1.f, Matrix{}};
  GlyphDrawContext draw{arena, {}, {}, false};
  const auto& run = blob->GetTextRun().front();
  GlyphRunInput input{2,
                      run.GetGlyphInfo().data(),
                      {0, 0, 0, 1},
                      run.GetPosX().data(),
                      run.GetPosY().data(),
                      font};
  for (bool hot : {false, true}) {
    auto* canvas = surface->LockCanvas();
    canvas->DrawTextBlob(blob, 0, 0, paint);
    Finish(canvas, *surface);
    if (hot) {
      canvas = surface->LockCanvas();
      canvas->DrawTextBlob(blob, 0, 0, paint);
      Finish(canvas, *surface);
    }
    PreparedTextCapture capture;
    bool recorded =
        cache->TryRecord(blob, 0, 0, paint, build, draw, target, capture);
    ASSERT_EQ(recorded, hot);
    if (!recorded) {
      ASSERT_EQ(capture.count, 2u);
      cache->BuildAndRecord(input, paint, build, draw, target, capture);
    }
    ASSERT_EQ(cache->BytesUsed(), 0u);
    EXPECT_EQ(atlas->TilePinCount(0), 1u);
    arena.Reset();
    EXPECT_EQ(atlas->TilePinCount(0), 0u);
  }
  EXPECT_EQ(target.atlas_draws.size(), 2u);
}

TEST_F(PreparedTextCacheTest, BoundedAdmissionCooldownAndIdlePurge) {
  cache->SetBudget(0);
  Frame();
  EXPECT_EQ(cache->BytesUsed(), 0u);
  cache->SetBudget(128);
  Frame();
  EXPECT_EQ(cache->BytesUsed(), 0u);
  cache->SetBudget(4096);
  for (int i = 0; i < 4; ++i) {
    Frame(10.f + i);
  }
  EXPECT_FALSE(cache->Enabled());
  for (int i = 0; i < 24; ++i) {
    EXPECT_FALSE(cache->Enabled());
    Frame();
  }
  EXPECT_TRUE(cache->Enabled());
  std::vector<std::shared_ptr<TextBlob>> blobs;
  for (int i = 0; i < 40; ++i) {
    blobs.push_back(MakeBlob(std::vector<GlyphID>(32, 0)));
  }
  for (int i = 0; i < 3; ++i) {
    auto* canvas = surface->LockCanvas();
    for (auto& b : blobs) {
      blob = b;
      Draw(canvas);
      EXPECT_LE(cache->BytesUsed(), 4096u);
    }
    Finish(canvas, *surface);
    uint32_t count = 0;
    for (auto instances : gpu.device()->last_instance_counts()) {
      count += instances;
    }
    EXPECT_EQ(count, 1280u);
  }
  EXPECT_GT(cache->BytesUsed(), 1024u);
  for (int i = 0; i < 60; ++i) {
    manager->ClearExtraRes();
  }
  EXPECT_EQ(cache->BytesUsed(), 0u);
  Frame();
  EXPECT_GT(cache->BytesUsed(), 0u);
  cache->SetBudget(0);
  EXPECT_EQ(cache->BytesUsed(), 0u);
}

}  // namespace
}  // namespace skity::test
