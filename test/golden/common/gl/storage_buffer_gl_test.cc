// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#include "common/golden_test_env.hpp"
#include "src/gpu/gpu_context_impl.hpp"
#include "src/gpu/gpu_shader_module.hpp"
#include "src/render/hw/draw/wgx_utils.hpp"

namespace skity {
namespace testing {
namespace {

TEST(StorageBufferGL, ReadsAlignedViewsInBothStages) {
  auto* env = GoldenTestEnv::GetInstance();
  if (env->GetBackend() != Backend::kGL) {
    GTEST_SKIP() << "Requires the GL golden environment";
  }
  auto* context = static_cast<GPUContextImpl*>(env->GetGPUContext());
  auto* device = context->GetGPUDevice();
  const auto& caps = device->GetCaps();
  ASSERT_TRUE(caps.supports_vertex_storage_buffer);
  ASSERT_TRUE(caps.supports_fragment_storage_buffer);

  constexpr char kShader[] = R"(
@group(0) @binding(0) var<uniform> tint: vec4<f32>;
@group(0) @binding(3) var<storage, read> offsets: array<vec2<f32>>;
@group(0) @binding(5) var<storage, read> colors: array<vec4<f32>>;
@vertex fn vs_main(@location(0) position: vec2<f32>) -> @builtin(position) vec4<f32> {
  return vec4<f32>(position + offsets[1], 0.0, 1.0);
}
@fragment fn fs_main(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
  return colors[u32(position.x)] * tint;
}
)";
  GPUShaderSourceWGX source;
  source.module = device->CreateShaderModule({GPULabel("storage"), kShader});
  ASSERT_NE(source.module, nullptr);
  GPUShaderFunctionDescriptor shader{};
  shader.source_type = GPUShaderSourceType::kWGX;
  shader.shader_source = &source;
  shader.error_callback = [](const char* message) { ADD_FAILURE() << message; };
  GPURenderPipelineDescriptor desc{};
  desc.error_callback = shader.error_callback;
  source.entry_point = "vs_main";
  shader.stage = GPUShaderStage::kVertex;
  desc.vertex_function = device->CreateShaderFunction(shader);
  ASSERT_NE(desc.vertex_function, nullptr);
  source.entry_point = "fs_main";
  shader.stage = GPUShaderStage::kFragment;
  desc.fragment_function = device->CreateShaderFunction(shader);
  ASSERT_NE(desc.fragment_function, nullptr);
  std::vector<GPUVertexBufferLayout> layout = {
      {2 * sizeof(float),
       GPUVertexStepMode::kVertex,
       {{GPUVertexFormat::kFloat32x2, 0, 0}}}};
  desc.buffers = &layout;
  desc.target.format = GPUTextureFormat::kRGBA8Unorm;
  desc.depth_stencil.format = GPUTextureFormat::kInvalid;
  auto pipeline = device->CreateRenderPipeline(desc);
  ASSERT_NE(pipeline, nullptr);

  // Translate the left half of the target to the right and tint magenta red.
  float positions[] = {-1, -1, 0, -1, 0, 1, -1, 1};
  uint32_t indices[] = {0, 1, 2, 0, 2, 3};
  float tint[] = {1, 1, 0, 1};
  const float offsets[][2] = {{0, 0}, {1, 0}};
  const float colors[][4] = {{0, 1, 0, 1}, {1, 0, 1, 1}};
  const uint32_t alignment =
      std::max(16u, caps.min_storage_buffer_offset_alignment);
  const uint32_t offsets_start = alignment;
  const uint32_t colors_start =
      offsets_start + (sizeof(offsets) + alignment - 1) / alignment * alignment;
  std::vector<uint8_t> data(colors_start + sizeof(colors));
  std::memcpy(data.data() + offsets_start, offsets, sizeof(offsets));
  std::memcpy(data.data() + colors_start, colors, sizeof(colors));

