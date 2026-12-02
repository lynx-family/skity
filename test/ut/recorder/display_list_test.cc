// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstring>
#include <future>
#include <skity/effect/color_filter.hpp>
#include <skity/effect/image_filter.hpp>
#include <skity/effect/mask_filter.hpp>
#include <skity/effect/shader.hpp>
#include <skity/recorder/picture_recorder.hpp>
#include <skity/skity.hpp>
#include <thread>

#include "src/recorder/display_list_builder.hpp"

using testing::_;

TEST(DisplayList, BufferCapacityBoundaries) {
  using Builder = skity::DisplayListBuilder;
  EXPECT_EQ(Builder::GrowCapacity(0, 0), 0u);
  EXPECT_EQ(Builder::GrowCapacity(0, 1), 4096u);
  EXPECT_EQ(Builder::GrowCapacity(0, 4096), 4096u);
  EXPECT_EQ(Builder::GrowCapacity(4096, 4096), 4096u);
  EXPECT_EQ(Builder::GrowCapacity(4096, 4097), 8192u);
  EXPECT_EQ(Builder::GrowCapacity(4096, 16384), 16384u);
  EXPECT_EQ(Builder::GrowCapacity(4096, 16385), 20480u);
}

TEST(DisplayList, StorageGrowthPreservesBytes) {
  skity::DisplayListStorage storage;
  storage.realloc(4096);
  std::memset(storage.get(), 0xa5, 4096);
  storage.realloc(8192);
  for (size_t i = 0; i < 4096; ++i) {
    ASSERT_EQ(storage.get()[i], 0xa5);
  }
}

class MockCanvas : public skity::Canvas {
 public:
  MOCK_METHOD(void, OnClipRect,
              (skity::Rect const& rect, skity::Canvas::ClipOp op), (override));
  MOCK_METHOD(void, OnClipRRect,
              (skity::RRect const& rrect, skity::Canvas::ClipOp op),
              (override));
  MOCK_METHOD(void, OnClipPath,
              (skity::Path const& path, skity::Canvas::ClipOp op), (override));

  MOCK_METHOD(void, OnSave, (), (override));
  MOCK_METHOD(void, OnRestore, (), (override));
  MOCK_METHOD(void, OnRestoreToCount, (int saveCount), (override));
  MOCK_METHOD(void, OnTranslate, (float dx, float dy), (override));

  MOCK_METHOD(void, OnDrawRect,
              (skity::Rect const& rect, skity::Paint const& paint), (override));

  MOCK_METHOD(void, OnDrawDRRect,
              (skity::RRect const& outer, skity::RRect const& inner,
               skity::Paint const& paint),
              (override));

  MOCK_METHOD(void, OnDrawPath,
              (skity::Path const& path, skity::Paint const& paint), (override));

  MOCK_METHOD(void, OnSaveLayer,
              (const skity::Rect& bounds, const skity::Paint& paint),
              (override));

  MOCK_METHOD(void, OnDrawBlob,
              (const skity::TextBlob* blob, float x, float y,
               skity::Paint const& paint),
              (override));

  MOCK_METHOD(void, OnDrawImageRect,
              (std::shared_ptr<skity::Image> image, const skity::Rect& src,
               const skity::Rect& dst, const skity::SamplingOptions& sampling,
               skity::Paint const* paint),
              (override));

  MOCK_METHOD(void, OnDrawGlyphs,
              (uint32_t count, const skity::GlyphID glyphs[],
               const float position_x[], const float position_y[],
               const skity::Font& font, const skity::Paint& paint),
              (override));

  MOCK_METHOD(void, OnDrawPaint, (skity::Paint const& paint), (override));

  MOCK_METHOD(void, OnFlush, (), (override));

  MOCK_METHOD(uint32_t, OnGetWidth, (), (const, override));

  MOCK_METHOD(uint32_t, OnGetHeight, (), (const, override));
};

namespace {

// The builder exposes the logical capacity, so these checks distinguish a pool
// hit from malloc returning a previously freed address.
struct PoolRecording {
  explicit PoolRecording(
      const std::shared_ptr<skity::DisplayListStoragePool>& pool)
      : builder(skity::DisplayListBuilder::kMaxCullRect, {}, pool) {
    canvas.BindDisplayListBuilder(&builder);
  }

  void DrawUntilCapacity(size_t minimum) {
    const skity::Paint paint;
    do {
      canvas.DrawRect(skity::Rect::MakeWH(8, 8), paint);
    } while (builder.allocated_ < minimum);
  }

  skity::DisplayListBuilder builder;
  skity::RecordingCanvas canvas;
};

}  // namespace

TEST(DisplayListStoragePool, BorrowsOnFirstWriteAndKeepsGrownCapacity) {
  constexpr size_t kWarm = 16384;
  constexpr size_t kLarge = 2 * 1024 * 1024;
  auto pool = std::make_shared<skity::DisplayListStoragePool>(1, kLarge);
  PoolRecording warm(pool);
  warm.DrawUntilCapacity(kWarm);
  warm.builder.GetDisplayList().reset();

  skity::PictureRecorder empty(pool);
  empty.BeginRecording();
  auto empty_list = empty.FinishRecording();
  empty.BeginRecording();
  EXPECT_TRUE(empty_list->Empty());
  EXPECT_TRUE(empty.Empty());

  PoolRecording independent(
      std::make_shared<skity::DisplayListStoragePool>(1, kLarge));
  independent.DrawUntilCapacity(1);
  EXPECT_EQ(independent.builder.allocated_, 4096u);
  PoolRecording unpooled(nullptr);
  unpooled.DrawUntilCapacity(1);
  EXPECT_EQ(unpooled.builder.allocated_, 4096u);

  PoolRecording growing(pool);
  EXPECT_EQ(growing.builder.storage_.get(), nullptr);
  growing.DrawUntilCapacity(1);
  ASSERT_EQ(growing.builder.allocated_, kWarm);
  growing.DrawUntilCapacity(kLarge);
  ASSERT_EQ(growing.builder.allocated_, kLarge);
  auto* allocation = growing.builder.storage_.get();
  growing.builder.GetDisplayList().reset();

  PoolRecording next(pool);
  next.DrawUntilCapacity(1);
  EXPECT_EQ(next.builder.allocated_, kLarge);
  EXPECT_EQ(next.builder.storage_.get(), allocation);
}

TEST(DisplayListStoragePool, LimitsIdleCountAndTotalCapacityIndependently) {
  constexpr size_t kBlock = 16384;
  struct Limits {
    size_t count, bytes, expected_blocks;
  };
  for (const Limits limits :
       {Limits{3, 3 * kBlock, 3}, Limits{2, 3 * kBlock, 2},
        Limits{3, 2 * kBlock, 2}, Limits{3, kBlock - 1, 0},
        Limits{0, 3 * kBlock, 0}, Limits{3, 0, 0}}) {
    SCOPED_TRACE(testing::Message() << limits.count << ", " << limits.bytes);
    auto pool = std::make_shared<skity::DisplayListStoragePool>(limits.count,
                                                                limits.bytes);
    std::vector<std::unique_ptr<skity::DisplayList>> pending;
    for (int i = 0; i < 3; ++i) {
      PoolRecording recording(pool);
      recording.DrawUntilCapacity(kBlock);
      pending.push_back(recording.builder.GetDisplayList());
    }
    std::promise<void> release;
    auto ready = release.get_future().share();
    std::vector<std::thread> consumers;
    for (auto& list : pending) {
      consumers.emplace_back([ready, list = std::move(list)]() mutable {
        ready.wait();
        list.reset();
      });
    }
    release.set_value();
    for (auto& consumer : consumers) {
      consumer.join();
    }
    pending.clear();
    for (size_t i = 0; i < 3; ++i) {
      PoolRecording recording(pool);
      recording.DrawUntilCapacity(1);
      EXPECT_EQ(recording.builder.allocated_,
                i < limits.expected_blocks ? kBlock : 4096u);
      pending.push_back(recording.builder.GetDisplayList());
    }
  }
}

TEST(DisplayListStoragePool, ReusesAfterReplayOnConsumerThread) {
  auto pool = std::make_shared<skity::DisplayListStoragePool>(2, 8192);
  const auto rect = skity::Rect::MakeWH(8, 8);
  skity::PictureRecorder producer(pool);
  producer.BeginRecording(rect, {true});
  skity::Paint paint;
  auto filter =
      skity::ColorFilters::Blend(skity::Color_RED, skity::BlendMode::kSrc);
  std::weak_ptr<skity::ColorFilter> lifetime = filter;
  paint.SetColorFilter(filter);
  producer.GetRecordingCanvas()->DrawRect(rect, paint);
  const auto offset = producer.GetRecordingCanvas()->GetLastOpOffset();
  auto first = producer.FinishRecording();
  auto* first_paint = first->GetOpPaintByOffset(offset);
  ASSERT_NE(first_paint, nullptr);
  ASSERT_EQ(first->Search(rect).size(), 1u);
  paint.SetColorFilter(nullptr);
  filter.reset();

  std::promise<void> allow_replay;
  std::thread consumer([list = std::move(first),
                        ready = allow_replay.get_future(), &rect,
                        &lifetime]() mutable {
    ready.wait();
    testing::StrictMock<MockCanvas> target;
    EXPECT_CALL(target, OnDrawRect(rect, _))
        .WillOnce([&](const auto&, const skity::Paint& recorded) {
          EXPECT_EQ(recorded.GetColorFilter(), lifetime.lock());
        });
    list->Draw(&target);
    list.reset();
  });

  skity::PictureRecorder other(pool);
  other.BeginRecording();
  other.GetRecordingCanvas()->DrawRect(rect, paint);
  auto second = other.FinishRecording();
  EXPECT_NE(second->GetOpPaintByOffset(offset), first_paint);
  EXPECT_FALSE(lifetime.expired());
  allow_replay.set_value();
  consumer.join();
  EXPECT_TRUE(lifetime.expired());

  other.BeginRecording();
  other.GetRecordingCanvas()->DrawRect(rect, paint);
  auto third = other.FinishRecording();
  EXPECT_EQ(third->GetOpPaintByOffset(offset), first_paint);
  EXPECT_FALSE(third->HasColorFilter());
}

