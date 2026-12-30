// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/draw/hw_wgsl_shader_writer.hpp"

#include <gtest/gtest.h>
#include <wgsl_cross.h>

#include <algorithm>
#include <iostream>
#include <memory>
#include <skity/skity.hpp>
#include <sstream>
#include <string>
#include <vector>

#include "src/effect/pixmap_shader.hpp"
#include "src/render/hw/draw/fragment/wgsl_gradient_fragment.hpp"
#include "src/render/hw/draw/fragment/wgsl_solid_color.hpp"
#include "src/render/hw/draw/fragment/wgsl_solid_vertex_color.hpp"
#include "src/render/hw/draw/fragment/wgsl_texture_fragment.hpp"
#include "src/render/hw/draw/geometry/wgsl_blurred_rrect_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_coverage_aa_tile_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_path_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_rrect_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_tess_path_fill_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_tess_path_stroke_geometry.hpp"
#include "src/render/hw/draw/geometry/wgsl_text_geometry.hpp"
#include "src/render/hw/hw_pipeline_key.hpp"

namespace {

class FragmentColorGeometry : public skity::HWWGSLGeometry {
 public:
  explicit FragmentColorGeometry(
      uint32_t fragment_flags = Flags::kAffectsFragment |
                                Flags::kAffectsFragmentColor,
      bool swizzle = true)
      : HWWGSLGeometry(Flags::kSnippet | fragment_flags), swizzle_(swizzle) {}

  skity::HWFunctionBaseKey GetMainKey() const override {
    return skity::HWGeometryKeyType::kPath;
  }
  skity::HWFunctionBaseKey GetFSSubKey() const override {
    // Reuse existing IDs for these test-only fragment variants.
    return swizzle_ ? skity::HWGeometryFSKeyType::kPathAA
                    : skity::HWGeometryFSKeyType::kRRect;
  }
  void WriteFSColor(std::stringstream& ss) const override {
    if (swizzle_) {
      ss << "  color = color.bgra;\n";
    } else {
      ss << "  color *= 0.5;\n";
    }
  }
  void WriteFSAlphaMask(std::stringstream& ss) const override {
    ss << "  mask_alpha = 0.75;\n";
  }
  void PrepareCMD(skity::Command*, skity::HWDrawContext*, const skity::Matrix&,
                  float, skity::Command*) override {}

 private:
  bool swizzle_;
};

std::string GetPathGeometryVS() {
  return R"(
struct CommonSlot {
     mvp           : mat4x4<f32>,
     userTransform : mat4x4<f32>,
     extraInfo     : vec4<f32>,
};

fn get_vertex_position(a_pos: vec2<f32>, cs: CommonSlot) -> vec4<f32> {
  var pos: vec4<f32> = cs.mvp * cs.userTransform * vec4<f32>(a_pos, 0.0, 1.0);
  return vec4<f32>(pos.x, pos.y, cs.extraInfo[0] * pos.w, pos.w);
}

@group(0) @binding(0) var<uniform> common_slot  : CommonSlot;

struct VSInput {
  @location(0)  a_pos: vec2<f32>,
};

struct VSOutput {
  @builtin(position) pos: vec4<f32>,
};

@vertex
fn vs_main(input: VSInput) -> VSOutput {
  var output: VSOutput;
  var local_pos: vec2<f32>;

  local_pos = input.a_pos;
  output.pos = get_vertex_position(input.a_pos, common_slot);

  return output;
};
)";
}

std::string GetPathGeometryGradientVS() {
  return R"(
struct CommonSlot {
  mvp           : mat4x4<f32>,
  userTransform : mat4x4<f32>,
  extraInfo     : vec4<f32>,
};

fn get_vertex_position(a_pos: vec2<f32>, cs: CommonSlot) -> vec4<f32> {
  var pos: vec4<f32> = cs.mvp * cs.userTransform * vec4<f32>(a_pos, 0.0, 1.0);
  return vec4<f32>(pos.x, pos.y, cs.extraInfo[0] * pos.w, pos.w);
}
  
@group(0) @binding(0) var<uniform> common_slot  : CommonSlot;
@group(0) @binding(1) var<uniform> inv_matrix   : mat4x4<f32>;
    
struct VSInput {
  @location(0)  a_pos: vec2<f32>,
};

struct VSOutput {
  @builtin(position) pos: vec4<f32>,
  @location(0) f_param_pos: vec2<f32>,
};

@vertex
fn vs_main(input: VSInput) -> VSOutput {
  var output: VSOutput;
  var local_pos: vec2<f32>;

  local_pos = input.a_pos;
  output.pos = get_vertex_position(input.a_pos, common_slot);
  output.f_param_pos = (inv_matrix * vec4<f32>(local_pos.xy, 0.0, 1.0)).xy;
  return output;
};
)";
}

std::string GetPathAAGeometryGradientVS() {
  return R"(
struct CommonSlot {
  mvp           : mat4x4<f32>,
  userTransform : mat4x4<f32>,
  extraInfo     : vec4<f32>,
};

fn get_vertex_position(a_pos: vec2<f32>, cs: CommonSlot) -> vec4<f32> {
  var pos: vec4<f32> = cs.mvp * cs.userTransform * vec4<f32>(a_pos, 0.0, 1.0);
  return vec4<f32>(pos.x, pos.y, cs.extraInfo[0] * pos.w, pos.w);
}
  
@group(0) @binding(0) var<uniform> common_slot  : CommonSlot;
@group(0) @binding(1) var<uniform> inv_matrix   : mat4x4<f32>;
    
struct VSInput {
  @location(0)  a_pos: vec2<f32>,
  @location(1)  a_pos_aa: f32,
};

struct VSOutput {
  @builtin(position) pos: vec4<f32>,
  @location(0) f_param_pos: vec2<f32>,
  @location(1) v_pos_aa: f32,
};

@vertex
fn vs_main(input: VSInput) -> VSOutput {
  var output: VSOutput;
  var local_pos: vec2<f32>;

  local_pos = input.a_pos;
  output.pos = get_vertex_position(input.a_pos, common_slot);
  output.v_pos_aa = input.a_pos_aa;
  output.f_param_pos = (inv_matrix * vec4<f32>(local_pos.xy, 0.0, 1.0)).xy;
  return output;
};
)";
}

std::string GetPathAAGeometryVS() {
  return R"(
struct CommonSlot {
     mvp           : mat4x4<f32>,
     userTransform : mat4x4<f32>,
     extraInfo     : vec4<f32>,
};

fn get_vertex_position(a_pos: vec2<f32>, cs: CommonSlot) -> vec4<f32> {
  var pos: vec4<f32> = cs.mvp * cs.userTransform * vec4<f32>(a_pos, 0.0, 1.0);
  return vec4<f32>(pos.x, pos.y, cs.extraInfo[0] * pos.w, pos.w);
}

@group(0) @binding(0) var<uniform> common_slot  : CommonSlot;

struct VSInput {
  @location(0)  a_pos: vec2<f32>,
  @location(1)  a_pos_aa: f32,
};

struct VSOutput {
  @builtin(position) pos: vec4<f32>,
  @location(0) v_pos_aa: f32,
};

@vertex
fn vs_main(input: VSInput) -> VSOutput {
  var output: VSOutput;
  var local_pos: vec2<f32>;

  local_pos = input.a_pos;
  output.pos = get_vertex_position(input.a_pos, common_slot);
  output.v_pos_aa = input.a_pos_aa;

  return output;
};
)";
}

std::string GetPathTextureVS() {
  return R"(
struct CommonSlot {
  mvp           : mat4x4<f32>,
  userTransform : mat4x4<f32>,
  extraInfo     : vec4<f32>,
};

fn get_vertex_position(a_pos: vec2<f32>, cs: CommonSlot) -> vec4<f32> {
  var pos: vec4<f32> = cs.mvp * cs.userTransform * vec4<f32>(a_pos, 0.0, 1.0);
  return vec4<f32>(pos.x, pos.y, cs.extraInfo[0] * pos.w, pos.w);
}

struct ImageBoundsInfo {
  bounds      : vec2<f32>,
  inv_matrix  : mat4x4<f32>,
};

@group(0) @binding(0) var<uniform> common_slot  : CommonSlot;
@group(0) @binding(1) var<uniform> image_bounds : ImageBoundsInfo;

struct VSInput {
  @location(0)  a_pos: vec2<f32>,
};

struct VSOutput {
  @builtin(position) pos: vec4<f32>,
  @location(0) f_frag_coord: vec2<f32>,
};

@vertex
fn vs_main(input: VSInput) -> VSOutput {
  var output: VSOutput;
  var local_pos: vec2<f32>;

  local_pos = input.a_pos;
  output.pos = get_vertex_position(input.a_pos, common_slot);

  {
    var mapped_pos  : vec2<f32>     = (image_bounds.inv_matrix * vec4<f32>(local_pos.xy, 0.0, 1.0)).xy;
    var mapped_lt   : vec2<f32>     = vec2<f32>(0.0, 0.0);
    var mapped_rb   : vec2<f32>     = image_bounds.bounds;
    var total_x     : f32           = mapped_rb.x - mapped_lt.x;
    var total_y     : f32           = mapped_rb.y - mapped_lt.y;
    var v_x         : f32           = (mapped_pos.x - mapped_lt.x) / total_x;
    var v_y         : f32           = (mapped_pos.y - mapped_lt.y) / total_y;
    output.f_frag_coord = vec2<f32>(v_x, v_y);
  }
  return output;
};

)";
}

std::string GetPathAATextureVS() {
  return R"(
struct CommonSlot {
  mvp           : mat4x4<f32>,
  userTransform : mat4x4<f32>,
  extraInfo     : vec4<f32>,
};

fn get_vertex_position(a_pos: vec2<f32>, cs: CommonSlot) -> vec4<f32> {
  var pos: vec4<f32> = cs.mvp * cs.userTransform * vec4<f32>(a_pos, 0.0, 1.0);
  return vec4<f32>(pos.x, pos.y, cs.extraInfo[0] * pos.w, pos.w);
}

struct ImageBoundsInfo {
  bounds      : vec2<f32>,
  inv_matrix  : mat4x4<f32>,
};
@group(0) @binding(0) var<uniform> common_slot  : CommonSlot;
@group(0) @binding(1) var<uniform> image_bounds : ImageBoundsInfo;

struct VSInput {
  @location(0)  a_pos: vec2<f32>,
  @location(1)  a_pos_aa: f32,
};

struct VSOutput {
  @builtin(position) pos: vec4<f32>,
  @location(0) f_frag_coord: vec2<f32>,
  @location(1) v_pos_aa: f32,
};

@vertex
fn vs_main(input: VSInput) -> VSOutput {
  var output: VSOutput;
  var local_pos: vec2<f32>;

  local_pos = input.a_pos;
  output.pos = get_vertex_position(input.a_pos, common_slot);
  output.v_pos_aa = input.a_pos_aa;
  {
    var mapped_pos  : vec2<f32>     = (image_bounds.inv_matrix * vec4<f32>(local_pos.xy, 0.0, 1.0)).xy;
    var mapped_lt   : vec2<f32>     = vec2<f32>(0.0, 0.0);
    var mapped_rb   : vec2<f32>     = image_bounds.bounds;
    var total_x     : f32           = mapped_rb.x - mapped_lt.x;
    var total_y     : f32           = mapped_rb.y - mapped_lt.y;
    var v_x         : f32           = (mapped_pos.x - mapped_lt.x) / total_x;
    var v_y         : f32           = (mapped_pos.y - mapped_lt.y) / total_y;
    output.f_frag_coord = vec2<f32>(v_x, v_y);
  }
  return output;
};

)";
}

std::string GetTessPathFillVS() {
  return R"(
struct CommonSlot {
  mvp           : mat4x4<f32>,
  userTransform : mat4x4<f32>,
  extraInfo     : vec4<f32>,
};

fn get_vertex_position(a_pos: vec2<f32>, cs: CommonSlot) -> vec4<f32> {
  var pos: vec4<f32> = cs.mvp * cs.userTransform * vec4<f32>(a_pos, 0.0, 1.0);
  return vec4<f32>(pos.x, pos.y, cs.extraInfo[0] * pos.w, pos.w);
}
  
@group(0) @binding(0) var<uniform> common_slot: CommonSlot;

struct VSInput {
  @location(0) index: f32,
  @location(1) p0p1: vec4<f32>,
  @location(2) p2p3: vec4<f32>,
  @location(3) fan_center: vec2<f32>,
  @location(4) index_offset: f32,
  @location(5) num_segments: f32,
};

struct VSOutput {
  @builtin(position) pos: vec4<f32>,
};

@vertex
fn vs_main(input: VSInput) -> VSOutput {
  var output: VSOutput;
  var local_pos: vec2<f32>;

  var pos: vec2<f32>;
  var global_index: f32 = input.index + input.index_offset;
  if input.index < 0.0 || global_index > input.num_segments {
    pos = input.fan_center;
  } else {
    var t: f32 = global_index / input.num_segments;
    var p0: vec2<f32> = input.p0p1.xy;
    var p1: vec2<f32> = input.p0p1.zw;
    var p2: vec2<f32> = input.p2p3.xy;
    var p3: vec2<f32> = input.p2p3.zw;

    var p01: vec2<f32> = mix(p0, p1, t);
    var p12: vec2<f32> = mix(p1, p2, t);
    var p23: vec2<f32> = mix(p2, p3, t);

    var p012: vec2<f32> = mix(p01, p12, t);
    var p123: vec2<f32> = mix(p12, p23, t);
    pos = mix(p012, p123, t);
  }

  local_pos = pos;
  output.pos = get_vertex_position(pos.xy, common_slot);
  return output;
};
)";
}

std::string GetTessPathStrokeVS() {
  return R"(
struct CommonSlot {
  mvp           : mat4x4<f32>,
  userTransform : mat4x4<f32>,
  extraInfo     : vec4<f32>,
};

fn get_vertex_position(a_pos: vec2<f32>, cs: CommonSlot) -> vec4<f32> {
  var pos: vec4<f32> = cs.mvp * cs.userTransform * vec4<f32>(a_pos, 0.0, 1.0);
  return vec4<f32>(pos.x, pos.y, cs.extraInfo[0] * pos.w, pos.w);
}

fn cubic_bezier_tangent(p0: vec2<f32>, p1: vec2<f32>, p2: vec2<f32>, p3: vec2<f32>, t: f32) -> vec2<f32> {
  var u: f32 = 1.0 - t;
  var tangent: vec2<f32> = 3.0 * u * u * (p1 - p0) +
                           6.0 * u * t * (p2 - p1) +
                           3.0 * t * t * (p3 - p2);

  let eps: f32 = 0.00024;
  let is_t0: bool = t < eps;
  let is_t1: bool = t > 1.0 - eps;

  if (is_t0 && p0.x == p1.x && p0.y == p1.y) {
    tangent = p2 - p0;
  } else if (is_t1 && p2.x == p3.x && p2.y == p3.y) {
    tangent = p3 - p1;
  }

  if (tangent.x == 0.0 && tangent.y == 0.0) {
    tangent = p3 - p0;
  }
  return tangent;
}

fn get_join_pos(index: i32, j0: vec2<f32>, j1: vec2<f32>, j2: vec2<f32>, j3: vec2<f32>) -> vec2<f32> {
  var points: array<vec2<f32>, 4> = array<vec2<f32>, 4>(j0, j1, j2, j3);
  let idx: u32 = u32(-index - 1);
  return points[idx];
}

@group(0) @binding(0) var<uniform> common_slot: CommonSlot;

struct VSInput {
  @location(0) index: f32,
  @location(1) offset : f32,
  @location(2) p0p1 : vec4<f32>,
  @location(3) p2p3 : vec4<f32>,
  @location(4) j0j1 : vec4<f32>,
  @location(5) j2j3 : vec4<f32>,
  @location(6) pack : vec4<f32>,
};

struct VSOutput {
  @builtin(position) pos: vec4<f32>,
};

@vertex
fn vs_main(input: VSInput) -> VSOutput {
  var output: VSOutput;
  var local_pos: vec2<f32>;

  var pos: vec2<f32>;
  var p0: vec2<f32> = input.p0p1.xy;
  var p1: vec2<f32> = input.p0p1.zw;
  var p2: vec2<f32> = input.p2p3.xy;
  var p3: vec2<f32> = input.p2p3.zw;
  var j0: vec2<f32> = input.j0j1.xy;
  var j1: vec2<f32> = input.j0j1.zw;
  var j2: vec2<f32> = input.j2j3.xy;
  var j3: vec2<f32> = input.j2j3.zw;

  var index_offset: f32 = input.pack.x;
  var num_segments: f32 = input.pack.y;
  var stroke_radius: f32 = input.pack.z;
  var is_circle: f32 = input.pack.w;

  var global_index: f32 = input.index + index_offset;
  if is_circle == 1.0 {
    var angle: f32 = input.offset * global_index / num_segments * 3.1415926;
    var dir: vec2<f32> = vec2<f32>(cos(angle), sin(angle));
    pos = p0 + dir * stroke_radius;
  } else if input.index < 0.0 {
    pos = get_join_pos(i32(input.index), j0, j1, j2, j3);
  } else if global_index > num_segments {
    pos = p3;
  } else {
    var t: f32 = global_index / num_segments;
    var p01: vec2<f32> = mix(p0, p1, t);
    var p12: vec2<f32> = mix(p1, p2, t);
    var p23: vec2<f32> = mix(p2, p3, t);

    var p012: vec2<f32> = mix(p01, p12, t);
    var p123: vec2<f32> = mix(p12, p23, t);
    pos = mix(p012, p123, t);

    var tangent: vec2<f32> = normalize(cubic_bezier_tangent(p0, p1, p2, p3, t));
    var norm: vec2<f32> = vec2<f32>(tangent.y, -tangent.x);
    pos = pos + norm.xy * stroke_radius * input.offset;
  }

  local_pos = pos;
  output.pos = get_vertex_position(pos.xy, common_slot);
  return output;
};
)";
}

