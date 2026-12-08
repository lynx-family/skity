// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/filters/hw_blur_filter.hpp"

#include <gtest/gtest.h>
#include <wgsl_cross.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "src/effect/image_filter_base.hpp"
#include "src/render/hw/draw/fragment/wgsl_blur_filter.hpp"
#include "src/render/hw/draw/geometry/wgsl_filter_geometry.hpp"
#include "src/render/hw/draw/hw_wgsl_shader_writer.hpp"
#include "src/render/hw/filters/hw_filters.hpp"
#include "src/render/hw/hw_stage_buffer.hpp"
#include "src/utils/arena_allocator.hpp"
#include "src/utils/vector_cache.hpp"
#include "test/ut/gpu/fake_gpu_context.hpp"

namespace skity {
namespace {

float SampleClampLinearWithDecalX(const std::vector<float>& src, float uv_x) {
  const float tex_w = static_cast<float>(src.size());
  const float coord = uv_x * tex_w;
  const float fx =
      std::clamp(std::min(coord + 0.5f, tex_w + 0.5f - coord), 0.0f, 1.0f);
  const float f = coord - 0.5f;
  const int w_int = static_cast<int>(src.size());
  const int i0 = std::clamp(static_cast<int>(std::floor(f)), 0, w_int - 1);
  const int i1 = std::clamp(static_cast<int>(std::floor(f)) + 1, 0, w_int - 1);
  const float alpha = f - std::floor(f);
  const float linear_val = (1.0f - alpha) * src[i0] + alpha * src[i1];
  return linear_val * fx;
}

std::vector<float> ReferenceDiscrete1DGaussian(const std::vector<float>& src,
                                               float sigma, int pad) {
  const int radius = BlurSigmaToSupportRadius(sigma);
  const int w_in = static_cast<int>(src.size());
  const int w_out = w_in + 2 * pad;
  std::vector<float> weights(static_cast<size_t>(2 * radius + 1), 0.0f);
  if (radius == 0) {
    weights[0] = 1.0f;
  } else {
    const double coeff = 1.0 / (2.0 * sigma * sigma);
    double sum = 0.0;
    for (int i = -radius; i <= radius; ++i) {
      double w = std::exp(-static_cast<double>(i * i) * coeff);
      weights[static_cast<size_t>(i + radius)] = static_cast<float>(w);
      sum += w;
    }
    for (float& w : weights) {
      w = static_cast<float>(w / sum);
    }
  }

  std::vector<float> dst(static_cast<size_t>(w_out), 0.0f);
  for (int x_out = 0; x_out < w_out; ++x_out) {
    const int x_in_center = x_out - pad;
    double accum = 0.0;
    for (int k = -radius; k <= radius; ++k) {
      const int x_src = x_in_center + k;
      if (x_src >= 0 && x_src < w_in) {
        accum += src[static_cast<size_t>(x_src)] *
                 weights[static_cast<size_t>(k + radius)];
      }
    }
    dst[static_cast<size_t>(x_out)] = static_cast<float>(accum);
  }
  return dst;
}

std::shared_ptr<GPUTexture> MakeInputTexture(GPUDevice* device, uint32_t width,
                                             uint32_t height) {
  GPUTextureDescriptor desc{};
  desc.width = width;
  desc.height = height;
  desc.format = GPUTextureFormat::kRGBA8Unorm;
  desc.usage =
      static_cast<GPUTextureUsageMask>(GPUTextureUsage::kTextureBinding) |
      static_cast<GPUTextureUsageMask>(GPUTextureUsage::kRenderAttachment);
  return device->CreateTexture(desc);
}

struct BlurTestFixture {
  test::FakeGPUContext gpu_context;
  ArenaAllocator arena;
  VectorCache<float> vertex_cache;
  VectorCache<uint32_t> index_cache;
  std::unique_ptr<HWStageBuffer> stage_buffer;
  std::unique_ptr<HWStaticBuffer> static_buffer;
  HWDrawContext draw_context{};

  bool Init() {
    if (!gpu_context.Init()) {
      return false;
    }
    auto* device = gpu_context.device();
    if (!device) {
      return false;
    }
    stage_buffer = std::make_unique<HWStageBuffer>(device);
    static_buffer = std::make_unique<HWStaticBuffer>(device);
    draw_context.arena_allocator = &arena;
    draw_context.gpuContext = &gpu_context;
    draw_context.pipelineLib = gpu_context.GetPipelineLib();
    draw_context.stageBuffer = stage_buffer.get();
    draw_context.static_buffer = static_buffer.get();
    draw_context.vertex_vector_cache = &vertex_cache;
    draw_context.index_vector_cache = &index_cache;
    return true;
  }

