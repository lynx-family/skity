// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <skity/effect/color_filter.hpp>
#include <skity/effect/image_filter.hpp>
#include <skity/effect/mask_filter.hpp>
#include <skity/effect/path_effect.hpp>
#include <skity/effect/shader.hpp>
#include <skity/geometry/matrix.hpp>
#include <skity/geometry/rrect.hpp>
#include <skity/graphic/color.hpp>
#include <skity/graphic/image.hpp>
#include <skity/graphic/paint.hpp>
#include <skity/graphic/path.hpp>
#include <skity/io/pixmap.hpp>
#include <skity/render/canvas.hpp>
#include <vector>

#include "src/render/hw/draw/geometry/wgsl_blurred_rrect_geometry.hpp"
#include "test/ut/gpu/fake_gpu_context.hpp"

namespace skity {
namespace {

using test::FakeGPUContext;

std::shared_ptr<Image> MakeTestImage() {
  auto pixmap = std::make_shared<Pixmap>(4, 4, AlphaType::kPremul_AlphaType,
                                         ColorType::kRGBA);
  return Image::MakeImage(std::move(pixmap));
}

void DrawWithFakeContext(const std::function<void(Canvas*)>& draw_fn,
                         FakeGPUContext& context, uint32_t width = 256,
                         uint32_t height = 256, float content_scale = 1.f) {
  ASSERT_TRUE(context.Init());
  GPUSurfaceDescriptor desc{};
  desc.width = width;
  desc.height = height;
  desc.sample_count = 1;
  desc.content_scale = content_scale;
  auto surface = context.CreateSurface(&desc);
  auto* canvas = surface->LockCanvas();
  draw_fn(canvas);
  canvas->Flush();
  surface->Flush();
}

void ExpectOnscreenBlurredRRect(const std::function<void(Canvas*)>& draw_fn,
                                bool expect_onscreen) {
  FakeGPUContext context;
  DrawWithFakeContext(draw_fn, context);
  const auto* device = context.device();
  EXPECT_EQ(device->HasVertexFunctionLabelContaining(
                "VS_BlurredRRect_SolidVertexColor"),
            expect_onscreen);
  if (expect_onscreen) {
    EXPECT_EQ(device->texture_count(), 0u);
  }
}

TEST(BlurredRRectTest, RectAdmissionPathsUseOnscreenPipeline) {
  // MaskFilter::MakeBlur(kNormal)
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetMaskFilter(MaskFilter::MakeBlur(BlurStyle::kNormal, 6.f));
        canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
      },
      true);

  // ImageFilters::Blur isotropic, anisotropic, single-axis, and sub-pixel
  for (Vec2 sigma : {Vec2{6.f, 6.f}, Vec2{12.f, 3.f}, Vec2{10.f, 0.f},
                     Vec2{0.f, 10.f}, Vec2{0.5f, 0.5f}, Vec2{0.2f, 0.2f}}) {
    SCOPED_TRACE(sigma.x);
    ExpectOnscreenBlurredRRect(
        [sigma](Canvas* canvas) {
          Paint paint;
          paint.SetColor(Color_BLUE);
          paint.SetImageFilter(ImageFilters::Blur(sigma.x, sigma.y));
          canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
        },
        true);
  }

  // Path recognized as kRect
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Path path;
        path.AddRect(Rect::MakeXYWH(40, 40, 80, 60));
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetMaskFilter(MaskFilter::MakeBlur(BlurStyle::kNormal, 6.f));
        canvas->DrawPath(path, paint);
      },
      true);

  // RRect::MakeRect and degenerate zero-radius RRect
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawRRect(RRect::MakeRect(Rect::MakeXYWH(40, 40, 80, 60)),
                          paint);
      },
      true);
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawRRect(
            RRect::MakeRectXY(Rect::MakeXYWH(40, 40, 80, 60), 0.f, 12.f),
            paint);
      },
      true);
}