std::string GetSolidColorFS() {
  return R"(
@group(1) @binding(0) var<uniform> uColor: vec4<f32>;

@fragment
fn fs_main() -> @location(0) vec4<f32> {
  var color : vec4<f32>;
  color = vec4<f32>(uColor.rgb * uColor.a, uColor.a);
  var mask_alpha: f32 = 1.0;
  return color;
}
)";
}

std::string GetSolidColorAAFS() {
  return R"(
@group(1) @binding(0) var<uniform> uColor: vec4<f32>;

struct FSInput {
  @location(0) v_pos_aa: f32,
};

@fragment
fn fs_main(input: FSInput) -> @location(0) vec4<f32> {
  var color : vec4<f32>;
  color = vec4<f32>(uColor.rgb * uColor.a, uColor.a);
  var mask_alpha: f32 = 1.0;
  mask_alpha = input.v_pos_aa;
  color = color * mask_alpha;
  return color;
}
)";
}

std::string GetSolidColorAAWithCFFS() {
  return R"(
struct MatrixFilterInfo
{
  matrix_add : vec4<f32>,
  matrix_mul : mat4x4<f32>,
};

@group(1) @binding(1) var<uniform> uMatrixFilterInfo : MatrixFilterInfo;
fn filter_color(input_color: vec4<f32>) -> vec4<f32>{
  if input_color.a > 0.0 {
    var temp: vec3<f32> = input_color.rgb / input_color.a;
    input_color = vec4<f32>(temp, input_color.a);
  }

  var color: vec4<f32> = uMatrixFilterInfo.matrix_mul * input_color + uMatrixFilterInfo.matrix_add;
  return vec4<f32>(color.rgb * color.a, color.a);
}

@group(1) @binding(0) var<uniform> uColor: vec4<f32>;

struct FSInput {
  @location(0) v_pos_aa: f32,
};

@fragment
fn fs_main(input: FSInput) -> @location(0) vec4<f32> {
  var color : vec4<f32>;
  color = vec4<f32>(uColor.rgb * uColor.a, uColor.a);
  color = filter_color(color);
  var mask_alpha: f32 = 1.0;
  mask_alpha = input.v_pos_aa;
  color = color * mask_alpha;
  return color;
}
)";
}

std::string GetSolidColorWithProgrammableBlendingFS() {
  return R"(
fn blend_overlay_component(s: vec2<f32>, d: vec2<f32>) -> f32 {
  if 2.0 * d.x <= d.y {
    return 2.0 * s.x * d.x;
  } else {
    return s.y * d.y - 2.0 * (d.y - d.x) * (s.y - s.x);
  }
}
fn blending(src: vec4<f32>, dst: vec4<f32>) -> vec4<f32> {
var result: vec4<f32>;

  result = vec4<f32>(blend_overlay_component(src.ra, dst.ra),
                     blend_overlay_component(src.ga, dst.ga),
                     blend_overlay_component(src.ba, dst.ba),
                     src.a + (1.0 - src.a) * dst.a);

  var extra: vec4<f32> = dst * (1.0 - src.a) + src * (1.0 - dst.a);
  extra.a = 0.0;
  result += extra;
      return result;
}

@group(1) @binding(0) var<uniform> uColor: vec4<f32>;

@fragment
fn fs_main(@color(0) dst_color: vec4<f32>) -> @location(0) vec4<f32> {
  var color : vec4<f32>;
  color = vec4<f32>(uColor.rgb * uColor.a, uColor.a);
  var mask_alpha: f32 = 1.0;
  color = mix(dst_color, blending(color, dst_color), mask_alpha);
  return color;
}
)";
}

std::string GetLinearGradientFS() {
  return R"(
struct GradientInfo {
  infos : vec4<i32>,
  colors: array<vec4<f32>, 2>,
  global_alpha: f32,
  flags: i32,
};

fn remap_float_tile(t: f32, tile_mode: i32) -> f32 {
  if tile_mode == 0 {
    return clamp(t, 0.0, 1.0);
  } else if tile_mode == 1 {
    return fract(t);
  } else if tile_mode == 2 {
    var t1: f32 = t - 1.0;
    var t2: f32 = t1 - 2.0 * floor(t1 / 2.0) - 1.0;
    return abs(t2);
  }
  return t;
}

@group(1) @binding(0) var<uniform> gradient_info    : GradientInfo;

fn get_stop(index: i32) -> f32 {
  var colorCount: i32 = gradient_info.infos.x;
  var step: f32 = 1.0 / f32(colorCount - 1);
  return step * f32(index);
}

fn lerp_color(current: f32) -> vec4<f32> {
  return mix(gradient_info.colors[0], gradient_info.colors[1], current);
}

fn calculate_gradient_color(t: f32) -> vec4<f32> {
  if gradient_info.infos.z == 3 && (t < 0.0 || t >= 1.0) {
    return vec4<f32>(0.0, 0.0, 0.0, 0.0);
  }
  var t1: f32 = remap_float_tile(t, gradient_info.infos.z);
  return lerp_color(t1);
}

fn generate_gradient_color(v_pos: vec2<f32>) -> vec4<f32> {
  var cs: vec2<f32> = v_pos - linear_pts.xy;
  var se: vec2<f32> = linear_pts.zw - linear_pts.xy;
  var t: f32 = dot(cs, se) / dot(se, se);
  var color: vec4<f32> = calculate_gradient_color(t);
  if gradient_info.flags == 0 {
    color = vec4<f32>(color.xyz * color.w, color.w);
  }
  color = vec4<f32>(clamp(color.xyz, vec3<f32>(0.0), vec3<f32>(color.w)), color.w);
  return color * gradient_info.global_alpha;
}

@group(1) @binding(1) var<uniform> linear_pts       : vec4<f32>;

struct FSInput {
  @location(0) f_param_pos: vec2<f32>,
};

@fragment
fn fs_main(input: FSInput) -> @location(0) vec4<f32> {
  var color : vec4<f32>;
  color = generate_gradient_color(input.f_param_pos);
  var mask_alpha: f32 = 1.0;
  return color;
}
)";
}

std::string GetLinearGradientAAFS() {
  return R"(
struct GradientInfo {
  infos : vec4<i32>,
  colors: array<vec4<f32>, 2>,
  global_alpha: f32,
  flags: i32,
};

fn remap_float_tile(t: f32, tile_mode: i32) -> f32 {
  if tile_mode == 0 {
    return clamp(t, 0.0, 1.0);
  } else if tile_mode == 1 {
    return fract(t);
  } else if tile_mode == 2 {
    var t1: f32 = t - 1.0;
    var t2: f32 = t1 - 2.0 * floor(t1 / 2.0) - 1.0;
    return abs(t2);
  }
  return t;
}

@group(1) @binding(0) var<uniform> gradient_info    : GradientInfo;

fn get_stop(index: i32) -> f32 {
  var colorCount: i32 = gradient_info.infos.x;
  var step: f32 = 1.0 / f32(colorCount - 1);
  return step * f32(index);
}

fn lerp_color(current: f32) -> vec4<f32> {
  return mix(gradient_info.colors[0], gradient_info.colors[1], current);
}

fn calculate_gradient_color(t: f32) -> vec4<f32> {
  if gradient_info.infos.z == 3 && (t < 0.0 || t >= 1.0) {
    return vec4<f32>(0.0, 0.0, 0.0, 0.0);
  }
  var t1: f32 = remap_float_tile(t, gradient_info.infos.z);
  return lerp_color(t1);
}

fn generate_gradient_color(v_pos: vec2<f32>) -> vec4<f32> {
  var cs: vec2<f32> = v_pos - linear_pts.xy;
  var se: vec2<f32> = linear_pts.zw - linear_pts.xy;
  var t: f32 = dot(cs, se) / dot(se, se);
  var color: vec4<f32> = calculate_gradient_color(t);
  if gradient_info.flags == 0 {
    color = vec4<f32>(color.xyz * color.w, color.w);
  }
  color = vec4<f32>(clamp(color.xyz, vec3<f32>(0.0), vec3<f32>(color.w)), color.w);
  return color * gradient_info.global_alpha;
}

@group(1) @binding(1) var<uniform> linear_pts       : vec4<f32>;

struct FSInput {
  @location(0) f_param_pos: vec2<f32>,
  @location(1) v_pos_aa: f32,
};

@fragment
fn fs_main(input: FSInput) -> @location(0) vec4<f32> {
  var color : vec4<f32>;
  color = generate_gradient_color(input.f_param_pos);
  var mask_alpha: f32 = 1.0;
  mask_alpha = input.v_pos_aa;
  color = color * mask_alpha;
  return color;
}
)";
}

std::string GetTextureFS() {
  return R"(
fn remap_float_tile(t: f32, tile_mode: i32) -> f32 {
  if tile_mode == 0 {
    return clamp(t, 0.0, 1.0);
  } else if tile_mode == 1 {
    return fract(t);
  } else if tile_mode == 2 {
    var t1: f32 = t - 1.0;
    var t2: f32 = t1 - 2.0 * floor(t1 / 2.0) - 1.0;

    return abs(t2);
  }
  return t;
}

struct ImageColorInfo {
  infos           : vec3<i32>,
  global_alpha    : f32,
};

@group(1) @binding(0) var<uniform>  image_color_info    : ImageColorInfo;
@group(1) @binding(1) var           uSampler            : sampler;
@group(1) @binding(2) var           uTexture            : texture_2d<f32>;

struct FSInput {
  @location(0) f_frag_coord: vec2<f32>,
};

@fragment
fn fs_main(input: FSInput) -> @location(0) vec4<f32> {
  var color : vec4<f32>;
  var frag_coord: vec2<f32> = input.f_frag_coord;
  var uv  : vec2<f32> = frag_coord;

  uv.x = remap_float_tile(uv.x, image_color_info.infos.y);
  uv.y = remap_float_tile(uv.y, image_color_info.infos.z);

  color = textureSample(uTexture, uSampler, uv);

  if (image_color_info.infos.y == 3 && (frag_coord.x < 0.0 || frag_coord.x >= 1.0)) || (image_color_info.infos.z == 3 && (frag_coord.y < 0.0 || frag_coord.y >= 1.0))
  {
    color = vec4<f32>(0.0, 0.0, 0.0, 0.0);
  }

  if image_color_info.infos.x == 3 {
    color = vec4<f32>(color.xyz * color.w, color.w);
  }

  color *= image_color_info.global_alpha;

  var mask_alpha: f32 = 1.0;
  return color;
}
)";
}

std::string GetTextureColorSpaceDecodeFS() {
  return R"(
fn remap_float_tile(t: f32, tile_mode: i32) -> f32 {
  if tile_mode == 0 {
    return clamp(t, 0.0, 1.0);
  } else if tile_mode == 1 {
    return fract(t);
  } else if tile_mode == 2 {
    var t1: f32 = t - 1.0;
    var t2: f32 = t1 - 2.0 * floor(t1 / 2.0) - 1.0;

    return abs(t2);
  }
  return t;
}

struct ImageColorInfo {
  infos           : vec3<i32>,
  global_alpha    : f32,
  cs_flags        : vec3<i32>,
  cs_tf0          : vec4<f32>,
  cs_tf1          : vec3<f32>,
  cs_gamut        : mat4x4<f32>,
  cs_enc_tf0      : vec4<f32>,
  cs_enc_tf1      : vec3<f32>,
};

// Color space conversion stages, selected at runtime by cs_flags:
// x: decode the source signal to linear, y: move between gamuts,
// z: encode to the target signal (1 = the constant sRGB curve,
// 2 = parametric). The parametric curve evaluates either direction;
// the parameters are passed as arguments because the uniforms are
// declared after the functions in the generated shader.
fn cs_eval_tf_channel(x: f32, tf0: vec4<f32>, tf1: vec3<f32>) -> f32 {
    if (x < tf1.x) {
        if (tf0.w == 0.0 && tf1.z == 0.0) {
            // Pure power curve: mirror the power branch for negative
            // inputs so extended-range colors keep their sign.
            return -pow(-x, tf0.x);
        }
        return tf0.w * x + tf1.z;
    }
    return pow(max(tf0.y * x + tf0.z, 0.0), tf0.x) + tf1.y;
}

@group(1) @binding(0) var<uniform>  image_color_info    : ImageColorInfo;
@group(1) @binding(1) var           uSampler            : sampler;
@group(1) @binding(2) var           uTexture            : texture_2d<f32>;

struct FSInput {
  @location(0) f_frag_coord: vec2<f32>,
};

@fragment
fn fs_main(input: FSInput) -> @location(0) vec4<f32> {
  var color : vec4<f32>;
  var frag_coord: vec2<f32> = input.f_frag_coord;
  var uv  : vec2<f32> = frag_coord;

  uv.x = remap_float_tile(uv.x, image_color_info.infos.y);
  uv.y = remap_float_tile(uv.y, image_color_info.infos.z);

  color = textureSample(uTexture, uSampler, uv);

  if (image_color_info.infos.y == 3 && (frag_coord.x < 0.0 || frag_coord.x >= 1.0)) || (image_color_info.infos.z == 3 && (frag_coord.y < 0.0 || frag_coord.y >= 1.0))
  {
    color = vec4<f32>(0.0, 0.0, 0.0, 0.0);
  }

  {
    var cs_rgb: vec3<f32> = color.xyz;
    if (image_color_info.infos.x != 3 && color.w > 0.0) {
      cs_rgb = cs_rgb / color.w;
    }
    if (image_color_info.cs_flags.x == 1) {
      cs_rgb = vec3<f32>(
          cs_eval_tf_channel(cs_rgb.r, image_color_info.cs_tf0, image_color_info.cs_tf1),
          cs_eval_tf_channel(cs_rgb.g, image_color_info.cs_tf0, image_color_info.cs_tf1),
          cs_eval_tf_channel(cs_rgb.b, image_color_info.cs_tf0, image_color_info.cs_tf1));
    }
    if (image_color_info.cs_flags.y == 1) {
      cs_rgb = (image_color_info.cs_gamut * vec4<f32>(cs_rgb, 1.0)).xyz;
    }
    if (image_color_info.cs_flags.z == 1) {
      cs_rgb = vec3<f32>(
          cs_eval_tf_channel(cs_rgb.r, image_color_info.cs_enc_tf0, image_color_info.cs_enc_tf1),
          cs_eval_tf_channel(cs_rgb.g, image_color_info.cs_enc_tf0, image_color_info.cs_enc_tf1),
          cs_eval_tf_channel(cs_rgb.b, image_color_info.cs_enc_tf0, image_color_info.cs_enc_tf1));
    }
    // Clamp before re-premultiplying: out-of-gamut conversions exceed
    // [0,1], and the blend path needs canonical premultiplied channels
    // (RGB <= A). Same domain and clamp as the CPU sampler, so both
    // pipelines display extended-range colors identically.
    cs_rgb = clamp(cs_rgb, vec3<f32>(0.0), vec3<f32>(1.0));
    // Re-premultiplying needs no divide guard: multiplying by alpha is
    // safe at zero, and curves with a non-zero black point would
    // otherwise leak their offset into fully transparent pixels.
    if (image_color_info.infos.x != 3) {
      cs_rgb = cs_rgb * color.w;
    }
    color = vec4<f32>(cs_rgb, color.w);
  }

  if image_color_info.infos.x == 3 {
    color = vec4<f32>(color.xyz * color.w, color.w);
  }

  color *= image_color_info.global_alpha;

  var mask_alpha: f32 = 1.0;
  return color;
}
)";
}

