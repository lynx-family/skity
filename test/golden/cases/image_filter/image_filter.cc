// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <filesystem>
#include <skity/effect/color_filter.hpp>
#include <skity/effect/image_filter.hpp>
#include <skity/graphic/bitmap.hpp>
#include <skity/recorder/picture_recorder.hpp>

#include "common/golden_test_check.hpp"
#include "common/golden_test_env.hpp"

constexpr const char* kGoldenTestDir = CASE_DIR;
constexpr const char* kGoldenTestCoverageAADir = CASE_DIR "coverage_aa_images/";

namespace {

struct PathListContext {
  explicit PathListContext(const char* name)
      : expected_path(kGoldenTestDir),
        coverage_aa_path(kGoldenTestCoverageAADir) {
    expected_path.append(name);
    coverage_aa_path.append(name);
  }

  skity::testing::PathList ToPathList() const {
    return {
        .cpu_tess_path = expected_path.c_str(),
        .gpu_tess_path = expected_path.c_str(),
        .coverage_aa_path = coverage_aa_path.c_str(),
    };
  }

  std::filesystem::path expected_path;
  std::filesystem::path coverage_aa_path;
};

}  // namespace

TEST(ImageFilterGolden, BlurFilter_10_5) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(200, 200));

  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetColor(skity::Color_RED);
  paint.SetImageFilter(skity::ImageFilters::Blur(10, 5));

  auto canvas = recorder.GetRecordingCanvas();

  canvas->Save();
  canvas->Translate(50.f, 50.f);
  canvas->DrawRect(skity::Rect::MakeWH(100, 100), paint);
  canvas->Restore();

  PathListContext context("blur_filter_10_5.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 200, 200,
                                                   context.ToPathList()));
}

TEST(ImageFilterGolden, ColorFilterAfterDownsampledBlur) {
  using namespace skity;
  auto* env = skity::testing::GoldenTestEnv::GetInstance();
  Paint paint;
  paint.SetAntiAlias(true);
  paint.SetImageFilter(ImageFilters::Blur(10, 5));
  auto render = [&] {
    auto texture = env->RenderToTexture(200, 200, [&](Canvas* canvas) {
      canvas->DrawRect(Rect::MakeXYWH(50, 50, 100, 100), paint);
    });
    return texture ? texture->ReadPixels() : nullptr;
  };

  paint.SetColor(Color_RED);
  auto plain = render();
  paint.SetColor(Color_BLUE);
  paint.SetColorFilter(ColorFilters::Blend(Color_RED, BlendMode::kSrcIn));
  auto tinted = render();

  ASSERT_TRUE(plain);
  ASSERT_TRUE(tinted);
  auto diff = skity::testing::ComparePixelsExact(plain, tinted);
  EXPECT_TRUE(diff.passed) << diff.diff_pixel_count << " pixels differ";
}

TEST(ImageFilterGolden, BlurFilter_10_5_Perspective) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(200, 200));

  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetColor(skity::Color_RED);
  paint.SetImageFilter(skity::ImageFilters::Blur(10, 5));

  auto canvas = recorder.GetRecordingCanvas();

  canvas->Save();
  canvas->Translate(50.f, 50.f);
  canvas->Concat(skity::Matrix{
      2000, 0, 0,
      0,  //
      0, 2000, 0,
      0,  //
      800, 1200, 1,
      1,  //
      0, 0, 2000,
      2000,  //
  });
  canvas->DrawRect(skity::Rect::MakeWH(100, 100), paint);
  canvas->Restore();

  PathListContext context("blur_filter_10_5_perspective.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 200, 200,
                                                   context.ToPathList()));
}

TEST(ImageFilterGolden, BlurFilter_10_10) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(200, 200));

  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetColor(skity::Color_RED);
  paint.SetImageFilter(skity::ImageFilters::Blur(10, 10));

  auto canvas = recorder.GetRecordingCanvas();

  canvas->Save();
  canvas->Translate(50.f, 50.f);
  canvas->Concat(skity::Matrix::RotateDeg(45.f, skity::Vec2{50.f, 50.f}));

  canvas->DrawRect(skity::Rect::MakeWH(100, 100), paint);
  canvas->Restore();

  PathListContext context("blur_filter_10_10.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 200, 200,
                                                   context.ToPathList()));
}

TEST(ImageFilterGolden, BlurFilter_10_0) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(200, 200));

  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetColor(skity::Color_RED);
  paint.SetImageFilter(skity::ImageFilters::Blur(10, 0));

  auto canvas = recorder.GetRecordingCanvas();
  canvas->Save();
  canvas->Translate(50.f, 50.f);
  canvas->DrawRect(skity::Rect::MakeWH(100, 100), paint);
  canvas->Restore();

  PathListContext context("blur_filter_10_0.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 200, 200,
                                                   context.ToPathList()));
}

