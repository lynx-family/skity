// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <algorithm>
#include <limits>
#include <numeric>

#include "src/render/hw/draw/hw_dynamic_text_draw.hpp"
#include "src/render/text/atlas_glyph_run.hpp"
#include "test/ut/gpu/fake_gpu_context.hpp"
#include "test/ut/text/glyph_test_typeface.hpp"
#include "test/ut/text/recording_glyph_draw_target.hpp"

namespace skity::test {
namespace {

constexpr size_t kMiB = 1024 * 1024;

// Including the atlas padding, two of these glyphs cannot share a tile in
// either dimension. Tile counts are independent of platform font metrics.
std::shared_ptr<GlyphTestTypeface> TileFace(
    size_t count, GlyphFormat format = GlyphFormat::A8) {
  const float side = format == GlyphFormat::A8 ? 256.f : 128.f;
  TestGlyphSpec spec{side, side, false, format};
  spec.fixed_image = true;
  return std::make_shared<GlyphTestTypeface>(
      std::vector<TestGlyphSpec>(count, spec));
}

AtlasGlyphResult Lookup(Atlas& atlas, const Font& font, GlyphID glyph,
                        bool sdf = false) {
  return atlas.GetGlyphRegion(font, PackedGlyphID(glyph), Paint{}, sdf, 1.f,
                              Matrix{});
}

void Fill(Atlas& atlas, const Font& font, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i) {
    ASSERT_TRUE(Lookup(atlas, font, i).IsReady()) << i;
  }
}

struct Page {
  explicit Page(uint32_t count, GlyphID first = 0)
      : ids(count), x(count, 8.f), y(count, 40.f) {
    std::iota(ids.begin(), ids.end(), first);
  }
  void Draw(Canvas& canvas, const Font& font) const {
    canvas.DrawGlyphs(ids.size(), ids.data(), x.data(), y.data(), font,
                      Paint{});
  }
  size_t Record(AtlasManager& manager, ArenaAllocator& arena, const Font& font,
                bool sdf = false) const {
    Paint paint;
    paint.SetSDFForSmallText(sdf);
    GlyphRunOptions options;
    options.sdf = sdf;
    auto runs =
        GlyphRunBuilder::Build({static_cast<uint32_t>(ids.size()), ids.data(),
                                Point{0, 0, 0, 1}, x.data(), y.data(), font},
                               paint, {manager, arena, 1.f, Matrix{}, options});
    RecordingGlyphDrawTarget target;
    for (auto* run : runs) {
      run->Record({arena, Matrix{}, Matrix{}, false}, target);
    }
    EXPECT_TRUE(target.path_draws.empty());
    EXPECT_TRUE(target.drawable_draws.empty());
    return target.atlas_draws.size();
  }
  std::vector<GlyphID> ids;
  std::vector<float> x;
  std::vector<float> y;
};

std::unique_ptr<GPUSurface> MakeSurface(FakeGPUContext& gpu) {
  GPUSurfaceDescriptor desc;
  desc.width = desc.height = 320;
  return gpu.CreateSurface(&desc);
}

void Flush(Canvas& canvas, GPUSurface& surface) {
  canvas.Flush();
  surface.Flush();
}

TEST(AtlasManagerTest, StaticPagesHaveOneDrawPerGroupAndNoWarmFrameChurn) {
  for (uint32_t count : {19u, 37u, 18u}) {
    const bool sdf = count == 18;
    SCOPED_TRACE(count);
    auto face = TileFace(count);
    Font font(face, sdf ? 60.f : 20.f);
    FakeGPUContext gpu;
    ASSERT_TRUE(gpu.Init());
    auto* manager = gpu.GetAtlasManager();
    auto& atlas = *manager->GetAtlas(AtlasFormat::A8);
    auto& device = *gpu.device();
    auto& io = device.GetState();
    auto surface = MakeSurface(gpu);
    const uint32_t groups = (count + 15) / 16;
    Page page(count);

    for (int frame = 0; frame <= 5; ++frame) {
      SCOPED_TRACE(frame);
      const auto before = atlas.GetStats();
      const auto copies = io.upload_calls;
      const auto creates = device.texture_count();
      const auto destroys = io.texture_destroys;
      if (sdf) {
        ArenaAllocator arena;
        EXPECT_EQ(page.Record(*manager, arena, font, true), groups);
        arena.Reset();
        manager->ClearExtraRes();
      } else {
        auto* canvas = surface->LockCanvas();
        page.Draw(*canvas, font);
        Flush(*canvas, *surface);
        std::vector<uint32_t> expected(groups, 16);
        expected.back() = count - (groups - 1) * 16;
        EXPECT_EQ(device.last_instance_counts(), expected);
      }
      const auto after = atlas.GetStats();
      EXPECT_EQ(after.live_bitmap_count, count);
      EXPECT_EQ(after.live_group_count, groups);
      EXPECT_EQ(after.cpu_backing_bytes, count * kMiB / 4);
      EXPECT_EQ(after.committed_gpu_bytes, ((count + 3) / 4) * kMiB);
      EXPECT_EQ(after.allocated_gpu_bytes, after.committed_gpu_bytes);
      EXPECT_EQ(after.glyph_misses - before.glyph_misses, frame ? 0u : count);
      EXPECT_EQ(after.glyph_hits - before.glyph_hits, frame ? count : 0u);
      EXPECT_EQ(after.upload_calls - before.upload_calls, frame ? 0u : count);
      EXPECT_EQ(io.upload_calls - copies, frame ? 0u : count);
      if (frame) {
        EXPECT_EQ(device.texture_count(), creates);
        EXPECT_EQ(io.texture_destroys, destroys);
      }
    }
    for (auto requests : face->state->image_requests) {
      EXPECT_EQ(requests, 1u);
    }
  }
}

TEST(AtlasManagerTest, PackedCJKPagesPreserveEveryCachedRegion) {
  auto face = Typeface::MakeFromFile(SKITY_FONT_DIR
                                     "fonts/resources/NotoSansCJK-Regular.ttc");
  ASSERT_TRUE(face);
  Font font(face, 66.f);
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto& manager = *gpu.GetAtlasManager();
  auto& atlas = *manager.GetAtlas(AtlasFormat::A8);
  std::vector<GlyphID> ids;
  std::vector<GlyphRegion> inserted;
  Unichar c = 0x4e00;
  for (size_t tiles : {19u, 37u}) {
    // Rasterizer bounds vary by platform. Fill to the same physical page sizes.
    while (atlas.GetStats().live_bitmap_count < tiles && c < 0x9fff) {
      const auto id = face->UnicharToGlyph(c++);
      if (!id) {
        continue;
      }
      auto result = Lookup(atlas, font, id);
      ASSERT_TRUE(result.IsReady());
      ids.push_back(id);
      inserted.push_back(result.region);
    }
    ASSERT_EQ(atlas.GetStats().live_bitmap_count, tiles);
    ASSERT_GT(ids.size(), tiles);
    Page page(ids.size());
    page.ids = ids;
    ArenaAllocator arena;
    const size_t groups = (tiles + 15) / 16;
    ASSERT_EQ(page.Record(manager, arena, font), groups);
    arena.Reset();
    manager.ClearExtraRes();
    const auto warm = atlas.GetStats();
    for (size_t i = 0; i < ids.size(); ++i) {
      auto hit = Lookup(atlas, font, ids[i]);
      ASSERT_TRUE(hit.IsReady());
      EXPECT_EQ(hit.region.index_in_group, inserted[i].index_in_group);
      EXPECT_EQ(hit.region.loc, inserted[i].loc);
      EXPECT_EQ(hit.region.origin_x, inserted[i].origin_x);
      EXPECT_EQ(hit.region.origin_y, inserted[i].origin_y);
    }
    EXPECT_EQ(page.Record(manager, arena, font), groups);
    EXPECT_EQ(atlas.GetStats().glyph_misses, warm.glyph_misses);
    EXPECT_EQ(atlas.GetStats().upload_calls, warm.upload_calls);
  }
}

TEST(AtlasManagerTest, PreparedTilesValidateBeforePinningAndSurviveRecycling) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto& atlas = *gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
  Font font(TileFace(17), 20);
  const auto original = atlas.Generation();
  Fill(atlas, font, 16);
  EXPECT_EQ(atlas.Generation(), original);
  ArenaAllocator first, second;
  EXPECT_FALSE(atlas.UsePreparedTiles(0, 0, first));
  EXPECT_FALSE(atlas.UsePreparedTiles(1, 1, first));
  EXPECT_FALSE(atlas.UsePreparedTiles(0, 1 | (uint64_t{1} << 16), first));
  EXPECT_EQ(atlas.GroupPinCount(0), 0u);

  ASSERT_TRUE(atlas.UsePreparedTiles(0, 3, first));
  ASSERT_TRUE(atlas.UsePreparedTiles(0, 3, first));
  ASSERT_TRUE(atlas.UsePreparedTiles(0, 1, second));
  EXPECT_EQ(atlas.TilePinCount(0), 2u);
  EXPECT_EQ(atlas.TilePinCount(1), 1u);
  second.Reset();
  atlas.ClearExtraRes();
  atlas.ClearExtraRes();
  atlas.PurgeIdleRes(1, true);
  EXPECT_EQ(atlas.Generation(), original);
  auto replacement = Lookup(atlas, font, 16);
  ASSERT_TRUE(replacement.IsReady());
  EXPECT_EQ(replacement.region.index_in_group, 2u);
  EXPECT_GT(atlas.Generation(), original);
  const auto reused = atlas.Generation();
  first.Reset();
  atlas.ClearExtraRes();
  atlas.PurgeIdleRes(1, true);
  EXPECT_GT(atlas.Generation(), reused);
  EXPECT_FALSE(atlas.UsePreparedTiles(0, 1, first));
}

TEST(AtlasManagerTest, PreparedTileMaskCoversLastLargeAtlasSlot) {
  FakeGPUDevice device;
  Atlas atlas(AtlasFormat::A8, &device, true);
  ArenaAllocator arena;
  Font font(TileFace(64), 20);
  Fill(atlas, font, 63);
  const uint64_t mask = uint64_t{1} << 63;
  EXPECT_FALSE(atlas.UsePreparedTiles(0, mask | 1, arena));
  EXPECT_EQ(arena.GetFinalizersCount(), 0u);
  EXPECT_EQ(atlas.GroupPinCount(0), 0u);

  ASSERT_TRUE(Lookup(atlas, font, 63).IsReady());
  EXPECT_FALSE(atlas.UsePreparedTiles(0, 0, arena));
  EXPECT_EQ(arena.GetFinalizersCount(), 0u);
  ASSERT_TRUE(atlas.UsePreparedTiles(0, mask, arena));
  EXPECT_EQ(atlas.TilePinCount(63), 1u);
  EXPECT_EQ(atlas.TilePinCount(0), 0u);
  ASSERT_TRUE(
      atlas.UsePreparedTiles(0, std::numeric_limits<uint64_t>::max(), arena));
  EXPECT_EQ(arena.GetFinalizersCount(), 1u);
  for (uint32_t i = 0; i < 64; ++i) {
    EXPECT_EQ(atlas.TilePinCount(i), 1u) << i;
  }
  arena.Reset();
  for (uint32_t i = 0; i < 64; ++i) {
    EXPECT_EQ(atlas.TilePinCount(i), 0u) << i;
  }
}