std::string GetTextureAAFS() {
  return R"(
fn remap_float_tile(t: f32, tile_mode: i32) -> f32 {
  if tile_mode == 0 {
    return clamp(t, 0.0, 1.0);
  } else if tile_mode == 1 {
    return fract(t);
  } else if tile_mode == 2 {
    var t1: f32 = t - 1.0;
    var t2: f32 = t1 - 2.0 * floor(t1 / 2.0) - 1.0;
    return abs(t2);
  }
  return t;
}

struct ImageColorInfo {
  infos           : vec3<i32>,
  global_alpha    : f32,
};

@group(1) @binding(0) var<uniform>  image_color_info    : ImageColorInfo;
@group(1) @binding(1) var           uSampler            : sampler;
@group(1) @binding(2) var           uTexture            : texture_2d<f32>;

struct FSInput {
  @location(0) f_frag_coord: vec2<f32>,
  @location(1) v_pos_aa: f32,
};

@fragment
fn fs_main(input: FSInput) -> @location(0) vec4<f32> {
  var color : vec4<f32>;
  var frag_coord: vec2<f32> = input.f_frag_coord;
  var uv  : vec2<f32> = frag_coord;

  uv.x = remap_float_tile(uv.x, image_color_info.infos.y);
  uv.y = remap_float_tile(uv.y, image_color_info.infos.z);

  color = textureSample(uTexture, uSampler, uv);

  if (image_color_info.infos.y == 3 && (frag_coord.x < 0.0 || frag_coord.x >= 1.0)) || (image_color_info.infos.z == 3 && (frag_coord.y < 0.0 || frag_coord.y >= 1.0))
  {
    color = vec4<f32>(0.0, 0.0, 0.0, 0.0);
  }



  if image_color_info.infos.x == 3 {
    color = vec4<f32>(color.xyz * color.w, color.w);
  }

  color *= image_color_info.global_alpha;

  var mask_alpha: f32 = 1.0;
  mask_alpha = input.v_pos_aa;
  color = color * mask_alpha;
  return color;
}
)";
}

std::string GetRRectGeometryVS() {
  return R"(
struct CommonSlot {
    mvp           : mat4x4<f32>,
    userTransform : mat4x4<f32>,
    extraInfo     : vec4<f32>,
};

fn get_vertex_position(a_pos: vec2<f32>, cs: CommonSlot) -> vec4<f32> {
    var pos: vec4<f32> = cs.mvp * cs.userTransform * vec4<f32>(a_pos, 0.0, 1.0);
    return vec4<f32>(pos.x, pos.y, cs.extraInfo[0] * pos.w, pos.w);
}
  
// 0 => (-1, -1)
// 1 => ( 1, -1)
// 2 => ( 1,  1)
// 3 => (-1,  1)
fn get_corner_sign(corner_idx: i32) -> vec2<f32> {
  let x: f32 = f32(((corner_idx + 1) & 2) - 1);
  let y: f32 = f32((corner_idx & 2) - 1);
  return vec2<f32>(x, y);
}

fn inverse_grid_length(g: vec2<f32>, j : mat2x2<f32>) -> f32 {
  // j is the device-to-local Jacobian; g is a local row gradient.
  var grid: vec2<f32> = g * j;
  return 1.0 / sqrt(dot(grid, grid));
}

fn in_corner_region(pos_to_corner: vec2<f32>, corner_sign: vec2<f32>) -> bool {
  let p_sign: vec2<f32> = sign(pos_to_corner);
  let s: vec2<f32> = p_sign * corner_sign;
  return s.x > 0.0 && s.y > 0.0;
}
@group(0) @binding(0) var<uniform> common_slot  : CommonSlot;

struct VSInput {
  @location(0)  packed_data   :   vec4<f32>,
  @location(1)  rect          :   vec4<f32>,
  @location(2)  radii         :   vec2<f32>,
  @location(3)  stroke        :   vec2<f32>,
  @location(4)  j             :   vec4<f32>,
  @location(5)  transform0    :   vec4<f32>,
  @location(6)  transform1    :   vec2<f32>,
  @location(7)  color         :   vec4<f32>,
};

struct VSOutput {
  @builtin(position) pos: vec4<f32>,
  @location(0) f_color: vec4<f32>,
  @location(1) v_fs_packed: vec4<f32>,
  @location(2) v_rect: vec4<f32>,
  @location(3) v_radii: vec2<f32>,
  @location(4) v_stroke: vec2<f32>,
  @location(5) v_j: vec4<f32>,
  @location(6) v_inv_grid: vec2<f32>,

};

@vertex
fn vs_main(input: VSInput) -> VSOutput {
  var output: VSOutput;
  var local_pos: vec2<f32>;

  var offset: vec2<f32> = input.packed_data.xy;
  var corner_and_outside: i32 = i32(input.packed_data.z);
  var corner_idx: i32 = corner_and_outside & 0x3;
  var outside: f32 = f32(corner_and_outside >> 2);
  var region: f32 = input.packed_data.w;

  var corner_sign: vec2<f32> = get_corner_sign(corner_idx);
  var rect_x: vec4<f32> = input.rect.xzzx;
  var rect_y: vec4<f32> = input.rect.yyww;
  var center: vec2<f32> = (input.rect.xy + input.rect.zw) * 0.5;
  var harf_wh: vec2<f32> = center - input.rect.xy;
  var j: mat2x2<f32> = mat2x2<f32>(input.j.xy, input.j.zw);
  // Bound the inverse-mapped device AA square without signed cancellation.
  var aa: vec2<f32> = abs(j[0]) + abs(j[1]);
  var stroke_vec: vec2<f32> = vec2<f32>(input.stroke.x);

  var r_outer: vec2<f32> = harf_wh + stroke_vec + aa;
  var r_inner: vec2<f32> = max(harf_wh - stroke_vec - aa, vec2<f32>(0.0));
  var r_core: vec2<f32> = harf_wh - input.radii;

  var diff: vec2<f32> = input.radii - (stroke_vec + aa);


  let mask_outside: f32 = outside;
  let mask_diff: vec2<f32> = vec2<f32>(
    select(0.0, 1.0, diff.x < 0.0),
    select(0.0, 1.0, diff.y < 0.0)
  );

  var r1: vec2<f32> = mix(r_inner, r_outer, vec2<f32>(mask_outside));
  var r2: vec2<f32> = mix(r_core, r_inner, mask_diff);
  var r_final: vec2<f32> = mix(r2, r1, offset);

  var pos: vec2<f32> = center + corner_sign * r_final;

  let is_center: bool = input.stroke.x == 0.0 && region > 0.0;
  if (is_center) {
    pos = center;
  }

  var inv_grid: vec2<f32> = vec2<f32>(
    inverse_grid_length(vec2<f32>(1.0, 0.0), j),
    inverse_grid_length(vec2<f32>(0.0, 1.0), j)
  );

  local_pos = pos;
  var fs_packed : vec4<f32> = vec4<f32>(local_pos, f32(corner_idx), region);
  var transform: mat4x4<f32> = mat4x4<f32>(
    input.transform0.x, input.transform0.y, 0.0, 0.0,
    input.transform0.z, input.transform0.w, 0.0, 0.0, 
                   0.0,                0.0, 1.0, 0.0, 
    input.transform1.x, input.transform1.y, 0.0, 1.0
  );
  var common_slot_clone: CommonSlot = common_slot;
  common_slot_clone.userTransform = transform;
  output.pos = get_vertex_position(pos, common_slot_clone);
  output.v_fs_packed = fs_packed;
  output.v_rect = input.rect;
  output.v_radii = input.radii;
  output.v_stroke = input.stroke;
  output.v_j = vec4<f32>(j[0], j[1]);
  output.v_inv_grid = inv_grid;
  output.f_color = input.color;
  return output;
};
)";
}

std::string GetSolidColorRRectFS() {
  return R"(
fn inverse_grid_length(g: vec2<f32>, j : mat2x2<f32>) -> f32 {
  // j is the device-to-local Jacobian; g is a local row gradient.
  var grid: vec2<f32> = g * j;
  return 1.0 / sqrt(dot(grid, grid));
}
    
fn ellipse_sdf(p: vec2<f32>,ab: vec2<f32>, j:mat2x2<f32>) -> f32 {
  var inv_a2b2: vec2<f32> = 1.0 / (ab * ab);
  var x2y2: vec2<f32> = p * p;
  var k1: f32 = dot(x2y2, inv_a2b2) - 1.0;
  var k2: f32 = inverse_grid_length(2.0 * p * inv_a2b2, j);
  return k1 * k2;
}

fn linearstep(edge0: f32, edge1: f32, x: f32) -> f32 {
  return clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0);
}
 
// 0 => (-1, -1)
// 1 => ( 1, -1)
// 2 => ( 1,  1)
// 3 => (-1,  1)
fn get_corner_sign(corner_idx: i32) -> vec2<f32> {
  let x: f32 = f32(((corner_idx + 1) & 2) - 1);
  let y: f32 = f32((corner_idx & 2) - 1);
  return vec2<f32>(x, y);
}

fn in_corner_region(pos_to_corner: vec2<f32>, corner_sign: vec2<f32>) -> bool {
  let p_sign: vec2<f32> = sign(pos_to_corner);
  let s: vec2<f32> = p_sign * corner_sign;
  return s.x > 0.0 && s.y > 0.0;
}

fn calculate_mask_alpha(v_pos: vec2<f32>, corner_idx: i32, v_region: f32, v_rect: vec4<f32>, v_radii: vec2<f32>, v_stroke: vec2<f32>, v_j: vec4<f32>, v_inv_grid: vec2<f32>) -> f32 {
  // Zero is shared with AA edges and can interpolate slightly positive.
  // Leave a small region margin before taking the opaque shortcut.
  if (v_region > 0.01 && v_stroke.x == 0.0) {
    return 1.0;
  } else {
    var alpha: f32 = 0.0;
    var d_inner: f32 = 1.0;
    let is_rect: bool = v_radii.x == 0.0 && v_radii.y == 0.0;
    var j : mat2x2<f32> = mat2x2<f32>(v_j.xy, v_j.zw);
    var edge_distances : vec4<f32> = v_rect - vec4<f32>(v_pos, v_pos);
    edge_distances.zw = -edge_distances.zw;
    var outer_distances: vec4<f32> = edge_distances - v_stroke.x;
    var max_outer_d2 : vec2<f32> = max(outer_distances.xy, outer_distances.zw);
    var need_handle_join : bool = v_stroke.x > 0.0 && is_rect &&
                                  max_outer_d2.x > -v_stroke.x &&
                                  max_outer_d2.y > -v_stroke.x;

    max_outer_d2 = max_outer_d2 * v_inv_grid;
    var d_outer: f32 = max(max_outer_d2.x, max_outer_d2.y);

    if v_stroke.x > 0.0 {
      var inner_distances: vec4<f32> = edge_distances + v_stroke.x;
      var max_inner_d2 : vec2<f32> = max(inner_distances.xy, inner_distances.zw);
      max_inner_d2 = max_inner_d2 * v_inv_grid;
      d_inner = max(max_inner_d2.x, max_inner_d2.y);
    }
      
    // corner_idx is valid only if v_reion < 0.0
    if (v_region < 0.0) {
      var core_rect: vec4<f32> = vec4<f32>(v_rect.xy + v_radii, v_rect.zw - v_radii);
      var core_rect_x: vec4<f32> = core_rect.xzzx;
      var core_rect_y: vec4<f32> = core_rect.yyww;
      var corner_origin: vec2<f32> = vec2<f32>(core_rect_x[corner_idx], core_rect_y[corner_idx]);
      var pos_to_corner: vec2<f32> = v_pos - corner_origin;
      var corner_sign: vec2<f32> = get_corner_sign(corner_idx);
      var in_corner: bool = in_corner_region(pos_to_corner, corner_sign);
      var may_has_round_corner: bool = in_corner && !is_rect;
      var needs_handle_inner_ellipse: bool = may_has_round_corner && v_stroke.x > 0.0;
      var needs_handle_outer_ellipse: bool = may_has_round_corner || (v_stroke.y == 1.0 && need_handle_join);
      let needs_handle_bevel: bool = v_stroke.y == 2.0 && need_handle_join;

      if needs_handle_bevel {
        var pos_to_corner_abs: vec2<f32> = abs(pos_to_corner);
        var d_outer_bevel: f32 = pos_to_corner_abs.x + pos_to_corner_abs.y - v_stroke.x;
        d_outer_bevel = d_outer_bevel * inverse_grid_length(corner_sign ,j);
        d_outer = max(d_outer,  d_outer_bevel);
      }
    

      if needs_handle_outer_ellipse {
        d_outer = max(ellipse_sdf(pos_to_corner, v_radii + vec2<f32>(v_stroke.x), j), d_outer);
      }
                           
      if needs_handle_inner_ellipse {
        d_inner = max(ellipse_sdf(pos_to_corner, v_radii - vec2<f32>(v_stroke.x), j), d_inner);
      }
    }
  
    // Subtract the hole's coverage so overlapping AA ramps preserve thin strokes.
    alpha = clamp(linearstep(0.5, -0.5, d_outer) - linearstep(0.5, -0.5, d_inner), 0.0, 1.0);
    return alpha;
  }
}

struct FSInput {
  @location(0) f_color: vec4<f32>,
  @location(1) v_fs_packed: vec4<f32>,
  @location(2) v_rect: vec4<f32>,
  @location(3) v_radii: vec2<f32>,
  @location(4) v_stroke: vec2<f32>,
  @location(5) v_j: vec4<f32>,
  @location(6) v_inv_grid: vec2<f32>,

};

@fragment
fn fs_main(input: FSInput) -> @location(0) vec4<f32> {
  var color : vec4<f32>;
  color = vec4<f32>(input.f_color.rgb * input.f_color.a, input.f_color.a);
  var mask_alpha: f32 = 1.0;
  mask_alpha = calculate_mask_alpha(input.v_fs_packed.xy, i32(round(input.v_fs_packed.z)), input.v_fs_packed.w, input.v_rect, input.v_radii, input.v_stroke, input.v_j, input.v_inv_grid);
  color = color * mask_alpha;
  return color;
}
)";
}

