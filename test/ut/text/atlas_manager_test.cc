// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <limits>
#include <numeric>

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
  {
    FakeGPUContext gpu;
    ASSERT_TRUE(gpu.Init());
    Font font(TileFace(1), 20);
    ASSERT_EQ(Page(1).Record(*gpu.GetAtlasManager(), arena, font), 1u);
    auto& atlas = *gpu.GetAtlasManager()->GetAtlas(AtlasFormat::A8);
    ASSERT_EQ(atlas.GroupPinCount(0), 1u);
    texture = atlas.GetGPUTexture(0)[0];
  }
  EXPECT_FALSE(texture.expired());
  arena.Reset();
  EXPECT_TRUE(texture.expired());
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
    EXPECT_EQ(io.upload_calls, fault == Fault::kSecondCopy
                                   ? 2u
                                   : (fault == Fault::kSubmit ? 1u : 0u));
    EXPECT_EQ(io.submit_calls,
              fault == Fault::kSecondCopy || fault == Fault::kSubmit ? 1u : 0u);
    EXPECT_EQ(atlas.GetStats().upload_failures, 1u);
    EXPECT_EQ(atlas.GetStats().committed_gpu_bytes, kMiB);
    EXPECT_EQ(atlas.GetStats().allocated_gpu_bytes,
              fault == Fault::kTexture ? 0u : kMiB);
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
    EXPECT_EQ(io.submit_calls, submits + remaining);
    EXPECT_EQ(page.Record(manager, arena, font), 1u);
    EXPECT_EQ(io.upload_calls, copies + remaining);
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
    ASSERT_TRUE(Lookup(atlas, font, 64).IsReady());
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
    SCOPED_TRACE(int(mask));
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
  ASSERT_TRUE(Lookup(a8, font, 48).IsReady());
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

}  // namespace
}  // namespace skity::test
