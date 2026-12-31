// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/sw/sw_stack_blur.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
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

// The two ways a blur can run: the scalar passes, and the accelerator when
// the context allows it (a build without the accelerator runs the scalar
// passes for both).
const skity::SWFilterContext kScalar{};
const skity::SWFilterContext kAccelerated{true, 1};

void Fill(skity::Bitmap* bitmap, skity::Color color) {
  for (uint32_t y = 0; y < bitmap->Height(); ++y) {
    for (uint32_t x = 0; x < bitmap->Width(); ++x) {
      bitmap->SetPixel(x, y, color);
    }
  }
}

void Blur(skity::Bitmap* src, skity::Bitmap* dst, int32_t radius_x,
          int32_t radius_y, const skity::SWFilterContext& ctx) {
  skity::SWStackBlur(src, dst, radius_x, radius_y).Blur(ctx);
}

// Every byte of one bitmap, in row order.
std::vector<uint8_t> Bytes(const skity::Bitmap& bitmap) {
  const uint8_t* addr = bitmap.GetPixelAddr();
  return std::vector<uint8_t>(addr, addr + bitmap.RowBytes() * bitmap.Height());
}

// A bitmap with rows `padding` bytes longer than their pixels need, so that
// a pass reading the rows as if they were packed reads the padding.
skity::Bitmap PaddedBitmap(uint32_t width, uint32_t height, size_t padding) {
  const size_t row_bytes = width * 4 + padding;
  std::vector<uint8_t> bytes(row_bytes * height, 0xee);
  auto data = skity::Data::MakeWithCopy(bytes.data(), bytes.size());
  auto pixmap = std::make_shared<skity::Pixmap>(
      data, row_bytes, width, height, skity::AlphaType::kPremul_AlphaType,
      skity::ColorType::kRGBA);
  return skity::Bitmap(pixmap, false);
}

// One blurred byte in the direct form of the pass: the triangular weight sum
// over the window clamped to the plane, where the rows are `row_bytes` apart.
uint8_t BlurredByteRef(const uint8_t* plane, size_t row_bytes, uint32_t width,
                       uint32_t height, int32_t radius, uint32_t x, uint32_t y,
                       int32_t c, bool horizontal) {
  const int32_t length = static_cast<int32_t>(horizontal ? width : height);
  uint64_t acc = 0;
  for (int32_t k = -radius; k <= radius; k++) {
    const int64_t at = static_cast<int64_t>(horizontal ? x : y) + k;
    const int64_t clamped =
        std::min<int64_t>(std::max<int64_t>(at, 0), length - 1);
    const size_t px = static_cast<size_t>(horizontal ? clamped : x);
    const size_t py = static_cast<size_t>(horizontal ? y : clamped);
    acc += static_cast<uint64_t>(radius + 1 - std::abs(k)) *
           plane[py * row_bytes + px * 4 + static_cast<size_t>(c)];
  }
  return static_cast<uint8_t>(
      (acc * static_cast<uint64_t>(skity::StackBlurMulSum(radius))) >>
      skity::StackBlurShrSum(radius));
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
    Blur(&src, &dst, radius, radius, kScalar);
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
  Blur(&src, &horizontal, 6, 0, kScalar);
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
  Blur(&src, &vertical, 0, 6, kScalar);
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
    Blur(&src, &direct, c.radius_x, c.radius_y, kScalar);
    Blur(&src, &middle, c.radius_x, 0, kScalar);
    Blur(&middle, &staged, 0, c.radius_y, kScalar);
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

  for (const skity::SWFilterContext& ctx : {kScalar, kAccelerated}) {
    SCOPED_TRACE(ctx.accel_enabled ? "accelerated" : "scalar");

    // Two rows of storage, only the first one belongs to the bitmap.
    std::vector<uint8_t> bytes(kRowBytes * 2, 255);
    auto data = skity::Data::MakeWithCopy(bytes.data(), bytes.size());
    auto pixmap = std::make_shared<skity::Pixmap>(
        data, kRowBytes, kWidth, 1, skity::AlphaType::kPremul_AlphaType,
        skity::ColorType::kRGBA);
    skity::Bitmap src(pixmap, false);
    Fill(&src, kDistinctChannels);

    skity::Bitmap dst(kWidth, 1, skity::AlphaType::kPremul_AlphaType);
    Blur(&src, &dst, 0, 6, ctx);
    ExpectColor(dst, kDistinctChannels);
  }
}

