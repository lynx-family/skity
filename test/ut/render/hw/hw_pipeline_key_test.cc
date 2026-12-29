// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/hw_pipeline_key.hpp"

#include <gtest/gtest.h>

#include <vector>

#include "skity/effect/color_filter.hpp"
#include "skity/effect/shader.hpp"
#include "skity/geometry/matrix.hpp"
#include "skity/geometry/rrect.hpp"
#include "skity/graphic/color.hpp"
#include "skity/graphic/path.hpp"
#include "src/effect/gradient_shader.hpp"
#include "src/render/hw/draw/fragment/wgsl_blur_filter.hpp"
#include "src/render/hw/draw/fragment/wgsl_solid_vertex_color.hpp"
#include "src/render/hw/draw/fragment/wgsl_texture_fragment.hpp"
#include "src/render/hw/draw/geometry/wgsl_blurred_rrect_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_filter_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_rrect_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_text_geometry.hpp"
#include "src/render/hw/draw/hw_draw_step.hpp"
#include "src/render/hw/draw/hw_dynamic_path_draw.hpp"
#include "src/render/hw/draw/hw_dynamic_rrect_draw.hpp"
#include "src/render/hw/draw/hw_wgsl_fragment.hpp"
#include "src/render/hw/draw/hw_wgsl_geometry.hpp"
#include "src/render/hw/draw/hw_wgsl_shader_writer.hpp"
#include "src/render/hw/draw/step/color_step.hpp"
#include "src/render/hw/draw/wgx_programmable_blending.hpp"
#include "src/utils/arena_allocator.hpp"

using namespace skity;

TEST(HWPipelineKey, ConvexPath_SolidColor) {
  Path path;
  path.MoveTo(10, 10);
  path.LineTo(100, 100);
  path.LineTo(200, 10);
  path.Close();
  Paint paint;
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = false;
  skity::HWDynamicPathDraw dynamic_path_draw(Matrix{}, path, paint, is_stroke,
                                             use_gpu_tessellation);

  dynamic_path_draw.Prepare(&draw_context);

  const ArrayList<HWDrawStep*, 2>& steps = dynamic_path_draw.GetSteps();
  EXPECT_EQ(steps.size(), 1);
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kPath));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolid));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_Path");
  EXPECT_EQ(steps[0]->GetFragmentName(), "FS_SolidColor");
}

TEST(HWPipelineKey, ConcavePath_SolidColor) {
  Path path;
  path.MoveTo(10, 10);
  path.LineTo(100, 100);
  path.LineTo(200, 10);
  path.LineTo(300, 300);
  path.LineTo(10, 300);
  path.Close();
  Paint paint;
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = false;
  skity::HWDynamicPathDraw dynamic_path_draw(Matrix{}, path, paint, is_stroke,
                                             use_gpu_tessellation);
  dynamic_path_draw.Prepare(&draw_context);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_path_draw.GetSteps();

  EXPECT_EQ(steps.size(), 2);
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kPath));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kStencil));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_Path");
  EXPECT_EQ(steps[0]->GetFragmentName(), "StencilFragmentWGSL");

  EXPECT_EQ(steps[1]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kPath));
  EXPECT_EQ(steps[1]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolid));
  EXPECT_EQ(steps[1]->GetVertexName(), "VS_Path");
  EXPECT_EQ(steps[1]->GetFragmentName(), "FS_SolidColor");
}

TEST(HWPipelineKey, StrokePath_SolidColor) {
  Path path;
  path.MoveTo(10, 10);
  path.LineTo(100, 100);
  path.LineTo(200, 10);
  path.Close();
  Paint paint;
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = true;
  bool use_gpu_tessellation = false;
  skity::HWDynamicPathDraw dynamic_path_draw(Matrix{}, path, paint, is_stroke,
                                             use_gpu_tessellation);
  draw_context.total_clip_depth = 2;
  dynamic_path_draw.SetClipDepth(1);
  EXPECT_EQ(dynamic_path_draw.Prepare(&draw_context),
            kDrawStateDepth | kDrawStateStencil);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_path_draw.GetSteps();

  ASSERT_EQ(steps.size(), 1);
  EXPECT_TRUE(steps[0]->RequireDepth());
  EXPECT_FALSE(steps[0]->RequireStencil());
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kPath));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolid));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_Path");
  EXPECT_EQ(steps[0]->GetFragmentName(), "FS_SolidColor");
}

