// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_HW_DRAW_HW_DYNAMIC_BLURRED_RRECT_DRAW_HPP
#define SRC_RENDER_HW_DRAW_HW_DYNAMIC_BLURRED_RRECT_DRAW_HPP

#include <skity/graphic/paint.hpp>
#include <vector>

#include "src/render/hw/draw/geometry/wgsl_blurred_rrect_geometry.hpp"
#include "src/render/hw/draw/hw_dynamic_draw.hpp"

namespace skity {

class HWDynamicBlurredRRectDraw : public HWDynamicDraw {
 public:
  HWDynamicBlurredRRectDraw(
      const Matrix& transform,
      const WGSLBlurredRRectGeometry::Instance& first_instance,
      const Paint& paint);

  ~HWDynamicBlurredRRectDraw() override = default;

  HWDrawType GetDrawType() const override { return HWDrawType::kBlur; }

 protected:
  bool OnMergeIfPossible(HWDraw* draw) override;

  void OnGenerateDrawStep(ArrayList<HWDrawStep*, 2>& steps,
                          HWDrawContext* context) override;

 private:
  Paint paint_;
  WGSLBlurredRRectGeometry::Instance first_instance_;
  std::vector<WGSLBlurredRRectGeometry::Instance> additional_instances_;
};

}  // namespace skity

#endif  // SRC_RENDER_HW_DRAW_HW_DYNAMIC_BLURRED_RRECT_DRAW_HPP
