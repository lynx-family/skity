// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/draw/geometry/wgsl_blurred_rrect_geometry.hpp"

#include <cmath>
#include <cstddef>
#include <skity/geometry/scalar.hpp>

#include "src/effect/image_filter_base.hpp"
#include "src/render/hw/draw/wgx_utils.hpp"
#include "src/render/hw/hw_draw.hpp"
#include "src/render/hw/hw_stage_buffer.hpp"
#include "src/tracing.hpp"

namespace skity {

static_assert(sizeof(Rect) == 4 * sizeof(float));
static_assert(sizeof(WGSLBlurredRRectGeometry::Instance) == 80);

WGSLBlurredRRectGeometry::WGSLBlurredRRectGeometry(
    const Instance& first_instance,
    const std::vector<Instance>& additional_instances)
    : HWWGSLGeometry(Flags::kSnippet | Flags::kAffectsFragment),
      first_instance_(first_instance),
      additional_instances_(additional_instances) {}

namespace {

struct AxisBlur {
  bool blurred = false;
  float pad_local = 0.0f;
  float inv_sigma_scaled = 0.0f;
};

bool IsFiniteVec2(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }

}  // namespace

std::optional<WGSLBlurredRRectGeometry::RectParams>
WGSLBlurredRRectGeometry::ComputeRectParams(const Rect& rect, Vec2 sigma,
                                            const Matrix& to_physical) {
  if (to_physical.HasPersp() || !to_physical.IsFinite()) {
    return std::nullopt;
  }

  const Vec2 col_x{to_physical.GetScaleX(), to_physical.GetSkewY()};
  const Vec2 col_y{to_physical.GetSkewX(), to_physical.GetScaleY()};
  const float sx = col_x.Length();
  const float sy = col_y.Length();
  const float abs_det = std::abs(col_x.x * col_y.y - col_x.y * col_y.x);
  if (!(sx > kNearlyZero && sy > kNearlyZero && abs_det > 1e-6f * sx * sy)) {
    return std::nullopt;
  }

  // Perpendicular physical pixel density along each local axis. Equals (sx, sy)
  // for orthogonal transforms and preserves exact 1px AA under skew.
  const Vec2 aa_scale{abs_det / sy, abs_det / sx};
  auto resolve_axis = [](float sigma_local, float axis_scale,
                         float aa_scale_axis) -> std::optional<AxisBlur> {
    const float sigma_phys = sigma_local * axis_scale;
    if (!std::isfinite(sigma_phys)) {
      return std::nullopt;
    }
    if (sigma_phys > kMinBlurSigma) {
      return AxisBlur{true, std::ceil(3.0f * sigma_phys) / axis_scale,
                      1.0f / (FloatSqrt2 * sigma_local * aa_scale_axis)};
    }
    return AxisBlur{false, 1.0f / aa_scale_axis, 0.0f};
  };

  const auto axis_x = resolve_axis(sigma.x, sx, aa_scale.x);
  const auto axis_y = resolve_axis(sigma.y, sy, aa_scale.y);
  if (!axis_x || !axis_y || !(axis_x->blurred || axis_y->blurred)) {
    return std::nullopt;
  }

  const Rect quad_rect = rect.MakeOutset(axis_x->pad_local, axis_y->pad_local);
  const Vec2 half_size_scaled{0.5f * rect.Width() * aa_scale.x,
                              0.5f * rect.Height() * aa_scale.y};
  const Vec2 quad_half_scaled{0.5f * quad_rect.Width() * aa_scale.x,
                              0.5f * quad_rect.Height() * aa_scale.y};
  const Vec2 inv_sigma_scaled{axis_x->inv_sigma_scaled,
                              axis_y->inv_sigma_scaled};
  if (!quad_rect.IsFinite() || !IsFiniteVec2(half_size_scaled) ||
      !IsFiniteVec2(quad_half_scaled) || !IsFiniteVec2(inv_sigma_scaled)) {
    return std::nullopt;
  }

  return RectParams{quad_rect, quad_half_scaled, half_size_scaled,
                    inv_sigma_scaled};
}

WGSLBlurredRRectGeometry::Instance WGSLBlurredRRectGeometry::MakeRectInstance(
    const RectParams& params, const Matrix& transform, const Vec4& color) {
  return {
      params.quad_rect,
      {transform.GetScaleX(), transform.GetSkewY(), transform.GetSkewX(),
       transform.GetScaleY()},
      {transform.GetTranslateX(), transform.GetTranslateY()},
      params.quad_half_scaled,
      color,
      {params.half_size_scaled.x, params.half_size_scaled.y,
       params.inv_sigma_scaled.x, params.inv_sigma_scaled.y},
  };
}

std::vector<GPUVertexBufferLayout> WGSLBlurredRRectGeometry::GetBufferLayout() {
  return {
      {sizeof(Vec4),
       GPUVertexStepMode::kVertex,
       {{GPUVertexFormat::kFloat32x4, 0, 0}}},
      {sizeof(Instance),
       GPUVertexStepMode::kInstance,
       {{GPUVertexFormat::kFloat32x4, offsetof(Instance, quad_rect), 1},
        {GPUVertexFormat::kFloat32x4, offsetof(Instance, transform0), 2},
        {GPUVertexFormat::kFloat32x2, offsetof(Instance, transform1), 3},
        {GPUVertexFormat::kFloat32x2, offsetof(Instance, quad_half_scaled), 4},
        {GPUVertexFormat::kFloat32x4, offsetof(Instance, color), 5},
        {GPUVertexFormat::kFloat32x4, offsetof(Instance, blur_params), 6}}},
  };
}

void WGSLBlurredRRectGeometry::WriteVSFunctionsAndStructs(
    std::stringstream& ss) const {
  ss << CommonVertexWGSL();
}

void WGSLBlurredRRectGeometry::WriteVSUniforms(std::stringstream& ss) const {
  ss << "@group(0) @binding(0) var<uniform> common_slot: CommonSlot;\n";
}

void WGSLBlurredRRectGeometry::WriteVSInput(std::stringstream& ss) const {
  ss << R"(
struct VSInput {
  @location(0) corner: vec4<f32>,
  @location(1) quad_rect: vec4<f32>,
  @location(2) transform0: vec4<f32>,
  @location(3) transform1: vec2<f32>,
  @location(4) quad_half_scaled: vec2<f32>,
  @location(5) color: vec4<f32>,
  @location(6) blur_params: vec4<f32>,
};
)";
}