TEST(HWPipelineKey, ConvexPath_SolidColor_AA) {
  Path path;
  path.MoveTo(10, 10);
  path.LineTo(100, 100);
  path.LineTo(200, 10);
  path.Close();
  Paint paint;
  paint.SetAntiAlias(true);
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = false;
  skity::HWDynamicPathDraw dynamic_path_draw(Matrix{}, path, paint, is_stroke,
                                             use_gpu_tessellation);
  dynamic_path_draw.Prepare(&draw_context);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_path_draw.GetSteps();

  EXPECT_EQ(steps.size(), 3);
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kPath));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kStencil));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_Path");
  EXPECT_EQ(steps[0]->GetFragmentName(), "StencilFragmentWGSL");

  EXPECT_EQ(steps[1]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kPathAA));
  EXPECT_EQ(steps[1]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolid,
                                HWGeometryFSKeyType::kPathAA));
  EXPECT_EQ(steps[1]->GetVertexName(), "VS_PathAA");
  EXPECT_EQ(steps[1]->GetFragmentName(), "FS_SolidColor_AA");

  EXPECT_EQ(steps[2]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kPath));
  EXPECT_EQ(steps[2]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolid));
  EXPECT_EQ(steps[2]->GetVertexName(), "VS_Path");
  EXPECT_EQ(steps[2]->GetFragmentName(), "FS_SolidColor");
}

TEST(HWPipelineKey, ConcavePath_SolidColor_AA) {
  Path path;
  path.MoveTo(10, 10);
  path.LineTo(100, 100);
  path.LineTo(200, 10);
  path.LineTo(300, 300);
  path.LineTo(10, 300);
  path.Close();
  Paint paint;
  paint.SetAntiAlias(true);
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = false;
  skity::HWDynamicPathDraw dynamic_path_draw(Matrix{}, path, paint, is_stroke,
                                             use_gpu_tessellation);
  dynamic_path_draw.Prepare(&draw_context);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_path_draw.GetSteps();

  EXPECT_EQ(steps.size(), 3);
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kPath));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kStencil));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_Path");
  EXPECT_EQ(steps[0]->GetFragmentName(), "StencilFragmentWGSL");

  EXPECT_EQ(steps[1]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kPathAA));
  EXPECT_EQ(steps[1]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolid,
                                HWGeometryFSKeyType::kPathAA));
  EXPECT_EQ(steps[1]->GetVertexName(), "VS_PathAA");
  EXPECT_EQ(steps[1]->GetFragmentName(), "FS_SolidColor_AA");

  EXPECT_EQ(steps[2]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kPath));
  EXPECT_EQ(steps[2]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolid));
  EXPECT_EQ(steps[2]->GetVertexName(), "VS_Path");
  EXPECT_EQ(steps[2]->GetFragmentName(), "FS_SolidColor");
}

TEST(HWPipelineKey, ConvexPath_SolidColor_GPUTess) {
  Path path;
  path.MoveTo(10, 10);
  path.LineTo(100, 100);
  path.LineTo(200, 10);
  path.Close();
  Paint paint;
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = true;
  skity::HWDynamicPathDraw dynamic_path_draw(Matrix{}, path, paint, is_stroke,
                                             use_gpu_tessellation);
  dynamic_path_draw.Prepare(&draw_context);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_path_draw.GetSteps();
  EXPECT_EQ(steps.size(), 1);
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kTessFill));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolid));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_TessPathFill");
  EXPECT_EQ(steps[0]->GetFragmentName(), "FS_SolidColor");
}

TEST(HWPipelineKey, ConcavePath_SolidColor_GPUTess) {
  Path path;
  path.MoveTo(10, 10);
  path.LineTo(100, 100);
  path.LineTo(200, 10);
  path.LineTo(300, 300);
  path.LineTo(10, 300);
  path.Close();
  Paint paint;
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = true;
  skity::HWDynamicPathDraw dynamic_path_draw(Matrix{}, path, paint, is_stroke,
                                             use_gpu_tessellation);
  dynamic_path_draw.Prepare(&draw_context);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_path_draw.GetSteps();

  EXPECT_EQ(steps.size(), 2);
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kTessFill));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kStencil));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_TessPathFill");
  EXPECT_EQ(steps[0]->GetFragmentName(), "StencilFragmentWGSL");

  EXPECT_EQ(steps[1]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kTessFill));
  EXPECT_EQ(steps[1]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolid));
  EXPECT_EQ(steps[1]->GetVertexName(), "VS_TessPathFill");
  EXPECT_EQ(steps[1]->GetFragmentName(), "FS_SolidColor");
}

