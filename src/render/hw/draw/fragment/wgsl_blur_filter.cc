// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/draw/fragment/wgsl_blur_filter.hpp"

#include <wgsl_cross.h>

#include <algorithm>
#include <array>
#include <cmath>

#include "src/effect/image_filter_base.hpp"
#include "src/gpu/gpu_context_impl.hpp"
#include "src/gpu/gpu_render_pass.hpp"
#include "src/gpu/gpu_sampler.hpp"
#include "src/logging.hpp"
#include "src/render/hw/draw/wgx_utils.hpp"
#include "src/render/hw/hw_draw.hpp"
#include "src/tracing.hpp"

namespace skity {

namespace {

WGSLBlurFilter::LinearTap MakeLinearTap(float wa, float wb, int base_idx) {
  const float total = wa + wb;
  DEBUG_CHECK(total > 0.0f);
  return {
      static_cast<float>(base_idx) + wb / total,
      total,
  };
}

}  // namespace

WGSLBlurFilter::LinearBlurKernel WGSLBlurFilter::ComputeLinearBlurKernel(
    float sigma) {
  LinearBlurKernel result;
  DEBUG_CHECK(sigma > kMinBlurSigma);
  const float clamped_sigma = std::min(sigma, kMaxShaderSigma);
  const int support = BlurSigmaToSupportRadius(clamped_sigma);
  DEBUG_CHECK(support > 0);
  DEBUG_CHECK(support <= kMaxLinearTaps * 2);

  std::array<float, kMaxLinearTaps * 2 + 1> weights;
  const float inv_two_sigma_sq = 1.0f / (2.0f * clamped_sigma * clamped_sigma);
  weights[0] = 1.0f;
  float sum = 1.0f;
  for (int k = 1; k <= support; ++k) {
    const float w = std::exp(-static_cast<float>(k * k) * inv_two_sigma_sq);
    weights[k] = w;
    sum += 2.0f * w;
  }
  const float inv_sum = 1.0f / sum;
  for (int k = 0; k <= support; ++k) {
    weights[k] *= inv_sum;
  }

  int pair_idx = 0;
  int start = 1;
  if (support & 1) {
    // Odd support radius: split center texel across the innermost +/- pairs.
    result.center_weight = 0.0f;
    result.pairs[pair_idx++] = MakeLinearTap(0.5f * weights[0], weights[1], 0);
    start = 2;
  } else {
    // Even support radius: sample center texel directly, pair remaining taps.
    result.center_weight = weights[0];
    start = 1;
  }

  for (int k = start; k < support; k += 2) {
    result.pairs[pair_idx++] = MakeLinearTap(weights[k], weights[k + 1], k);
  }
  result.pair_count = pair_idx;
  return result;
}

WGSLBlurFilter::WGSLBlurFilter(std::shared_ptr<GPUTexture> texture, Vec2 dir,
                               float sigma, Vec2 uv_scale, Vec2 uv_offset)
    : texture_(std::move(texture)),
      dir_(dir),
      sigma_(sigma),
      uv_scale_(uv_scale),
      uv_offset_(uv_offset) {}

uint32_t WGSLBlurFilter::NextBindingIndex() const { return 3; }

HWFunctionBaseKey WGSLBlurFilter::GetMainKey() const {
  return HWFragmentKeyType::kBlur;
}

std::string WGSLBlurFilter::GenSourceWGSL() const {
  return R"(
    struct BlurFragSlot {
      pairs          : array<vec4<f32>, 6>,
      dir            : vec2<f32>,
      uv_scale       : vec2<f32>,
      uv_offset      : vec2<f32>,
      center_weight  : f32,
      pair_count     : i32,
    };

    @group(1) @binding(0) var<uniform> blur_slot        : BlurFragSlot;
    @group(1) @binding(1) var          uSampler         : sampler;
    @group(1) @binding(2) var          uTexture         : texture_2d<f32>;

    // Emulate CLAMP_TO_BORDER(0) with hardware ClampToEdge linear sampling by
    // ramping bilinear edge weights cleanly to zero across [-0.5, 0.5] outside
    // the valid [0.5, tex_size - 0.5] texel-center span.
    fn sample_decal(uv: vec2<f32>, tex_size: vec2<f32>) -> vec4<f32> {
      var sampled : vec4<f32> = textureSample(uTexture, uSampler, uv);
      var coord   : vec2<f32> = uv * tex_size;
      var fx      : f32       = clamp(min(coord.x + 0.5, tex_size.x + 0.5 - coord.x), 0.0, 1.0);
      var fy      : f32       = clamp(min(coord.y + 0.5, tex_size.y + 0.5 - coord.y), 0.0, 1.0);
      return sampled * (fx * fy);
    }

    fn get_tap(index: i32) -> vec2<f32> {
      var pair_data : vec4<f32> = blur_slot.pairs[index >> 1];
      var lo        : vec2<f32> = pair_data.xy;
      var hi        : vec2<f32> = pair_data.zw;
      return select(lo, hi, vec2<bool>((index & 1) != 0));
    }

    fn calculate_blur(uv: vec2<f32>, dir: vec2<f32>, tex_size: vec2<f32>) -> vec4<f32> {
      var acc : vec4<f32> = vec4<f32>(0.0, 0.0, 0.0, 0.0);

      if blur_slot.center_weight > 0.0 {
        acc = sample_decal(uv, tex_size) * blur_slot.center_weight;
      }

      for (var i: i32 = 0; i < blur_slot.pair_count; i = i + 1) {
        var tap    : vec2<f32> = get_tap(i);
        var offset : vec2<f32> = dir * tap.x;
        acc += (sample_decal(uv - offset, tex_size) + sample_decal(uv + offset, tex_size)) * tap.y;
      }

      return acc;
    }

    @fragment
    fn fs_main(@location(0) v_uv: vec2<f32>) -> @location(0) vec4<f32> {
      var uv       : vec2<f32> = v_uv * blur_slot.uv_scale + blur_slot.uv_offset;
      var dim      : vec2<u32> = textureDimensions(uTexture);
      var tex_size : vec2<f32> = vec2<f32>(f32(dim.x), f32(dim.y));
      return calculate_blur(uv, blur_slot.dir, tex_size);
    }
  )";
}

