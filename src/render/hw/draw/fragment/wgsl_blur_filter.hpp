// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_HW_DRAW_FRAGMENT_WGSL_BLUR_FILTER_HPP
#define SRC_RENDER_HW_DRAW_FRAGMENT_WGSL_BLUR_FILTER_HPP

#include <array>
#include <memory>

#include "src/gpu/gpu_texture.hpp"
#include "src/render/hw/draw/hw_wgsl_fragment.hpp"

namespace skity {

class WGSLBlurFilter : public HWWGSLFragment {
 public:
  // 24 vec4s hold up to 48 symmetric bilinear pairs -> support radius <= 96
  // (sigma_tex <= 32.0) in the precomputed UBO fast path; larger sigmas fall
  // back in the shader to uniform-loop convolution without clamping sigma.
  static constexpr int kMaxLinearPairVec4s = 24;
  static constexpr float kMaxShaderSigma = 32.0f;

  struct LinearBlurKernel {
    float center_weight = 0.0f;
    int pair_count = 0;
    std::array<std::array<float, 4>, kMaxLinearPairVec4s> pair_vec4s{};
  };

  static LinearBlurKernel ComputeLinearBlurKernel(float sigma);

  WGSLBlurFilter(std::shared_ptr<GPUTexture> texture, Vec2 dir, float sigma,
                 Vec2 uv_scale, Vec2 uv_offset);

  ~WGSLBlurFilter() override = default;

  HWFunctionBaseKey GetMainKey() const override;

  std::string GenSourceWGSL() const override;

  uint32_t NextBindingIndex() const override;

  void PrepareCMD(Command* cmd, HWDrawContext* context) override;

 private:
  std::shared_ptr<GPUTexture> texture_;
  Vec2 dir_;
  float sigma_;
  Vec2 uv_scale_;
  Vec2 uv_offset_;
};

}  // namespace skity

#endif  // SRC_RENDER_HW_DRAW_FRAGMENT_WGSL_BLUR_FILTER_HPP
