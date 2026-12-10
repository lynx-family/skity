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
#include <string>
#include <vector>

#include "src/gpu/gpu_context_impl.hpp"
#include "src/gpu/gpu_device.hpp"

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
@vertex fn vs_main(input: VertexInput) -> @builtin(position) vec4<f32> {
  return projection * records[input.transform_index].transform * vec4<f32>(input.position, 0.0, 1.0);
}
)";

struct StorageCase {
  const char* name;
  bool shared_binding;
  uint32_t offset;
  uint32_t range;
  bool draws;
};

class GPUStorageMetalTest : public ::testing::TestWithParam<StorageCase> {};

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

TEST_P(GPUStorageMetalTest, ReadsBothStagesAfterUploadOwnerIsReleased) {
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
  const auto limit = caps.max_storage_buffer_binding_size;
  ASSERT_GE(limit, 256u * 1024 * 1024);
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
  const std::array<Record, 4> records{guard, left, right, guard};
  const auto& test_case = GetParam();
  const bool subrange = test_case.offset != 0;
  const void* upload = subrange ? records.data() : &records[1];
  const size_t upload_size = subrange ? sizeof(records) : 2 * sizeof(Record);
  EXPECT_EQ(device.CreateReadOnlyStorageBuffer(nullptr, upload_size), nullptr);
  EXPECT_EQ(device.CreateReadOnlyStorageBuffer(upload, 0), nullptr);
  EXPECT_EQ(device.CreateReadOnlyStorageBuffer(upload, static_cast<size_t>(limit) + 1), nullptr);
  auto storage = device.CreateReadOnlyStorageBuffer(upload, upload_size);
  ASSERT_NE(storage, nullptr);
  auto fragment_storage =
      subrange ? storage : device.CreateReadOnlyStorageBuffer(upload, upload_size);
  ASSERT_NE(fragment_storage, nullptr);
  if (!subrange) {
    EXPECT_NE(storage, fragment_storage);
  }

  std::string shader = kShader;
  if (!test_case.shared_binding) {
    shader += "@group(0) @binding(2) var<storage, read> fragment_records: array<Record>;\n";
  }
  shader += "@fragment fn fs_main(@builtin(position) position: vec4<f32>) -> @location(0) "
            "vec4<f32> { return ";
  shader += test_case.shared_binding ? "records" : "fragment_records";
  shader += "[u32(position.x) / u32(32)].color; }";
  auto module = device.CreateShaderModule({GPULabel("StorageMetalTest"), shader});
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
  const auto* fragment_entry = group->GetEntry(test_case.shared_binding ? 1 : 2);
  ASSERT_NE(uniform_entry, nullptr);
  ASSERT_NE(storage_entry, nullptr);
  ASSERT_NE(fragment_entry, nullptr);
  EXPECT_NE(uniform_entry->index, storage_entry->index);
  const auto* fragment_slot =
      fragment_function->GetBindGroups()[0].GetEntry(fragment_entry->binding);
  ASSERT_NE(fragment_slot, nullptr);
  EXPECT_NE(storage_entry->index, fragment_slot->index);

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
  command.uniform_bindings.push_back({static_cast<GPUShaderStageMask>(GPUShaderStage::kVertex),
                                      uniform_entry->index,
                                      group->group,
                                      uniform_entry->binding,
                                      uniform_entry->name,
                                      {uniform.get(), 0, sizeof(kIdentity)}});
  EXPECT_FALSE(command.IsValid());
  command.storage_bindings.push_back({storage_entry->index + 1, group->group,
                                      storage_entry->binding, storage, test_case.offset,
                                      test_case.range});
  if (!test_case.shared_binding) {
    command.storage_bindings.push_back({fragment_entry->index, group->group,
                                        fragment_entry->binding, fragment_storage, test_case.offset,
                                        test_case.range});
  }
  EXPECT_FALSE(command.IsValid());
  command.storage_bindings.front().index = storage_entry->index;
  ASSERT_TRUE(command.IsValid());
  std::weak_ptr<GPUBuffer> owner = storage;
  std::weak_ptr<GPUBuffer> fragment_owner = fragment_storage;
  storage.reset();
  fragment_storage.reset();
  EXPECT_FALSE(owner.expired());
  EXPECT_FALSE(fragment_owner.expired());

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
  EXPECT_TRUE(owner.expired());
  EXPECT_TRUE(fragment_owner.expired());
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
  EXPECT_EQ(pixel_at(kSize / 4), test_case.draws ? red : black);
  EXPECT_EQ(pixel_at(3 * kSize / 4), test_case.draws ? green : black);
  EXPECT_EQ(pixel_at(kSize / 2), black);
}

INSTANTIATE_TEST_SUITE_P(Bindings, GPUStorageMetalTest,
                         ::testing::Values(StorageCase{"WholeBuffers", false, 0, 160, true},
                                           StorageCase{"Subranges", false, 80, 160, true},
                                           StorageCase{"SharedBinding", true, 80, 160, true},
                                           StorageCase{"RangePastEnd", false, 80, 320, false},
                                           StorageCase{"OffsetPastEnd", false, 336, 160, false}),
                         [](const ::testing::TestParamInfo<StorageCase>& info) {
                           return info.param.name;
                         });

}  // namespace
}  // namespace skity
