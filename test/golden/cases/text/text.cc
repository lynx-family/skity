// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <skity/effect/color_filter.hpp>
#include <skity/effect/mask_filter.hpp>
#include <skity/effect/shader.hpp>
#include <skity/graphic/bitmap.hpp>
#include <skity/graphic/color.hpp>
#include <skity/graphic/sampling_options.hpp>
#include <skity/graphic/tile_mode.hpp>
#include <skity/recorder/picture_recorder.hpp>
#include <skity/text/font.hpp>
#include <skity/text/font_arguments.hpp>
#include <skity/text/font_descriptor.hpp>
#include <skity/text/font_manager.hpp>
#include <skity/text/font_metrics.hpp>
#include <skity/text/font_style.hpp>
#include <skity/text/text_blob.hpp>
#include <skity/text/text_run.hpp>
#include <skity/text/typeface.hpp>
#include <skity/text/utf.hpp>
#include <string>
#include <utility>
#include <vector>

#include "common/golden_test_check.hpp"
#include "common/golden_test_env.hpp"

static const char* kGoldenTestImageDir = CASE_DIR;
static const char* kRobotoRegular =
    SKITY_FONT_DIR "fonts/resources/Roboto-Regular.ttf";

#if SKITY_TEST_CT_FONT
// CoreText masks come from the system rasterizer and vary between macOS
// releases, so software text goldens built from them take the default
// tolerance like the GPU ones. FreeType is bundled and bit-stable, so its
// software text goldens are compared exactly.
constexpr bool kExactSoftwareTextMatch = false;
#else
constexpr bool kExactSoftwareTextMatch = true;
#endif

static std::shared_ptr<skity::TextBlob> MakeSubpixelTextBlob(
    const char* text, const std::shared_ptr<skity::Typeface>& typeface,
    float text_size) {
  if (!text || !typeface) {
    return nullptr;
  }

  std::string utf8{text};
  std::vector<skity::Unichar> code_points;
  if (!skity::UTF::UTF8ToCodePoint(utf8.data(), utf8.size(), code_points) ||
      code_points.empty()) {
    return nullptr;
  }

  std::vector<skity::GlyphID> glyphs(code_points.size());
  typeface->UnicharsToGlyphs(code_points.data(), code_points.size(),
                             glyphs.data());

  skity::Font font{typeface, text_size};
  font.SetSubpixel(true);
  std::vector<skity::TextRun> runs;
  runs.emplace_back(font, std::move(glyphs));
  return std::make_shared<skity::TextBlob>(std::move(runs));
}

TEST(SoftwareTextGolden, PositionedGlyphs) {
  using namespace skity;
  auto* env = skity::testing::GoldenTestEnv::GetInstance();
  if (env->GetBackend() != skity::testing::Backend::kSoftware) {
    GTEST_SKIP() << "Uses the software glyph baseline";
  }

  auto typeface = Typeface::MakeFromFile(kRobotoRegular);
  ASSERT_TRUE(typeface);
  const Font font(typeface, 24.f);
  const GlyphID glyphs[] = {
      typeface->UnicharToGlyph('S'), typeface->UnicharToGlyph('k'),
      typeface->UnicharToGlyph('i'), typeface->UnicharToGlyph('t'),
      typeface->UnicharToGlyph('y')};
  const float x[] = {8.f, 25.f, 39.f, 46.f, 55.f};
  const float y[] = {28.f, 28.f, 30.f, 28.f, 28.f};
  const auto path =
      std::filesystem::path(kGoldenTestImageDir) / "text_positioned_glyphs.png";
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(
      80, 40, path.c_str(), [&](Canvas* canvas) {
        Paint paint;
        paint.SetColor(Color_BLACK);
        paint.SetAntiAlias(true);
        canvas->DrawGlyphs(5, glyphs, x, y, font, paint);
      }));
}

