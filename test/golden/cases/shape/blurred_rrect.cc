// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <filesystem>
#include <skity/effect/image_filter.hpp>
#include <skity/effect/mask_filter.hpp>
#include <skity/graphic/color.hpp>
#include <skity/graphic/color_space.hpp>
#include <skity/graphic/paint.hpp>
#include <skity/recorder/picture_recorder.hpp>

#include "common/golden_test_check.hpp"

namespace {

constexpr const char* kBlurredRRectGoldenDir = CASE_DIR "blurred_rrect/";

struct PathListContext {
  explicit PathListContext(const char* name) : path(kBlurredRRectGoldenDir) {
    path.append(name);
  }

  skity::testing::PathList ToPathList() const {
    return {
        .cpu_tess_path = path.c_str(),
        .gpu_tess_path = path.c_str(),
        .coverage_aa_path = path.c_str(),
    };
  }

  std::filesystem::path path;
};

}  // namespace

TEST(BlurredRRectGolden, RectBlurVariants) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(320, 220));
  auto* canvas = recorder.GetRecordingCanvas();
  canvas->Clear(skity::Color_WHITE);

  // Isotropic MaskFilter
  skity::Paint mask_paint;
  mask_paint.SetColor(skity::ColorSetARGB(255, 220, 60, 60));
  mask_paint.SetMaskFilter(
      skity::MaskFilter::MakeBlur(skity::BlurStyle::kNormal, 10.f));
  canvas->DrawRect(skity::Rect::MakeXYWH(28, 28, 70, 56), mask_paint);

  // Anisotropic ImageFilters::Blur
  skity::Paint aniso_paint;
  aniso_paint.SetColor(skity::ColorSetARGB(255, 45, 110, 230));
  aniso_paint.SetImageFilter(skity::ImageFilters::Blur(14.f, 3.f));
  canvas->DrawRect(skity::Rect::MakeXYWH(135, 28, 70, 56), aniso_paint);

  // Single-axis horizontal blur (sigma_y == 0)
  skity::Paint h_paint;
  h_paint.SetColor(skity::ColorSetARGB(255, 20, 165, 110));
  h_paint.SetImageFilter(skity::ImageFilters::Blur(12.f, 0.f));
  canvas->DrawRect(skity::Rect::MakeXYWH(240, 28, 52, 56), h_paint);

  // Single-axis vertical blur (sigma_x == 0)
  skity::Paint v_paint;
  v_paint.SetColor(skity::ColorSetARGB(255, 140, 70, 220));
  v_paint.SetImageFilter(skity::ImageFilters::Blur(0.f, 12.f));
  canvas->DrawRect(skity::Rect::MakeXYWH(28, 126, 70, 52), v_paint);

  // Sub-pixel sigma (0.5px)
  skity::Paint sub_paint;
  sub_paint.SetColor(skity::ColorSetARGB(255, 235, 130, 30));
  sub_paint.SetImageFilter(skity::ImageFilters::Blur(0.5f, 0.5f));
  canvas->DrawRect(skity::Rect::MakeXYWH(135, 126, 70, 52), sub_paint);

  // Thin 1px rect with large blur
  skity::Paint thin_paint;
  thin_paint.SetColor(skity::Color_BLACK);
  thin_paint.SetImageFilter(skity::ImageFilters::Blur(10.f, 4.f));
  canvas->DrawRect(skity::Rect::MakeXYWH(265, 126, 1.f, 52.f), thin_paint);

  auto dl = recorder.FinishRecording();
  PathListContext ctx("rect_blur_variants.png");
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 320, 220,
                                                   ctx.ToPathList()));
}