TEST(AtlasManagerTest, PreparedTilesRefreshOnlyRequestedTilesAcrossFrames) {
  Atlas atlas(AtlasFormat::A8, nullptr, false, [] { return 0; });
  Font font(TileFace(22), 20);
  Fill(atlas, font, 20);
  ArenaAllocator arena;
  ASSERT_TRUE(atlas.UsePreparedTiles(1, 0b0011, arena));
  atlas.ClearExtraRes();
  atlas.ClearExtraRes();

  // Group 1 has tiles 16..19. An invalid mask must neither pin 19 nor
  // refresh 17. The valid replay touches an existing pin and a new one.
  EXPECT_FALSE(atlas.UsePreparedTiles(1, 0b11010, arena));
  ASSERT_TRUE(atlas.UsePreparedTiles(1, 0b0101, arena));
  ASSERT_TRUE(atlas.PinTile(18, arena));
  EXPECT_EQ(arena.GetFinalizersCount(), 1u);
  EXPECT_EQ(atlas.GroupPinCount(1), 1u);
  EXPECT_EQ(atlas.TilePinCount(16), 1u);
  EXPECT_EQ(atlas.TilePinCount(17), 1u);
  EXPECT_EQ(atlas.TilePinCount(18), 1u);
  EXPECT_EQ(atlas.TilePinCount(19), 0u);
  arena.Reset();

  // After release, only tiles 17 and 19 are old enough to recycle in group 1.
  ASSERT_TRUE(atlas.PinGroup(0, arena));
  EXPECT_EQ(Lookup(atlas, font, 20).region.index_in_group, 17u);
  EXPECT_EQ(Lookup(atlas, font, 21).region.index_in_group, 19u);
}

TEST(AtlasManagerTest, PreparedReplayRefreshesIdleDeadlineWithinFrameZero) {
  uint64_t now = 10000;
  Atlas atlas(AtlasFormat::A8, nullptr, false, [&] { return now; });
  Font font(TileFace(17), 20);
  Fill(atlas, font, 17);
  ArenaAllocator arena;
  ASSERT_TRUE(atlas.UsePreparedTiles(0, 1, arena));
  now = 10500;
  ASSERT_TRUE(atlas.UsePreparedTiles(0, 1, arena));
  arena.Reset();
  atlas.ClearExtraRes();
  atlas.ClearExtraRes();

  // Both groups were first touched at 10000, not at the clock's epoch.
  now = 11999;
  atlas.ClearExtraRes();
  EXPECT_EQ(atlas.GetStats().reclaimed_groups, 0u);

  // Keep group 1 active. Group 0's 2 s deadline starts at its last replay.
  now = 12499;
  ASSERT_TRUE(Lookup(atlas, font, 16).IsReady());
  atlas.ClearExtraRes();
  EXPECT_EQ(atlas.GetStats().reclaimed_groups, 0u);
  now = 12500;
  atlas.ClearExtraRes();
  EXPECT_EQ(atlas.GetStats().reclaimed_groups, 1u);
}

TEST(AtlasManagerTest, FrameSharesUploadPassAcrossDrawsFormatsAndGroups) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto surface = MakeSurface(gpu);
  Font mask(TileFace(18), 20);
  Font color(TileFace(1, GlyphFormat::RGBA32), 20);
  auto& io = gpu.device()->GetState();
  for (int frame = 0; frame < 2; ++frame) {
    auto* canvas = surface->LockCanvas();
    Page(17).Draw(*canvas, mask);
    Page(1).Draw(*canvas, color);
    Page(1, 17).Draw(*canvas, mask);
    EXPECT_EQ(io.upload_calls, frame ? 19u : 0u);
    EXPECT_EQ(io.submit_calls, static_cast<uint32_t>(frame));
    auto* a8 = gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
    ASSERT_NE(a8->GetGPUTexture(1)[0], nullptr);
    Flush(*canvas, *surface);
    EXPECT_EQ(io.texture_upload_passes, 1u);
    EXPECT_EQ(io.upload_calls, 19u);
    EXPECT_EQ(io.uploads_before_first_render_pass, 19u);
    EXPECT_EQ(io.submit_calls, static_cast<uint32_t>(frame + 1));
  }
}

TEST(AtlasManagerTest, FirstConsumerUploadsSharedTilesButNotUnrelatedTiles) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto a = MakeSurface(gpu);
  auto b = MakeSurface(gpu);
  Font font(TileFace(3), 20);
  auto& io = gpu.device()->GetState();
  auto* first = a->LockCanvas();
  Page(2).Draw(*first, font);
  auto* second = b->LockCanvas();
  Page(1).Draw(*second, font);  // Hit a tile that A has not submitted yet.
  Page(1, 2).Draw(*second, font);
  ASSERT_EQ(io.upload_calls, 0u);
  Flush(*second, *b);
  EXPECT_EQ(io.upload_calls, 2u);
  EXPECT_EQ(io.texture_upload_passes, 1u);
  Flush(*first, *a);
  EXPECT_EQ(io.upload_calls, 3u);
  EXPECT_EQ(io.texture_upload_passes, 2u);
  EXPECT_EQ(io.last_upload_x, 512u);
  EXPECT_EQ(io.submit_calls, 2u);
}

TEST(AtlasManagerTest, CleanPinPicksUpLaterWritesOnlyOnReuse) {
  for (bool reuse : {false, true}) {
    SCOPED_TRACE(reuse);
    FakeGPUContext gpu;
    ASSERT_TRUE(gpu.Init());
    auto first = MakeSurface(gpu);
    auto second = MakeSurface(gpu);
    Font large(TileFace(2), 20);
    Font small(std::make_shared<GlyphTestTypeface>(
                   std::vector<TestGlyphSpec>{{20, 20}}),
               20);
    auto& io = gpu.device()->GetState();
    auto* warm = first->LockCanvas();
    Page(1).Draw(*warm, large);
    Flush(*warm, *first);
    ASSERT_EQ(io.upload_calls, 1u);

    auto* a = first->LockCanvas();
    auto* b = second->LockCanvas();
    Page(1).Draw(*a, large);     // Pin clean tile 0.
    Page(1).Draw(*b, small);     // Append to tile 0 on the other surface.
    Page(1, 1).Draw(*a, large);  // Write tile 1 of the same group.
    if (reuse) {
      Page(1).Draw(*a, small);  // Reuse the existing pin for tile 0.
    }
    auto* atlas = gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
    ASSERT_EQ(atlas->TilePinCount(0), 2u);
    ASSERT_EQ(atlas->TilePinCount(1), 1u);
    Flush(*a, *first);
    EXPECT_EQ(io.upload_calls, reuse ? 3u : 2u);
    EXPECT_EQ(io.last_upload_x, 512u);
    Flush(*b, *second);
    EXPECT_EQ(io.upload_calls, 3u);
    EXPECT_EQ(io.texture_upload_passes, reuse ? 2u : 3u);
  }
}

TEST(AtlasManagerTest, SharedTileRetiresOnlyTheSubmittedWrites) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto a = MakeSurface(gpu);
  auto b = MakeSurface(gpu);
  Font font(std::make_shared<GlyphTestTypeface>(
                std::vector<TestGlyphSpec>(3, TestGlyphSpec{20, 20})),
            20);
  auto& io = gpu.device()->GetState();
  auto* first = a->LockCanvas();
  auto* second = b->LockCanvas();
  Page(1).Draw(*first, font);
  Page(1, 1).Draw(*second, font);
  Flush(*second, *b);
  ASSERT_EQ(io.upload_calls, 2u);
  EXPECT_EQ(io.texture_upload_passes, 1u);

  Page(1, 2).Draw(*first, font);
  io.fail_upload_call = 3;
  Flush(*first, *a);
  // A drops both draws. B's earlier submission is still valid.
  EXPECT_EQ(gpu.device()->last_render_pass_count(), 0u);
  EXPECT_EQ(io.submit_calls, 1u);
  EXPECT_EQ(io.upload_calls, 3u);
  io.fail_upload_call = 0;
  second = b->LockCanvas();
  Page(3).Draw(*second, font);
  Flush(*second, *b);
  EXPECT_EQ(io.upload_calls, 4u);
  EXPECT_EQ(gpu.device()->last_instance_counts(), std::vector<uint32_t>{3});
}

TEST(AtlasManagerTest, SparseFrameTouchesFirstAndLastTileInLargeGroup) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  gpu.SetLargerAtlasMask(1);
  auto a = MakeSurface(gpu);
  auto b = MakeSurface(gpu);
  Font font(TileFace(64), 20);
  auto* first = a->LockCanvas();
  Page(64).Draw(*first, font);
  auto* second = b->LockCanvas();
  Page(1).Draw(*second, font);
  Page(1, 63).Draw(*second, font);
  auto& io = gpu.device()->GetState();
  Flush(*second, *b);
  EXPECT_EQ(io.upload_calls, 2u);
  EXPECT_EQ(io.last_upload_x, 3u * 512);
  // Each tile reserves a one-pixel border outside the padded region.
  EXPECT_EQ(io.last_upload_y, 3u * 512 + 1);
  EXPECT_EQ(io.last_upload_height, 256u + Atlas_Padding);
  Flush(*first, *a);
  EXPECT_EQ(io.upload_calls, 64u);
  EXPECT_EQ(io.texture_upload_passes, 2u);
}

TEST(AtlasManagerTest, FrameRetriesAfterResourceCreationFails) {
  enum class Fault { kTexture, kCommandBuffer, kBlitPass };
  for (auto fault :
       {Fault::kTexture, Fault::kCommandBuffer, Fault::kBlitPass}) {
    SCOPED_TRACE(static_cast<int>(fault));
    FakeGPUContext gpu;
    ASSERT_TRUE(gpu.Init());
    Font font(TileFace(1), 20);
    auto surface = MakeSurface(gpu);
    auto& io = gpu.device()->GetState();
    auto* canvas = surface->LockCanvas();
    gpu.device()->set_fail_texture_creation(fault == Fault::kTexture);
    Page(1).Draw(*canvas, font);
    gpu.device()->set_fail_texture_creation(false);
    io.fail_command_buffer = fault == Fault::kCommandBuffer;
    io.fail_blit_pass = fault == Fault::kBlitPass;
    Flush(*canvas, *surface);
    EXPECT_EQ(io.upload_calls, 0u);
    EXPECT_EQ(io.submit_calls, 0u);
    EXPECT_EQ(gpu.device()->last_render_pass_count(), 0u);

    io.fail_command_buffer = io.fail_blit_pass = false;
    canvas = surface->LockCanvas();
    Page(1).Draw(*canvas, font);
    Flush(*canvas, *surface);
    EXPECT_EQ(io.upload_calls, 1u);
    EXPECT_EQ(io.submit_calls, 1u);
    EXPECT_EQ(gpu.device()->last_instance_counts(), std::vector<uint32_t>{1});
  }
}