  HWFilterContext MakeFilterContext(std::shared_ptr<GPUTexture> tex,
                                    const Rect& layer_bounds,
                                    Vec2 scale = {1.f, 1.f}) {
    HWFilterContext ctx{};
    ctx.device = gpu_context.device();
    ctx.gpu_context = &gpu_context;
    ctx.draw_context = &draw_context;
    ctx.source = HWFilterOutput{std::move(tex), layer_bounds, Matrix{}};
    ctx.scale = scale;
    return ctx;
  }
};

}  // namespace

TEST(HWBlurFilterTest, ComputeLinearBlurKernelConservationAndBoundary) {
  for (float sigma : {0.031f, 0.2f, 0.5f, 1.0f, 1.5f, 3.0f, 6.0f, 8.0f, 10.0f,
                      16.0f, 32.0f, 100.0f}) {
    const auto kernel = WGSLBlurFilter::ComputeLinearBlurKernel(sigma);
    const float effective_sigma =
        std::min(sigma, WGSLBlurFilter::kMaxShaderSigma);
    const int expected_support = BlurSigmaToSupportRadius(effective_sigma);
    const int expected_pairs = (expected_support + 1) / 2;
    EXPECT_EQ(kernel.pair_count, expected_pairs) << "sigma=" << sigma;

    double total_weight = kernel.center_weight;
    for (int i = 0; i < kernel.pair_count; ++i) {
      const float pair_w = kernel.pairs[static_cast<size_t>(i)].weight;
      EXPECT_GT(pair_w, 0.0f);
      total_weight += 2.0 * pair_w;
    }
    EXPECT_NEAR(total_weight, 1.0, 1e-4) << "sigma=" << sigma;
  }
}

TEST(HWBlurFilterTest, BilinearDecalConvolutionMatchesDiscreteGaussian) {
  const std::vector<float> input_1 = {1.0f};
  const std::vector<float> input_nonuniform = {
      0.9f, 0.1f, 0.0f, 0.4f, 0.8f, 0.2f, 0.0f, 0.0f, 0.6f, 1.0f,
      0.3f, 0.0f, 0.5f, 0.7f, 0.2f, 0.1f, 0.9f, 0.4f, 0.0f, 0.25f};

  for (const auto& src : {input_1, input_nonuniform}) {
    for (float sigma : {0.2f, 0.5f, 1.0f, 1.5f, 3.0f, 6.0f, 7.5f, 8.0f}) {
      const auto kernel = WGSLBlurFilter::ComputeLinearBlurKernel(sigma);
      const int pad = BlurSigmaToSupportRadius(sigma);
      const auto reference = ReferenceDiscrete1DGaussian(src, sigma, pad);

      const int w_in = static_cast<int>(src.size());
      const int w_out = w_in + 2 * pad;
      const float uv_scale =
          static_cast<float>(w_out) / static_cast<float>(w_in);
      const float uv_offset =
          -static_cast<float>(pad) / static_cast<float>(w_in);
      const float inv_w_in = 1.0f / static_cast<float>(w_in);

      for (int x_out = 0; x_out < w_out; ++x_out) {
        const float v = (static_cast<float>(x_out) + 0.5f) / w_out;
        const float uv_center = uv_scale * v + uv_offset;
        float accum =
            SampleClampLinearWithDecalX(src, uv_center) * kernel.center_weight;
        for (int i = 0; i < kernel.pair_count; ++i) {
          const auto& tap = kernel.pairs[static_cast<size_t>(i)];
          const float uv_delta = tap.offset * inv_w_in;
          accum += SampleClampLinearWithDecalX(src, uv_center + uv_delta) *
                   tap.weight;
          accum += SampleClampLinearWithDecalX(src, uv_center - uv_delta) *
                   tap.weight;
        }
        EXPECT_NEAR(accum, reference[static_cast<size_t>(x_out)], 2e-5f)
            << "w_in=" << w_in << " sigma=" << sigma << " x_out=" << x_out;
      }
    }
  }
}

TEST(HWBlurFilterTest, WGSLBlurShaderCrossCompilesToGlslMslAndSpirv) {
  BlurTestFixture fixture;
  ASSERT_TRUE(fixture.Init());

  auto tex = MakeInputTexture(fixture.gpu_context.device(), 64, 32);
  WGSLBlurFilter fragment(tex, Vec2{1.0f, 0.0f}, 6.0f, Vec2{1.0f, 1.0f},
                          Vec2{0.0f, 0.0f});
  WGSLFilterGeometry geometry(1.0f, 1.0f);
  HWWGSLShaderWriter shader_writer(&geometry, &fragment);

  const std::string wgsl = shader_writer.GenFSSourceWGSL();
  EXPECT_EQ(wgsl.find("inversesqrt"), std::string::npos);
  EXPECT_EQ(wgsl.find("1e-"), std::string::npos);

  auto program = wgx::Program::Parse(wgsl);
  ASSERT_NE(program, nullptr);
  ASSERT_FALSE(program->GetDiagnosis().has_value())
      << program->GetDiagnosis()->message;

  wgx::GlslOptions glsl_opts{};
  glsl_opts.standard = wgx::GlslOptions::Standard::kDesktop;
  glsl_opts.major_version = 3;
  glsl_opts.minor_version = 3;
  auto glsl_res = program->WriteToGlsl("fs_main", glsl_opts);
  EXPECT_TRUE(glsl_res.success);
  EXPECT_FALSE(glsl_res.content.empty());

  wgx::GlslOptions gles_opts{};
  gles_opts.standard = wgx::GlslOptions::Standard::kES;
  gles_opts.major_version = 3;
  gles_opts.minor_version = 0;
  auto gles_res = program->WriteToGlsl("fs_main", gles_opts);
  EXPECT_TRUE(gles_res.success);
  EXPECT_FALSE(gles_res.content.empty());

  auto msl_res = program->WriteToMsl("fs_main", wgx::MslOptions{});
  EXPECT_TRUE(msl_res.success);
  EXPECT_FALSE(msl_res.content.empty());

#if defined(WGX_SPIRV)
  auto spirv_res = program->WriteToSpirv("fs_main", wgx::SpirvOptions{});
  EXPECT_TRUE(spirv_res.success);
  EXPECT_FALSE(spirv_res.spirv.empty());
#endif
}

TEST(HWBlurFilterTest, HWBlurFilterPreparePaddingAndTwoPassDims) {
  BlurTestFixture fixture;
  ASSERT_TRUE(fixture.Init());

  auto tex = MakeInputTexture(fixture.gpu_context.device(), 40, 30);
  const Rect bounds = Rect::MakeLTRB(10.f, 20.f, 50.f, 50.f);

  // Zero / sub-threshold sigma skips blur pass.
  {
    HWBlurFilter filter(0.03f, Vec2{1.f, 0.f}, nullptr);
    auto out =
        filter.Prepare(fixture.MakeFilterContext(tex, bounds, {1.f, 1.f}));
    EXPECT_EQ(out.texture, tex);
    EXPECT_EQ(out.layer_bounds, bounds);
  }

  // Small sigma (0 < sigma <= 0.5) expands by ceil(3 * 0.5) = 2 texels.
  {
    HWBlurFilter filter(0.5f, Vec2{1.f, 0.f}, nullptr);
    auto out =
        filter.Prepare(fixture.MakeFilterContext(tex, bounds, {1.f, 1.f}));
    EXPECT_NE(out.texture, tex);
    EXPECT_EQ(out.texture->GetDescriptor().width, 44u);
    EXPECT_EQ(out.texture->GetDescriptor().height, 30u);
    EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(8.f, 20.f, 52.f, 50.f));
  }

