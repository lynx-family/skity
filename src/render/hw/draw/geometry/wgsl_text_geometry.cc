// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/draw/geometry/wgsl_text_geometry.hpp"

#include <type_traits>

#include "src/graphic/color_transform.hpp"
#include "src/logging.hpp"
#include "src/render/hw/draw/wgx_utils.hpp"
#include "src/render/hw/hw_draw.hpp"
#include "src/render/hw/hw_stage_buffer.hpp"
#include "src/tracing.hpp"

namespace skity {
namespace {

constexpr HWFunctionBaseKey kHasLayerToLocal = 1;

struct Instance {
  Vec4 vertex_coord;
  Vec4 texture_coord;
  Vec4 color;
};

static_assert(std::is_trivially_copyable_v<GlyphRect>);
static_assert(sizeof(GlyphRect) == 32);
static_assert(sizeof(Instance) == 48);

}  // namespace

WGSLTextGeometry::WGSLTextGeometry(const TextGeometryData& data)
    : HWWGSLGeometry(Flags::kSnippet | Flags::kAffectsFragment |
                     ((data.effect == TextAtlasEffect::kColor ||
                       data.effect == TextAtlasEffect::kColorSwizzleRB)
                          ? Flags::kAffectsFragmentColor
                          : 0)),
      data_(data) {}

std::vector<GPUVertexBufferLayout> WGSLTextGeometry::GetBufferLayout() {
  return std::vector<GPUVertexBufferLayout>{
      GPUVertexBufferLayout{
          4 * sizeof(float),
          GPUVertexStepMode::kVertex,
          {
              GPUVertexAttribute{
                  GPUVertexFormat::kFloat32x4,
                  0,
                  0,
              },
          },
      },
      GPUVertexBufferLayout{
          12 * sizeof(float),
          GPUVertexStepMode::kInstance,
          {
              GPUVertexAttribute{
                  GPUVertexFormat::kFloat32x4,
                  0,
                  1,
              },
              GPUVertexAttribute{
                  GPUVertexFormat::kFloat32x4,
                  4 * sizeof(float),
                  2,
              },
              GPUVertexAttribute{
                  GPUVertexFormat::kFloat32x4,
                  8 * sizeof(float),
                  3,
              },
          },
      },
  };
}

HWFunctionBaseKey WGSLTextGeometry::GetMainKey() const {
  return MakeMainKey(HWGeometryKeyType::kText,
                     data_.layer_to_local.has_value() ? kHasLayerToLocal : 0);
}

HWFunctionBaseKey WGSLTextGeometry::GetFSSubKey() const {
  switch (data_.effect) {
    case TextAtlasEffect::kA8Coverage:
      return HWGeometryFSKeyType::kTextA8;
    case TextAtlasEffect::kSDFCoverage:
      return HWGeometryFSKeyType::kTextSDF;
    case TextAtlasEffect::kColor:
      return HWGeometryFSKeyType::kTextColor;
    case TextAtlasEffect::kColorSwizzleRB:
      return HWGeometryFSKeyType::kTextColorSwizzleRB;
  }
  return HWGeometryFSKeyType::kNone;
}

void WGSLTextGeometry::WriteVSFunctionsAndStructs(std::stringstream& ss) const {
  ss << CommonVertexWGSL();
  ss << R"(
fn get_texture_index(u: f32) -> i32 {
  return i32(u) >> 14;
}

fn get_texture_uv(uv: vec2<f32>) -> vec2<f32> {
  let u: i32 = i32(uv.x);
  return vec2<f32>(f32(u & 0x3FFF), uv.y);
}
)";
}

void WGSLTextGeometry::WriteVSUniforms(std::stringstream& ss) const {
  ss << "@group(0) @binding(0) var<uniform> common_slot: CommonSlot;\n";
  if (data_.layer_to_local) {
    // Bindings 0..4 hold the sampler and four atlas textures in the fragment
    // stage.
    ss << "@group(3) @binding(5) var<uniform> "
          "uTextLayerToLocal: mat4x4<f32>;\n";
  }
}

void WGSLTextGeometry::WriteVSInput(std::stringstream& ss) const {
  ss << R"(
struct VSInput {
  @location(0) a_offset: vec4<f32>,
  @location(1) a_pos: vec4<f32>,
  @location(2) a_uv: vec4<f32>,
  @location(3) color: vec4<f32>,
};
)";
}

