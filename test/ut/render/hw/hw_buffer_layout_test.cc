// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <memory>
#include <utility>
#include <vector>

#include "src/gpu/gpu_render_pipeline.hpp"
#include "src/render/hw/draw/geometry/wgsl_blurred_rrect_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_coverage_aa_tile_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_filter_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_path_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_rrect_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_tess_path_fill_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_tess_path_stroke_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_text_geometry.hpp"
#include "src/render/hw/hw_buffer_layout_map.hpp"
#include "src/render/hw/hw_stage_buffer.hpp"
#include "test/ut/gpu/fake_gpu_context.hpp"

namespace skity {
bool operator==(const GPUVertexBufferLayout& a,
                const GPUVertexBufferLayout& b) {
  return a.array_stride == b.array_stride && a.step_mode == b.step_mode &&
         a.attributes == b.attributes;
}

bool operator==(const GPUVertexAttribute& a, const GPUVertexAttribute& b) {
  return a.format == b.format && a.offset == b.offset &&
         a.shader_location == b.shader_location;
}
}  // namespace skity

TEST(HWStageBuffer, OnlyBlitUploadsRequireCopyDst) {
  skity::test::FakeGPUDevice device;
  for (bool mapped : {false, true}) {
    SCOPED_TRACE(mapped);
    auto caps = std::make_unique<skity::GPUCaps>();
    caps->supports_host_visible_buffer = mapped;
    device.InitCaps(std::move(caps));

    skity::HWStageBuffer stage(&device);
    for (auto* buffer : {stage.GetGPUBuffer(), stage.GetGPUIndexBuffer()}) {
      ASSERT_NE(buffer, nullptr);
      EXPECT_EQ((buffer->GetUsage() & skity::GPUBufferUsage::kCopyDst) != 0,
                !mapped);
      EXPECT_EQ(buffer->GetStorageMode(),
                mapped ? skity::GPUBufferStorageMode::kHostVisible
                       : skity::GPUBufferStorageMode::kPrivate);
    }
  }
}

TEST(HWBufferLayoutMap, GetBufferLayout) {
  for (auto type :
       {skity::HWGeometryKeyType::kPath, skity::HWGeometryKeyType::kPathAA,
        skity::HWGeometryKeyType::kTessFill,
        skity::HWGeometryKeyType::kTessStroke, skity::HWGeometryKeyType::kText,
        skity::HWGeometryKeyType::kRRect, skity::HWGeometryKeyType::kClip,
        skity::HWGeometryKeyType::kBlurredRRect,
        skity::HWGeometryKeyType::kFilter,
        skity::HWGeometryKeyType::kCoverageAA}) {
    std::vector<skity::GPUVertexBufferLayout> expected_buffer_layout;
    std::vector<skity::GPUVertexBufferLayout> actual_buffer_layout =
        *skity::HWBufferLayoutMap::GetInstance().GetBufferLayout(type);

    switch (type) {
      case skity::HWGeometryKeyType::kPath:
        expected_buffer_layout = skity::WGSLPathGeometry::GetBufferLayout();
        EXPECT_EQ(expected_buffer_layout, actual_buffer_layout);
        break;
      case skity::HWGeometryKeyType::kPathAA:
        expected_buffer_layout = skity::WGSLPathAAGeometry::GetBufferLayout();
        EXPECT_EQ(expected_buffer_layout, actual_buffer_layout);
        break;
      case skity::HWGeometryKeyType::kTessFill:
        expected_buffer_layout =
            skity::WGSLTessPathFillGeometry::GetBufferLayout();
        EXPECT_EQ(expected_buffer_layout, actual_buffer_layout);
        break;
      case skity::HWGeometryKeyType::kTessStroke:
        expected_buffer_layout =
            skity::WGSLTessPathStrokeGeometry::GetBufferLayout();
        EXPECT_EQ(expected_buffer_layout, actual_buffer_layout);
        break;
      case skity::HWGeometryKeyType::kText:
        expected_buffer_layout = skity::WGSLTextGeometry::GetBufferLayout();
        EXPECT_EQ(expected_buffer_layout, actual_buffer_layout);
        break;
      case skity::HWGeometryKeyType::kRRect:
        expected_buffer_layout = skity::WGSLRRectGeometry::GetBufferLayout();
        EXPECT_EQ(expected_buffer_layout, actual_buffer_layout);
        break;
      case skity::HWGeometryKeyType::kBlurredRRect:
        expected_buffer_layout =
            skity::WGSLBlurredRRectGeometry::GetBufferLayout();
        EXPECT_EQ(expected_buffer_layout, actual_buffer_layout);
        break;
      case skity::HWGeometryKeyType::kClip:
        expected_buffer_layout = skity::WGSLPathGeometry::GetBufferLayout();
        EXPECT_EQ(expected_buffer_layout, actual_buffer_layout);
        break;
      case skity::HWGeometryKeyType::kFilter:
        expected_buffer_layout = skity::WGSLFilterGeometry::GetBufferLayout();
        EXPECT_EQ(expected_buffer_layout, actual_buffer_layout);
        break;
      case skity::HWGeometryKeyType::kCoverageAA:
        expected_buffer_layout =
            skity::WGSLCoverageAATileGeometry::GetBufferLayout();
        EXPECT_EQ(expected_buffer_layout, actual_buffer_layout);
        break;
    }
  }
}
