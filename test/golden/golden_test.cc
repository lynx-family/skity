// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <iostream>

#include "common/golden_test_env.hpp"

namespace {

// Add shared cases as they are validated on the software backend.
constexpr char kSoftwareGoldenFilter[] =
    "BlendModeGolden.Screen:BlendModeGolden.AdvancedBlendModeGrid:"
    "BlendModeGolden.SaveLayer_Modulate:BlendModeGolden.SaveLayer_Screen:"
    "BlendModeGolden.SaveLayer_Overlay:BlendModeGolden.SaveLayer_Darken:"
    "BlendModeGolden.SaveLayer_Lighten:BlendModeGolden.SaveLayer_ColorDodge:"
    "BlendModeGolden.SaveLayer_ColorBurn:BlendModeGolden.SaveLayer_HardLight:"
    "BlendModeGolden.SaveLayer_SoftLight:BlendModeGolden.SaveLayer_Difference:"
    "BlendModeGolden.SaveLayer_Exclusion:BlendModeGolden.SaveLayer_Multiply:"
    "BlendModeGolden.SaveLayer_Hue:BlendModeGolden.SaveLayer_Saturation:"
    "BlendModeGolden.SaveLayer_Color:BlendModeGolden.SaveLayer_Luminosity:"
    "ColorSpaceGolden.DisplayP3TargetDecodeBaseline:"
    "ColorSpaceGolden.P3TargetSpaceImagePassthrough:"
    "ColorSpaceGolden.P3TargetSpacePaintColor:"
    "ColorSpaceGolden.P3TargetSpaceResolvesSRGBPaintColor:"
    "ColorSpaceGolden.LinearTargetFoldsEncode:"
    "ColorSpaceGolden.Gamma22TargetParametricEncode:"
    "ColorSpaceGolden.P3TargetGradientStopsResolve:"
    "ColorSpaceGolden.P3TargetAlphaCompositingAndReadbackRoundTrip:"
    "ColorSpaceGolden.P3DeclaredStopsPassThroughOnP3Target:"
    "ColorSpaceGolden.AdobeRGBTargetPassthroughAndPaint:"
    "ColorSpaceGolden.AdobeRGBTargetResolvesSRGBImage:"
    "ColorSpaceGolden.P3TargetSaveLayerComposite:"
    "ColorSpaceGolden.DeclaredBlendFilterColorResolvesIntoTarget:"
    "ColorSpaceGolden.TextureDecodeMatchesCPUConversion:"
    "ColorSpaceGolden.TextureScalePreservesSourceColorSpace:"
    "ColorSpaceGolden.PremulTextureDecodeRepremultiplies:"
    "ColorSpaceGolden.CodecTaggedPNGDecodesOnGPU:"
    "ColorSpaceGolden.PremulOutOfGamutClampsLikeCPU:"
    "ColorSpaceGolden.P3DeclaredStopsResolveIntoSRGBTarget:"
    "ColorSpaceGolden.GradientStopSpaceSurvivesSerialization:"
    "ColorSpaceGolden.AdobeRGBImageDecode:"
    "ColorSpaceDecodeReviewGPU.ScalePixelsHonorsLinearDestination:"
    "ColorSpaceCoreReviewGPU.PictureSerializationPreservesPaintColor:"
    "ColorSpaceDropShadowGPU.DeclaredShadowMatchesImageOnSRGBTarget:"
    "ColorSpaceDropShadowGPU.LegacyShadowRidesIntoP3Target:"
    "ColorSpaceDropShadowIO.RoundTripPreservesDeclaredShadowOnP3Target:"
    "ColorSpaceDropShadowIO.FlattenWireUnchangedForLegacyColor:"
    "ColorSpaceStopsReviewIO.ReadsSkiaV1GradientColorSpace:"
    "ColorSpaceStopsReviewIO.WritesSkiaV1GradientColorSpace:"
    "ColorSpaceStopsReviewGPU.GradientClampsBeforePremultiplying:"
    "ColorSpaceStopsReviewGPU.BlendConstantClampsBeforePremultiplying:"
    "ColorSpaceStopsReviewGPU.BlendFilterSerializationPreservesP3Color:"
    "ShapeGolden.DrawEmptyPath:ShapeGolden.DrawDegenerateCubic:"
    "ShapeGolden.StrokeMiterLimit:ShapeGolden.WindingContours:"
    "ShapeGolden.EvenOddContours:SimpleShapeGolden.DrawFilledRect:"
    "SimpleShapeGolden.DrawStrokeRect:"
    "CoverageAAGoldenComparison.ExactModeDetectsOneChannelDifference:"
    "ClipGolden.ClipPathDifference:ClipGolden.ClipRRect:"
    "GradientGolden.LinearGradientFallbackTileMode:"
    "GradientGolden.RadialGradientFallbackTileMode:"
    "GradientGolden.LinearGradientTileMode:GradientGolden.RadialGradient:"
    "GradientGolden.RadialGradient2:GradientGolden.TwoPointConicalGradient_*:"
    "GradientGolden.RadialGradientFlags:"
    "GradientGolden.LinearGradientWithColorStops:"
    "GradientGolden.SweepGradient:"
    "ImageGolden.ShaderTileModesLinear:"
    "ImageGolden.ShaderTileModesNearest:"
    "ImageGolden.NearestPaintColorFilter:"
    "ImageGolden.DrawImageRect_Cubic_CatmullRom:"
    "ImageGolden.DrawImageRect_Cubic_Mitchell:"
    "ImageFilterGolden.DropShadow_0_0_10_10:"
    "ImageFilterGolden.DropShadow_10_n10_0_0:"
    "ImageFilterGolden.DropShadow_10_n10_5_5:"
    "ImageFilterGolden.ColorFilterAfterDownsampledBlur:"
    "ImageFilterGolden.Matrix_translate_50_50:"
    "ImageFilterGolden.RotateMatrix_10_deg_50_50:"
    "ImageFilterGolden.ComposeBlurMatrix:"
    "ImageFilterGolden.LocalMatrixColorFilter:"
    "InitialColorClearGolden.RetainedFrames:"
    "RecorderGolden.DisplayListCullRectClipDrawPaint:"
    "RecorderGolden.DisplayListCullRectClipRestoreToCount:"
    "RecorderGolden.DisplayListSaveLayerSetResetMatrix:"
    "SaveLayerGolden.ResetMatrixDrawColorFillsLayer:"
    "SaveLayerGolden.FailedSaveLayerPreservesMatrix:"
    "SaveLayerGolden.SingularMatrixDoesNotCrash:"
    "SaveLayerGolden.NearSingularResetMatrixDrawColorFillsLayer:"
    "SaveLayerGolden.NearSingularDrawPaintWithImageFilterFillsLayer:"
    "SoftwareTextGolden.PositionedGlyphs:SoftwareTextGolden.ClipRect:"
    "TextGolden.BlobRunPositions";

}  // namespace