TEST(HWPipelineKey, StrokePath_SolidColor_GPUTess) {
  Path path;
  path.MoveTo(10, 10);
  path.LineTo(100, 100);
  path.LineTo(200, 10);
  path.Close();
  Paint paint;
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = true;
  bool use_gpu_tessellation = true;
  skity::HWDynamicPathDraw dynamic_path_draw(Matrix{}, path, paint, is_stroke,
                                             use_gpu_tessellation);
  draw_context.total_clip_depth = 2;
  dynamic_path_draw.SetClipDepth(1);
  EXPECT_EQ(dynamic_path_draw.Prepare(&draw_context),
            kDrawStateDepth | kDrawStateStencil);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_path_draw.GetSteps();

  ASSERT_EQ(steps.size(), 1);
  EXPECT_TRUE(steps[0]->RequireDepth());
  EXPECT_FALSE(steps[0]->RequireStencil());
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kTessStroke));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolid));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_TessPathStroke");
  EXPECT_EQ(steps[0]->GetFragmentName(), "FS_SolidColor");
}

TEST(HWPipelineKey, StrokeAlwaysUsesDepth) {
  struct Case {
    uint32_t total_depth;
    uint32_t draw_depth;
    bool perspective;
  };
  const Case cases[] = {
      {(1u << 20) - 1, 1, false},
      {1u << 20, (1u << 20) - 1, false},
      {8, 0, false},
      {8, 1, true},
  };
  for (bool gpu_tessellation : {false, true}) {
    for (const auto& test : cases) {
      SCOPED_TRACE(::testing::Message() << "gpu=" << gpu_tessellation
                                        << " total=" << test.total_depth
                                        << " depth=" << test.draw_depth
                                        << " perspective=" << test.perspective);
      ArenaAllocator arena;
      HWDrawContext context;
      context.arena_allocator = &arena;
      context.total_clip_depth = test.total_depth;
      Paint paint;
      Path path;
      path.MoveTo(0, 0);
      path.LineTo(16, 16);
      Matrix transform;
      if (test.perspective) {
        transform.SetPersp0(0.001f);
      }
      HWDynamicPathDraw draw(transform, path, paint, true, gpu_tessellation);
      draw.SetClipDepth(test.draw_depth);
      EXPECT_EQ(draw.Prepare(&context), kDrawStateDepth | kDrawStateStencil);
      ASSERT_EQ(draw.GetSteps().size(), 1u);
      EXPECT_TRUE(draw.GetSteps()[0]->RequireDepth());
      EXPECT_FALSE(draw.GetSteps()[0]->RequireStencil());
    }
  }
}

// Gradient
TEST(HWPipelineKey, GradientLinear2OffsetFastColorFast) {
  Path path;
  path.MoveTo(10, 10);
  path.LineTo(100, 100);
  path.LineTo(200, 10);
  path.Close();

  Point pts[2]{
      {10.f, 10.f, 0.f, 1.f},
      {100.f, 100.f, 0.f, 1.f},
  };
  Vec4 colors[2]{
      {0, 0, 0, 1},
      {1, 1, 1, 1},
  };
  auto linear_gradient = Shader::MakeLinear(pts, colors, nullptr, 2);
  Paint paint;
  paint.SetShader(linear_gradient);

  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = true;
  skity::HWDynamicPathDraw dynamic_path_draw(Matrix{}, path, paint, is_stroke,
                                             use_gpu_tessellation);
  dynamic_path_draw.Prepare(&draw_context);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_path_draw.GetSteps();
  EXPECT_EQ(steps.size(), 1);
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kTessFill,
                                HWFragmentKeyType::kGradient));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(
                MakeMainKey(HWFragmentKeyType::kGradient, 0b11001001)));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_TessPathFill_Gradient");
  EXPECT_EQ(steps[0]->GetFragmentName(),
            "FS_GradientLinear2OffsetFastColorFast");
}