// sigma = 0.5 must still produce a minimal-neighborhood blur instead of
// collapsing to an unfiltered draw.
TEST(ImageFilterGolden, BlurFilter_0_5) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(200, 200));

  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetColor(skity::Color_RED);
  paint.SetImageFilter(skity::ImageFilters::Blur(0.5f, 0.5f));

  auto canvas = recorder.GetRecordingCanvas();
  canvas->Save();
  canvas->Translate(50.f, 50.f);
  canvas->DrawRect(skity::Rect::MakeWH(100, 100), paint);
  canvas->Restore();

  PathListContext context("blur_filter_0_5.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 200, 200,
                                                   context.ToPathList()));
}

TEST(ImageFilterGolden, DropShadow_0_0_10_10) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(200, 200));
  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetColor(skity::Color_RED);
  paint.SetImageFilter(skity::ImageFilters::DropShadow(
      0, 0, 10, 10, skity::Color_GREEN, nullptr));

  auto canvas = recorder.GetRecordingCanvas();
  canvas->Save();
  canvas->Translate(50.f, 50.f);
  canvas->DrawRect(skity::Rect::MakeWH(100, 100), paint);
  canvas->Restore();
  PathListContext context("drop_shadow_0_0_10_10.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 200, 200,
                                                   context.ToPathList()));
}

TEST(ImageFilterGolden, DropShadow_10_n10_5_5) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(200, 200));

  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetColor(skity::Color_RED);
  paint.SetImageFilter(skity::ImageFilters::DropShadow(
      10, -10, 5, 5, skity::Color_GREEN, nullptr));

  auto canvas = recorder.GetRecordingCanvas();
  canvas->Save();
  canvas->Translate(50.f, 50.f);
  canvas->DrawRect(skity::Rect::MakeWH(100, 100), paint);
  canvas->Restore();

  PathListContext context("drop_shadow_10_n10_5_5.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 200, 200,
                                                   context.ToPathList()));
}

// sigma = 0 only skips the blur pass; the tinted, offset hard-edged shadow
// and the source-over composite must still render.
TEST(ImageFilterGolden, DropShadow_10_n10_0_0) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(200, 200));

  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetColor(skity::Color_RED);
  paint.SetImageFilter(skity::ImageFilters::DropShadow(
      10, -10, 0, 0, skity::Color_GREEN, nullptr));

  auto canvas = recorder.GetRecordingCanvas();
  canvas->Save();
  canvas->Translate(50.f, 50.f);
  canvas->DrawRect(skity::Rect::MakeWH(100, 100), paint);
  canvas->Restore();

  PathListContext context("drop_shadow_10_n10_0_0.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 200, 200,
                                                   context.ToPathList()));
}

TEST(ImageFilterGolden, Matrix_translate_50_50) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(200, 200));
  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetColor(skity::Color_RED);
  paint.SetImageFilter(
      skity::ImageFilters::MatrixTransform(skity::Matrix::Translate(50, 50)));

  auto canvas = recorder.GetRecordingCanvas();

  canvas->DrawRect(skity::Rect::MakeWH(100, 100), paint);

  {
    skity::Paint bound_paint;
    bound_paint.SetAntiAlias(true);
    bound_paint.SetStyle(skity::Paint::kStroke_Style);
    bound_paint.SetColor(skity::Color_CYAN);
    bound_paint.SetStrokeWidth(1);

    canvas->DrawRect(skity::Rect::MakeWH(100, 100), bound_paint);
  }

  PathListContext context("matrix_translate_50_50.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 200, 200,
                                                   context.ToPathList()));
}

TEST(ImageFilterGolden, RotateMatrix_10_deg_50_50) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(200, 200));
  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetColor(skity::Color_RED);
  paint.SetImageFilter(skity::ImageFilters::MatrixTransform(
      skity::Matrix::RotateRad(skity::FloatDegreesToRadians(10), {100, 100})));

  auto canvas = recorder.GetRecordingCanvas();

  canvas->DrawRect(skity::Rect::MakeXYWH(50, 50, 100, 100), paint);

  {
    skity::Paint bound_paint;
    bound_paint.SetAntiAlias(true);
    bound_paint.SetStyle(skity::Paint::kStroke_Style);
    bound_paint.SetColor(skity::Color_CYAN);
    bound_paint.SetStrokeWidth(1);

    canvas->DrawRect(skity::Rect::MakeXYWH(50, 50, 100, 100), bound_paint);
  }

  PathListContext context("rotate_matrix_10_deg_50_50.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 200, 200,
                                                   context.ToPathList()));
}

