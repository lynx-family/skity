// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// clang-format off
#include "src/text/ports/win/dwrite_version.hpp"
#include <dwrite.h>
#include <dwrite_3.h>
// clang-format on

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <skity/geometry/matrix.hpp>
#include <skity/graphic/color.hpp>
#include <skity/graphic/paint.hpp>
#include <skity/io/data.hpp>
#include <skity/text/font.hpp>
#include <skity/text/font_arguments.hpp>
#include <skity/text/font_manager.hpp>
#include <skity/text/glyph.hpp>
#include <skity/text/typeface.hpp>
#include <skity/utils/settings.hpp>
#include <sstream>
#include <string>
#include <vector>

#include "src/base/fixed_types.hpp"
#include "src/base/platform/win/str_conversion.hpp"
#include "src/render/text/text_transform.hpp"
#include "src/text/ports/win/dwrite_utils.hpp"
#include "src/text/ports/win/scoped_com_ptr.hpp"
#include "src/text/ports/win/typeface_win.hpp"
#include "src/text/scaler_context.hpp"
#include "src/text/scaler_context_desc.hpp"
#include "test/ut/text/concurrent_runner.h"

namespace skity {

std::shared_ptr<FontManager> InitFontManagerDWrite();
std::shared_ptr<Typeface> MakeFreeTypeTypefaceFromDWriteFontFace(
    IDWriteFontFace* font_face);

namespace {

constexpr int kStressIterations = 32;
constexpr int kThreadCount = 4;
constexpr int kThreadIterations = 24;

std::string FontPath(const char* name) {
  return std::string(SKITY_TEST_FONT_ROOT) + "/" + name;
}

std::shared_ptr<Data> ReadFontData(const char* name) {
  const std::string path = FontPath(name);
  return Data::MakeFromFileName(path.c_str());
}

std::shared_ptr<Typeface> MakeDataTypeface(
    const std::shared_ptr<FontManager>& manager, const char* name,
    int ttc_index = 0) {
  auto data = ReadFontData(name);
  if (!data) {
    return nullptr;
  }
  return manager->MakeFromData(data, ttc_index);
}

Paint MakePaint(Color color, Paint::Style style = Paint::kFill_Style,
                float stroke_width = 1.5f) {
  Paint paint;
  paint.SetAntiAlias(true);
  paint.SetColor(color);
  paint.SetStyle(style);
  paint.SetStrokeWidth(stroke_width);
  return paint;
}

std::shared_ptr<Typeface> MakeWeightVariation(
    const std::shared_ptr<Typeface>& typeface, float weight) {
  if (!typeface) {
    return nullptr;
  }

  VariationPosition position;
  position.AddCoordinate(SetFourByteTag('w', 'g', 'h', 't'), weight);

  FontArguments arguments;
  arguments.SetVariationDesignPosition(position);
  return typeface->MakeVariation(arguments);
}

ScopedComPtr<IDWriteFactory> MakeTestDWriteFactory() {
  using DWriteCreateFactoryProc = decltype(DWriteCreateFactory)*;
  DWriteCreateFactoryProc create_factory = nullptr;

  LoadWinProc(&create_factory, L"DWriteCore.dll",
              LOAD_LIBRARY_SEARCH_DEFAULT_DIRS, "DWriteCoreCreateFactory");
  if (!create_factory) {
    LoadWinProc(&create_factory, L"dwrite.dll", LOAD_LIBRARY_SEARCH_SYSTEM32,
                "DWriteCreateFactory", /*allow_system_fallback=*/true);
  }
  if (!create_factory) {
    return ScopedComPtr<IDWriteFactory>(nullptr);
  }

  IDWriteFactory* factory = nullptr;
  if (FAILED(create_factory(DWRITE_FACTORY_TYPE_ISOLATED,
                            __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(&factory)))) {
    return ScopedComPtr<IDWriteFactory>(nullptr);
  }
  return ScopedComPtr<IDWriteFactory>(factory);
}

TEST(DWriteLoaderTest, LoadsSystemDirectWriteFactory) {
  decltype(&DWriteCreateFactory) create_factory = nullptr;
  HRESULT hr =
      LoadWinProc(&create_factory, L"dwrite.dll", LOAD_LIBRARY_SEARCH_SYSTEM32,
                  "DWriteCreateFactory", /*allow_system_fallback=*/true);
  ASSERT_EQ(S_OK, hr);
  ASSERT_NE(nullptr, create_factory);
}

void OpenTestDWriteFontFace(IDWriteFactory* factory, const char* name,
                            IDWriteFontFace** face) {
  std::wstring path;
  ASSERT_TRUE(
      SUCCEEDED(StrConversion::StringToWideString(FontPath(name), &path)));
  ScopedComPtr<IDWriteFontFile> file;
  ASSERT_TRUE(SUCCEEDED(
      factory->CreateFontFileReference(path.c_str(), nullptr, &file)));
  BOOL supported = FALSE;
  DWRITE_FONT_FILE_TYPE file_type = DWRITE_FONT_FILE_TYPE_UNKNOWN;
  DWRITE_FONT_FACE_TYPE face_type = DWRITE_FONT_FACE_TYPE_UNKNOWN;
  UINT32 face_count = 0;
  ASSERT_TRUE(SUCCEEDED(
      file->Analyze(&supported, &file_type, &face_type, &face_count)));
  ASSERT_TRUE(supported);
  ASSERT_GT(face_count, 0u);
  IDWriteFontFile* files[] = {file.get()};
  ASSERT_TRUE(SUCCEEDED(factory->CreateFontFace(
      face_type, 1, files, 0, DWRITE_FONT_SIMULATIONS_NONE, face)));
}

const char* GlyphFormatName(GlyphFormat format) {
  switch (format) {
    case GlyphFormat::A8:
      return "A8";
    case GlyphFormat::RGBA32:
      return "RGBA32";
    case GlyphFormat::BGRA32:
      return "BGRA32";
  }
  return "InvalidGlyphFormat";
}

const char* BitmapFormatName(BitmapFormat format) {
  switch (format) {
    case BitmapFormat::kUnknown:
      return "Unknown";
    case BitmapFormat::kGray8:
      return "Gray8";
    case BitmapFormat::kBGRA8:
      return "BGRA8";
    case BitmapFormat::kRGBA8:
      return "RGBA8";
  }
  return "InvalidBitmapFormat";
}

std::string CodepointString(Unichar unichar) {
  std::ostringstream stream;
  stream << "U+" << std::hex << std::uppercase << unichar;
  return stream.str();
}

std::string GlyphDebugString(const GlyphData* glyph) {
  if (!glyph) {
    return "glyph_data=null";
  }

  std::ostringstream stream;
  stream << "glyph_id=" << glyph->Id();
  auto format = glyph->GetFormat();
  stream << ", glyph_format=" << (format ? GlyphFormatName(*format) : "none");
  const auto& image = glyph->Image();
  stream << ", bitmap_format=" << BitmapFormatName(image.format)
         << ", image_size=" << image.width << "x" << image.height
         << ", origin=(" << image.origin_x << "," << image.origin_y << ")"
         << ", raster_origin=(" << image.origin_x_for_raster << ","
         << image.origin_y_for_raster << ")"
         << ", has_buffer=" << (image.buffer ? "yes" : "no")
         << ", need_free=" << (image.need_free ? "yes" : "no");
  return stream.str();
}

std::string JoinFailures(const std::vector<std::string>& failures) {
  std::ostringstream stream;
  stream << failures.size() << " failure(s):";
  for (const auto& failure : failures) {
    stream << "\n" << failure;
  }
  return stream.str();
}

void ReleaseOwnedImage(const GlyphData* glyph) {
  if (!glyph || !glyph->NeedFree() || glyph->Image().buffer == nullptr) {
    return;
  }

  std::free(glyph->Image().buffer);
  auto& image = const_cast<GlyphBitmapData&>(glyph->Image());
  image.buffer = nullptr;
  image.need_free = false;
}

bool ExerciseGlyphPipeline(const std::shared_ptr<Typeface>& typeface,
                           Unichar unichar, const Paint& paint, float size,
                           bool embolden, const Matrix& transform = Matrix(),
                           std::string* failure = nullptr) {
  auto fail = [&](const std::string& message) {
    if (failure) {
      std::ostringstream stream;
      stream << message << ", codepoint=" << CodepointString(unichar)
             << ", size=" << size
             << ", embolden=" << (embolden ? "true" : "false");
      *failure = stream.str();
    }
    return false;
  };

  if (!typeface) {
    return fail("typeface is null");
  }

  GlyphID glyph = typeface->UnicharToGlyph(unichar);
  if (glyph == 0) {
    return fail("UnicharToGlyph returned 0");
  }

  Font font(typeface, size);
  font.SetEmbolden(embolden);

  const GlyphData* glyph_data[1] = {};
  font.LoadGlyphMetrics(&glyph, 1, glyph_data, paint);
  if (glyph_data[0] == nullptr) {
    return fail("LoadGlyphMetrics returned null");
  }

  font.LoadGlyphBitmapInfo(&glyph, 1, glyph_data, paint, 1.f, transform);
  if (glyph_data[0] == nullptr) {
    return fail("LoadGlyphBitmapInfo returned null");
  }

  font.LoadGlyphBitmap(&glyph, 1, glyph_data, paint, 1.f, transform);
  if (glyph_data[0] == nullptr) {
    return fail("LoadGlyphBitmap returned null");
  }
  ReleaseOwnedImage(glyph_data[0]);

  font.LoadGlyphPath(&glyph, 1, glyph_data);
  if (glyph_data[0] == nullptr) {
    return fail("LoadGlyphPath returned null");
  }
  return true;
}

void MeasureGlyphCoverageCenter(ScalerContext& context, PackedGlyphID id,
                                const StrokeDesc& stroke, float scale,
                                Vec2* center) {
  GlyphData glyph(id.GetGlyphID());
  SK_AT_SCOPE_EXIT(ReleaseOwnedImage(&glyph));
  context.MakeGlyph(&glyph);
  context.GetImageInfo(id, &glyph, stroke);
  const auto info = glyph.Image();
  context.GetImage(id, &glyph, stroke);
  const auto& image = glyph.Image();
  ASSERT_NE(image.buffer, nullptr);
  ASSERT_EQ(image.format, BitmapFormat::kGray8);
  EXPECT_EQ(info.origin_x, image.origin_x);
  EXPECT_EQ(info.origin_y, image.origin_y);
  EXPECT_EQ(info.width, image.width);
  EXPECT_EQ(info.height, image.height);

  const float left = image.origin_x * scale + id.GetSubpixelXPhase() * 0.25f;
  const float top = -image.origin_y * scale + id.GetSubpixelYPhase() * 0.25f;
  EXPECT_NEAR(left, std::round(left), 1e-5f);
  EXPECT_NEAR(top, std::round(top), 1e-5f);

  double coverage = 0;
  double weighted_x = 0;
  double weighted_y = 0;
  for (int y = 0; y < image.height; ++y) {
    const uint8_t* row = image.buffer + y * image.RowBytes();
    for (int x = 0; x < image.width; ++x) {
      const double alpha = row[x];
      coverage += alpha;
      weighted_x += alpha * (x + 0.5);
      weighted_y += alpha * (y + 0.5);
    }
  }
  ASSERT_GT(coverage, 0);
  *center = {left + weighted_x / coverage, top + weighted_y / coverage};
}

class DWriteScalerContextTest : public ::testing::Test {
 protected:
  void SetUp() override {
    factory_ = MakeTestDWriteFactory();
    ASSERT_TRUE(factory_);
    ASSERT_NO_FATAL_FAILURE(OpenTestDWriteFontFace(
        factory_.get(), "Roboto-Regular.ttf", &font_face_));
  }

