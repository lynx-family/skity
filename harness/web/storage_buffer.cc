// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <algorithm>
#include <cstring>
#include <vector>

#include "harness/web/cases.hpp"
#include "src/gpu/gpu_context_impl.hpp"
#include "src/gpu/web/gpu_texture_web.hpp"
#include "src/render/hw/draw/wgx_utils.hpp"

namespace skity {
namespace web_harness {

const char* DrawStorageBuffer(GPUContext* context, WGPUTexture target) {
  auto* device = static_cast<GPUContextImpl*>(context)->GetGPUDevice();
  const auto& caps = device->GetCaps();
  if (!caps.supports_vertex_storage_buffer ||
      !caps.supports_fragment_storage_buffer) {
    return "Expected storage buffers in both graphics stages";
  }

  // Both stages read the same binding. Each draw exposes just one record,
  // even though both records live in the same buffer.
  constexpr char kShader[] = R"(
struct Draw {
  offset: vec2<f32>,
  color: vec4<f32>,
}
@group(0) @binding(3) var<uniform> tint: vec4<f32>;
@group(1) @binding(3) var<storage, read> draws: array<Draw>;
@vertex fn vs_main(@location(0) position: vec2<f32>) -> @builtin(position) vec4<f32> {
  return vec4<f32>(position + draws[0].offset, 0.0, 1.0);
}
@fragment fn fs_main() -> @location(0) vec4<f32> {
  if (arrayLength(&draws) != 1) {
    return vec4<f32>(0.0, 0.0, 1.0, 1.0);
  }
  return draws[0].color * tint;
}
)";
  GPUShaderSourceWGX source;
  source.module = device->CreateShaderModule({GPULabel("storage"), kShader});
  if (!source.module) {
    return "Failed to create storage buffer shader module";
  }
  GPUShaderFunctionDescriptor shader{};
  shader.source_type = GPUShaderSourceType::kWGX;
  shader.shader_source = &source;
  GPURenderPipelineDescriptor desc{};
  source.entry_point = "vs_main";
  shader.stage = GPUShaderStage::kVertex;
  desc.vertex_function = device->CreateShaderFunction(shader);
  source.entry_point = "fs_main";
  shader.stage = GPUShaderStage::kFragment;
  desc.fragment_function = device->CreateShaderFunction(shader);
  std::vector<GPUVertexBufferLayout> layout = {
      {2 * sizeof(float),
       GPUVertexStepMode::kVertex,
       {{GPUVertexFormat::kFloat32x2, 0, 0}}}};
  desc.buffers = &layout;
  desc.target.format = GPUTextureFormat::kRGBA8Unorm;
  desc.depth_stencil.format = GPUTextureFormat::kInvalid;
  auto pipeline = device->CreateRenderPipeline(desc);
  if (!pipeline || !pipeline->IsValid()) {
    return "Failed to create storage buffer pipeline";
  }
  const auto* group = pipeline->GetBindingGroup(1);
  const auto* entry = group ? group->GetEntry(3) : nullptr;
  if (!entry || entry->type != wgx::BindingType::kStorageBuffer ||
      entry->stage != (wgx::ShaderStage_kVertex | wgx::ShaderStage_kFragment)) {
    return "Expected one shared storage buffer binding";
  }

  // The left and right pixels should be green and red after tinting.
  struct Draw {
    float offset[2];
    alignas(16) float color[4];
  };
  const Draw draws[] = {{{0, 0}, {0, 1, 1, 1}}, {{1, 0}, {1, 0, 1, 1}}};
  const uint32_t stride = std::max<uint32_t>(
      sizeof(Draw), caps.min_storage_buffer_offset_alignment);
  if (!caps.min_storage_buffer_offset_alignment ||
      caps.max_storage_buffer_binding_size < sizeof(Draw) ||
      caps.max_buffer_size < 2 * stride + sizeof(Draw)) {
    return "Invalid storage buffer limits";
  }
  std::vector<uint8_t> data(2 * stride + sizeof(Draw));
  std::memcpy(data.data() + stride, &draws[0], sizeof(Draw));
  std::memcpy(data.data() + 2 * stride, &draws[1], sizeof(Draw));
  float positions[] = {-1, -1, 0, -1, 0, 1, -1, 1};
  uint32_t indices[] = {0, 1, 2, 0, 2, 3};
  float tint[] = {1, 1, 0, 1};
  auto commands = device->CreateCommandBuffer();
  if (!commands) {
    return "Failed to create command buffer";
  }
  auto blit = commands->BeginBlitPass();
  auto upload = [&](GPUBufferUsage usage, void* bytes, size_t size) {
    auto buffer = device->CreateBuffer({usage | GPUBufferUsage::kCopyDst});
    blit->UploadBufferData(buffer.get(), bytes, size);
    return buffer;
  };
  auto vertex = upload(kVertexBuffer, positions, sizeof(positions));
  auto index = upload(kIndexBuffer, indices, sizeof(indices));
  auto uniform = upload(kUniformBuffer, tint, sizeof(tint));
  auto storage = upload(kStorageBuffer, data.data(), data.size());
  blit->End();

  GPUTextureDescriptor texture{};
  texture.width = wgpuTextureGetWidth(target);
  texture.height = wgpuTextureGetHeight(target);
  texture.format = desc.target.format;
  texture.usage =
      static_cast<GPUTextureUsageMask>(GPUTextureUsage::kRenderAttachment);
  wgpuTextureAddRef(target);
  GPURenderPassDescriptor pass_desc{};
  pass_desc.color_attachment.texture =
      std::make_shared<GPUTextureWEB>(texture, nullptr, target);
  pass_desc.color_attachment.load_op = GPULoadOp::kClear;
  auto pass = commands->BeginRenderPass(pass_desc);
  Command draw_commands[2]{};
  for (uint32_t i = 0; i < 2; ++i) {
    auto& command = draw_commands[i];
    command.pipeline = pipeline.get();
    command.vertex_buffer = {vertex.get(), 0, sizeof(positions)};
    command.index_buffer = {index.get(), 0, sizeof(indices)};
    command.index_count = std::size(indices);
    command.scissor_rect = {0, 0, texture.width, texture.height};
    command.uniform_bindings.push_back(
        {static_cast<GPUShaderStageMask>(GPUShaderStage::kFragment),
         0,
         0,
         3,
         "tint",
         {uniform.get(), 0, sizeof(tint)}});
    command.storage_bindings.push_back(
        {ToShaderStage(entry->stage),
         entry->index,
         group->group,
         entry->binding,
         {storage.get(), (i + 1) * stride, sizeof(Draw)}});
    pass->AddCommand(&command);
  }
  pass->EncodeCommands();
  return commands->Submit() ? nullptr : "Failed to submit storage buffer draws";
}

}  // namespace web_harness
}  // namespace skity