TEST(BlurredRRectTest, AllInvertibleAffineTransformsUseOnscreenPipeline) {
  // Non-uniform scale
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        canvas->Save();
        canvas->Translate(128.f, 128.f);
        canvas->Scale(1.5f, 0.7f);
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetImageFilter(ImageFilters::Blur(8.f, 4.f));
        canvas->DrawRect(Rect::MakeLTRB(-40, -30, 40, 30), paint);
        canvas->Restore();
      },
      true);

  // Reflection
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        canvas->Save();
        canvas->Translate(128.f, 128.f);
        canvas->Scale(-1.f, 1.f);
        Paint paint;
        paint.SetColor(Color_BLUE);
        paint.SetImageFilter(ImageFilters::Blur(6.f, 2.f));
        canvas->DrawRect(Rect::MakeLTRB(-40, -30, 40, 30), paint);
        canvas->Restore();
      },
      true);

  // Rotation + anisotropic blur (respectCTM = true)
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        canvas->Save();
        canvas->Translate(128.f, 128.f);
        canvas->Rotate(35.f);
        Paint paint;
        paint.SetColor(Color_GREEN);
        paint.SetImageFilter(ImageFilters::Blur(12.f, 2.f));
        canvas->DrawRect(Rect::MakeLTRB(-40, -25, 40, 25), paint);
        canvas->Restore();
      },
      true);

  // Skew + isotropic, anisotropic, and single-axis blur
  for (Vec2 sigma : {Vec2{6.f, 6.f}, Vec2{12.f, 3.f}, Vec2{10.f, 0.f}}) {
    SCOPED_TRACE(sigma.x);
    ExpectOnscreenBlurredRRect(
        [sigma](Canvas* canvas) {
          canvas->Save();
          canvas->Translate(128.f, 128.f);
          canvas->Skew(0.45f, -0.15f);
          Paint paint;
          paint.SetColor(Color_RED);
          paint.SetImageFilter(ImageFilters::Blur(sigma.x, sigma.y));
          canvas->DrawRect(Rect::MakeLTRB(-40, -25, 40, 25), paint);
          canvas->Restore();
        },
        true);
  }
}

TEST(BlurredRRectTest, UnsupportedCasesFallback) {
  // Perspective transform
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Matrix persp;
        persp.Set(0, 0, 1.f);
        persp.Set(1, 1, 1.f);
        persp.Set(2, 2, 1.f);
        persp.Set(3, 3, 1.f);
        persp.Set(3, 0, 0.002f);
        canvas->Concat(persp);
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
      },
      false);

  // Singular matrix
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        canvas->Scale(0.f, 1.f);
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
      },
      false);

  // Non-kSrcOver blend modes fall back in Phase 1
  for (BlendMode mode : {BlendMode::kScreen, BlendMode::kSrc, BlendMode::kClear,
                         BlendMode::kDstIn, BlendMode::kMultiply}) {
    SCOPED_TRACE(static_cast<int>(mode));
    ExpectOnscreenBlurredRRect(
        [mode](Canvas* canvas) {
          Paint paint;
          paint.SetColor(Color_RED);
          paint.SetBlendMode(mode);
          paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
          canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
        },
        false);
  }

  // Non-rect shapes (rounded RRect, oval, non-rect path)
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawRRect(
            RRect::MakeRectXY(Rect::MakeXYWH(40, 40, 80, 60), 10.f, 10.f),
            paint);
      },
      false);
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawOval(Rect::MakeXYWH(40, 40, 80, 60), paint);
      },
      false);
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Path tri;
        tri.MoveTo(40, 40);
        tri.LineTo(120, 40);
        tri.LineTo(80, 120);
        tri.Close();
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawPath(tri, paint);
      },
      false);

  // Stroke style, PathEffect, Shader, ColorFilter
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetStyle(Paint::kStroke_Style);
        paint.SetStrokeWidth(4.f);
        paint.SetColor(Color_RED);
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
      },
      false);
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        float intervals[2] = {6.f, 4.f};
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetPathEffect(PathEffect::MakeDashPathEffect(intervals, 2, 0.f));
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
      },
      false);
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetShader(Shader::MakeShader(MakeTestImage()));
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
      },
      false);
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetColorFilter(ColorFilters::Blend(Color_BLUE, BlendMode::kSrc));
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
      },
      false);

  // Non-kNormal BlurStyle and simultaneous MaskFilter + ImageFilter
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetMaskFilter(MaskFilter::MakeBlur(BlurStyle::kOuter, 6.f));
        canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
      },
      false);
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetMaskFilter(MaskFilter::MakeBlur(BlurStyle::kNormal, 6.f));
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
      },
      false);

  // ImageFilters::DropShadow is not handled by the onscreen blur fast path
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetImageFilter(
            ImageFilters::DropShadow(4.f, 4.f, 6.f, 6.f, Color_BLACK, nullptr));
        canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
      },
      false);

  // Sub-cutoff physical sigma <= kMinBlurSigma (0.03f)
  ExpectOnscreenBlurredRRect(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetImageFilter(ImageFilters::Blur(0.02f, 0.02f));
        canvas->DrawRect(Rect::MakeXYWH(40, 40, 80, 60), paint);
      },
      false);
}