void WGSLTextGeometry::WriteVSMain(std::stringstream& ss) const {
  ss << R"(
  let pos: vec2<f32> = vec2<f32>(
      input.a_offset.x * input.a_pos.x + input.a_offset.z * input.a_pos.z,
      input.a_offset.y * input.a_pos.y + input.a_offset.w * input.a_pos.w);
  // Interpolate only glyph-local texels. Adding a large atlas origin before
  // interpolation loses fractional precision and changes coverage after packing.
  let uv_lt: vec2<f32> = get_texture_uv(input.a_uv.xy);
  let uv_rb: vec2<f32> = get_texture_uv(input.a_uv.zw);
  let uv: vec2<f32> = input.a_offset.zw * (uv_rb - uv_lt);
)";
  if (data_.layer_to_local) {
    ss << R"(
  local_pos = (uTextLayerToLocal * common_slot.userTransform *
               vec4<f32>(pos, 0.0, 1.0)).xy;
)";
  }
  ss << R"(
  output.pos = get_vertex_position(pos, common_slot);
  output.v_txt_index = get_texture_index(input.a_uv.x);
  output.v_uv = uv;
  output.v_atlas_origin = vec2<i32>(i32(uv_lt.x), i32(uv_lt.y));
)";
}

std::optional<std::vector<std::string>> WGSLTextGeometry::GetVarings() const {
  return std::vector<std::string>{
      "@interpolate(flat) v_txt_index: i32",
      "v_uv: vec2<f32>",
      "@interpolate(flat) v_atlas_origin: vec2<i32>",
  };
}

void WGSLTextGeometry::WriteFSFunctionsAndStructs(std::stringstream& ss) const {
  ss << R"(
// Integer addressing keeps the origin out of fractional filter arithmetic.
// Text atlases have one mip level and identical min/mag filter modes.
fn clamp_text_texel(p: vec2<i32>, dimensions: vec2<u32>) -> vec2<i32> {
  var x: i32 = p.x;
  var y: i32 = p.y;
  if x < 0 { x = 0; }
  if y < 0 { y = 0; }
  if x >= i32(dimensions.x) { x = i32(dimensions.x) - 1; }
  if y >= i32(dimensions.y) { y = i32(dimensions.y) - 1; }
  return vec2<i32>(x, y);
}

fn load_text_texel(font_index: i32, p: vec2<i32>) -> vec4<f32> {
  if font_index == 1 {
    return textureLoad(uTextAtlas1,
        clamp_text_texel(p, textureDimensions(uTextAtlas1)), 0);
  } else if font_index == 2 {
    return textureLoad(uTextAtlas2,
        clamp_text_texel(p, textureDimensions(uTextAtlas2)), 0);
  } else if font_index == 3 {
    return textureLoad(uTextAtlas3,
        clamp_text_texel(p, textureDimensions(uTextAtlas3)), 0);
  } else {
    return textureLoad(uTextAtlas0,
        clamp_text_texel(p, textureDimensions(uTextAtlas0)), 0);
  }
}

fn get_text_atlas_color(font_index: i32, uv: vec2<f32>,
                        origin: vec2<i32>) -> vec4<f32> {
  if uTextLinearFilter == u32(0) {
    return load_text_texel(font_index, origin + vec2<i32>(i32(floor(uv.x)), i32(floor(uv.y))));
  }
  let p: vec2<f32> = uv - vec2<f32>(0.5);
  let base: vec2<i32> = origin + vec2<i32>(i32(floor(p.x)), i32(floor(p.y)));
  let weight: vec2<f32> = fract(p);
  let top: vec4<f32> = mix(load_text_texel(font_index, base),
      load_text_texel(font_index, base + vec2<i32>(1, 0)), weight.x);
  let bottom: vec4<f32> = mix(load_text_texel(font_index, base + vec2<i32>(0, 1)),
      load_text_texel(font_index, base + vec2<i32>(1, 1)), weight.x);
  return mix(top, bottom, weight.y);
}

)";
}

void WGSLTextGeometry::WriteFSUniforms(std::stringstream& ss) const {
  ss << R"(
@group(3) @binding(0) var<uniform> uTextLinearFilter: u32;
@group(3) @binding(1) var uTextAtlas0: texture_2d<f32>;
@group(3) @binding(2) var uTextAtlas1: texture_2d<f32>;
@group(3) @binding(3) var uTextAtlas2: texture_2d<f32>;
@group(3) @binding(4) var uTextAtlas3: texture_2d<f32>;
)";
}

void WGSLTextGeometry::WriteFSColor(std::stringstream& ss) const {
  if (data_.effect != TextAtlasEffect::kColor &&
      data_.effect != TextAtlasEffect::kColorSwizzleRB) {
    return;
  }

  ss << R"(
  let text_paint_alpha: f32 = color.a;
  color = get_text_atlas_color(input.v_txt_index, input.v_uv, input.v_atlas_origin);
)";
  if (data_.effect == TextAtlasEffect::kColorSwizzleRB) {
    ss << "  color = color.bgra;\n";
  }
  ss << "  color *= text_paint_alpha;\n";
}