TEST(HWPipelineKey, GradientLinear4OffsetFastColorFast) {
  Path path;
  path.MoveTo(10, 10);
  path.LineTo(100, 100);
  path.LineTo(200, 10);
  path.Close();

  Point pts[2]{
      {10.f, 10.f, 0.f, 1.f},
      {100.f, 100.f, 0.f, 1.f},
  };
  Vec4 colors[3]{
      {0, 0, 0, 1},
      {1, 1, 1, 1},
      {1, 1, 1, 1},

  };
  auto linear_gradient = Shader::MakeLinear(pts, colors, nullptr, 3);
  Paint paint;
  paint.SetShader(linear_gradient);

  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = true;
  skity::HWDynamicPathDraw dynamic_path_draw(Matrix{}, path, paint, is_stroke,
                                             use_gpu_tessellation);
  dynamic_path_draw.Prepare(&draw_context);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_path_draw.GetSteps();
  EXPECT_EQ(steps.size(), 1);
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kTessFill,
                                HWFragmentKeyType::kGradient));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(
                MakeMainKey(HWFragmentKeyType::kGradient, 0b01010001)));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_TessPathFill_Gradient");
  EXPECT_EQ(steps[0]->GetFragmentName(), "FS_GradientLinear4OffsetFast");
}

TEST(HWPipelineKey, GradientRadial16) {
  Path path;
  path.MoveTo(10, 10);
  path.LineTo(100, 100);
  path.LineTo(200, 10);
  path.Close();

  Vec4 colors[11]{
      {0, 0, 0, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}, {0, 0, 0, 1},
      {1, 1, 1, 1}, {1, 1, 1, 1}, {0, 0, 0, 1}, {1, 1, 1, 1},
      {1, 1, 1, 1}, {0, 0, 0, 1}, {1, 1, 1, 1},

  };
  float pos[11]{0, 0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 1.0};
  auto radial_gradient =
      Shader::MakeRadial(Vec4{100, 100, 0, 1}, 50, colors, pos, 11);
  Paint paint;
  paint.SetShader(radial_gradient);

  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = true;
  skity::HWDynamicPathDraw dynamic_path_draw(Matrix{}, path, paint, is_stroke,
                                             use_gpu_tessellation);
  dynamic_path_draw.Prepare(&draw_context);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_path_draw.GetSteps();
  EXPECT_EQ(steps.size(), 1);
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kTessFill,
                                HWFragmentKeyType::kGradient));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(
                MakeMainKey(HWFragmentKeyType::kGradient, 0b00100010)));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_TessPathFill_Gradient");
  EXPECT_EQ(steps[0]->GetFragmentName(), "FS_GradientRadial16");
}

TEST(HWPipelineKey, RRect_SolidVertexColor) {
  RRect rrect;
  Paint paint;
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = true;
  skity::HWDynamicRRectDraw dynamic_rrect_draw(Matrix{}, rrect, paint,
                                               Vec2{1.f, 1.f}, nullptr);
  dynamic_rrect_draw.Prepare(&draw_context);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_rrect_draw.GetSteps();
  EXPECT_EQ(steps.size(), 1);
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kRRect,
                                HWFragmentKeyType::kSolidVertex));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolidVertex,
                                HWGeometryFSKeyType::kRRect));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_RRect_SolidVertexColor");
  EXPECT_EQ(steps[0]->GetFragmentName(), "FS_SolidVertexColor_RRect");
}

TEST(HWPipelineKey, RRect_SolidVertex_LinearToSRGBGammaFilter) {
  RRect rrect;
  Paint paint;
  paint.SetColorFilter(ColorFilters::LinearToSRGBGamma());
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = true;
  skity::HWDynamicRRectDraw dynamic_rrect_draw(Matrix{}, rrect, paint,
                                               Vec2{1.f, 1.f}, nullptr);

  dynamic_rrect_draw.Prepare(&draw_context);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_rrect_draw.GetSteps();
  EXPECT_EQ(steps.size(), 1);

  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kRRect,
                                HWFragmentKeyType::kSolidVertex));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolidVertex,
                                HWGeometryFSKeyType::kRRect,
                                HWColorFilterKeyType::kLinearToSRGBGamma));

  EXPECT_EQ(steps[0]->GetVertexName(), "VS_RRect_SolidVertexColor");
  EXPECT_EQ(steps[0]->GetFragmentName(),
            "FS_SolidVertexColor_RRect_LinearToSRGBGammaFilter");
}