  auto commands = device->CreateCommandBuffer();
  auto blit = commands->BeginBlitPass();
  auto upload = [&](GPUBufferUsage usage, void* bytes, size_t size) {
    auto buffer = device->CreateBuffer({usage | GPUBufferUsage::kCopyDst});
    if (buffer) {
      blit->UploadBufferData(buffer.get(), bytes, size);
    }
    return buffer;
  };
  auto vertex = upload(kVertexBuffer, positions, sizeof(positions));
  auto index = upload(kIndexBuffer, indices, sizeof(indices));
  auto uniform = upload(kUniformBuffer, tint, sizeof(tint));
  auto storage = upload(kStorageBuffer, data.data(), data.size());
  ASSERT_NE(vertex, nullptr);
  ASSERT_NE(index, nullptr);
  ASSERT_NE(uniform, nullptr);
  ASSERT_NE(storage, nullptr);
  blit->End();

  GPUTextureDescriptor target{};
  target.width = 2;
  target.height = 1;
  target.format = desc.target.format;
  target.usage =
      static_cast<GPUTextureUsageMask>(GPUTextureUsage::kRenderAttachment) |
      static_cast<GPUTextureUsageMask>(GPUTextureUsage::kCopySrc);
  auto texture = device->CreateTexture(target);
  ASSERT_NE(texture, nullptr);
  GPURenderPassDescriptor pass_desc{};
  pass_desc.color_attachment.texture = texture;
  pass_desc.color_attachment.load_op = GPULoadOp::kClear;
  pass_desc.color_attachment.store_op = GPUStoreOp::kStore;
  pass_desc.color_attachment.clear_value = {0, 0, 0, 1};
  auto pass = commands->BeginRenderPass(pass_desc);
  ASSERT_NE(pass, nullptr);

  Command command{};
  command.pipeline = pipeline.get();
  command.vertex_buffer = {vertex.get(), 0, sizeof(positions)};
  command.index_buffer = {index.get(), 0, sizeof(indices)};
  command.index_count = std::size(indices);
  command.scissor_rect = {0, 0, 2, 1};
  const auto* group = pipeline->GetBindingGroup(0);
  ASSERT_NE(group, nullptr);
  const auto* tint_entry = group->GetEntry(0);
  const auto* offsets_entry = group->GetEntry(3);
  const auto* colors_entry = group->GetEntry(5);
  ASSERT_NE(tint_entry, nullptr);
  ASSERT_NE(offsets_entry, nullptr);
  ASSERT_NE(colors_entry, nullptr);
  EXPECT_EQ(tint_entry->type, wgx::BindingType::kUniformBuffer);
  EXPECT_EQ(offsets_entry->type, wgx::BindingType::kStorageBuffer);
  EXPECT_EQ(colors_entry->type, wgx::BindingType::kStorageBuffer);
  EXPECT_EQ(offsets_entry->stage, wgx::ShaderStage_kVertex);
  EXPECT_EQ(colors_entry->stage, wgx::ShaderStage_kFragment);
  EXPECT_NE(offsets_entry->index, colors_entry->index);

  command.uniform_bindings.push_back({ToShaderStage(tint_entry->stage),
                                      tint_entry->index,
                                      group->group,
                                      tint_entry->binding,
                                      tint_entry->name,
                                      {uniform.get(), 0, sizeof(tint)}});
  command.storage_bindings.push_back(
      {ToShaderStage(offsets_entry->stage),
       offsets_entry->index,
       group->group,
       offsets_entry->binding,
       {storage.get(), offsets_start, sizeof(offsets)}});
  command.storage_bindings.push_back(
      {ToShaderStage(colors_entry->stage),
       colors_entry->index,
       group->group,
       colors_entry->binding,
       {storage.get(), colors_start, sizeof(colors)}});
  ASSERT_TRUE(command.IsValid());
  pass->AddCommand(&command);
  pass->EncodeCommands();
  ASSERT_TRUE(commands->Submit());

  auto pixels = context->ReadPixels(texture);
  ASSERT_NE(pixels, nullptr);
  const std::array<uint8_t, 8> expected = {0, 0, 0, 255, 255, 0, 0, 255};
  ASSERT_GE(pixels->Size(), expected.size());
  std::array<uint8_t, 8> actual;
  std::memcpy(actual.data(), pixels->RawData(), actual.size());
  EXPECT_EQ(actual, expected);
}

}  // namespace
}  // namespace testing
}  // namespace skity
