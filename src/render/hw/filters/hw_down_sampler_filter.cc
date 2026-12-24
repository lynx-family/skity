// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/filters/hw_down_sampler_filter.hpp"

#include <algorithm>
#include <cmath>

#include "src/render/hw/draw/fragment/wgsl_image_filter.hpp"
#include "src/render/hw/draw/geometry/wgsl_filter_geometry.hpp"
#include "src/render/hw/draw/step/color_step.hpp"

namespace skity {

namespace {

constexpr float kMaxBlurSigma = 4.f;

uint32_t NextDownsampledLength(float sigma, uint32_t texels,
                               float layer_length) {
  if (texels <= 1) {
    return texels;
  }
  // Effective texels per layer unit on this axis (accounts for CTM/DPR scale,
  // texture size rounding, and any upstream downsampling passes).
  const double texel_density = static_cast<double>(texels) / layer_length;
  if (sigma * texel_density <= kMaxBlurSigma) {
    return texels;
  }
  return (texels + 1u) / 2u;
}

}  // namespace

// With 3-sigma support and bilinear tap merging (R + 1 samples per pixel),
// capping the blur-pass sigma at 4.f keeps the 1D sample count <= 13 while
// keeping downsampled effective sigma in (2.f, 4.f] down to the 1/16th floor.
float CalculateBlurDownsampleScale(double sigma) {
  if (sigma <= kMaxBlurSigma) {
    return 1.0f;
  }
  const double raw_result = kMaxBlurSigma / sigma;
  // Step down by powers of two so the effective blur sigma stays <= 4.f down
  // to the 1/16th scale floor.
  const double exponent = std::max(-4.0, std::floor(std::log2(raw_result)));
  return std::pow(2.0f, static_cast<float>(exponent));
}

HWDownSamplerFilter::HWDownSamplerFilter(std::shared_ptr<HWFilter> input,
                                         Vec2 sigma)
    : HWFilter({std::move(input)}, "HWDownSamplerFilter"), sigma_(sigma) {}

HWFilterOutput HWDownSamplerFilter::Prepare(const HWFilterContext& context) {
  auto draw_context = context.draw_context;
  auto child_output = GetChildOutput(0, context);
  std::shared_ptr<GPUTexture> input_texture = child_output.texture;
  if (!input_texture || child_output.layer_bounds.IsEmpty()) {
    return child_output;
  }

  const uint32_t cur_w = input_texture->GetDescriptor().width;
  const uint32_t cur_h = input_texture->GetDescriptor().height;
  const uint32_t next_w =
      NextDownsampledLength(sigma_.x, cur_w, child_output.layer_bounds.Width());
  const uint32_t next_h = NextDownsampledLength(
      sigma_.y, cur_h, child_output.layer_bounds.Height());
  if (next_w == cur_w && next_h == cur_h) {
    return child_output;
  }

  const Vec2 output_size{static_cast<float>(next_w),
                         static_cast<float>(next_h)};
  auto output_texture = CreateOutputTexture(
      input_texture->GetDescriptor().format, output_size, context);
  if (!output_texture) {
    return child_output;
  }

  SetOutputTexture(output_texture);

  auto cmd = draw_context->arena_allocator->Make<Command>();
  PrepareCMDWGX(draw_context, cmd, input_texture, output_size);
  AddCommand(cmd);

  HWFilterOutput output{output_texture, child_output.layer_bounds};
  output.restore_filter = FilterMode::kLinear;
  return output;
}

void HWDownSamplerFilter::PrepareCMDWGX(
    HWDrawContext* context, Command* cmd,
    const std::shared_ptr<GPUTexture>& input_texture, const Vec2& output_size) {
  auto geometry =
      context->arena_allocator->Make<WGSLFilterGeometry>(1.0f, 1.0f);
  auto fragment =
      context->arena_allocator->Make<WGSLImageFilter>(input_texture);

  ColorStep step{
      geometry,
      fragment,
      CoverageType::kNone,
  };

  HWDrawStepContext step_context{
      context,
      {},
      {},
      0.1f,  // just a little bit bigger than 0
      {
          0,
          0,
          output_size.x,
          output_size.y,
      },
      input_texture->GetDescriptor().format,
      1,
      {},
      context->scale,
  };

  step.GenerateCommand(step_context, cmd, nullptr);
}

}  // namespace skity