TEST(HWPipelineKey, RRect_SolidVertex_BlendSrcATop) {
  RRect rrect;
  Paint paint;
  paint.SetColorFilter(ColorFilters::Blend(0xFF00FF00, BlendMode::kSrcATop));
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = true;
  skity::HWDynamicRRectDraw dynamic_rrect_draw(Matrix{}, rrect, paint,
                                               Vec2{1.f, 1.f}, nullptr);

  dynamic_rrect_draw.Prepare(&draw_context);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_rrect_draw.GetSteps();
  EXPECT_EQ(steps.size(), 1);
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kRRect,
                                HWFragmentKeyType::kSolidVertex));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolidVertex,
                                HWGeometryFSKeyType::kRRect,
                                HWColorFilterKeyType::kSrcATop));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_RRect_SolidVertexColor");
  EXPECT_EQ(steps[0]->GetFragmentName(),
            "FS_SolidVertexColor_RRect_BlendSrcATopFilter");
}

TEST(HWPipelineKey, RRect_SolidVertex_Compose) {
  RRect rrect;
  Paint paint;
  paint.SetColorFilter(ColorFilters::Compose(
      ColorFilters::Blend(0xFF00FF00, BlendMode::kSrcATop),
      ColorFilters::Blend(0xFFFF0000, BlendMode::kSrcIn)));
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  bool is_stroke = false;
  bool use_gpu_tessellation = true;
  skity::HWDynamicRRectDraw dynamic_rrect_draw(Matrix{}, rrect, paint,
                                               Vec2{1.f, 1.f}, nullptr);

  dynamic_rrect_draw.Prepare(&draw_context);
  const ArrayList<HWDrawStep*, 2>& steps = dynamic_rrect_draw.GetSteps();
  EXPECT_EQ(steps.size(), 1);
  EXPECT_EQ(steps[0]->GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kRRect,
                                HWFragmentKeyType::kSolidVertex));
  EXPECT_EQ(steps[0]->GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolidVertex,
                                HWGeometryFSKeyType::kRRect,
                                HWColorFilterKeyType::kCompose));
  EXPECT_EQ(steps[0]->GetVertexName(), "VS_RRect_SolidVertexColor");
  EXPECT_EQ(steps[0]->GetFragmentName(),
            "FS_SolidVertexColor_RRect_ComposeFilter_BlendSrcInFilter_"
            "BlendSrcATopFilter");
  auto pipeline_key =
      steps[0]->GetPipelineKey(dynamic_rrect_draw.GetBlendPlan());
  ASSERT_TRUE(pipeline_key.compose_keys.has_value());
  EXPECT_EQ(pipeline_key.compose_keys.value().size(), 2);
  EXPECT_EQ(pipeline_key.compose_keys.value()[0], HWColorFilterKeyType::kSrcIn);
  EXPECT_EQ(pipeline_key.compose_keys.value()[1],
            HWColorFilterKeyType::kSrcATop);
  HWPipelineKey expected_pipeline_key;
  expected_pipeline_key.base_key =
      MakePipelineBaseKey(MakeFunctionBaseKey(HWGeometryKeyType::kRRect,
                                              HWFragmentKeyType::kSolidVertex),
                          MakeFunctionBaseKey(HWFragmentKeyType::kSolidVertex,
                                              HWGeometryFSKeyType::kRRect,
                                              HWColorFilterKeyType::kCompose));
  expected_pipeline_key.compose_keys = {HWColorFilterKeyType::kSrcIn,
                                        HWColorFilterKeyType::kSrcATop};
  expected_pipeline_key.primary_blend_output = HWBlendOutput::kSource;
  EXPECT_EQ(pipeline_key, expected_pipeline_key);
  HWPipelineKeyHash pipeline_key_hash;
  EXPECT_EQ(pipeline_key_hash(pipeline_key),
            pipeline_key_hash(expected_pipeline_key));
}