TEST(TextGolden, ScaledOverlappingGlyphShadowsCompositeIndividually) {
  using namespace skity;
  auto* env = skity::testing::GoldenTestEnv::GetInstance();
  if (env->GetBackend() == skity::testing::Backend::kSoftware) {
    GTEST_SKIP() << "Exercises the GPU blurred-glyph atlas";
  }
  auto face = Typeface::MakeFromFile(kRobotoRegular);
  ASSERT_TRUE(face);
  const auto glyph = face->UnicharToGlyph('O');
  ASSERT_NE(glyph, 0);
  Font font(face, 18.f);
  TextBlob pair({TextRun(font, {glyph, glyph}, {0, 0}, {0, 0})});
  TextBlob single({TextRun(font, {glyph}, {0}, {0})});
  auto render = [&](bool together) {
    return env->RenderToTexture(256, 256, [&](Canvas* canvas) {
      canvas->Clear(Color_TRANSPARENT);
      canvas->Scale(2.f, 2.f);
      Paint paint;
      paint.SetColor(Color_BLACK);
      paint.SetMaskFilter(MaskFilter::MakeBlur(BlurStyle::kNormal, 7.f));
      if (together) {
        canvas->DrawTextBlob(&pair, 50, 60, paint);
      } else {
        canvas->DrawTextBlob(&single, 50, 60, paint);
        canvas->DrawTextBlob(&single, 50, 60, paint);
      }
    });
  };
  auto paired = render(true), separate = render(false);
  ASSERT_TRUE(paired && separate);
  auto a = paired->ReadPixels(), b = separate->ReadPixels();
  ASSERT_TRUE(a && b);
  int max_alpha = 0, max_difference = 0;
  for (uint32_t y = 0; y < a->Height(); ++y) {
    for (uint32_t x = 0; x < a->Width(); ++x) {
      const int alpha = a->Addr8(x, y)[3];
      max_alpha = std::max(max_alpha, alpha);
      max_difference =
          std::max(max_difference, std::abs(alpha - b->Addr8(x, y)[3]));
    }
  }
  EXPECT_GT(max_alpha, 0);
  RecordProperty("max_alpha_difference", max_difference);
  EXPECT_LE(max_difference, 1);
}

TEST(TextGolden, BlobRunPositions) {
  using namespace skity;
  auto typeface = Typeface::MakeFromFile(kRobotoRegular);
  ASSERT_TRUE(typeface);
  const Font font(typeface, 24.f, 1.25f, 0.f);
  const GlyphID glyphs[] = {
      typeface->UnicharToGlyph('S'), typeface->UnicharToGlyph('k'),
      typeface->UnicharToGlyph('i'), typeface->UnicharToGlyph('t'),
      typeface->UnicharToGlyph('y')};
  std::vector<TextRun> runs;
  runs.emplace_back(font, std::vector<GlyphID>{glyphs[0]});
  runs.emplace_back(font, std::vector<GlyphID>{glyphs[2], glyphs[3]},
                    std::vector<float>{40.f, 53.f},
                    std::vector<float>{-5.f, 6.f});
  // The implicit 'k' continues after 'S', even across the positioned run.
  runs.emplace_back(font, std::vector<GlyphID>{glyphs[1]});
  runs.emplace_back(font, std::vector<GlyphID>{glyphs[4]},
                    std::vector<float>{70.f});
  TextBlob blob(std::move(runs));

  float advance;
  font.GetWidths(glyphs, 1, &advance);
  const float x[] = {5.f, 5.f + advance, 45.f, 58.f, 75.f};
  const float y[] = {26.f, 26.f, 21.f, 32.f, 26.f};
  const auto path = std::filesystem::path(kGoldenTestImageDir) /
                    "text_blob_run_positions.png";
  skity::testing::GoldenTestEnvConfig config;
  config.require_exact_pixel_match =
      kExactSoftwareTextMatch &&
      skity::testing::GoldenTestEnv::GetInstance()->GetBackend() ==
          skity::testing::Backend::kSoftware;
  for (bool use_blob : {false, true}) {
    SCOPED_TRACE(use_blob ? "DrawTextBlob" : "DrawGlyphs");
    EXPECT_TRUE(skity::testing::CompareGoldenTexture(
        96, 42, path.c_str(), config, [&](Canvas* canvas) {
          canvas->Clear(Color_WHITE);
          Paint paint;
          paint.SetColor(Color_BLACK);
          paint.SetAntiAlias(true);
          if (use_blob) {
            canvas->DrawTextBlob(&blob, 5.f, 26.f, paint);
          } else {
            canvas->DrawGlyphs(5, glyphs, x, y, font, paint);
          }
        }));
  }
}

