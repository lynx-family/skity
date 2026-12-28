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

std::optional<uint32_t> SingleTextureIndex(const TextGeometryData& data) {
  for (uint32_t i = 0; i < data.textures.size(); ++i) {
    if (data.used_texture_mask == (1u << i)) {
      return i;
    }
  }
  return std::nullopt;
}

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
      data_(data),
      single_texture_index_(SingleTextureIndex(data)) {}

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
      return single_texture_index_ ? HWGeometryFSKeyType::kTextA8SinglePage
                                   : HWGeometryFSKeyType::kTextA8;
    case TextAtlasEffect::kSDFCoverage:
      return single_texture_index_ ? HWGeometryFSKeyType::kTextSDFSinglePage
                                   : HWGeometryFSKeyType::kTextSDF;
    case TextAtlasEffect::kColor:
      return single_texture_index_ ? HWGeometryFSKeyType::kTextColorSinglePage
                                   : HWGeometryFSKeyType::kTextColor;
    case TextAtlasEffect::kColorSwizzleRB:
      return single_texture_index_
                 ? HWGeometryFSKeyType::kTextColorSwizzleRBSinglePage
                 : HWGeometryFSKeyType::kTextColorSwizzleRB;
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
  let uv: vec2<f32> = vec2<f32>(
      input.a_offset.x * input.a_uv.x + input.a_offset.z * input.a_uv.z,
      input.a_offset.y * input.a_uv.y + input.a_offset.w * input.a_uv.w);
)";
  if (data_.layer_to_local) {
    ss << R"(
  local_pos = (uTextLayerToLocal * common_slot.userTransform *
               vec4<f32>(pos, 0.0, 1.0)).xy;
)";
  }
  ss << R"(
  output.pos = get_vertex_position(pos, common_slot);
  output.v_txt_index = get_texture_index(uv.x);
  let texel_uv: vec2<f32> = get_texture_uv(uv);
  let atlas_size_inv: vec2<f32> = common_slot.extraInfo.zw;
  output.v_uv = texel_uv * atlas_size_inv;
)";
}

std::optional<std::vector<std::string>> WGSLTextGeometry::GetVarings() const {
  return std::vector<std::string>{
      "@interpolate(flat) v_txt_index: i32",
      "v_uv: vec2<f32>",
  };
}

void WGSLTextGeometry::WriteFSFunctionsAndStructs(std::stringstream& ss) const {
  ss << R"(
fn get_text_atlas_color(font_index: i32, texture_uv: vec2<f32>) -> vec4<f32> {
  if font_index == 0 {
    return textureSampleLevel(uTextAtlas0, uTextSampler, texture_uv, 0.0);
  } else if font_index == 1 {
    return textureSampleLevel(uTextAtlas1, uTextSampler, texture_uv, 0.0);
  } else if font_index == 2 {
    return textureSampleLevel(uTextAtlas2, uTextSampler, texture_uv, 0.0);
  } else if font_index == 3 {
    return textureSampleLevel(uTextAtlas3, uTextSampler, texture_uv, 0.0);
  } else {
    return textureSampleLevel(uTextAtlas0, uTextSampler, texture_uv, 0.0);
  }
}
)";
}

void WGSLTextGeometry::WriteFSUniforms(std::stringstream& ss) const {
  ss << R"(
@group(3) @binding(0) var uTextSampler: sampler;
@group(3) @binding(1) var uTextAtlas0: texture_2d<f32>;
@group(3) @binding(2) var uTextAtlas1: texture_2d<f32>;
@group(3) @binding(3) var uTextAtlas2: texture_2d<f32>;
@group(3) @binding(4) var uTextAtlas3: texture_2d<f32>;
)";
}

const char* WGSLTextGeometry::AtlasSample() const {
  // Keep the four texture references for binding reflection. A literal page
  // lets the fragment compiler fold the selection without changing the VS.
  return single_texture_index_
             ? "get_text_atlas_color(0, input.v_uv)"
             : "get_text_atlas_color(input.v_txt_index, input.v_uv)";
}

void WGSLTextGeometry::WriteFSColor(std::stringstream& ss) const {
  if (data_.effect != TextAtlasEffect::kColor &&
      data_.effect != TextAtlasEffect::kColorSwizzleRB) {
    return;
  }

  ss << "  let text_paint_alpha: f32 = color.a;\n";
  ss << "  color = " << AtlasSample() << ";\n";
  if (data_.effect == TextAtlasEffect::kColorSwizzleRB) {
    ss << "  color = color.bgra;\n";
  }
  ss << "  color *= text_paint_alpha;\n";
}

void WGSLTextGeometry::WriteFSAlphaMask(std::stringstream& ss) const {
  if (data_.effect == TextAtlasEffect::kA8Coverage) {
    ss << "  mask_alpha = " << AtlasSample() << ".r;\n";
  } else if (data_.effect == TextAtlasEffect::kSDFCoverage) {
    ss << "  var distance: f32 = " << AtlasSample() << ".r;\n";
    ss << R"(
  distance = 7.96875 * (distance - 0.5019608);

  var dist_grad:vec2<f32> = vec2<f32>(dFdx(distance), dFdy(distance));
  let dg_len2: f32 = dot(dist_grad, dist_grad);
  if(dg_len2 < 0.0001) {
    dist_grad = vec2<f32>(0.7071);
  } else {
    dist_grad = dist_grad * inversesqrt(dg_len2);
  }
  // The SDF filter width uses derivatives in atlas texels.
  let dims: vec2<u32> = textureDimensions(uTextAtlas0);
  let atlas_size: vec2<f32> = vec2<f32>(f32(dims.x), f32(dims.y));
  let texel_uv: vec2<f32> = input.v_uv * atlas_size;
  let jacobian: mat2x2<f32> = mat2x2<f32>(dFdx(texel_uv), dFdy(texel_uv));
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

  // All pages in a batch have the same size. Use the page bound to slot zero
  // after single-page remapping.
  size_t texture_index = single_texture_index_.value_or(0);
  if (!data_.textures[texture_index]) {
    return;
  }
  const auto& desc = data_.textures[texture_index]->GetDescriptor();
  if (desc.width == 0 || desc.height == 0) {
    return;
  }
  const Vec2 atlas_size_inv{1.f / desc.width, 1.f / desc.height};
  if (!UploadCommonInfo(cmd, context, transform, clip_depth, atlas_size_inv)) {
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

  auto geometry_group = cmd->pipeline->GetBindingGroup(3);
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

  auto sampler_entry = geometry_group->GetEntry(0);
  if (sampler_entry == nullptr ||
      sampler_entry->type != wgx::BindingType::kSampler) {
    return;
  }
  UploadBindGroup(geometry_group->group, sampler_entry, cmd, data_.sampler);

  // Only slot zero is remapped. Later slots keep their normal fallback.
  for (size_t i = 0; i < data_.textures.size(); ++i) {
    auto texture_entry = geometry_group->GetEntry(i + 1);
    if (texture_entry == nullptr ||
        texture_entry->type != wgx::BindingType::kTexture) {
      return;
    }
    if (i > 0 && data_.textures[i]) {
      texture_index = i;
    }
    UploadBindGroup(geometry_group->group, texture_entry, cmd,
                    data_.textures[texture_index]);
  }
}

}  // namespace skity