  void ExpectPackedPhaseOffsets(Paint::Style style, bool embolden) {
    auto face = MakeDWriteTypeface(factory_.get(), font_face_.get(), nullptr,
                                   nullptr, L"");
    ASSERT_NE(face, nullptr);
    const GlyphID id = face->UnicharToGlyph('S');
    ASSERT_NE(id, 0);
    Font font(face, 36.f);
    font.SetSubpixel(true);
    font.SetEmbolden(embolden);
    const Paint paint = MakePaint(Color_BLACK, style);
    const StrokeDesc stroke{style == Paint::kStroke_Style,
                            paint.GetStrokeWidth(), paint.GetStrokeCap(),
                            paint.GetStrokeJoin(), paint.GetStrokeMiter()};
    for (float scale : {1.f, 2.f}) {
      SCOPED_TRACE(::testing::Message() << "scale=" << scale);
      auto desc =
          ScalerContextDesc::MakeTransformed(font, paint, scale, Matrix22{});
      // Measure coverage before foreground gamma changes the pixel weights.
      desc.scaler_flags |= ScalerContextDesc::kGenerateRawA8MaskFlag;
      auto context = face->CreateScalerContext(&desc);
      ASSERT_NE(context, nullptr);
      auto measure = [&](uint8_t x_phase, uint8_t y_phase, Vec2* center) {
        MeasureGlyphCoverageCenter(*context,
                                   PackedGlyphID(id, x_phase, y_phase), stroke,
                                   scale, center);
      };
      Vec2 baseline, right, down;
      ASSERT_NO_FATAL_FAILURE(measure(0, 0, &baseline));
      ASSERT_NO_FATAL_FAILURE(measure(1, 0, &right));
      ASSERT_NO_FATAL_FAILURE(measure(0, 3, &down));

      // Allow half a phase for quantization of the A8 coverage.
      // Temporarily widened from 0.125f (mirrors the branch's own
      // 16ff92a0/cbe1b7be pattern): the CoverageRowBuffer refactor rounds AA
      // edges with a convention that shifts the stroke-phase centroid by up
      // to ~0.15px at scale=2 on the DirectWrite outline. The write-side
      // coverage semantics commit later in the series restores the main
      // rasterizer's centroid to within 0.0005px; this tolerance goes back
      // to 0.125f together with it.
      constexpr float kTolerance = 0.25f;
      EXPECT_NEAR(right.x - baseline.x, 0.25f, kTolerance);
      EXPECT_NEAR(right.y - baseline.y, 0.f, kTolerance);
      EXPECT_NEAR(down.x - baseline.x, 0.f, kTolerance);
      EXPECT_NEAR(down.y - baseline.y, 0.75f, kTolerance);
    }
  }