TEST(SoftwareTextGolden, ClipRect) {
  using namespace skity;
  auto* env = skity::testing::GoldenTestEnv::GetInstance();
  if (env->GetBackend() != skity::testing::Backend::kSoftware) {
    GTEST_SKIP() << "Exercises software glyph clipping";
  }

  auto typeface = Typeface::MakeFromFile(kRobotoRegular);
  ASSERT_TRUE(typeface);
  constexpr int kPanelSize = 64;
  const Font font(typeface, 48.f);
  const GlyphID glyph = typeface->UnicharToGlyph('H');
  const float x = 16.f;
  const float y = 56.f;
  const Rect clip = Rect::MakeLTRB(22.f, 28.f, 44.f, 50.f);
  const auto path =
      std::filesystem::path(kGoldenTestImageDir) / "text_clip_rect.png";
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(
      2 * kPanelSize, 2 * kPanelSize, path.c_str(),
      {.require_exact_pixel_match = kExactSoftwareTextMatch},
      [&](Canvas* canvas) {
        canvas->Clear(Color_WHITE);
        Paint clip_paint;
        clip_paint.SetColor(ColorSetARGB(255, 222, 238, 255));
        Paint paint;
        paint.SetColor(Color_BLACK);
        paint.SetStrokeWidth(3.f);
        paint.SetAntiAlias(true);

        for (auto style : {Paint::kFill_Style, Paint::kStroke_Style}) {
          paint.SetStyle(style);
          canvas->DrawGlyphs(1, &glyph, &x, &y, font, paint);

          canvas->Save();
          canvas->Translate(kPanelSize, 0.f);
          canvas->DrawRect(clip, clip_paint);
          canvas->ClipRect(clip);
          canvas->DrawGlyphs(1, &glyph, &x, &y, font, paint);
          canvas->Restore();

          canvas->Translate(0.f, kPanelSize);
        }
      }));
}

TEST(TextGolden, Basic) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(400.f, 400.f));
  auto canvas = recorder.GetRecordingCanvas();
  canvas->Save();

  auto typeface = skity::Typeface::GetDefaultTypeface();

  // TODO(jingle): Add more test cases
  skity::Paint paint;
  paint.SetTextSize(64.f);
  paint.SetAntiAlias(true);
  paint.SetFillColor(1.f, 0.f, 0.f, 1.f);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetTypeface(typeface);

  auto latin_text = MakeSubpixelTextBlob("SKITY skity", typeface, 64.f);
  ASSERT_NE(latin_text, nullptr);
  canvas->DrawTextBlob(latin_text.get(), 20.f, 50.f, paint);

  auto typeface_cjk =
      skity::FontManager::RefDefault()->MatchFamilyStyleCharacter(
          nullptr, skity::FontStyle(), nullptr, 0, 0x95E8);
  paint.SetTypeface(typeface_cjk);
  auto cjk_text = MakeSubpixelTextBlob("你好", typeface_cjk, 64.f);
  ASSERT_NE(cjk_text, nullptr);
  canvas->DrawTextBlob(cjk_text.get(), 20.f, 150.f, paint);

  std::filesystem::path golden_path = kGoldenTestImageDir;
  golden_path.append("text_basic.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 400.f, 400.f,
                                                   golden_path.c_str()));
}