  // Standard 2-pass blur: sigma=(3, 4) -> pad_x=9, pad_y=12.
  {
    auto filter = HWFilters::Blur(3.0f, 4.0f, {1.f, 1.f}, nullptr);
    auto out =
        filter->Prepare(fixture.MakeFilterContext(tex, bounds, {1.f, 1.f}));
    EXPECT_EQ(out.texture->GetDescriptor().width, 58u);
    EXPECT_EQ(out.texture->GetDescriptor().height, 54u);
    EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(1.f, 8.f, 59.f, 62.f));
    EXPECT_EQ(out.restore_filter, FilterMode::kNearest);
  }

  // CTM scale=2 along X doubles physical sigma and layer bounds align via
  // layer_bounds.Width() / input_tex.width (= 0.5 per texel).
  {
    auto scaled_tex = MakeInputTexture(fixture.gpu_context.device(), 80, 30);
    HWBlurFilter filter(3.0f, Vec2{1.f, 0.f}, nullptr);
    auto out = filter.Prepare(
        fixture.MakeFilterContext(scaled_tex, bounds, {2.f, 1.f}));
    // sigma_tex = 3 * 2 = 6 -> support_tex = 18 texels each side.
    EXPECT_EQ(out.texture->GetDescriptor().width, 116u);
    EXPECT_EQ(out.texture->GetDescriptor().height, 30u);
    // 18 texels * (40 / 80) = 9 layer units each side.
    EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(1.f, 20.f, 59.f, 50.f));
  }
}

