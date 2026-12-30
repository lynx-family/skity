// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/gpu/gl/gpu_driver_info_gl.hpp"

#include <gtest/gtest.h>

namespace skity {
namespace {

TEST(GLDriverInfoTest, PreservesStringsAndIdentifiesMobileDriver) {
  const auto info =
      GLDriverInfo::FromStrings("Qualcomm", "Adreno (TM) 530", "OpenGL ES 3.2");
  EXPECT_EQ(info.vendor_name, "Qualcomm");
  EXPECT_EQ(info.renderer, "Adreno (TM) 530");
  EXPECT_EQ(info.version, "OpenGL ES 3.2");
  EXPECT_EQ(info.vendor, GLVendor::kQualcomm);
  EXPECT_EQ(info.renderer_family, GLRendererFamily::kAdreno);
  EXPECT_EQ(info.renderer_model, 530);

  const auto unknown = GLDriverInfo::FromStrings("", "", "");
  EXPECT_EQ(unknown.vendor, GLVendor::kUnknown);
  EXPECT_EQ(unknown.renderer_family, GLRendererFamily::kUnknown);
  EXPECT_EQ(unknown.renderer_model, -1);
}

TEST(GLDriverInfoTest, AppliesMobileDriverRules) {
  const struct {
    const char* vendor;
    const char* renderer;
    bool draw_clear;
    bool disable_fetch;
    bool disable_native;
  } cases[] = {
      {"Imagination Technologies", "PowerVR GE8320", true, false, false},
      {"Imagination Technologies", "PowerVR GE8100", true, false, false},
      {"Imagination Technologies", "PowerVR GM9446", true, false, false},
      {"Imagination Technologies", "PowerVR 7XTP-MT4", true, false, false},
      {"Imagination Technologies", "Unknown", false, false, false},
      {"Unknown", "PowerVR GE8320", true, false, false},
      {"ARM", "Mali-G76", false, false, true},
      {"ARM", "Mali-G77", false, false, true},
      {"arm", "mali-g78", false, false, false},
      {"Qualcomm", "Adreno (TM) 399", false, false, false},
      {"Qualcomm", "Adreno (TM) 400", false, false, true},
      {"Qualcomm", "Adreno (TM) 499", false, false, true},
      {"Qualcomm", "Adreno (TM) 500", false, true, true},
      {"Qualcomm", "Adreno (TM) 530", false, true, true},
      {"Qualcomm", "Adreno (TM) 599", false, true, true},
      {"Qualcomm", "Adreno (TM) 600", false, false, false},
      {"Qualcomm", "Adreno (TM) 640", false, false, false},
      {"freedreno", "FD530", false, true, true},
      {"freedreno", "FD640", false, false, false},
      {"QUALCOMM", "ADRENO (TM) 530", false, false, false},
      {"Unknown", "Unknown", false, false, false},
      {"", "", false, false, false},
  };
  for (const auto& test : cases) {
    SCOPED_TRACE(test.vendor);
    SCOPED_TRACE(test.renderer);
    auto workarounds = ResolveGLDriverWorkarounds(
        GLDriverInfo::FromStrings(test.vendor, test.renderer, ""));
    EXPECT_EQ(workarounds.use_draw_for_clear, test.draw_clear);
    EXPECT_EQ(workarounds.disable_framebuffer_fetch, test.disable_fetch);
    EXPECT_EQ(workarounds.disable_native_advanced_blend, test.disable_native);

    for (bool coherent : {false, true}) {
      GPUCaps caps;
      caps.supports_framebuffer_fetch = true;
      caps.supports_native_advanced_blend = true;
      caps.supports_native_advanced_blend_coherent = coherent;
      caps.native_blend_shader_variant = true;
      caps.supports_dual_source_blending = true;
      ApplyGLDriverWorkarounds(workarounds, caps);
      EXPECT_EQ(caps.supports_framebuffer_fetch, !test.disable_fetch);
      EXPECT_EQ(caps.supports_native_advanced_blend, !test.disable_native);
      EXPECT_EQ(caps.supports_native_advanced_blend_coherent,
                coherent && !test.disable_native);
      EXPECT_EQ(caps.native_blend_shader_variant, !test.disable_native);
      EXPECT_TRUE(caps.supports_dual_source_blending);
    }

    GPUCaps unsupported_caps;
    ApplyGLDriverWorkarounds(workarounds, unsupported_caps);
    EXPECT_FALSE(unsupported_caps.supports_framebuffer_fetch);
    EXPECT_FALSE(unsupported_caps.supports_native_advanced_blend);
    EXPECT_FALSE(unsupported_caps.supports_dual_source_blending);
  }
}

TEST(GLDriverInfoTest, RejectsMissingAndInvalidModels) {
  for (const char* renderer :
       {"", "FD", "Adreno (TM) ", "Adreno (TM) -530", "Adreno (TM) +530",
        "FD99999999999999999999", "Other GPU 530", "Other (Adreno 530)"}) {
    SCOPED_TRACE(renderer);
    auto workarounds = ResolveGLDriverWorkarounds(
        GLDriverInfo::FromStrings("Qualcomm", renderer, ""));
    EXPECT_FALSE(workarounds.use_draw_for_clear);
    EXPECT_FALSE(workarounds.disable_framebuffer_fetch);
    EXPECT_FALSE(workarounds.disable_native_advanced_blend);
  }
}

TEST(GLDriverInfoTest, LimitsFramebufferFetchBatchesOnAdreno7xx) {
  const struct {
    const char* renderer;
    uint32_t limit;
  } cases[] = {{"Adreno (TM) 699", 0},
               {"Adreno (TM) 700", 128},
               {"Adreno (TM) 710", 128},
               {"Adreno (TM) 799", 128},
               {"Adreno (TM) 800", 0},
               {"FD730", 128},
               {"FD630", 0},
               {"Mali-G710", 0},
               {"Unknown", 0}};
  for (const auto& test : cases) {
    SCOPED_TRACE(test.renderer);
    auto info = GLDriverInfo::FromStrings("", test.renderer, "");
    EXPECT_EQ(ResolveGLDriverWorkarounds(info).max_fetch_draws_per_flush,
              test.limit);
  }
}

TEST(GLDriverInfoTest, LimitsIndexRetentionToReproducedVirGLVersions) {
  const struct {
    const char* vendor;
    const char* renderer;
    const char* version;
    bool enabled;
  } cases[] = {
      {"Mesa/X.org", "virgl", "OpenGL ES 3.1 Mesa 20.2.3", true},
      {"Mesa/X.org", "virgl", "OpenGL ES 3.1 Mesa 20.2.3 (git-ab4ea04c4e)",
       true},
      {"Mesa/X.org", "virgl", "OpenGL ES 3.2 Mesa 20.2.3", true},
      {"Mesa/X.org", "virgl", "OpenGL ES 3.2 Mesa 20.2.3 (git-c3023f5837)",
       true},
      {"Mesa/X.org", "virgl", "OpenGL ES 3.2 Mesa 20.2.30", false},
      {"Mesa/X.org", "virgl", "OpenGL ES 3.2 Mesa 20.2.3-devel", false},
      {"Mesa/X.org", "virgl", "OpenGL ES 3.1 Mesa 20.2.4", false},
      {"Mesa/X.org", "virgl", "4.5 (Core Profile) Mesa 20.2.3", false},
      {"Mesa/X.org", "llvmpipe", "OpenGL ES 3.2 Mesa 20.2.3", false},
      {"Mesa/X.org", "virgl-unknown", "OpenGL ES 3.2 Mesa 20.2.3", false},
      {"Mesa/X.org", "virgl", "", false},
      {"ARM", "Mali-G72", "OpenGL ES 3.2 Mesa 20.2.3", false},
      {"Unknown", "virgl", "OpenGL ES 3.2 Mesa 20.2.3", false},
      {"", "", "", false},
  };
  for (const auto& test : cases) {
    SCOPED_TRACE(test.vendor);
    SCOPED_TRACE(test.renderer);
    SCOPED_TRACE(test.version);
    const auto workarounds = ResolveGLDriverWorkarounds(
        GLDriverInfo::FromStrings(test.vendor, test.renderer, test.version));
    EXPECT_EQ(workarounds.retain_last_index_buffer, test.enabled);
  }
}

TEST(GLDriverInfoTest, SeparatesUniformBufferOnLegacyIntelD3D11Drivers) {
  const struct {
    const char* vendor;
    const char* renderer;
    bool enabled;
  } cases[] = {
      {"Google Inc. (Intel)",
       "ANGLE (Intel, Intel(R) HD Graphics 4600 Direct3D11 vs_5_0 ps_5_0, "
       "D3D11-20.19.15.5171)",
       true},
      {"Google Inc. (Intel)",
       "ANGLE (Intel, Intel(R) HD Graphics 520 Direct3D11 vs_5_0 ps_5_0, "
       "D3D11-26.20.100.7263)",
       true},
      {"Google Inc. (Intel)",
       "ANGLE (Intel, Intel(R) UHD Graphics 630 Direct3D11 vs_5_0 ps_5_0, "
       "D3D11-27.20.100.8729)",
       false},
      {"Google Inc. (Intel)",
       "ANGLE (Intel, Intel(R) HD Graphics 4600 Direct3D9Ex vs_3_0 ps_3_0, "
       "igdumdim64.dll -20.19.15.5171)",
       false},
      {"Google Inc. (AMD)",
       "ANGLE (AMD, Radeon RX 580 Direct3D11 vs_5_0 ps_5_0, "
       "D3D11-20.19.15.5171)",
       false},
      {"Google Inc. (Intel)",
       "ANGLE (Intel, Intel(R) HD Graphics 4600 Direct3D11 vs_5_0 ps_5_0)",
       false},
      {"Google Inc. (Intel)",
       "ANGLE (Intel, Intel(R) HD Graphics 4600 Direct3D11 vs_5_0 ps_5_0, "
       "D3D11-unknown)",
       false},
      {"Google Inc. (Intel)",
       "ANGLE (Intel, Intel(R) HD Graphics 4600 Direct3D11 vs_5_0 ps_5_0, "
       "D3D11-27)",
       false},
      {"Intel", "Intel(R) UHD Graphics 630", false},
      {"", "", false},
  };
  for (const auto& test : cases) {
    SCOPED_TRACE(test.vendor);
    SCOPED_TRACE(test.renderer);
    const auto workarounds = ResolveGLDriverWorkarounds(
        GLDriverInfo::FromStrings(test.vendor, test.renderer,
                                  "OpenGL ES 3.0.0 (ANGLE 2.1.4)"));
    EXPECT_EQ(workarounds.separate_uniform_buffer, test.enabled);

    GPUCaps caps;
    ApplyGLDriverWorkarounds(workarounds, caps);
    EXPECT_EQ(caps.separate_uniform_buffer, test.enabled);
  }
}

}  // namespace
}  // namespace skity