TEST(DisplayListStoragePool, ListCanOutlivePool) {
  std::unique_ptr<skity::DisplayList> list;
  std::weak_ptr<skity::DisplayListStoragePool> lifetime;
  const auto rect = skity::Rect::MakeWH(3, 4);
  const skity::Paint paint;
  {
    auto pool = std::make_shared<skity::DisplayListStoragePool>(1, 4096);
    lifetime = pool;
    skity::PictureRecorder recorder(pool);
    recorder.BeginRecording();
    recorder.GetRecordingCanvas()->DrawRect(rect, paint);
    list = recorder.FinishRecording();
  }
  EXPECT_TRUE(lifetime.expired());
  testing::StrictMock<MockCanvas> target;
  EXPECT_CALL(target, OnDrawRect(rect, paint));
  list->Draw(&target);
  list.reset();
}

TEST(DisplayListStoragePool, RestartAndAbandonReleaseRecordedResources) {
  const auto record_blobs = [](skity::PictureRecorder& recorder) {
    auto blob =
        std::make_shared<skity::TextBlob>(std::vector<skity::TextRun>{});
    for (int i = 0; i < 100; ++i) {
      recorder.GetRecordingCanvas()->DrawTextBlob(blob, 0, 0, skity::Paint{});
    }
    return std::weak_ptr<skity::TextBlob>(blob);
  };
  for (bool pooled : {false, true}) {
    auto pool = pooled
                    ? std::make_shared<skity::DisplayListStoragePool>(1, 65536)
                    : nullptr;
    std::weak_ptr<skity::TextBlob> lifetime;
    {
      skity::PictureRecorder recorder(pool);
      recorder.BeginRecording();
      lifetime = record_blobs(recorder);
      EXPECT_FALSE(lifetime.expired());
      recorder.BeginRecording();
      EXPECT_TRUE(lifetime.expired());
      lifetime = record_blobs(recorder);
      EXPECT_FALSE(lifetime.expired());
    }
    EXPECT_TRUE(lifetime.expired());
    PoolRecording next(pool);
    next.DrawUntilCapacity(1);
    if (pooled) {
      EXPECT_GT(next.builder.allocated_, 4096u);
    } else {
      EXPECT_EQ(next.builder.allocated_, 4096u);
    }
  }
}

TEST(DisplayList, SharesTextBlob) {
  auto blob = std::make_shared<skity::TextBlob>(std::vector<skity::TextRun>{});
  const auto* original = blob.get();
  std::weak_ptr<skity::TextBlob> weak_blob = blob;
  skity::Paint paint;
  paint.SetColor(skity::Color_RED);

  skity::PictureRecorder recorder;
  recorder.BeginRecording();
  skity::Canvas* canvas = recorder.GetRecordingCanvas();
  canvas->DrawTextBlob(blob, 1.f, 2.f, paint);
  auto display_list = recorder.FinishRecording();
  EXPECT_EQ(display_list->OpCount(), 1u);

  // MockCanvas only implements the existing raw-pointer hook.
  testing::StrictMock<MockCanvas> target;
  EXPECT_CALL(target, OnDrawBlob(original, 1.f, 2.f, paint))
      .Times(2)
      .WillRepeatedly([](const auto* replayed, float, float, const auto&) {
        EXPECT_TRUE(replayed->GetTextRun().empty());
      });
  display_list->Draw(&target);
  blob.reset();
  ASSERT_FALSE(weak_blob.expired());
  display_list->Draw(&target);

  display_list.reset();
  EXPECT_TRUE(weak_blob.expired());
}

TEST(DisplayList, SharesTextBlobAcrossRecordings) {
  for (bool partial_replay : {false, true}) {
    SCOPED_TRACE(partial_replay);
    auto blob =
        std::make_shared<skity::TextBlob>(std::vector<skity::TextRun>{});
    const auto* original = blob.get();
    std::weak_ptr<skity::TextBlob> weak_blob = blob;
    const skity::Paint paint;

    skity::PictureRecorder recorder;
    skity::DisplayListBuildOptions options;
    options.build_rtree = true;
    recorder.BeginRecording(skity::kMaxCullRect, options);
    recorder.GetRecordingCanvas()->DrawTextBlob(blob, 1.f, 2.f, paint);
    auto upstream = recorder.FinishRecording();
    const auto bounds = upstream->GetBounds();
    blob.reset();
    ASSERT_FALSE(weak_blob.expired());

    recorder.BeginRecording();
    if (partial_replay) {
      upstream->Draw(recorder.GetRecordingCanvas(), bounds);
    } else {
      upstream->Draw(recorder.GetRecordingCanvas());
    }
    upstream.reset();
    ASSERT_FALSE(weak_blob.expired());
    auto downstream = recorder.FinishRecording();
    EXPECT_EQ(downstream->OpCount(), 1u);
    EXPECT_EQ(downstream->GetBounds(), bounds);

    testing::StrictMock<MockCanvas> target;
    EXPECT_CALL(target, OnDrawBlob(original, 1.f, 2.f, paint))
        .WillOnce([](const auto* replayed, float, float, const auto&) {
          EXPECT_TRUE(replayed->GetTextRun().empty());
        });
    downstream->Draw(&target);
    downstream.reset();
    EXPECT_TRUE(weak_blob.expired());
  }
}

TEST(DisplayList, CopiesRawTextBlob) {
  auto typeface = skity::Typeface::GetDefaultTypeface();
  if (!typeface) {
    GTEST_SKIP() << "default typeface unavailable";
  }
  const auto glyph_a = typeface->UnicharToGlyph('A');
  const auto glyph_b = typeface->UnicharToGlyph('B');
  ASSERT_NE(glyph_a, 0u);
  ASSERT_NE(glyph_b, 0u);
  const std::vector<skity::TextRun> runs = {
      {skity::Font(typeface, 18.f),
       {glyph_a, glyph_b},
       {1.5f, 12.f},
       {2.f, -3.f}},
      {skity::Font(typeface, 24.f), {glyph_b}, {27.f}, {6.f}}};
  auto blob = std::make_shared<skity::TextBlob>(runs);
  std::weak_ptr<skity::TextBlob> weak_blob = blob;
  const skity::TextBlob* original = blob.get();
  skity::Paint paint;
  paint.SetColor(skity::Color_RED);
  paint.SetStyle(skity::Paint::kStroke_Style);
  paint.SetStrokeWidth(3.f);
  paint.SetColorFilter(
      skity::ColorFilters::Blend(skity::Color_BLUE, skity::BlendMode::kSrc));
  const auto bounds = paint.ComputeFastBounds(
      blob->GetBoundsRect().MakeOffset(10.f, 20.f).MakeOutset(1.f, 1.f));

  skity::PictureRecorder recorder;
  recorder.BeginRecording();
  recorder.GetRecordingCanvas()->DrawTextBlob(original, 10.f, 20.f, paint);
  auto display_list = recorder.FinishRecording();
  EXPECT_EQ(display_list->OpCount(), 1u);
  EXPECT_EQ(display_list->GetBounds(), bounds);
  EXPECT_TRUE(display_list->HasColorFilter());

  testing::StrictMock<MockCanvas> target;
  EXPECT_CALL(target, OnDrawBlob(testing::Ne(original), 10.f, 20.f, paint))
      .Times(2)
      .WillRepeatedly([&](const auto* replayed, float, float, const auto&) {
        ASSERT_NE(replayed, nullptr);
        const auto& replayed_runs = replayed->GetTextRun();
        ASSERT_EQ(replayed_runs.size(), runs.size());
        for (size_t i = 0; i < runs.size(); ++i) {
          EXPECT_EQ(replayed_runs[i].LockTypeface(), typeface);
          EXPECT_EQ(replayed_runs[i].GetFontSize(), runs[i].GetFontSize());
          EXPECT_EQ(replayed_runs[i].GetGlyphInfo(), runs[i].GetGlyphInfo());
          EXPECT_EQ(replayed_runs[i].GetPosX(), runs[i].GetPosX());
          EXPECT_EQ(replayed_runs[i].GetPosY(), runs[i].GetPosY());
        }
      });
  display_list->Draw(&target);
  blob.reset();
  EXPECT_TRUE(weak_blob.expired());
  display_list->Draw(&target);
}