TEST(AtlasManagerTest, FailedFrameLeavesAllUpdatesForAnotherSurface) {
  for (bool fail_submit : {false, true}) {
    SCOPED_TRACE(fail_submit);
    FakeGPUContext gpu;
    ASSERT_TRUE(gpu.Init());
    Font font(TileFace(2), 20);
    auto& atlas = *gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
    auto a = MakeSurface(gpu);
    auto b = MakeSurface(gpu);
    auto* first = a->LockCanvas();
    auto* second = b->LockCanvas();
    auto& io = gpu.device()->GetState();
    Page(2).Draw(*first, font);
    Page(2).Draw(*second, font);
    io.fail_upload_call = fail_submit ? 0 : 2;
    io.fail_submit = fail_submit;
    Flush(*second, *b);
    EXPECT_EQ(io.submit_calls, fail_submit ? 1u : 0u);
    EXPECT_EQ(atlas.GetStats().blit_submits, io.submit_calls);
    EXPECT_EQ(atlas.GetStats().upload_failures, 1u);
    EXPECT_EQ(atlas.GroupPinCount(0), 1u);
    EXPECT_EQ(io.upload_calls, 2u);
    io.fail_submit = false;
    io.fail_upload_call = 0;
    Flush(*first, *a);
    EXPECT_EQ(io.upload_calls, 4u);
    EXPECT_EQ(atlas.GroupPinCount(0), 0u);
    EXPECT_EQ(gpu.device()->last_instance_counts(), std::vector<uint32_t>{2});

    second = b->LockCanvas();
    Page(2).Draw(*second, font);
    Flush(*second, *b);
    EXPECT_EQ(io.upload_calls, 4u);
    EXPECT_EQ(io.texture_upload_passes, 2u);
  }
}

TEST(AtlasManagerTest, FailedCopyDropsMergedTextAndOtherDraws) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  gpu.SetEnableMergingDrawCall(true);
  auto surface = MakeSurface(gpu);
  Font font(std::make_shared<GlyphTestTypeface>(
                std::vector<TestGlyphSpec>(3, TestGlyphSpec{20, 20})),
            20);
  auto& io = gpu.device()->GetState();
  auto* canvas = surface->LockCanvas();
  Page(1).Draw(*canvas, font);
  Flush(*canvas, *surface);

  canvas = surface->LockCanvas();
  canvas->DrawRect(Rect::MakeWH(20, 20), Paint{});
  for (GlyphID i = 0; i < 3; ++i) {
    Page(1, i).Draw(*canvas, font);
  }
  io.fail_upload_call = 3;
  Flush(*canvas, *surface);
  // One resident glyph and two new writes to the same tile. Even the
  // successfully encoded copy belongs to the discarded command buffer.
  EXPECT_EQ(gpu.device()->last_render_pass_count(), 0u);
  EXPECT_EQ(io.submit_calls, 1u);
  EXPECT_EQ(io.upload_calls, 3u);
  EXPECT_EQ(io.last_upload_width, 512u);
  EXPECT_EQ(io.last_upload_height, 22u);
  EXPECT_EQ(io.texture_upload_passes, 2u);

  io.fail_upload_call = 0;
  canvas = surface->LockCanvas();
  for (GlyphID i = 0; i < 3; ++i) {
    Page(1, i).Draw(*canvas, font);
  }
  Flush(*canvas, *surface);
  EXPECT_EQ(io.upload_calls, 5u);
  EXPECT_EQ(io.submit_calls, 2u);
  EXPECT_EQ(gpu.device()->last_instance_counts(), std::vector<uint32_t>{3});
}

TEST(AtlasManagerTest, FailedSnapshotRetriesBothFormatsOnMainSurface) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto surface = MakeSurface(gpu);
  Font mask(TileFace(1), 20);
  Font color(TileFace(1, GlyphFormat::RGBA32), 20);
  auto* canvas = surface->LockCanvas();
  Page(1).Draw(*canvas, mask);
  Page(1).Draw(*canvas, color);

  GPURenderTargetDescriptor desc;
  desc.width = desc.height = 320;
  auto target = gpu.CreateRenderTarget(desc);
  ASSERT_TRUE(target);
  Page(1).Draw(*target->GetCanvas(), mask);
  Page(1).Draw(*target->GetCanvas(), color);
  auto& io = gpu.device()->GetState();
  io.fail_upload_call = 2;
  gpu.MakeSnapshot(std::move(target));
  EXPECT_EQ(gpu.device()->last_render_pass_count(), 0u);
  EXPECT_EQ(io.upload_calls, 2u);
  EXPECT_EQ(io.submit_calls, 0u);
  auto* a8 = gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
  auto* rgba = gpu.GetAtlasManager()->GetAtlas(AtlasFormat::RGBA32);
  EXPECT_EQ(a8->GetStats().blit_submits, 0u);
  EXPECT_EQ(rgba->GetStats().blit_submits, 0u);

  io.fail_upload_call = 0;
  Flush(*canvas, *surface);
  EXPECT_EQ(io.upload_calls, 4u);
  EXPECT_EQ(io.submit_calls, 1u);
  EXPECT_EQ(a8->GetStats().blit_submits, 1u);
  EXPECT_EQ(rgba->GetStats().blit_submits, 1u);
}

TEST(AtlasManagerTest, AbandonedWriterCanBeReusedByAnotherSurface) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  Font font(TileFace(1), 20);
  auto& io = gpu.device()->GetState();
  {
    auto a = MakeSurface(gpu);
    Page(1).Draw(*a->LockCanvas(), font);
  }
  EXPECT_EQ(io.upload_calls, 0u);
  auto b = MakeSurface(gpu);
  auto* canvas = b->LockCanvas();
  Page(1).Draw(*canvas, font);
  Flush(*canvas, *b);
  EXPECT_EQ(io.upload_calls, 1u);
  EXPECT_EQ(io.submit_calls, 1u);
  EXPECT_EQ(
      gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8)->GetStats().glyph_hits,
      1u);
}

TEST(AtlasManagerTest, InterleavedSurfacesReleaseOnlyTheirOwnPins) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  Font font(TileFace(33), 20);
  auto& atlas = *gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
  auto a = MakeSurface(gpu);
  auto b = MakeSurface(gpu);
  auto* pending = a->LockCanvas();
  Page(1).Draw(*pending, font);
  Page(1).Draw(*pending, font);
  EXPECT_EQ(atlas.GroupPinCount(0), 1u);

  auto* other = b->LockCanvas();
  Page(33).Draw(*other, font);
  EXPECT_EQ(atlas.GroupPinCount(0), 2u);
  Flush(*other, *b);
  EXPECT_EQ(atlas.GroupPinCount(0), 1u);
  EXPECT_EQ(atlas.GroupPinCount(1), 0u);
  std::weak_ptr<GPUTexture> protected_texture = atlas.GetGPUTexture(0)[0];

  for (int i = 0; i < 60; ++i) {
    other = b->LockCanvas();
    Page(1, 32).Draw(*other, font);
    Flush(*other, *b);
  }
  EXPECT_EQ(atlas.GetStats().live_group_count, 2u);
  EXPECT_EQ(atlas.GetGPUTexture(1)[0], nullptr);
  ASSERT_FALSE(protected_texture.expired());
  EXPECT_EQ(atlas.GetGPUTexture(0)[0], protected_texture.lock());

  Flush(*pending, *a);
  EXPECT_FALSE(gpu.device()->last_instance_counts().empty());
  EXPECT_EQ(atlas.GroupPinCount(0), 0u);
  EXPECT_EQ(atlas.GetStats().live_group_count, 1u);
  EXPECT_EQ(atlas.GetGPUTexture(0)[0], nullptr);
  EXPECT_TRUE(protected_texture.expired());
}

TEST(AtlasManagerTest, AbandonedSurfaceAndDiscardedFrameReleasePins) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto& atlas = *gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
  Font font(TileFace(1), 20);
  for (bool discard : {false, true}) {
    auto surface = MakeSurface(gpu);
    auto* canvas = surface->LockCanvas();
    Page(1).Draw(*canvas, font);
    ASSERT_EQ(atlas.GroupPinCount(0), 1u);
    if (discard) {
      auto& io = gpu.device()->GetState();
      const auto submits = io.submit_calls;
      io.fail_command_buffer = true;
      Flush(*canvas, *surface);
      EXPECT_EQ(io.submit_calls, submits);
      io.fail_command_buffer = false;
    } else {
      surface.reset();
    }
    EXPECT_EQ(atlas.GroupPinCount(0), 0u);
    atlas.ClearExtraRes();
    atlas.PurgeIdleRes(1, true);
    EXPECT_EQ(atlas.GetStats().live_bitmap_count, 0u);
  }
}

TEST(AtlasManagerTest, MidFrameSnapshotReleasesOnlyOffscreenPins) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  Font font(TileFace(38), 20);
  auto& atlas = *gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
  auto main = MakeSurface(gpu);
  auto* canvas = main->LockCanvas();
  Page(18).Draw(*canvas, font);
  ASSERT_EQ(atlas.GroupPinCount(0), 1u);
  ASSERT_EQ(atlas.GroupPinCount(1), 1u);

  GPURenderTargetDescriptor desc;
  desc.width = desc.height = 320;
  auto target = gpu.CreateRenderTarget(desc);
  ASSERT_TRUE(target);
  Page(20, 18).Draw(*target->GetCanvas(), font);
  ASSERT_TRUE(gpu.MakeSnapshot(std::move(target)));
  EXPECT_EQ(atlas.GetStats().live_group_count, 3u);
  EXPECT_EQ(atlas.GroupPinCount(0), 1u);
  EXPECT_EQ(atlas.GroupPinCount(1), 1u);
  EXPECT_EQ(atlas.GroupPinCount(2), 0u);
  Flush(*canvas, *main);
  EXPECT_EQ(atlas.GroupPinCount(0), 0u);
  EXPECT_EQ(atlas.GroupPinCount(1), 0u);
}

TEST(AtlasManagerTest, ArenaCanOutliveItsGPUContext) {
  ArenaAllocator arena;
  std::weak_ptr<GPUTexture> texture;
  std::weak_ptr<GPUSampler> sampler;
  {
    FakeGPUContext gpu;
    ASSERT_TRUE(gpu.Init());
    Font font(TileFace(1), 20);
    ASSERT_EQ(Page(1).Record(*gpu.GetAtlasManager(), arena, font), 1u);
    auto& atlas = *gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
    ASSERT_EQ(atlas.GroupPinCount(0), 1u);
    texture = atlas.GetGPUTexture(0)[0];
    sampler = atlas.GetGPUSampler(0);
  }
  EXPECT_FALSE(texture.expired());
  EXPECT_FALSE(sampler.expired());
  arena.Reset();
  EXPECT_TRUE(texture.expired());
  EXPECT_TRUE(sampler.expired());
  EXPECT_EQ(arena.GetFinalizersCount(), 0u);
}

