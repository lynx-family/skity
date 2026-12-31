// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Metal/Metal.h>

#include <gtest/gtest.h>

#include <skity/gpu/gpu_context_mtl.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <skity/skity.hpp>
#include <vector>

#include "src/gpu/gpu_context_impl.hpp"
#include "src/text/ports/win/glyph_data_win_access.hpp"
#include "src/text/scaler_context.hpp"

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

TEST_F(AtlasCorrectnessMetalTest, CacheHitOnSecondSurfaceUploadsBeforeFirstDraw) {
  auto a = MakeTarget(*context_, 2 * kCell, kCell);
  auto b = MakeTarget(*context_, kCell, kCell);
  ASSERT_TRUE(a.surface && b.surface);
  auto* first = a.Begin();
  Draw(first, 0, 2);
  auto* second = b.Begin();
  Draw(second, 0, 1);
  ASSERT_EQ(GetAtlas().GetStats().upload_calls, 0u);
  b.Flush(second);
  ASSERT_EQ(GetAtlas().GetStats().upload_calls, 1u);
  a.Flush(first);
  ASSERT_EQ(GetAtlas().GetStats().upload_calls, 2u);
  const auto expected_a = Reference(0, 2, 2 * kCell, kCell);
  const auto expected_b = Reference(0, 1, kCell, kCell);
  CheckInk(expected_a, 2 * kCell, 2);
  ExpectPixels(Read(a), expected_a, 2 * kCell);
  ExpectPixels(Read(b), expected_b, kCell);
}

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

TEST_F(AtlasCorrectnessMetalTest, PreparedTextMatchesDirectAcrossPaintAntiAliasChanges) {
  font_.SetSize(96.f);
  auto blob = std::make_shared<TextBlob>(
      std::vector<TextRun>{TextRun(font_, {glyphs_.front()}, {0.f}, {0.f})});
  Paint aa;
  aa.SetAntiAlias(true);

  // Bypass the prepared cache and rasterize into an independent atlas.
  auto context = MTLContextCreate(device_, queue_);
  ASSERT_TRUE(context);
  auto reference = MakeTarget(*context, kCell, kCell);
  ASSERT_TRUE(reference.surface);
  auto* canvas = reference.Begin();
  canvas->DrawTextBlob(blob.get(), 8.f, 112.f, aa);
  reference.Flush(canvas);
  auto expected = Read(reference);
  CheckInk(expected, kCell, 1);

  auto target = MakeTarget(*context_, kCell, kCell);
  ASSERT_TRUE(target.surface);
  for (const Paint& paint : {Paint{}, aa, Paint{}, aa}) {
    SCOPED_TRACE(paint.IsAntiAlias());
    canvas = target.Begin();
    canvas->DrawTextBlob(blob, 8.f, 112.f, paint);
    target.Flush(canvas);
    ExpectPixels(Read(target), expected, kCell);
  }
  const auto stats = GetAtlas().GetStats();
  EXPECT_EQ(stats.glyph_hits + stats.glyph_misses, 2u);
}

TEST_F(AtlasCorrectnessMetalTest, ScrollAfterRestMatchesDirectAcrossAtlasTextures) {
  constexpr uint32_t width = kColumns * kCell;
  auto target = MakeTarget(*context_, width, kCell);
  auto other = MTLContextCreate(device_, queue_);
  ASSERT_TRUE(other);
  auto reference = MakeTarget(*other, width, kCell);
  ASSERT_TRUE(target.surface && reference.surface);

  // The last glyph lands in a different texture, encoded in the high bits of U.
  std::vector<GlyphID> ids(glyphs_.begin(), glyphs_.begin() + kColumns);
  std::vector<float> x;
  for (uint32_t i = 0; i < kColumns; ++i) {
    x.push_back(i * kCell + 4.f);
  }
  auto blob = std::make_shared<TextBlob>(
      std::vector<TextRun>{TextRun(font_, ids, x, std::vector<float>(kColumns, 0.f))});
  for (float y : {284.f, 284.f, 283.25f, 280.f, 284.f}) {
    SCOPED_TRACE(y);
    auto* canvas = reference.Begin();
    canvas->DrawTextBlob(blob.get(), 0, y, paint_);
    reference.Flush(canvas);
    const auto expected = Read(reference);
    CheckInk(expected, width, kColumns);
    canvas = target.Begin();
    canvas->DrawTextBlob(blob, 0, y, paint_);
    target.Flush(canvas);
    ExpectPixels(Read(target), expected, width);
  }
  const auto stats = GetAtlas().GetStats();
  EXPECT_GT(stats.live_bitmap_count, GetAtlas().GetConfig().max_num_bitmap_per_texture);
  EXPECT_EQ(stats.glyph_hits + stats.glyph_misses, 2u * kColumns);
}

