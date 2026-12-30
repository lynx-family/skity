// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_HW_DRAW_GEOMETRY_WGSL_BLURRED_RRECT_GEOMETRY_HPP
#define SRC_RENDER_HW_DRAW_GEOMETRY_WGSL_BLURRED_RRECT_GEOMETRY_HPP

#include <optional>
#include <vector>

#include "src/render/hw/draw/hw_wgsl_geometry.hpp"

namespace skity {

class WGSLBlurredRRectGeometry : public HWWGSLGeometry {
 public:
  struct Instance {
    Rect quad_rect;         // @location(1) local-space quad bounds (L, T, R, B)
    Vec4 transform0;        // @location(2) (scaleX, skewY, skewX, scaleY)
    Vec2 transform1;        // @location(3) (translateX, translateY)
    Vec2 quad_half_scaled;  // @location(4) quad half-extent in scaled local
    Vec4 color;             // @location(5) unpremul RGBA in target space
    Vec4 blur_params;       // @location(6) (half_x, half_y, inv_sx, inv_sy)
  };

  struct RectParams {
    Rect quad_rect;
    Vec2 quad_half_scaled;
    Vec2 half_size_scaled;
    Vec2 inv_sigma_scaled;
  };

  WGSLBlurredRRectGeometry(const Instance& first_instance,
                           const std::vector<Instance>& additional_instances);

  ~WGSLBlurredRRectGeometry() override = default;

  static std::optional<RectParams> ComputeRectParams(const Rect& rect,
                                                     Vec2 sigma,
                                                     const Matrix& to_physical);

  static Instance MakeRectInstance(const RectParams& params,
                                   const Matrix& transform, const Vec4& color);

  static std::vector<GPUVertexBufferLayout> GetBufferLayout();

  HWFunctionBaseKey GetMainKey() const override {
    return HWGeometryKeyType::kBlurredRRect;
  }

  HWFunctionBaseKey GetFSSubKey() const override {
    return HWGeometryFSKeyType::kBlurredRRect;
  }

  void WriteVSFunctionsAndStructs(std::stringstream& ss) const override;
  void WriteVSUniforms(std::stringstream& ss) const override;
  void WriteVSInput(std::stringstream& ss) const override;
  void WriteVSMain(std::stringstream& ss) const override;

  std::optional<std::vector<std::string>> GetVarings() const override;

  void WriteFSFunctionsAndStructs(std::stringstream& ss) const override;
  void WriteFSAlphaMask(std::stringstream& ss) const override;

  void PrepareCMD(Command* cmd, HWDrawContext* context, const Matrix& transform,
                  float clip_depth, Command* stencil_cmd) override;

 private:
  Instance first_instance_;
  const std::vector<Instance>& additional_instances_;
};

}  // namespace skity

#endif  // SRC_RENDER_HW_DRAW_GEOMETRY_WGSL_BLURRED_RRECT_GEOMETRY_HPP