void WGSLBlurFilter::PrepareCMD(Command* cmd, HWDrawContext* context) {
  SKITY_TRACE_EVENT(WGSLBlurFilter_PrepareCMD);

  if (cmd->pipeline == nullptr || !texture_) {
    return;
  }

  auto group = cmd->pipeline->GetBindingGroup(1);
  if (group == nullptr) {
    return;
  }

  auto slot_entry = group->GetEntry(0);

  if (slot_entry == nullptr ||
      slot_entry->type != wgx::BindingType::kUniformBuffer ||
      slot_entry->type_definition->name != "BlurFragSlot") {
    return;
  }

  {
    auto slot_struct =
        static_cast<wgx::StructDefinition*>(slot_entry->type_definition.get());
    const auto width = texture_->GetDescriptor().width;
    const auto height = texture_->GetDescriptor().height;
    DEBUG_CHECK(width > 0 && height > 0);
    const LinearBlurKernel kernel = ComputeLinearBlurKernel(sigma_);
    const float center_weight = kernel.center_weight;
    const int32_t pair_count = kernel.pair_count;

    slot_struct->GetMember("pairs")->type->SetData(kernel.pairs.data(),
                                                   sizeof(kernel.pairs));

    Vec2 dir{
        dir_.x / static_cast<float>(width),
        dir_.y / static_cast<float>(height),
    };

    slot_struct->GetMember("dir")->type->SetData(dir);
    slot_struct->GetMember("uv_scale")->type->SetData(uv_scale_);
    slot_struct->GetMember("uv_offset")->type->SetData(uv_offset_);
    slot_struct->GetMember("center_weight")->type->SetData(center_weight);
    slot_struct->GetMember("pair_count")->type->SetData(pair_count);

    UploadBindGroup(group->group, slot_entry, cmd, context);
  }

  auto sampler_entry = group->GetEntry(1);

  if (sampler_entry == nullptr ||
      sampler_entry->type != wgx::BindingType::kSampler) {
    return;
  }

  {
    GPUSamplerDescriptor desc;
    desc.mag_filter = GPUFilterMode::kLinear;
    desc.min_filter = GPUFilterMode::kLinear;

    auto sampler = context->gpuContext->GetGPUDevice()->CreateSampler(desc);

    UploadBindGroup(group->group, sampler_entry, cmd, sampler);
  }

  auto texture_entry = group->GetEntry(2);

  if (texture_entry == nullptr ||
      texture_entry->type != wgx::BindingType::kTexture) {
    return;
  }

  UploadBindGroup(group->group, texture_entry, cmd, texture_);
}

}  // namespace skity