TEST(DisplayList, IgnoresNullTextBlob) {
  const std::shared_ptr<skity::TextBlob> blob;
  const skity::Paint paint;
  testing::StrictMock<MockCanvas> target;
  target.DrawTextBlob(nullptr, 1.f, 2.f, paint);
  target.DrawTextBlob(blob, 1.f, 2.f, paint);

  skity::PictureRecorder recorder;
  recorder.BeginRecording();
  skity::Canvas* canvas = recorder.GetRecordingCanvas();
  canvas->DrawTextBlob(nullptr, 1.f, 2.f, paint);
  canvas->DrawTextBlob(blob, 1.f, 2.f, paint);
  auto display_list = recorder.FinishRecording();
  EXPECT_TRUE(display_list->Empty());
  EXPECT_EQ(display_list->OpCount(), 0u);
  EXPECT_TRUE(display_list->GetBounds().IsEmpty());
  display_list->Draw(&target);
}

TEST(DisplayList, NonzeroBufferAndResourceLifetimeAcrossGrowth) {
  constexpr int kDrawCount = 10000;
  skity::DisplayListBuilder builder;
  builder.allocated_ = 4096;
  builder.storage_.realloc(builder.allocated_);
  std::memset(builder.storage_.get(), 0xa5, builder.allocated_);
  skity::RecordingCanvas canvas;
  canvas.BindDisplayListBuilder(&builder);
  const auto rect = skity::Rect::MakeWH(20, 20);
  skity::Paint paint;
  auto filter =
      skity::ColorFilters::Blend(skity::Color_RED, skity::BlendMode::kSrc);
  std::weak_ptr<skity::ColorFilter> weak_filter = filter;
  paint.SetColorFilter(filter);
  skity::Path path;
  path.AddRect(rect);
  auto image = skity::Image::MakeDeferredTextureImage(
      skity::TextureFormat::kRGBA, 20, 20, skity::AlphaType::kPremul_AlphaType);
  std::weak_ptr<skity::Image> weak_image = image;
  const skity::TextBlob blob({});
  const skity::Font font;
  const skity::GlyphID glyph = 1;
  const float position = 3;

  canvas.Save();
  const auto save_offset = canvas.GetLastOpOffset();
  canvas.SaveLayer(rect, paint);
  const auto layer_offset = canvas.GetLastOpOffset();
  canvas.DrawImageRect(image, rect, rect, skity::SamplingOptions{}, nullptr);
  canvas.DrawTextBlob(&blob, 1, 2, paint);
  canvas.DrawGlyphs(0, nullptr, nullptr, nullptr, font, paint);
  canvas.DrawGlyphs(1, &glyph, &position, &position, font, paint);

  size_t growths = 0;
  for (int i = 0; i < kDrawCount; ++i) {
    const size_t old_capacity = builder.allocated_;
    canvas.DrawPath(path, paint);
    if (builder.allocated_ != old_capacity) {
      EXPECT_EQ(builder.allocated_, old_capacity * 2);
      ++growths;
      // Subsequent ops must work even when spare capacity is not zeroed.
      std::memset(builder.storage_.get() + builder.used_, 0xa5,
                  builder.allocated_ - builder.used_);
    }
  }
  EXPECT_GT(growths, 1u);
  EXPECT_LT(growths, 16u);
  canvas.Restore();
  const auto layer_end = canvas.GetLastOpOffset();
  canvas.Restore();
  const auto save_end = canvas.GetLastOpOffset();
  auto* save = reinterpret_cast<skity::SaveOp*>(builder.storage_.get() +
                                                save_offset.GetValue());
  auto* layer = reinterpret_cast<skity::SaveLayerOp*>(builder.storage_.get() +
                                                      layer_offset.GetValue());
  EXPECT_EQ(save->restore_offset, save_end.GetValue());
  EXPECT_EQ(layer->restore_offset, layer_end.GetValue());

  auto list = builder.GetDisplayList();
  // Save, SaveLayer, image, text blob, two glyph ops, and two restores.
  EXPECT_EQ(list->OpCount(), kDrawCount + 8u);
  testing::NiceMock<MockCanvas> target;
  EXPECT_CALL(target, OnDrawPath(_, _)).Times(kDrawCount);
  EXPECT_CALL(target, OnDrawImageRect(_, rect, rect, _, _))
      .WillOnce([](auto, const auto&, const auto&, const auto&, const auto* p) {
        ASSERT_NE(p, nullptr);
        EXPECT_EQ(*p, skity::Paint{});
      });
  EXPECT_CALL(target, OnDrawBlob(_, 1, 2, _)).Times(1);
  EXPECT_CALL(target, OnDrawGlyphs(0, _, _, _, _, _)).Times(1);
  EXPECT_CALL(target, OnDrawGlyphs(1, _, _, _, _, _))
      .WillOnce([](auto, const auto* g, const auto* x, const auto* y,
                   const auto&, const auto&) {
        EXPECT_EQ(g[0], 1u);
        EXPECT_EQ(x[0], 3);
        EXPECT_EQ(y[0], 3);
      });
  list->Draw(&target);
  paint.SetColorFilter(nullptr);
  filter.reset();
  image.reset();
  EXPECT_FALSE(weak_filter.expired());
  EXPECT_FALSE(weak_image.expired());
  list.reset();
  EXPECT_TRUE(weak_filter.expired());
  EXPECT_TRUE(weak_image.expired());
}

TEST(DisplayList, LargeRecordingKeepsEarlierListAndOffsets) {
  constexpr int kDrawCount = 10000;
  for (bool build_rtree : {false, true}) {
    skity::PictureRecorder recorder;
    skity::DisplayListBuildOptions options;
    options.build_rtree = build_rtree;
    const auto rect = skity::Rect::MakeWH(10, 10);
    skity::Paint paint;
    recorder.BeginRecording(rect, options);
    recorder.GetRecordingCanvas()->DrawRect(rect, paint);
    auto first = recorder.FinishRecording();

    recorder.BeginRecording(rect, options);
    auto* canvas = recorder.GetRecordingCanvas();
    std::vector<skity::RecordedOpOffset> offsets;
    for (int i = 0; i < kDrawCount; ++i) {
      canvas->DrawRect(rect, paint);
      offsets.push_back(canvas->GetLastOpOffset());
    }
    auto second = recorder.FinishRecording();
    EXPECT_EQ(second->OpCount(), offsets.size());
    EXPECT_EQ(second->GetBounds(), rect);
    for (auto offset : offsets) {
      ASSERT_NE(second->GetOpPaintByOffset(offset), nullptr);
      EXPECT_EQ(*second->GetOpPaintByOffset(offset), paint);
    }
    if (build_rtree) {
      EXPECT_EQ(second->Search(rect).size(), offsets.size());
    }
    testing::NiceMock<MockCanvas> target;
    EXPECT_CALL(target, OnDrawRect(rect, paint)).Times(kDrawCount);
    second->Draw(&target, rect);
    testing::Mock::VerifyAndClearExpectations(&target);
    second.reset();
    EXPECT_CALL(target, OnDrawRect(rect, paint)).Times(1);
    first->Draw(&target);
  }
}

skity::Rect CalculateDisplayListBounds(
    skity::Rect cull_rect,
    std::function<void(skity::Canvas* canvas)> draw_callback) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(cull_rect);
  auto canvas = recorder.GetRecordingCanvas();
  draw_callback(canvas);
  auto display_list = recorder.FinishRecording();
  return display_list->GetBounds();
}

std::vector<int32_t> SearchDisplayListOffsets(skity::DisplayList* display_list,
                                              const skity::Rect& rect) {
  std::vector<int32_t> offsets;
  for (const auto& offset : display_list->Search(rect)) {
    offsets.push_back(offset.GetValue());
  }
  return offsets;
}

std::vector<skity::Rect> SearchNonOverlappingDrawnRects(
    skity::DisplayList* display_list, const skity::Rect& rect) {
  return display_list->SearchNonOverlappingDrawnRects(rect);
}