std::string GetRRectGeometryGradientVS() {
  return R"(
struct CommonSlot {
    mvp           : mat4x4<f32>,
    userTransform : mat4x4<f32>,
    extraInfo     : vec4<f32>,
};

fn get_vertex_position(a_pos: vec2<f32>, cs: CommonSlot) -> vec4<f32> {
    var pos: vec4<f32> = cs.mvp * cs.userTransform * vec4<f32>(a_pos, 0.0, 1.0);
    return vec4<f32>(pos.x, pos.y, cs.extraInfo[0] * pos.w, pos.w);
}

// 0 => (-1, -1)
// 1 => ( 1, -1)
// 2 => ( 1,  1)
// 3 => (-1,  1)
fn get_corner_sign(corner_idx: i32) -> vec2<f32> {
  let x: f32 = f32(((corner_idx + 1) & 2) - 1);
  let y: f32 = f32((corner_idx & 2) - 1);
  return vec2<f32>(x, y);
}

fn inverse_grid_length(g: vec2<f32>, j : mat2x2<f32>) -> f32 {
  // j is the device-to-local Jacobian; g is a local row gradient.
  var grid: vec2<f32> = g * j;
  return 1.0 / sqrt(dot(grid, grid));
}

fn in_corner_region(pos_to_corner: vec2<f32>, corner_sign: vec2<f32>) -> bool {
  let p_sign: vec2<f32> = sign(pos_to_corner);
  let s: vec2<f32> = p_sign * corner_sign;
  return s.x > 0.0 && s.y > 0.0;
}
@group(0) @binding(0) var<uniform> common_slot  : CommonSlot;
@group(0) @binding(1) var<uniform> inv_matrix   : mat4x4<f32>;
struct VSInput {
  @location(0)  packed_data   :   vec4<f32>,
  @location(1)  rect          :   vec4<f32>,
  @location(2)  radii         :   vec2<f32>,
  @location(3)  stroke        :   vec2<f32>,
  @location(4)  j             :   vec4<f32>,
  @location(5)  transform0    :   vec4<f32>,
  @location(6)  transform1    :   vec2<f32>,
  @location(7)  color         :   vec4<f32>,
};

struct VSOutput {
  @builtin(position) pos: vec4<f32>,
  @location(0) f_param_pos: vec2<f32>,
  @location(1) v_fs_packed: vec4<f32>,
  @location(2) v_rect: vec4<f32>,
  @location(3) v_radii: vec2<f32>,
  @location(4) v_stroke: vec2<f32>,
  @location(5) v_j: vec4<f32>,
  @location(6) v_inv_grid: vec2<f32>,
};

@vertex
fn vs_main(input: VSInput) -> VSOutput {
  var output: VSOutput;
  var local_pos: vec2<f32>;

  var offset: vec2<f32> = input.packed_data.xy;
  var corner_and_outside: i32 = i32(input.packed_data.z);
  var corner_idx: i32 = corner_and_outside & 0x3;
  var outside: f32 = f32(corner_and_outside >> 2);
  var region: f32 = input.packed_data.w;

  var corner_sign: vec2<f32> = get_corner_sign(corner_idx);
  var rect_x: vec4<f32> = input.rect.xzzx;
  var rect_y: vec4<f32> = input.rect.yyww;
  var center: vec2<f32> = (input.rect.xy + input.rect.zw) * 0.5;
  var harf_wh: vec2<f32> = center - input.rect.xy;
  var j: mat2x2<f32> = mat2x2<f32>(input.j.xy, input.j.zw);
  // Bound the inverse-mapped device AA square without signed cancellation.
  var aa: vec2<f32> = abs(j[0]) + abs(j[1]);
  var stroke_vec: vec2<f32> = vec2<f32>(input.stroke.x);

  var r_outer: vec2<f32> = harf_wh + stroke_vec + aa;
  var r_inner: vec2<f32> = max(harf_wh - stroke_vec - aa, vec2<f32>(0.0));
  var r_core: vec2<f32> = harf_wh - input.radii;

  var diff: vec2<f32> = input.radii - (stroke_vec + aa);


  let mask_outside: f32 = outside;
  let mask_diff: vec2<f32> = vec2<f32>(
    select(0.0, 1.0, diff.x < 0.0),
    select(0.0, 1.0, diff.y < 0.0)
  );

  var r1: vec2<f32> = mix(r_inner, r_outer, vec2<f32>(mask_outside));
  var r2: vec2<f32> = mix(r_core, r_inner, mask_diff);
  var r_final: vec2<f32> = mix(r2, r1, offset);

  var pos: vec2<f32> = center + corner_sign * r_final;

  let is_center: bool = input.stroke.x == 0.0 && region > 0.0;
  if (is_center) {
    pos = center;
  }

  var inv_grid: vec2<f32> = vec2<f32>(
    inverse_grid_length(vec2<f32>(1.0, 0.0), j),
    inverse_grid_length(vec2<f32>(0.0, 1.0), j)
  );

  local_pos = pos;
  var fs_packed : vec4<f32> = vec4<f32>(local_pos, f32(corner_idx), region);
  var transform: mat4x4<f32> = mat4x4<f32>(
    input.transform0.x, input.transform0.y, 0.0, 0.0,
    input.transform0.z, input.transform0.w, 0.0, 0.0, 
                   0.0,                0.0, 1.0, 0.0, 
    input.transform1.x, input.transform1.y, 0.0, 1.0
  );
  var common_slot_clone: CommonSlot = common_slot;
  common_slot_clone.userTransform = transform;
  output.pos = get_vertex_position(pos, common_slot_clone);
  output.v_fs_packed = fs_packed;
  output.v_rect = input.rect;
  output.v_radii = input.radii;
  output.v_stroke = input.stroke;
  output.v_j = vec4<f32>(j[0], j[1]);
  output.v_inv_grid = inv_grid;
  output.f_param_pos = (inv_matrix * vec4<f32>(local_pos.xy, 0.0, 1.0)).xy;
  return output;
};

)";
}

std::string GetLinearGradientRRectFS() {
  return R"(
struct GradientInfo {
  infos : vec4<i32>,
  colors: array<vec4<f32>, 2>,
  global_alpha: f32,
  flags: i32,
};

fn remap_float_tile(t: f32, tile_mode: i32) -> f32 {
  if tile_mode == 0 {
    return clamp(t, 0.0, 1.0);
  } else if tile_mode == 1 {
    return fract(t);
  } else if tile_mode == 2 {
    var t1: f32 = t - 1.0;
    var t2: f32 = t1 - 2.0 * floor(t1 / 2.0) - 1.0;

    return abs(t2);
  }
  return t;
}

@group(1) @binding(0) var<uniform> gradient_info    : GradientInfo;

fn get_stop(index: i32) -> f32 {
  var colorCount: i32 = gradient_info.infos.x;
  var step: f32 = 1.0 / f32(colorCount - 1);
  return step * f32(index);
}

fn lerp_color(current: f32) -> vec4<f32> {
  return mix(gradient_info.colors[0], gradient_info.colors[1], current);
}

fn calculate_gradient_color(t: f32) -> vec4<f32> {
  if gradient_info.infos.z == 3 && (t < 0.0 || t >= 1.0) {
      return vec4<f32>(0.0, 0.0, 0.0, 0.0);
  }

  var t1: f32 = remap_float_tile(t, gradient_info.infos.z);

  return lerp_color(t1);
}

fn generate_gradient_color(v_pos: vec2<f32>) -> vec4<f32> {
  var cs: vec2<f32> = v_pos - linear_pts.xy;
  var se: vec2<f32> = linear_pts.zw - linear_pts.xy;

  var t: f32 = dot(cs, se) / dot(se, se);

  var color: vec4<f32> = calculate_gradient_color(t);
  if gradient_info.flags == 0 {
    color = vec4<f32>(color.xyz * color.w, color.w);
  }
  color = vec4<f32>(clamp(color.xyz, vec3<f32>(0.0), vec3<f32>(color.w)), color.w);
  return color * gradient_info.global_alpha;
}

fn inverse_grid_length(g: vec2<f32>, j : mat2x2<f32>) -> f32 {
  // j is the device-to-local Jacobian; g is a local row gradient.
  var grid: vec2<f32> = g * j;
  return 1.0 / sqrt(dot(grid, grid));
}

fn ellipse_sdf(p: vec2<f32>,ab: vec2<f32>, j:mat2x2<f32>) -> f32 {
  var inv_a2b2: vec2<f32> = 1.0 / (ab * ab);
  var x2y2: vec2<f32> = p * p;
  var k1: f32 = dot(x2y2, inv_a2b2) - 1.0;
  var k2: f32 = inverse_grid_length(2.0 * p * inv_a2b2, j);
  return k1 * k2;
}

fn linearstep(edge0: f32, edge1: f32, x: f32) -> f32 {
  return clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0);
}

// 0 => (-1, -1)
// 1 => ( 1, -1)
// 2 => ( 1,  1)
// 3 => (-1,  1)
fn get_corner_sign(corner_idx: i32) -> vec2<f32> {
  let x: f32 = f32(((corner_idx + 1) & 2) - 1);
  let y: f32 = f32((corner_idx & 2) - 1);
  return vec2<f32>(x, y);
}

fn in_corner_region(pos_to_corner: vec2<f32>, corner_sign: vec2<f32>) -> bool {
  let p_sign: vec2<f32> = sign(pos_to_corner);
  let s: vec2<f32> = p_sign * corner_sign;
  return s.x > 0.0 && s.y > 0.0;
}

fn calculate_mask_alpha(v_pos: vec2<f32>, corner_idx: i32, v_region: f32, v_rect: vec4<f32>, v_radii: vec2<f32>, v_stroke: vec2<f32>, v_j: vec4<f32>, v_inv_grid: vec2<f32>) -> f32 {
  // Zero is shared with AA edges and can interpolate slightly positive.
  // Leave a small region margin before taking the opaque shortcut.
  if (v_region > 0.01 && v_stroke.x == 0.0) {
    return 1.0;
  } else {
    var alpha: f32 = 0.0;
    var d_inner: f32 = 1.0;
    let is_rect: bool = v_radii.x == 0.0 && v_radii.y == 0.0;
    var j : mat2x2<f32> = mat2x2<f32>(v_j.xy, v_j.zw);
    var edge_distances : vec4<f32> = v_rect - vec4<f32>(v_pos, v_pos);
    edge_distances.zw = -edge_distances.zw;
    var outer_distances: vec4<f32> = edge_distances - v_stroke.x;
    var max_outer_d2 : vec2<f32> = max(outer_distances.xy, outer_distances.zw);
    var need_handle_join : bool = v_stroke.x > 0.0 && is_rect &&
                                  max_outer_d2.x > -v_stroke.x &&
                                  max_outer_d2.y > -v_stroke.x;

    max_outer_d2 = max_outer_d2 * v_inv_grid;
    var d_outer: f32 = max(max_outer_d2.x, max_outer_d2.y);

    if v_stroke.x > 0.0 {
      var inner_distances: vec4<f32> = edge_distances + v_stroke.x;
      var max_inner_d2 : vec2<f32> = max(inner_distances.xy, inner_distances.zw);
      max_inner_d2 = max_inner_d2 * v_inv_grid;
      d_inner = max(max_inner_d2.x, max_inner_d2.y);
    }

    // corner_idx is valid only if v_reion < 0.0
    if (v_region < 0.0) {
      var core_rect: vec4<f32> = vec4<f32>(v_rect.xy + v_radii, v_rect.zw - v_radii);
      var core_rect_x: vec4<f32> = core_rect.xzzx;
      var core_rect_y: vec4<f32> = core_rect.yyww;
      var corner_origin: vec2<f32> = vec2<f32>(core_rect_x[corner_idx], core_rect_y[corner_idx]);
      var pos_to_corner: vec2<f32> = v_pos - corner_origin;
      var corner_sign: vec2<f32> = get_corner_sign(corner_idx);
      var in_corner: bool = in_corner_region(pos_to_corner, corner_sign);
      var may_has_round_corner: bool = in_corner && !is_rect;
      var needs_handle_inner_ellipse: bool = may_has_round_corner && v_stroke.x > 0.0;
      var needs_handle_outer_ellipse: bool = may_has_round_corner || (v_stroke.y == 1.0 && need_handle_join);
      let needs_handle_bevel: bool = v_stroke.y == 2.0 && need_handle_join;

      if needs_handle_bevel {
        var pos_to_corner_abs: vec2<f32> = abs(pos_to_corner);
        var d_outer_bevel: f32 = pos_to_corner_abs.x + pos_to_corner_abs.y - v_stroke.x;
        d_outer_bevel = d_outer_bevel * inverse_grid_length(corner_sign ,j);
        d_outer = max(d_outer,  d_outer_bevel);
      }

      if needs_handle_outer_ellipse {
        d_outer = max(ellipse_sdf(pos_to_corner, v_radii + vec2<f32>(v_stroke.x), j), d_outer);
      }
                      
      if needs_handle_inner_ellipse {
        d_inner = max(ellipse_sdf(pos_to_corner, v_radii - vec2<f32>(v_stroke.x), j), d_inner);
      }
    }

    // Subtract the hole's coverage so overlapping AA ramps preserve thin strokes.
    alpha = clamp(linearstep(0.5, -0.5, d_outer) - linearstep(0.5, -0.5, d_inner), 0.0, 1.0);
    return alpha;
  }
}

@group(1) @binding(1) var<uniform> linear_pts       : vec4<f32>;

struct FSInput {
  @location(0) f_param_pos: vec2<f32>,
  @location(1) v_fs_packed: vec4<f32>,
  @location(2) v_rect: vec4<f32>,
  @location(3) v_radii: vec2<f32>,
  @location(4) v_stroke: vec2<f32>,
  @location(5) v_j: vec4<f32>,
  @location(6) v_inv_grid: vec2<f32>,
};

@fragment
fn fs_main(input: FSInput) -> @location(0) vec4<f32> {
  var color : vec4<f32>;
  color = generate_gradient_color(input.f_param_pos);
  var mask_alpha: f32 = 1.0;
  mask_alpha = calculate_mask_alpha(input.v_fs_packed.xy, i32(round(input.v_fs_packed.z)), input.v_fs_packed.w, input.v_rect, input.v_radii, input.v_stroke, input.v_j, input.v_inv_grid);
  color = color * mask_alpha;
  return color;
}
)";
}