TEST(AtlasManagerTest, FailedUploadsSkipDrawAndRetryOnlyDirtyTiles) {
  enum class Fault {
    kTexture,
    kCommandBuffer,
    kBlitPass,
    kSecondCopy,
    kSubmit
  };
  for (auto fault : {Fault::kTexture, Fault::kCommandBuffer, Fault::kBlitPass,
                     Fault::kSecondCopy, Fault::kSubmit}) {
    SCOPED_TRACE(static_cast<int>(fault));
    FakeGPUContext gpu;
    ASSERT_TRUE(gpu.Init());
    auto& manager = *gpu.GetAtlasManager();
    auto& atlas = *manager.GetAtlas(AtlasFormat::A8);
    auto& device = *gpu.device();
    auto& io = device.GetState();
    Page page(2);
    Font font(TileFace(2), 20);
    ArenaAllocator arena;
    device.set_fail_texture_creation(fault == Fault::kTexture);
    io.fail_command_buffer = fault == Fault::kCommandBuffer;
    io.fail_blit_pass = fault == Fault::kBlitPass;
    io.fail_upload_call = fault == Fault::kSecondCopy ? 2 : 0;
    io.fail_submit = fault == Fault::kSubmit;
    EXPECT_EQ(page.Record(manager, arena, font), 0u);
    const bool encoded = fault == Fault::kSecondCopy || fault == Fault::kSubmit;
    EXPECT_EQ(io.upload_calls, encoded ? 2u : 0u);
    EXPECT_EQ(atlas.GetStats().upload_calls,
              encoded ? 2u : (fault == Fault::kTexture ? 1u : 0u));
    EXPECT_EQ(io.submit_calls, encoded ? 1u : 0u);
    EXPECT_EQ(atlas.GetStats().blit_submits, io.submit_calls);
    EXPECT_EQ(atlas.GetStats().upload_failures, 1u);
    EXPECT_EQ(atlas.GetStats().committed_gpu_bytes, kMiB);
    EXPECT_EQ(atlas.GetStats().allocated_gpu_bytes, encoded ? kMiB : 0u);
    const auto copies = io.upload_calls;
    const auto submits = io.submit_calls;

    arena.Reset();
    manager.ClearExtraRes();
    device.set_fail_texture_creation(false);
    io.fail_command_buffer = io.fail_blit_pass = io.fail_submit = false;
    io.fail_upload_call = 0;
    EXPECT_EQ(page.Record(manager, arena, font), 1u);
    const auto remaining = fault == Fault::kSecondCopy ? 1u : 2u;
    EXPECT_EQ(io.upload_calls, copies + remaining);
    EXPECT_EQ(io.last_upload_x, atlas.GetConfig().max_bitmap_size);
    EXPECT_EQ(io.submit_calls, submits + 1);
    EXPECT_EQ(page.Record(manager, arena, font), 1u);
    EXPECT_EQ(io.upload_calls, copies + remaining);
    EXPECT_EQ(io.submit_calls, submits + 1);
    EXPECT_EQ(atlas.GetStats().blit_submits, io.submit_calls);
    EXPECT_EQ(atlas.GetStats().glyph_misses, 2u);
    EXPECT_EQ(atlas.GetStats().upload_failures, 1u);
  }
}

TEST(AtlasManagerTest, SparseGroupReopensAtSlotZeroAfterActiveGroupFills) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  AtlasManager manager(gpu.device(), &gpu, [] { return 0; });
  Atlas& atlas = *manager.GetAtlas(AtlasFormat::A8);
  Font font(TileFace(33), 20);
  Fill(atlas, font, 17);
  ASSERT_TRUE(atlas.UploadAtlas(0));
  ASSERT_TRUE(atlas.UploadAtlas(1));
  auto active_texture = atlas.GetGPUTexture(1)[0];
  atlas.ClearExtraRes();
  ASSERT_EQ(Lookup(atlas, font, 16).region.index_in_group, 16u);
  atlas.PurgeIdleRes();
  EXPECT_FALSE(atlas.UploadAtlas(0));
  EXPECT_EQ(atlas.GetGPUTexture(0)[0], nullptr);
  EXPECT_EQ(atlas.GetGPUSampler(0), nullptr);
  for (auto i : {2u, std::numeric_limits<uint32_t>::max()}) {
    EXPECT_FALSE(atlas.UploadAtlas(i));
    EXPECT_EQ(atlas.GetGPUTexture(i)[0], nullptr);
    EXPECT_EQ(atlas.GetGPUSampler(i), nullptr);
  }
  EXPECT_TRUE(atlas.UploadAtlas(1));
  EXPECT_EQ(atlas.GetGPUTexture(1)[0], active_texture);
  {
    ArenaAllocator arena;
    EXPECT_EQ(Page(1, 16).Record(manager, arena, font), 1u);
  }
  for (uint32_t id = 17; id < 32; ++id) {
    EXPECT_EQ(Lookup(atlas, font, id).region.index_in_group, id);
  }
  auto reopened = Lookup(atlas, font, 32);
  ASSERT_TRUE(reopened.IsReady());
  EXPECT_EQ(reopened.region.index_in_group, 0u);
  ASSERT_TRUE(atlas.UploadAtlas(0));
  EXPECT_NE(atlas.GetGPUTexture(0)[0], nullptr);
  EXPECT_EQ(atlas.GetGPUTexture(0)[1], nullptr);
  auto misses = atlas.GetStats().glyph_misses;
  EXPECT_EQ(Lookup(atlas, font, 0).region.index_in_group, 1u);
  EXPECT_EQ(atlas.GetStats().glyph_misses, misses + 1);
  EXPECT_EQ(Lookup(atlas, font, 16).region.index_in_group, 16u);
  EXPECT_EQ(atlas.GetStats().glyph_misses, misses + 1);
}

class TestAtlasRun final : public AtlasGlyphRun {
 public:
  TestAtlasRun(Atlas& atlas, AtlasGlyphBatch batch)
      : AtlasGlyphRun(atlas, std::move(batch), Paint{}, false,
                      TextAtlasEffect::kA8Coverage) {}

 private:
  std::optional<AtlasGlyphDrawParams> GetDrawParams(
      const GlyphDrawContext&) const override {
    return AtlasGlyphDrawParams{Matrix{}, Matrix{}, Matrix{}, GeometryBounds(),
                                GPUFilterMode::kNearest};
  }
};

TEST(AtlasManagerTest, DirectAppendBorrowsBindingsAndDrawOwnsSnapshot) {
  FakeGPUDevice device;
  Atlas atlas(AtlasFormat::A8, &device, false);
  Font font(TileFace(5), 20);
  const auto glyph = Lookup(atlas, font, 0);
  ASSERT_TRUE(glyph.IsReady());
  ArenaAllocator arena;
  AtlasGlyphBatchBuilder builder(atlas, &arena);
  builder.Append(glyph.region, GlyphFormat::A8, Rect::MakeWH(10, 10));
  auto batches = builder.TakeBatches();
  ASSERT_EQ(batches.size(), 1u);
  batches.front().direct_a8 = true;
  TestAtlasRun run(atlas, std::move(batches.front()));
  GlyphDrawContext context{arena, {}, {}, false};

  class Target final : public RecordingGlyphDrawTarget {
   public:
    explicit Target(Atlas& atlas) : atlas_(atlas) {}
    bool TryAppendDirect(const DirectGlyphDraw& incoming) override {
      const auto& textures = atlas_.GetGPUTexture(0);
      const auto& sampler = atlas_.GetGPUSampler(0, incoming.params.filter);
      EXPECT_EQ(&incoming.textures, &textures);
      EXPECT_EQ(&incoming.sampler, &sampler);
      return !atlas_draws.empty() &&
             static_cast<HWDynamicTextDraw*>(atlas_draws.back().draw)
                 ->TryAppendDirect(incoming);
    }

   private:
    Atlas& atlas_;
  } target(atlas);

  ASSERT_TRUE(run.RecordChecked(context, target));
  ASSERT_TRUE(run.RecordChecked(context, target));
  ASSERT_EQ(target.atlas_draws.size(), 1u);
  ASSERT_EQ(atlas.GetGPUTexture(0)[1], nullptr);

  // Populating another slot changes the binding array, even when replaying
  // the same glyph. The first draw must still have its original bindings.
  Fill(atlas, font, 5);
  ASSERT_TRUE(run.RecordChecked(context, target));
  ASSERT_NE(atlas.GetGPUTexture(0)[1], nullptr);
  ASSERT_EQ(target.atlas_draws.size(), 2u);
  ASSERT_TRUE(run.RecordChecked(context, target));
  EXPECT_EQ(target.atlas_draws.size(), 2u);
}

TEST(AtlasManagerTest, MissingUsedTextureOrSamplerSkipsDraw) {
  FakeGPUDevice device;
  Atlas atlas(AtlasFormat::A8, &device, false);
  Font font(TileFace(1), 20);
  const auto glyph = Lookup(atlas, font, 0);
  ASSERT_TRUE(glyph.IsReady());
  ArenaAllocator arena;
  auto batch = [&](bool missing_slot) {
    AtlasGlyphBatchBuilder builder(atlas, &arena);
    builder.Append(glyph.region, GlyphFormat::A8, Rect::MakeWH(10, 10));
    if (missing_slot) {
      auto region = glyph.region;
      region.index_in_group = 12;  // Slot 3 has no texture.
      builder.Append(region, GlyphFormat::A8, Rect::MakeWH(10, 10));
    }
    return builder.TakeBatches().front();
  };
  auto sparse = batch(true);
  EXPECT_EQ(sparse.used_texture_mask, 0b1001);
  RecordingGlyphDrawTarget target;
  GlyphDrawContext draw{arena, {}, {}, false};
  TestAtlasRun(atlas, std::move(sparse)).Record(draw, target);
  EXPECT_TRUE(target.atlas_draws.empty());
  TestAtlasRun valid(atlas, batch(false));
  device.GetState().fail_sampler = true;
  valid.Record(draw, target);
  EXPECT_TRUE(target.atlas_draws.empty());
  device.GetState().fail_sampler = false;
  valid.Record(draw, target);
  EXPECT_EQ(target.atlas_draws.size(), 1u);
  auto nearest = atlas.GetGPUSampler(0);
  auto linear = atlas.GetGPUSampler(0, GPUFilterMode::kLinear);
  EXPECT_NE(nearest, linear);
  EXPECT_EQ(atlas.GetGPUSampler(0, static_cast<GPUFilterMode>(2)), nullptr);
  EXPECT_EQ(atlas.GetGPUSampler(0, static_cast<GPUFilterMode>(-1)), nullptr);
  device.GetState().fail_sampler = true;
  EXPECT_EQ(atlas.GetGPUSampler(0), nearest);
  EXPECT_EQ(atlas.GetGPUSampler(0, GPUFilterMode::kLinear), linear);
}