TEST(DisplayList, CanCalculateBounds) {
  skity::Rect bounds;
  bounds = CalculateDisplayListBounds(
      /*cull_rect=*/skity::Rect::MakeLTRB(0, 0, 100, 100),
      [](skity::Canvas* canvas) {
        // do nothing
      });
  EXPECT_EQ(bounds, skity::Rect::MakeEmpty());

  bounds = CalculateDisplayListBounds(
      /*cull_rect=*/skity::Rect::MakeLTRB(0, 0, 100, 100),
      [](skity::Canvas* canvas) {
        canvas->DrawRect(skity::Rect::MakeLTRB(10, 20, 30, 40), skity::Paint{});
      });
  EXPECT_EQ(bounds, skity::Rect::MakeLTRB(10, 20, 30, 40));

  bounds = CalculateDisplayListBounds(
      /*cull_rect=*/skity::Rect::MakeLTRB(0, 0, 100, 100),
      [](skity::Canvas* canvas) {
        canvas->DrawRect(skity::Rect::MakeLTRB(10, 10, 20, 20), skity::Paint{});
        canvas->DrawRect(skity::Rect::MakeLTRB(30, 30, 70, 70), skity::Paint{});
      });
  EXPECT_EQ(bounds, skity::Rect::MakeLTRB(10, 10, 70, 70));

  bounds = CalculateDisplayListBounds(
      /*cull_rect=*/skity::Rect::MakeLTRB(0, 0, 100, 100),
      [](skity::Canvas* canvas) {
        skity::Paint paint;
        paint.SetColor(skity::Color_RED);
        canvas->DrawPaint(paint);
      });
  EXPECT_EQ(bounds, skity::Rect::MakeLTRB(0, 0, 100, 100));

  bounds = CalculateDisplayListBounds(
      /*cull_rect=*/skity::Rect::MakeLTRB(0, 0, 100, 100),
      [](skity::Canvas* canvas) {
        canvas->DrawRect(skity::Rect::MakeLTRB(-30, 30, 70, 110),
                         skity::Paint{});
      });
  EXPECT_EQ(bounds, skity::Rect::MakeLTRB(0, 30, 70, 100));

  bounds = CalculateDisplayListBounds(
      /*cull_rect=*/skity::Rect::MakeLTRB(0, 0, 100, 100),
      [](skity::Canvas* canvas) {
        skity::Path path;
        path.MoveTo(30, 30);
        path.LineTo(60, 60);
        path.LineTo(30, 60);
        path.Close();
        canvas->DrawPath(path, skity::Paint{});
      });
  EXPECT_EQ(bounds, skity::Rect::MakeLTRB(30, 30, 60, 60));

  bounds = CalculateDisplayListBounds(
      /*cull_rect=*/skity::Rect::MakeLTRB(0, 0, 100, 100),
      [](skity::Canvas* canvas) {
        skity::Path path;
        path.MoveTo(30, 30);
        path.LineTo(60, 60);
        path.LineTo(30, 60);
        path.Close();
        skity::Paint paint;
        paint.SetStrokeWidth(10);
        paint.SetStyle(skity::Paint::kStroke_Style);
        canvas->DrawPath(path, paint);
      });
  EXPECT_NE(bounds, skity::Rect::MakeLTRB(30, 30, 60, 60));
  EXPECT_TRUE(bounds.Contains(skity::Rect::MakeLTRB(30, 30, 60, 60)));

  bounds = CalculateDisplayListBounds(
      /*cull_rect=*/skity::Rect::MakeLTRB(0, 0, 100, 100),
      [](skity::Canvas* canvas) {
        canvas->ClipRect(skity::Rect::MakeLTRB(40, 20, 70, 50));
        skity::Path path;
        path.MoveTo(30, 30);
        path.LineTo(60, 60);
        path.LineTo(30, 60);
        path.Close();
        canvas->DrawPath(path, skity::Paint{});
      });
  EXPECT_EQ(bounds, skity::Rect::MakeLTRB(40, 30, 60, 50));

  bounds = CalculateDisplayListBounds(
      /*cull_rect=*/skity::Rect::MakeLTRB(0, 0, 200, 200),
      [](skity::Canvas* canvas) {
        canvas->Scale(2, 2);
        skity::Path path;
        path.MoveTo(30, 30);
        path.LineTo(60, 60);
        path.LineTo(30, 60);
        path.Close();
        canvas->DrawPath(path, skity::Paint{});
      });
  EXPECT_EQ(bounds, skity::Rect::MakeLTRB(60, 60, 120, 120));

  bounds = CalculateDisplayListBounds(
      /*cull_rect=*/skity::Rect::MakeLTRB(0, 0, 200, 200),
      [](skity::Canvas* canvas) {
        canvas->ClipRect(skity::Rect::MakeEmpty());
        skity::Paint paint;
        paint.SetColor(skity::Color_RED);
        canvas->DrawPaint(paint);
      });
  EXPECT_EQ(bounds, skity::Rect::MakeEmpty());
}

TEST(DisplayList, ChangeOpPaint) {
  skity::Paint red_paint;
  red_paint.SetColor(skity::Color_RED);
  skity::Paint blue_paint;
  blue_paint.SetColor(skity::Color_BLUE);
  skity::Paint yellow_paint;
  yellow_paint.SetColor(skity::Color_YELLOW);

  skity::PictureRecorder recorder;
  recorder.BeginRecording();
  auto canvas = recorder.GetRecordingCanvas();
  skity::RecordedOpOffset offset1 = canvas->GetLastOpOffset();
  EXPECT_FALSE(offset1.IsValid());

  canvas->DrawRect(skity::Rect::MakeLTRB(0, 0, 100, 100), red_paint);
  skity::RecordedOpOffset offset2 = canvas->GetLastOpOffset();
  EXPECT_TRUE(offset2.IsValid());
  EXPECT_EQ(offset2.GetValue(), 0);
  canvas->DrawCircle(50, 50, 30, red_paint);
  skity::RecordedOpOffset offset3 = canvas->GetLastOpOffset();
  EXPECT_TRUE(offset3.IsValid());

  auto display_list = recorder.FinishRecording();

  MockCanvas mock_canvas;
  EXPECT_CALL(mock_canvas, OnDrawRect(_, red_paint)).Times(1);
  EXPECT_CALL(mock_canvas, OnDrawPath(_, red_paint)).Times(1);
  display_list->Draw(&mock_canvas);

  skity::Paint* paint1 = display_list->GetOpPaintByOffset(offset1);
  EXPECT_EQ(paint1, nullptr);

  skity::Paint* paint2 = display_list->GetOpPaintByOffset(offset2);
  EXPECT_NE(paint2, nullptr);
  EXPECT_EQ(paint2->GetColor(), skity::Color_RED);
  paint2->SetColor(skity::Color_BLUE);

  skity::Paint* paint3 = display_list->GetOpPaintByOffset(offset3);
  EXPECT_EQ(paint3->GetColor(), skity::Color_RED);
  paint3->SetColor(skity::Color_YELLOW);

  MockCanvas mock_canvas2;
  EXPECT_CALL(mock_canvas2, OnDrawRect(_, blue_paint)).Times(1);
  EXPECT_CALL(mock_canvas2, OnDrawPath(_, yellow_paint)).Times(1);
  display_list->Draw(&mock_canvas2);
}

TEST(DisplayList, SearchByRect) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 200, 200), options);
  auto canvas = recorder.GetRecordingCanvas();

  canvas->Save();
  canvas->Translate(20, 10);
  canvas->DrawRect(skity::Rect::MakeLTRB(0, 0, 20, 20), skity::Paint{});
  auto translated_rect_offset = canvas->GetLastOpOffset();
  canvas->Restore();

  canvas->Save();
  canvas->ClipRect(skity::Rect::MakeLTRB(60, 60, 90, 90));
  canvas->DrawRect(skity::Rect::MakeLTRB(50, 50, 120, 120), skity::Paint{});
  auto clipped_rect_offset = canvas->GetLastOpOffset();
  canvas->Restore();

  canvas->DrawRect(skity::Rect::MakeLTRB(140, 140, 180, 180), skity::Paint{});
  auto far_rect_offset = canvas->GetLastOpOffset();

  auto display_list = recorder.FinishRecording();

  EXPECT_THAT(SearchDisplayListOffsets(display_list.get(),
                                       skity::Rect::MakeLTRB(25, 15, 35, 25)),
              testing::ElementsAre(translated_rect_offset.GetValue()));
  EXPECT_THAT(SearchDisplayListOffsets(display_list.get(),
                                       skity::Rect::MakeLTRB(65, 65, 75, 75)),
              testing::ElementsAre(clipped_rect_offset.GetValue()));
  EXPECT_THAT(
      SearchDisplayListOffsets(display_list.get(),
                               skity::Rect::MakeLTRB(145, 145, 150, 150)),
      testing::ElementsAre(far_rect_offset.GetValue()));
  EXPECT_THAT(SearchDisplayListOffsets(display_list.get(),
                                       skity::Rect::MakeLTRB(0, 0, 55, 55)),
              testing::ElementsAre(translated_rect_offset.GetValue()));
  EXPECT_TRUE(SearchDisplayListOffsets(display_list.get(),
                                       skity::Rect::MakeLTRB(0, 0, 10, 10))
                  .empty());
}

TEST(DisplayList, SearchWithoutRTree) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100));
  auto canvas = recorder.GetRecordingCanvas();
  canvas->DrawRect(skity::Rect::MakeLTRB(10, 10, 40, 40), skity::Paint{});

  auto display_list = recorder.FinishRecording();
  EXPECT_TRUE(SearchDisplayListOffsets(display_list.get(),
                                       skity::Rect::MakeLTRB(20, 20, 30, 30))
                  .empty());
}

TEST(DisplayList, SearchNonOverlappingDrawnRects) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100), options);
  auto canvas = recorder.GetRecordingCanvas();

  canvas->DrawRect(skity::Rect::MakeLTRB(0, 0, 20, 20), skity::Paint{});
  canvas->DrawRect(skity::Rect::MakeLTRB(10, 10, 30, 30), skity::Paint{});
  canvas->DrawRect(skity::Rect::MakeLTRB(40, 0, 50, 10), skity::Paint{});

  auto display_list = recorder.FinishRecording();

  EXPECT_THAT(SearchNonOverlappingDrawnRects(
                  display_list.get(), skity::Rect::MakeLTRB(15, 15, 16, 16)),
              testing::ElementsAre(skity::Rect::MakeLTRB(0, 0, 20, 10),
                                   skity::Rect::MakeLTRB(0, 10, 30, 20),
                                   skity::Rect::MakeLTRB(10, 20, 30, 30)));

  EXPECT_THAT(SearchNonOverlappingDrawnRects(
                  display_list.get(), skity::Rect::MakeLTRB(45, 5, 46, 6)),
              testing::ElementsAre(skity::Rect::MakeLTRB(40, 0, 50, 10)));
}

