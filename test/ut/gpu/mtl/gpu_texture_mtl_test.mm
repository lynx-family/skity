// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Metal/Metal.h>

#include <gtest/gtest.h>

#include <skity/gpu/gpu_context_mtl.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <skity/io/data.hpp>
#include <vector>

#include "src/gpu/gpu_context_impl.hpp"
#include "src/gpu/gpu_device.hpp"
#include "src/gpu/mtl/formats_mtl.h"
#include "src/render/hw/draw/wgx_utils.hpp"

namespace skity {
namespace {

constexpr char kRGBA32FloatShader[] = R"(
struct VertexInput {
  @location(0) position: vec2<f32>,
  @location(1) data_index: u32,
};
struct VSOutput {
  @builtin(position) pos: vec4<f32>,
  @interpolate(flat) @location(0) data_index: u32,
};
@group(0) @binding(0) var vs_data_tex: texture_2d<f32>;
@group(0) @binding(1) var fs_data_tex: texture_2d<f32>;
@vertex fn vs_main(input: VertexInput) -> VSOutput {
  let row0: vec4<f32> = textureLoad(vs_data_tex, vec2<i32>(i32(input.data_index), 0), 0);
  // Check signed high-magnitude floats cancel cleanly without precision loss.
  let precision_bias: f32 = row0.z + row0.w;
  var out: VSOutput;
  out.pos = vec4<f32>(input.position.x + row0.x + precision_bias, input.position.y + row0.y, 0.0, 1.0);
  out.data_index = input.data_index;
  return out;
}
@fragment fn fs_main(@interpolate(flat) @location(0) data_index: u32) -> @location(0) vec4<f32> {
  return textureLoad(fs_data_tex, vec2<i32>(i32(data_index), 1), 0);
}
)";

std::unique_ptr<GPUBuffer> UploadHostBuffer(GPUDevice& device, GPUBufferUsage usage,
                                            const void* data, size_t size) {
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

TEST(GPUTextureMetalTest, RGBA32FloatFormatMapping) {
  EXPECT_EQ(ToMTLTextureFormat(GPUTextureFormat::kRGBA32Float), MTLPixelFormatRGBA32Float);
}

TEST(GPUTextureMetalTest, CreatesAndReadsRGBA32FloatTextureInBothStages) {
  id<MTLDevice> native_device = MTLCreateSystemDefaultDevice();
  if (native_device == nil) {
    GTEST_SKIP() << "Metal device unavailable";
  }
  auto context = MTLContextCreate(native_device, nil);
  ASSERT_NE(context, nullptr);
  auto* context_impl = static_cast<GPUContextImpl*>(context.get());
  ASSERT_NE(context_impl->GetGPUDevice(), nullptr);
  auto& device = *context_impl->GetGPUDevice();

  GPUTextureDescriptor data_desc{};
  data_desc.width = 2;
  data_desc.height = 2;
  data_desc.mip_level_count = 1;
  data_desc.sample_count = 1;
  data_desc.format = GPUTextureFormat::kRGBA32Float;
  data_desc.usage = static_cast<GPUTextureUsageMask>(GPUTextureUsage::kCopyDst) |
                    static_cast<GPUTextureUsageMask>(GPUTextureUsage::kTextureBinding);
  data_desc.storage_mode = GPUTextureStorageMode::kPrivate;
  auto data_texture = device.CreateTexture(data_desc);
  ASSERT_NE(data_texture, nullptr);
  EXPECT_EQ(data_texture->GetBytes(), 2u * 2u * 16u);

  std::array<float, 16> texels = {
      // Row 0: vertex offsets (x, y) and canceling signed large floats (z, w).
      -0.5f,
      0.0f,
      1024.5f,
      -1024.5f,
      0.5f,
      0.0f,
      1024.5f,
      -1024.5f,
      // Row 1: fragment colors.
      1.0f,
      0.0f,
      0.0f,
      1.0f,
      0.0f,
      1.0f,
      0.0f,
      1.0f,
  };

  auto module = device.CreateShaderModule({GPULabel("RGBA32FloatMetalTest"), kRGBA32FloatShader});
  ASSERT_NE(module, nullptr);
  GPUShaderSourceWGX source{module, "vs_main", {}};
  GPUShaderFunctionDescriptor shader_desc{};
  shader_desc.source_type = GPUShaderSourceType::kWGX;
  shader_desc.shader_source = &source;
  shader_desc.error_callback = [](const char* error) { ADD_FAILURE() << error; };
  auto vertex_function = device.CreateShaderFunction(shader_desc);
  ASSERT_NE(vertex_function, nullptr);
  source.entry_point = "fs_main";
  source.context = vertex_function->GetWGXContext();
  shader_desc.stage = GPUShaderStage::kFragment;
  auto fragment_function = device.CreateShaderFunction(shader_desc);
  ASSERT_NE(fragment_function, nullptr);

  struct Vertex {
    float x;
    float y;
    uint32_t data_index;
  };
  const std::vector<GPUVertexBufferLayout> layout = {
      {sizeof(Vertex),
       GPUVertexStepMode::kVertex,
       {{GPUVertexFormat::kFloat32x2, offsetof(Vertex, x), 0},
        {GPUVertexFormat::kUint32, offsetof(Vertex, data_index), 1}}},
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
  const auto* vs_entry = group->GetEntry(0);
  const auto* fs_entry = group->GetEntry(1);
  ASSERT_NE(vs_entry, nullptr);
  ASSERT_NE(fs_entry, nullptr);
  ASSERT_EQ(vs_entry->type, wgx::BindingType::kTexture);
  ASSERT_EQ(fs_entry->type, wgx::BindingType::kTexture);

  constexpr Vertex kVertices[] = {
      {-0.25f, -0.25f, 0}, {0.25f, -0.25f, 0}, {0.0f, 0.25f, 0},
      {-0.25f, -0.25f, 1}, {0.25f, -0.25f, 1}, {0.0f, 0.25f, 1},
  };
  constexpr std::array<uint32_t, 6> kIndices = {0, 1, 2, 3, 4, 5};
  auto vertices =
      UploadHostBuffer(device, GPUBufferUsage::kVertexBuffer, kVertices, sizeof(kVertices));
  auto indices =
      UploadHostBuffer(device, GPUBufferUsage::kIndexBuffer, kIndices.data(), sizeof(kIndices));
  ASSERT_NE(vertices, nullptr);
  ASSERT_NE(indices, nullptr);

  constexpr uint32_t kSize = 64;
  GPUTextureDescriptor target_desc{};
  target_desc.width = kSize;
  target_desc.height = kSize;
  target_desc.format = GPUTextureFormat::kRGBA8Unorm;
  target_desc.usage = static_cast<GPUTextureUsageMask>(GPUTextureUsage::kRenderAttachment) |
                      static_cast<GPUTextureUsageMask>(GPUTextureUsage::kCopySrc);
  target_desc.storage_mode = GPUTextureStorageMode::kPrivate;
  auto target = device.CreateTexture(target_desc);
  ASSERT_NE(target, nullptr);

  auto command_buffer = device.CreateCommandBuffer();
  ASSERT_NE(command_buffer, nullptr);
  auto blit = command_buffer->BeginBlitPass();
  ASSERT_NE(blit, nullptr);
  ASSERT_TRUE(blit->UploadTextureData(data_texture, 0, 0, 2, 2, texels.data()));
  blit->End();

  Command command{};
  command.pipeline = pipeline.get();
  command.vertex_buffer = {vertices.get(), 0, sizeof(kVertices)};
  command.index_buffer = {indices.get(), 0, sizeof(kIndices)};
  command.index_count = kIndices.size();
  command.scissor_rect = {0, 0, kSize, kSize};
  command.texture_bindings.push_back(
      TextureBinding{static_cast<GPUShaderStageMask>(GPUShaderStage::kVertex), vs_entry->index,
                     group->group, vs_entry->binding, vs_entry->name, data_texture});
  command.texture_bindings.push_back(
      TextureBinding{static_cast<GPUShaderStageMask>(GPUShaderStage::kFragment), fs_entry->index,
                     group->group, fs_entry->binding, fs_entry->name, data_texture});
  ASSERT_TRUE(command.IsValid());

  GPURenderPassDescriptor pass_desc{};
  pass_desc.color_attachment.texture = target;
  pass_desc.color_attachment.load_op = GPULoadOp::kClear;
  pass_desc.color_attachment.store_op = GPUStoreOp::kStore;
  pass_desc.color_attachment.clear_value = {0.0, 0.0, 0.0, 1.0};
  auto pass = command_buffer->BeginRenderPass(pass_desc);
  ASSERT_NE(pass, nullptr);
  pass->AddCommand(&command);
  pass->EncodeCommands();
  ASSERT_TRUE(command_buffer->Submit());

  auto pixels_data = context_impl->ReadPixels(target);
  ASSERT_NE(pixels_data, nullptr);
  ASSERT_GE(pixels_data->Size(), kSize * kSize * 4u);
  const auto* pixels = static_cast<const uint8_t*>(pixels_data->RawData());
  auto pixel_at = [pixels](uint32_t x) {
    const uint8_t* p = pixels + (kSize * (kSize / 2) + x) * 4;
    return std::array<uint8_t, 4>{p[0], p[1], p[2], p[3]};
  };
  EXPECT_EQ(pixel_at(kSize / 4), (std::array<uint8_t, 4>{255, 0, 0, 255}));
  EXPECT_EQ(pixel_at(kSize / 2), (std::array<uint8_t, 4>{0, 0, 0, 255}));
  EXPECT_EQ(pixel_at(3 * kSize / 4), (std::array<uint8_t, 4>{0, 255, 0, 255}));
}

}  // namespace
}  // namespace skity
