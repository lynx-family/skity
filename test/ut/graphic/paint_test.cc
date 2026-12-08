// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cmath>
#include <memory>
#include <skity/effect/color_filter.hpp>
#include <skity/effect/image_filter.hpp>
#include <skity/effect/mask_filter.hpp>
#include <skity/effect/path_effect.hpp>
#include <skity/effect/shader.hpp>
#include <skity/graphic/color_space.hpp>
#include <skity/graphic/paint.hpp>
#include <skity/text/typeface.hpp>

#include "gtest/gtest.h"

namespace {

using skity::BlendMode;
using skity::Color;
using skity::Color4f;
using skity::Color4fFromColor;
using skity::ColorSetARGB;
using skity::ColorSpace;
using skity::Paint;
using skity::Rect;
using skity::Vector;

TEST(Paint, Defaults) {
  Paint paint;

  EXPECT_EQ(Paint::kFill_Style, paint.GetStyle());
  EXPECT_FLOAT_EQ(1.f, paint.GetStrokeWidth());
  EXPECT_FLOAT_EQ(Paint::kDefaultMiterLimit, paint.GetStrokeMiter());
  EXPECT_EQ(Paint::kDefault_Cap, paint.GetStrokeCap());
  EXPECT_EQ(Paint::kDefault_Join, paint.GetStrokeJoin());

  EXPECT_EQ(skity::Colors::kBlack, paint.GetFillColor());
  EXPECT_EQ(skity::Colors::kBlack, paint.GetStrokeColor());
  EXPECT_EQ(ColorSetARGB(255, 0, 0, 0), paint.GetColor());
  EXPECT_EQ(nullptr, paint.GetColorSpace());

  EXPECT_FALSE(paint.IsAntiAlias());
  EXPECT_EQ(BlendMode::kDefault, paint.GetBlendMode());
  EXPECT_FALSE(paint.IsAdjustStroke());

  EXPECT_FLOAT_EQ(14.f, paint.GetTextSize());
  EXPECT_FALSE(paint.IsSDFForSmallText());
  EXPECT_FLOAT_EQ(256.f, paint.GetFontThreshold());

  EXPECT_EQ(nullptr, paint.GetPathEffect());
  EXPECT_EQ(nullptr, paint.GetShader());
  EXPECT_EQ(nullptr, paint.GetTypeface());
  EXPECT_EQ(nullptr, paint.GetColorFilter());
  EXPECT_EQ(nullptr, paint.GetImageFilter());
  EXPECT_EQ(nullptr, paint.GetMaskFilter());

  EXPECT_TRUE(paint.CanComputeFastBounds());

  EXPECT_EQ(4, Paint::StyleCount);
  EXPECT_EQ(3, Paint::kCapCount);
  EXPECT_EQ(3, Paint::kJoinCount);
}

TEST(Paint, StyleRoundTrip) {
  Paint paint;

  paint.SetStyle(Paint::kStroke_Style);
  EXPECT_EQ(Paint::kStroke_Style, paint.GetStyle());

  paint.SetStyle(Paint::kStrokeAndFill_Style);
  EXPECT_EQ(Paint::kStrokeAndFill_Style, paint.GetStyle());

  paint.SetStyle(Paint::kStrokeThenFill_Style);
  EXPECT_EQ(Paint::kStrokeThenFill_Style, paint.GetStyle());

  paint.SetStyle(Paint::kFill_Style);
  EXPECT_EQ(Paint::kFill_Style, paint.GetStyle());
}

TEST(Paint, StrokeParametersRoundTrip) {
  Paint paint;

  paint.SetStrokeWidth(3.5f);
  EXPECT_FLOAT_EQ(3.5f, paint.GetStrokeWidth());

  paint.SetStrokeMiter(2.f);
  EXPECT_FLOAT_EQ(2.f, paint.GetStrokeMiter());

  paint.SetStrokeCap(Paint::kRound_Cap);
  EXPECT_EQ(Paint::kRound_Cap, paint.GetStrokeCap());
  paint.SetStrokeCap(Paint::kSquare_Cap);
  EXPECT_EQ(Paint::kSquare_Cap, paint.GetStrokeCap());
  paint.SetStrokeCap(Paint::kButt_Cap);
  EXPECT_EQ(Paint::kButt_Cap, paint.GetStrokeCap());

  paint.SetStrokeJoin(Paint::kRound_Join);
  EXPECT_EQ(Paint::kRound_Join, paint.GetStrokeJoin());
  paint.SetStrokeJoin(Paint::kBevel_Join);
  EXPECT_EQ(Paint::kBevel_Join, paint.GetStrokeJoin());
  paint.SetStrokeJoin(Paint::kMiter_Join);
  EXPECT_EQ(Paint::kMiter_Join, paint.GetStrokeJoin());
}

TEST(Paint, FillAndStrokeColorsAreIndependent) {
  Paint paint;

  Color fill = ColorSetARGB(255, 255, 0, 0);
  Color stroke = ColorSetARGB(255, 0, 0, 255);

  paint.SetFillColor(fill);
  paint.SetStrokeColor(stroke);

  EXPECT_EQ(Color4fFromColor(fill), paint.GetFillColor());
  EXPECT_EQ(Color4fFromColor(stroke), paint.GetStrokeColor());
}

TEST(Paint, FloatAndVectorColorOverloads) {
  Paint paint;

  paint.SetFillColor(0.1f, 0.2f, 0.3f, 0.4f);
  EXPECT_EQ(Vector(0.1f, 0.2f, 0.3f, 0.4f), paint.GetFillColor());

  paint.SetStrokeColor(Vector(0.5f, 0.6f, 0.7f, 0.8f));
  EXPECT_EQ(Vector(0.5f, 0.6f, 0.7f, 0.8f), paint.GetStrokeColor());

  Color fill = ColorSetARGB(255, 1, 2, 3);
  paint.SetFillColor(fill);
  EXPECT_EQ(Color4fFromColor(fill), paint.GetFillColor());

  Color stroke = ColorSetARGB(255, 4, 5, 6);
  paint.SetStrokeColor(stroke);
  EXPECT_EQ(Color4fFromColor(stroke), paint.GetStrokeColor());
}

TEST(Paint, SetColorAppliesToFillAndStroke) {
  Paint paint;

  Color color = ColorSetARGB(255, 0x12, 0x34, 0x56);
  paint.SetColor(color);

  EXPECT_EQ(Color4fFromColor(color), paint.GetFillColor());
  EXPECT_EQ(Color4fFromColor(color), paint.GetStrokeColor());
  EXPECT_EQ(color, paint.GetColor());
  EXPECT_EQ(Color4fFromColor(color), paint.GetColor4f());
}

TEST(Paint, GetColorFollowsStyle) {
  Paint paint;

  Color fill = ColorSetARGB(255, 255, 0, 0);
  Color stroke = ColorSetARGB(255, 0, 255, 0);
  paint.SetFillColor(fill);
  paint.SetStrokeColor(stroke);

  // Fill styles report the fill color.
  EXPECT_EQ(Color4fFromColor(fill), paint.GetColor4f());
  paint.SetStyle(Paint::kStrokeAndFill_Style);
  EXPECT_EQ(Color4fFromColor(fill), paint.GetColor4f());
  EXPECT_EQ(fill, paint.GetColor());
  paint.SetStyle(Paint::kStrokeThenFill_Style);
  EXPECT_EQ(Color4fFromColor(fill), paint.GetColor4f());

  // A pure stroke style reports the stroke color.
  paint.SetStyle(Paint::kStroke_Style);
  EXPECT_EQ(Color4fFromColor(stroke), paint.GetColor4f());
  EXPECT_EQ(stroke, paint.GetColor());
}

TEST(Paint, SetColor4fAppliesToFillAndStroke) {
  Paint paint;

  Color4f color(0.1f, 0.2f, 0.3f, 0.9f);
  paint.SetColor4f(color);

  EXPECT_EQ(color, paint.GetFillColor());
  EXPECT_EQ(color, paint.GetStrokeColor());
  EXPECT_EQ(color, paint.GetColor4f());
}

TEST(Paint, AlphaIsClampedToUnitRange) {
  Paint paint;

  paint.SetAlphaF(0.5f);
  EXPECT_FLOAT_EQ(0.5f, paint.GetAlphaF());
  // 0.5 * 255 = 127.5 rounds to 128.
  EXPECT_EQ(128, paint.GetAlpha());

  paint.SetAlphaF(2.f);
  EXPECT_FLOAT_EQ(1.f, paint.GetAlphaF());
  EXPECT_EQ(255, paint.GetAlpha());

  paint.SetAlphaF(-1.f);
  EXPECT_FLOAT_EQ(0.f, paint.GetAlphaF());
  EXPECT_EQ(0, paint.GetAlpha());
}

TEST(Paint, SetAlphaUsesEightBitComponent) {
  Paint paint;

  paint.SetAlpha(0x80);
  EXPECT_FLOAT_EQ(0x80 / 255.f, paint.GetAlphaF());
  EXPECT_EQ(0x80, paint.GetAlpha());

  paint.SetAlpha(0);
  EXPECT_EQ(0, paint.GetAlpha());

  paint.SetAlpha(255);
  EXPECT_EQ(255, paint.GetAlpha());
}

TEST(Paint, BooleanAndBlendFlagsRoundTrip) {
  Paint paint;

  paint.SetAntiAlias(true);
  EXPECT_TRUE(paint.IsAntiAlias());
  paint.SetAntiAlias(false);
  EXPECT_FALSE(paint.IsAntiAlias());

  paint.SetAdjustStroke(true);
  EXPECT_TRUE(paint.IsAdjustStroke());
  paint.SetAdjustStroke(false);
  EXPECT_FALSE(paint.IsAdjustStroke());

  paint.SetBlendMode(BlendMode::kMultiply);
  EXPECT_EQ(BlendMode::kMultiply, paint.GetBlendMode());
  paint.SetBlendMode(BlendMode::kDefault);
  EXPECT_EQ(BlendMode::kDefault, paint.GetBlendMode());
}

TEST(Paint, TextConfigurationRoundTrip) {
  Paint paint;

  paint.SetTextSize(24.f);
  EXPECT_FLOAT_EQ(24.f, paint.GetTextSize());

  // Non-positive text sizes are rejected.
  paint.SetTextSize(0.f);
  EXPECT_FLOAT_EQ(24.f, paint.GetTextSize());
  paint.SetTextSize(-3.f);
  EXPECT_FLOAT_EQ(24.f, paint.GetTextSize());

  paint.SetSDFForSmallText(true);
  EXPECT_TRUE(paint.IsSDFForSmallText());

  paint.SetFontThreshold(128.f);
  EXPECT_FLOAT_EQ(128.f, paint.GetFontThreshold());
}

TEST(Paint, EffectsAreStored) {
  Paint paint;

  const float intervals[2] = {2.f, 2.f};
  auto path_effect = skity::PathEffect::MakeDashPathEffect(intervals, 2, 0.f);
  const skity::Point pts[2] = {{0.f, 0.f, 0.f, 1.f}, {64.f, 0.f, 0.f, 1.f}};
  const skity::Vec4 stops[2] = {skity::Colors::kRed, skity::Colors::kBlue};
  auto shader = skity::Shader::MakeLinear(pts, stops, nullptr, 2);
  auto typeface = skity::Typeface::GetDefaultTypeface();
  auto color_filter = skity::ColorFilters::Blend(ColorSetARGB(255, 0, 0, 255),
                                                 BlendMode::kSrcIn);
  auto image_filter = skity::ImageFilters::Blur(2.f, 3.f);
  auto mask_filter = skity::MaskFilter::MakeBlur(skity::kNormal, 3.f);

  paint.SetPathEffect(path_effect);
  EXPECT_EQ(path_effect, paint.GetPathEffect());

  paint.SetShader(shader);
  EXPECT_EQ(shader, paint.GetShader());

  paint.SetTypeface(typeface);
  EXPECT_EQ(typeface, paint.GetTypeface());

  paint.SetColorFilter(color_filter);
  EXPECT_EQ(color_filter, paint.GetColorFilter());

  paint.SetImageFilter(image_filter);
  EXPECT_EQ(image_filter, paint.GetImageFilter());

  paint.SetMaskFilter(mask_filter);
  EXPECT_EQ(mask_filter, paint.GetMaskFilter());
}

TEST(Paint, ComputeFastBoundsForFillIsOrigin) {
  Paint paint;

  Rect origin = Rect::MakeLTRB(1.f, 2.f, 11.f, 22.f);
  EXPECT_EQ(origin, paint.ComputeFastBounds(origin));

  // The fill style does not take the stroke width into account.
  paint.SetStrokeWidth(10.f);
  EXPECT_EQ(origin, paint.ComputeFastBounds(origin));
}

TEST(Paint, ComputeFastBoundsExpandByMiterLimit) {
  Paint paint;
  Rect origin = Rect::MakeLTRB(0.f, 0.f, 10.f, 10.f);

  paint.SetStyle(Paint::kStroke_Style);
  paint.SetStrokeWidth(10.f);

  // The default join is miter with a limit of 4: radius = 10 / 2 * 4 = 20.
  EXPECT_EQ(Rect::MakeLTRB(-20.f, -20.f, 30.f, 30.f),
            paint.ComputeFastBounds(origin));

  // A bigger miter limit grows the bounds accordingly.
  paint.SetStrokeMiter(8.f);
  EXPECT_EQ(Rect::MakeLTRB(-40.f, -40.f, 50.f, 50.f),
            paint.ComputeFastBounds(origin));

  // Fill-and-stroke styles account for the stroke as well.
  paint.SetStyle(Paint::kStrokeAndFill_Style);
  EXPECT_EQ(Rect::MakeLTRB(-40.f, -40.f, 50.f, 50.f),
            paint.ComputeFastBounds(origin));
}

TEST(Paint, ComputeFastBoundsWithBevelJoin) {
  Paint paint;
  Rect origin = Rect::MakeLTRB(0.f, 0.f, 10.f, 10.f);

  paint.SetStyle(Paint::kStroke_Style);
  paint.SetStrokeWidth(10.f);
  paint.SetStrokeJoin(Paint::kBevel_Join);

  // Bevel joins ignore the miter limit: radius = stroke width / 2.
  EXPECT_EQ(Rect::MakeLTRB(-5.f, -5.f, 15.f, 15.f),
            paint.ComputeFastBounds(origin));
}

TEST(Paint, ComputeFastBoundsWithSquareCap) {
  Paint paint;
  Rect origin = Rect::MakeLTRB(0.f, 0.f, 10.f, 10.f);

  paint.SetStyle(Paint::kStroke_Style);
  paint.SetStrokeWidth(10.f);
  paint.SetStrokeJoin(Paint::kBevel_Join);
  paint.SetStrokeCap(Paint::kSquare_Cap);

  // A square cap extends along the diagonal: radius = 5 * sqrt(2).
  float radius = 5.f * std::sqrt(2.f);
  Rect expected =
      Rect::MakeLTRB(-radius, -radius, 10.f + radius, 10.f + radius);
  Rect bounds = paint.ComputeFastBounds(origin);

  EXPECT_FLOAT_EQ(expected.Left(), bounds.Left());
  EXPECT_FLOAT_EQ(expected.Top(), bounds.Top());
  EXPECT_FLOAT_EQ(expected.Right(), bounds.Right());
  EXPECT_FLOAT_EQ(expected.Bottom(), bounds.Bottom());
}

TEST(Paint, ComputeFastBoundsIncludesMaskFilterRadius) {
  Paint paint;
  Rect origin = Rect::MakeLTRB(0.f, 0.f, 10.f, 10.f);

  paint.SetStyle(Paint::kStroke_Style);
  paint.SetStrokeWidth(10.f);
  paint.SetStrokeJoin(Paint::kBevel_Join);
  paint.SetMaskFilter(skity::MaskFilter::MakeBlur(skity::kNormal, 3.f));

  ASSERT_NE(paint.GetMaskFilter(), nullptr);
  EXPECT_FLOAT_EQ(paint.GetMaskFilter()->GetBlurRadius(), 3.f);

  // Stroke radius (5) plus 3*sigma fast bounds pad for radius=3:
  // sigma = 0.57735f * 3.f + 0.5f = 2.23205f, pad = 3 * sigma = 6.69615f.
  const float expected_pad = 5.f + 3.f * (0.57735f * 3.f + 0.5f);
  const Rect bounds = paint.ComputeFastBounds(origin);
  EXPECT_FLOAT_EQ(bounds.Left(), origin.Left() - expected_pad);
  EXPECT_FLOAT_EQ(bounds.Top(), origin.Top() - expected_pad);
  EXPECT_FLOAT_EQ(bounds.Right(), origin.Right() + expected_pad);
  EXPECT_FLOAT_EQ(bounds.Bottom(), origin.Bottom() + expected_pad);
}

TEST(Paint, ComputeFastBoundsAppliesImageFilter) {
  Paint paint;
  Rect origin = Rect::MakeLTRB(0.f, 0.f, 10.f, 10.f);

  auto image_filter = skity::ImageFilters::Blur(2.f, 3.f);
  paint.SetImageFilter(image_filter);

  EXPECT_EQ(image_filter->ComputeFastBounds(origin),
            paint.ComputeFastBounds(origin));
}

TEST(Paint, CopyIsEqualToOriginal) {
  Paint paint;
  paint.SetStyle(Paint::kStroke_Style);
  paint.SetStrokeWidth(2.5f);
  paint.SetColor(ColorSetARGB(0x80, 0x11, 0x22, 0x33));
  paint.SetAntiAlias(true);
  paint.SetBlendMode(BlendMode::kMultiply);
  paint.SetTextSize(20.f);
  paint.SetAdjustStroke(true);

  Paint copy(paint);
  EXPECT_EQ(paint, copy);
  EXPECT_FALSE(paint != copy);

  Paint assigned;
  assigned = paint;
  EXPECT_EQ(paint, assigned);

  // Copies are independent.
  copy.SetStrokeWidth(9.f);
  EXPECT_NE(paint, copy);
}

TEST(Paint, EqualityCoversEveryField) {
  auto ExpectDiffers = [](void (*mutate)(Paint&)) {
    Paint a;
    Paint b;
    mutate(b);
    EXPECT_NE(a, b);
  };

  ExpectDiffers([](Paint& p) { p.SetStyle(Paint::kStroke_Style); });
  ExpectDiffers([](Paint& p) { p.SetStrokeWidth(3.f); });
  ExpectDiffers([](Paint& p) { p.SetStrokeMiter(2.f); });
  ExpectDiffers([](Paint& p) { p.SetStrokeCap(Paint::kRound_Cap); });
  ExpectDiffers([](Paint& p) { p.SetStrokeJoin(Paint::kRound_Join); });
  ExpectDiffers([](Paint& p) { p.SetFillColor(ColorSetARGB(255, 1, 2, 3)); });
  ExpectDiffers([](Paint& p) { p.SetStrokeColor(ColorSetARGB(255, 4, 5, 6)); });
  ExpectDiffers(
      [](Paint& p) { p.SetColor4f(Color4f(0.5f, 0.5f, 0.5f, 1.f), nullptr); });
  ExpectDiffers([](Paint& p) { p.SetAntiAlias(true); });
  ExpectDiffers([](Paint& p) { p.SetBlendMode(BlendMode::kSrc); });
  ExpectDiffers([](Paint& p) { p.SetTextSize(20.f); });
  ExpectDiffers([](Paint& p) { p.SetSDFForSmallText(true); });
  ExpectDiffers([](Paint& p) { p.SetFontThreshold(64.f); });
  ExpectDiffers([](Paint& p) { p.SetAdjustStroke(true); });
  ExpectDiffers([](Paint& p) {
    static const float intervals[2] = {2.f, 2.f};
    p.SetPathEffect(skity::PathEffect::MakeDashPathEffect(intervals, 2, 0.f));
  });
  ExpectDiffers([](Paint& p) {
    const skity::Point pts[2] = {{0.f, 0.f, 0.f, 1.f}, {64.f, 0.f, 0.f, 1.f}};
    const skity::Vec4 stops[2] = {skity::Colors::kRed, skity::Colors::kBlue};
    p.SetShader(skity::Shader::MakeLinear(pts, stops, nullptr, 2));
  });
  // Some ports have no default typeface (the Windows one returns nullptr), so
  // only compare the slot when a typeface is available.
  auto typeface = skity::Typeface::GetDefaultTypeface();
  if (typeface != nullptr) {
    Paint plain;
    Paint typed;
    typed.SetTypeface(typeface);
    EXPECT_NE(plain, typed);
  }
  ExpectDiffers([](Paint& p) {
    p.SetColorFilter(skity::ColorFilters::Blend(ColorSetARGB(255, 0, 0, 255),
                                                BlendMode::kSrcIn));
  });
  ExpectDiffers(
      [](Paint& p) { p.SetImageFilter(skity::ImageFilters::Blur(1.f, 1.f)); });
  ExpectDiffers([](Paint& p) {
    p.SetMaskFilter(skity::MaskFilter::MakeBlur(skity::kNormal, 1.f));
  });
  ExpectDiffers([](Paint& p) {
    p.SetColor(ColorSetARGB(255, 9, 9, 9), ColorSpace::SRGB());
  });
}

TEST(Paint, ResetRestoresDefaults) {
  Paint defaults;
  Paint paint;

  paint.SetStyle(Paint::kStroke_Style);
  paint.SetStrokeWidth(5.f);
  paint.SetStrokeMiter(2.f);
  paint.SetStrokeCap(Paint::kRound_Cap);
  paint.SetStrokeJoin(Paint::kRound_Join);
  paint.SetColor(ColorSetARGB(255, 1, 2, 3));
  paint.SetAntiAlias(true);
  paint.SetBlendMode(BlendMode::kSrc);
  paint.SetTextSize(30.f);
  paint.SetSDFForSmallText(true);
  paint.SetFontThreshold(64.f);
  paint.SetAdjustStroke(true);
  paint.SetMaskFilter(skity::MaskFilter::MakeBlur(skity::kNormal, 2.f));

  paint.Reset();

  EXPECT_EQ(defaults, paint);
}

TEST(Paint, DefaultColorSpaceIsWorkingSpace) {
  Paint paint;

  EXPECT_EQ(nullptr, paint.GetColorSpace());

  Color4f color(0.25f, 0.5f, 0.75f, 1.f);
  paint.SetColor4f(color);

  // An undeclared space means sRGB, so resolving in sRGB is a no-op.
  EXPECT_EQ(color, paint.GetFillColor(ColorSpace::SRGB()));
  EXPECT_EQ(color, paint.GetStrokeColor(ColorSpace::SRGB()));
}

TEST(Paint, SetColorRecordsDeclaredSpace) {
  Paint paint;
  auto space = ColorSpace::SRGB();

  paint.SetColor(ColorSetARGB(255, 10, 20, 30), space);

  EXPECT_EQ(space, paint.GetColorSpace());

  // Resolving into the space the color was recorded in changes nothing.
  EXPECT_EQ(paint.GetFillColor(), paint.GetFillColor(space));
  EXPECT_EQ(paint.GetStrokeColor(), paint.GetStrokeColor(space));
}

TEST(Paint, SingleSlotSetterRedeclaresWorkingSpace) {
  Paint paint;
  auto space = ColorSpace::DisplayP3();
  Color4f recorded(1.f, 0.f, 0.f, 1.f);

  paint.SetColor4f(recorded, space);
  EXPECT_EQ(space, paint.GetColorSpace());

  // Setting one slot re-declares the whole paint in the working space, so the
  // untouched slot converts from P3 to sRGB and keeps its displayed color.
  Color fill = ColorSetARGB(255, 0, 0, 0);
  paint.SetFillColor(fill);

  EXPECT_EQ(nullptr, paint.GetColorSpace());
  EXPECT_EQ(Color4fFromColor(fill), paint.GetFillColor());
  EXPECT_EQ(ColorSpace::Convert(space, recorded, ColorSpace::SRGB()),
            paint.GetStrokeColor());

  // The paint now carries a single (working) space.
  EXPECT_EQ(paint.GetStrokeColor(), paint.GetStrokeColor(ColorSpace::SRGB()));
}

}  // namespace