TEST(DisplayList, SearchNonOverlappingDrawnRectsWithoutRTree) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100));
  auto canvas = recorder.GetRecordingCanvas();
  canvas->DrawRect(skity::Rect::MakeLTRB(0, 0, 20, 20), skity::Paint{});

  auto display_list = recorder.FinishRecording();
  EXPECT_TRUE(SearchNonOverlappingDrawnRects(
                  display_list.get(), skity::Rect::MakeLTRB(5, 5, 10, 10))
                  .empty());
}

TEST(DisplayList, SearchByRectManySizes) {
  constexpr int kMaxN = 24;

  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 500, 500), options);
  auto canvas = recorder.GetRecordingCanvas();

  std::vector<int32_t> offsets;
  offsets.reserve(kMaxN);
  for (int i = 0; i < kMaxN; ++i) {
    canvas->DrawRect(skity::Rect::MakeXYWH(i * 20, i * 20, 10, 10),
                     skity::Paint{});
    offsets.push_back(canvas->GetLastOpOffset().GetValue());
  }

  auto display_list = recorder.FinishRecording();
  EXPECT_TRUE(
      SearchDisplayListOffsets(display_list.get(), skity::Rect()).empty());

  for (int i = 0; i < kMaxN; ++i) {
    auto query = skity::Rect::MakeXYWH(i * 20 + 2, i * 20 + 2, 6, 6);
    EXPECT_THAT(SearchDisplayListOffsets(display_list.get(), query),
                testing::ElementsAre(offsets[i]));
    EXPECT_THAT(
        SearchNonOverlappingDrawnRects(display_list.get(), query),
        testing::ElementsAre(skity::Rect::MakeXYWH(i * 20, i * 20, 10, 10)));
  }
}

TEST(DisplayList, SearchByRectGrid) {
  constexpr int kRows = 4;
  constexpr int kCols = 4;

  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100), options);
  auto canvas = recorder.GetRecordingCanvas();

  int32_t offsets[kRows][kCols];
  for (int r = 0; r < kRows; ++r) {
    for (int c = 0; c < kCols; ++c) {
      canvas->DrawRect(skity::Rect::MakeXYWH(c * 20 + 5, r * 20 + 5, 10, 10),
                       skity::Paint{});
      offsets[r][c] = canvas->GetLastOpOffset().GetValue();
    }
  }

  auto display_list = recorder.FinishRecording();

  EXPECT_THAT(SearchDisplayListOffsets(display_list.get(),
                                       skity::Rect::MakeXYWH(27, 27, 6, 6)),
              testing::ElementsAre(offsets[1][1]));
  EXPECT_TRUE(SearchDisplayListOffsets(display_list.get(),
                                       skity::Rect::MakeXYWH(17, 17, 6, 6))
                  .empty());
  EXPECT_THAT(SearchDisplayListOffsets(display_list.get(),
                                       skity::Rect::MakeXYWH(14, 14, 12, 12)),
              testing::ElementsAre(offsets[0][0], offsets[0][1], offsets[1][0],
                                   offsets[1][1]));
  EXPECT_THAT(
      SearchNonOverlappingDrawnRects(display_list.get(),
                                     skity::Rect::MakeXYWH(14, 14, 12, 12)),
      testing::UnorderedElementsAre(skity::Rect::MakeXYWH(5, 5, 10, 10),
                                    skity::Rect::MakeXYWH(25, 5, 10, 10),
                                    skity::Rect::MakeXYWH(5, 25, 10, 10),
                                    skity::Rect::MakeXYWH(25, 25, 10, 10)));
}

TEST(DisplayList, SearchNonOverlappingDrawnRectsOverlappingRects) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 80, 80), options);
  auto canvas = recorder.GetRecordingCanvas();

  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      const int x = 15 + 20 * c;
      const int y = 15 + 20 * r;
      canvas->DrawRect(skity::Rect::MakeLTRB(x - 15, y - 15, x + 15, y + 15),
                       skity::Paint{});
    }
  }

  auto display_list = recorder.FinishRecording();

  EXPECT_THAT(SearchNonOverlappingDrawnRects(
                  display_list.get(), skity::Rect::MakeLTRB(29, 34, 41, 36)),
              testing::ElementsAre(skity::Rect::MakeLTRB(0, 20, 70, 50)));
  EXPECT_THAT(SearchNonOverlappingDrawnRects(
                  display_list.get(), skity::Rect::MakeLTRB(34, 29, 36, 41)),
              testing::ElementsAre(skity::Rect::MakeLTRB(20, 0, 50, 70)));
  EXPECT_THAT(SearchNonOverlappingDrawnRects(
                  display_list.get(), skity::Rect::MakeLTRB(29, 29, 41, 41)),
              testing::ElementsAre(skity::Rect::MakeLTRB(0, 0, 70, 70)));
}

TEST(DisplayList, SearchNonOverlappingDrawnRectsRegion) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100), options);
  auto canvas = recorder.GetRecordingCanvas();

  for (int i = 0; i < 9; ++i) {
    canvas->DrawRect(skity::Rect::MakeXYWH(i * 10, i * 10, 20, 20),
                     skity::Paint{});
  }

  auto display_list = recorder.FinishRecording();
  EXPECT_THAT(
      SearchNonOverlappingDrawnRects(
          display_list.get(), skity::Rect::MakeLTRB(-100, -100, 200, 200)),
      testing::ElementsAre(skity::Rect::MakeLTRB(0, 0, 20, 10),
                           skity::Rect::MakeLTRB(0, 10, 30, 20),
                           skity::Rect::MakeLTRB(10, 20, 40, 30),
                           skity::Rect::MakeLTRB(20, 30, 50, 40),
                           skity::Rect::MakeLTRB(30, 40, 60, 50),
                           skity::Rect::MakeLTRB(40, 50, 70, 60),
                           skity::Rect::MakeLTRB(50, 60, 80, 70),
                           skity::Rect::MakeLTRB(60, 70, 90, 80),
                           skity::Rect::MakeLTRB(70, 80, 100, 90),
                           skity::Rect::MakeLTRB(80, 90, 100, 100)));
}

TEST(DisplayList, SearchNonOverlappingDrawnRectsMergeTouchingRectangles) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(-20, -20, 30, 30), options);
  auto canvas = recorder.GetRecordingCanvas();

  const int starts[3] = {-10, 0, 10};
  for (int y : starts) {
    for (int x : starts) {
      canvas->DrawRect(skity::Rect::MakeXYWH(x, y, 10, 10), skity::Paint{});
    }
  }

  auto display_list = recorder.FinishRecording();
  EXPECT_THAT(
      SearchNonOverlappingDrawnRects(
          display_list.get(), skity::Rect::MakeLTRB(-100, -100, 100, 100)),
      testing::ElementsAre(skity::Rect::MakeLTRB(-10, -10, 20, 20)));
}

TEST(DisplayList, SearchNonOverlappingDrawnRectsOverlappingChain) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100), options);
  auto canvas = recorder.GetRecordingCanvas();

  for (int i = 0; i < 6; ++i) {
    canvas->DrawRect(skity::Rect::MakeXYWH(i * 10, i * 10, 50, 50),
                     skity::Paint{});
  }

  auto display_list = recorder.FinishRecording();
  EXPECT_THAT(
      SearchNonOverlappingDrawnRects(
          display_list.get(), skity::Rect::MakeLTRB(-100, -100, 200, 200)),
      testing::ElementsAre(skity::Rect::MakeLTRB(0, 0, 50, 10),
                           skity::Rect::MakeLTRB(0, 10, 60, 20),
                           skity::Rect::MakeLTRB(0, 20, 70, 30),
                           skity::Rect::MakeLTRB(0, 30, 80, 40),
                           skity::Rect::MakeLTRB(0, 40, 90, 50),
                           skity::Rect::MakeLTRB(10, 50, 100, 60),
                           skity::Rect::MakeLTRB(20, 60, 100, 70),
                           skity::Rect::MakeLTRB(30, 70, 100, 80),
                           skity::Rect::MakeLTRB(40, 80, 100, 90),
                           skity::Rect::MakeLTRB(50, 90, 100, 100)));
}

TEST(DisplayList, PartialReplayByRect) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 200, 200), options);
  auto canvas = recorder.GetRecordingCanvas();

  canvas->Save();
  canvas->Translate(10, 5);
  canvas->DrawRect(skity::Rect::MakeLTRB(20, 20, 40, 40), skity::Paint{});
  canvas->Restore();
  canvas->DrawRect(skity::Rect::MakeLTRB(100, 100, 140, 140), skity::Paint{});

  auto display_list = recorder.FinishRecording();

  MockCanvas mock_canvas;
  EXPECT_CALL(mock_canvas, OnSave()).Times(1);
  EXPECT_CALL(mock_canvas, OnTranslate(10, 5)).Times(1);
  EXPECT_CALL(mock_canvas, OnDrawRect(skity::Rect::MakeLTRB(20, 20, 40, 40), _))
      .Times(1);
  EXPECT_CALL(mock_canvas,
              OnDrawRect(skity::Rect::MakeLTRB(100, 100, 140, 140), _))
      .Times(0);
  EXPECT_CALL(mock_canvas, OnRestore()).Times(1);

  display_list->Draw(&mock_canvas, skity::Rect::MakeLTRB(30, 30, 35, 35));
}