TEST(AtlasManagerTest, SDFSameBucketUsesRequestScaleOnHit) {
  Atlas atlas(AtlasFormat::A8, nullptr, false);
  auto face =
      std::make_shared<GlyphTestTypeface>(std::vector<TestGlyphSpec>{{20, 20}});
  const auto a = Lookup(atlas, Font(face, 48), 0, true);
  const auto b = Lookup(atlas, Font(face, 60), 0, true);
  ASSERT_TRUE(a.IsReady());
  ASSERT_TRUE(b.IsReady());
  EXPECT_EQ(a.region.loc, b.region.loc);
  EXPECT_EQ(a.region.index_in_group, b.region.index_in_group);
  EXPECT_FLOAT_EQ(a.region.scale, 48.f / 72);
  EXPECT_FLOAT_EQ(b.region.scale, 60.f / 72);
  EXPECT_LT(a.width * a.region.scale, b.width * b.region.scale);
  EXPECT_LT(a.height * a.region.scale, b.height * b.region.scale);
  EXPECT_EQ(atlas.GetStats().glyph_misses, 1u);
  EXPECT_EQ(atlas.GetStats().glyph_hits, 1u);
  EXPECT_EQ(face->state->image_requests[0], 1u);
}

TEST(AtlasManagerTest, FrameTTLExpiresAt60Or4) {
  for (bool burst : {false, true}) {
    SCOPED_TRACE(burst);
    Atlas atlas(AtlasFormat::A8, nullptr, false, [] { return 0; });
    const uint32_t count = burst ? 65 : 17;
    Font font(TileFace(count), 20);
    Fill(atlas, font, count);
    atlas.ClearExtraRes();
    const uint32_t deadline = burst ? 4 : 60;
    for (uint32_t age = 1; age <= deadline; ++age) {
      ASSERT_TRUE(Lookup(atlas, font, count - 1).IsReady());
      EXPECT_EQ(atlas.GetStats().reclaimed_groups, 0u) << age;
      atlas.ClearExtraRes();
    }
    EXPECT_EQ(atlas.GetStats().reclaimed_groups, 1u);
    EXPECT_LE(atlas.CommittedGPUTextureBytes(), atlas.SoftLimitBytes());
  }
}

TEST(AtlasManagerTest, BurstReclaimsNormalExpiredGroupsInSameFrame) {
  struct Age {
    uint32_t frames;
    uint64_t ms;
  };
  for (Age age : {Age{60, 0}, Age{2, 5000}}) {
    SCOPED_TRACE(age.frames);
    uint64_t now = 0;
    Atlas atlas(AtlasFormat::A8, nullptr, false, [&] { return now; });
    Font font(TileFace(65), 20);
    Fill(atlas, font, 64);
    ASSERT_EQ(atlas.CommittedGPUTextureBytes(), atlas.SoftLimitBytes());
    for (uint32_t frame = 0; frame < age.frames; ++frame) {
      atlas.ClearExtraRes();
    }

    // The fifth group pushes the atlas over budget as the first four expire.
    now = age.ms;
    ArenaAllocator pending;
    for (uint32_t group = 0; group < 4; ++group) {
      ASSERT_TRUE(atlas.PinGroup(group, pending));
    }
    ASSERT_TRUE(Lookup(atlas, font, 64).IsReady());
    pending.Reset();
    ASSERT_EQ(atlas.GetStats().live_group_count, 5u);
    ASSERT_GT(atlas.CommittedGPUTextureBytes(), atlas.SoftLimitBytes());
    atlas.ClearExtraRes();

    const auto stats = atlas.GetStats();
    EXPECT_EQ(stats.reclaimed_groups, 4u);
    EXPECT_EQ(stats.live_group_count, 1u);
    EXPECT_EQ(stats.live_bitmap_count, 1u);
    EXPECT_EQ(Lookup(atlas, font, 64).region.index_in_group, 64u);
    EXPECT_EQ(atlas.GetStats().glyph_hits, stats.glyph_hits + 1);
  }
}

TEST(AtlasManagerTest, BackwardClockDoesNotExpireIdleGroups) {
  uint64_t now = 1000;
  Atlas atlas(AtlasFormat::A8, nullptr, false, [&] { return now; });
  Fill(atlas, Font(TileFace(17), 20), 17);
  atlas.ClearExtraRes();
  atlas.ClearExtraRes();
  now = 999;
  atlas.ClearExtraRes();
  EXPECT_EQ(atlas.GetStats().live_group_count, 2u);
}

TEST(AtlasManagerTest, WallClockTTLRequiresTwoFramesAndTierDelay) {
  for (bool burst : {false, true}) {
    const uint64_t delay = burst ? 200 : 2000;
    for (uint64_t elapsed : {delay - 1, delay, uint64_t{5000}}) {
      SCOPED_TRACE(::testing::Message()
                   << "burst=" << burst << " elapsed=" << elapsed);
      uint64_t now = 0;
      Atlas atlas(AtlasFormat::A8, nullptr, false, [&] { return now; });
      const uint32_t count = burst ? 65 : 17;
      Font font(TileFace(count), 20);
      Fill(atlas, font, count);
      atlas.ClearExtraRes();
      now = elapsed;
      atlas.ClearExtraRes();  // Even five seconds cannot bypass the
                              // second-frame guard.
      EXPECT_EQ(atlas.GetStats().reclaimed_groups, 0u);
      // Leave one cold group so the count measures the time threshold alone.
      const uint32_t group_size = atlas.GetConfig().max_num_bitmap_per_atlas;
      for (uint32_t i = group_size; i < count; i += group_size) {
        ASSERT_TRUE(Lookup(atlas, font, i).IsReady());
      }
      atlas.ClearExtraRes();
      EXPECT_EQ(atlas.GetStats().reclaimed_groups, elapsed >= delay ? 1u : 0u);
    }
  }
}

TEST(AtlasManagerTest, EmptySurfaceFlushesAdvanceTTL) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto surface = MakeSurface(gpu);
  Font font(TileFace(17), 20);
  auto* canvas = surface->LockCanvas();
  Page(17).Draw(*canvas, font);
  Flush(*canvas, *surface);
  auto& atlas = *gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
  ASSERT_EQ(atlas.GetStats().live_group_count, 2u);
  for (int i = 0; i < 60; ++i) {
    canvas = surface->LockCanvas();
    canvas->DrawRect(Rect::MakeWH(8, 8), Paint{});
    Flush(*canvas, *surface);
  }
  EXPECT_EQ(atlas.GetStats().live_group_count, 1u);
}

TEST(AtlasManagerTest, FormatBudgetsAreIsolatedUntilFrameEnd) {
  for (uint8_t mask : {0, 1, 2, 3}) {
    SCOPED_TRACE(static_cast<int>(mask));
    FakeGPUContext gpu;
    ASSERT_TRUE(gpu.Init());
    gpu.SetLargerAtlasMask(mask);
    AtlasManager manager(gpu.device(), &gpu, [] { return 0; });
    Atlas& a = *manager.GetAtlas(AtlasFormat::A8);
    EXPECT_EQ(manager.SoftLimitBytes(), (mask & 1 ? 32 : 16) * kMiB);
    Atlas& b = *manager.GetAtlas(AtlasFormat::RGBA32);
    const size_t combined = (mask == 3 ? 48 : mask == 0 ? 24 : 36) * kMiB;
    EXPECT_EQ(manager.SoftLimitBytes(), combined);
    EXPECT_EQ(a.HardLimitBytes(), 2 * a.SoftLimitBytes());
    EXPECT_EQ(b.HardLimitBytes(), 2 * b.SoftLimitBytes());
    const uint32_t count_a = mask & 1 ? 128 : 64;
    const uint32_t count_b = mask & 2 ? 128 : 64;
    Font font_a(TileFace(count_a), 20);
    Font font_b(TileFace(count_b, GlyphFormat::RGBA32), 20);
    Fill(a, font_a, count_a);
    Fill(b, font_b, count_b);
    const size_t original_a = a.CommittedGPUTextureBytes();
    const size_t original_b = b.CommittedGPUTextureBytes();
    ASSERT_EQ(original_a, a.SoftLimitBytes());
    ASSERT_EQ(original_b, b.SoftLimitBytes());
    EXPECT_EQ(a.GetStats().allocated_gpu_bytes, 0u);
    EXPECT_EQ(b.GetStats().allocated_gpu_bytes, 0u);
    for (int frame = 0; frame <= 4; ++frame) {
      // Keep all RGBA groups hot while A8 ages.
      for (uint32_t i = 0; i < count_b;
           i += b.GetConfig().max_num_bitmap_per_atlas) {
        ASSERT_TRUE(Lookup(b, font_b, i).IsReady());
      }
      EXPECT_EQ(a.CommittedGPUTextureBytes(), original_a);
      manager.ClearExtraRes();
    }
    EXPECT_EQ(b.CommittedGPUTextureBytes(), original_b);
    EXPECT_LT(a.CommittedGPUTextureBytes(), original_a);
    EXPECT_LE(a.CommittedGPUTextureBytes() + b.CommittedGPUTextureBytes(),
              combined);
  }
}

TEST(AtlasManagerTest, CombinedCapSelectsOldestAcrossFormats) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  AtlasManager manager(gpu.device(), &gpu, [] { return 0; });
  Atlas& rgba = *manager.GetAtlas(AtlasFormat::RGBA32);
  Font color(TileFace(48, GlyphFormat::RGBA32), 20);
  Fill(rgba, color, 48);
  // Create A8 in a later manager frame. Relative ages remain comparable.
  manager.ClearExtraRes();
  manager.ClearExtraRes();
  Atlas& a8 = *manager.GetAtlas(AtlasFormat::A8);
  Font font(TileFace(49), 20);
  Fill(a8, font, 48);
  for (int i = 0; i < 4; ++i) {
    manager.ClearExtraRes();
  }
  ASSERT_EQ(rgba.CommittedGPUTextureBytes() + a8.CommittedGPUTextureBytes(),
            24 * kMiB);
  // Force growth without refreshing the timestamps used by the combined cap.
  ArenaAllocator pending;
  for (uint32_t group = 0; group < 3; ++group) {
    ASSERT_TRUE(a8.PinGroup(group, pending));
  }
  ASSERT_TRUE(Lookup(a8, font, 48).IsReady());
  pending.Reset();
  manager.ClearExtraRes();
  EXPECT_EQ(a8.CommittedGPUTextureBytes(), 13 * kMiB);
  EXPECT_EQ(rgba.CommittedGPUTextureBytes(), 8 * kMiB);
}