// The accelerated passes give the scalar passes' bytes, on every size from
// one pixel to more than a vector group per axis and with every radius from
// the identity to the clamp, for both 4-byte pixel types.
TEST(SWStackBlur, AcceleratedBlurMatchesTheScalarOne) {
  const struct {
    uint32_t w;
    uint32_t h;
  } kSizes[] = {
      {1, 1}, {1, 17}, {19, 1}, {7, 5}, {37, 23}, {96, 80}, {140, 3}, {3, 140},
  };
  const struct {
    int32_t radius_x;
    int32_t radius_y;
  } kRadii[] = {
      {0, 0},  {1, 1},   {2, 2},   {5, 5},   {15, 3},    {3, 15},    {10, 0},
      {0, 10}, {20, 20}, {254, 1}, {1, 254}, {254, 254}, {300, 300},
  };

  uint32_t state = 0xcafebabeu;
  for (const auto& size : kSizes) {
    for (skity::ColorType color_type :
         {skity::ColorType::kRGBA, skity::ColorType::kBGRA}) {
      SCOPED_TRACE(testing::Message()
                   << size.w << "x" << size.h << " color type "
                   << static_cast<int>(color_type));
      skity::Bitmap src(size.w, size.h, skity::AlphaType::kPremul_AlphaType,
                        color_type);
      uint8_t* src_bytes = src.GetPixelAddr();
      for (size_t i = 0; i < src.RowBytes() * src.Height(); i++) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        src_bytes[i] = static_cast<uint8_t>(state & 0xff);
      }

      for (const auto& radius : kRadii) {
        SCOPED_TRACE(testing::Message() << "radius " << radius.radius_x << ", "
                                        << radius.radius_y);
        skity::Bitmap scalar(size.w, size.h,
                             skity::AlphaType::kPremul_AlphaType, color_type);
        skity::Bitmap accelerated(
            size.w, size.h, skity::AlphaType::kPremul_AlphaType, color_type);
        Blur(&src, &scalar, radius.radius_x, radius.radius_y, kScalar);
        Blur(&src, &accelerated, radius.radius_x, radius.radius_y,
             kAccelerated);
        const std::vector<uint8_t> expected = Bytes(scalar);
        const std::vector<uint8_t> actual = Bytes(accelerated);
        ASSERT_EQ(actual.size(), expected.size());
        for (size_t i = 0; i < expected.size(); i++) {
          ASSERT_EQ(actual[i], expected[i]) << "byte " << i;
        }
      }
    }
  }
}

