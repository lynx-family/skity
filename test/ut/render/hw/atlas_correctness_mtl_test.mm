// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Metal/Metal.h>

#include <gtest/gtest.h>

#include <skity/gpu/gpu_context_mtl.h>
#include <algorithm>
#include <skity/skity.hpp>
#include <vector>

#include "src/gpu/gpu_context_impl.hpp"

namespace skity {
namespace {

constexpr uint32_t kCell = 336;
constexpr uint32_t kColumns = 5;

struct Target {
  std::unique_ptr<GPUSurface> surface;
  id<MTLTexture> texture = nil;

  Canvas* Begin() {
    auto* canvas = surface->LockCanvas();
    canvas->Clear(Color_WHITE);
    return canvas;
  }

  void Flush(Canvas* canvas) {
    canvas->Flush();
    surface->Flush();
  }
};

class AtlasCorrectnessMetalTest : public ::testing::Test {
 protected:
  void SetUp() override {
    device_ = MTLCreateSystemDefaultDevice();
    if (device_ == nil) {
      GTEST_SKIP() << "Metal device unavailable";
    }
    queue_ = [device_ newCommandQueue];
    ASSERT_TRUE(queue_ != nil);
    context_ = MTLContextCreate(device_, queue_);
    ASSERT_TRUE(context_);
    auto face = Typeface::MakeFromFile(SKITY_FONT_DIR "fonts/resources/NotoSansCJK-Regular.ttc");
    ASSERT_TRUE(face);
    font_ = Font(face, 320.f);
    paint_.SetFontThreshold(512.f);
    paint_.SetColor(Color_BLACK);

    // Use distinct ideographs large enough to occupy one A8 tile apiece.
    for (Unichar c = 0x6e00; c < 0x7000 && glyphs_.size() < 164; ++c) {
      GlyphID id = face->UnicharToGlyph(c);
      if (!id || std::find(glyphs_.begin(), glyphs_.end(), id) != glyphs_.end()) {
        continue;
      }
      const GlyphData* metrics = nullptr;
      font_.LoadGlyphMetrics(&id, 1, &metrics, paint_);
      if (metrics && metrics->GetWidth() > 260 && metrics->GetHeight() > 260) {
        glyphs_.push_back(id);
      }
    }
    ASSERT_EQ(glyphs_.size(), 164u);
  }

  Atlas& GetAtlas() {
    return *static_cast<GPUContextImpl&>(*context_).GetAtlasManager()->GetAtlas(AtlasFormat::A8);
  }

  Target MakeTarget(GPUContext& context, uint32_t width, uint32_t height) {
    auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                   width:width
                                                                  height:height
                                                               mipmapped:NO];
    desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    desc.storageMode = MTLStorageModeShared;
    Target target;
    target.texture = [device_ newTextureWithDescriptor:desc];
    if (target.texture) {
      GPUSurfaceDescriptorMTL surface;
      surface.backend = GPUBackendType::kMetal;
      surface.width = width;
      surface.height = height;
      surface.texture = target.texture;
      surface.surface_type = MTLSurfaceType::kTexture;
      target.surface = context.CreateSurface(&surface);
    }
    return target;
  }

  void Draw(Canvas* canvas, uint32_t first, uint32_t count, uint32_t start_cell = 0) {
    ASSERT_LE(first + count, glyphs_.size());
    std::vector<float> x(count), y(count);
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t cell = start_cell + i;
      x[i] = (cell % kColumns) * kCell + 4;
      y[i] = (cell / kColumns) * kCell + 284;
    }
    canvas->DrawGlyphs(count, glyphs_.data() + first, x.data(), y.data(), font_, paint_);
  }

  std::vector<uint32_t> Read(const Target& target) {
    // Drain the same Metal queue on which both texture surfaces submitted.
    auto completion = [queue_ commandBuffer];
    [completion commit];
    [completion waitUntilCompleted];
    if (completion.status != MTLCommandBufferStatusCompleted) {
      ADD_FAILURE() << "Metal readback fence did not complete";
      return {};
    }
    const size_t width = target.texture.width;
    const size_t height = target.texture.height;
    std::vector<uint32_t> pixels(width * height);
    [target.texture getBytes:pixels.data()
                 bytesPerRow:width * sizeof(uint32_t)
                  fromRegion:MTLRegionMake2D(0, 0, width, height)
                 mipmapLevel:0];
    return pixels;
  }

  // A fresh context supplies a single-surface reference with independent UVs.
  std::vector<uint32_t> Reference(uint32_t first, uint32_t count, uint32_t width, uint32_t height) {
    auto context = MTLContextCreate(device_, queue_);
    if (!context) {
      ADD_FAILURE() << "Reference context creation failed";
      return {};
    }
    auto target = MakeTarget(*context, width, height);
    if (!target.surface) {
      ADD_FAILURE() << "Reference surface creation failed";
      return {};
    }
    auto* canvas = target.Begin();
    Draw(canvas, first, count);
    target.Flush(canvas);
    return Read(target);
  }

  void CheckInk(const std::vector<uint32_t>& pixels, uint32_t width, uint32_t count) {
    constexpr uint32_t black = 0xff000000u;
    constexpr uint32_t white = 0xffffffffu;
    ASSERT_FALSE(pixels.empty());
    ASSERT_GE(pixels.size(), size_t((count + kColumns - 1) / kColumns) * kCell * width);
    ASSERT_GE(width, std::min(count, kColumns) * kCell);
    EXPECT_NE(std::find(pixels.begin(), pixels.end(), white), pixels.end());
    // A missing group could otherwise produce the same blank cells every frame.
    for (uint32_t cell = 0; cell < count; ++cell) {
      const uint32_t left = (cell % kColumns) * kCell;
      const uint32_t top = (cell / kColumns) * kCell;
      size_t ink = 0;
      for (uint32_t y = top; y < top + kCell; ++y) {
        auto row = pixels.begin() + size_t(y) * width + left;
        ink += std::count(row, row + kCell, black);
      }
      EXPECT_GT(ink, 100u) << "cell " << cell;
    }
  }