std::string GetRRectTextureVS() {
  return R"(
struct CommonSlot {
  mvp           : mat4x4<f32>,
  userTransform : mat4x4<f32>,
  extraInfo     : vec4<f32>,
};

fn get_vertex_position(a_pos: vec2<f32>, cs: CommonSlot) -> vec4<f32> {
  var pos: vec4<f32> = cs.mvp * cs.userTransform * vec4<f32>(a_pos, 0.0, 1.0);
  return vec4<f32>(pos.x, pos.y, cs.extraInfo[0] * pos.w, pos.w);
}

// 0 => (-1, -1)
// 1 => ( 1, -1)
// 2 => ( 1,  1)
// 3 => (-1,  1)
fn get_corner_sign(corner_idx: i32) -> vec2<f32> {
  let x: f32 = f32(((corner_idx + 1) & 2) - 1);
  let y: f32 = f32((corner_idx & 2) - 1);
  return vec2<f32>(x, y);
}

fn inverse_grid_length(g: vec2<f32>, j : mat2x2<f32>) -> f32 {
  // j is the device-to-local Jacobian; g is a local row gradient.
  var grid: vec2<f32> = g * j;
  return 1.0 / sqrt(dot(grid, grid));
}

fn in_corner_region(pos_to_corner: vec2<f32>, corner_sign: vec2<f32>) -> bool {
  let p_sign: vec2<f32> = sign(pos_to_corner);
  let s: vec2<f32> = p_sign * corner_sign;
  return s.x > 0.0 && s.y > 0.0;
}

struct ImageBoundsInfo {
  bounds      : vec2<f32>,
  inv_matrix  : mat4x4<f32>,
};

@group(0) @binding(0) var<uniform> common_slot  : CommonSlot;

@group(0) @binding(1) var<uniform> image_bounds : ImageBoundsInfo;

struct VSInput {
  @location(0)  packed_data   :   vec4<f32>,
  @location(1)  rect          :   vec4<f32>,
  @location(2)  radii         :   vec2<f32>,
  @location(3)  stroke        :   vec2<f32>,
  @location(4)  j             :   vec4<f32>,
  @location(5)  transform0    :   vec4<f32>,
  @location(6)  transform1    :   vec2<f32>,
  @location(7)  color         :   vec4<f32>,
};

struct VSOutput {
  @builtin(position) pos: vec4<f32>,
  @location(0) f_frag_coord: vec2<f32>,
  @location(1) v_fs_packed: vec4<f32>,
  @location(2) v_rect: vec4<f32>,
  @location(3) v_radii: vec2<f32>,
  @location(4) v_stroke: vec2<f32>,
  @location(5) v_j: vec4<f32>,
  @location(6) v_inv_grid: vec2<f32>,
};

@vertex
fn vs_main(input: VSInput) -> VSOutput {
  var output: VSOutput;
  var local_pos: vec2<f32>;

  var offset: vec2<f32> = input.packed_data.xy;
  var corner_and_outside: i32 = i32(input.packed_data.z);
  var corner_idx: i32 = corner_and_outside & 0x3;
  var outside: f32 = f32(corner_and_outside >> 2);
  var region: f32 = input.packed_data.w;

  var corner_sign: vec2<f32> = get_corner_sign(corner_idx);
  var rect_x: vec4<f32> = input.rect.xzzx;
  var rect_y: vec4<f32> = input.rect.yyww;
  var center: vec2<f32> = (input.rect.xy + input.rect.zw) * 0.5;
  var harf_wh: vec2<f32> = center - input.rect.xy;
  var j: mat2x2<f32> = mat2x2<f32>(input.j.xy, input.j.zw);
  // Bound the inverse-mapped device AA square without signed cancellation.
  var aa: vec2<f32> = abs(j[0]) + abs(j[1]);
  var stroke_vec: vec2<f32> = vec2<f32>(input.stroke.x);

  var r_outer: vec2<f32> = harf_wh + stroke_vec + aa;
  var r_inner: vec2<f32> = max(harf_wh - stroke_vec - aa, vec2<f32>(0.0));
  var r_core: vec2<f32> = harf_wh - input.radii;

  var diff: vec2<f32> = input.radii - (stroke_vec + aa);


  let mask_outside: f32 = outside;
  let mask_diff: vec2<f32> = vec2<f32>(
    select(0.0, 1.0, diff.x < 0.0),
    select(0.0, 1.0, diff.y < 0.0)
  );

  var r1: vec2<f32> = mix(r_inner, r_outer, vec2<f32>(mask_outside));
  var r2: vec2<f32> = mix(r_core, r_inner, mask_diff);
  var r_final: vec2<f32> = mix(r2, r1, offset);

  var pos: vec2<f32> = center + corner_sign * r_final;

  let is_center: bool = input.stroke.x == 0.0 && region > 0.0;
  if (is_center) {
    pos = center;
  }

  var inv_grid: vec2<f32> = vec2<f32>(
    inverse_grid_length(vec2<f32>(1.0, 0.0), j),
    inverse_grid_length(vec2<f32>(0.0, 1.0), j)
  );

  local_pos = pos;
  var fs_packed : vec4<f32> = vec4<f32>(local_pos, f32(corner_idx), region);
  var transform: mat4x4<f32> = mat4x4<f32>(
    input.transform0.x, input.transform0.y, 0.0, 0.0,
    input.transform0.z, input.transform0.w, 0.0, 0.0, 
                   0.0,                0.0, 1.0, 0.0, 
    input.transform1.x, input.transform1.y, 0.0, 1.0
  );
  var common_slot_clone: CommonSlot = common_slot;
  common_slot_clone.userTransform = transform;
  output.pos = get_vertex_position(pos, common_slot_clone);
  output.v_fs_packed = fs_packed;
  output.v_rect = input.rect;
  output.v_radii = input.radii;
  output.v_stroke = input.stroke;
  output.v_j = vec4<f32>(j[0], j[1]);
  output.v_inv_grid = inv_grid;
  {
    var mapped_pos  : vec2<f32>     = (image_bounds.inv_matrix * vec4<f32>(local_pos.xy, 0.0, 1.0)).xy;
    var mapped_lt   : vec2<f32>     = vec2<f32>(0.0, 0.0);
    var mapped_rb   : vec2<f32>     = image_bounds.bounds;
    var total_x     : f32           = mapped_rb.x - mapped_lt.x;
    var total_y     : f32           = mapped_rb.y - mapped_lt.y;
    var v_x         : f32           = (mapped_pos.x - mapped_lt.x) / total_x;
    var v_y         : f32           = (mapped_pos.y - mapped_lt.y) / total_y;
    output.f_frag_coord = vec2<f32>(v_x, v_y);
  }
  return output;
};
)";
}

std::string GetTextureRRectFS() {
  return R"(
fn remap_float_tile(t: f32, tile_mode: i32) -> f32 {
  if tile_mode == 0 {
    return clamp(t, 0.0, 1.0);
  } else if tile_mode == 1 {
    return fract(t);
  } else if tile_mode == 2 {
    var t1: f32 = t - 1.0;
    var t2: f32 = t1 - 2.0 * floor(t1 / 2.0) - 1.0;

    return abs(t2);
  }
  return t;
}

struct ImageColorInfo {
  infos           : vec3<i32>,
  global_alpha    : f32,
};

fn inverse_grid_length(g: vec2<f32>, j : mat2x2<f32>) -> f32 {
  // j is the device-to-local Jacobian; g is a local row gradient.
  var grid: vec2<f32> = g * j;
  return 1.0 / sqrt(dot(grid, grid));
}

fn ellipse_sdf(p: vec2<f32>,ab: vec2<f32>, j:mat2x2<f32>) -> f32 {
  var inv_a2b2: vec2<f32> = 1.0 / (ab * ab);
  var x2y2: vec2<f32> = p * p;
  var k1: f32 = dot(x2y2, inv_a2b2) - 1.0;
  var k2: f32 = inverse_grid_length(2.0 * p * inv_a2b2, j);
  return k1 * k2;
}

fn linearstep(edge0: f32, edge1: f32, x: f32) -> f32 {
  return clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0);
}

// 0 => (-1, -1)
// 1 => ( 1, -1)
// 2 => ( 1,  1)
// 3 => (-1,  1)
fn get_corner_sign(corner_idx: i32) -> vec2<f32> {
  let x: f32 = f32(((corner_idx + 1) & 2) - 1);
  let y: f32 = f32((corner_idx & 2) - 1);
  return vec2<f32>(x, y);
}

fn in_corner_region(pos_to_corner: vec2<f32>, corner_sign: vec2<f32>) -> bool {
  let p_sign: vec2<f32> = sign(pos_to_corner);
  let s: vec2<f32> = p_sign * corner_sign;
  return s.x > 0.0 && s.y > 0.0;
}

fn calculate_mask_alpha(v_pos: vec2<f32>, corner_idx: i32, v_region: f32, v_rect: vec4<f32>, v_radii: vec2<f32>, v_stroke: vec2<f32>, v_j: vec4<f32>, v_inv_grid: vec2<f32>) -> f32 {
  // Zero is shared with AA edges and can interpolate slightly positive.
  // Leave a small region margin before taking the opaque shortcut.
  if (v_region > 0.01 && v_stroke.x == 0.0) {
    return 1.0;
  } else {
    var alpha: f32 = 0.0;
    var d_inner: f32 = 1.0;
    let is_rect: bool = v_radii.x == 0.0 && v_radii.y == 0.0;
    var j : mat2x2<f32> = mat2x2<f32>(v_j.xy, v_j.zw);
    var edge_distances : vec4<f32> = v_rect - vec4<f32>(v_pos, v_pos);
    edge_distances.zw = -edge_distances.zw;
    var outer_distances: vec4<f32> = edge_distances - v_stroke.x;
    var max_outer_d2 : vec2<f32> = max(outer_distances.xy, outer_distances.zw);
    var need_handle_join : bool = v_stroke.x > 0.0 && is_rect &&
                                  max_outer_d2.x > -v_stroke.x &&
                                  max_outer_d2.y > -v_stroke.x;

    max_outer_d2 = max_outer_d2 * v_inv_grid;
    var d_outer: f32 = max(max_outer_d2.x, max_outer_d2.y);

    if v_stroke.x > 0.0 {
      var inner_distances: vec4<f32> = edge_distances + v_stroke.x;
      var max_inner_d2 : vec2<f32> = max(inner_distances.xy, inner_distances.zw);
      max_inner_d2 = max_inner_d2 * v_inv_grid;
      d_inner = max(max_inner_d2.x, max_inner_d2.y);
    }

    // corner_idx is valid only if v_reion < 0.0
    if (v_region < 0.0) {
      var core_rect: vec4<f32> = vec4<f32>(v_rect.xy + v_radii, v_rect.zw - v_radii);
      var core_rect_x: vec4<f32> = core_rect.xzzx;
      var core_rect_y: vec4<f32> = core_rect.yyww;
      var corner_origin: vec2<f32> = vec2<f32>(core_rect_x[corner_idx], core_rect_y[corner_idx]);
      var pos_to_corner: vec2<f32> = v_pos - corner_origin;
      var corner_sign: vec2<f32> = get_corner_sign(corner_idx);
      var in_corner: bool = in_corner_region(pos_to_corner, corner_sign);
      var may_has_round_corner: bool = in_corner && !is_rect;
      var needs_handle_inner_ellipse: bool = may_has_round_corner && v_stroke.x > 0.0;
      var needs_handle_outer_ellipse: bool = may_has_round_corner || (v_stroke.y == 1.0 && need_handle_join);
      let needs_handle_bevel: bool = v_stroke.y == 2.0 && need_handle_join;

      if needs_handle_bevel {
        var pos_to_corner_abs: vec2<f32> = abs(pos_to_corner);
        var d_outer_bevel: f32 = pos_to_corner_abs.x + pos_to_corner_abs.y - v_stroke.x;
        d_outer_bevel = d_outer_bevel * inverse_grid_length(corner_sign ,j);
        d_outer = max(d_outer,  d_outer_bevel);
      }


      if needs_handle_outer_ellipse {
        d_outer = max(ellipse_sdf(pos_to_corner, v_radii + vec2<f32>(v_stroke.x), j), d_outer);
      }
                   
      if needs_handle_inner_ellipse {
        d_inner = max(ellipse_sdf(pos_to_corner, v_radii - vec2<f32>(v_stroke.x), j), d_inner);
      }
    }

    // Subtract the hole's coverage so overlapping AA ramps preserve thin strokes.
    alpha = clamp(linearstep(0.5, -0.5, d_outer) - linearstep(0.5, -0.5, d_inner), 0.0, 1.0);
    return alpha;
  }
}

@group(1) @binding(0) var<uniform>  image_color_info    : ImageColorInfo;
@group(1) @binding(1) var           uSampler            : sampler;
@group(1) @binding(2) var           uTexture            : texture_2d<f32>;

struct FSInput {
  @location(0) f_frag_coord: vec2<f32>,
  @location(1) v_fs_packed: vec4<f32>,
  @location(2) v_rect: vec4<f32>,
  @location(3) v_radii: vec2<f32>,
  @location(4) v_stroke: vec2<f32>,
  @location(5) v_j: vec4<f32>,
  @location(6) v_inv_grid: vec2<f32>,
};

@fragment
fn fs_main(input: FSInput) -> @location(0) vec4<f32> {
  var color : vec4<f32>;

  var frag_coord: vec2<f32> = input.f_frag_coord;

  var uv  : vec2<f32> = frag_coord;

  uv.x = remap_float_tile(uv.x, image_color_info.infos.y);
  uv.y = remap_float_tile(uv.y, image_color_info.infos.z);

  color = textureSample(uTexture, uSampler, uv);

  if (image_color_info.infos.y == 3 && (frag_coord.x < 0.0 || frag_coord.x >= 1.0)) || (image_color_info.infos.z == 3 && (frag_coord.y < 0.0 || frag_coord.y >= 1.0))
  {
    color = vec4<f32>(0.0, 0.0, 0.0, 0.0);
  }



  if image_color_info.infos.x == 3 {
    color = vec4<f32>(color.xyz * color.w, color.w);
  }

  color *= image_color_info.global_alpha;
  var mask_alpha: f32 = 1.0;
  mask_alpha = calculate_mask_alpha(input.v_fs_packed.xy, i32(round(input.v_fs_packed.z)), input.v_fs_packed.w, input.v_rect, input.v_radii, input.v_stroke, input.v_j, input.v_inv_grid);
  color = color * mask_alpha;
  return color;
}
)";
}

skity::Path MakePath() {
  skity::Path path;
  path.MoveTo(100, 100);
  path.LineTo(200, 200);
  path.LineTo(100, 200);
  path.Close();
  return path;
}

static std::string ltrim(const std::string& s) {
  size_t start = s.find_first_not_of(" \t\r\n");
  return (start == std::string::npos) ? "" : s.substr(start);
}

static std::vector<std::string> NormalizeLines(const std::string& input) {
  std::vector<std::string> lines;
  std::istringstream iss(input);
  std::string line;

  while (std::getline(iss, line)) {
    line = ltrim(line);
    if (!line.empty()) {
      lines.push_back(line);
    }
  }
  return lines;
}

bool CompareShader(const std::string& actual, const std::string& expected) {
  auto expLines = NormalizeLines(expected);
  auto actLines = NormalizeLines(actual);

  size_t maxLines = std::max(expLines.size(), actLines.size());
  for (size_t i = 0; i < maxLines; ++i) {
    std::string e = (i < expLines.size()) ? expLines[i] : "<no line>";
    std::string a = (i < actLines.size()) ? actLines[i] : "<no line>";

    if (e != a) {
      std::cout << "❌ Difference found at line " << (i + 1) << ":\n";
      std::cout << "Expected: \"" << e << "\"\n";
      std::cout << "Actual:   \"" << a << "\"\n";
      return false;
    }
  }
  return true;
}

}  // namespace

TEST(ShaderWriter, PathWithSolidColor) {
  auto path = MakePath();
  skity::Paint paint;
  paint.SetColor(0xff00ff00);
  skity::Color4f color = paint.GetColor4f();
  skity::WGSLPathGeometry geometry{path, paint, false};
  skity::WGSLSolidColor fragment{color};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs = shader_writer.GenFSSourceWGSL();
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_FALSE(geometry.AffectsFragment());
  ASSERT_FALSE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_Path");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kPath));
  ASSERT_EQ(shader_writer.GetFSShaderName(), "FS_SolidColor");
  ASSERT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kSolid));
  ASSERT_TRUE(CompareShader(vs, GetPathGeometryVS()));
  ASSERT_TRUE(CompareShader(fs, GetSolidColorFS()));
}

TEST(ShaderWriter, GeometryColorPrecedesFilterCoverageAndBlending) {
  FragmentColorGeometry geometry;
  skity::WGSLSolidColor fragment(skity::Colors::kWhite);
  auto filter = skity::ColorFilters::LinearToSRGBGamma();
  fragment.SetFilter(skity::WGXFilterFragment::Make(filter.get()));
  for (bool programmable : {false, true}) {
    SCOPED_TRACE(programmable);
    if (programmable) {
      fragment.SetProgrammableBlending(skity::WGXProgrammableBlending::Make(
          skity::BlendMode::kOverlay, skity::DstReadStrategy::kTextureCopy));
    }
    skity::HWWGSLShaderWriter writer(&geometry, &fragment);
    auto fs = writer.GenFSSourceWGSL(
        programmable ? skity::HWBlendOutput::kSource
                     : skity::HWBlendOutput::kSourceTimesCoverage);
    const auto source =
        fs.find("color = vec4<f32>(uColor.rgb * uColor.a, uColor.a);");
    const auto primitive = fs.find("color = color.bgra;");
    const auto filtered = fs.find("color = filter_color(color);");
    const auto coverage = fs.find("mask_alpha = 0.75;");
    const auto output = fs.find(
        programmable
            ? "color = mix(dst_color, blending(color, dst_color), mask_alpha);"
            : "color = color * mask_alpha;");
    ASSERT_NE(source, std::string::npos);
    ASSERT_NE(primitive, std::string::npos);
    ASSERT_NE(filtered, std::string::npos);
    ASSERT_NE(coverage, std::string::npos);
    ASSERT_NE(output, std::string::npos);
    EXPECT_LT(source, primitive);
    EXPECT_LT(primitive, filtered);
    EXPECT_LT(filtered, coverage);
    EXPECT_LT(coverage, output);
    auto program = wgx::Program::Parse(fs);
    ASSERT_NE(program, nullptr);
    ASSERT_FALSE(program->GetDiagnosis().has_value());
    EXPECT_TRUE(program->WriteToSpirv("fs_main", wgx::SpirvOptions{}).success);
  }
}