TEST(BlurredRRectTest, BatchesMixedOpacityAndFilterKindsInSingleDraw) {
  FakeGPUContext context;
  DrawWithFakeContext(
      [](Canvas* canvas) {
        Paint opaque_mask;
        opaque_mask.SetColor(Color_RED);
        opaque_mask.SetMaskFilter(
            MaskFilter::MakeBlur(BlurStyle::kNormal, 5.f));
        canvas->DrawRect(Rect::MakeXYWH(10, 10, 50, 40), opaque_mask);

        canvas->Save();
        canvas->Translate(110.f, 30.f);
        canvas->Rotate(20.f);
        Paint translucent_aniso;
        translucent_aniso.SetColor(ColorSetARGB(140, 0, 0, 255));
        translucent_aniso.SetImageFilter(ImageFilters::Blur(10.f, 2.f));
        canvas->DrawRect(Rect::MakeXYWH(-25, -20, 50, 40), translucent_aniso);
        canvas->Restore();

        canvas->Save();
        canvas->Translate(50.f, 120.f);
        canvas->Skew(0.35f, 0.f);
        Paint skewed_single_axis;
        skewed_single_axis.SetColor(ColorSetARGB(200, 0, 180, 0));
        skewed_single_axis.SetImageFilter(ImageFilters::Blur(8.f, 0.f));
        canvas->DrawRect(Rect::MakeXYWH(0, 0, 60, 40), skewed_single_axis);
        canvas->Restore();
      },
      context);

  const auto* device = context.device();
  EXPECT_EQ(device->texture_count(), 0u);
  EXPECT_TRUE(device->HasVertexFunctionLabelContaining(
      "VS_BlurredRRect_SolidVertexColor"));
  EXPECT_EQ(device->last_instance_counts(), std::vector<uint32_t>{3u});
}

TEST(BlurredRRectTest, QuickRejectSkipsOffscreenRects) {
  // Completely outside viewport
  FakeGPUContext offscreen_ctx;
  DrawWithFakeContext(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetImageFilter(ImageFilters::Blur(6.f, 6.f));
        canvas->DrawRect(Rect::MakeXYWH(500, 500, 60, 60), paint);
      },
      offscreen_ctx);
  EXPECT_TRUE(offscreen_ctx.device()->last_instance_counts().empty());
  EXPECT_EQ(offscreen_ctx.device()->texture_count(), 0u);

  // Rect outside viewport whose 3-sigma blur outset extends into viewport
  FakeGPUContext partial_ctx;
  DrawWithFakeContext(
      [](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_RED);
        paint.SetImageFilter(ImageFilters::Blur(10.f, 10.f));
        canvas->DrawRect(Rect::MakeXYWH(266, 60, 40, 40), paint);
      },
      partial_ctx);
  EXPECT_TRUE(partial_ctx.device()->HasVertexFunctionLabelContaining(
      "VS_BlurredRRect_SolidVertexColor"));
  EXPECT_EQ(partial_ctx.device()->last_instance_counts(),
            std::vector<uint32_t>{1u});
}

}  // namespace
}  // namespace skity