TEST(TextGolden, TextLinearGradientFlags) {
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(400.f, 400.f));
  auto canvas = recorder.GetRecordingCanvas();

  canvas->Clear(skity::Color_WHITE);

  auto typeface = skity::Typeface::GetDefaultTypeface();

  skity::Paint paint;
  paint.SetTextSize(64.f);
  paint.SetAntiAlias(true);

  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetTypeface(typeface);
  auto typeface_cjk =
      skity::FontManager::RefDefault()->MatchFamilyStyleCharacter(
          nullptr, skity::FontStyle(), nullptr, 0, 0x95E8);

  canvas->Save();
  for (uint32_t i = 0; i < 2; i++) {
    canvas->Translate(0, 200 * i);
    skity::Vec4 gradient_colors[] = {
        skity::Vec4{0.9019f, 0.3921f, 0.3960f, 1.0f},
        skity::Vec4{0.0f, 0.0f, 0.0f, 0.0f}};
    float gradient_positions[] = {0.75f, 1.f};
    std::vector<skity::Point> gradient_points = {
        skity::Point{0.f, 0.f, 0.f, 1.f},
        skity::Point{20.f, 0.f, 0.f, 1.f},
    };
    auto flags = i;
    auto lgs = skity::Shader::MakeLinear(gradient_points.data(),
                                         gradient_colors, gradient_positions, 2,
                                         skity::TileMode::kMirror, flags);

    paint.SetShader(lgs);
    auto latin_text =
        MakeSubpixelTextBlob("SKITY skity", paint.GetTypeface(), 64.f);
    ASSERT_NE(latin_text, nullptr);
    canvas->DrawTextBlob(latin_text.get(), 20.f, 50.f, paint);

    paint.SetTypeface(typeface_cjk);
    auto cjk_text = MakeSubpixelTextBlob("你好", typeface_cjk, 64.f);
    ASSERT_NE(cjk_text, nullptr);
    canvas->DrawTextBlob(cjk_text.get(), 20.f, 150.f, paint);
  }

  std::filesystem::path golden_path = kGoldenTestImageDir;
  golden_path.append("text_linear_gradient_flags.png");
  auto dl = recorder.FinishRecording();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(dl.get(), 400.f, 400.f,
                                                   golden_path.c_str()));
}

TEST(TextGolden, SaveLayerPreservesRasterScale) {
  constexpr float kWidth = 400.f;
  constexpr float kHeight = 400.f;
  constexpr float kScale = 4.f;

  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(kWidth, kHeight));
  auto* canvas = recorder.GetRecordingCanvas();
  canvas->Clear(skity::Color_WHITE);

  auto typeface = skity::Typeface::MakeFromFile(kRobotoRegular);
  ASSERT_NE(typeface, nullptr);
  auto text = MakeSubpixelTextBlob("Skity", typeface, 20.f);
  ASSERT_NE(text, nullptr);

  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetFillColor(skity::Color_BLACK);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetTypeface(typeface);

  canvas->Scale(kScale, kScale);
  canvas->DrawTextBlob(text.get(), 8.f, 38.f, paint);

  canvas->SaveLayer(skity::Rect::MakeLTRB(2.f, 52.f, 98.f, 98.f),
                    skity::Paint{});
  canvas->DrawTextBlob(text.get(), 8.f, 88.f, paint);
  canvas->Restore();

  std::filesystem::path golden_path = kGoldenTestImageDir;
  golden_path.append("text_save_layer_raster_scale.png");
  auto dl = recorder.FinishRecording();
  skity::testing::GoldenTestEnvConfig config;
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(
      dl.get(), kWidth, kHeight, golden_path.c_str(), config));
}