void WGSLBlurredRRectGeometry::WriteVSMain(std::stringstream& ss) const {
  ss << R"(
  local_pos = input.corner.xy * input.quad_rect.xy +
              input.corner.zw * input.quad_rect.zw;
  var blur_slot: CommonSlot = common_slot;
  blur_slot.userTransform = mat4x4<f32>(
      vec4<f32>(input.transform0.xy, 0.0, 0.0),
      vec4<f32>(input.transform0.zw, 0.0, 0.0),
      vec4<f32>(0.0, 0.0, 1.0, 0.0),
      vec4<f32>(input.transform1, 0.0, 1.0));
  output.pos = get_vertex_position(local_pos, blur_slot);
  let signs: vec2<f32> = input.corner.zw - input.corner.xy;
  output.v_pos = signs * input.quad_half_scaled;
  output.v_blur_params = input.blur_params;
)";
}

std::optional<std::vector<std::string>> WGSLBlurredRRectGeometry::GetVarings()
    const {
  return std::vector<std::string>{
      "v_pos: vec2<f32>",
      "@interpolate(flat) v_blur_params: vec4<f32>",
  };
}

void WGSLBlurredRRectGeometry::WriteFSFunctionsAndStructs(
    std::stringstream& ss) const {
  ss << R"(
fn erf7(x: f32) -> f32 {
  let cx: f32 = clamp(x, -6.0, 6.0) * 1.1283791670955126;
  let xx: f32 = cx * cx;
  let poly: f32 = cx + (0.24295 + (0.03395 + 0.0104 * xx) * xx) * (cx * xx);
  return poly / sqrt(1.0 + poly * poly);
}

fn rect_blur_axis(coord: f32, half_ext: f32, inv_s: f32) -> f32 {
  if (inv_s <= 0.0) {
    return clamp(half_ext - abs(coord) + 0.5, 0.0, 1.0);
  }
  return 0.5 * (erf7((coord + half_ext) * inv_s) -
                erf7((coord - half_ext) * inv_s));
}

fn calculate_blurred_rrect_alpha(pos: vec2<f32>,
                                 params: vec4<f32>) -> f32 {
  let ax: f32 = rect_blur_axis(pos.x, params.x, params.z);
  let ay: f32 = rect_blur_axis(pos.y, params.y, params.w);
  return clamp(ax * ay, 0.0, 1.0);
}
)";
}

void WGSLBlurredRRectGeometry::WriteFSAlphaMask(std::stringstream& ss) const {
  ss << R"(
  mask_alpha = calculate_blurred_rrect_alpha(input.v_pos, input.v_blur_params);
)";
}

void WGSLBlurredRRectGeometry::PrepareCMD(Command* cmd, HWDrawContext* context,
                                          const Matrix& transform,
                                          float clip_depth, Command*) {
  SKITY_TRACE_EVENT(WGSLBlurredRRectGeometry_PrepareCMD);

  if (!UploadCommonInfo(cmd, context, transform, clip_depth)) {
    return;
  }

  cmd->vertex_buffer = context->static_buffer->GetUnitQuadVertexBufferView();
  cmd->index_buffer = context->static_buffer->GetUnitQuadIndexBufferView();
  cmd->index_count = cmd->index_buffer.range / sizeof(uint32_t);

  auto* stage_buffer = context->stageBuffer;
  stage_buffer->BeginWritingInstance(
      (1 + additional_instances_.size()) * sizeof(Instance), alignof(Instance));
  stage_buffer->AppendInstance<Instance>(first_instance_);
  for (const auto& instance : additional_instances_) {
    stage_buffer->AppendInstance<Instance>(instance);
  }
  cmd->instance_buffer = stage_buffer->EndWritingInstance();
  cmd->instance_count = cmd->instance_buffer.range / sizeof(Instance);
}

}  // namespace skity