TEST(ImageFilterGolden, ComposeBlurMatrix) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(200, 200));
  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetColor(skity::Color_RED);

  auto blur_filter = skity::ImageFilters::Blur(10, 10);
  auto matrix_filter =
      skity::ImageFilters::MatrixTransform(skity::Matrix::Translate(50, 50));

  auto filter = skity::ImageFilters::Compose(matrix_filter, blur_filter);
  paint.SetImageFilter(filter);

  auto canvas = recorder.GetRecordingCanvas();

  canvas->DrawRect(skity::Rect::MakeWH(100, 100), paint);

  {
    skity::Paint bound_paint;
    bound_paint.SetAntiAlias(true);
    bound_paint.SetStyle(skity::Paint::kStroke_Style);
    bound_paint.SetColor(skity::Color_CYAN);
    bound_paint.SetStrokeWidth(1);

    canvas->DrawRect(skity::Rect::MakeWH(100, 100), bound_paint);
  }

  PathListContext context("compose_blur_matrix.png");

  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 200, 200,
                                                   context.ToPathList()));
}

TEST(ImageFilterGolden, LocalMatrixColorFilter) {
  using namespace skity;
  PictureRecorder recorder;
  recorder.BeginRecording(Rect::MakeWH(64, 32));
  auto canvas = recorder.GetRecordingCanvas();
  const Rect rect = Rect::MakeXYWH(36, 8, 16, 16);
  Paint paint;
  paint.SetColor(Color_RED);
  canvas->DrawRect(rect, paint);

  // The local reflection and scale turn a 12-pixel shift into 24 to the left.
  auto move = ImageFilters::MatrixTransform(Matrix::Translate(12, 0));
  auto tint = ImageFilters::ColorFilter(
      ColorFilters::Blend(Color_BLUE, BlendMode::kSrcIn));
  paint.SetImageFilter(ImageFilters::LocalMatrix(
      ImageFilters::Compose(tint, move), Matrix::Scale(-2, 1)));
  canvas->DrawRect(rect, paint);

  PathListContext context("local_matrix_color_filter.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 64, 32,
                                                   context.ToPathList()));
}

TEST(ImageFilterGolden, SingleAxisBlurPreservesOrthogonalDetail) {
  auto* env = skity::testing::GoldenTestEnv::GetInstance();
  ASSERT_NE(env, nullptr);
  if (env->GetBackend() == skity::testing::Backend::kSoftware) {
    GTEST_SKIP() << "Verifies GPU hardware downsampling path";
  }

  auto texture = env->RenderToTexture(128, 32, [](skity::Canvas* canvas) {
    canvas->Clear(skity::Color_TRANSPARENT);
    skity::Paint paint;
    paint.SetColor(skity::Color_WHITE);
    paint.SetImageFilter(skity::ImageFilters::Blur(20.f, 0.f));

    // Alternating 1px horizontal stripes across [8, 24).
    canvas->SaveLayer(skity::Rect::MakeXYWH(0.f, 0.f, 128.f, 32.f), paint);
    skity::Paint stripe_paint;
    stripe_paint.SetColor(skity::Color_WHITE);
    for (int y = 8; y < 24; y += 2) {
      canvas->DrawRect(
          skity::Rect::MakeXYWH(20.f, static_cast<float>(y), 80.f, 1.f),
          stripe_paint);
    }
    canvas->Restore();
  });
  ASSERT_NE(texture, nullptr);
  auto pixmap = texture->ReadPixels();
  ASSERT_NE(pixmap, nullptr);

  skity::Bitmap bitmap(pixmap);
  // Sample the center of the stripe interior (far from X boundaries) on an
  // opaque row vs its adjacent empty row: vertical contrast must stay intact.
  const uint8_t even_a = ColorGetA(bitmap.GetPixel(60, 16));
  const uint8_t odd_a = ColorGetA(bitmap.GetPixel(60, 17));
  EXPECT_GT(even_a, 200u);
  EXPECT_LT(odd_a, 20u);
}

TEST(ImageFilterGolden, ScaledSmallLocalSigmaNotCulled) {
  auto* env = skity::testing::GoldenTestEnv::GetInstance();
  ASSERT_NE(env, nullptr);
  if (env->GetBackend() == skity::testing::Backend::kSoftware) {
    GTEST_SKIP() << "Verifies GPU scaled fast bounds and QuickReject";
  }

  auto texture = env->RenderToTexture(64, 64, [](skity::Canvas* canvas) {
    canvas->Clear(skity::Color_TRANSPARENT);
    canvas->ClipRect(skity::Rect::MakeXYWH(0.f, 0.f, 32.f, 64.f));
    canvas->Scale(100.f, 100.f);

    skity::Paint paint;
    paint.SetColor(skity::Color_RED);
    // Local sigma=0.02 becomes device sigma=2.0 under 100x scale.
    paint.SetImageFilter(skity::ImageFilters::Blur(0.02f, 0.02f));
    // Place the rect 1 device pixel right of the clip boundary (x = 33).
    canvas->DrawRect(skity::Rect::MakeXYWH(0.33f, 0.f, 0.20f, 0.64f), paint);
  });
  ASSERT_NE(texture, nullptr);
  auto pixmap = texture->ReadPixels();
  ASSERT_NE(pixmap, nullptr);

  skity::Bitmap bitmap(pixmap);
  // Clip boundary edge pixel at x = 31 (distance ~2.5px from rect left edge at
  // x=33 -> blurred alpha ~57) must not be quick-rejected away.
  EXPECT_GT(ColorGetA(bitmap.GetPixel(31, 32)), 20u);
}