TEST(AtlasManagerTest, CombinedCapCanReleaseIdleFormatsLastUnpinnedGroup) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  AtlasManager manager(gpu.device(), &gpu, [] { return 0; });
  Atlas& active = *manager.GetAtlas(AtlasFormat::A8);
  Atlas& idle = *manager.GetAtlas(AtlasFormat::RGBA32);
  Font font(TileFace(96), 20);
  Fill(active, font, 96);
  Fill(idle, Font(TileFace(1, GlyphFormat::RGBA32), 20), 1);
  ArenaAllocator arena;
  idle.PinGroup(0, arena);
  for (int i = 0; i <= 5; ++i) {
    for (uint32_t j = 0; j < 96; j += 16) {
      Lookup(active, font, j);
    }
    if (i == 5) {
      arena.Reset();
    }
    ASSERT_EQ(idle.GetStats().live_group_count, 1u);
    manager.ClearExtraRes();
  }
  EXPECT_EQ(idle.GetStats().live_group_count, 0u);
  EXPECT_EQ(active.CommittedGPUTextureBytes(), manager.SoftLimitBytes());
}

TEST(AtlasManagerTest, PurgeRespectsPinsAndLastGroupPolicy) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto& manager = *gpu.GetAtlasManager();
  auto& atlas = *manager.GetAtlas(AtlasFormat::A8);
  Font font(TileFace(33), 20);
  Fill(atlas, font, 33);
  ArenaAllocator arena;
  atlas.PinGroup(1, arena);
  atlas.PinGroup(1, arena);
  manager.PurgeIdleRes();
  EXPECT_EQ(atlas.GetStats().live_group_count, 3u);
  manager.ClearExtraRes();
  manager.PurgeIdleRes(1, true);
  EXPECT_EQ(atlas.GetStats().live_group_count, 1u);
  EXPECT_EQ(atlas.GroupPinCount(1), 1u);
  arena.Reset();
  manager.PurgeIdleRes();
  EXPECT_EQ(atlas.GetStats().live_group_count, 1u);
  manager.PurgeIdleRes(1, true);
  EXPECT_EQ(atlas.GetStats().live_group_count, 0u);
  EXPECT_EQ(atlas.CommittedGPUTextureBytes(), 0u);
  ASSERT_EQ(Lookup(atlas, font, 32).region.index_in_group, 0u);
}

TEST(AtlasManagerTest, RejectedGlyphsDoNotAllocateTilesOrCountAsMisses) {
  auto face = std::make_shared<GlyphTestTypeface>(
      std::vector<TestGlyphSpec>{{0, 0}, {509, 20}, {20, 20}});
  Atlas atlas(AtlasFormat::A8, nullptr, false);
  Font font(face, 20);
  for (int i = 0; i < 2; ++i) {
    EXPECT_EQ(Lookup(atlas, font, 0).status, AtlasGlyphStatus::kNoImage);
    auto oversized = Lookup(atlas, font, 1);
    EXPECT_EQ(oversized.status, AtlasGlyphStatus::kTooLarge);
    EXPECT_EQ(oversized.width, 509u);
    const auto stats = atlas.GetStats();
    EXPECT_EQ(stats.live_bitmap_count, 0u);
    EXPECT_EQ(stats.live_group_count, 0u);
    EXPECT_EQ(stats.committed_gpu_bytes, 0u);
    EXPECT_EQ(stats.glyph_misses, 0u);
  }
  EXPECT_EQ(atlas.GetStats().no_image_or_too_large, 4u);
  ASSERT_TRUE(Lookup(atlas, font, 2).IsReady());
  EXPECT_EQ(atlas.GetStats().glyph_misses, 1u);
}

TEST(AtlasManagerTest, InfiniteScroll_InPlaceLRURecyclingBoundedMemory) {
  constexpr uint32_t frames = 40;
  constexpr uint32_t visible = 19;
  constexpr uint32_t step = 2;
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto& device = *gpu.device();
  AtlasManager manager(&device, &gpu, [] { return 0; });
  auto& atlas = *manager.GetAtlas(AtlasFormat::A8);
  auto face = TileFace(visible + (frames - 1) * step);
  Font font(face, 20);
  uint32_t warm_textures = 0;
  for (uint32_t frame = 0; frame < frames; ++frame) {
    SCOPED_TRACE(frame);
    ArenaAllocator arena;
    const auto before = atlas.GetStats();
    ASSERT_GT(Page(visible, frame * step).Record(manager, arena, font), 0u);
    const auto after = atlas.GetStats();
    EXPECT_EQ(after.glyph_misses - before.glyph_misses, frame ? step : visible);
    EXPECT_EQ(after.glyph_hits - before.glyph_hits,
              frame ? visible - step : 0u);
    EXPECT_EQ(after.live_bitmap_count, frame ? visible + step : visible);
    EXPECT_EQ(after.live_group_count, 2u);
    if (frame == 1) {
      warm_textures = device.texture_count();
      ASSERT_GT(warm_textures, 0u);
    } else if (frame > 1) {
      EXPECT_EQ(after.recycled_tiles - before.recycled_tiles, step);
      EXPECT_EQ(device.texture_count(), warm_textures);
      EXPECT_EQ(device.GetState().texture_destroys, 0u);
      EXPECT_EQ(after.committed_gpu_bytes, before.committed_gpu_bytes);
    }
    arena.Reset();
    manager.ClearExtraRes();
  }
  for (auto requests : face->state->image_requests) {
    EXPECT_EQ(requests, 1u);
  }
}

TEST(AtlasManagerTest, DrawOrderFlip_NormalProtected_HardLimitDegradesSafely) {
  Font font(TileFace(131), 20);
  {
    Atlas atlas(AtlasFormat::A8, nullptr, false);
    Fill(atlas, font, 16);
    atlas.ClearExtraRes();
    ASSERT_EQ(Lookup(atlas, font, 16).region.index_in_group, 16u);
    const auto before = atlas.GetStats();
    EXPECT_EQ(before.glyph_misses, 17u);
    EXPECT_EQ(before.recycled_tiles, 0u);
    EXPECT_EQ(Lookup(atlas, font, 0).region.index_in_group, 0u);
    EXPECT_EQ(atlas.GetStats().glyph_misses, before.glyph_misses);
    EXPECT_EQ(atlas.GetStats().glyph_hits, before.glyph_hits + 1);
    ArenaAllocator pending;
    ASSERT_TRUE(atlas.PinGroup(0, pending));
    atlas.ClearExtraRes();
    // The age-2 tiles are pinned, and the unpinned tile is only one frame old.
    ASSERT_EQ(Lookup(atlas, font, 17).region.index_in_group, 17u);
    EXPECT_EQ(atlas.GetStats().recycled_tiles, 0u);
    atlas.ClearExtraRes();
    pending.Reset();
    // Tile 1 is older than tile 0, even though both are eligible.
    ASSERT_EQ(Lookup(atlas, font, 18).region.index_in_group, 1u);
    EXPECT_EQ(atlas.GetStats().recycled_tiles, 1u);
  }

  Atlas atlas(AtlasFormat::A8, nullptr, false, [] { return 0; });
  Fill(atlas, font, 125);
  ASSERT_EQ(atlas.CommittedGPUTextureBytes(), atlas.HardLimitBytes());
  ArenaAllocator pending;
  ASSERT_TRUE(atlas.PinGroup(0, pending));
  atlas.ClearExtraRes();
  // Three empty tiles still fit in the last committed texture.
  for (GlyphID id = 125; id < 128; ++id) {
    ASSERT_EQ(Lookup(atlas, font, id).region.index_in_group, id);
  }
  ASSERT_EQ(atlas.GetStats().recycled_tiles, 0u);
  ASSERT_EQ(Lookup(atlas, font, 16).region.index_in_group, 16u);
  auto replacement = Lookup(atlas, font, 128);
  ASSERT_TRUE(replacement.IsReady());
  EXPECT_EQ(replacement.region.index_in_group, 17u);
  EXPECT_EQ(atlas.GetStats().recycled_tiles, 1u);
  EXPECT_EQ(atlas.CommittedGPUTextureBytes(), atlas.HardLimitBytes());

  // Every previous-frame candidate is now pinned. The only unpinned tiles
  // belong to this frame, so even at the hard limit we must grow.
  ArenaAllocator other;
  for (uint32_t group = 1; group < 7; ++group) {
    ASSERT_TRUE(atlas.PinGroup(group, other));
  }
  for (GlyphID id = 112; id < 128; ++id) {
    ASSERT_EQ(Lookup(atlas, font, id).region.index_in_group, id);
  }
  ASSERT_EQ(Lookup(atlas, font, 129).region.index_in_group, 128u);
  EXPECT_GT(atlas.CommittedGPUTextureBytes(), atlas.HardLimitBytes());
  EXPECT_EQ(atlas.GetStats().recycled_tiles, 1u);

  // Even above the limit, the outstanding group and this frame's tiles keep
  // their exact cached entries. The oldest unpinned tile is now tile 18.
  other.Reset();
  ASSERT_EQ(Lookup(atlas, font, 130).region.index_in_group, 18u);
  const auto before = atlas.GetStats();
  EXPECT_EQ(before.recycled_tiles, 2u);
  EXPECT_EQ(atlas.GroupPinCount(0), 1u);
  for (GlyphID id : {0, 15, 16, 112, 127}) {
    EXPECT_EQ(Lookup(atlas, font, id).region.index_in_group, id);
  }
  EXPECT_EQ(Lookup(atlas, font, 128).region.index_in_group, 17u);
  EXPECT_EQ(Lookup(atlas, font, 129).region.index_in_group, 128u);
  EXPECT_EQ(atlas.GetStats().glyph_misses, before.glyph_misses);
  pending.Reset();
  for (int frame = 0; frame < 5; ++frame) {
    atlas.ClearExtraRes();
  }
  EXPECT_LE(atlas.CommittedGPUTextureBytes(), atlas.SoftLimitBytes());
}