TEST(ShaderWriter, GeometryWithoutFragmentFlagsDoesNotWriteFragmentCode) {
  FragmentColorGeometry geometry(skity::HWWGSLGeometry::Flags::kNone);
  skity::WGSLSolidColor fragment(skity::Colors::kWhite);
  skity::HWWGSLShaderWriter writer(&geometry, &fragment);
  skity::HWWGSLShaderWriter fragment_only(nullptr, &fragment);
  EXPECT_EQ(writer.GenFSSourceWGSL(), fragment_only.GenFSSourceWGSL());
  EXPECT_EQ(writer.GetFSKey(), fragment_only.GetFSKey());
}

TEST(ShaderWriter, CoverageOnlyGeometryDoesNotWriteColor) {
  FragmentColorGeometry geometry(
      skity::HWWGSLGeometry::Flags::kAffectsFragment);
  EXPECT_TRUE(geometry.AffectsFragment());
  EXPECT_FALSE(geometry.AffectsFragmentColor());
  skity::WGSLSolidColor fragment(skity::Colors::kWhite);
  skity::HWWGSLShaderWriter writer(&geometry, &fragment);
  auto fs = writer.GenFSSourceWGSL();
  EXPECT_EQ(fs.find("color = color.bgra;"), std::string::npos);
  EXPECT_NE(fs.find("mask_alpha = 0.75;"), std::string::npos);
}

TEST(ShaderWriter, GeometryColorVariantsHaveDistinctFragmentKeys) {
  FragmentColorGeometry swizzle;
  FragmentColorGeometry alpha(
      skity::HWWGSLGeometry::Flags::kAffectsFragment |
          skity::HWWGSLGeometry::Flags::kAffectsFragmentColor,
      false);
  EXPECT_TRUE(swizzle.AffectsFragment());
  EXPECT_TRUE(swizzle.AffectsFragmentColor());
  skity::WGSLSolidColor fragment(skity::Colors::kWhite);
  skity::HWWGSLShaderWriter first(&swizzle, &fragment);
  skity::HWWGSLShaderWriter second(&alpha, &fragment);
  EXPECT_EQ(first.GetVSKey(), second.GetVSKey());
  EXPECT_NE(first.GetFSKey(), second.GetFSKey());
  EXPECT_EQ(first.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kSolid,
                                       skity::HWGeometryFSKeyType::kPathAA));
  EXPECT_EQ(second.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kSolid,
                                       skity::HWGeometryFSKeyType::kRRect));
  EXPECT_NE(first.GetPipelineKey().base_key, second.GetPipelineKey().base_key);
}

TEST(ShaderWriter, GeometryColorFlagRequiresFragmentFlag) {
  EXPECT_DEBUG_DEATH(
      {
        FragmentColorGeometry geometry(
            skity::HWWGSLGeometry::Flags::kAffectsFragmentColor);
      },
      "");
}

TEST(ShaderWriter, CoverageAAResolvesAlphaInFinalFragment) {
  skity::WGSLCoverageAATileGeometry geometry(nullptr, 0, 0);
  skity::WGSLSolidColor fragment{skity::Color4f{1.0f, 1.0f, 1.0f, 1.0f}};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs =
      shader_writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage);

  EXPECT_NE(vs.find("a_line_range: vec2<u32>"), std::string::npos);
  EXPECT_NE(vs.find("a_backdrop_and_fill_rule: vec2<i32>"), std::string::npos);
  EXPECT_NE(vs.find("@interpolate(flat) v_line_range: vec2<u32>"),
            std::string::npos);
  EXPECT_NE(fs.find("texture_2d<u32>"), std::string::npos);
  EXPECT_NE(fs.find("textureLoad(uCoverageAALineTexture"), std::string::npos);
  EXPECT_NE(fs.find("coverage_aa_edge_contribution(line.xy, line.zw"),
            std::string::npos);
  EXPECT_NE(fs.find("clamp(pixel_right - line_from.x, 0.0, 1.0)"),
            std::string::npos);
  EXPECT_EQ(fs.find("if line_from.x <= pixel_left"), std::string::npos);
  EXPECT_EQ(fs.find("if line_from.x >= pixel_right"), std::string::npos);
  EXPECT_NE(fs.find("let tile_pixel: vec2<f32> = clamp(floor("),
            std::string::npos);
  EXPECT_EQ(fs.find("15.999"), std::string::npos);
  EXPECT_NE(fs.find("coverage_aa_load_line(line_start + i, "
                    "line_texture_width)"),
            std::string::npos);
  EXPECT_NE(fs.find("@interpolate(flat) v_line_range: vec2<u32>"),
            std::string::npos);
  EXPECT_NE(fs.find("fn coverage_aa_resolve_pixel("), std::string::npos);
  EXPECT_NE(fs.find("let backdrop: i32 = backdrop_and_fill_rule.x;"),
            std::string::npos);
  EXPECT_NE(fs.find("let fill_rule: i32 = backdrop_and_fill_rule.y;"),
            std::string::npos);
  EXPECT_NE(fs.find("let line_start: u32 = line_range.x;"), std::string::npos);
  EXPECT_NE(fs.find("let line_count: u32 = line_range.y;"), std::string::npos);
  EXPECT_NE(fs.find("let is_even_odd: bool = fill_rule != 0;"),
            std::string::npos);
  EXPECT_NE(fs.find("if line_count == u32(0)"), std::string::npos);
  EXPECT_NE(fs.find("var winding: f32 = f32(backdrop);"), std::string::npos);
  EXPECT_NE(fs.find("mask_alpha = coverage_aa_resolve_pixel("),
            std::string::npos);
  EXPECT_EQ(fs.find("u32(round(input.v_line_range"), std::string::npos);
  EXPECT_NE(fs.find("winding, is_even_odd"), std::string::npos);
  EXPECT_NE(fs.find("let even_winding: f32 = 2.0 * round(0.5 * winding);"),
            std::string::npos);
  EXPECT_EQ(fs.find("textureSample"), std::string::npos);
  EXPECT_EQ(fs.find("coverage_aa_sample_winding_delta"), std::string::npos);
  EXPECT_EQ(
      shader_writer.GetFSKey(),
      skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kSolid,
                                 skity::HWGeometryFSKeyType::kCoverageAA));
}

TEST(ShaderWriter, CoverageAAConflationCorrectionUsesDistinctShader) {
  skity::WGSLCoverageAATileGeometry geometry(nullptr, 0, 0, {}, true);
  skity::WGSLSolidColor fragment{skity::Color4f{1.0f, 1.0f, 1.0f, 1.0f}};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string fs =
      shader_writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage);

  EXPECT_NE(fs.find("coverage_aa_sample_winding_delta"), std::string::npos);
  EXPECT_NE(fs.find("fn coverage_aa_resolve_pixel_with_conflation_correction("),
            std::string::npos);
  EXPECT_NE(
      fs.find(
          "mask_alpha = coverage_aa_resolve_pixel_with_conflation_correction("),
      std::string::npos);
  EXPECT_NE(fs.find("sample_y < vec4<f32>(y_max)"), std::string::npos);
  EXPECT_NE(fs.find("var sample_winding: vec4<i32>"), std::string::npos);
  EXPECT_NE(fs.find("var corner_winding: vec4<i32>"), std::string::npos);
  EXPECT_NE(fs.find("var sample_is_inside: vec4<bool>"), std::string::npos);
  EXPECT_NE(fs.find("if is_even_odd"), std::string::npos);
  EXPECT_NE(fs.find("let sample_offset_x: vec4<f32>"), std::string::npos);
  EXPECT_NE(fs.find("let sample_offset_y: vec4<f32>"), std::string::npos);
  EXPECT_NE(fs.find("let corner_inset: f32 = 0.5 / 256.0;"), std::string::npos);
  EXPECT_NE(fs.find("let corner_max: f32 = 1.0 - corner_inset;"),
            std::string::npos);
  EXPECT_EQ(fs.find("0.001953125"), std::string::npos);
  EXPECT_EQ(fs.find("0.998046875"), std::string::npos);
  EXPECT_NE(fs.find("let covered_samples: vec4<i32>"), std::string::npos);
  EXPECT_EQ(fs.find("coverage_aa_resolve_alpha(f32(sample_winding"),
            std::string::npos);
  EXPECT_NE(fs.find("any(corner_winding < vec4<i32>(0))"), std::string::npos);
  EXPECT_NE(fs.find("any(corner_winding > vec4<i32>(0))"), std::string::npos);
  EXPECT_NE(fs.find("fn coverage_aa_has_two_distinct_odd_windings("),
            std::string::npos);
  EXPECT_NE(fs.find("winding != winding.yzwx"), std::string::npos);
  EXPECT_NE(fs.find("winding != winding.zwxy"), std::string::npos);
  EXPECT_NE(
      fs.find("coverage_aa_has_two_distinct_odd_windings(corner_winding)"),
      std::string::npos);
  EXPECT_EQ(fs.find("corner_winding_is_odd.x"), std::string::npos);
  EXPECT_EQ(fs.find("first_even_winding_after_min"), std::string::npos);
  EXPECT_NE(fs.find("let may_conflate: bool = select("), std::string::npos);
  EXPECT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(
                skity::HWFragmentKeyType::kSolid,
                skity::HWGeometryFSKeyType::kCoverageAAConflationCorrection));

  auto program = wgx::Program::Parse(fs);
  ASSERT_NE(program, nullptr);
  ASSERT_FALSE(program->GetDiagnosis().has_value());

  wgx::GlslOptions glsl_options;
  glsl_options.standard = wgx::GlslOptions::Standard::kDesktop;
  glsl_options.major_version = 3;
  glsl_options.minor_version = 3;
  EXPECT_TRUE(program->WriteToGlsl("fs_main", glsl_options).success);

  wgx::GlslOptions gles_options;
  gles_options.standard = wgx::GlslOptions::Standard::kES;
  gles_options.major_version = 3;
  EXPECT_TRUE(program->WriteToGlsl("fs_main", gles_options).success);

  wgx::MslOptions msl_options;
  EXPECT_TRUE(program->WriteToMsl("fs_main", msl_options).success);
}

TEST(ShaderWriter, PathAAWithSolidColor) {
  auto path = MakePath();
  skity::Paint paint;
  paint.SetColor(0xff00ff00);
  skity::Color4f color = paint.GetColor4f();
  skity::WGSLPathAAGeometry geometry{path, paint};
  skity::WGSLSolidColor fragment{color};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs =
      shader_writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage);
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_TRUE(geometry.AffectsFragment());
  ASSERT_FALSE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_PathAA");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kPathAA));
  ASSERT_EQ(shader_writer.GetFSShaderName(), "FS_SolidColor_AA");
  ASSERT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kSolid,
                                       skity::HWGeometryFSKeyType::kPathAA));
  ASSERT_TRUE(CompareShader(vs, GetPathAAGeometryVS()));
  ASSERT_TRUE(CompareShader(fs, GetSolidColorAAFS()));
}

TEST(ShaderWriter, TessPathFillWithSolidColor) {
  auto path = MakePath();
  skity::Paint paint;
  paint.SetColor(0xff00ff00);
  skity::Color4f color = paint.GetColor4f();
  skity::WGSLTessPathFillGeometry geometry{path, paint};
  skity::WGSLSolidColor fragment{color};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs = shader_writer.GenFSSourceWGSL();
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_FALSE(geometry.AffectsFragment());
  ASSERT_FALSE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_TessPathFill");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kTessFill));
  ASSERT_EQ(shader_writer.GetFSShaderName(), "FS_SolidColor");
  ASSERT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kSolid));
  ASSERT_TRUE(CompareShader(vs, GetTessPathFillVS()));
  ASSERT_TRUE(CompareShader(fs, GetSolidColorFS()));
}

TEST(ShaderWriter, TessPathStrokeWithSolidColor) {
  auto path = MakePath();
  skity::Paint paint;
  paint.SetColor(0xff00ff00);
  skity::Color4f color = paint.GetColor4f();
  skity::WGSLTessPathStrokeGeometry geometry{path, paint};
  skity::WGSLSolidColor fragment{color};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs = shader_writer.GenFSSourceWGSL();
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_FALSE(geometry.AffectsFragment());
  ASSERT_FALSE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_TessPathStroke");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kTessStroke));
  ASSERT_EQ(shader_writer.GetFSShaderName(), "FS_SolidColor");
  ASSERT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kSolid));
  ASSERT_TRUE(CompareShader(vs, GetTessPathStrokeVS()));
  ASSERT_TRUE(CompareShader(fs, GetSolidColorFS()));
}

TEST(ShaderWriter, PathWithLinearGradient) {
  auto path = MakePath();
  skity::Paint paint;
  skity::Vec4 colors[] = {
      skity::Vec4{0.f, 0.f, 1.f, 1.f},
      skity::Vec4{1.f, 0.f, 0.f, 1.f},
  };
  std::vector<skity::Point> pts = {
      skity::Point{0.f, 0.f, 0.f, 1.f},
      skity::Point{256.f, 0.f, 0.f, 1.f},
  };
  paint.SetShader(skity::Shader::MakeLinear(pts.data(), colors, nullptr, 2));

  skity::WGSLPathGeometry geometry{path, paint, false};
  skity::Shader::GradientInfo gradient_info;
  auto gradient_type = paint.GetShader()->AsGradient(&gradient_info);
  skity::WGSLGradientFragment fragment{gradient_info, gradient_type,
                                       paint.GetAlphaF(), skity::Matrix{}};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs = shader_writer.GenFSSourceWGSL();
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_FALSE(geometry.AffectsFragment());
  ASSERT_TRUE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_Path_Gradient");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kPath,
                                       skity::HWFragmentKeyType::kGradient));
  ASSERT_EQ(shader_writer.GetFSShaderName(),
            "FS_GradientLinear2OffsetFastColorFast");
  ASSERT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::MakeMainKey(
                skity::HWFragmentKeyType::kGradient, 0b11001001)));
  ASSERT_TRUE(CompareShader(vs, GetPathGeometryGradientVS()));
  ASSERT_TRUE(CompareShader(fs, GetLinearGradientFS()));
}

TEST(ShaderWriter, PathAAWithLinearGradient) {
  auto path = MakePath();
  skity::Paint paint;
  skity::Vec4 colors[] = {
      skity::Vec4{0.f, 0.f, 1.f, 1.f},
      skity::Vec4{1.f, 0.f, 0.f, 1.f},
  };
  std::vector<skity::Point> pts = {
      skity::Point{0.f, 0.f, 0.f, 1.f},
      skity::Point{256.f, 0.f, 0.f, 1.f},
  };
  paint.SetShader(skity::Shader::MakeLinear(pts.data(), colors, nullptr, 2));
  skity::WGSLPathAAGeometry geometry{path, paint};
  skity::Shader::GradientInfo gradient_info;
  auto gradient_type = paint.GetShader()->AsGradient(&gradient_info);
  skity::WGSLGradientFragment fragment{gradient_info, gradient_type,
                                       paint.GetAlphaF(), skity::Matrix{}};

  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs =
      shader_writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage);
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_TRUE(geometry.AffectsFragment());
  ASSERT_TRUE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_PathAA_Gradient");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kPathAA,
                                       skity::HWFragmentKeyType::kGradient));
  ASSERT_EQ(shader_writer.GetFSShaderName(),
            "FS_GradientLinear2OffsetFastColorFast_AA");
  ASSERT_EQ(
      shader_writer.GetFSKey(),
      skity::MakeFunctionBaseKey(
          skity::MakeMainKey(skity::HWFragmentKeyType::kGradient, 0b11001001),
          skity::HWGeometryFSKeyType::kPathAA));
  ASSERT_TRUE(CompareShader(vs, GetPathAAGeometryGradientVS()));
  ASSERT_TRUE(CompareShader(fs, GetLinearGradientAAFS()));
}