TEST(DisplayList, PartialReplayRestoreToCount) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 200, 200), options);
  auto canvas = recorder.GetRecordingCanvas();

  int outer_save_count = canvas->Save();
  canvas->Translate(10, 0);
  canvas->Save();
  canvas->ClipRect(skity::Rect::MakeLTRB(0, 0, 50, 50));
  canvas->DrawRect(skity::Rect::MakeLTRB(10, 10, 30, 30), skity::Paint{});
  canvas->RestoreToCount(outer_save_count);
  canvas->DrawRect(skity::Rect::MakeLTRB(120, 120, 150, 150), skity::Paint{});

  auto display_list = recorder.FinishRecording();

  MockCanvas mock_canvas;
  EXPECT_CALL(mock_canvas, OnSave()).Times(2);
  EXPECT_CALL(mock_canvas, OnTranslate(10, 0)).Times(1);
  EXPECT_CALL(mock_canvas, OnClipRect(skity::Rect::MakeLTRB(0, 0, 50, 50),
                                      skity::Canvas::ClipOp::kIntersect))
      .Times(1);
  EXPECT_CALL(mock_canvas, OnDrawRect(skity::Rect::MakeLTRB(10, 10, 30, 30), _))
      .Times(1);
  EXPECT_CALL(mock_canvas,
              OnDrawRect(skity::Rect::MakeLTRB(120, 120, 150, 150), _))
      .Times(0);
  EXPECT_CALL(mock_canvas, OnRestore()).Times(2);
  EXPECT_CALL(mock_canvas, OnRestoreToCount(_)).Times(0);

  display_list->Draw(&mock_canvas, skity::Rect::MakeLTRB(20, 20, 25, 25));
}

TEST(DisplayList, PartialReplayRestoreToCountSkipsIrrelevantScope) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 200, 200), options);
  auto canvas = recorder.GetRecordingCanvas();

  int outer_save_count = canvas->Save();
  canvas->Translate(10, 0);
  canvas->Save();
  canvas->ClipRect(skity::Rect::MakeLTRB(0, 0, 50, 50));
  canvas->DrawRect(skity::Rect::MakeLTRB(10, 10, 30, 30), skity::Paint{});
  canvas->RestoreToCount(outer_save_count);
  canvas->DrawRect(skity::Rect::MakeLTRB(120, 120, 150, 150), skity::Paint{});

  auto display_list = recorder.FinishRecording();

  testing::StrictMock<MockCanvas> mock_canvas;
  EXPECT_CALL(mock_canvas, OnSave()).Times(0);
  EXPECT_CALL(mock_canvas, OnTranslate(_, _)).Times(0);
  EXPECT_CALL(mock_canvas, OnClipRect(_, _)).Times(0);
  EXPECT_CALL(mock_canvas, OnRestore()).Times(0);
  EXPECT_CALL(mock_canvas, OnRestoreToCount(_)).Times(0);
  EXPECT_CALL(mock_canvas,
              OnDrawRect(skity::Rect::MakeLTRB(120, 120, 150, 150), _))
      .Times(1);

  display_list->Draw(&mock_canvas, skity::Rect::MakeLTRB(125, 125, 130, 130));
}

TEST(DisplayList, PartialReplaySaveLayerScope) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 200, 200), options);
  auto canvas = recorder.GetRecordingCanvas();

  skity::Paint layer_paint;
  layer_paint.SetColor(skity::Color_RED);
  canvas->SaveLayer(skity::Rect::MakeLTRB(0, 0, 100, 100), layer_paint);
  canvas->Translate(10, 5);
  canvas->DrawRect(skity::Rect::MakeLTRB(20, 20, 40, 40), skity::Paint{});
  canvas->Restore();
  canvas->DrawRect(skity::Rect::MakeLTRB(140, 140, 180, 180), skity::Paint{});

  auto display_list = recorder.FinishRecording();

  MockCanvas mock_canvas;
  EXPECT_CALL(mock_canvas,
              OnSaveLayer(skity::Rect::MakeLTRB(0, 0, 100, 100), layer_paint))
      .Times(1);
  EXPECT_CALL(mock_canvas, OnTranslate(10, 5)).Times(1);
  EXPECT_CALL(mock_canvas, OnDrawRect(skity::Rect::MakeLTRB(20, 20, 40, 40), _))
      .Times(1);
  EXPECT_CALL(mock_canvas,
              OnDrawRect(skity::Rect::MakeLTRB(140, 140, 180, 180), _))
      .Times(0);
  EXPECT_CALL(mock_canvas, OnRestore()).Times(1);

  display_list->Draw(&mock_canvas, skity::Rect::MakeLTRB(30, 30, 35, 35));
}

TEST(DisplayList, PartialReplayMultipleHitsInSameScope) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 200, 200), options);
  auto canvas = recorder.GetRecordingCanvas();

  canvas->Save();
  canvas->Translate(10, 5);
  canvas->DrawRect(skity::Rect::MakeLTRB(20, 20, 40, 40), skity::Paint{});
  canvas->DrawRect(skity::Rect::MakeLTRB(50, 20, 70, 40), skity::Paint{});
  canvas->Restore();
  canvas->DrawRect(skity::Rect::MakeLTRB(120, 120, 160, 160), skity::Paint{});

  auto display_list = recorder.FinishRecording();

  testing::StrictMock<MockCanvas> mock_canvas;
  EXPECT_CALL(mock_canvas, OnSave()).Times(1);
  EXPECT_CALL(mock_canvas, OnTranslate(10, 5)).Times(1);
  EXPECT_CALL(mock_canvas, OnDrawRect(skity::Rect::MakeLTRB(20, 20, 40, 40), _))
      .Times(1);
  EXPECT_CALL(mock_canvas, OnDrawRect(skity::Rect::MakeLTRB(50, 20, 70, 40), _))
      .Times(1);
  EXPECT_CALL(mock_canvas,
              OnDrawRect(skity::Rect::MakeLTRB(120, 120, 160, 160), _))
      .Times(0);
  EXPECT_CALL(mock_canvas, OnRestore()).Times(1);

  display_list->Draw(&mock_canvas, skity::Rect::MakeLTRB(30, 25, 65, 30));
}

TEST(DisplayList, PartialReplayOuterScopeContinuesAfterInnerRestore) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 200, 200), options);
  auto canvas = recorder.GetRecordingCanvas();

  canvas->Save();
  canvas->Translate(10, 0);
  canvas->Save();
  canvas->ClipRect(skity::Rect::MakeLTRB(0, 0, 40, 40));
  canvas->DrawRect(skity::Rect::MakeLTRB(10, 10, 30, 30), skity::Paint{});
  canvas->Restore();
  canvas->DrawRect(skity::Rect::MakeLTRB(80, 10, 110, 40), skity::Paint{});
  canvas->Restore();

  auto display_list = recorder.FinishRecording();

  testing::StrictMock<MockCanvas> mock_canvas;
  EXPECT_CALL(mock_canvas, OnSave()).Times(1);
  EXPECT_CALL(mock_canvas, OnTranslate(10, 0)).Times(1);
  EXPECT_CALL(mock_canvas, OnClipRect(_, _)).Times(0);
  EXPECT_CALL(mock_canvas, OnDrawRect(skity::Rect::MakeLTRB(10, 10, 30, 30), _))
      .Times(0);
  EXPECT_CALL(mock_canvas,
              OnDrawRect(skity::Rect::MakeLTRB(80, 10, 110, 40), _))
      .Times(1);
  EXPECT_CALL(mock_canvas, OnRestore()).Times(1);

  display_list->Draw(&mock_canvas, skity::Rect::MakeLTRB(95, 20, 100, 25));
}

TEST(DisplayList, PartialReplayWithoutRTree) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100));
  auto canvas = recorder.GetRecordingCanvas();
  canvas->DrawRect(skity::Rect::MakeLTRB(10, 10, 40, 40), skity::Paint{});

  auto display_list = recorder.FinishRecording();
  MockCanvas mock_canvas;

  EXPECT_CALL(mock_canvas, OnDrawRect(skity::Rect::MakeLTRB(10, 10, 40, 40), _))
      .Times(1);
  display_list->Draw(&mock_canvas, skity::Rect::MakeLTRB(20, 20, 30, 30));
}

TEST(DisplayList, PartialReplayEmptyRectNoOp) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 200, 200), options);
  auto canvas = recorder.GetRecordingCanvas();
  canvas->Save();
  canvas->Translate(10, 5);
  canvas->DrawRect(skity::Rect::MakeLTRB(20, 20, 40, 40), skity::Paint{});
  canvas->Restore();

  auto display_list = recorder.FinishRecording();
  testing::StrictMock<MockCanvas> mock_canvas;

  display_list->Draw(&mock_canvas, skity::Rect::MakeEmpty());
}

TEST(DisplayList, DrawGlyphsWithZeroCount) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100));
  auto canvas = recorder.GetRecordingCanvas();
  skity::Font font;
  skity::Paint paint;

  canvas->DrawGlyphs(0, nullptr, nullptr, nullptr, font, paint);

  auto display_list = recorder.FinishRecording();
  testing::StrictMock<MockCanvas> mock_canvas;

  EXPECT_CALL(mock_canvas, OnDrawGlyphs(0, _, _, _, _, _)).Times(1);
  display_list->Draw(&mock_canvas);
}

TEST(DisplayList, IgnoresNegativeGlyphCount) {
  testing::StrictMock<MockCanvas> canvas;
  canvas.DrawGlyphs(-1, nullptr, nullptr, nullptr, skity::Font{},
                    skity::Paint{});
}