TEST(AtlasManagerTest, BatchedBlitUpload_SingleSubmitPerDirtyGroup) {
  Font font(TileFace(16), 20);
  {
    struct CountingDevice : FakeGPUDevice {
      std::shared_ptr<GPUCommandBuffer> CreateCommandBuffer() override {
        ++command_buffers;
        return FakeGPUDevice::CreateCommandBuffer();
      }
      uint32_t command_buffers = 0;
    } device;
    Atlas atlas(AtlasFormat::A8, &device, false);
    Fill(atlas, font, 16);
    ASSERT_TRUE(atlas.UploadAtlas(0));
    auto& io = device.GetState();
    EXPECT_EQ(atlas.GetStats().upload_calls, 16u);
    EXPECT_EQ(atlas.GetStats().blit_submits, 1u);
    EXPECT_EQ(io.upload_calls, 16u);
    EXPECT_EQ(io.submit_calls, 1u);
    EXPECT_EQ(device.command_buffers, 1u);
    io.fail_command_buffer = true;
    EXPECT_TRUE(atlas.UploadAtlas(0));
    EXPECT_EQ(io.submit_calls, 1u);
    EXPECT_EQ(io.upload_calls, 16u);
    EXPECT_EQ(device.command_buffers, 1u);
  }

  for (bool fail_copy : {false, true}) {
    for (bool fail_submit : {false, true}) {
      if (!fail_copy && !fail_submit) {
        continue;
      }
      SCOPED_TRACE(::testing::Message() << fail_copy << ", " << fail_submit);
      FakeGPUDevice device;
      Atlas atlas(AtlasFormat::A8, &device, false);
      Fill(atlas, font, 4);
      auto& io = device.GetState();
      io.fail_upload_call = fail_copy ? 2 : 0;
      io.fail_submit = fail_submit;
      ASSERT_FALSE(atlas.UploadAtlas(0));
      EXPECT_EQ(io.upload_calls, fail_copy ? 2u : 4u);
      EXPECT_EQ(io.submit_calls, 1u);
      EXPECT_EQ(atlas.GetStats().upload_failures, 1u);

      // Fail the first copy on a same-frame retry to observe the first dirty
      // slot without changing it. The subsequent retry must copy the suffix.
      io.fail_submit = false;
      io.fail_upload_call = io.upload_calls + 1;
      ASSERT_FALSE(atlas.UploadAtlas(0));
      EXPECT_EQ(io.last_upload_x,
                fail_submit ? 0u : atlas.GetConfig().max_bitmap_size);
      EXPECT_EQ(io.submit_calls, 1u);
      atlas.ClearExtraRes();
      const auto copies = io.upload_calls;
      io.fail_upload_call = 0;
      ASSERT_TRUE(atlas.UploadAtlas(0));
      EXPECT_EQ(io.upload_calls - copies, fail_submit ? 4u : 3u);
      EXPECT_EQ(io.submit_calls, 2u);
      EXPECT_EQ(atlas.GetStats().upload_calls, io.upload_calls);
      EXPECT_EQ(atlas.GetStats().blit_submits, io.submit_calls);
      EXPECT_TRUE(atlas.UploadAtlas(0));
      EXPECT_EQ(io.submit_calls, 2u);
    }
  }
}

TEST(AtlasManagerTest, SparseDirtyTilesSurviveRecycleAndPartialUpload) {
  FakeGPUDevice device;
  Atlas atlas(AtlasFormat::A8, &device, true);
  Font font(TileFace(66), 20);
  auto& io = device.GetState();
  Fill(atlas, font, 64);
  ASSERT_TRUE(atlas.UploadAtlas(0));
  ASSERT_EQ(io.upload_calls, 64u);

  // A new glyph in the current tile dirties it again without changing tiles.
  Font small(std::make_shared<GlyphTestTypeface>(std::vector<TestGlyphSpec>(1)),
             20);
  ASSERT_EQ(Lookup(atlas, small, 0).region.index_in_group, 63u);
  ASSERT_TRUE(atlas.UploadAtlas(0));
  EXPECT_EQ(io.upload_calls, 65u);

  // Keep all but the first and last tiles hot. Hits must leave the group clean.
  atlas.ClearExtraRes();
  atlas.ClearExtraRes();
  for (GlyphID id = 1; id < 63; ++id) {
    ASSERT_EQ(Lookup(atlas, font, id).region.index_in_group, id);
  }
  io.fail_command_buffer = true;
  ASSERT_TRUE(atlas.UploadAtlas(0));
  io.fail_command_buffer = false;
  ASSERT_EQ(Lookup(atlas, font, 64).region.index_in_group, 0u);
  ASSERT_EQ(Lookup(atlas, font, 65).region.index_in_group, 63u);
  ASSERT_EQ(atlas.GetStats().recycled_tiles, 2u);

  // Submit tile 0, fail to encode tile 63, then fail its first submission.
  io.fail_upload_call = io.upload_calls + 2;
  ASSERT_FALSE(atlas.UploadAtlas(0));
  EXPECT_EQ(io.upload_calls, 67u);
  EXPECT_EQ(io.last_upload_x, 3u * atlas.GetConfig().max_bitmap_size);
  io.fail_upload_call = 0;
  io.fail_submit = true;
  ASSERT_FALSE(atlas.UploadAtlas(0));
  EXPECT_EQ(io.upload_calls, 68u);
  io.fail_submit = false;
  ASSERT_TRUE(atlas.UploadAtlas(0));
  EXPECT_EQ(io.upload_calls, 69u);
  EXPECT_EQ(io.last_upload_x, 3u * atlas.GetConfig().max_bitmap_size);
  io.fail_command_buffer = true;
  EXPECT_TRUE(atlas.UploadAtlas(0));
  EXPECT_EQ(atlas.GetStats().upload_failures, 2u);
}

TEST(AtlasBitmapTest, ResetReusesAndClearsEntireBacking) {
  AtlasBitmap invalid(32, 0, 1);
  ASSERT_FALSE(invalid.IsValid());
  EXPECT_FALSE(invalid.Reset());
  for (uint32_t bpp : {1u, 4u}) {
    const uint32_t side = bpp == 1 ? 512 : 256;
    AtlasBitmap tile(side, side, bpp);
    ASSERT_TRUE(tile.IsValid());
    auto* backing = tile.MemData();
    const size_t bytes = size_t(side) * side * bpp;
    std::fill_n(backing, bytes, 0xff);
    uint8_t pixel[4] = {42, 64, 128, 255};
    GlyphBitmapData bitmap{};
    bitmap.width = bitmap.height = 1;
    bitmap.format = bpp == 1 ? BitmapFormat::kGray8 : BitmapFormat::kRGBA8;
    bitmap.buffer = pixel;
    GlyphKey key(1, ScalerContextDesc{});
    const auto first = tile.GenerateGlyphRegion(key, bitmap);
    ASSERT_TRUE(first.IsReady());
    ASSERT_TRUE(tile.DirtyRect());
    ASSERT_EQ(tile.Entries().size(), 1u);
    ASSERT_TRUE(tile.Reset());
    EXPECT_EQ(tile.MemData(), backing);
    EXPECT_FALSE(tile.DirtyRect());
    EXPECT_TRUE(tile.Entries().empty());
    EXPECT_TRUE(std::all_of(backing, backing + bytes,
                            [](uint8_t value) { return value == 0; }));
    const auto next = tile.GenerateGlyphRegion(key, bitmap);
    ASSERT_TRUE(next.IsReady());
    EXPECT_EQ(next.region.loc, first.region.loc);
  }
}

TEST(AtlasManagerTest, SecondaryWritableTileReuseAndCorrectCacheIndex) {
  std::vector<TestGlyphSpec> specs(18, {508, 508});
  specs[0].width = 300;
  specs[2] = {17, 23};
  auto face = std::make_shared<GlyphTestTypeface>(std::move(specs));
  Font font(face, 20);
  Atlas atlas(AtlasFormat::A8, nullptr, false);
  const auto first = Lookup(atlas, font, 0);
  const auto wide = Lookup(atlas, font, 1);
  const auto narrow = Lookup(atlas, font, 2);
  ASSERT_TRUE(first.IsReady() && wide.IsReady() && narrow.IsReady());
  EXPECT_EQ(first.region.index_in_group, 0u);
  EXPECT_EQ(wide.region.index_in_group, 1u);
  EXPECT_EQ(narrow.region.index_in_group, 0u);
  EXPECT_GT(narrow.region.loc.x, first.region.loc.x);
  EXPECT_EQ(atlas.GetStats().live_bitmap_count, 2u);
  const auto hit = Lookup(atlas, font, 2);
  ASSERT_TRUE(hit.IsReady());
  EXPECT_EQ(hit.region.index_in_group, narrow.region.index_in_group);
  EXPECT_EQ(hit.region.loc, narrow.region.loc);
  EXPECT_EQ(face->state->image_requests[2], 1u);
  EXPECT_EQ(atlas.GetStats().glyph_hits, 1u);

  for (GlyphID id = 3; id < 17; ++id) {
    ASSERT_TRUE(Lookup(atlas, font, id).IsReady());
  }
  atlas.ClearExtraRes();
  atlas.ClearExtraRes();
  ASSERT_EQ(Lookup(atlas, font, 17).region.index_in_group, 0u);
  ASSERT_EQ(atlas.GetStats().recycled_tiles, 1u);
  const auto before = atlas.GetStats();
  ASSERT_TRUE(Lookup(atlas, font, 0).IsReady());
  ASSERT_TRUE(Lookup(atlas, font, 2).IsReady());
  EXPECT_EQ(atlas.GetStats().glyph_misses - before.glyph_misses, 2u);
  EXPECT_EQ(face->state->image_requests[0], 2u);
  EXPECT_EQ(face->state->image_requests[2], 2u);
}

TEST(AtlasManagerTest, OneHotGlyphPerGroupStress_AndTooLargeDoesNotEvict) {
  Atlas atlas(AtlasFormat::A8, nullptr, false, [] { return 0; });
  Font font(TileFace(160), 20);
  Fill(atlas, font, 80);
  ASSERT_GT(atlas.CommittedGPUTextureBytes(), atlas.SoftLimitBytes());
  auto invalid = std::make_shared<GlyphTestTypeface>(std::vector<TestGlyphSpec>{
      {509, 8}, {0, 0}, {8, 8, false, GlyphFormat::RGBA32}});
  Font rejected(invalid, 20);
  auto check_rejected = [&] {
    const auto before = atlas.GetStats();
    EXPECT_EQ(Lookup(atlas, rejected, 0).status, AtlasGlyphStatus::kTooLarge);
    EXPECT_EQ(Lookup(atlas, rejected, 1).status, AtlasGlyphStatus::kNoImage);
    EXPECT_EQ(Lookup(atlas, rejected, 2).status,
              AtlasGlyphStatus::kInvalidImage);
    const auto after = atlas.GetStats();
    EXPECT_EQ(after.no_image_or_too_large - before.no_image_or_too_large, 2u);
    EXPECT_EQ(after.recycled_tiles, before.recycled_tiles);
    EXPECT_EQ(after.glyph_misses, before.glyph_misses);
    EXPECT_EQ(after.live_bitmap_count, before.live_bitmap_count);
    EXPECT_EQ(after.committed_gpu_bytes, before.committed_gpu_bytes);
  };
  for (uint32_t frame = 1; frame <= 70; ++frame) {
    SCOPED_TRACE(frame);
    atlas.ClearExtraRes();
    if (frame >= 2) {
      check_rejected();
      ASSERT_TRUE(Lookup(atlas, font, 80 + frame).IsReady());
    }
    const auto before = atlas.GetStats();
    for (GlyphID hot : {0, 16, 32, 48, 64}) {
      const auto hit = Lookup(atlas, font, hot);
      ASSERT_TRUE(hit.IsReady());
      EXPECT_EQ(hit.region.index_in_group, hot);
    }
    const auto after = atlas.GetStats();
    EXPECT_EQ(after.glyph_hits - before.glyph_hits, 5u);
    EXPECT_EQ(after.glyph_misses, before.glyph_misses);
    EXPECT_EQ(after.live_bitmap_count, 80u);
    EXPECT_EQ(after.live_group_count, 5u);
    EXPECT_EQ(after.recycled_tiles, frame - 1);
  }
  // A single-frame spike can take us above the hard limit. Age the tiles so
  // that an accidental eviction on the validation path would be observable.
  Fill(atlas, font, 129);
  atlas.ClearExtraRes();
  atlas.ClearExtraRes();
  ASSERT_GT(atlas.CommittedGPUTextureBytes(), atlas.HardLimitBytes());
  check_rejected();
}

