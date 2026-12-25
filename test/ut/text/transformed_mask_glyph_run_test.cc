// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/text/transformed_mask_glyph_run.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <vector>

#include "src/render/hw/draw/hw_dynamic_text_draw.hpp"
#include "src/render/text/atlas/atlas_manager.hpp"
#include "src/render/text/atlas_glyph_run.hpp"
#include "test/ut/gpu/fake_gpu_context.hpp"
#include "test/ut/text/emoji_test_glyph.hpp"
#include "test/ut/text/recording_glyph_draw_target.hpp"

namespace skity {
namespace transformed_mask {

namespace {

AtlasGlyphBatch MakeGlyphBatch() {
  AtlasGlyphBatch batch{0, GlyphFormat::A8, {}};
  batch.used_texture_mask = 1;
  batch.quads.emplace_back(Vec4{0.f, 0.f, 10.f, 10.f}, Vec2{0.f, 0.f},
                           Vec2{10.f, 10.f});
  return batch;
}

}  // namespace

class TransformedMaskBearingTest : public ::testing::TestWithParam<bool> {};

TEST_P(TransformedMaskBearingTest,
       UsesRasterizedBearingForColdAndCachedGlyphs) {
  const bool color = GetParam();
  const char* font_path = SKITY_FONT_DIR "fonts/resources/Roboto-Regular.ttf";
  if (color) {
#if SKITY_TEST_CT_FONT
    font_path = "/System/Library/Fonts/Apple Color Emoji.ttc";
#else
    font_path = test::kTestEmoji.font_path;
#endif
  }
  auto face = Typeface::MakeFromFile(font_path);
  ASSERT_NE(face, nullptr);
  GlyphID glyph =
      face->UnicharToGlyph(color ? test::kTestEmoji.codepoint : 'j');
  ASSERT_NE(glyph, 0);
  const AtlasFormat format = color ? AtlasFormat::RGBA32 : AtlasFormat::A8;
  for (float offset : {0.f, 0.25f}) {
    for (float density : {1.f, 2.f}) {
      SCOPED_TRACE(::testing::Message()
                   << "offset=" << offset << " density=" << density);
      test::FakeGPUContext gpu;
      ASSERT_TRUE(gpu.Init());
      auto& manager = *gpu.GetAtlasManager();
      ArenaAllocator arena;
      Font font(face, 64.f);
      Paint paint;
      Matrix transform;
      transform.SetPersp0(0.00001f);
      Point origin{17.25f, 29.5f, 0.f, 1.f};
      float x = 12.f + offset;
      float y = 40.f + offset;
      const Matrix position = transform * Matrix::Translate(origin.x, origin.y);
      // A 64px glyph fits both atlases at either density, and this weak
      // perspective needs no supersampling: the creation scale stays one.
      const float scale = 1.f;
      const Matrix creation = Matrix::Scale(scale, scale);
      const GlyphData* bitmap = nullptr;
      font.LoadGlyphBitmap(&glyph, 1, &bitmap, paint, density, creation);
      ASSERT_NE(bitmap, nullptr);
      const auto image = bitmap->Image();
      ASSERT_GT(image.width, 0.f);
      ASSERT_GT(image.height, 0.f);
      ASSERT_NE(image.origin_y, 0.f);
      const Rect raster_bounds =
          Rect::MakeXYWH(scale * x + image.origin_x, scale * y - image.origin_y,
                         image.width / density, image.height / density);
      const Rect expected = MapBounds(
          position * Matrix::Scale(1.f / scale, 1.f / scale), raster_bounds);
      for (int repeat = 0; repeat < 2; ++repeat) {
        SCOPED_TRACE(repeat);
        GlyphSubRunList runs;
        AppendGlyphRuns({1, &glyph, origin, &x, &y, font}, paint, format, false,
                        {manager, arena, density, transform}, runs);
        ASSERT_EQ(runs.size(), 1u);
        const auto operation = test::RecordAtlasGlyphRun(
            *runs[0], {arena, Matrix{}, transform, false});
        ASSERT_NE(operation.draw, nullptr);
        EXPECT_NEAR(operation.layer_bounds.Left(), expected.Left(), 0.001f);
        EXPECT_NEAR(operation.layer_bounds.Top(), expected.Top(), 0.001f);
        EXPECT_NEAR(operation.layer_bounds.Right(), expected.Right(), 0.001f);
        EXPECT_NEAR(operation.layer_bounds.Bottom(), expected.Bottom(), 0.001f);
      }
    }
  }
}

INSTANTIATE_TEST_SUITE_P(A8AndColor, TransformedMaskBearingTest,
                         ::testing::Bool());

TEST(TransformedMaskGlyphRunTest, BitmapOnlyStrokeFallsBackToStrokeColorFill) {
  Paint paint;
  paint.SetStyle(Paint::kStroke_Style);
  paint.SetFillColor(Color_RED);
  paint.SetStrokeColor(Color_BLUE);

  Paint fallback = MakeBitmapOnlyFillPaint(paint);

  EXPECT_EQ(fallback.GetStyle(), Paint::kFill_Style);
  EXPECT_EQ(fallback.GetFillColor(), paint.GetStrokeColor());
}

TEST(TransformedMaskGlyphRunTest,
     BitmapOnlyFillAndCombinedStylesFallBackToFillColor) {
  Paint paint;
  paint.SetFillColor(Color_RED);
  paint.SetStrokeColor(Color_BLUE);

  for (Paint::Style style : {Paint::kFill_Style, Paint::kStrokeAndFill_Style,
                             Paint::kStrokeThenFill_Style}) {
    paint.SetStyle(style);
    Paint fallback = MakeBitmapOnlyFillPaint(paint);

    EXPECT_EQ(fallback.GetStyle(), Paint::kFill_Style);
    EXPECT_EQ(fallback.GetFillColor(), paint.GetFillColor());
  }
}

TEST(TransformedMaskGlyphRunTest, QuantizesCreationScaleDown) {
  constexpr float kBucketsPerOctave = 4.f;
  float input = 3.9f;
  float quantized = QuantizeCreationScaleDown(input);

  EXPECT_GT(quantized, 0.f);
  EXPECT_LE(quantized, input);
  EXPECT_GT(quantized * std::exp2(1.f / kBucketsPerOctave), input);
  EXPECT_FLOAT_EQ(QuantizeCreationScaleDown(1.f), 1.f);
  EXPECT_FLOAT_EQ(QuantizeCreationScaleDown(0.f), 0.f);
  EXPECT_FLOAT_EQ(
      QuantizeCreationScaleDown(std::numeric_limits<float>::infinity()), 0.f);
}

TEST(TransformedMaskGlyphRunTest, AccountsForAtlasAllocatorPadding) {
  AtlasConfig a8_config{AtlasFormat::A8, false};
  AtlasConfig rgba_config{AtlasFormat::RGBA32, false};

  EXPECT_EQ(MaximumAtlasGlyphDimension(a8_config), 508u);
  EXPECT_EQ(MaximumAtlasGlyphDimension(rgba_config), 252u);
}

TEST(TransformedMaskGlyphRunTest, ReducesScaleToFitPhysicalAtlasPixels) {
  constexpr float kLogicalGlyphDimension = 64.f;
  constexpr float kContextScale = 2.f;
  constexpr uint32_t kMaximumDimension = 252;
  float creation_scale = FitCreationScaleToAtlas(
      8.f, kLogicalGlyphDimension, kContextScale, kMaximumDimension);

  ASSERT_GT(creation_scale, 0.f);
  EXPECT_LT(creation_scale, 8.f);
  EXPECT_LE(kLogicalGlyphDimension * kContextScale * creation_scale + 2.f,
            static_cast<float>(kMaximumDimension));
}

TEST(TransformedMaskGlyphRunTest,
     ViewDifferenceReplacesCreationMatrixWithPositionMatrix) {
  Matrix perspective;
  perspective.SetPersp1(0.002f);
  Matrix position_matrix = Matrix::Translate(120.f, 80.f) * perspective *
                           Matrix::RotateDeg(-35.f, Vec3{1.f, 0.f, 0.f});
  Matrix creation_matrix = Matrix::Scale(2.25f, 2.25f);
  Matrix view_difference;

  ASSERT_TRUE(ComputeViewDifference(position_matrix, creation_matrix,
                                    &view_difference));

  Vec4 local_point{23.f, -11.f, 0.f, 1.f};
  Vec4 through_creation = view_difference * (creation_matrix * local_point);
  Vec4 through_position = position_matrix * local_point;
  for (int index = 0; index < 4; ++index) {
    EXPECT_NEAR(through_creation[index], through_position[index], 0.0001f);
  }

  // Context scale belongs to the surface MVP. Applying it after both sides
  // preserves the same relation; it must not be folded into view_difference.
  Matrix context_scale = Matrix::Scale(2.f, 2.f);
  Vec4 device_from_creation = context_scale * through_creation;
  Vec4 device_from_position = context_scale * through_position;
  for (int index = 0; index < 4; ++index) {
    EXPECT_NEAR(device_from_creation[index], device_from_position[index],
                0.0001f);
  }
}

TEST(TransformedMaskGlyphRunTest, RejectsSingularCreationMatrix) {
  Matrix view_difference;
  EXPECT_FALSE(ComputeViewDifference(Matrix(), Matrix::Scale(0.f, 1.f),
                                     &view_difference));
}

TEST(TransformedMaskGlyphRunTest, MapsFiniteBounds) {
  Matrix transform = Matrix::Translate(8.f, -5.f) * Matrix::Scale(2.f, 3.f);
  Rect mapped = MapBounds(transform, Rect::MakeLTRB(1.f, 2.f, 4.f, 6.f));

  EXPECT_EQ(mapped, Rect::MakeLTRB(10.f, 1.f, 16.f, 13.f));
}

TEST(TransformedMaskGlyphRunTest, UsesConservativeBoundsAcrossHorizon) {
  Matrix perspective;
  perspective.SetPersp0(-0.1f);
  Rect mapped = MapBounds(perspective, Rect::MakeLTRB(0.f, 0.f, 20.f, 10.f));

  EXPECT_LE(mapped.Left(), -1E8F);
  EXPECT_LE(mapped.Top(), -1E8F);
  EXPECT_GE(mapped.Right(), 1E8F);
  EXPECT_GE(mapped.Bottom(), 1E8F);
}

TEST(TransformedMaskGlyphRunTest, MergesTextDrawsWithSamePerspectiveTransform) {
  Matrix perspective;
  perspective.SetPersp0(0.002f);
  Matrix transform = Matrix::Translate(120.f, 80.f) * perspective *
                     Matrix::RotateDeg(-35.f, Vec3{1.f, 0.f, 0.f});
  HWDynamicTextDraw first_draw(transform, Matrix{}, MakeGlyphBatch(), Paint{},
                               {}, nullptr, TextAtlasEffect::kColor, false);
  HWDynamicTextDraw second_draw(transform, Matrix{}, MakeGlyphBatch(), Paint{},
                                {}, nullptr, TextAtlasEffect::kColor, false);
  first_draw.SetLayerSpaceBounds(Rect::MakeLTRB(0.f, 0.f, 10.f, 10.f));
  second_draw.SetLayerSpaceBounds(Rect::MakeLTRB(20.f, 20.f, 30.f, 30.f));

  EXPECT_TRUE(first_draw.MergeIfPossible(&second_draw));
  EXPECT_EQ(first_draw.GetLayerSpaceBounds(),
            Rect::MakeLTRB(0.f, 0.f, 30.f, 30.f));
}

TEST(TransformedMaskGlyphRunTest, RejectsTextDrawsWithDifferentTransforms) {
  Matrix first_transform;
  first_transform.SetPersp0(0.002f);
  Matrix second_transform = first_transform;
  second_transform.PostTranslate(1.f, 0.f);
  HWDynamicTextDraw first_draw(first_transform, Matrix{}, MakeGlyphBatch(),
                               Paint{}, {}, nullptr, TextAtlasEffect::kColor,
                               false);
  HWDynamicTextDraw second_draw(second_transform, Matrix{}, MakeGlyphBatch(),
                                Paint{}, {}, nullptr, TextAtlasEffect::kColor,
                                false);

  EXPECT_FALSE(first_draw.MergeIfPossible(&second_draw));
}

TEST(TransformedMaskGlyphRunTest, KeepsIdentityTextDrawMerging) {
  HWDynamicTextDraw first_draw(Matrix{}, Matrix{}, MakeGlyphBatch(), Paint{},
                               {}, nullptr, TextAtlasEffect::kA8Coverage,
                               false);
  HWDynamicTextDraw second_draw(Matrix{}, Matrix{}, MakeGlyphBatch(), Paint{},
                                {}, nullptr, TextAtlasEffect::kA8Coverage,
                                false);

  EXPECT_TRUE(first_draw.MergeIfPossible(&second_draw));
}

TEST(TransformedMaskGlyphRunTest, EnforcesNonOverlappingDrawConstraint) {
  HWDynamicTextDraw first_draw(Matrix{}, Matrix{}, MakeGlyphBatch(), Paint{},
                               {}, nullptr, TextAtlasEffect::kColor, false);
  HWDynamicTextDraw overlapping_draw(Matrix{}, Matrix{}, MakeGlyphBatch(),
                                     Paint{}, {}, nullptr,
                                     TextAtlasEffect::kColor, false);
  HWDynamicTextDraw disjoint_draw(Matrix{}, Matrix{}, MakeGlyphBatch(), Paint{},
                                  {}, nullptr, TextAtlasEffect::kColor, false);
  HWDynamicTextDraw regular_draw(Matrix{}, Matrix{}, MakeGlyphBatch(), Paint{},
                                 {}, nullptr, TextAtlasEffect::kColor, false);

  first_draw.SetLayerSpaceBounds(Rect::MakeLTRB(0.f, 0.f, 10.f, 10.f));
  overlapping_draw.SetLayerSpaceBounds(Rect::MakeLTRB(5.f, 0.f, 15.f, 10.f));
  disjoint_draw.SetLayerSpaceBounds(Rect::MakeLTRB(20.f, 0.f, 30.f, 10.f));
  regular_draw.SetLayerSpaceBounds(Rect::MakeLTRB(40.f, 0.f, 50.f, 10.f));
  first_draw.SetRequiresNonOverlappingDraws(true);
  overlapping_draw.SetRequiresNonOverlappingDraws(true);
  disjoint_draw.SetRequiresNonOverlappingDraws(true);

  EXPECT_FALSE(first_draw.MergeIfPossible(&overlapping_draw));
  EXPECT_TRUE(first_draw.MergeIfPossible(&disjoint_draw));
  EXPECT_FALSE(first_draw.MergeIfPossible(&regular_draw));
}

}  // namespace transformed_mask
}  // namespace skity
