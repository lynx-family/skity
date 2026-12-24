// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/sw/sw_stack_blur.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <skity/graphic/bitmap.hpp>
#include <skity/graphic/color.hpp>
#include <skity/io/data.hpp>
#include <skity/io/pixmap.hpp>
#include <vector>

namespace {

// Opaque, so the premultiplied and straight colors coincide. Every channel
// is distinct so a pass that feeds one channel's value into another
// channel's sums cannot go unnoticed.
constexpr skity::Color kDistinctChannels =
    skity::ColorSetARGB(255, 200, 100, 50);

void Fill(skity::Bitmap* bitmap, skity::Color color) {
  for (uint32_t y = 0; y < bitmap->Height(); ++y) {
    for (uint32_t x = 0; x < bitmap->Width(); ++x) {
      bitmap->SetPixel(x, y, color);
    }
  }
}

void Blur(skity::Bitmap* src, skity::Bitmap* dst, int32_t radius_x,
          int32_t radius_y) {
  skity::SWStackBlur(src, dst, radius_x, radius_y).Blur();
}

void ExpectColor(skity::Bitmap& bitmap, skity::Color color) {
  for (uint32_t y = 0; y < bitmap.Height(); ++y) {
    for (uint32_t x = 0; x < bitmap.Width(); ++x) {
      ASSERT_EQ(bitmap.GetPixel(x, y), color) << "x=" << x << " y=" << y;
    }
  }
}

void ExpectSamePixels(skity::Bitmap& actual, skity::Bitmap& expected) {
  ASSERT_EQ(actual.Width(), expected.Width());
  ASSERT_EQ(actual.Height(), expected.Height());
  for (uint32_t y = 0; y < actual.Height(); ++y) {
    for (uint32_t x = 0; x < actual.Width(); ++x) {
      ASSERT_EQ(actual.GetPixel(x, y), expected.GetPixel(x, y))
          << "x=" << x << " y=" << y;
    }
  }
}

}  // namespace

// Blurring a constant must return that constant, channel by channel.
TEST(SWStackBlur, UniformColorIsUnchanged) {
  for (int32_t radius : {2, 4, 10}) {
    skity::Bitmap src(16, 16, skity::AlphaType::kPremul_AlphaType);
    skity::Bitmap dst(16, 16, skity::AlphaType::kPremul_AlphaType);
    Fill(&src, kDistinctChannels);
    Blur(&src, &dst, radius, radius);
    ExpectColor(dst, kDistinctChannels);
  }
}

TEST(SWStackBlur, RadiiApplyToTheirOwnAxis) {
  constexpr uint32_t kCx = 8;
  constexpr uint32_t kCy = 6;
  constexpr skity::Color kTransparent = skity::Color_TRANSPARENT;

  skity::Bitmap src(17, 13, skity::AlphaType::kPremul_AlphaType);
  Fill(&src, kTransparent);
  src.SetPixel(kCx, kCy, kDistinctChannels);

  skity::Bitmap horizontal(17, 13, skity::AlphaType::kPremul_AlphaType);
  Blur(&src, &horizontal, 6, 0);
  for (uint32_t y = 0; y < horizontal.Height(); ++y) {
    for (uint32_t x = 0; x < horizontal.Width(); ++x) {
      if (y != kCy) {
        ASSERT_EQ(horizontal.GetPixel(x, y), kTransparent)
            << "horizontal blur leaked to x=" << x << " y=" << y;
      }
    }
  }
  EXPECT_NE(horizontal.GetPixel(kCx - 3, kCy), kTransparent);
  EXPECT_NE(horizontal.GetPixel(kCx + 3, kCy), kTransparent);
  EXPECT_NE(horizontal.GetPixel(kCx, kCy), kDistinctChannels);

  skity::Bitmap vertical(17, 13, skity::AlphaType::kPremul_AlphaType);
  Blur(&src, &vertical, 0, 6);
  for (uint32_t y = 0; y < vertical.Height(); ++y) {
    for (uint32_t x = 0; x < vertical.Width(); ++x) {
      if (x != kCx) {
        ASSERT_EQ(vertical.GetPixel(x, y), kTransparent)
            << "vertical blur leaked to x=" << x << " y=" << y;
      }
    }
  }
  EXPECT_NE(vertical.GetPixel(kCx, kCy - 3), kTransparent);
  EXPECT_NE(vertical.GetPixel(kCx, kCy + 3), kTransparent);
  EXPECT_NE(vertical.GetPixel(kCx, kCy), kDistinctChannels);
}

// A radius <= 1 is the identity on its axis, and blurring both axes in one
// call is the same as the two single-axis passes in sequence.
TEST(SWStackBlur, PassesAreSeparable) {
  skity::Bitmap src(24, 20, skity::AlphaType::kPremul_AlphaType);
  for (uint32_t y = 0; y < src.Height(); ++y) {
    for (uint32_t x = 0; x < src.Width(); ++x) {
      src.SetPixel(x, y,
                   skity::ColorSetARGB(255, static_cast<uint8_t>(x * 10),
                                       static_cast<uint8_t>(y * 12),
                                       static_cast<uint8_t>(x * y)));
    }
  }

  const struct {
    int32_t radius_x;
    int32_t radius_y;
  } kCases[] = {{5, 3}, {3, 5}, {5, 0}, {0, 5}, {0, 0}};

  for (const auto& c : kCases) {
    skity::Bitmap direct(24, 20, skity::AlphaType::kPremul_AlphaType);
    skity::Bitmap middle(24, 20, skity::AlphaType::kPremul_AlphaType);
    skity::Bitmap staged(24, 20, skity::AlphaType::kPremul_AlphaType);
    Blur(&src, &direct, c.radius_x, c.radius_y);
    Blur(&src, &middle, c.radius_x, 0);
    Blur(&middle, &staged, 0, c.radius_y);
    // The source is opaque everywhere: a pass that skipped copying its
    // axis would leave the zeroed destination behind.
    for (uint32_t y = 0; y < direct.Height(); ++y) {
      for (uint32_t x = 0; x < direct.Width(); ++x) {
        ASSERT_EQ(direct.GetPixel(x, y) >> 24, 0xffu)
            << "radius_x=" << c.radius_x << " radius_y=" << c.radius_y
            << " x=" << x << " y=" << y;
      }
    }
    ExpectSamePixels(staged, direct);
  }
}

// The vertical pass clamps to the declared height: a bitmap one row tall
// keeps reading its own row, never the storage past it.
TEST(SWStackBlur, SingleRowBitmapKeepsReadingItsOwnRow) {
  constexpr uint32_t kWidth = 12;
  constexpr size_t kRowBytes = kWidth * 4;

  // Two rows of storage, only the first one belongs to the bitmap.
  std::vector<uint8_t> bytes(kRowBytes * 2, 255);
  auto data = skity::Data::MakeWithCopy(bytes.data(), bytes.size());
  auto pixmap = std::make_shared<skity::Pixmap>(
      data, kRowBytes, kWidth, 1, skity::AlphaType::kPremul_AlphaType,
      skity::ColorType::kRGBA);
  skity::Bitmap src(pixmap, false);
  Fill(&src, kDistinctChannels);

  skity::Bitmap dst(kWidth, 1, skity::AlphaType::kPremul_AlphaType);
  Blur(&src, &dst, 0, 6);
  ExpectColor(dst, kDistinctChannels);
}
