// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <cmath>
#include <skity/text/text_blob.hpp>
#include <vector>

#include "src/render/text/atlas/atlas_manager.hpp"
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
  paint.SetAntiAlias(false);
  draw();
  paint.SetAntiAlias(true);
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
