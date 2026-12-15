// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Metal/Metal.h>

#include <gtest/gtest.h>

#include <skity/gpu/gpu_context_mtl.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <skity/io/data.hpp>
#include <vector>

#include "src/gpu/gpu_context_impl.hpp"
#include "src/gpu/gpu_device.hpp"
#include "src/render/hw/draw/wgx_utils.hpp"

namespace skity {
namespace {

constexpr char kShader[] = R"(
struct Record {
  transform: mat4x4<f32>,
  color: vec4<f32>,
};
struct VertexInput {
  @location(0) position: vec2<f32>,
  @location(1) transform_index: u32,
};
@group(0) @binding(0) var<uniform> projection: mat4x4<f32>;
@group(0) @binding(1) var<storage, read> records: array<Record>;
@group(0) @binding(2) var<storage, read> fragment_records: array<Record>;
@vertex fn vs_main(input: VertexInput) -> @builtin(position) vec4<f32> {
  return projection * records[input.transform_index].transform * vec4<f32>(input.position, 0.0, 1.0);
}
@fragment fn fs_main(@builtin(position) position: vec4<f32>) -> @location(0) vec4<f32> {
  return fragment_records[u32(position.x) / u32(32)].color;
}
)";

class GPUStorageMetalTest : public ::testing::TestWithParam<bool> {};

std::unique_ptr<GPUBuffer> UploadBuffer(GPUDevice& device, GPUBufferUsage usage, const void* data,
                                        size_t size) {
  auto buffer = device.CreateBuffer({usage, GPUBufferStorageMode::kHostVisible});
  if (buffer == nullptr) {
    return nullptr;
  }
  void* mapped = buffer->Map(size);
  if (mapped == nullptr) {
    return nullptr;
  }
  std::memcpy(mapped, data, size);
  buffer->Unmap();
  return buffer;
}

TEST_P(GPUStorageMetalTest, ReadsStorageViewsInBothStages) {
  id<MTLDevice> native_device = MTLCreateSystemDefaultDevice();
  if (native_device == nil) {
    GTEST_SKIP() << "Metal device unavailable";
  }
  auto context = MTLContextCreate(native_device, nil);
  ASSERT_NE(context, nullptr);
  auto* context_impl = static_cast<GPUContextImpl*>(context.get());
  ASSERT_NE(context_impl->GetGPUDevice(), nullptr);
  auto& device = *context_impl->GetGPUDevice();
  const auto& caps = device.GetCaps();
  ASSERT_GE(caps.max_storage_buffer_binding_size, 256u * 1024 * 1024);
  ASSERT_EQ(caps.max_buffer_size, caps.max_storage_buffer_binding_size);
  ASSERT_TRUE(caps.supports_vertex_storage_buffer);
  ASSERT_TRUE(caps.supports_fragment_storage_buffer);

  constexpr std::array<float, 16> kIdentity = {
      1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f,
  };
  struct Record {
    std::array<float, 16> transform;
    std::array<float, 4> color;
  };
  static_assert(sizeof(Record) == 80);
  Record left{kIdentity, {1.f, 0.f, 0.f, 1.f}};
  Record right{kIdentity, {0.f, 1.f, 0.f, 1.f}};
  left.transform[12] = -0.5f;
  right.transform[12] = 0.5f;
  const Record guard{kIdentity, {0.f, 0.f, 1.f, 1.f}};
  const bool shared_subrange = GetParam();
  std::unique_ptr<GPUBuffer> storage;
  std::unique_ptr<GPUBuffer> fragment_storage;
  if (shared_subrange) {
    const Record records[] = {guard, left, right, guard};
    storage = UploadBuffer(device, GPUBufferUsage::kStorageBuffer, records, sizeof(records));
  } else {
    const Record transforms[] = {{left.transform, {}}, {right.transform, {}}};
    const Record colors[] = {{kIdentity, left.color}, {kIdentity, right.color}};
    storage = UploadBuffer(device, GPUBufferUsage::kStorageBuffer, transforms, sizeof(transforms));
    fragment_storage = UploadBuffer(device, GPUBufferUsage::kStorageBuffer, colors, sizeof(colors));
    ASSERT_NE(fragment_storage, nullptr);
  }
  ASSERT_NE(storage, nullptr);
  constexpr uint32_t kRange = 2 * sizeof(Record);
  const uint32_t offset = shared_subrange ? sizeof(Record) : 0;
  const GPUBufferView storage_view{storage.get(), offset, kRange};
  const GPUBufferView fragment_view{shared_subrange ? storage.get() : fragment_storage.get(),
                                    offset, kRange};

  auto module = device.CreateShaderModule({GPULabel("StorageMetalTest"), kShader});
  ASSERT_NE(module, nullptr);
  GPUShaderSourceWGX source{module, "vs_main", {}};
  GPUShaderFunctionDescriptor shader_desc{};
  shader_desc.source_type = GPUShaderSourceType::kWGX;
  shader_desc.shader_source = &source;
  shader_desc.error_callback = [](const char* error) { ADD_FAILURE() << error; };
  auto vertex_function = device.CreateShaderFunction(shader_desc);
  source.entry_point = "fs_main";
  shader_desc.stage = GPUShaderStage::kFragment;
  auto fragment_function = device.CreateShaderFunction(shader_desc);
  ASSERT_NE(vertex_function, nullptr);
  ASSERT_NE(fragment_function, nullptr);

  struct Vertex {
    float x;
    float y;
    uint32_t transform_index;
  };
  const std::vector<GPUVertexBufferLayout> layout = {
      {sizeof(Vertex),
       GPUVertexStepMode::kVertex,
       {{GPUVertexFormat::kFloat32x2, offsetof(Vertex, x), 0},
        {GPUVertexFormat::kUint32, offsetof(Vertex, transform_index), 1}}},
  };
  GPURenderPipelineDescriptor pipeline_desc{};
  pipeline_desc.vertex_function = vertex_function;
  pipeline_desc.fragment_function = fragment_function;
  pipeline_desc.buffers = &layout;
  pipeline_desc.target.format = GPUTextureFormat::kRGBA8Unorm;
  pipeline_desc.depth_stencil.format = GPUTextureFormat::kInvalid;
  pipeline_desc.error_callback = shader_desc.error_callback;
  auto pipeline = device.CreateRenderPipeline(pipeline_desc);
  ASSERT_NE(pipeline, nullptr);
  const auto* group = pipeline->GetBindingGroup(0);
  ASSERT_NE(group, nullptr);
  const auto* uniform_entry = group->GetEntry(0);
  const auto* storage_entry = group->GetEntry(1);
  const auto* fragment_entry = group->GetEntry(2);
  ASSERT_NE(uniform_entry, nullptr);
  ASSERT_NE(storage_entry, nullptr);
  ASSERT_NE(fragment_entry, nullptr);
  EXPECT_NE(uniform_entry->index, storage_entry->index);
  EXPECT_NE(storage_entry->index, fragment_entry->index);

  constexpr Vertex kVertices[] = {{-0.25f, -0.25f, 0}, {0.25f, -0.25f, 0}, {0.f, 0.25f, 0},
                                  {-0.25f, -0.25f, 1}, {0.25f, -0.25f, 1}, {0.f, 0.25f, 1}};
  constexpr std::array<uint32_t, 6> kIndices = {0, 1, 2, 3, 4, 5};
  auto vertices = UploadBuffer(device, GPUBufferUsage::kVertexBuffer, kVertices, sizeof(kVertices));
  auto indices =
      UploadBuffer(device, GPUBufferUsage::kIndexBuffer, kIndices.data(), sizeof(kIndices));
  auto uniform =
      UploadBuffer(device, GPUBufferUsage::kUniformBuffer, kIdentity.data(), sizeof(kIdentity));
  ASSERT_NE(vertices, nullptr);
  ASSERT_NE(indices, nullptr);
  ASSERT_NE(uniform, nullptr);

  constexpr uint32_t kSize = 64;
  Command command{};
  command.pipeline = pipeline.get();
  command.vertex_buffer = {vertices.get(), 0, sizeof(kVertices)};
  command.index_buffer = {indices.get(), 0, sizeof(kIndices)};
  command.index_count = kIndices.size();
  command.scissor_rect = {0, 0, kSize, kSize};
  command.uniform_bindings.push_back({ToShaderStage(uniform_entry->stage),
                                      uniform_entry->index,
                                      group->group,
                                      uniform_entry->binding,
                                      uniform_entry->name,
                                      {uniform.get(), 0, sizeof(kIdentity)}});
  command.storage_bindings.push_back({ToShaderStage(storage_entry->stage),
                                      storage_entry->index,
                                      group->group,
                                      storage_entry->binding,
                                      {}});
  EXPECT_FALSE(command.IsValid());
  command.storage_bindings.front().buffer = storage_view;
  command.storage_bindings.push_back({ToShaderStage(fragment_entry->stage), fragment_entry->index,
                                      group->group, fragment_entry->binding, fragment_view});
  ASSERT_TRUE(command.IsValid());

  GPUTextureDescriptor texture_desc{};
  texture_desc.width = kSize;
  texture_desc.height = kSize;
  texture_desc.format = GPUTextureFormat::kRGBA8Unorm;
  texture_desc.usage = static_cast<GPUTextureUsageMask>(GPUTextureUsage::kRenderAttachment) |
                       static_cast<GPUTextureUsageMask>(GPUTextureUsage::kCopySrc);
  texture_desc.storage_mode = GPUTextureStorageMode::kPrivate;
  auto texture = device.CreateTexture(texture_desc);
  ASSERT_NE(texture, nullptr);

  GPURenderPassDescriptor pass_desc{};
  pass_desc.color_attachment.texture = texture;
  pass_desc.color_attachment.load_op = GPULoadOp::kClear;
  pass_desc.color_attachment.store_op = GPUStoreOp::kStore;
  pass_desc.color_attachment.clear_value = {0.0, 0.0, 0.0, 1.0};
  auto command_buffer = device.CreateCommandBuffer();
  ASSERT_NE(command_buffer, nullptr);
  auto pass = command_buffer->BeginRenderPass(pass_desc);
  ASSERT_NE(pass, nullptr);
  pass->AddCommand(&command);
  pass->EncodeCommands();
  command.storage_bindings.clear();
  // Metal retains the native buffers once the draw is encoded.
  storage.reset();
  fragment_storage.reset();
  ASSERT_TRUE(command_buffer->Submit());

  auto data = context_impl->ReadPixels(texture);
  ASSERT_NE(data, nullptr);
  ASSERT_GE(data->Size(), kSize * kSize * 4u);
  const auto* pixels = static_cast<const uint8_t*>(data->RawData());
  auto pixel_at = [pixels](uint32_t x) {
    const uint8_t* pixel = pixels + (kSize * (kSize / 2) + x) * 4;
    return std::array<uint8_t, 4>{pixel[0], pixel[1], pixel[2], pixel[3]};
  };
  const std::array<uint8_t, 4> black{0, 0, 0, 255};
  const std::array<uint8_t, 4> red{255, 0, 0, 255};
  const std::array<uint8_t, 4> green{0, 255, 0, 255};
  EXPECT_EQ(pixel_at(kSize / 4), red);
  EXPECT_EQ(pixel_at(3 * kSize / 4), green);
  EXPECT_EQ(pixel_at(kSize / 2), black);
}

INSTANTIATE_TEST_SUITE_P(Bindings, GPUStorageMetalTest, ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool>& info) {
                           return info.param ? "SharedSubrange" : "WholeBuffers";
                         });

}  // namespace
}  // namespace skity
