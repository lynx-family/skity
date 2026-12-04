// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_HW_DRAW_HW_DYNAMIC_RRECT_DRAW_HPP
#define SRC_RENDER_HW_DRAW_HW_DYNAMIC_RRECT_DRAW_HPP

#include <memory>
#include <skity/geometry/rrect.hpp>
#include <skity/graphic/color_space.hpp>
#include <skity/graphic/paint.hpp>
#include <vector>

#include "src/render/hw/draw/geometry/wgsl_rrect_geometry.hpp"
#include "src/render/hw/draw/hw_dynamic_draw.hpp"

namespace skity {

class HWDynamicRRectDraw : public HWDynamicDraw {
 public:
  HWDynamicRRectDraw(const Matrix& transform, const RRect& rrect,
                     const Paint& paint, Vec2 scale,
                     const std::shared_ptr<const ColorSpace>& target_space);

  HWDrawType GetDrawType() const override { return HWDrawType::kRRect; }

 protected:
  bool OnMergeIfPossible(HWDraw* draw) override;
  void OnGenerateDrawStep(ArrayList<HWDrawStep*, 2>& steps,
                          HWDrawContext* context) override;

 private:
  Paint paint_;
  WGSLRRectGeometry::Instance first_instance_;
  std::vector<WGSLRRectGeometry::Instance> additional_instances_;
};

}  // namespace skity

#endif  // SRC_RENDER_HW_DRAW_HW_DYNAMIC_RRECT_DRAW_HPP
