// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/draw/fragment/wgsl_blur_filter.hpp"

#include <wgsl_cross.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "src/effect/image_filter_base.hpp"
#include "src/gpu/gpu_context_impl.hpp"
#include "src/gpu/gpu_render_pass.hpp"
#include "src/gpu/gpu_sampler.hpp"
#include "src/render/hw/draw/wgx_utils.hpp"
#include "src/render/hw/hw_draw.hpp"
#include "src/tracing.hpp"

namespace skity {

WGSLBlurFilter::LinearBlurKernel WGSLBlurFilter::ComputeLinearBlurKernel(
    float sigma) {
  LinearBlurKernel result;
  result.center_weight = 1.0f;
  if (sigma <= 0.0f) {
    return result;
  }

  const float clamped_sigma = std::min(sigma, kMaxShaderSigma);
  const int support = BlurSigmaToSupportRadius(clamped_sigma);
  if (support <= 0) {
    return result;
  }

  std::vector<float> weights(support + 1);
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

  auto add_pair = [&](int pair_idx, float offset, float weight) {
    const int vec_idx = pair_idx / 2;
    const int slot = (pair_idx % 2) * 2;
    result.pair_vec4s[vec_idx][slot] = offset;
    result.pair_vec4s[vec_idx][slot + 1] = weight;
  };

  auto merge_pair = [](float wa, float wb, int base_idx, float* out_offset,
                       float* out_weight) {
    const float total = wa + wb;
    *out_weight = total;
    *out_offset =
        static_cast<float>(base_idx) + (total > 0.0f ? (wb / total) : 0.0f);
  };

  int pair_idx = 0;
  int start = 1;
  if (support & 1) {
    // Odd support radius: split center texel across the innermost +/- pairs.
    result.center_weight = 0.0f;
    float offset = 0.0f;
    float weight = 0.0f;
    merge_pair(0.5f * weights[0], weights[1], 0, &offset, &weight);
    add_pair(pair_idx++, offset, weight);
    start = 2;
  } else {
    // Even support radius: sample center texel directly, pair remaining taps.
    result.center_weight = weights[0];
    start = 1;
  }

  for (int k = start; k < support; k += 2) {
    float offset = 0.0f;
    float weight = 0.0f;
    merge_pair(weights[k], weights[k + 1], k, &offset, &weight);
    add_pair(pair_idx++, offset, weight);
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
      pairs            : array<vec4<f32>, 24>,
      fallback_info    : vec4<f32>,
      dir              : vec2<f32>,
      uv_scale         : vec2<f32>,
      uv_offset        : vec2<f32>,
      tex_size         : vec2<f32>,
      center_weight    : f32,
      pair_vec_count   : i32,
      fallback_support : i32,
      fallback_mode    : i32,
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

    fn calculate_blur(uv: vec2<f32>, dir: vec2<f32>, tex_size: vec2<f32>) -> vec4<f32> {
      var acc : vec4<f32> = vec4<f32>(0.0, 0.0, 0.0, 0.0);

      if blur_slot.center_weight > 0.0 {
        acc = sample_decal(uv, tex_size) * blur_slot.center_weight;
      }

      for (var i: i32 = 0; i < blur_slot.pair_vec_count; i = i + 1) {
        var pair_data : vec4<f32> = blur_slot.pairs[i];
        var offset0   : vec2<f32> = dir * pair_data.x;
        acc += (sample_decal(uv - offset0, tex_size) + sample_decal(uv + offset0, tex_size)) * pair_data.y;
        if pair_data.w > 0.0 {
          var offset1 : vec2<f32> = dir * pair_data.z;
          acc += (sample_decal(uv - offset1, tex_size) + sample_decal(uv + offset1, tex_size)) * pair_data.w;
        }
      }

      return acc;
    }

    // Fallback when support > 96 and input length along the blur axis is
    // smaller than or comparable to support (e.g. narrow 1px lines at large
    // sigma): iterate over the source texels along the blur axis.
    fn calculate_blur_direct(uv: vec2<f32>, tex_size: vec2<f32>) -> vec4<f32> {
      var acc : vec4<f32> = vec4<f32>(0.0, 0.0, 0.0, 0.0);
      var inv_two_sigma_sq : f32 = blur_slot.fallback_info.x;
      var inv_weight_sum   : f32 = blur_slot.fallback_info.y;
      var support_f        : f32 = f32(blur_slot.fallback_support);

      if blur_slot.dir.x > 0.0 {
        var axis_len   : i32 = i32(tex_size.x);
        var center_idx : i32 = i32(floor(uv.x * tex_size.x));
        for (var j: i32 = 0; j < axis_len; j = j + 1) {
          var sample_uv : vec2<f32> = vec2<f32>((f32(j) + 0.5) / tex_size.x, uv.y);
          var sampled   : vec4<f32> = sample_decal(sample_uv, tex_size);
          var d         : f32       = f32(j - center_idx);
          if abs(d) <= support_f {
            acc += sampled * (exp(-(d * d) * inv_two_sigma_sq) * inv_weight_sum);
          }
        }
      } else {
        var axis_len   : i32 = i32(tex_size.y);
        var center_idx : i32 = i32(floor(uv.y * tex_size.y));
        for (var j: i32 = 0; j < axis_len; j = j + 1) {
          var sample_uv : vec2<f32> = vec2<f32>(uv.x, (f32(j) + 0.5) / tex_size.y);
          var sampled   : vec4<f32> = sample_decal(sample_uv, tex_size);
          var d         : f32       = f32(j - center_idx);
          if abs(d) <= support_f {
            acc += sampled * (exp(-(d * d) * inv_two_sigma_sq) * inv_weight_sum);
          }
        }
      }

      return acc;
    }

    // Fallback when support > 96 on wide textures (beyond the 1/16 downsample
    // floor): evaluate paired bilinear Gaussian taps dynamically in shader.
    fn calculate_blur_wide(uv: vec2<f32>, dir: vec2<f32>, tex_size: vec2<f32>) -> vec4<f32> {
      var inv_two_sigma_sq : f32 = blur_slot.fallback_info.x;
      var inv_weight_sum   : f32 = blur_slot.fallback_info.y;
      var support          : i32 = blur_slot.fallback_support;
      var acc : vec4<f32> = sample_decal(uv, tex_size) * inv_weight_sum;

      var step_count : i32 = (support + 1) / 2;
      for (var i: i32 = 0; i < step_count; i = i + 1) {
        var k  : i32 = 1 + i * 2;
        var k0 : f32 = f32(k);
        var w0 : f32 = exp(-(k0 * k0) * inv_two_sigma_sq) * inv_weight_sum;
        var w1 : f32 = 0.0;
        if (k + 1) <= support {
          var k1 : f32 = f32(k + 1);
          w1 = exp(-(k1 * k1) * inv_two_sigma_sq) * inv_weight_sum;
        }
        var total      : f32       = w0 + w1;
        var offset_tex : f32       = k0 + w1 / max(total, 0.000001);
        var offset_uv  : vec2<f32> = dir * offset_tex;
        acc += (sample_decal(uv - offset_uv, tex_size) + sample_decal(uv + offset_uv, tex_size)) * total;
      }

      return acc;
    }

    @fragment
    fn fs_main(@location(0) v_uv: vec2<f32>) -> @location(0) vec4<f32> {
      var uv : vec2<f32> = v_uv * blur_slot.uv_scale + blur_slot.uv_offset;
      if blur_slot.fallback_mode == 1 {
        return calculate_blur(uv, blur_slot.dir, blur_slot.tex_size);
      } else if blur_slot.fallback_mode == 2 {
        return calculate_blur_direct(uv, blur_slot.tex_size);
      } else if blur_slot.fallback_mode == 3 {
        return calculate_blur_wide(uv, blur_slot.dir, blur_slot.tex_size);
      } else {
        return textureSample(uTexture, uSampler, uv);
      }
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
    const int32_t support = BlurSigmaToSupportRadius(sigma_);

    std::array<float, 4> fallback_info{};
    float center_weight = 1.0f;
    int32_t pair_vec_count = 0;
    int32_t fallback_support = 0;
    int32_t fallback_mode = 0;

    if (support > 0 && support <= kMaxLinearPairVec4s * 4) {
      fallback_mode = 1;
      const LinearBlurKernel kernel = ComputeLinearBlurKernel(sigma_);
      center_weight = kernel.center_weight;
      pair_vec_count = (kernel.pair_count + 1) / 2;

      auto* pairs_array = static_cast<wgx::ArrayDefinition*>(
          slot_struct->GetMember("pairs")->type);
      for (int32_t i = 0; i < pair_vec_count; ++i) {
        pairs_array->SetDataAt(static_cast<uint32_t>(i), kernel.pair_vec4s[i]);
      }
    } else if (support > kMaxLinearPairVec4s * 4) {
      const double inv_two_sigma_sq = 1.0 / (2.0 * static_cast<double>(sigma_) *
                                             static_cast<double>(sigma_));
      double weight_sum = 1.0;
      for (int32_t k = 1; k <= support; ++k) {
        weight_sum +=
            2.0 * std::exp(-static_cast<double>(k) * k * inv_two_sigma_sq);
      }
      fallback_info[0] = static_cast<float>(inv_two_sigma_sq);
      fallback_info[1] = static_cast<float>(1.0 / weight_sum);
      center_weight = 0.0f;
      fallback_support = support;
      const uint32_t axis_len = dir_.x != 0.0f ? width : height;
      fallback_mode = axis_len <= static_cast<uint32_t>(support + 1) ? 2 : 3;
    }

    Vec2 dir{
        width > 0 ? dir_.x / static_cast<float>(width) : 0.0f,
        height > 0 ? dir_.y / static_cast<float>(height) : 0.0f,
    };
    Vec2 tex_size{
        static_cast<float>(width),
        static_cast<float>(height),
    };

    slot_struct->GetMember("fallback_info")
        ->type->SetData(fallback_info.data(),
                        fallback_info.size() * sizeof(float));
    slot_struct->GetMember("dir")->type->SetData(dir);
    slot_struct->GetMember("uv_scale")->type->SetData(uv_scale_);
    slot_struct->GetMember("uv_offset")->type->SetData(uv_offset_);
    slot_struct->GetMember("tex_size")->type->SetData(tex_size);
    slot_struct->GetMember("center_weight")->type->SetData(center_weight);
    slot_struct->GetMember("pair_vec_count")->type->SetData(pair_vec_count);
    slot_struct->GetMember("fallback_support")->type->SetData(fallback_support);
    slot_struct->GetMember("fallback_mode")->type->SetData(fallback_mode);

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