// The context picks the passes. They differ in one thing only: the
// accelerated passes go by the row stride, the scalar ones (as every
// caller's bitmaps are packed) read and write the rows as if they were
// packed. A padded bitmap is therefore the one input that tells them apart.
TEST(SWStackBlur, TheContextPicksThePasses) {
  constexpr uint32_t kWidth = 38;  // whole column groups and a tail
  constexpr uint32_t kHeight = 9;  // two 4-row groups and a tail
  constexpr size_t kPadding = 12;
  constexpr uint8_t kUntouched = 0xee;

  skity::Bitmap src = PaddedBitmap(kWidth, kHeight, kPadding);
  uint8_t* src_bytes = src.GetPixelAddr();
  uint32_t state = 0x12345678u;
  for (size_t i = 0; i < src.RowBytes() * src.Height(); i++) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    src_bytes[i] = static_cast<uint8_t>(state & 0xff);
  }
  skity::Bitmap dst = PaddedBitmap(kWidth, kHeight, kPadding);
  uint8_t* dst_bytes = dst.GetPixelAddr();

  // The two passes in their direct form over a plane whose rows are
  // `row_bytes` apart and are written the same way; a radius <= 1 is the
  // identity on its axis.
  const auto direct_blur = [&](const uint8_t* plane, size_t row_bytes,
                               int32_t radius_x, int32_t radius_y) {
    std::vector<uint8_t> horizontal(row_bytes * kHeight, 0);
    std::vector<uint8_t> both(row_bytes * kHeight, 0);
    for (uint32_t y = 0; y < kHeight; y++) {
      for (uint32_t x = 0; x < kWidth; x++) {
        for (int32_t c = 0; c < 4; c++) {
          const size_t i = y * row_bytes + x * 4 + c;
          horizontal[i] = radius_x > 1
                              ? BlurredByteRef(plane, row_bytes, kWidth,
                                               kHeight, radius_x, x, y, c, true)
                              : plane[i];
        }
      }
    }
    for (uint32_t y = 0; y < kHeight; y++) {
      for (uint32_t x = 0; x < kWidth; x++) {
        for (int32_t c = 0; c < 4; c++) {
          const size_t i = y * row_bytes + x * 4 + c;
          both[i] = radius_y > 1
                        ? BlurredByteRef(horizontal.data(), row_bytes, kWidth,
                                         kHeight, radius_y, x, y, c, false)
                        : horizontal[i];
        }
      }
    }
    return both;
  };
  const struct {
    int32_t radius_x;
    int32_t radius_y;
  } kRadii[] = {{6, 6}, {0, 6}, {6, 0}};

  for (const auto& radius : kRadii) {
    SCOPED_TRACE(testing::Message()
                 << "radius " << radius.radius_x << ", " << radius.radius_y);
#ifdef SKITY_SW_ACCEL
    // Accelerated: by the row stride, reading and writing.
    std::fill(dst_bytes, dst_bytes + dst.RowBytes() * kHeight, kUntouched);
    Blur(&src, &dst, radius.radius_x, radius.radius_y, kAccelerated);
    const std::vector<uint8_t> strided = direct_blur(
        src_bytes, src.RowBytes(), radius.radius_x, radius.radius_y);
    for (uint32_t y = 0; y < kHeight; y++) {
      // The padding is not a pixel: only the identity copy of the row
      // carries it over.
      for (size_t i = kWidth * 4; i < dst.RowBytes(); i++) {
        const uint8_t expect = radius.radius_x > 1
                                   ? kUntouched
                                   : src_bytes[y * src.RowBytes() + i];
        ASSERT_EQ(dst_bytes[y * dst.RowBytes() + i], expect)
            << "accelerated: padding byte " << i << " of row " << y;
      }
      for (uint32_t x = 0; x < kWidth; x++) {
        for (int32_t c = 0; c < 4; c++) {
          const size_t i = y * dst.RowBytes() + x * 4 + c;
          ASSERT_EQ(dst_bytes[i], strided[i])
              << "accelerated: x=" << x << " y=" << y << " channel=" << c;
        }
      }
    }
#endif
    // Scalar: the rows as if they were packed, reading and writing.
    std::fill(dst_bytes, dst_bytes + dst.RowBytes() * kHeight, kUntouched);
    Blur(&src, &dst, radius.radius_x, radius.radius_y, kScalar);
    const std::vector<uint8_t> packed =
        direct_blur(src_bytes, kWidth * 4, radius.radius_x, radius.radius_y);
    for (uint32_t y = 0; y < kHeight; y++) {
      for (uint32_t x = 0; x < kWidth; x++) {
        for (int32_t c = 0; c < 4; c++) {
          const size_t i = y * kWidth * 4 + x * 4 + c;
          ASSERT_EQ(dst_bytes[i], packed[i])
              << "scalar: x=" << x << " y=" << y << " channel=" << c;
        }
      }
    }
  }
}
