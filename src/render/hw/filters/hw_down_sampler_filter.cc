// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/filters/hw_down_sampler_filter.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "src/effect/image_filter_base.hpp"
#include "src/render/hw/draw/fragment/wgsl_image_filter.hpp"
#include "src/render/hw/draw/geometry/wgsl_filter_geometry.hpp"
#include "src/render/hw/draw/step/color_step.hpp"
#include "src/render/hw/filters/hw_blur_filter.hpp"

namespace skity {

/** This value was adapted from Skia, see:
 * https://github.com/google/skia/blob/d29cc3fe182f6e8a8539004a6a4ee8251677a6fd/src/gpu/ganesh/GrBlurUtils.cpp#L2561-L2576
 * https://github.com/google/skia/blob/d29cc3fe182f6e8a8539004a6a4ee8251677a6fd/src/gpu/BlurUtils.h#L57
 *
 * With 3-sigma support and bilinear tap merging (R + 1 samples per pixel),
 * capping the blur-pass sigma at 8.f keeps the 1D sample count <= 25 while
 * keeping downsampled effective sigma in (4.f, 8.f] down to the 1/16th floor.
 */
float CalculateBlurDownsampleScale(double sigma) {
  static constexpr float kMaxBlurSigma = 8.f;
  if (sigma <= kMaxBlurSigma) {
    return 1.0f;
  }
  const double raw_result = kMaxBlurSigma / sigma;
  // Step down by powers of two so the effective blur sigma stays <= 8.f down
  // to the 1/16th scale floor.
  const double exponent = std::max(-4.0, std::floor(std::log2(raw_result)));
  return std::pow(2.0f, static_cast<float>(exponent));
}

HWDownSamplerFilter::HWDownSamplerFilter(std::shared_ptr<HWFilter> input,
                                         Vec2 sigma, float min_scale)
    : HWFilter({std::move(input)}, "HWDownSamplerFilter"),
      sigma_(sigma),
      min_scale_(min_scale) {}

HWFilterOutput HWDownSamplerFilter::Prepare(const HWFilterContext& context) {
  auto draw_context = context.draw_context;
  auto child_output = GetChildOutput(0, context);
  std::shared_ptr<GPUTexture> input_texture = child_output.texture;
  if (!input_texture) {
    return child_output;
  }

  const uint32_t cur_w = input_texture->GetDescriptor().width;
  const uint32_t cur_h = input_texture->GetDescriptor().height;
  if (cur_w == 0 || cur_h == 0) {
    return child_output;
  }

  const uint32_t limit = context.device->GetMaxTextureSize();
  auto next_length = [limit, min_scale = min_scale_](float sigma,
                                                     uint32_t texels,
                                                     float layer_length) {
    if (!(layer_length > 0.f)) {
      return texels;
    }
    const double scale = std::max<double>(
        CalculateBlurDownsampleScale(static_cast<double>(sigma) * texels /
                                     layer_length),
        min_scale);
    if (scale >= 1.0) {
      return texels;
    }
    const auto target = static_cast<uint32_t>(std::ceil(texels * scale));
    if (target >= texels) {
      return texels;
    }
    // Keep the original resolution if the following blur would be skipped.
    if (HWBlurFilter::SigmaForTexture(sigma, target, layer_length, limit) <=
        0.f) {
      return texels;
    }
    return std::max(target, (texels + 1u) / 2u);
  };

  const uint32_t next_w =
      next_length(sigma_.x, cur_w, child_output.layer_bounds.Width());
  const uint32_t next_h =
      next_length(sigma_.y, cur_h, child_output.layer_bounds.Height());
  if (next_w >= cur_w && next_h >= cur_h) {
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