TEST_F(AtlasCorrectnessMetalTest, SinglePageAndCrossPageDrawsMatchFreshAtlas) {
  constexpr uint32_t width = 2 * kCell;
  auto target = MakeTarget(*context_, width, kCell);
  ASSERT_TRUE(target.surface);
  context_->SetEnableMergingDrawCall(true);
  // Allocate all four pages. Each large glyph occupies one tile.
  auto& atlas = GetAtlas();
  const uint32_t last = 3 * atlas.GetConfig().max_num_bitmap_per_texture;
  auto* canvas = target.Begin();
  Draw(canvas, 0, last + 1);
  target.Flush(canvas);
  ASSERT_NE(atlas.GetGPUTexture(0)[3], nullptr);

  // A fresh context places both glyphs on page zero. In the warm context
  // they straddle pages two and three, even when submitted separately.
  for (uint32_t count : {1u, 2u, 1u}) {
    const uint32_t first = last + 1 - count;
    auto expected = Reference(first, count, width, kCell);
    CheckInk(expected, width, count);
    canvas = target.Begin();
    for (uint32_t i = 0; i < count; ++i) {
      Draw(canvas, first + i, 1, i);
    }
    target.Flush(canvas);
    ExpectPixels(Read(target), expected, width);
  }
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

constexpr GlyphID kShelf = 16, kBand = 17, kSmall = 18;
constexpr uint32_t kBandHeight = 5, kSmallWidth = 17, kSmallHeight = 11;

std::array<uint8_t, 4> AtlasTestPixel(GlyphID id) {
  if (id < kShelf) return {255, 224, 0, 255};
  if (id == kBand) return {91, 0, 224, 255};
  return {144, 32, 64, 255};
}

// The first 16 glyphs each fill a tile. In the recycled tile the full-width
// shelf and band place the small glyph against the bottom-left tile borders.
class StridedAtlasTypeface final : public Typeface {
 public:
  StridedAtlasTypeface(GlyphFormat format, uint32_t full_side)
      : Typeface(FontStyle{}), format_(format), full_side_(full_side) {}

 private:
  class Context final : public ScalerContext {
   public:
    Context(const ScalerContextDesc* desc, GlyphFormat format, uint32_t full_side)
        : ScalerContext({}, desc), format_(format), full_side_(full_side) {}

   private:
    void GenerateMetrics(GlyphData* glyph) override {
      GlyphDataWinAccess::SetMetrics(glyph, 20, 0, Rect::MakeWH(20, 20), format_);
    }
    void GenerateImage(PackedGlyphID packed, GlyphData* glyph, const StrokeDesc&) override {
      const auto id = packed.GetGlyphID();
      const uint32_t width = id == kSmall ? kSmallWidth : full_side_;
      uint32_t height = full_side_;
      if (id == kShelf) height -= kBandHeight + kSmallHeight + 2 * Atlas_Padding;
      if (id == kBand) height = kBandHeight;
      if (id == kSmall) height = kSmallHeight;

      GlyphBitmapData image{};
      image.width = width;
      image.height = height;
      image.format = format_ == GlyphFormat::A8       ? BitmapFormat::kGray8
                     : format_ == GlyphFormat::RGBA32 ? BitmapFormat::kRGBA8
                                                      : BitmapFormat::kBGRA8;
      const size_t bpp = format_ == GlyphFormat::A8 ? 1 : 4;
      image.row_bytes = (width + 7) * bpp;
      pixels_.assign(image.row_bytes * height, 0xcd);
      image.buffer = pixels_.data();
      const auto pixel = AtlasTestPixel(id);
      for (uint32_t y = 0; y < height; ++y) {
        auto* row = image.buffer + y * image.row_bytes;
        for (uint32_t x = 0; x < width; ++x) {
          std::copy_n(pixel.begin(), bpp, row + x * bpp);
        }
      }
      GlyphDataWinAccess::SetImage(glyph, image);
    }
    void GenerateImageInfo(PackedGlyphID, GlyphData*, const StrokeDesc&) override {}
    bool GeneratePath(GlyphData*) override { return false; }
    void GenerateFontMetrics(FontMetrics* metrics) override { *metrics = {}; }
    uint16_t OnGetFixedSize() override { return 0; }

    GlyphFormat format_;
    uint32_t full_side_;
    std::vector<uint8_t> pixels_;
  };

  std::unique_ptr<ScalerContext> OnCreateScalerContext(
      const ScalerContextDesc* desc) const override {
    return std::make_unique<Context>(desc, format_, full_side_);
  }
  int OnGetTableTags(FontTableTag*) const override { return 0; }
  size_t OnGetTableData(FontTableTag, size_t, size_t, void*) const override { return 0; }
  void OnCharsToGlyphs(const uint32_t* chars, int count, GlyphID* glyphs) const override {
    std::copy_n(chars, count, glyphs);
  }
  std::shared_ptr<Data> OnGetData() override { return nullptr; }
  uint32_t OnGetUPEM() const override { return 1000; }
  bool OnContainsColorTable() const override { return format_ != GlyphFormat::A8; }
  VariationPosition OnGetVariationDesignPosition() const override { return {}; }
  std::vector<VariationAxis> OnGetVariationDesignParameters() const override { return {}; }
  std::shared_ptr<Typeface> OnMakeVariation(const FontArguments&) const override { return nullptr; }
  void OnGetFontDescriptor(FontDescriptor&) const override {}

  GlyphFormat format_;
  uint32_t full_side_;
};

TEST_F(AtlasCorrectnessMetalTest, RecycledTileLinearFilterHasNoStaleBleed) {
  constexpr uint32_t width = 64, height = 48;
  constexpr GlyphID victim = 1;  // Top-right tile, sharing two seams in texture slot zero.
  for (GlyphFormat format : {GlyphFormat::A8, GlyphFormat::RGBA32, GlyphFormat::BGRA32}) {
    SCOPED_TRACE(static_cast<int>(format));
    auto context = MTLContextCreate(device_, queue_);
    auto fresh = MTLContextCreate(device_, queue_);
    ASSERT_TRUE(context && fresh);
    context->SetEnableTextLinearFilter(true);
    fresh->SetEnableTextLinearFilter(true);
    auto& impl = static_cast<GPUContextImpl&>(*context);
    auto& atlas = *impl.GetAtlasManager()->GetAtlas(FromGlyphFormat(format));
    const uint32_t side = atlas.GetConfig().max_bitmap_size;
    const uint32_t full_side = side - Atlas_Padding - 2;
    // This bitmap-only strike fits at creation scale 1. The transformed mask
    // draws it at 2x, sampling its transparent padding at all eight edge probes.
    Font font(std::make_shared<StridedAtlasTypeface>(format, full_side), full_side - 2);
    Paint paint;
    paint.SetFontThreshold(1.f);
    auto lookup = [&](GlyphID id) {
      return atlas.GetGlyphRegion(font, PackedGlyphID(id), paint, false, 1.f, Matrix{});
    };
    auto draw = [&](Target& target, GlyphID id) {
      auto* canvas = target.Begin();
      canvas->Save();
      canvas->Scale(2.f, 2.f);
      const float pos = 4.f;
      canvas->DrawGlyphs(1, &id, &pos, &pos, font, paint);
      canvas->Restore();
      target.Flush(canvas);
    };
    auto target = MakeTarget(*context, width, height);
    auto reference = MakeTarget(*fresh, width, height);
    ASSERT_TRUE(target.surface && reference.surface);
    ASSERT_EQ(atlas.GetConfig().max_num_bitmap_per_atlas, kShelf);
    for (GlyphID id = 0; id < kShelf; ++id) {
      auto old = lookup(id);
      ASSERT_TRUE(old.IsReady());
      ASSERT_EQ(old.region.index_in_group, id);
    }
    // Populate the neighboring tiles too. Drawing the victim alone now only
    // uploads the tile referenced by this surface.
    ASSERT_TRUE(atlas.UploadAtlas(0));
    draw(target, victim);
    auto old_pixels = Read(target);
    ASSERT_EQ(old_pixels.size(), width * height);
    ASSERT_NE(old_pixels[20 * width + 20], 0xffffffffu);
    auto texture = atlas.GetGPUTexture(0)[0];
    ASSERT_TRUE(texture);
    auto before = impl.ReadPixels(texture);
    ASSERT_TRUE(before);
    for (GlyphID id = 0; id < kShelf; ++id) {
      if (id != victim) ASSERT_EQ(lookup(id).region.index_in_group, id);
    }
    atlas.ClearExtraRes();
    ASSERT_EQ(atlas.GroupPinCount(0), 0u);

    const auto shelf = lookup(kShelf);
    ASSERT_TRUE(shelf.IsReady());
    ASSERT_EQ(shelf.region.index_in_group, victim);
    ASSERT_EQ(atlas.GetStats().recycled_tiles, 1u);
    ASSERT_TRUE(atlas.UploadAtlas(0));
    const auto uploaded = atlas.GetStats();
    const auto band = lookup(kBand);
    const auto small = lookup(kSmall);
    ASSERT_TRUE(band.IsReady() && small.IsReady());
    ASSERT_EQ(band.region.index_in_group, victim);
    ASSERT_EQ(small.region.index_in_group, victim);
    ASSERT_GT(band.region.loc.y, shelf.region.loc.y + shelf.region.loc.w);
    ASSERT_EQ(small.region.loc.y, band.region.loc.y + band.region.loc.w + Atlas_Padding);
    ASSERT_EQ(small.region.loc.x, 2);
    ASSERT_EQ(small.region.loc.y + small.region.loc.w, side - 2);
    draw(target, kSmall);
    ASSERT_EQ(atlas.GetStats().upload_calls, uploaded.upload_calls + 1);
    ASSERT_EQ(atlas.GetStats().blit_submits, uploaded.blit_submits + 1);
    ASSERT_EQ(atlas.GetStats().glyph_misses, uploaded.glyph_misses + 2);
    ASSERT_EQ(atlas.GetGPUTexture(0)[0], texture);

    draw(reference, kSmall);
    const auto expected = Read(reference);
    ASSERT_EQ(expected.size(), width * height);
    const uint32_t left = 8, right = left + 2 * kSmallWidth - 1;
    const uint32_t top = 8, bottom = top + 2 * kSmallHeight - 1;
    const uint32_t mid_x = (left + right) / 2, mid_y = (top + bottom) / 2;
    const auto interior = expected[mid_y * width + mid_x];
    ASSERT_NE(interior, 0xffffffffu);
    for (uint32_t y : {top, mid_y, bottom}) {
      for (uint32_t x : {left, mid_x, right}) {
        if (x == mid_x && y == mid_y) continue;
        const auto filtered = expected[y * width + x];
        EXPECT_NE(filtered, interior) << x << ", " << y;
        EXPECT_NE(filtered, 0xffffffffu) << x << ", " << y;
      }
    }
    ExpectPixels(Read(target), expected, width);

    // Inspect the merged upload and the three neighbors in the same physical
    // texture. Compare only rows initialized by their original padded uploads.
    auto after = impl.ReadPixels(texture);
    ASSERT_TRUE(after);
    const size_t bpp = format == GlyphFormat::A8 ? 1 : 4;
    const size_t pitch = texture->GetDescriptor().width * bpp;
    ASSERT_EQ(after->Size(), 2 * side * pitch);
    ASSERT_EQ(before->Size(), after->Size());
    const auto band_pixel = AtlasTestPixel(kBand);
    for (int y = band.region.loc.y; y < band.region.loc.y + band.region.loc.w; ++y) {
      const auto* row = after->Bytes() + y * pitch + (side + band.region.loc.x) * bpp;
      ASSERT_EQ(std::memcmp(row, band_pixel.data(), bpp), 0) << y;
    }
    for (uint32_t neighbor : {0u, 2u, 3u}) {
      const size_t origin = (neighbor / 2) * side * pitch + (neighbor % 2) * side * bpp;
      for (uint32_t y = 1; y < side - 1; ++y) {
        const size_t offset = origin + y * pitch;
        ASSERT_EQ(std::memcmp(before->Bytes() + offset, after->Bytes() + offset, side * bpp), 0)
            << "neighbor " << neighbor << " row " << y;
      }
    }
  }
}

}  // namespace
}  // namespace skity