TEST(HWBlurFilterTest, PerAxisDownsamplingPreservesOrthogonalResolution) {
  BlurTestFixture fixture;
  ASSERT_TRUE(fixture.Init());

  auto tex = MakeInputTexture(fixture.gpu_context.device(), 40, 30);
  const Rect bounds = Rect::MakeLTRB(10.f, 20.f, 50.f, 50.f);

  // Blur(7.5, 0) on 100x30: X downsamples once to 0.5x (100 -> 50,
  // sigma_tex = 3.75, support = 12 -> width = 74, layer_bounds [-24, 124]),
  // while Y stays full resolution (height 30).
  {
    auto full_tex = MakeInputTexture(fixture.gpu_context.device(), 100, 30);
    const Rect full_bounds = Rect::MakeLTRB(0.f, 0.f, 100.f, 30.f);
    auto filter = HWFilters::Blur(7.5f, 0.0f, {1.f, 1.f}, nullptr);
    auto out = filter->Prepare(
        fixture.MakeFilterContext(full_tex, full_bounds, {1.f, 1.f}));
    EXPECT_EQ(out.texture->GetDescriptor().width, 74u);
    EXPECT_EQ(out.texture->GetDescriptor().height, 30u);
    EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(-24.f, 0.f, 124.f, 30.f));
    EXPECT_EQ(out.restore_filter, FilterMode::kLinear);

    auto cmd = fixture.gpu_context.device()->CreateCommandBuffer();
    ASSERT_NE(cmd, nullptr);
    filter->Filter(cmd.get());
    // 1 downsample pass (100->50) + 1 horizontal blur pass = 2.
    EXPECT_EQ(fixture.gpu_context.device()->last_render_pass_count(), 2u);
  }

  // Blur(20, 0): X downsamples to 0.125x (40 -> 20 -> 10 -> 5,
  // sigma_tex = 2.5, support = 8 -> padded by 8 each side to 21), while Y
  // stays full resolution (height 30) and unchanged layer bounds.
  {
    auto filter = HWFilters::Blur(20.0f, 0.0f, {1.f, 1.f}, nullptr);
    auto out =
        filter->Prepare(fixture.MakeFilterContext(tex, bounds, {1.f, 1.f}));
    EXPECT_EQ(out.texture->GetDescriptor().width, 21u);
    EXPECT_EQ(out.texture->GetDescriptor().height, 30u);
    EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(-54.f, 20.f, 114.f, 50.f));
    EXPECT_EQ(out.restore_filter, FilterMode::kLinear);
  }

  // Blur(0, 20): X stays 40px full resolution, Y downsamples to 0.125x
  // (30 -> 15 -> 8 -> 4, sigma_tex = 8/3, support = 8 -> 4 + 2*8 = 20).
  {
    auto filter = HWFilters::Blur(0.0f, 20.0f, {1.f, 1.f}, nullptr);
    auto out =
        filter->Prepare(fixture.MakeFilterContext(tex, bounds, {1.f, 1.f}));
    EXPECT_EQ(out.texture->GetDescriptor().width, 40u);
    EXPECT_EQ(out.texture->GetDescriptor().height, 20u);
    EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(10.f, -40.f, 50.f, 110.f));
  }

  // Blur(20, 1): X downsamples to 0.125x (width 21), while Y stays 1.0x and
  // expands by ceil(3*1) = 3 texels each side (height 36).
  {
    auto filter = HWFilters::Blur(20.0f, 1.0f, {1.f, 1.f}, nullptr);
    auto out =
        filter->Prepare(fixture.MakeFilterContext(tex, bounds, {1.f, 1.f}));
    EXPECT_EQ(out.texture->GetDescriptor().width, 21u);
    EXPECT_EQ(out.texture->GetDescriptor().height, 36u);
    EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(-54.f, 17.f, 114.f, 53.f));
  }

  // Blur(60, 0) on 80x30: X iteratively halves four times
  // (80 -> 40 -> 20 -> 10 -> 5, 0.0625x) then blurs with sigma_tex=3.75
  // (support=12 -> width=29, layer_bounds [-192, 272]), Y stays 30.
  {
    auto wide_tex = MakeInputTexture(fixture.gpu_context.device(), 80, 30);
    const Rect wide_bounds = Rect::MakeLTRB(0.f, 0.f, 80.f, 30.f);
    auto filter = HWFilters::Blur(60.0f, 0.0f, {1.f, 1.f}, nullptr);
    auto out = filter->Prepare(
        fixture.MakeFilterContext(wide_tex, wide_bounds, {1.f, 1.f}));
    EXPECT_EQ(out.texture->GetDescriptor().width, 29u);
    EXPECT_EQ(out.texture->GetDescriptor().height, 30u);
    EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(-192.f, 0.f, 272.f, 30.f));
    EXPECT_EQ(out.restore_filter, FilterMode::kLinear);

    auto cmd = fixture.gpu_context.device()->CreateCommandBuffer();
    ASSERT_NE(cmd, nullptr);
    filter->Filter(cmd.get());
    // 4 downsample passes (80->40, 40->20, 20->10, 10->5) + 1 horizontal blur
    // pass = 5.
    EXPECT_EQ(fixture.gpu_context.device()->last_render_pass_count(), 5u);
  }
}