TEST(DisplayList, DrawNullCanvasNoOp) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100), options);
  auto canvas = recorder.GetRecordingCanvas();
  canvas->DrawRect(skity::Rect::MakeLTRB(10, 10, 40, 40), skity::Paint{});

  auto display_list = recorder.FinishRecording();
  display_list->Draw(nullptr);
  display_list->Draw(nullptr, skity::Rect::MakeLTRB(10, 10, 20, 20));
}

TEST(DisplayList, DrawPreservesInitialMatrixForSetAndResetMatrix) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording();
  auto canvas = recorder.GetRecordingCanvas();

  const skity::Matrix recorded_matrix = skity::Matrix::Translate(20, 30);
  const skity::Rect transformed_rect = skity::Rect::MakeLTRB(0, 0, 10, 10);
  const skity::Rect reset_rect = skity::Rect::MakeLTRB(100, 100, 110, 110);
  canvas->SetMatrix(recorded_matrix);
  canvas->DrawRect(transformed_rect, skity::Paint{});
  canvas->ResetMatrix();
  canvas->DrawRect(reset_rect, skity::Paint{});

  auto display_list = recorder.FinishRecording();
  MockCanvas mock_canvas;
  const skity::Matrix initial_matrix =
      skity::Matrix::Translate(0, 200) * skity::Matrix::Scale(1, -1);
  mock_canvas.SetMatrix(initial_matrix);

  testing::InSequence sequence;
  EXPECT_CALL(mock_canvas, OnDrawRect(transformed_rect, _))
      .WillOnce([&](const skity::Rect&, const skity::Paint&) {
        EXPECT_EQ(mock_canvas.GetTotalMatrix(),
                  initial_matrix * recorded_matrix);
      });
  EXPECT_CALL(mock_canvas, OnDrawRect(reset_rect, _))
      .WillOnce([&](const skity::Rect&, const skity::Paint&) {
        EXPECT_EQ(mock_canvas.GetTotalMatrix(), initial_matrix);
      });

  display_list->Draw(&mock_canvas);
}

TEST(DisplayList, DrawPreservesInitialMatrixWithSaveRestore) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording();
  auto canvas = recorder.GetRecordingCanvas();

  const skity::Matrix recorded_transform = skity::Matrix::Translate(10, 5);
  const skity::Matrix recorded_matrix = skity::Matrix::Translate(20, 30);
  const skity::Rect set_rect = skity::Rect::MakeLTRB(0, 0, 10, 10);
  const skity::Rect reset_rect = skity::Rect::MakeLTRB(20, 20, 30, 30);
  const skity::Rect restored_rect = skity::Rect::MakeLTRB(40, 40, 50, 50);
  canvas->Concat(recorded_transform);
  canvas->Save();
  canvas->SetMatrix(recorded_matrix);
  canvas->DrawRect(set_rect, skity::Paint{});
  canvas->ResetMatrix();
  canvas->DrawRect(reset_rect, skity::Paint{});
  canvas->Restore();
  canvas->DrawRect(restored_rect, skity::Paint{});

  auto display_list = recorder.FinishRecording();
  MockCanvas mock_canvas;
  const skity::Matrix initial_matrix =
      skity::Matrix::Translate(0, 200) * skity::Matrix::Scale(1, -1);
  mock_canvas.SetMatrix(initial_matrix);

  testing::InSequence sequence;
  EXPECT_CALL(mock_canvas, OnSave()).Times(1);
  EXPECT_CALL(mock_canvas, OnDrawRect(set_rect, _))
      .WillOnce([&](const skity::Rect&, const skity::Paint&) {
        EXPECT_EQ(mock_canvas.GetTotalMatrix(),
                  initial_matrix * recorded_matrix);
      });
  EXPECT_CALL(mock_canvas, OnDrawRect(reset_rect, _))
      .WillOnce([&](const skity::Rect&, const skity::Paint&) {
        EXPECT_EQ(mock_canvas.GetTotalMatrix(), initial_matrix);
      });
  EXPECT_CALL(mock_canvas, OnRestore()).Times(1);
  EXPECT_CALL(mock_canvas, OnDrawRect(restored_rect, _))
      .WillOnce([&](const skity::Rect&, const skity::Paint&) {
        EXPECT_EQ(mock_canvas.GetTotalMatrix(),
                  initial_matrix * recorded_transform);
      });

  display_list->Draw(&mock_canvas);
}

TEST(DisplayList, DrawPreservesInitialMatrixInsideSaveLayer) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording();
  auto canvas = recorder.GetRecordingCanvas();

  const skity::Matrix recorded_transform = skity::Matrix::Translate(10, 5);
  const skity::Matrix recorded_matrix = skity::Matrix::Translate(20, 30);
  const skity::Rect layer_bounds = skity::Rect::MakeLTRB(0, 0, 200, 200);
  const skity::Rect set_rect = skity::Rect::MakeLTRB(0, 0, 10, 10);
  const skity::Rect reset_rect = skity::Rect::MakeLTRB(20, 20, 30, 30);
  const skity::Rect restored_rect = skity::Rect::MakeLTRB(40, 40, 50, 50);
  const skity::Paint layer_paint;
  canvas->Concat(recorded_transform);
  canvas->SaveLayer(layer_bounds, layer_paint);
  canvas->SetMatrix(recorded_matrix);
  canvas->DrawRect(set_rect, skity::Paint{});
  canvas->ResetMatrix();
  canvas->DrawRect(reset_rect, skity::Paint{});
  canvas->Restore();
  canvas->DrawRect(restored_rect, skity::Paint{});

  auto display_list = recorder.FinishRecording();
  MockCanvas mock_canvas;
  const skity::Matrix initial_matrix =
      skity::Matrix::Translate(0, 200) * skity::Matrix::Scale(1, -1);
  mock_canvas.SetMatrix(initial_matrix);

  testing::InSequence sequence;
  EXPECT_CALL(mock_canvas, OnSaveLayer(layer_bounds, layer_paint)).Times(1);
  EXPECT_CALL(mock_canvas, OnDrawRect(set_rect, _))
      .WillOnce([&](const skity::Rect&, const skity::Paint&) {
        EXPECT_EQ(mock_canvas.GetTotalMatrix(),
                  initial_matrix * recorded_matrix);
      });
  EXPECT_CALL(mock_canvas, OnDrawRect(reset_rect, _))
      .WillOnce([&](const skity::Rect&, const skity::Paint&) {
        EXPECT_EQ(mock_canvas.GetTotalMatrix(), initial_matrix);
      });
  EXPECT_CALL(mock_canvas, OnRestore()).Times(1);
  EXPECT_CALL(mock_canvas, OnDrawRect(restored_rect, _))
      .WillOnce([&](const skity::Rect&, const skity::Paint&) {
        EXPECT_EQ(mock_canvas.GetTotalMatrix(),
                  initial_matrix * recorded_transform);
      });

  display_list->Draw(&mock_canvas);
}

TEST(DisplayList, PartialDrawPreservesInitialMatrix) {
  skity::PictureRecorder recorder;
  skity::DisplayListBuildOptions options;
  options.build_rtree = true;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 200, 200), options);
  auto canvas = recorder.GetRecordingCanvas();

  const skity::Matrix recorded_matrix = skity::Matrix::Translate(20, 30);
  const skity::Rect transformed_rect = skity::Rect::MakeLTRB(0, 0, 10, 10);
  const skity::Rect reset_rect = skity::Rect::MakeLTRB(100, 100, 110, 110);
  canvas->SetMatrix(recorded_matrix);
  canvas->DrawRect(transformed_rect, skity::Paint{});
  canvas->ResetMatrix();
  canvas->DrawRect(reset_rect, skity::Paint{});

  auto display_list = recorder.FinishRecording();
  MockCanvas mock_canvas;
  const skity::Matrix initial_matrix =
      skity::Matrix::Translate(0, 200) * skity::Matrix::Scale(1, -1);
  mock_canvas.SetMatrix(initial_matrix);

  testing::InSequence sequence;
  EXPECT_CALL(mock_canvas, OnDrawRect(transformed_rect, _))
      .WillOnce([&](const skity::Rect&, const skity::Paint&) {
        EXPECT_EQ(mock_canvas.GetTotalMatrix(),
                  initial_matrix * recorded_matrix);
      });
  EXPECT_CALL(mock_canvas, OnDrawRect(reset_rect, _))
      .WillOnce([&](const skity::Rect&, const skity::Paint&) {
        EXPECT_EQ(mock_canvas.GetTotalMatrix(), initial_matrix);
      });

  display_list->Draw(&mock_canvas, skity::Rect::MakeLTRB(20, 30, 110, 110));
}

TEST(DisplayList, PartialDrawPreservesInitialMatrixWithoutRTree) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording();
  auto canvas = recorder.GetRecordingCanvas();

  const skity::Matrix recorded_matrix = skity::Matrix::Translate(20, 30);
  const skity::Rect rect = skity::Rect::MakeLTRB(0, 0, 10, 10);
  canvas->SetMatrix(recorded_matrix);
  canvas->DrawRect(rect, skity::Paint{});

  auto display_list = recorder.FinishRecording();
  MockCanvas mock_canvas;
  const skity::Matrix initial_matrix =
      skity::Matrix::Translate(0, 200) * skity::Matrix::Scale(1, -1);
  mock_canvas.SetMatrix(initial_matrix);

  EXPECT_CALL(mock_canvas, OnDrawRect(rect, _))
      .WillOnce([&](const skity::Rect&, const skity::Paint&) {
        EXPECT_EQ(mock_canvas.GetTotalMatrix(),
                  initial_matrix * recorded_matrix);
      });

  display_list->Draw(&mock_canvas, skity::Rect::MakeLTRB(0, 0, 10, 10));
}