void WGSLTextGeometry::WriteFSAlphaMask(std::stringstream& ss) const {
  if (data_.effect == TextAtlasEffect::kA8Coverage) {
    ss << R"(
  mask_alpha = get_text_atlas_color(input.v_txt_index, input.v_uv, input.v_atlas_origin).r;
)";
  } else if (data_.effect == TextAtlasEffect::kSDFCoverage) {
    ss << R"(
  var distance: f32 = get_text_atlas_color(input.v_txt_index, input.v_uv, input.v_atlas_origin).r;
  distance = 7.96875 * (distance - 0.5019608);

  var dist_grad:vec2<f32> = vec2<f32>(dFdx(distance), dFdy(distance));
  let dg_len2: f32 = dot(dist_grad, dist_grad);
  if(dg_len2 < 0.0001) {
    dist_grad = vec2<f32>(0.7071);
  } else {
    dist_grad = dist_grad * inversesqrt(dg_len2);
  }
  let jacobian: mat2x2<f32> = mat2x2<f32>(dFdx(input.v_uv), dFdy(input.v_uv));
  let grad: vec2<f32> = jacobian * dist_grad;
  let afwidth: f32 = 0.65 * length(grad);

  mask_alpha = smoothstep(-afwidth, afwidth, distance);
)";
  }
}

void WGSLTextGeometry::PrepareCMD(Command* cmd, HWDrawContext* context,
                                  const Matrix& transform, float clip_depth,
                                  Command* stencil_cmd) {
  SKITY_TRACE_EVENT(WGSLTextGeometry_PrepareCMD);

  if (cmd == nullptr || cmd->pipeline == nullptr) {
    return;
  }

  cmd->vertex_buffer = context->static_buffer->GetUnitQuadVertexBufferView();
  cmd->index_buffer = context->static_buffer->GetUnitQuadIndexBufferView();
  cmd->index_count = cmd->index_buffer.range / sizeof(uint32_t);

  auto* stage_buffer = context->stageBuffer;
  stage_buffer->BeginWritingInstance(data_.quads.size() * sizeof(Instance),
                                     alignof(Instance));
  size_t index = 0;
  auto write_span = [&](const TextGeometryData::ColorSpan& span) {
    // The target space is only known at submission.
    auto color = span.color;
    if (span.space != context->target_space) {
      color = ColorTransformSteps::Resolve(span.space, context->target_space)
                  .Apply(color);
    }
    const size_t end = index + span.count;
    DEBUG_CHECK(end <= data_.quads.size());
    for (; index < end; ++index) {
      const auto& quad = data_.quads[index];
      stage_buffer->AppendInstance<Instance>(
          quad.vertex_coord, Vec4{quad.texture_coord_tl, quad.texture_coord_br},
          color);
    }
  };
  write_span(data_.first_span);
  for (const auto& span : data_.additional_spans) {
    write_span(span);
  }
  DEBUG_CHECK(index == data_.quads.size());
  auto instance_buffer_view = stage_buffer->EndWritingInstance();
  cmd->instance_count = instance_buffer_view.range / sizeof(Instance);
  cmd->instance_buffer = instance_buffer_view;

  auto pipeline = cmd->pipeline;

  auto group = pipeline->GetBindingGroup(0);
  if (group == nullptr) {
    return;
  }

  // bind CommonSlot
  auto common_slot = group->GetEntry(0);

  if (!SetupCommonInfo(common_slot, context->mvp, transform, clip_depth)) {
    return;
  }

  UploadBindGroup(group->group, common_slot, cmd, context);

  auto geometry_group = pipeline->GetBindingGroup(3);
  if (geometry_group == nullptr) {
    return;
  }

  if (data_.layer_to_local) {
    auto entry = geometry_group->GetEntry(5);
    if (entry == nullptr || entry->type_definition == nullptr ||
        entry->type_definition->name != "mat4x4<f32>") {
      return;
    }
    entry->type_definition->SetData(&*data_.layer_to_local, sizeof(Matrix));
    UploadBindGroup(geometry_group->group, entry, cmd, context);
  }

  if (data_.textures[0] == nullptr) {
    return;
  }
  auto filter_entry = geometry_group->GetEntry(0);
  if (filter_entry == nullptr || filter_entry->type_definition == nullptr ||
      filter_entry->type_definition->name != "u32") {
    return;
  }
  uint32_t linear_filter = 0;
  if (data_.sampler) {
    const auto& descriptor = data_.sampler->GetDescriptor();
    DEBUG_CHECK(descriptor.min_filter == descriptor.mag_filter);
    linear_filter = descriptor.mag_filter == GPUFilterMode::kLinear ? 1u : 0u;
  }
  filter_entry->type_definition->SetData(&linear_filter, sizeof(linear_filter));
  UploadBindGroup(geometry_group->group, filter_entry, cmd, context);

  std::shared_ptr<GPUTexture> last_texture;
  for (size_t i = 0; i < data_.textures.size(); ++i) {
    auto texture_entry = geometry_group->GetEntry(i + 1);
    if (texture_entry == nullptr ||
        texture_entry->type != wgx::BindingType::kTexture) {
      return;
    }
    if (data_.textures[i] != nullptr) {
      last_texture = data_.textures[i];
    }
    if (last_texture == nullptr) {
      return;
    }
    UploadBindGroup(geometry_group->group, texture_entry, cmd, last_texture);
  }
}

}  // namespace skity