TEST(ShaderWriter, PathWithTexture) {
  auto path = MakePath();
  skity::Paint paint;
  skity::WGSLPathGeometry geometry{path, paint, false};
  std::shared_ptr<skity::Pixmap> pixmap = std::make_shared<skity::Pixmap>(
      500, 500, skity::AlphaType::kUnpremul_AlphaType, skity::ColorType::kRGBA);
  auto image = skity::Image::MakeImage(pixmap);
  auto shader = std::make_shared<skity::PixmapShader>(
      image, skity::SamplingOptions{}, skity::TileMode::kClamp,
      skity::TileMode::kClamp, skity::Matrix{});
  skity::WGSLTextureFragment fragment{shader,          nullptr, nullptr, 1.0f,
                                      skity::Matrix{}, 500,     500};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};

  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs = shader_writer.GenFSSourceWGSL();
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_FALSE(geometry.AffectsFragment());
  ASSERT_TRUE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_Path_Texture");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kPath,
                                       skity::HWFragmentKeyType::kTexture));
  ASSERT_EQ(shader_writer.GetFSShaderName(), "FS_Texture");
  ASSERT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kTexture));
  ASSERT_TRUE(CompareShader(vs, GetPathTextureVS()));
  ASSERT_TRUE(CompareShader(fs, GetTextureFS()));
}

// A non-sRGB tagged image generates the color space decode variant; sRGB
// images (PathWithTexture above) produce the plain shader byte for byte.
TEST(ShaderWriter, PathWithTextureColorSpaceDecode) {
  auto path = MakePath();
  skity::Paint paint;
  skity::WGSLPathGeometry geometry{path, paint, false};
  std::shared_ptr<skity::Pixmap> pixmap = std::make_shared<skity::Pixmap>(
      500, 500, skity::AlphaType::kUnpremul_AlphaType, skity::ColorType::kRGBA);
  pixmap->SetColorInfo(skity::kUnpremul_AlphaType, skity::ColorType::kRGBA,
                       skity::ColorSpace::DisplayP3());
  auto image = skity::Image::MakeImage(pixmap);
  auto shader = std::make_shared<skity::PixmapShader>(
      image, skity::SamplingOptions{}, skity::TileMode::kClamp,
      skity::TileMode::kClamp, skity::Matrix{});
  skity::WGSLTextureFragment fragment{shader,          nullptr, nullptr, 1.0f,
                                      skity::Matrix{}, 500,     500};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};

  std::string fs = shader_writer.GenFSSourceWGSL();
  ASSERT_EQ(shader_writer.GetFSShaderName(), "FS_Texture");
  EXPECT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(
                skity::MakeMainKey(skity::HWFragmentKeyType::kTexture, 2)));
  ASSERT_TRUE(CompareShader(fs, GetTextureColorSpaceDecodeFS()));
}

TEST(ShaderWriter, PathAAWithTexture) {
  auto path = MakePath();
  skity::Paint paint;
  skity::WGSLPathAAGeometry geometry{path, paint};
  std::shared_ptr<skity::Pixmap> pixmap = std::make_shared<skity::Pixmap>(
      500, 500, skity::AlphaType::kUnpremul_AlphaType, skity::ColorType::kRGBA);
  auto image = skity::Image::MakeImage(pixmap);
  auto shader = std::make_shared<skity::PixmapShader>(
      image, skity::SamplingOptions{}, skity::TileMode::kClamp,
      skity::TileMode::kClamp, skity::Matrix{});
  skity::WGSLTextureFragment fragment{shader,          nullptr, nullptr, 1.0f,
                                      skity::Matrix{}, 500,     500};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs =
      shader_writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage);
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_TRUE(geometry.AffectsFragment());
  ASSERT_TRUE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_PathAA_Texture");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kPathAA,
                                       skity::HWFragmentKeyType::kTexture));
  ASSERT_EQ(shader_writer.GetFSShaderName(), "FS_Texture_AA");
  ASSERT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kTexture,
                                       skity::HWGeometryFSKeyType::kPathAA));
  ASSERT_TRUE(CompareShader(vs, GetPathAATextureVS()));
  ASSERT_TRUE(CompareShader(fs, GetTextureAAFS()));
}

TEST(ShaderWriter, PathAAWithSolidColorAndColorFilter) {
  auto path = MakePath();
  skity::Paint paint;
  paint.SetColor(0xff00ff00);
  skity::Color4f color = paint.GetColor4f();
  skity::WGSLPathAAGeometry geometry{path, paint};
  skity::WGSLSolidColor fragment{color};
  float color_matrix[20] = {0, 1, 0, 0, 0,  //
                            0, 0, 1, 0, 0,  //
                            1, 0, 0, 0, 0,  //
                            0, 0, 0, 1, 0};
  auto filter = skity::ColorFilters::Matrix(color_matrix);
  fragment.SetFilter(skity::WGXFilterFragment::Make(filter.get()));
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs =
      shader_writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage);
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_TRUE(geometry.AffectsFragment());
  ASSERT_FALSE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_PathAA");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kPathAA));
  ASSERT_EQ(shader_writer.GetFSShaderName(), "FS_SolidColor_AA_MatrixFilter");
  ASSERT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kSolid,
                                       skity::HWGeometryFSKeyType::kPathAA,
                                       skity::HWColorFilterKeyType::kMatrix));
  ASSERT_TRUE(CompareShader(vs, GetPathAAGeometryVS()));
  ASSERT_TRUE(CompareShader(fs, GetSolidColorAAWithCFFS()));
}

TEST(ShaderWriter, TextGeometryEffectsProduceDistinctValidShaders) {
  skity::WGSLSolidVertexColor fragment;
  struct TestCase {
    skity::TextAtlasEffect effect;
    skity::HWGeometryFSKeyType::Value key;
    skity::HWGeometryFSKeyType::Value single_key;
    const char* expected;
  };
  const TestCase cases[] = {
      {skity::TextAtlasEffect::kA8Coverage, skity::HWGeometryFSKeyType::kTextA8,
       skity::HWGeometryFSKeyType::kTextA8SinglePage,
       "mask_alpha = get_text_atlas_color"},
      {skity::TextAtlasEffect::kSDFCoverage,
       skity::HWGeometryFSKeyType::kTextSDF,
       skity::HWGeometryFSKeyType::kTextSDFSinglePage,
       "mask_alpha = smoothstep"},
      {skity::TextAtlasEffect::kColor, skity::HWGeometryFSKeyType::kTextColor,
       skity::HWGeometryFSKeyType::kTextColorSinglePage,
       "color = get_text_atlas_color"},
      {skity::TextAtlasEffect::kColorSwizzleRB,
       skity::HWGeometryFSKeyType::kTextColorSwizzleRB,
       skity::HWGeometryFSKeyType::kTextColorSwizzleRBSinglePage,
       "color = color.bgra"},
  };

  std::string shared_vs;
  auto check = [&](const TestCase& test, bool single_page) {
    SCOPED_TRACE(single_page);
    SCOPED_TRACE(static_cast<int>(test.effect));
    skity::TextGeometryData data;
    data.effect = test.effect;
    data.used_texture_mask = single_page ? 0b1000 : 0b1001;
    skity::WGSLTextGeometry geometry(data);
    EXPECT_TRUE(geometry.AffectsFragment());
    EXPECT_EQ(geometry.AffectsFragmentColor(),
              test.effect == skity::TextAtlasEffect::kColor ||
                  test.effect == skity::TextAtlasEffect::kColorSwizzleRB);
    skity::HWWGSLShaderWriter writer(&geometry, &fragment);
    const auto vs = writer.GenVSSourceWGSL();
    const auto fs =
        writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage);

    EXPECT_EQ(writer.GetFSKey(), skity::MakeFunctionBaseKey(
                                     skity::HWFragmentKeyType::kSolidVertex,
                                     single_page ? test.single_key : test.key));
    EXPECT_NE(vs.find("output.v_txt_index = get_texture_index(uv.x)"),
              std::string::npos);
    EXPECT_NE(vs.find("u & 0x3FFF"), std::string::npos);
    EXPECT_NE(vs.find("texel_uv: vec2<f32> = get_texture_uv(uv)"),
              std::string::npos);
    EXPECT_NE(vs.find("atlas_size_inv: vec2<f32> = common_slot.extraInfo.zw"),
              std::string::npos);
    EXPECT_NE(vs.find("output.v_uv = texel_uv * atlas_size_inv"),
              std::string::npos);
    if (shared_vs.empty()) {
      shared_vs = vs;
    }
    EXPECT_EQ(vs, shared_vs);
    const auto varyings = geometry.GetVarings();
    ASSERT_TRUE(varyings);
    EXPECT_EQ(varyings->size(), 2u);
    if (test.effect == skity::TextAtlasEffect::kSDFCoverage) {
      EXPECT_NE(fs.find("textureDimensions(uTextAtlas0)"), std::string::npos);
      EXPECT_NE(fs.find("texel_uv: vec2<f32> = input.v_uv * atlas_size"),
                std::string::npos);
      EXPECT_NE(fs.find("dFdx(texel_uv), dFdy(texel_uv)"), std::string::npos);
    } else {
      EXPECT_EQ(fs.find("textureDimensions("), std::string::npos);
    }
    EXPECT_EQ(
        fs.find("get_text_atlas_color(0, input.v_uv)") != std::string::npos,
        single_page);
    EXPECT_EQ(fs.find("get_text_atlas_color(input.v_txt_index, input.v_uv)") ==
                  std::string::npos,
              single_page);
    EXPECT_NE(fs.find("uTextAtlas3"), std::string::npos);
    EXPECT_NE(fs.find(test.expected), std::string::npos);
    if (test.effect == skity::TextAtlasEffect::kColor ||
        test.effect == skity::TextAtlasEffect::kColorSwizzleRB) {
      EXPECT_EQ(fs.find("mask_alpha = get_text_atlas_color"),
                std::string::npos);
      EXPECT_NE(fs.find("color *= text_paint_alpha"), std::string::npos);
    }

    EXPECT_NE(fs.find("textureSampleLevel(uTextAtlas0, uTextSampler, "
                      "texture_uv, 0.0)"),
              std::string::npos);
    EXPECT_EQ(fs.find("textureSample(uTextAtlas"), std::string::npos);

    auto fs_program = wgx::Program::Parse(fs);
    ASSERT_NE(fs_program, nullptr);
    ASSERT_FALSE(fs_program->GetDiagnosis().has_value())
        << fs_program->GetDiagnosis()->message << " at "
        << fs_program->GetDiagnosis()->line << ":"
        << fs_program->GetDiagnosis()->column << "\n"
        << fs;
    auto vs_program = wgx::Program::Parse(vs);
    ASSERT_NE(vs_program, nullptr);
    ASSERT_FALSE(vs_program->GetDiagnosis().has_value());
    auto fs_msl = fs_program->WriteToMsl("fs_main", wgx::MslOptions{});
    EXPECT_TRUE(fs_msl.success);
    EXPECT_NE(fs_msl.content.find("metal::level("), std::string::npos);
    // Both variants retain the same sampler and four atlas slots.
    auto msl_group = std::find_if(
        fs_msl.bind_groups.begin(), fs_msl.bind_groups.end(),
        [](const wgx::BindGroup& group) { return group.group == 3; });
    ASSERT_NE(msl_group, fs_msl.bind_groups.end());
    EXPECT_EQ(msl_group->entries.size(), 5u);
    EXPECT_TRUE(vs_program->WriteToMsl("vs_main", wgx::MslOptions{}).success);
    auto fs_glsl = fs_program->WriteToGlsl("fs_main", wgx::GlslOptions{});
    EXPECT_TRUE(fs_glsl.success);
    EXPECT_NE(fs_glsl.content.find("textureLod("), std::string::npos);
    auto text_group = std::find_if(
        fs_glsl.bind_groups.begin(), fs_glsl.bind_groups.end(),
        [](const wgx::BindGroup& group) { return group.group == 3; });
    ASSERT_NE(text_group, fs_glsl.bind_groups.end());
    auto* text_sampler = text_group->GetEntry(0);
    ASSERT_NE(text_sampler, nullptr);
    ASSERT_TRUE(text_sampler->units.has_value());
    EXPECT_EQ(text_sampler->units->size(), 4u);
    EXPECT_TRUE(vs_program->WriteToGlsl("vs_main", wgx::GlslOptions{}).success);
    EXPECT_TRUE(
        fs_program->WriteToSpirv("fs_main", wgx::SpirvOptions{}).success);
    EXPECT_TRUE(
        vs_program->WriteToSpirv("vs_main", wgx::SpirvOptions{}).success);
  };
  for (const auto& test : cases) {
    check(test, true);
    check(test, false);
  }
}

TEST(ShaderWriter, TextGeometryComposesWithGenericGradient) {
  skity::Color4f colors[2] = {skity::Colors::kRed, skity::Colors::kBlue};
  float positions[2] = {0.f, 1.f};
  skity::Point points[2] = {{0.f, 0.f, 0.f, 1.f}, {16.f, 0.f, 0.f, 1.f}};
  auto shader = skity::Shader::MakeLinear(points, colors, positions, 2);
  skity::Shader::GradientInfo info;
  const auto type = shader->AsGradient(&info);
  skity::WGSLGradientFragment fragment(info, type, 1.f,
                                       shader->GetLocalMatrix());
  skity::TextGeometryData data;
  data.used_texture_mask = 0b0011;
  data.layer_to_local = skity::Matrix{};
  skity::WGSLTextGeometry geometry(data);
  skity::HWWGSLShaderWriter writer(&geometry, &fragment);

  const auto vs = writer.GenVSSourceWGSL();
  const auto fs =
      writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage);
  EXPECT_NE(vs.find("uTextLayerToLocal"), std::string::npos);
  EXPECT_NE(fs.find("generate_gradient_color"), std::string::npos);
  EXPECT_NE(fs.find("mask_alpha = get_text_atlas_color"), std::string::npos);

  auto vs_program = wgx::Program::Parse(vs);
  ASSERT_NE(vs_program, nullptr);
  ASSERT_FALSE(vs_program->GetDiagnosis().has_value());
  auto fs_program = wgx::Program::Parse(fs);
  ASSERT_NE(fs_program, nullptr);
  ASSERT_FALSE(fs_program->GetDiagnosis().has_value());

  auto vs_groups = vs_program->GetWGSLBindGroups("vs_main");
  auto common_group = std::find_if(
      vs_groups.begin(), vs_groups.end(),
      [](const wgx::BindGroup& group) { return group.group == 0; });
  ASSERT_NE(common_group, vs_groups.end());
  ASSERT_EQ(common_group->entries.size(), 2u);
  ASSERT_NE(common_group->GetEntry(0), nullptr);
  ASSERT_NE(common_group->GetEntry(1), nullptr);
  EXPECT_EQ(common_group->GetEntry(0)->name, "common_slot");
  EXPECT_EQ(common_group->GetEntry(1)->name, "inv_matrix");

  auto geometry_group = std::find_if(
      vs_groups.begin(), vs_groups.end(),
      [](const wgx::BindGroup& group) { return group.group == 3; });
  ASSERT_NE(geometry_group, vs_groups.end());
  ASSERT_EQ(geometry_group->entries.size(), 1u);
  ASSERT_NE(geometry_group->GetEntry(5), nullptr);
  EXPECT_EQ(geometry_group->GetEntry(5)->name, "uTextLayerToLocal");
  EXPECT_EQ(geometry_group->GetEntry(5)->type,
            wgx::BindingType::kUniformBuffer);

  const auto fs_groups = fs_program->GetWGSLBindGroups("fs_main");
  const auto atlas_group = std::find_if(
      fs_groups.begin(), fs_groups.end(),
      [](const wgx::BindGroup& group) { return group.group == 3; });
  ASSERT_NE(atlas_group, fs_groups.end());
  ASSERT_EQ(atlas_group->entries.size(), 5u);
  for (uint32_t binding = 0; binding < 5; ++binding) {
    ASSERT_NE(atlas_group->GetEntry(binding), nullptr);
  }
  // VS uniforms and FS atlas resources share group 3, but not binding slots.
  ASSERT_TRUE(geometry_group->Merge(*atlas_group));
  EXPECT_EQ(geometry_group->entries.size(), 6u);

  EXPECT_TRUE(vs_program->WriteToMsl("vs_main", wgx::MslOptions{}).success);
  EXPECT_TRUE(vs_program->WriteToGlsl("vs_main", wgx::GlslOptions{}).success);
  EXPECT_TRUE(vs_program->WriteToSpirv("vs_main", wgx::SpirvOptions{}).success);
}