#ifdef SKITY_GOLDEN_GUI
namespace skity {
namespace testing {

::testing::Environment* CreateDiffEnv();

}
}  // namespace skity

#endif

int main(int argc, char* argv[]) {
  using skity::testing::Backend;
  Backend backend = Backend::kMetal;

  for (int i = 1; i + 1 < argc; ++i) {
    if (strcmp(argv[i], "--backend") != 0) {
      continue;
    }
    const char* name = argv[i + 1];
    if (strcmp(name, "gl") == 0) {
      backend = Backend::kGL;
    } else if (strcmp(name, "vulkan") == 0) {
      backend = Backend::kVulkan;
    } else if (strcmp(name, "metal") == 0) {
      backend = Backend::kMetal;
    } else if (strcmp(name, "software") == 0) {
      backend = Backend::kSoftware;
    }
    break;
  }

  const bool software = backend == Backend::kSoftware;
  if (software && std::getenv("GTEST_FILTER") == nullptr) {
    // InitGoogleTest can still override the default with --gtest_filter.
    GTEST_FLAG_SET(filter, kSoftwareGoldenFilter);
  }
  testing::InitGoogleTest(&argc, argv);

  auto* env = skity::testing::GoldenTestEnv::CreateInstance(backend);
  if (env == nullptr) {
    std::cerr << "Failed to create golden test environment. Check that the "
                 "requested backend is enabled in CMake."
              << std::endl;
    return EXIT_FAILURE;
  }

  testing::AddGlobalTestEnvironment(env);

#ifdef SKITY_GOLDEN_GUI
  // GUI needs Metal compute pipeline to generate diff images
  if (!software) {
    testing::AddGlobalTestEnvironment(skity::testing::CreateDiffEnv());
  }
#endif

  return RUN_ALL_TESTS();
}