TEST(TextGolden, CoverageAwareBlending) {
  constexpr float kWidth = 480.f;
  constexpr float kHeight = 360.f;
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(kWidth, kHeight));
  auto* canvas = recorder.GetRecordingCanvas();
  canvas->Clear(skity::Color_WHITE);

  skity::Paint background;
  background.SetStyle(skity::Paint::kFill_Style);
  const skity::Color row_colors[] = {0xFF243B53, 0xFF7B2C3B, 0xFF355C3A,
                                     0xFF314A75};
  for (size_t row = 0; row < 4; ++row) {
    background.SetFillColor(row_colors[row]);
    canvas->DrawRect(
        skity::Rect::MakeLTRB(0.f, 90.f * row, kWidth, 90.f * (row + 1)),
        background);
  }

  auto typeface = skity::Typeface::MakeFromFile(kRobotoRegular);
  ASSERT_NE(typeface, nullptr);
  auto text = MakeSubpixelTextBlob("BLEND", typeface, 68.f);
  auto overlapping = MakeSubpixelTextBlob("O", typeface, 82.f);
  ASSERT_NE(text, nullptr);
  ASSERT_NE(overlapping, nullptr);

  skity::Paint paint;
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetTypeface(typeface);
  paint.SetAntiAlias(true);

  paint.SetBlendMode(skity::BlendMode::kSrc);
  paint.SetFillColor(0xFFFFD166);
  canvas->DrawTextBlob(text.get(), 20.f, 72.f, paint);

  paint.SetFillColor(0x7318D9FF);
  canvas->DrawTextBlob(text.get(), 20.f, 162.f, paint);

  paint.SetBlendMode(skity::BlendMode::kOverlay);
  paint.SetFillColor(0xB3FF8C42);
  // Keep overlap between separate draws; restricted blend routes do not
  // guarantee correct overlap within one atlas run.
  for (float x : {24.f, 60.f, 96.f, 132.f}) {
    canvas->DrawTextBlob(overlapping.get(), x, 254.f, paint);
  }

  skity::Point gradient_points[] = {{0.f, 0.f, 0.f, 1.f},
                                    {kWidth, 0.f, 0.f, 1.f}};
  skity::Color4f gradient_colors[] = {
      skity::Colors::kRed, skity::Colors::kGreen, skity::Colors::kBlue};
  float gradient_positions[] = {0.f, 0.5f, 1.f};
  paint.SetShader(skity::Shader::MakeLinear(gradient_points, gradient_colors,
                                            gradient_positions, 3));
  float color_matrix[20] = {0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f,
                            1.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f};
  paint.SetColorFilter(skity::ColorFilters::Matrix(color_matrix));
  paint.SetAlphaF(0.8f);
  canvas->DrawTextBlob(text.get(), 20.f, 344.f, paint);

  std::filesystem::path golden_path = kGoldenTestImageDir;
  golden_path.append("text_coverage_aware_blending.png");
  auto dl = recorder.FinishRecording();
  skity::testing::GoldenTestEnvConfig config;
  config.sample_count = 1;
  config.supports_framebuffer_fetch = false;
  config.supports_native_advanced_blend = false;
  config.supports_native_advanced_blend_coherent = false;
  config.supports_dual_source_blending =
      skity::testing::SupportsDualSourceBlending();
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(
      dl.get(), kWidth, kHeight, golden_path.c_str(), config));
}