TEST(HWBlurFilterTest, NarrowAndComposedBlursUseActualTexelDensity) {
  BlurTestFixture fixture;
  ASSERT_TRUE(fixture.Init());

  // 1px-wide input cannot be halved below 1px: texel density remains 1.0, so
  // sigmas up to kMaxShaderSigma (8) expand accurately (12 / 24 texels per
  // side), while wider sigmas on 1px inputs clamp cleanly to kMaxShaderSigma.
  {
    auto narrow_tex = MakeInputTexture(fixture.gpu_context.device(), 1, 30);
    const Rect bounds = Rect::MakeLTRB(10.f, 20.f, 11.f, 50.f);
    {
      auto filter = HWFilters::Blur(4.0f, 0.0f, {1.f, 1.f}, nullptr);
      auto out = filter->Prepare(
          fixture.MakeFilterContext(narrow_tex, bounds, {1.f, 1.f}));
      EXPECT_EQ(out.texture->GetDescriptor().width, 25u);
      EXPECT_EQ(out.texture->GetDescriptor().height, 30u);
      EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(-2.f, 20.f, 23.f, 50.f));
    }
    {
      auto filter = HWFilters::Blur(8.0f, 0.0f, {1.f, 1.f}, nullptr);
      auto out = filter->Prepare(
          fixture.MakeFilterContext(narrow_tex, bounds, {1.f, 1.f}));
      EXPECT_EQ(out.texture->GetDescriptor().width, 49u);
      EXPECT_EQ(out.texture->GetDescriptor().height, 30u);
      EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(-14.f, 20.f, 35.f, 50.f));
    }
    {
      auto filter = HWFilters::Blur(20.0f, 0.0f, {1.f, 1.f}, nullptr);
      auto out = filter->Prepare(
          fixture.MakeFilterContext(narrow_tex, bounds, {1.f, 1.f}));
      EXPECT_EQ(out.texture->GetDescriptor().width, 49u);
      EXPECT_EQ(out.texture->GetDescriptor().height, 30u);
      EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(-14.f, 20.f, 35.f, 50.f));
    }
  }

  // 1px-tall vertical input preserves exact sigma=8 along Y (24px pad).
  {
    auto thin_tex = MakeInputTexture(fixture.gpu_context.device(), 30, 1);
    const Rect bounds = Rect::MakeLTRB(10.f, 20.f, 40.f, 21.f);
    auto filter = HWFilters::Blur(0.0f, 8.0f, {1.f, 1.f}, nullptr);
    auto out = filter->Prepare(
        fixture.MakeFilterContext(thin_tex, bounds, {1.f, 1.f}));
    EXPECT_EQ(out.texture->GetDescriptor().width, 30u);
    EXPECT_EQ(out.texture->GetDescriptor().height, 49u);
    EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(10.f, -4.f, 40.f, 45.f));
  }

  // 3px-wide input halves to ceil(1.5)=2px -> density 2/3, sigma_tex = 4,
  // support_tex = 12, expand = 12 / (2/3) = 18 per side.
  {
    auto odd_tex = MakeInputTexture(fixture.gpu_context.device(), 3, 30);
    const Rect bounds = Rect::MakeLTRB(10.f, 20.f, 13.f, 50.f);
    auto filter = HWFilters::Blur(6.0f, 0.0f, {1.f, 1.f}, nullptr);
    auto out =
        filter->Prepare(fixture.MakeFilterContext(odd_tex, bounds, {1.f, 1.f}));
    EXPECT_EQ(out.texture->GetDescriptor().width, 26u);
    EXPECT_EQ(out.texture->GetDescriptor().height, 30u);
    EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(-8.f, 20.f, 31.f, 50.f));
  }

  // Compose(Blur(16, 0), Blur(16, 0)): inner downsamples to 0.25x (25px) and
  // pads 12 texels each side (49px, layer_bounds [-48, 148]). Outer sees
  // density 0.25 (sigma_tex = 4 <= 4), skips redundant downsampling, and pads
  // another 12 texels (width=73, total expand 96 per side, matching fast
  // bounds).
  {
    auto tex = MakeInputTexture(fixture.gpu_context.device(), 100, 30);
    const Rect bounds = Rect::MakeLTRB(0.f, 0.f, 100.f, 30.f);
    auto inner = HWFilters::Blur(16.0f, 0.0f, {1.f, 1.f}, nullptr);
    auto outer = HWFilters::Blur(16.0f, 0.0f, {1.f, 1.f}, inner);
    auto out =
        outer->Prepare(fixture.MakeFilterContext(tex, bounds, {1.f, 1.f}));
    EXPECT_EQ(out.texture->GetDescriptor().width, 73u);
    EXPECT_EQ(out.texture->GetDescriptor().height, 30u);
    EXPECT_EQ(out.layer_bounds, Rect::MakeLTRB(-96.f, 0.f, 196.f, 30.f));
    EXPECT_EQ(out.restore_filter, FilterMode::kLinear);
  }
}

