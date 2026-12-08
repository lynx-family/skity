// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <skity/codec/codec.hpp>
#include <skity/graphic/bitmap.hpp>
#include <skity/graphic/color.hpp>
#include <skity/io/data.hpp>
#include <skity/io/pixmap.hpp>
#include <skity/render/canvas.hpp>

TEST(JPEGCodecTest, RecognizeFileType) {
  auto png_data = skity::Data::MakeFromFileName(SKITY_TEST_PNG_FILE);
  auto jpeg_data = skity::Data::MakeFromFileName(SKITY_TEST_JPEG_FILE);

  auto codec = skity::Codec::MakeJPEGCodec();

  EXPECT_TRUE(codec->RecognizeFileType(
      reinterpret_cast<const char*>(jpeg_data->Bytes()), jpeg_data->Size()));
  EXPECT_FALSE(codec->RecognizeFileType(
      reinterpret_cast<const char*>(png_data->Bytes()), png_data->Size()));
}

TEST(JPEGCodecTest, Decode) {
  auto jpeg_data = skity::Data::MakeFromFileName(SKITY_TEST_JPEG_FILE);

  auto codec = skity::Codec::MakeFromData(jpeg_data);

  codec->SetData(jpeg_data);

  auto pixmap = codec->Decode();

  EXPECT_TRUE(pixmap != nullptr);
  EXPECT_EQ(pixmap->Width(), 133);
  EXPECT_EQ(pixmap->Height(), 100);
  EXPECT_EQ(pixmap->GetColorType(), skity::ColorType::kRGBA);
  EXPECT_EQ(pixmap->GetAlphaType(), skity::AlphaType::kUnpremul_AlphaType);

  const unsigned char empty_jpeg[] = {0xFF, 0xD8, 0xFF};

  EXPECT_FALSE(codec->RecognizeFileType(
      reinterpret_cast<const char*>(empty_jpeg), sizeof(empty_jpeg)));
}

// The smallest valid JPEG whose luma component carries a non-standard 3x1
// sampling factor (1x1 pixel, quality 100, red). TurboJPEG's
// tjDecompressHeader() cannot map such sampling onto one of its named
// subsampling modes and rejects the image outright ("Could not determine
// subsampling level"), so both recognition and decoding must not depend on
// TurboJPEG's header path.
const unsigned char kJpegNonStandard3x1Sampling[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01,
    0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43,
    0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0xff, 0xdb, 0x00, 0x43, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0xff, 0xc0, 0x00, 0x11, 0x08, 0x00, 0x01, 0x00, 0x01, 0x03,
    0x01, 0x31, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01, 0xff, 0xc4, 0x00,
    0x15, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0xff, 0xc4, 0x00, 0x14,
    0x10, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xc4, 0x00, 0x15, 0x01, 0x01,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x09, 0x0a, 0xff, 0xc4, 0x00, 0x14, 0x11, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0xff, 0xda, 0x00, 0x0c, 0x03, 0x01, 0x00, 0x02, 0x11,
    0x03, 0x11, 0x00, 0x3f, 0x00, 0x8b, 0xe0, 0x29, 0xd7, 0xf0, 0xff, 0xd9,
};

TEST(JPEGCodecTest, RecognizeNonStandardSampling) {
  auto codec = skity::Codec::MakeJPEGCodec();

  EXPECT_TRUE(codec->RecognizeFileType(
      reinterpret_cast<const char*>(kJpegNonStandard3x1Sampling),
      sizeof(kJpegNonStandard3x1Sampling)));

  // SOI marker only: a JPEG frame never follows, so the header is invalid.
  const unsigned char soi_only[] = {0xFF, 0xD8};

  EXPECT_FALSE(codec->RecognizeFileType(reinterpret_cast<const char*>(soi_only),
                                        sizeof(soi_only)));

  EXPECT_FALSE(codec->RecognizeFileType(nullptr, 2));
}