TEST(ShaderWriter, ComposeBlendColorFiltersUseSharedBlendFunctions) {
  auto path = MakePath();
  skity::Paint paint;
  skity::WGSLPathGeometry geometry{path, paint, false};
  skity::WGSLSolidColor fragment{paint.GetColor4f()};
  auto filter = skity::ColorFilters::Compose(
      skity::ColorFilters::Blend(0xff00ff00, skity::BlendMode::kSrcATop),
      skity::ColorFilters::Blend(0xffff0000, skity::BlendMode::kPlus));
  fragment.SetFilter(skity::WGXFilterFragment::Make(filter.get()));

  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  auto fs = shader_writer.GenFSSourceWGSL();
  EXPECT_NE(fs.find("fn blend_color_filter_0(src: vec4<f32>, dst: "
                    "vec4<f32>)"),
            std::string::npos);
  EXPECT_NE(fs.find("fn blend_color_filter_1(src: vec4<f32>, dst: "
                    "vec4<f32>)"),
            std::string::npos);
  EXPECT_NE(fs.find("return blend_color_filter_0(uBlendSrcColor_0, "
                    "input_color);"),
            std::string::npos);
  EXPECT_NE(fs.find("return blend_color_filter_1(uBlendSrcColor_1, "
                    "input_color);"),
            std::string::npos);

  auto program = wgx::Program::Parse(fs);
  ASSERT_NE(program, nullptr);
  ASSERT_FALSE(program->GetDiagnosis().has_value());
  wgx::SpirvOptions options;
  EXPECT_TRUE(program->WriteToSpirv("fs_main", options).success);
}

TEST(ShaderWriter, PathWithSolidColorAndProgrammableBlending) {
  auto path = MakePath();
  skity::Paint paint;
  paint.SetColor(0xff00ff00);
  skity::Color4f color = paint.GetColor4f();
  skity::WGSLPathGeometry geometry{path, paint, false};
  skity::WGSLSolidColor fragment{color};
  fragment.SetProgrammableBlending(skity::WGXProgrammableBlending::Make(
      skity::BlendMode::kOverlay, skity::DstReadStrategy::kFramebufferFetch));
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs = shader_writer.GenFSSourceWGSL();
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_FALSE(geometry.AffectsFragment());
  ASSERT_FALSE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_Path");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kPath));
  ASSERT_EQ(shader_writer.GetFSShaderName(), "FS_SolidColor");
  ASSERT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kSolid));
  ASSERT_TRUE(CompareShader(vs, GetPathGeometryVS()));
  ASSERT_TRUE(CompareShader(fs, GetSolidColorWithProgrammableBlendingFS()));
}

TEST(ShaderWriter, PathWithSolidColorAndTextureCopyProgrammableBlending) {
  auto path = MakePath();
  skity::Paint paint;
  paint.SetColor(0xff00ff00);
  skity::Color4f color = paint.GetColor4f();
  skity::WGSLPathGeometry geometry{path, paint, false};
  skity::WGSLSolidColor fragment{color};
  fragment.SetProgrammableBlending(skity::WGXProgrammableBlending::Make(
      skity::BlendMode::kOverlay, skity::DstReadStrategy::kTextureCopy));
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs = shader_writer.GenFSSourceWGSL();
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_FALSE(geometry.AffectsFragment());
  ASSERT_FALSE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_Path");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kPath));
  ASSERT_EQ(shader_writer.GetFSShaderName(), "FS_SolidColor");
  ASSERT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kSolid));
  ASSERT_TRUE(CompareShader(vs, GetPathGeometryVS()));
  ASSERT_NE(fs.find("@builtin(position) frag_pos: vec4<f32>"),
            std::string::npos);
  ASSERT_NE(fs.find("@group(2) @binding(0) var<uniform>  uDstUVMapping"),
            std::string::npos);
  ASSERT_NE(fs.find("@group(2) @binding(1) var           uDstSampler"),
            std::string::npos);
  ASSERT_NE(fs.find("@group(2) @binding(2) var           uDstTexture"),
            std::string::npos);
  ASSERT_NE(
      fs.find("var dst_uv : vec2<f32> = input.frag_pos.xy * uDstUVMapping.xy + "
              "uDstUVMapping.zw;"),
      std::string::npos);
  ASSERT_NE(
      fs.find(
          "var dst_color: vec4<f32> = textureSample(uDstTexture, uDstSampler, "
          "dst_uv);"),
      std::string::npos);
  ASSERT_NE(fs.find("var mask_alpha: f32 = 1.0;"), std::string::npos);
  ASSERT_NE(fs.find("color = mix(dst_color, blending(color, dst_color), "
                    "mask_alpha);"),
            std::string::npos);
}

TEST(ShaderWriter, PathAAPlusTextureCopyBlendsWithFragmentMask) {
  auto path = MakePath();
  skity::Paint paint;
  paint.SetColor(0xff00ff00);
  skity::WGSLPathAAGeometry geometry{path, paint};
  skity::WGSLSolidColor fragment{paint.GetColor4f()};
  fragment.SetProgrammableBlending(skity::WGXProgrammableBlending::Make(
      skity::BlendMode::kPlus, skity::DstReadStrategy::kTextureCopy));

  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  auto fs = shader_writer.GenFSSourceWGSL();
  EXPECT_EQ(fs.find("color = color * mask_alpha;"), std::string::npos);
  EXPECT_NE(fs.find("result = min(src + dst, vec4<f32>(1.0));"),
            std::string::npos);
  EXPECT_NE(fs.find("if mask_alpha <= 0.0"), std::string::npos);
  EXPECT_NE(fs.find("color = mix(dst_color, blending(color, dst_color), "
                    "mask_alpha);"),
            std::string::npos);

  auto program = wgx::Program::Parse(fs);
  ASSERT_NE(program, nullptr);
  ASSERT_FALSE(program->GetDiagnosis().has_value());
  wgx::SpirvOptions options;
  EXPECT_TRUE(program->WriteToSpirv("fs_main", options).success);
}

TEST(ShaderWriter, PathAAWritesFixedCoverageOutput) {
  auto path = MakePath();
  skity::Paint paint;
  skity::WGSLPathAAGeometry geometry{path, paint};
  skity::WGSLSolidColor fragment{paint.GetColor4f()};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};

  auto fs = shader_writer.GenFSSourceWGSL(skity::HWBlendOutput::kCoverage);
  EXPECT_NE(fs.find("color = vec4<f32>(mask_alpha);"), std::string::npos);
  EXPECT_EQ(shader_writer.GetPipelineKey(skity::HWBlendOutput::kCoverage)
                .primary_blend_output,
            skity::HWBlendOutput::kCoverage);

  auto program = wgx::Program::Parse(fs);
  ASSERT_NE(program, nullptr);
  ASSERT_FALSE(program->GetDiagnosis().has_value());
  wgx::SpirvOptions options;
  EXPECT_TRUE(program->WriteToSpirv("fs_main", options).success);
}

TEST(ShaderWriter, PathAAWritesDualSourceOutputs) {
  auto path = MakePath();
  skity::Paint paint;
  skity::WGSLPathAAGeometry geometry{path, paint};
  skity::WGSLSolidColor fragment{paint.GetColor4f()};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};

  auto fs =
      shader_writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage,
                                    skity::HWBlendOutput::kCoverage);
  EXPECT_NE(fs.find("@location(0) @blend_src(0) primary"), std::string::npos);
  EXPECT_NE(fs.find("@location(0) @blend_src(1) secondary"), std::string::npos);
  EXPECT_NE(fs.find("output.primary = color * mask_alpha;"), std::string::npos);
  EXPECT_NE(fs.find("output.secondary = vec4<f32>(mask_alpha);"),
            std::string::npos);
  auto dual_source_key =
      shader_writer.GetPipelineKey(skity::HWBlendOutput::kSourceTimesCoverage,
                                   skity::HWBlendOutput::kCoverage);
  EXPECT_EQ(dual_source_key.secondary_blend_output,
            skity::HWBlendOutput::kCoverage);

  EXPECT_NE(dual_source_key, shader_writer.GetPipelineKey());

  auto program = wgx::Program::Parse(fs);
  ASSERT_NE(program, nullptr);
  ASSERT_FALSE(program->GetDiagnosis().has_value());
  wgx::SpirvOptions options;
  EXPECT_TRUE(program->WriteToSpirv("fs_main", options).success);
}

TEST(ShaderWriter, RRectWithSolidColor) {
  auto rrect =
      skity::RRect::MakeRectXY(skity::Rect::MakeLTRB(0, 0, 100, 100), 10, 10);
  skity::Paint paint;
  paint.SetColor(0xff00ff00);
  const skity::WGSLRRectGeometry::Instance first_instance{};
  const std::vector<skity::WGSLRRectGeometry::Instance> additional_instances;
  skity::WGSLRRectGeometry geometry{first_instance, additional_instances};
  skity::WGSLSolidVertexColor fragment{};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs =
      shader_writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage);
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_TRUE(geometry.AffectsFragment());
  ASSERT_TRUE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_RRect_SolidVertexColor");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kRRect,
                                       skity::HWFragmentKeyType::kSolidVertex));
  ASSERT_EQ(shader_writer.GetFSShaderName(), "FS_SolidVertexColor_RRect");
  ASSERT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kSolidVertex,
                                       skity::HWGeometryFSKeyType::kRRect));
  ASSERT_TRUE(CompareShader(vs, GetRRectGeometryVS()));
  ASSERT_TRUE(CompareShader(fs, GetSolidColorRRectFS()));
}

TEST(ShaderWriter, RRectWithLinearGradient) {
  auto rrect =
      skity::RRect::MakeRectXY(skity::Rect::MakeLTRB(0, 0, 100, 100), 10, 10);
  skity::Paint paint;
  skity::Vec4 colors[] = {
      skity::Vec4{0.f, 0.f, 1.f, 1.f},
      skity::Vec4{1.f, 0.f, 0.f, 1.f},
  };
  std::vector<skity::Point> pts = {
      skity::Point{0.f, 0.f, 0.f, 1.f},
      skity::Point{256.f, 0.f, 0.f, 1.f},
  };
  paint.SetShader(skity::Shader::MakeLinear(pts.data(), colors, nullptr, 2));

  const skity::WGSLRRectGeometry::Instance first_instance{};
  const std::vector<skity::WGSLRRectGeometry::Instance> additional_instances;
  skity::WGSLRRectGeometry geometry{first_instance, additional_instances};
  skity::Shader::GradientInfo gradient_info;
  auto gradient_type = paint.GetShader()->AsGradient(&gradient_info);
  skity::WGSLGradientFragment fragment{gradient_info, gradient_type,
                                       paint.GetAlphaF(), skity::Matrix{}};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};
  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs =
      shader_writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage);
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_TRUE(geometry.AffectsFragment());
  ASSERT_TRUE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_RRect_Gradient");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kRRect,
                                       skity::HWFragmentKeyType::kGradient));
  ASSERT_EQ(shader_writer.GetFSShaderName(),
            "FS_GradientLinear2OffsetFastColorFast_RRect");
  ASSERT_EQ(
      shader_writer.GetFSKey(),
      skity::MakeFunctionBaseKey(
          skity::MakeMainKey(skity::HWFragmentKeyType::kGradient, 0b11001001),
          skity::HWGeometryFSKeyType::kRRect));
  ASSERT_TRUE(CompareShader(vs, GetRRectGeometryGradientVS()));
  ASSERT_TRUE(CompareShader(fs, GetLinearGradientRRectFS()));
}

TEST(ShaderWriter, RRectWithTexture) {
  auto rrect =
      skity::RRect::MakeRectXY(skity::Rect::MakeLTRB(0, 0, 100, 100), 10, 10);
  skity::Paint paint;
  const skity::WGSLRRectGeometry::Instance first_instance{};
  const std::vector<skity::WGSLRRectGeometry::Instance> additional_instances;
  skity::WGSLRRectGeometry geometry{first_instance, additional_instances};
  std::shared_ptr<skity::Pixmap> pixmap = std::make_shared<skity::Pixmap>(
      500, 500, skity::AlphaType::kUnpremul_AlphaType, skity::ColorType::kRGBA);
  auto image = skity::Image::MakeImage(pixmap);
  auto shader = std::make_shared<skity::PixmapShader>(
      image, skity::SamplingOptions{}, skity::TileMode::kClamp,
      skity::TileMode::kClamp, skity::Matrix{});
  skity::WGSLTextureFragment fragment{shader,          nullptr, nullptr, 1.0f,
                                      skity::Matrix{}, 500,     500};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};

  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs =
      shader_writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage);
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_TRUE(geometry.AffectsFragment());
  ASSERT_TRUE(fragment.AffectsVertex());
  ASSERT_EQ(shader_writer.GetVSShaderName(), "VS_RRect_Texture");
  ASSERT_EQ(shader_writer.GetVSKey(),
            skity::MakeFunctionBaseKey(skity::HWGeometryKeyType::kRRect,
                                       skity::HWFragmentKeyType::kTexture));
  ASSERT_EQ(shader_writer.GetFSShaderName(), "FS_Texture_RRect");
  ASSERT_EQ(shader_writer.GetFSKey(),
            skity::MakeFunctionBaseKey(skity::HWFragmentKeyType::kTexture,
                                       skity::HWGeometryFSKeyType::kRRect));
  ASSERT_TRUE(CompareShader(vs, GetRRectTextureVS()));
  ASSERT_TRUE(CompareShader(fs, GetTextureRRectFS()));
}

TEST(ShaderWriter, BlurredRRectWithSolidColor) {
  skity::WGSLBlurredRRectGeometry::Instance instance{};
  std::vector<skity::WGSLBlurredRRectGeometry::Instance> additional_instances;
  skity::WGSLBlurredRRectGeometry geometry(instance, additional_instances);
  skity::WGSLSolidVertexColor fragment{};
  skity::HWWGSLShaderWriter shader_writer{&geometry, &fragment};

  std::string vs = shader_writer.GenVSSourceWGSL();
  std::string fs =
      shader_writer.GenFSSourceWGSL(skity::HWBlendOutput::kSourceTimesCoverage);
  ASSERT_TRUE(geometry.IsSnippet());
  ASSERT_TRUE(fragment.IsSnippet());
  ASSERT_TRUE(geometry.AffectsFragment());
  ASSERT_TRUE(fragment.AffectsVertex());
  EXPECT_EQ(shader_writer.GetVSShaderName(),
            "VS_BlurredRRect_SolidVertexColor");
  EXPECT_EQ(shader_writer.GetFSShaderName(),
            "FS_SolidVertexColor_BlurredRRect");
  EXPECT_NE(fs.find("calculate_blurred_rrect_alpha"), std::string::npos);

  auto vs_program = wgx::Program::Parse(vs);
  ASSERT_NE(vs_program, nullptr);
  ASSERT_FALSE(vs_program->GetDiagnosis().has_value())
      << vs_program->GetDiagnosis()->message;
  EXPECT_TRUE(vs_program->WriteToGlsl("vs_main", wgx::GlslOptions{}).success);
  EXPECT_TRUE(vs_program->WriteToMsl("vs_main", wgx::MslOptions{}).success);
  EXPECT_TRUE(vs_program->WriteToSpirv("vs_main", wgx::SpirvOptions{}).success);

  auto fs_program = wgx::Program::Parse(fs);
  ASSERT_NE(fs_program, nullptr);
  ASSERT_FALSE(fs_program->GetDiagnosis().has_value())
      << fs_program->GetDiagnosis()->message;
  EXPECT_TRUE(fs_program->WriteToGlsl("fs_main", wgx::GlslOptions{}).success);
  EXPECT_TRUE(fs_program->WriteToMsl("fs_main", wgx::MslOptions{}).success);
  EXPECT_TRUE(fs_program->WriteToSpirv("fs_main", wgx::SpirvOptions{}).success);
}