TEST(TextGolden, ShaderVariantsExact) {
  constexpr float kWidth = 520.f;
  constexpr float kHeight = 480.f;
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(kWidth, kHeight));
  auto* canvas = recorder.GetRecordingCanvas();
  canvas->Clear(skity::Color_WHITE);

  auto typeface = skity::Typeface::MakeFromFile(kRobotoRegular);
  ASSERT_NE(typeface, nullptr);

  skity::Bitmap bitmap(4, 1);
  bitmap.SetPixel(0, 0, skity::ColorSetARGB(255, 244, 67, 54));
  bitmap.SetPixel(1, 0, skity::ColorSetARGB(255, 33, 150, 243));
  bitmap.SetPixel(2, 0, skity::ColorSetARGB(255, 76, 175, 80));
  bitmap.SetPixel(3, 0, skity::ColorSetARGB(255, 255, 193, 7));
  auto image = skity::Image::MakeImage(bitmap.GetPixmap());
  ASSERT_NE(image, nullptr);

  skity::Color4f colors[] = {skity::Colors::kRed, skity::Colors::kGreen,
                             skity::Colors::kBlue, skity::Colors::kRed};
  float positions[] = {0.f, 0.33f, 0.66f, 1.f};
  skity::Point linear_points[] = {{24.f, 0.f, 0.f, 1.f},
                                  {440.f, 0.f, 0.f, 1.f}};
  const char* labels[] = {"IMAGE", "LINEAR", "RADIAL", "SWEEP", "CONICAL"};
  float baselines[] = {78.f, 170.f, 262.f, 354.f, 446.f};
  std::shared_ptr<skity::Shader> shaders[] = {
      skity::Shader::MakeShader(
          image,
          skity::SamplingOptions{skity::FilterMode::kNearest,
                                 skity::MipmapMode::kNone},
          skity::TileMode::kClamp, skity::TileMode::kClamp,
          skity::Matrix::Scale(64.f, 64.f)),
      skity::Shader::MakeLinear(linear_points, colors, positions, 4),
      skity::Shader::MakeRadial({180.f, 230.f, 0.f, 1.f}, 220.f, colors,
                                positions, 4),
      skity::Shader::MakeSweep(180.f, 322.f, 0.f, 360.f, colors, positions, 4),
      skity::Shader::MakeTwoPointConical({180.f, 414.f, 0.f, 1.f}, 30.f,
                                         {180.f, 414.f, 0.f, 1.f}, 300.f,
                                         colors, positions, 4),
  };

  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetStyle(skity::Paint::kFill_Style);
  paint.SetTypeface(typeface);
  for (size_t i = 0; i < 5; ++i) {
    auto text = MakeSubpixelTextBlob(labels[i], typeface, 64.f);
    ASSERT_NE(text, nullptr);
    ASSERT_NE(shaders[i], nullptr);
    paint.SetShader(shaders[i]);
    canvas->DrawTextBlob(text.get(), 24.f, baselines[i], paint);
  }

  std::filesystem::path golden_path = kGoldenTestImageDir;
  golden_path.append("text_shader_variants_exact.png");
  auto dl = recorder.FinishRecording();
  skity::testing::GoldenTestEnvConfig config;
  config.sample_count = 1;
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(
      dl.get(), kWidth, kHeight, golden_path.c_str(), config));
}

TEST(TextGolden, EmojiAlphaColorFilterBlending) {
  constexpr float kWidth = 400.f;
  constexpr float kHeight = 260.f;
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(kWidth, kHeight));
  auto* canvas = recorder.GetRecordingCanvas();
  canvas->Clear(0xFF48749B);
  skity::Paint background;
  background.SetFillColor(0xFFB86842);
  canvas->DrawRect(skity::Rect::MakeXYWH(200.f, 0.f, 200.f, kHeight),
                   background);

#if SKITY_TEST_CT_FONT
  // CoreText does not rasterize Noto's CBDT/CBLC color bitmaps.
  auto typeface = skity::FontManager::RefDefault()->MatchFamilyStyle(
      "Apple Color Emoji", skity::FontStyle::Normal());
#else
  auto typeface = skity::Typeface::MakeFromFile(
      SKITY_FONT_DIR "fonts/resources/NotoColorEmoji.ttf");
