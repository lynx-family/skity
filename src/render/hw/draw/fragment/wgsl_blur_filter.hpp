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
  // 12 vec4s hold up to 24 symmetric bilinear pairs -> support radius <= 48
  // (sigma_tex <= 16.0), covering downsampled blurs up to sigma = 256.0 at the
  // 1/16th scale floor.
  static constexpr int kMaxLinearPairVec4s = 12;
  static constexpr int kMaxLinearTaps = kMaxLinearPairVec4s * 2;
  static constexpr float kMaxShaderSigma = 16.0f;

  static_assert(kMaxLinearTaps % 2 == 0);
  static_assert(kMaxShaderSigma * 3.0f <=
                static_cast<float>(kMaxLinearTaps * 2));

  struct LinearTap {
    float offset = 0.0f;
    float weight = 0.0f;
  };
  static_assert(sizeof(LinearTap) == 2 * sizeof(float),
                "LinearTap must pack tightly into vec4 pairs");

  struct LinearBlurKernel {
    float center_weight = 0.0f;
    int pair_count = 0;
    std::array<LinearTap, kMaxLinearTaps> pairs{};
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