TEST(HWPipelineKey, StencilStepIgnoresColorBlendOutputs) {
  Path path;
  path.MoveTo(10, 10);
  path.LineTo(100, 100);
  path.LineTo(200, 10);
  path.LineTo(300, 300);
  path.LineTo(10, 300);
  path.Close();
  Paint paint;
  ArenaAllocator arena_allocator;
  HWDrawContext draw_context;
  draw_context.arena_allocator = &arena_allocator;
  HWDynamicPathDraw draw(Matrix{}, path, paint, false, false);
  draw.Prepare(&draw_context);

  const auto& steps = draw.GetSteps();
  ASSERT_EQ(steps.size(), 2u);
  HWBlendPlan dual_source_plan;
  dual_source_plan.formula.primary_output = HWBlendOutput::kSourceTimesCoverage;
  dual_source_plan.formula.secondary_output = HWBlendOutput::kCoverage;

  const auto key = steps[0]->GetPipelineKey(dual_source_plan);
  EXPECT_EQ(key.primary_blend_output, HWBlendOutput::kSource);
  EXPECT_EQ(key.secondary_blend_output, HWBlendOutput::kNone);
}

TEST(HWPipelineKey, ProgrammableBlendingHash) {
  HWPipelineKey key1;
  key1.base_key = 1;
  key1.programmable_blending =
      skity::WGXProgrammableBlending::Make(
          skity::BlendMode::kOverlay, skity::DstReadStrategy::kFramebufferFetch)
          ->GetProgrammableBlendingKey();

  HWPipelineKey key2;
  key2.base_key = 1;
  key2.programmable_blending =
      skity::WGXProgrammableBlending::Make(
          skity::BlendMode::kOverlay, skity::DstReadStrategy::kFramebufferFetch)
          ->GetProgrammableBlendingKey();

  HWPipelineKey key3;
  key3.base_key = 1;
  key3.programmable_blending = skity::WGXProgrammableBlending::Make(
                                   skity::BlendMode::kColorDodge,
                                   skity::DstReadStrategy::kFramebufferFetch)
                                   ->GetProgrammableBlendingKey();

  HWPipelineKeyHash hasher;
  EXPECT_EQ(hasher(key1), hasher(key2));
  EXPECT_NE(hasher(key1), hasher(key3));
}

TEST(HWPipelineKey, ProgrammableBlendingKeyIncludesDstReadStrategy) {
  auto framebuffer_fetch = skity::WGXProgrammableBlending::Make(
      skity::BlendMode::kOverlay, skity::DstReadStrategy::kFramebufferFetch);
  auto texture_copy = skity::WGXProgrammableBlending::Make(
      skity::BlendMode::kOverlay, skity::DstReadStrategy::kTextureCopy);
  auto texture_copy_hard_light = skity::WGXProgrammableBlending::Make(
      skity::BlendMode::kHardLight, skity::DstReadStrategy::kTextureCopy);

  ASSERT_NE(framebuffer_fetch, nullptr);
  ASSERT_NE(texture_copy, nullptr);
  ASSERT_NE(texture_copy_hard_light, nullptr);

  EXPECT_NE(framebuffer_fetch->GetProgrammableBlendingKey(),
            texture_copy->GetProgrammableBlendingKey());
  EXPECT_NE(texture_copy->GetProgrammableBlendingKey(),
            texture_copy_hard_light->GetProgrammableBlendingKey());
}

// The kNativeAdvancedBlendKey sentinel marks the GL native-blend shader
// variant (SetUsesNativeAdvancedBlend is only set when
// caps.native_blend_shader_variant is true, i.e. GL). These tests lock down
// the pipeline-cache identity invariants of the sentinel so GL native draws
// never collide with other paths at the cache-key level.

TEST(HWPipelineKey, NativeAdvancedBlendKeyDiffersFromOrdinary) {
  // The sentinel must not collide with the ordinary-blend key
  // (programmable_blending == 0), or GL native draws would reuse a
  // plain-blend shader.
  HWPipelineKey native_key;
  native_key.base_key = 1;
  native_key.programmable_blending = kNativeAdvancedBlendKey;

  HWPipelineKey ordinary_key;
  ordinary_key.base_key = 1;  // programmable_blending defaults to 0

  EXPECT_NE(native_key, ordinary_key);
}