#endif
  ASSERT_NE(typeface, nullptr);
  ASSERT_TRUE(typeface->ContainsColorTable());
  ASSERT_NE(typeface->UnicharToGlyph(0x1F600), 0);
  auto emoji = MakeSubpixelTextBlob("\xF0\x9F\x98\x80", typeface, 88.f);
  ASSERT_NE(emoji, nullptr);

  skity::Paint paint;
  paint.SetAntiAlias(true);
  // The first row shows the unfiltered atlas colors for comparison.
  for (float x : {16.f, 144.f, 272.f}) {
    canvas->DrawTextBlob(emoji.get(), x, 100.f, paint);
  }

  float color_matrix[20] = {0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f,   0.f,
                            1.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.75f, 0.f};
  paint.SetColorFilter(skity::ColorFilters::Matrix(color_matrix));
  paint.SetAlphaF(0.6f);
  paint.SetBlendMode(skity::BlendMode::kDifference);
  // Overlap is between separate draws, so each copy reads the previous emoji.
  for (float x : {48.f, 112.f, 176.f}) {
    canvas->DrawTextBlob(emoji.get(), x, 230.f, paint);
  }

  std::filesystem::path golden_path = kGoldenTestImageDir;
  golden_path.append("text_emoji_alpha_color_filter_blending.png");
  auto dl = recorder.FinishRecording();
  skity::testing::GoldenTestEnvConfig config;
  config.sample_count = 1;
  config.supports_framebuffer_fetch = false;
  config.supports_native_advanced_blend = false;
  config.supports_native_advanced_blend_coherent = false;
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(
      dl.get(), kWidth, kHeight, golden_path.c_str(), config));
}

TEST(TextGolden, SaveLayerShaderCoordinates) {
  constexpr float kWidth = 400.f;
  constexpr float kHeight = 280.f;
  skity::PictureRecorder recorder;
  recorder.BeginRecording(skity::Rect::MakeWH(kWidth, kHeight));
  auto* canvas = recorder.GetRecordingCanvas();
  canvas->Clear(skity::Color_WHITE);

  auto typeface = skity::Typeface::MakeFromFile(kRobotoRegular);
  ASSERT_NE(typeface, nullptr);
  auto text = MakeSubpixelTextBlob("SHADER", typeface, 40.f);
  ASSERT_NE(text, nullptr);

  skity::Point points[] = {{0.f, 0.f, 0.f, 1.f}, {250.f, 60.f, 0.f, 1.f}};
  skity::Color4f colors[] = {skity::Colors::kRed, skity::Colors::kGreen,
                             skity::Colors::kBlue};
  float positions[] = {0.f, 0.5f, 1.f};
  auto gradient = skity::Shader::MakeLinear(points, colors, positions, 3);
  ASSERT_NE(gradient, nullptr);
  gradient->SetLocalMatrix(skity::Matrix::Translate(13.25f, -4.5f) *
                           skity::Matrix::Scale(0.75f, 1.25f));

  skity::Bitmap bitmap(2, 2);
  bitmap.SetPixel(0, 0, skity::ColorSetARGB(255, 244, 67, 54));
  bitmap.SetPixel(1, 0, skity::ColorSetARGB(255, 33, 150, 243));
  bitmap.SetPixel(0, 1, skity::ColorSetARGB(255, 76, 175, 80));
  bitmap.SetPixel(1, 1, skity::ColorSetARGB(255, 255, 193, 7));
  auto image = skity::Image::MakeImage(bitmap.GetPixmap());
  ASSERT_NE(image, nullptr);
  auto image_shader = skity::Shader::MakeShader(
      image,
      skity::SamplingOptions{skity::FilterMode::kNearest,
                             skity::MipmapMode::kNone},
      skity::TileMode::kRepeat, skity::TileMode::kRepeat,
      skity::Matrix::Translate(11.25f, 7.5f) *
          skity::Matrix::Scale(30.f, 25.f));
  ASSERT_NE(image_shader, nullptr);

  skity::Paint paint;
  paint.SetAntiAlias(true);
  // Top: direct draws. Bottom: the same draws in a fractional-bounds layer.
  // The integer panel offset preserves the raster phase for comparison.
  for (int panel = 0; panel < 2; ++panel) {
    canvas->Save();
    canvas->Translate(12.375f, 12.625f + panel * 140.f);
    canvas->Scale(1.25f, 1.125f);
    if (panel == 1) {
      canvas->SaveLayer(skity::Rect::MakeLTRB(1.2f, 2.4f, 292.6f, 104.2f),
                        skity::Paint{});
    }
    paint.SetShader(gradient);
    canvas->DrawTextBlob(text.get(), 8.f, 46.f, paint);
    paint.SetShader(image_shader);
    canvas->DrawTextBlob(text.get(), 8.f, 96.f, paint);
    if (panel == 1) {
      canvas->Restore();
    }
    canvas->Restore();
  }

  std::filesystem::path golden_path = kGoldenTestImageDir;
  golden_path.append("text_save_layer_shader_coordinates.png");
  auto dl = recorder.FinishRecording();
  skity::testing::GoldenTestEnvConfig config;
  config.sample_count = 1;
  EXPECT_TRUE(skity::testing::CompareGoldenTexture(
      dl.get(), kWidth, kHeight, golden_path.c_str(), config));
}