TEST(BlurredRRectGolden, RectAffineTransforms) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(340, 240));
  auto* canvas = recorder.GetRecordingCanvas();
  canvas->Clear(skity::Color_WHITE);

  // Rotated 30deg with anisotropic blur (respectCTM = true)
  canvas->Save();
  canvas->Translate(80.f, 64.f);
  canvas->Rotate(30.f);
  skity::Paint rot1;
  rot1.SetColor(skity::ColorSetARGB(230, 37, 99, 235));
  rot1.SetImageFilter(skity::ImageFilters::Blur(14.f, 2.f));
  canvas->DrawRect(skity::Rect::MakeLTRB(-34, -22, 34, 22), rot1);
  canvas->Restore();

  // Rotated 45deg with single-axis blur
  canvas->Save();
  canvas->Translate(240.f, 64.f);
  canvas->Rotate(45.f);
  skity::Paint rot2;
  rot2.SetColor(skity::ColorSetARGB(230, 5, 150, 105));
  rot2.SetImageFilter(skity::ImageFilters::Blur(12.f, 0.f));
  canvas->DrawRect(skity::Rect::MakeLTRB(-32, -20, 32, 20), rot2);
  canvas->Restore();

  // Skewed with anisotropic blur
  canvas->Save();
  canvas->Translate(85.f, 174.f);
  canvas->Skew(0.45f, -0.1f);
  skity::Paint skew1;
  skew1.SetColor(skity::ColorSetARGB(230, 220, 38, 38));
  skew1.SetImageFilter(skity::ImageFilters::Blur(10.f, 3.f));
  canvas->DrawRect(skity::Rect::MakeLTRB(-32, -22, 32, 22), skew1);
  canvas->Restore();

  // Skewed with single-axis blur (exercises perpendicular AA on unblurred axis)
  canvas->Save();
  canvas->Translate(240.f, 174.f);
  canvas->Skew(0.5f, 0.f);
  skity::Paint skew2;
  skew2.SetColor(skity::ColorSetARGB(255, 124, 58, 237));
  skew2.SetImageFilter(skity::ImageFilters::Blur(10.f, 0.f));
  canvas->DrawRect(skity::Rect::MakeLTRB(-32, -22, 32, 22), skew2);
  canvas->Restore();

  auto dl = recorder.FinishRecording();
  PathListContext ctx("rect_affine_transforms.png");
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 340, 240,
                                                   ctx.ToPathList()));
}

TEST(BlurredRRectGolden, RectColorSpaceAndBatch) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(320, 220));
  auto* canvas = recorder.GetRecordingCanvas();
  canvas->Clear(skity::ColorSetARGB(255, 242, 244, 248));

  // Card shadow via MaskFilter::MakeBlur + foreground white card rect
  skity::Paint shadow_paint;
  shadow_paint.SetColor(skity::ColorSetARGB(120, 15, 23, 42));
  shadow_paint.SetMaskFilter(
      skity::MaskFilter::MakeBlur(skity::BlurStyle::kNormal, 10.f));
  canvas->DrawRect(skity::Rect::MakeXYWH(28, 32, 110, 72), shadow_paint);
  skity::Paint card_paint;
  card_paint.SetColor(skity::Color_WHITE);
  canvas->DrawRect(skity::Rect::MakeXYWH(28, 24, 110, 72), card_paint);

  // Translucent blurred rect via ImageFilters::Blur
  skity::Paint translucent_paint;
  translucent_paint.SetColor(skity::ColorSetARGB(140, 59, 130, 246));
  translucent_paint.SetImageFilter(skity::ImageFilters::Blur(8.f, 8.f));
  canvas->DrawRect(skity::Rect::MakeXYWH(176, 24, 110, 72), translucent_paint);

  // Display P3 wide-gamut blurred rect clamped before premultiplication
  skity::Paint p3_paint;
  p3_paint.SetColor4f(skity::Color4f{1.f, 0.f, 0.f, 1.f},
                      skity::ColorSpace::DisplayP3());
  p3_paint.SetImageFilter(skity::ImageFilters::Blur(10.f, 10.f));
  canvas->DrawRect(skity::Rect::MakeXYWH(28, 128, 110, 62), p3_paint);

  // Batched mixed-opacity blurred rects (MaskFilter + ImageFilters::Blur)
  canvas->Save();
  canvas->ClipRect(skity::Rect::MakeXYWH(168, 122, 128, 76));
  for (int i = 0; i < 3; ++i) {
    skity::Paint p;
    p.SetColor(skity::ColorSetARGB(i == 1 ? 150 : 255, 20 + i * 90,
                                   160 - i * 40, 220));
    if (i == 1) {
      p.SetImageFilter(skity::ImageFilters::Blur(6.f, 6.f));
    } else {
      p.SetMaskFilter(skity::MaskFilter::MakeBlur(skity::BlurStyle::kNormal,
                                                  4.f + i * 3.f));
    }
    canvas->DrawRect(skity::Rect::MakeXYWH(178 + i * 34, 132, 42, 50), p);
  }
  canvas->Restore();

  auto dl = recorder.FinishRecording();
  PathListContext ctx("rect_color_space_and_batch.png");
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 320, 220,
                                                   ctx.ToPathList()));
}
