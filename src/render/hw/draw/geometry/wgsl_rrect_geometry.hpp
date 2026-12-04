// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_HW_DRAW_GEOMETRY_WGSL_RRECT_GEOMETRY_HPP
#define SRC_RENDER_HW_DRAW_GEOMETRY_WGSL_RRECT_GEOMETRY_HPP

#include <memory>
#include <skity/geometry/matrix.hpp>
#include <skity/geometry/rect.hpp>
#include <skity/geometry/rrect.hpp>
#include <skity/geometry/vector.hpp>
#include <skity/graphic/color_space.hpp>
#include <skity/graphic/paint.hpp>
#include <vector>

#include "src/render/hw/draw/hw_wgsl_geometry.hpp"
#include "src/render/hw/hw_stage_buffer.hpp"

namespace skity {

class WGSLRRectGeometry : public HWWGSLGeometry {
 public:
  struct Instance {
    Rect rect;  // Read by the vertex shader as four floats in LTRB order.
    Vec2 radii;
    Vec2 stroke;
    Vec4 j;
    Vec4 transform0;
    Vec2 transform1;
    Vec4 color;
  };

  static Instance MakeInstance(
      const Matrix& transform, const RRect& rrect, const Paint& paint,
      Vec2 scale, const std::shared_ptr<const ColorSpace>& target_space);

  WGSLRRectGeometry(const Instance& first_instance,
                    const std::vector<Instance>& additional_instances);

  ~WGSLRRectGeometry() override = default;

  static std::vector<GPUVertexBufferLayout> GetBufferLayout();

  HWFunctionBaseKey GetMainKey() const override {
    return HWGeometryKeyType::kRRect;
  }

  HWFunctionBaseKey GetFSSubKey() const override {
    return HWGeometryFSKeyType::kRRect;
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

  static GPUBufferView CreateVertexBufferView(HWStageBuffer* stage_bufer);

  static GPUBufferView CreateIndexBufferView(HWStageBuffer* stage_bufer);

 private:
  const Instance& first_instance_;
  const std::vector<Instance>& additional_instances_;
};

}  // namespace skity

#endif  // SRC_RENDER_HW_DRAW_GEOMETRY_WGSL_RRECT_GEOMETRY_HPP