TEST(TextGolden, GradientFallback) {
  auto typeface = skity::Typeface::MakeFromFile(kRobotoRegular);
  ASSERT_NE(typeface, nullptr);
  auto text = MakeSubpixelTextBlob("Skity", typeface, 36.f);
  ASSERT_NE(text, nullptr);
  const skity::TileMode modes[] = {
      skity::TileMode::kClamp, skity::TileMode::kRepeat,
      skity::TileMode::kMirror, skity::TileMode::kDecal};
  skity::testing::GoldenTestEnvConfig config;
  config.enable_simple_shape_pipeline = true;
  config.sample_count = 1;
  config.require_exact_pixel_match = false;
  std::filesystem::path golden_path = kGoldenTestImageDir;
  golden_path.append("text_gradient_fallback.png");

  // Generate/check the baseline with explicit solid colors first, independently
  // of gradient fallback. Both renderings must match the same golden.
  for (bool gradient : {false, true}) {
    SCOPED_TRACE(gradient ? "degenerate gradient" : "solid reference");
    EXPECT_TRUE(skity::testing::CompareGoldenTexture(
        640, 320, golden_path.c_str(), config, [&](skity::Canvas* canvas) {
          canvas->Clear(skity::Color_WHITE);
          // Rows: linear, radial, translucent linear, translucent radial.
          // Columns: clamp, repeat, mirror, decal; last row also tests Src.
          for (int row = 0; row < 4; ++row) {
            for (int col = 0; col < 4; ++col) {
              skity::Color4f colors[] = {skity::Colors::kRed,
                                         skity::Colors::kBlue};
              const float alpha = row < 2 ? 1.f : 0.5f;
              colors[0].a = colors[1].a = row < 2 ? 1.f : 0.5f;
              skity::Paint paint;
              paint.SetAntiAlias(true);
              paint.SetColor(skity::Color_GREEN);
              paint.SetAlphaF(alpha);
              if (row == 3) {
                paint.SetBlendMode(skity::BlendMode::kSrc);
              }
              if (gradient) {
                const skity::Point points[] = {{0.f, 0.f, 0.f, 1.f},
                                               {0.f, 0.f, 0.f, 1.f}};
                paint.SetShader(
                    row % 2 == 0
                        ? skity::Shader::MakeLinear(points, colors, nullptr, 2,
                                                    modes[col])
                        : skity::Shader::MakeRadial(points[0], 0.f, colors,
                                                    nullptr, 2, modes[col]));
              } else {
                auto color =
                    col == 0 ? colors[1] : (colors[0] + colors[1]) * 0.5f;
                if (col == 3) {
                  color = skity::Colors::kTransparent;
                }
                color.a *= alpha;
                paint.SetFillColor(color);
              }
              const float x = col * 160.f;
              const float y = row * 80.f;
              canvas->DrawTextBlob(text.get(), x + 16.f, y + 48.f, paint);
            }
          }
        }));
  }
}