TEST(AtlasManagerTest,
     MultiDrawInfiniteScroll_RecyclesUnpinnedColdTilesInPinnedGroups) {
  constexpr uint32_t frames = 40;
  constexpr uint32_t visible = 19;
  constexpr uint32_t step = 2;
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto& device = *gpu.device();
  auto& atlas = *gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
  auto face = TileFace(visible + (frames - 1) * step);
  Font font(face, 20);
  auto surface = MakeSurface(gpu);
  ASSERT_TRUE(surface);

  uint32_t warm_textures = 0;
  for (uint32_t frame = 0; frame < frames; ++frame) {
    SCOPED_TRACE(frame);
    const auto before = atlas.GetStats();
    auto* canvas = surface->LockCanvas();
    for (uint32_t i = 0; i < visible; ++i) {
      Page(1, frame * step + i).Draw(*canvas, font);
    }
    EXPECT_EQ(atlas.GroupPinCount(0), 1u);
    EXPECT_EQ(atlas.GroupPinCount(1), 1u);
    Flush(*canvas, *surface);

    const auto after = atlas.GetStats();
    EXPECT_EQ(atlas.GroupPinCount(0), 0u);
    EXPECT_EQ(atlas.GroupPinCount(1), 0u);
    EXPECT_EQ(after.glyph_misses - before.glyph_misses, frame ? step : visible);
    EXPECT_EQ(after.glyph_hits - before.glyph_hits,
              frame ? visible - step : 0u);
    EXPECT_EQ(after.live_bitmap_count, frame ? visible + step : visible);
    EXPECT_EQ(after.live_group_count, 2u);
    if (frame == 1) {
      warm_textures = device.texture_count();
      ASSERT_GT(warm_textures, 0u);
    } else if (frame > 1) {
      EXPECT_EQ(after.recycled_tiles - before.recycled_tiles, step);
      EXPECT_EQ(device.texture_count(), warm_textures);
      EXPECT_EQ(device.GetState().texture_destroys, 0u);
      EXPECT_EQ(after.committed_gpu_bytes, before.committed_gpu_bytes);
    }
  }
  for (auto requests : face->state->image_requests) {
    EXPECT_EQ(requests, 1u);
  }
}

TEST(AtlasManagerTest,
     StickyHeaderPinnedTile_DoesNotBlockSiblingColdTileRecycling) {
  constexpr uint32_t scroll_frames = 20;
  constexpr uint32_t step = 2;
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto& device = *gpu.device();
  auto& atlas = *gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
  auto face = TileFace(31 + scroll_frames * step);
  Font font(face, 20);
  auto surface = MakeSurface(gpu);
  ASSERT_TRUE(surface);

  // Frame 0: sticky header occupies tile 0, initial feed fills tiles 1..15.
  {
    auto* canvas = surface->LockCanvas();
    for (GlyphID id = 0; id < 16; ++id) {
      Page(1, id).Draw(*canvas, font);
    }
    Flush(*canvas, *surface);
  }
  // Frame 1: sticky header stays on tile 0; feed moves into group 1 so tiles
  // 1..15 reach age 2 on frame 2.
  {
    auto* canvas = surface->LockCanvas();
    Page(1, 0).Draw(*canvas, font);
    for (GlyphID id = 16; id < 31; ++id) {
      Page(1, id).Draw(*canvas, font);
    }
    Flush(*canvas, *surface);
  }
  ASSERT_EQ(atlas.GetStats().live_bitmap_count, 31u);
  ASSERT_EQ(atlas.GetStats().live_group_count, 2u);
  const uint32_t warm_textures = device.texture_count();

  for (uint32_t f = 0; f < scroll_frames; ++f) {
    SCOPED_TRACE(f);
    const auto before = atlas.GetStats();
    auto* canvas = surface->LockCanvas();
    // Sticky header pins tile 0 (and group 0) BEFORE any feed item draws.
    Page(1, 0).Draw(*canvas, font);
    ASSERT_EQ(atlas.GroupPinCount(0), 1u);
    ASSERT_EQ(atlas.TilePinCount(0), 1u);
    for (uint32_t i = 0; i < step; ++i) {
      Page(1, 31 + f * step + i).Draw(*canvas, font);
    }
    Flush(*canvas, *surface);

    const auto after = atlas.GetStats();
    EXPECT_EQ(after.recycled_tiles - before.recycled_tiles, step);
    EXPECT_EQ(after.live_bitmap_count, 31u);
    EXPECT_EQ(after.live_group_count, 2u);
    EXPECT_EQ(device.texture_count(), warm_textures);
    EXPECT_EQ(device.GetState().texture_destroys, 0u);
  }
  // Sticky header remained cached on tile 0 across the entire scroll.
  EXPECT_EQ(face->state->image_requests[0], 1u);
  EXPECT_EQ(Lookup(atlas, font, 0).region.index_in_group, 0u);
  EXPECT_EQ(face->state->image_requests[0], 1u);
}

TEST(
    AtlasManagerTest,
    TilePinProtectsSpecificTilesAcrossSurfacesWhileAllowingColdSiblingRecycle) {
  FakeGPUContext gpu;
  ASSERT_TRUE(gpu.Init());
  auto& atlas = *gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
  auto face = TileFace(150);
  Font font(face, 20);
  auto surface_a = MakeSurface(gpu);
  auto surface_b = MakeSurface(gpu);
  ASSERT_TRUE(surface_a && surface_b);

  {
    ArenaAllocator empty_arena;
    EXPECT_FALSE(atlas.PinTile(0, empty_arena));
    EXPECT_EQ(atlas.TilePinCount(0), 0u);
    EXPECT_EQ(atlas.TilePinCount(std::numeric_limits<uint32_t>::max()), 0u);
  }

  // Surface A draws tiles 0 and 1 and stays unflushed.
  auto* pending_a = surface_a->LockCanvas();
  Page(2, 0).Draw(*pending_a, font);
  EXPECT_EQ(atlas.GroupPinCount(0), 1u);
  EXPECT_EQ(atlas.TilePinCount(0), 1u);
  EXPECT_EQ(atlas.TilePinCount(1), 1u);
  EXPECT_EQ(atlas.TilePinCount(2), 0u);

  // Surface B fills tiles 2..15 in group 0 and ages all tiles to age >= 2.
  {
    auto* canvas_b = surface_b->LockCanvas();
    Page(14, 2).Draw(*canvas_b, font);
    Flush(*canvas_b, *surface_b);
  }
  {
    auto* canvas_b = surface_b->LockCanvas();
    Flush(*canvas_b, *surface_b);
  }

  // Group 0 cannot be purged while surface A holds tile pins, even with
  // allow_purge_last_group = true.
  atlas.PurgeIdleRes(1, true);
  EXPECT_EQ(atlas.GetStats().live_group_count, 1u);
  EXPECT_EQ(atlas.GroupPinCount(0), 1u);

  // New glyphs in surface B may recycle cold unpinned siblings 2..15, but must
  // never touch surface A's pinned tiles 0 and 1.
  const auto before_recycle = atlas.GetStats();
  for (GlyphID id = 16; id < 30; ++id) {
    const auto res = Lookup(atlas, font, id);
    ASSERT_TRUE(res.IsReady());
    EXPECT_GE(res.region.index_in_group, 2u);
    EXPECT_LT(res.region.index_in_group, 16u);
  }
  EXPECT_EQ(atlas.GetStats().recycled_tiles - before_recycle.recycled_tiles,
            14u);

  // Push to hard limit and age 1 frame: even under hard-limit age >= 1
  // degradation, tiles 0 and 1 remain protected while unpinned siblings still
  // recycle safely.
  for (GlyphID id = 30; id < 142; ++id) {
    ASSERT_TRUE(Lookup(atlas, font, id).IsReady());
  }
  ASSERT_GE(atlas.CommittedGPUTextureBytes(), atlas.HardLimitBytes());
  {
    auto* canvas_b = surface_b->LockCanvas();
    Flush(*canvas_b, *surface_b);
  }
  const auto hard_res = Lookup(atlas, font, 142);
  ASSERT_TRUE(hard_res.IsReady());
  EXPECT_EQ(atlas.CommittedGPUTextureBytes(), atlas.HardLimitBytes());
  EXPECT_EQ(hard_res.region.index_in_group, 2u);

  // Surface A's tiles 0 and 1 remain exact cache hits with zero re-rasterize.
  EXPECT_EQ(Lookup(atlas, font, 0).region.index_in_group, 0u);
  EXPECT_EQ(Lookup(atlas, font, 1).region.index_in_group, 1u);
  EXPECT_EQ(face->state->image_requests[0], 1u);
  EXPECT_EQ(face->state->image_requests[1], 1u);

  // Combined PinTile + PinGroup on one arena must keep GroupPinCount == 1 and
  // unwind cleanly on reset.
  {
    ArenaAllocator combined;
    ASSERT_TRUE(atlas.PinTile(0, combined));
    ASSERT_TRUE(atlas.PinGroup(0, combined));
    EXPECT_EQ(atlas.GroupPinCount(0), 2u);
    EXPECT_EQ(atlas.TilePinCount(0), 3u);
    EXPECT_EQ(atlas.TilePinCount(2), 1u);
  }
  EXPECT_EQ(atlas.GroupPinCount(0), 1u);
  EXPECT_EQ(atlas.TilePinCount(0), 1u);
  EXPECT_EQ(atlas.TilePinCount(2), 0u);

  Flush(*pending_a, *surface_a);
  EXPECT_EQ(atlas.GroupPinCount(0), 0u);
  EXPECT_EQ(atlas.TilePinCount(0), 0u);
  EXPECT_EQ(atlas.TilePinCount(1), 0u);

  // Arena outliving Atlas with an active PinTile must not UAF.
  ArenaAllocator survivor;
  {
    Atlas temp(AtlasFormat::A8, nullptr, false);
    ASSERT_TRUE(Lookup(temp, font, 0).IsReady());
    ASSERT_TRUE(temp.PinTile(0, survivor));
    EXPECT_EQ(temp.GroupPinCount(0), 1u);
    EXPECT_EQ(temp.TilePinCount(0), 1u);
  }
}

}  // namespace
}  // namespace skity::test