TEST(ImageFilterGolden, SinglePixelLineLargeSigmaBlur) {
  auto* env = skity::testing::GoldenTestEnv::GetInstance();
  ASSERT_NE(env, nullptr);
  if (env->GetBackend() == skity::testing::Backend::kSoftware) {
    GTEST_SKIP() << "Verifies GPU narrow large-sigma fallback";
  }

  auto render_line = [&](float sigma) {
    auto texture =
        env->RenderToTexture(513, 16, [sigma](skity::Canvas* canvas) {
          canvas->Clear(skity::Color_TRANSPARENT);
          skity::Paint paint;
          paint.SetColor(skity::Color_WHITE);
          paint.SetImageFilter(skity::ImageFilters::Blur(sigma, 0.f));
          canvas->DrawRect(skity::Rect::MakeXYWH(256.f, 0.f, 1.f, 16.f), paint);
        });
    std::vector<uint8_t> row(513, 0);
    if (!texture) {
      return row;
    }
    auto pixmap = texture->ReadPixels();
    if (!pixmap) {
      return row;
    }
    skity::Bitmap bitmap(pixmap);
    for (int x = 0; x < 513; ++x) {
      row[static_cast<size_t>(x)] = ColorGetA(bitmap.GetPixel(x, 8));
    }
    return row;
  };

  const auto row32 = render_line(32.f);
  const auto row40 = render_line(40.f);
  const auto row64 = render_line(64.f);

  EXPECT_GE(row32[256], 3u);
  EXPECT_GE(row64[256], 1u);
  EXPECT_LT(row64[256], row32[256]);

  // At offset +-64, sigma=32 decays to 0 in 8-bit alpha (~0.43), while
  // sigma=64 keeps non-zero tail (~0.96 -> 1) cleanly on both sides.
  EXPECT_EQ(row32[256 - 64], 0u);
  EXPECT_EQ(row32[256 + 64], 0u);
  EXPECT_GE(row64[256 - 64], 1u);
  EXPECT_GE(row64[256 + 64], 1u);

  int diff_32_40 = 0;
  int diff_40_64 = 0;
  for (size_t x = 0; x < 513; ++x) {
    if (row40[x] != row32[x]) {
      ++diff_32_40;
    }
    if (row64[x] != row40[x]) {
      ++diff_40_64;
    }
  }
  EXPECT_GT(diff_32_40, 0);
  EXPECT_GT(diff_40_64, 0);
}

TEST(ImageFilterGolden, LargeSigmaWidensTheVisibleTail) {
  using namespace skity;
  auto* env = skity::testing::GoldenTestEnv::GetInstance();
  if (env->GetBackend() == skity::testing::Backend::kSoftware) {
    GTEST_SKIP() << "Exercises the GPU large-kernel shader";
  }
  const Rect source = Rect::MakeXYWH(512, 0, 512, 16);
  for (float sigma : {512.f, 1024.f}) {
    SCOPED_TRACE(sigma);
    auto texture = env->RenderToTexture(3072, 16, [&](Canvas* canvas) {
      canvas->Clear(Color_TRANSPARENT);
      Paint paint;
      paint.SetColor(Color_WHITE);
      paint.SetImageFilter(ImageFilters::Blur(sigma, 0.f));
      canvas->DrawRect(source, paint);
    });
    ASSERT_TRUE(texture);
    auto pixmap = texture->ReadPixels();
    ASSERT_TRUE(pixmap);
    Bitmap bitmap(pixmap);
    // Integral of the 1D Gaussian over a 512px opaque bar, in 8-bit alpha.
    // The second sample lies outside the smaller kernel's entire support.
    EXPECT_NEAR(ColorGetA(bitmap.GetPixel(768, 8)), sigma == 512.f ? 98 : 50,
                2);
    EXPECT_NEAR(ColorGetA(bitmap.GetPixel(2816, 8)), sigma == 512.f ? 0 : 7, 1);
  }
}