  void ExpectPixels(const std::vector<uint32_t>& actual, const std::vector<uint32_t>& expected,
                    uint32_t width) {
    ASSERT_FALSE(expected.empty());
    ASSERT_EQ(actual.size(), expected.size());
    auto mismatch = std::mismatch(actual.begin(), actual.end(), expected.begin());
    if (mismatch.first != actual.end()) {
      const size_t i = mismatch.first - actual.begin();
      ADD_FAILURE() << "First pixel mismatch at (" << i % width << ", " << i / width << ")"
                    << std::hex << " actual=" << *mismatch.first
                    << " expected=" << *mismatch.second;
    }
  }

  id<MTLDevice> device_ = nil;
  id<MTLCommandQueue> queue_ = nil;
  std::unique_ptr<GPUContext> context_;
  Font font_;
  Paint paint_;
  std::vector<GlyphID> glyphs_;
};

TEST_F(AtlasCorrectnessMetalTest, InterleavedTwoSurfacesProtectUnflushedPixels) {
  auto a = MakeTarget(*context_, kCell, kCell);
  auto b = MakeTarget(*context_, kCell, kCell);
  ASSERT_TRUE(a.surface && b.surface);
  auto* pending = a.Begin();
  Draw(pending, 0, 1);
  auto& atlas = GetAtlas();
  ASSERT_EQ(atlas.GroupPinCount(0), 1u);
  auto* canvas = b.Begin();
  Draw(canvas, 1, 128);
  b.Flush(canvas);
  ASSERT_GT(atlas.CommittedGPUTextureBytes(), atlas.HardLimitBytes());

  for (int i = 0; i < 60; ++i) {
    canvas = b.Begin();
    Draw(canvas, 128, 1);
    b.Flush(canvas);
  }
  ASSERT_GT(atlas.GetStats().reclaimed_groups, 0u);
  ASSERT_EQ(atlas.GroupPinCount(0), 1u);
  ASSERT_NE(atlas.GetGPUTexture(0)[0], nullptr);
  ASSERT_EQ(atlas.GetGPUTexture(1)[0], nullptr);

  // Fill the surviving tail, then write new glyphs into a released group.
  canvas = b.Begin();
  Draw(canvas, 129, 35);
  b.Flush(canvas);
  ASSERT_NE(atlas.GetGPUTexture(1)[0], nullptr);
  canvas = b.Begin();
  Draw(canvas, 163, 1);
  b.Flush(canvas);
  a.Flush(pending);

  auto expected_a = Reference(0, 1, kCell, kCell);
  auto expected_b = Reference(163, 1, kCell, kCell);
  CheckInk(expected_a, kCell, 1);
  CheckInk(expected_b, kCell, 1);
  ASSERT_NE(expected_a, expected_b);
  ExpectPixels(Read(a), expected_a, kCell);
  ExpectPixels(Read(b), expected_b, kCell);
}

TEST_F(AtlasCorrectnessMetalTest, MakeSnapshotMidFramePreservesMainSurface) {
  constexpr uint32_t width = kColumns * kCell;
  constexpr uint32_t height = 4 * kCell;
  auto main = MakeTarget(*context_, width, height);
  ASSERT_TRUE(main.surface);
  auto* canvas = main.Begin();
  Draw(canvas, 0, 18);
  auto& atlas = GetAtlas();
  ASSERT_EQ(atlas.GetStats().live_group_count, 2u);
  ASSERT_EQ(atlas.GroupPinCount(1), 1u);

  GPURenderTargetDescriptor desc;
  desc.width = desc.height = kCell;
  auto target = context_->CreateRenderTarget(desc);
  ASSERT_TRUE(target);
  Draw(target->GetCanvas(), 32, 20);
  auto snapshot = context_->MakeSnapshot(std::move(target));
  ASSERT_TRUE(snapshot);
  ASSERT_GT(atlas.GetStats().live_group_count, 2u);
  ASSERT_EQ(atlas.GroupPinCount(0), 1u);
  ASSERT_EQ(atlas.GroupPinCount(1), 1u);
  Draw(canvas, 18, 2, 18);
  main.Flush(canvas);

  auto expected = Reference(0, 20, width, height);
  CheckInk(expected, width, 20);
  ExpectPixels(Read(main), expected, width);
}

TEST_F(AtlasCorrectnessMetalTest, StaticCJKPageIsPixelExactAcrossFrames) {
  constexpr uint32_t width = kColumns * kCell;
  constexpr uint32_t height = 4 * kCell;
  auto target = MakeTarget(*context_, width, height);
  ASSERT_TRUE(target.surface);
  std::vector<uint32_t> first;
  for (int frame = 0; frame <= 3; ++frame) {
    SCOPED_TRACE(frame);
    auto* canvas = target.Begin();
    Draw(canvas, 0, 20);
    target.Flush(canvas);
    ASSERT_EQ(GetAtlas().GetStats().live_bitmap_count, 20u);
    ASSERT_EQ(GetAtlas().GetStats().live_group_count, 2u);
    auto pixels = Read(target);
    if (frame == 0) {
      first = std::move(pixels);
      CheckInk(first, width, 20);
    } else {
      ExpectPixels(pixels, first, width);
    }
  }
}

}  // namespace
}  // namespace skity