TEST(HWBlurFilterTest, LargeKernelsFitAfterDownsamplingOrUseInput) {
  BlurTestFixture fixture;
  ASSERT_TRUE(fixture.Init());
  auto* device = fixture.gpu_context.device();
  const Rect bounds = Rect::MakeWH(512, 32);
  auto texture = MakeInputTexture(device, 512, 32);
  const auto context = fixture.MakeFilterContext(texture, bounds);
  {
    auto filter = HWFilters::Blur(128.f, 0.f, {1, 1}, nullptr);
    const auto out = filter->Prepare(context);
    ASSERT_NE(out.texture, texture);
    EXPECT_EQ(out.layer_bounds,
              ImageFilters::Blur(128.f, 0)->ComputeFastBounds(bounds));
  }
  {
    auto filter = HWFilters::Blur(1024.f, 0.f, {1, 1}, nullptr);
    const auto out = filter->Prepare(context);
    ASSERT_NE(out.texture, texture);
    EXPECT_EQ(out.layer_bounds, bounds.MakeOutset(384.f, 0.f));
  }

  const uint32_t max_tex_size = device->GetMaxTextureSize();
  auto max_tex = MakeInputTexture(device, max_tex_size, 32);
  const Rect max_bounds = Rect::MakeWH(static_cast<float>(max_tex_size), 32.f);
  const auto max_context = fixture.MakeFilterContext(max_tex, max_bounds);
  {
    auto filter = HWFilters::Blur(4.f, 0.f, {1, 1}, nullptr);
    ASSERT_TRUE(filter);
    const auto out = filter->Prepare(max_context);
    EXPECT_EQ(out.texture, max_tex);
    EXPECT_EQ(out.layer_bounds, max_bounds);
    auto cmd = device->CreateCommandBuffer();
    filter->Filter(cmd.get());
    EXPECT_EQ(device->last_render_pass_count(), 0u);
  }
  // An oversized X must not suppress the representable Y pass.
  auto mixed = HWFilters::Blur(4.f, 8.f, {1, 1}, nullptr);
  EXPECT_EQ(mixed->Prepare(max_context).layer_bounds,
            max_bounds.MakeOutset(0, 24));
}

}  // namespace skity