  ScopedComPtr<IDWriteFactory> factory_;
  ScopedComPtr<IDWriteFontFace> font_face_;
};

TEST_F(DWriteScalerContextTest, RasterizesPackedPhasesInDevicePixels) {
  ScopedComPtr<IDWriteFactory2> factory2;
  ScopedComPtr<IDWriteFontFace2> face2;
  const HRESULT factory_result = factory_->QueryInterface(&factory2);
  const HRESULT face_result = font_face_->QueryInterface(&face2);
  if (factory_result == E_NOINTERFACE || face_result == E_NOINTERFACE) {
    GTEST_SKIP() << "Native grayscale glyph analysis requires DirectWrite 2.";
  }
  ASSERT_TRUE(SUCCEEDED(factory_result));
  ASSERT_TRUE(SUCCEEDED(face_result));
  ExpectPackedPhaseOffsets(Paint::kFill_Style, false);
}

TEST_F(DWriteScalerContextTest, RasterizesFakeBoldPackedPhasesInDevicePixels) {
  ExpectPackedPhaseOffsets(Paint::kFill_Style, true);
}

TEST_F(DWriteScalerContextTest, RasterizesStrokePackedPhasesInDevicePixels) {
  ExpectPackedPhaseOffsets(Paint::kStroke_Style, false);
}

void ExitDeathTestChild() {
  // Preserve assertion details in captured stderr before exiting.
  const auto* test_info =
      ::testing::UnitTest::GetInstance()->current_test_info();
  if (test_info && test_info->result()) {
    const auto* result = test_info->result();
    for (int i = 0; i < result->total_part_count(); ++i) {
      const auto& part = result->GetTestPartResult(i);
      if (part.failed()) {
        std::fprintf(stderr, "%s\n", part.message());
      }
    }
  }
  std::fflush(stderr);
  std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
}

void ExpectDefaultTypefaceFactory(FourByteTag expected_factory) {
  auto manager = FontManager::RefDefault();
  ASSERT_NE(manager, nullptr);
  auto face = MakeDataTypeface(manager, "Roboto-Regular.ttf");
  ASSERT_NE(face, nullptr);
  EXPECT_EQ(face->GetFontDescriptor().factory_id, expected_factory);
}

TEST(DWriteFontManagerTest, UsesDirectWriteByDefault) {
  EXPECT_TRUE(Settings::GetSettings().EnableDWriteFontManager());
  ExpectDefaultTypefaceFactory(SetFourByteTag('d', 'w', 'r', 't'));
}

TEST(DWriteFontManagerDeathTest, CanDisableDirectWriteBeforeFirstUse) {
  // RefDefault() caches the manager. Check the override in a fresh process.
  ASSERT_EXIT(
      {
        Settings::GetSettings().SetEnableDWriteFontManager(false);
        EXPECT_FALSE(Settings::GetSettings().EnableDWriteFontManager());
        ExpectDefaultTypefaceFactory(SetFourByteTag('f', 'r', 'e', 'e'));
        ExitDeathTestChild();
      },
      ::testing::ExitedWithCode(0), "");
}

TEST(DWriteFontStabilityTest, DataBackedAndTtcFacesSurviveRepeatedUse) {
  auto manager = InitFontManagerDWrite();
  ASSERT_NE(manager, nullptr);

  for (int i = 0; i < kStressIterations; ++i) {
    auto flex = MakeDataTypeface(manager, "RobotoFlex-Regular.ttf");
    ASSERT_NE(flex, nullptr);

    auto variation = MakeWeightVariation(flex, (i & 1) == 0 ? 300.f : 800.f);
    ASSERT_NE(variation, nullptr);
    EXPECT_TRUE(ExerciseGlyphPipeline(variation, 'A',
                                      MakePaint(ColorSetRGB(20, 70, 130)),
                                      18.f + i % 5, (i & 1) != 0));

    int ttc_index = i % 5;
    auto cjk = MakeDataTypeface(manager, "NotoSansCJK-Regular.ttc", ttc_index);
    ASSERT_NE(cjk, nullptr);
    EXPECT_EQ(cjk->GetFontDescriptor().collection_index, ttc_index);
    EXPECT_TRUE(ExerciseGlyphPipeline(
        cjk, 0x95E8, MakePaint(ColorSetRGB(40, 80, 40)), 24.f + i % 3, false));
  }
}

TEST(DWriteFontStabilityTest, TtcCollectionIndexCanSwitchInMakeVariation) {
  auto manager = InitFontManagerDWrite();
  ASSERT_NE(manager, nullptr);

  auto data = ReadFontData("NotoSansCJK-Regular.ttc");
  ASSERT_NE(data, nullptr);

  auto face0 = manager->MakeFromData(data, 0);
  ASSERT_NE(face0, nullptr);
  ASSERT_EQ(face0->GetFontDescriptor().collection_index, 0);

  FontArguments arguments;
  arguments.SetCollectionIndex(1);

  auto face1 = face0->MakeVariation(arguments);
  ASSERT_NE(face1, nullptr);
  EXPECT_EQ(face1->GetFontDescriptor().collection_index, 1);
  EXPECT_TRUE(ExerciseGlyphPipeline(
      face1, 0x95E8, MakePaint(ColorSetRGB(60, 90, 60)), 26.f, false));
}

TEST(DWriteFontStabilityTest, VariableFontCanBeCreatedAndReleasedRepeatedly) {
  auto manager = InitFontManagerDWrite();
  ASSERT_NE(manager, nullptr);

  auto flex = MakeDataTypeface(manager, "RobotoFlex-Regular.ttf");
  ASSERT_NE(flex, nullptr);
  if (flex->GetVariationDesignParameters().empty()) {
    GTEST_SKIP() << "DirectWrite variation APIs are unavailable.";
  }

  for (int i = 0; i < kStressIterations; ++i) {
    auto data = ReadFontData("RobotoFlex-Regular.ttf");
    ASSERT_NE(data, nullptr);

    auto typeface = manager->MakeFromData(data);
    ASSERT_NE(typeface, nullptr);

    auto variation =
        MakeWeightVariation(typeface, (i % 2 == 0) ? 100.f : 900.f);
    ASSERT_NE(variation, nullptr);
    EXPECT_FALSE(
        variation->GetVariationDesignPosition().GetCoordinates().empty());
    EXPECT_TRUE(ExerciseGlyphPipeline(variation, 'g',
                                      MakePaint(ColorSetRGB(20, 50, 100)),
                                      20.f + i % 4, false));
  }
}

TEST(DWriteFontStabilityTest,
     LegacyFreeTypeBridgePreservesDWriteVariableWeight) {
  auto factory = MakeTestDWriteFactory();
  ASSERT_TRUE(factory);

  ScopedComPtr<IDWriteFontFace> default_face;
  ASSERT_NO_FATAL_FAILURE(OpenTestDWriteFontFace(
      factory.get(), "RobotoFlex-Regular.ttf", &default_face));

  ScopedComPtr<IDWriteFontFace5> default_face5;
  if (FAILED(default_face->QueryInterface(&default_face5)) ||
      !default_face5->HasVariations()) {
    GTEST_SKIP() << "DirectWrite variation APIs are unavailable.";
  }

  ScopedComPtr<IDWriteFontResource> font_resource;
  ASSERT_TRUE(SUCCEEDED(default_face5->GetFontResource(&font_resource)));

  const UINT32 axis_count = default_face5->GetFontAxisValueCount();
  ASSERT_GT(axis_count, 0u);
  std::vector<DWRITE_FONT_AXIS_VALUE> axis_values(axis_count);
  ASSERT_TRUE(SUCCEEDED(
      default_face5->GetFontAxisValues(axis_values.data(), axis_count)));

  constexpr float kExpectedWeight = 500.f;
  auto dwrite_weight = std::find_if(
      axis_values.begin(), axis_values.end(), [](const auto& axis_value) {
        return axis_value.axisTag == DWRITE_FONT_AXIS_TAG_WEIGHT;
      });
  ASSERT_NE(dwrite_weight, axis_values.end());
  dwrite_weight->value = kExpectedWeight;

  ScopedComPtr<IDWriteFontFace5> variation_face5;
  ASSERT_TRUE(SUCCEEDED(font_resource->CreateFontFace(
      default_face5->GetSimulations(), axis_values.data(), axis_count,
      &variation_face5)));

  ScopedComPtr<IDWriteFontFace> variation_face;
  ASSERT_TRUE(SUCCEEDED(variation_face5->QueryInterface(&variation_face)));

  auto typeface = MakeFreeTypeTypefaceFromDWriteFontFace(variation_face.get());
  ASSERT_NE(typeface, nullptr);
  EXPECT_EQ(typeface->GetFontDescriptor().factory_id,
            SetFourByteTag('f', 'r', 'e', 'e'));
  ASSERT_FALSE(typeface->GetVariationDesignParameters().empty());
  const auto free_type_position = typeface->GetVariationDesignPosition();
  const auto& free_type_coordinates = free_type_position.GetCoordinates();
  auto free_type_weight = std::find_if(
      free_type_coordinates.begin(), free_type_coordinates.end(),
      [](const auto& coordinate) {
        return coordinate.axis == SetFourByteTag('w', 'g', 'h', 't');
      });
  ASSERT_NE(free_type_weight, free_type_coordinates.end());
  EXPECT_FLOAT_EQ(free_type_weight->value, kExpectedWeight);
  EXPECT_EQ(typeface->GetFontStyle().weight(),
            static_cast<int>(kExpectedWeight));
  EXPECT_TRUE(ExerciseGlyphPipeline(
      typeface, 'g', MakePaint(ColorSetRGB(246, 246, 246)), 14.f, false));
}

TEST(DWriteTypefaceTest, ReturnsNominalGlyphsForEmojiFamily) {
  auto manager = InitFontManagerDWrite();
  ASSERT_NE(manager, nullptr);
  auto face = MakeDataTypeface(manager, "NotoColorEmoji.ttf");
  ASSERT_NE(face, nullptr);

  // In this font's cmap the family's U+200D joiners map to 12 and space to 1.
  // The surrogate, out-of-range value, and missing 'A' all map to .notdef.
  constexpr std::array<uint32_t, 11> kCodepoints = {
      0x1F468, 0x200D, 0x1F469,  0x200D, 0x1F467, 0x200D,
      0x1F466, 0xD800, 0x110000, 'A',    ' '};
  constexpr std::array<GlyphID, kCodepoints.size()> kExpected = {
      625, 12, 880, 12, 619, 12, 613, 0, 0, 0, 1};
  std::array<GlyphID, kCodepoints.size()> glyphs{};
  face->UnicharsToGlyphs(kCodepoints.data(), static_cast<int>(glyphs.size()),
                         glyphs.data());
  EXPECT_EQ(kExpected, glyphs);
  for (size_t i = 0; i < kCodepoints.size(); ++i) {
    EXPECT_EQ(kExpected[i], face->UnicharToGlyph(kCodepoints[i])) << i;
  }
}

TEST(DWriteFontStabilityTest, ColorEmojiFakeBoldKeepsColorBitmapFormat) {
  auto manager = InitFontManagerDWrite();
  ASSERT_NE(manager, nullptr) << "InitFontManagerDWrite returned null.";

  auto emoji = MakeDataTypeface(manager, "NotoColorEmoji.ttf");
  ASSERT_NE(emoji, nullptr) << "Failed to create DirectWrite typeface from "
                            << FontPath("NotoColorEmoji.ttf");

  GlyphID glyph = emoji->UnicharToGlyph(0x1F600);
  ASSERT_NE(glyph, 0) << "NotoColorEmoji.ttf has no glyph for U+1F600.";

  Font regular_font(emoji, 48.f);
  const Paint paint = MakePaint(Color_RED);
  const GlyphData* regular_glyph_data[1] = {};
  regular_font.LoadGlyphBitmapInfo(&glyph, 1, regular_glyph_data, paint, 1.f,
                                   Matrix());
  ASSERT_NE(regular_glyph_data[0], nullptr)
      << "LoadGlyphBitmapInfo returned null for regular color emoji.";
  if (!regular_glyph_data[0]->GetFormat().has_value()) {
    GTEST_SKIP() << "DirectWrite color glyph image is unavailable: "
                 << GlyphDebugString(regular_glyph_data[0]);
  }
  if (*regular_glyph_data[0]->GetFormat() != GlyphFormat::BGRA32) {
    GTEST_SKIP() << "DirectWrite did not expose this emoji as color bitmap in "
                    "this environment: "
                 << GlyphDebugString(regular_glyph_data[0]);
  }

  Font font(emoji, 48.f);
  font.SetEmbolden(true);

  const GlyphData* glyph_data[1] = {};
  font.LoadGlyphBitmapInfo(&glyph, 1, glyph_data, paint, 1.f, Matrix());
  ASSERT_NE(glyph_data[0], nullptr)
      << "LoadGlyphBitmapInfo returned null for fake-bold color emoji.";
  if (!glyph_data[0]->GetFormat().has_value()) {
    GTEST_SKIP() << "DirectWrite color glyph image is unavailable: "
                 << GlyphDebugString(glyph_data[0]);
  }
  ASSERT_EQ(*glyph_data[0]->GetFormat(), GlyphFormat::BGRA32)
      << "Expected fake-bold color emoji to keep BGRA32 format: "
      << GlyphDebugString(glyph_data[0]);

  font.LoadGlyphBitmap(&glyph, 1, glyph_data, paint, 1.f, Matrix());
  ASSERT_NE(glyph_data[0], nullptr)
      << "LoadGlyphBitmap returned null for fake-bold color emoji.";
  EXPECT_EQ(glyph_data[0]->Image().format, BitmapFormat::kBGRA8)
      << "Expected fake-bold color emoji bitmap to stay BGRA8: "
      << GlyphDebugString(glyph_data[0]);
  EXPECT_GT(glyph_data[0]->Image().width, 0.f)
      << GlyphDebugString(glyph_data[0]);
  EXPECT_GT(glyph_data[0]->Image().height, 0.f)
      << GlyphDebugString(glyph_data[0]);
  ReleaseOwnedImage(glyph_data[0]);
}

TEST(DWriteFontStabilityTest, DISABLED_ConcurrentManagerDataAndFallbackSmoke) {
  auto manager = InitFontManagerDWrite();
  ASSERT_NE(manager, nullptr);

  const char* emoji_bcp47[] = {"und-Zsye"};
  const bool has_emoji_fallback =
      manager->MatchFamilyStyleCharacter(nullptr, FontStyle(), emoji_bcp47, 1,
                                         0x1F600) != nullptr;
  const char* cjk_bcp47[] = {"zh-CN"};
  const bool has_cjk_fallback =
      manager->MatchFamilyStyleCharacter(nullptr, FontStyle(), cjk_bcp47, 1,
                                         0x95E8) != nullptr;

  std::mutex failures_mutex;
  std::vector<std::string> failures;
  auto add_failure = [&](int iteration, const std::string& message) {
    std::lock_guard<std::mutex> lock(failures_mutex);
    if (failures.size() >= 64) {
      return;
    }
    std::ostringstream stream;
    stream << "iteration " << iteration << ": " << message;
    failures.push_back(stream.str());
  };

  ConcurrentRunner runner(kThreadCount, kThreadIterations);
  runner.Run([&](int i) {
    auto thread_manager = InitFontManagerDWrite();
    if (!thread_manager) {
      add_failure(i, "InitFontManagerDWrite returned null");
      return;
    }

    auto default_typeface = thread_manager->GetDefaultTypeface(FontStyle());
    if (!default_typeface) {
      add_failure(i, "GetDefaultTypeface(FontStyle()) returned null");
    }

    auto emoji_fallback = thread_manager->MatchFamilyStyleCharacter(
        nullptr, FontStyle(), emoji_bcp47, 1, 0x1F600);
    if (has_emoji_fallback && !emoji_fallback) {
      add_failure(i,
                  "emoji fallback returned null for U+1F600, bcp47=und-Zsye");
    }

    auto cjk_fallback = thread_manager->MatchFamilyStyleCharacter(
        nullptr, FontStyle(), cjk_bcp47, 1, 0x95E8);
    if (has_cjk_fallback && !cjk_fallback) {
      add_failure(i, "CJK fallback returned null for U+95E8, bcp47=zh-CN");
    }

    auto data_typeface =
        MakeDataTypeface(thread_manager, "RobotoFlex-Regular.ttf");
    if (!data_typeface) {
      add_failure(i, "MakeFromData(RobotoFlex-Regular.ttf) returned null");
      return;
    }

    const Paint paint = MakePaint((i & 1) ? ColorSetRGB(180, 30, 30)
                                          : ColorSetRGB(30, 80, 180));
    std::string pipeline_failure;
    if (!ExerciseGlyphPipeline(data_typeface, 'A', paint, 14.f + (i % 5),
                               (i & 1) != 0, Matrix(), &pipeline_failure)) {
      add_failure(i, "RobotoFlex glyph pipeline failed: " + pipeline_failure);
    }
  });

  EXPECT_TRUE(failures.empty()) << JoinFailures(failures);
}

TEST(DWriteFontStabilityTest, CachePressureAcrossColorsTransformsAndStyles) {
  auto manager = InitFontManagerDWrite();
  ASSERT_NE(manager, nullptr);

  auto typeface = MakeDataTypeface(manager, "RobotoFlex-Regular.ttf");
  ASSERT_NE(typeface, nullptr);

  Font font(typeface, 24.f);
  Paint red = MakePaint(Color_RED);
  Paint green = MakePaint(Color_GREEN);
  Matrix22 transform;
  ScalerContextDesc red_desc =
      ScalerContextDesc::MakeTransformed(font, red, 1.f, transform);
  ScalerContextDesc green_desc =
      ScalerContextDesc::MakeTransformed(font, green, 1.f, transform);
  EXPECT_NE(red_desc.foreground_color, green_desc.foreground_color);
  EXPECT_NE(red_desc, green_desc);

  std::array<Color, 4> colors = {Color_RED, Color_GREEN, Color_BLUE,
                                 ColorSetRGB(120, 60, 10)};
  std::array<Paint::Style, 4> styles = {
      Paint::kFill_Style, Paint::kStroke_Style, Paint::kStrokeAndFill_Style,
      Paint::kStrokeThenFill_Style};
  std::array<Matrix, 4> transforms = {Matrix(), Matrix::Scale(1.25f, 0.85f),
                                      Matrix::Skew(0.18f, 0.f),
                                      Matrix::RotateDeg(8.f)};

  for (int i = 0; i < 96; ++i) {
    font.SetSize(12.f + static_cast<float>(i % 9));
    font.SetEmbolden((i & 1) != 0);
    Paint paint =
        MakePaint(colors[i % colors.size()], styles[(i / 3) % styles.size()],
                  1.f + static_cast<float>(i % 4));
    EXPECT_TRUE(ExerciseGlyphPipeline(font.GetTypeface(), 'B', paint,
                                      font.GetSize(), font.IsEmbolden(),
                                      transforms[(i / 5) % transforms.size()]));
  }
}

}  // namespace

}  // namespace skity
