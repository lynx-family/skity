// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/filters/hw_blur_filter.hpp"

#include <algorithm>

#include "src/effect/image_filter_base.hpp"
#include "src/logging.hpp"
#include "src/render/hw/draw/fragment/wgsl_blur_filter.hpp"
#include "src/render/hw/draw/geometry/wgsl_filter_geometry.hpp"
#include "src/render/hw/draw/step/color_step.hpp"

namespace skity {

HWFilterOutput HWBlurFilter::Prepare(const HWFilterContext& context) {
  auto child_output = GetChildOutput(0, context);

  std::shared_ptr<GPUTexture> input_texture = child_output.texture;
  if (!input_texture || child_output.layer_bounds.IsEmpty()) {
    return child_output;
  }
  const auto& descriptor = input_texture->GetDescriptor();
  const Vec2 input_texture_size{descriptor.width, descriptor.height};

  const bool is_x = direction_.x != 0.f;
  const uint32_t child_tex_len = is_x ? descriptor.width : descriptor.height;
  const float child_layer_len = is_x ? child_output.layer_bounds.Width()
                                     : child_output.layer_bounds.Height();
  DEBUG_CHECK(child_tex_len > 0);
  // Effective texels per layer unit on this axis (accounts for CTM/DPR scale,
  // texture size rounding, and any upstream downsampling passes).
  const double texel_density =
      static_cast<double>(child_tex_len) / child_layer_len;
  const float sigma_tex = static_cast<float>(std::min<double>(
      sigma_ * texel_density, WGSLBlurFilter::kMaxShaderSigma));
  if (!(sigma_tex > kMinBlurSigma)) {
    return child_output;
  }

  const int support_tex = BlurSigmaToSupportRadius(sigma_tex);
  if (child_tex_len + 2u * static_cast<uint32_t>(support_tex) >
      context.device->GetMaxTextureSize()) {
    return child_output;
  }

  const float expand = static_cast<float>(support_tex / texel_density);
  const Vec2 layer_pad = direction_ * expand;
  const auto layer_bounds =
      child_output.layer_bounds.MakeOutset(layer_pad.x, layer_pad.y);
  const Vec2 pad_tex = direction_ * static_cast<float>(support_tex);
  const Vec2 output_texture_size = input_texture_size + Vec2{2.0f} * pad_tex;
  auto output_texture =
      CreateOutputTexture(descriptor.format, output_texture_size, context);
  if (!output_texture) {
    return child_output;
  }
  const Vec2 uv_scale = output_texture_size / input_texture_size;
  const Vec2 uv_offset = -pad_tex / input_texture_size;

  SetOutputTexture(output_texture);

  auto cmd = context.draw_context->arena_allocator->Make<Command>();

  PrepareWGXCMD(cmd, context.draw_context, input_texture, output_texture,
                direction_, sigma_tex, uv_scale, uv_offset);

  AddCommand(cmd);

  HWFilterOutput output{output_texture, layer_bounds};
  output.restore_filter = child_output.restore_filter;
  return output;
}

void HWBlurFilter::PrepareWGXCMD(
    Command* cmd, HWDrawContext* context,
    const std::shared_ptr<GPUTexture>& texture,
    const std::shared_ptr<GPUTexture>& output_texture, const Vec2& dir,
    float sigma, Vec2 uv_scale, Vec2 uv_offset) {
  ColorStep step{context->arena_allocator->Make<WGSLFilterGeometry>(1.0f, 1.0f),
                 context->arena_allocator->Make<WGSLBlurFilter>(
                     texture, dir, sigma, uv_scale, uv_offset),
                 CoverageType::kNone};

  HWDrawStepContext step_context{
      context,
      {},
      {},
      0.1f,  // just a little bit bigger than 0
      {
          0,
          0,
          static_cast<float>(output_texture->GetDescriptor().width),
          static_cast<float>(output_texture->GetDescriptor().height),
      },
      output_texture->GetDescriptor().format,
      1,
      {},
      context->scale,
  };

  step.GenerateCommand(step_context, cmd, nullptr);
}

}  // namespace skity
