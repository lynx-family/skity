// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_HW_DRAW_WGX_UTILS_HPP
#define SRC_RENDER_HW_DRAW_WGX_UTILS_HPP

#include <wgsl_cross.h>

#include <skity/effect/shader.hpp>
#include <skity/geometry/vector.hpp>

#include "src/gpu/gpu_sampler.hpp"
#include "src/gpu/gpu_shader_function.hpp"
#include "src/gpu/gpu_texture.hpp"
#include "src/render/hw/hw_pipeline_key.hpp"

namespace skity {

struct Command;
struct HWDrawContext;
struct HWBlendPlan;
class HWWGSLFragment;
class Paint;

void UploadBindGroup(uint32_t group, const wgx::BindGroupEntry* entry,
                     Command* cmd, HWDrawContext* ctx);

void UploadBindGroup(uint32_t group, const wgx::BindGroupEntry* entry,
                     Command* cmd, const std::shared_ptr<GPUSampler>& sampler);

void UploadBindGroup(uint32_t group, const wgx::BindGroupEntry* entry,
                     Command* cmd, const std::shared_ptr<GPUTexture>& texture);

GPUShaderStageMask ToShaderStage(wgx::ShaderStage stage);

const char* RemapTileFunction();

/**
 * Common code generator for all vertex shader.
 *
 * It contains the struct for common vertex info:
 * ```
 *  struct CommonSlot {
 *    mvp             : mat4x4<f32>,
 *    userTransform   : mat4x4<f32>,
 *    extraInfo       : vec4<f32>,  // x: clip depth, zw: geometry data
 *  };
 * ```
 *
 * It also contains the function to calculate the final position:
 *
 * fn get_vertex_position(a_pos: vec2<f32>, cs: CommonSlot) -> vec4<f32>;
 */
const char* CommonVertexWGSL();

bool SetupCommonInfo(const wgx::BindGroupEntry* entry, const Matrix& mvp,
                     const Matrix& user_transform, float clip_depth,
                     Vec2 geometry_info = {});

bool UploadCommonInfo(Command* cmd, HWDrawContext* context,
                      const Matrix& transform, float clip_depth,
                      Vec2 geometry_info = {});

bool SetupInvMatrix(const wgx::BindGroupEntry* entry,
                    const Matrix& local_matrix);

bool SetupImageBoundsInfo(const wgx::BindGroupEntry* image_bounds_entry,
                          const Matrix& local_matrix, float width,
                          float height);

// Returns whether the paint source produces alpha 1 before the fragment mask
// is applied. Mask/image filters and unknown shader or color-filter behavior
// are conservatively treated as translucent.
bool IsPaintSourceOpaque(const Paint& paint);

// When supplied, shader_local_matrix uses a draw-time snapshot instead of the
// shader's current local matrix.
HWWGSLFragment* GenShadingFragment(HWDrawContext* context, const Paint& paint,
                                   bool is_stroke, bool has_color = true,
                                   const Matrix* shader_local_matrix = nullptr);

void ConfigureShadingFragment(HWDrawContext* context, const Paint& paint,
                              const HWBlendPlan& blend_plan,
                              HWWGSLFragment* fragment);
/**
 * Common code generator for Gradient Shader.
 * It contains the struct for common gradient info:
 * ```
 *  struct GradientInfo {
 *    infos        : vec4<i32>,
 *    colors       : array<vec4<f32>, N>,
 *    stops        : array<vec4<f32>, N / 4>,
 *    global_alpha : f32,
 *  };
 * ```
 *
 * ConicalInfo if gradient type is conical:
 * ```
 *  struct ConicalInfo {
 *    center1  : vec2<f32>,
 *    center2  : vec2<f32>,
 *    radius1  : f32,
 *    radius2  : f32,
 *  };
 * ```
 *
 *
 * Also contains common function to calculate the gradient value:
 *
 * fn calculate_gradient_color(t: f32, info: GradientInfo) -> vec4<f32>;
 *
 * and the function to calculate the gradient t value for conical graident:
 *
 * fn compute_conical_t(pos: vec2<f32>,
 *                      c0 : vec2<f32>,
 *                      r0 : f32,
 *                      c1 : vec2<f32>,
 *                      r1 : f32) -> vec2<f32>;
 *
 */
class WGXGradientFragment {
 public:
  WGXGradientFragment(const Shader::GradientInfo& info,
                      Shader::GradientType type);

  std::string GenSourceWGSL(size_t index) const;

  HWFunctionBaseKey GetCustomKey() const;

  bool SetupCommonInfo(const wgx::BindGroupEntry* info_entry,
                       float global_alpha) const;

  bool SetupGradientInfo(const wgx::BindGroupEntry* info_entry) const;

 private:
  const char* GradientTypeName() const;

  uint32_t GetOffsetCount() const;

  uint32_t RoundGradientColorCountShift() const;

  std::string GenerateGradientCommonWGSL(size_t index) const;

  bool SetupLinearInfo(const wgx::BindGroupEntry* info_entry) const;

  bool SetupRadialInfo(const wgx::BindGroupEntry* info_entry) const;

  bool SetupConicalInfo(const wgx::BindGroupEntry* info_entry) const;

  bool SetupSweepInfo(const wgx::BindGroupEntry* info_entry) const;

  bool CanUseLerpColorFast() const;

  constexpr uint32_t GetMaxColorCount() const {
    return 1u << max_color_count_shift_;
  }

 private:
  const Shader::GradientInfo& info_;
  Shader::GradientType type_;
  uint32_t max_color_count_shift_ = 0;
};

}  // namespace skity

#endif  // SRC_RENDER_HW_DRAW_WGX_UTILS_HPP