TEST(HWPipelineKey, NativeAdvancedBlendKeyDiffersFromShaderBlending) {
  // The sentinel must also stay distinct from a packed shader-blending key
  // (framebuffer-fetch / texture-copy packs mode | strategy<<8 into the low
  // bits); the top-bit sentinel never overlaps that range.
  HWPipelineKey native_key;
  native_key.base_key = 1;
  native_key.programmable_blending = kNativeAdvancedBlendKey;

  HWPipelineKey shader_key;
  shader_key.base_key = 1;
  shader_key.programmable_blending =
      skity::WGXProgrammableBlending::Make(
          skity::BlendMode::kOverlay, skity::DstReadStrategy::kFramebufferFetch)
          ->GetProgrammableBlendingKey();

  EXPECT_NE(native_key, shader_key);
}

TEST(HWPipelineKey, NativeAdvancedBlendKeyHashIsStable) {
  // Two identical sentinel keys must compare equal and hash identically.
  //
  // Note: the Vulkan native path deliberately does NOT set the sentinel
  // (caps.native_blend_shader_variant is false on Vulkan), so its
  // programmable_blending stays 0 and it shares the pipeline key with ordinary
  // blends. That cache-sharing invariant is enforced by the draw layer (which
  // gates SetUsesNativeAdvancedBlend on the caps flag), not by the key type,
  // so it cannot be asserted at this layer.
  HWPipelineKey a;
  a.base_key = 1;
  a.programmable_blending = kNativeAdvancedBlendKey;

  HWPipelineKey b;
  b.base_key = 1;
  b.programmable_blending = kNativeAdvancedBlendKey;

  EXPECT_EQ(a, b);
  HWPipelineKeyHash hasher;
  EXPECT_EQ(hasher(a), hasher(b));
}

TEST(HWPipelineKey, Text) {
  WGSLSolidVertexColor fragment;
  const std::pair<TextAtlasEffect, HWGeometryFSKeyType::Value> effects[] = {
      {TextAtlasEffect::kA8Coverage, HWGeometryFSKeyType::kTextA8},
      {TextAtlasEffect::kSDFCoverage, HWGeometryFSKeyType::kTextSDF},
      {TextAtlasEffect::kColor, HWGeometryFSKeyType::kTextColor},
      {TextAtlasEffect::kColorSwizzleRB,
       HWGeometryFSKeyType::kTextColorSwizzleRB},
  };

  for (const auto& [effect, fs_key] : effects) {
    TextGeometryData data;
    data.effect = effect;
    data.used_texture_mask = 0b1111;
    WGSLTextGeometry geometry(data);
    ColorStep step(&geometry, &fragment, CoverageType::kNone);
    EXPECT_EQ(geometry.GetMainKey(), HWGeometryKeyType::kText);
    EXPECT_EQ(geometry.GetShaderName(), "Text");
    EXPECT_EQ(step.GetVertexKey(),
              MakeFunctionBaseKey(HWGeometryKeyType::kText,
                                  HWFragmentKeyType::kSolidVertex));
    EXPECT_EQ(step.GetFragmentKey(),
              MakeFunctionBaseKey(HWFragmentKeyType::kSolidVertex, fs_key));
  }
}

TEST(HWPipelineKey, TextSharesKeysAcrossSinglePages) {
  WGSLSolidVertexColor fragment;
  auto key = [&](uint8_t mask, bool mapped) {
    TextGeometryData data;
    data.used_texture_mask = mask;
    if (mapped) {
      data.layer_to_local = Matrix{};
    }
    WGSLTextGeometry geometry(data);
    return HWWGSLShaderWriter(&geometry, &fragment).GetPipelineKey();
  };
  for (bool mapped : {false, true}) {
    const auto single = key(1, mapped);
    const auto multi = key(0b1111, mapped);
    EXPECT_EQ(single.GetVertexBaseKey(), multi.GetVertexBaseKey());
    EXPECT_NE(single.GetFragmentBaseKey(), multi.GetFragmentBaseKey());
    for (uint8_t mask = 1; mask <= 0b1111; ++mask) {
      const bool one_page = mask == 1 || mask == 2 || mask == 4 || mask == 8;
      EXPECT_EQ(key(mask, mapped), one_page ? single : multi)
          << static_cast<int>(mask);
    }
  }
  EXPECT_NE(key(1, false).GetVertexBaseKey(), key(1, true).GetVertexBaseKey());
  EXPECT_EQ(key(1, false).GetFragmentBaseKey(),
            key(1, true).GetFragmentBaseKey());
}