TEST(JPEGCodecTest, DecodeNonStandardSampling) {
  // MakeFromData dispatches through RecognizeFileType, so this covers the
  // full path: an image TurboJPEG cannot classify must still decode.
  auto jpeg_data = skity::Data::MakeWithCopy(
      kJpegNonStandard3x1Sampling, sizeof(kJpegNonStandard3x1Sampling));

  auto codec = skity::Codec::MakeFromData(jpeg_data);
  ASSERT_TRUE(codec != nullptr);

  codec->SetData(jpeg_data);

  auto pixmap = codec->Decode();

  ASSERT_TRUE(pixmap != nullptr);
  EXPECT_EQ(pixmap->Width(), 1u);
  EXPECT_EQ(pixmap->Height(), 1u);
  EXPECT_EQ(pixmap->GetColorType(), skity::ColorType::kRGBA);
  EXPECT_EQ(pixmap->GetAlphaType(), skity::AlphaType::kUnpremul_AlphaType);

  // The encoded pixel is pure red; allow for JPEG's lossy rounding.
  const auto* pixel = reinterpret_cast<const unsigned char*>(pixmap->Addr());

  EXPECT_EQ(pixel[3], 0xFF);
  EXPECT_NEAR(pixel[0], 0xFF, 6);
  EXPECT_NEAR(pixel[1], 0x00, 6);
  EXPECT_NEAR(pixel[2], 0x00, 6);
}

TEST(JPEGCodecTest, DecodeCorrupted) {
  // This JPEG has a valid header but its scan data is truncated (no EOI). A
  // decoder that aborts on error would return nullptr; we expect a partial
  // decode that still yields a full-size pixmap of the declared dimensions,
  // with the corrupt/undecoded region filled in.
  auto jpeg_data = skity::Data::MakeFromFileName(SKITY_TEST_CORRUPT_JPEG_FILE);
  ASSERT_TRUE(jpeg_data != nullptr);

  auto codec = skity::Codec::MakeFromData(jpeg_data);
  ASSERT_TRUE(codec != nullptr);
  codec->SetData(jpeg_data);

  auto pixmap = codec->Decode();

  EXPECT_TRUE(pixmap != nullptr);
  ASSERT_TRUE(pixmap != nullptr);
  EXPECT_EQ(pixmap->Width(), 303u);
  EXPECT_EQ(pixmap->Height(), 455u);
  EXPECT_EQ(pixmap->GetColorType(), skity::ColorType::kRGBA);
}

TEST(JPEGCodecTest, Encode) {
  skity::Bitmap bitmap(128, 128, skity::AlphaType::kUnpremul_AlphaType,
                       skity::ColorType::kRGBA);

  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap);

  canvas->Clear(skity::Color_TRANSPARENT);

  skity::Paint paint;
  paint.SetColor(skity::Color_RED);
  paint.SetAlphaF(0.5f);
  paint.SetStyle(skity::Paint::kStroke_Style);
  paint.SetStrokeWidth(5.f);

  canvas->DrawCircle(64, 64, 50, paint);

  auto codec = skity::Codec::MakeJPEGCodec();

  auto data = codec->Encode(bitmap.GetPixmap().get());

  EXPECT_TRUE(data != nullptr);

  EXPECT_TRUE(codec->RecognizeFileType(
      reinterpret_cast<const char*>(data->Bytes()), data->Size()));
}

TEST(JPEGCodecTest, EncodeBGRA) {
  skity::Pixmap pixmap(1, 1, skity::AlphaType::kUnpremul_AlphaType,
                       skity::ColorType::kBGRA);

  {
    auto addr = reinterpret_cast<uint32_t*>(pixmap.WritableAddr());

    *addr = skity::ColorSetARGB(128, 255, 0, 0);
  }

  auto codec = skity::Codec::MakeJPEGCodec();

  auto jpeg_data = codec->Encode(&pixmap);

  EXPECT_TRUE(jpeg_data != nullptr);

  EXPECT_TRUE(codec->RecognizeFileType(
      reinterpret_cast<const char*>(jpeg_data->Bytes()), jpeg_data->Size()));

  codec->SetData(jpeg_data);

  auto decode_pixmap = codec->Decode();

  EXPECT_TRUE(decode_pixmap != nullptr);
  EXPECT_EQ(decode_pixmap->Width(), 1);
  EXPECT_EQ(decode_pixmap->Height(), 1);
  EXPECT_EQ(decode_pixmap->GetColorType(), skity::ColorType::kRGBA);
  EXPECT_EQ(decode_pixmap->GetAlphaType(),
            skity::AlphaType::kUnpremul_AlphaType);

  const auto* decode_addr =
      reinterpret_cast<const uint32_t*>(decode_pixmap->Addr());

  EXPECT_EQ(*decode_addr, skity::ColorSetARGB(255, 0, 0, 128));
}