TEST(DisplayList, SetAndResetMatrixInsideSingularOrSmallScaleLayer) {
  const skity::Matrix singular(1.f, 1.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.f, 1.f);
  const skity::Matrix small_scale =
      skity::Matrix::Scale(0.01f, 0.01f) * skity::Matrix::Skew(0.25f, 0.f);
  for (const auto& initial_matrix : {singular, small_scale}) {
    SCOPED_TRACE(initial_matrix == singular
                     ? "singular layer transform"
                     : "small invertible layer transform");
    skity::PictureRecorder recorder;
    recorder.BeginRecording();
    auto* canvas = recorder.GetRecordingCanvas();
    canvas->SetMatrix(initial_matrix);
    canvas->SaveLayer(skity::Rect::MakeWH(10000.f, 10000.f), skity::Paint{});

    // A failed layer inverse must not change the requested total matrix.
    const auto requested_matrix = skity::Matrix::Translate(30.f, 40.f);
    canvas->SetMatrix(requested_matrix);
    EXPECT_EQ(canvas->GetTotalMatrix(), requested_matrix);
    canvas->ResetMatrix();
    EXPECT_TRUE(canvas->GetTotalMatrix().IsIdentity());

    canvas->Restore();
    EXPECT_EQ(canvas->GetTotalMatrix(), initial_matrix);
  }
}

TEST(DisplayList, ClipRect) {
  {
    skity::PictureRecorder recorder;
    recorder.BeginRecording();
    auto canvas = recorder.GetRecordingCanvas();

    canvas->ClipRect(skity::Rect::MakeLTRB(0, 0, 100, 100),
                     skity::Canvas::ClipOp::kIntersect);
    auto display_list = recorder.FinishRecording();
    MockCanvas mock_canvas;
    EXPECT_CALL(mock_canvas, OnClipRect(skity::Rect::MakeLTRB(0, 0, 100, 100),
                                        skity::Canvas::ClipOp::kIntersect))
        .Times(1);
    display_list->Draw(&mock_canvas);
  }
  {
    skity::PictureRecorder recorder;
    recorder.BeginRecording();
    auto canvas = recorder.GetRecordingCanvas();

    canvas->ClipRect(skity::Rect::MakeLTRB(0, 0, 100, 100),
                     skity::Canvas::ClipOp::kDifference);
    auto display_list = recorder.FinishRecording();
    MockCanvas mock_canvas;
    EXPECT_CALL(mock_canvas, OnClipRect(skity::Rect::MakeLTRB(0, 0, 100, 100),
                                        skity::Canvas::ClipOp::kDifference))
        .Times(1);
    display_list->Draw(&mock_canvas);
  }
}

TEST(DisplayList, ClipRRect) {
  {
    skity::PictureRecorder recorder;
    recorder.BeginRecording();
    auto canvas = recorder.GetRecordingCanvas();

    canvas->ClipRRect(
        skity::RRect::MakeRectXY(skity::Rect::MakeLTRB(0, 0, 100, 100), 10, 10),
        skity::Canvas::ClipOp::kIntersect);
    auto display_list = recorder.FinishRecording();
    MockCanvas mock_canvas;
    EXPECT_CALL(mock_canvas,
                OnClipRRect(skity::RRect::MakeRectXY(
                                skity::Rect::MakeLTRB(0, 0, 100, 100), 10, 10),
                            skity::Canvas::ClipOp::kIntersect))
        .Times(1);
    display_list->Draw(&mock_canvas);
  }
  {
    skity::PictureRecorder recorder;
    recorder.BeginRecording();
    auto canvas = recorder.GetRecordingCanvas();

    canvas->ClipRRect(
        skity::RRect::MakeRectXY(skity::Rect::MakeLTRB(0, 0, 100, 100), 10, 10),
        skity::Canvas::ClipOp::kDifference);
    auto display_list = recorder.FinishRecording();
    MockCanvas mock_canvas;
    EXPECT_CALL(mock_canvas,
                OnClipRRect(skity::RRect::MakeRectXY(
                                skity::Rect::MakeLTRB(0, 0, 100, 100), 10, 10),
                            skity::Canvas::ClipOp::kDifference))
        .Times(1);
    display_list->Draw(&mock_canvas);
  }
}

TEST(DisplayList, DrawDRRect) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording();
  auto canvas = recorder.GetRecordingCanvas();
  skity::Paint paint;
  canvas->DrawDRRect(
      skity::RRect::MakeRectXY(skity::Rect::MakeLTRB(0, 0, 100, 100), 10, 10),
      skity::RRect::MakeRectXY(skity::Rect::MakeLTRB(10, 10, 90, 90), 5, 5),
      paint);
  auto display_list = recorder.FinishRecording();
  MockCanvas mock_canvas;
  EXPECT_CALL(mock_canvas,
              OnDrawDRRect(skity::RRect::MakeRectXY(
                               skity::Rect::MakeLTRB(0, 0, 100, 100), 10, 10),
                           skity::RRect::MakeRectXY(
                               skity::Rect::MakeLTRB(10, 10, 90, 90), 5, 5),
                           paint))
      .Times(1);
  display_list->Draw(&mock_canvas);
}

TEST(DisplayList, CheckProperties) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100));
  auto canvas = recorder.GetRecordingCanvas();

  skity::Paint paint;
  canvas->DrawRect(skity::Rect::MakeWH(10, 10), paint);

  auto display_list = recorder.FinishRecording();
  EXPECT_FALSE(display_list->HasSaveLayer());
  EXPECT_FALSE(display_list->HasShader());
  EXPECT_FALSE(display_list->HasColorFilter());
  EXPECT_FALSE(display_list->HasMaskFilter());
  EXPECT_FALSE(display_list->HasImageFilter());

  // Test SaveLayer
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100));
  canvas = recorder.GetRecordingCanvas();
  canvas->SaveLayer(skity::Rect::MakeWH(100, 100), paint);
  canvas->Restore();
  display_list = recorder.FinishRecording();
  EXPECT_TRUE(display_list->HasSaveLayer());

  // Test Shader
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100));
  canvas = recorder.GetRecordingCanvas();
  skity::Point pts[] = {skity::Point(0.f, 0.f, 0.f, 1.f),
                        skity::Point(100.f, 100.f, 0.f, 1.f)};
  skity::Vec4 colors[] = {skity::Vec4(1.f, 0.f, 0.f, 1.f),
                          skity::Vec4(0.f, 0.f, 1.f, 1.f)};
  paint.SetShader(skity::Shader::MakeLinear(pts, colors, nullptr, 2));
  canvas->DrawRect(skity::Rect::MakeWH(10, 10), paint);
  display_list = recorder.FinishRecording();
  EXPECT_TRUE(display_list->HasShader());
  paint.SetShader(nullptr);

  // Test ColorFilter
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100));
  canvas = recorder.GetRecordingCanvas();
  paint.SetColorFilter(
      skity::ColorFilters::Blend(skity::Color_RED, skity::BlendMode::kSrc));
  canvas->DrawRect(skity::Rect::MakeWH(10, 10), paint);
  display_list = recorder.FinishRecording();
  EXPECT_TRUE(display_list->HasColorFilter());
  paint.SetColorFilter(nullptr);

  // Test MaskFilter
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100));
  canvas = recorder.GetRecordingCanvas();
  // Using MakeBlur with enum value for Normal style
  paint.SetMaskFilter(
      skity::MaskFilter::MakeBlur(skity::BlurStyle::kNormal, 10));
  canvas->DrawRect(skity::Rect::MakeWH(10, 10), paint);
  display_list = recorder.FinishRecording();
  EXPECT_TRUE(display_list->HasMaskFilter());
  paint.SetMaskFilter(nullptr);

  // Test ImageFilter
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100));
  canvas = recorder.GetRecordingCanvas();
  paint.SetImageFilter(skity::ImageFilters::Blur(10, 10));
  canvas->DrawRect(skity::Rect::MakeWH(10, 10), paint);
  display_list = recorder.FinishRecording();
  EXPECT_TRUE(display_list->HasImageFilter());
  paint.SetImageFilter(nullptr);
}

TEST(DisplayList, CheckPropertiesWithDrawPaint) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeLTRB(0, 0, 100, 100));
  auto canvas = recorder.GetRecordingCanvas();

  skity::Paint paint;
  skity::Point pts[] = {skity::Point(0.f, 0.f, 0.f, 1.f),
                        skity::Point(100.f, 100.f, 0.f, 1.f)};
  skity::Vec4 colors[] = {skity::Vec4(1.f, 0.f, 0.f, 1.f),
                          skity::Vec4(0.f, 0.f, 1.f, 1.f)};
  paint.SetShader(skity::Shader::MakeLinear(pts, colors, nullptr, 2));

  canvas->DrawPaint(paint);

  auto display_list = recorder.FinishRecording();
  EXPECT_TRUE(display_list->HasShader());
}