TEST(HWPipelineKey, TextLayerToLocalUsesDistinctVertexKey) {
  WGSLSolidVertexColor fragment;
  TextGeometryData direct_data;
  TextGeometryData mapped_data;
  mapped_data.layer_to_local = Matrix{};
  WGSLTextGeometry direct(direct_data);
  WGSLTextGeometry mapped(mapped_data);
  ColorStep direct_step(&direct, &fragment, CoverageType::kNone);
  ColorStep mapped_step(&mapped, &fragment, CoverageType::kNone);

  EXPECT_EQ(direct.GetMainKey(), HWGeometryKeyType::kText);
  EXPECT_EQ(mapped.GetMainKey(), MakeMainKey(HWGeometryKeyType::kText, 1));
  EXPECT_NE(direct_step.GetVertexKey(), mapped_step.GetVertexKey());
  EXPECT_EQ(direct_step.GetFragmentKey(), mapped_step.GetFragmentKey());
}

TEST(HWPipelineKey, BlurFilter) {
  auto geometry = WGSLFilterGeometry(1.0f, 1.0f);
  auto fragment = WGSLBlurFilter({}, {}, 0.0f, {}, {});
  auto step = ColorStep(&geometry, &fragment, CoverageType::kNone);

  EXPECT_EQ(step.GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kFilter));
  EXPECT_EQ(step.GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kBlur));
  EXPECT_EQ(step.GetVertexName(), "CommonFilterVertexWGSL");
  EXPECT_EQ(step.GetFragmentName(), "BlurFragmentWGSL");
}

TEST(HWPipelineKey, Texture) {
  const WGSLRRectGeometry::Instance first_instance{};
  const std::vector<WGSLRRectGeometry::Instance> additional_instances;
  auto geometry = WGSLRRectGeometry(first_instance, additional_instances);
  std::shared_ptr<skity::Pixmap> pixmap = std::make_shared<skity::Pixmap>(
      500, 500, skity::AlphaType::kUnpremul_AlphaType, skity::ColorType::kRGBA);
  auto image = skity::Image::MakeImage(pixmap);
  auto shader = std::make_shared<skity::PixmapShader>(
      image, skity::SamplingOptions{}, skity::TileMode::kClamp,
      skity::TileMode::kClamp, skity::Matrix{});
  skity::WGSLTextureFragment fragment{shader,          nullptr, nullptr, 1.0f,
                                      skity::Matrix{}, 500,     500};
  auto step = ColorStep(&geometry, &fragment, CoverageType::kNone);

  EXPECT_EQ(step.GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kRRect,
                                HWFragmentKeyType::kTexture));
  EXPECT_EQ(step.GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kTexture,
                                HWGeometryFSKeyType::kRRect));
  EXPECT_EQ(step.GetVertexName(), "VS_RRect_Texture");
  EXPECT_EQ(step.GetFragmentName(), "FS_Texture_RRect");
}

TEST(HWPipelineKey, BlurredRRect_SolidColor) {
  WGSLBlurredRRectGeometry::Instance instance{};
  std::vector<WGSLBlurredRRectGeometry::Instance> additional_instances;
  WGSLBlurredRRectGeometry geometry(instance, additional_instances);
  WGSLSolidVertexColor fragment{};
  ColorStep step(&geometry, &fragment, CoverageType::kNone);

  EXPECT_EQ(step.GetVertexKey(),
            MakeFunctionBaseKey(HWGeometryKeyType::kBlurredRRect,
                                HWFragmentKeyType::kSolidVertex));
  EXPECT_EQ(step.GetFragmentKey(),
            MakeFunctionBaseKey(HWFragmentKeyType::kSolidVertex,
                                HWGeometryFSKeyType::kBlurredRRect));
  EXPECT_EQ(step.GetVertexName(), "VS_BlurredRRect_SolidVertexColor");
  EXPECT_EQ(step.GetFragmentName(), "FS_SolidVertexColor_BlurredRRect");
}
