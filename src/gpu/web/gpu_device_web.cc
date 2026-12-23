// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/gpu/web/gpu_device_web.hpp"

#include <algorithm>

#include "src/gpu/web/gpu_buffer_web.hpp"
#include "src/gpu/web/gpu_command_buffer_web.hpp"
#include "src/gpu/web/gpu_render_pipeline_web.hpp"
#include "src/gpu/web/gpu_sampler_web.hpp"
#include "src/gpu/web/gpu_shader_function_web.hpp"
#include "src/gpu/web/gpu_shader_module_web.hpp"
#include "src/gpu/web/gpu_texture_web.hpp"

namespace skity {

GPUDeviceWEB::GPUDeviceWEB(WGPUDevice device, WGPUQueue queue)
    : device_(device), queue_(queue), limits_() {
  const bool has_limits =
      wgpuDeviceGetLimits(device_, &limits_) == WGPUStatus_Success;
  const bool has_core_features =
      wgpuDeviceHasFeature(device_, WGPUFeatureName_CoreFeaturesAndLimits);

  auto gpu_caps = std::make_unique<GPUCaps>();
  gpu_caps->supports_framebuffer_fetch = false;
  if (has_limits && limits_.maxStorageBuffersPerShaderStage > 0) {
    // Skity buffer views use 32-bit byte offsets and ranges.
    gpu_caps->max_buffer_size = static_cast<uint32_t>(
        std::min<uint64_t>(limits_.maxBufferSize, UINT32_MAX));
    gpu_caps->max_storage_buffer_binding_size =
        static_cast<uint32_t>(std::min<uint64_t>(
            limits_.maxStorageBufferBindingSize, gpu_caps->max_buffer_size));
    gpu_caps->min_storage_buffer_offset_alignment =
        limits_.minStorageBufferOffsetAlignment;

    // Compatibility mode guarantees fragment storage but can have zero
    // vertex slots. Emdawnwebgpu only reports the common limit.
    gpu_caps->supports_vertex_storage_buffer = has_core_features;
    gpu_caps->supports_fragment_storage_buffer = true;
  }
  InitCaps(std::move(gpu_caps));
}

std::unique_ptr<GPUBuffer> GPUDeviceWEB::CreateBuffer(
    const GPUBufferDescriptor& desc) {
  return std::make_unique<GPUBufferWEB>(desc);
}

std::shared_ptr<GPUShaderFunction> GPUDeviceWEB::CreateShaderFunction(
    const GPUShaderFunctionDescriptor& desc) {
  if (desc.source_type != GPUShaderSourceType::kWGX) {
    return {};
  }

  auto shader_source =
      reinterpret_cast<const GPUShaderSourceWGX*>(desc.shader_source);

  if (shader_source == nullptr || shader_source->module == nullptr) {
    return {};
  }

  auto wgpu_module =
      dynamic_cast<const GPUShaderModuleWEB*>(shader_source->module.get());

  if (!wgpu_module) {
    return {};
  }

  auto groups =
      wgpu_module->GetProgram()->GetWGSLBindGroups(shader_source->entry_point);

  auto wgpu_function = std::make_shared<GPUShaderFunctionWeb>(
      desc.label, shader_source->entry_point, wgpu_module->GetShaderModule());

  wgpu_function->SetBindGroups(groups);

  return wgpu_function;
}

std::unique_ptr<GPURenderPipeline> GPUDeviceWEB::CreateRenderPipeline(
    const GPURenderPipelineDescriptor& desc) {
  return GPURenderPipelineWeb::Create(device_, desc);
}

std::unique_ptr<GPURenderPipeline> GPUDeviceWEB::ClonePipeline(
    GPURenderPipeline* base, const GPURenderPipelineDescriptor& desc) {
  // all depth stencil state and blend state are immutable in webgpu
  // just recreate a new pipeline
  return GPURenderPipelineWeb::Create(device_, desc);
}

std::shared_ptr<GPUCommandBuffer> GPUDeviceWEB::CreateCommandBuffer() {
  WGPUCommandEncoderDescriptor desc = {};

  WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, &desc);

  if (!encoder) {
    return {};
  }

  return std::make_shared<GPUCommandBufferWEB>(device_, queue_, encoder);
}

std::shared_ptr<GPUSampler> GPUDeviceWEB::CreateSampler(
    const GPUSamplerDescriptor& desc) {
  return GPUSamplerWEB::Create(device_, desc);
}

std::shared_ptr<GPUTexture> GPUDeviceWEB::CreateTexture(
    const GPUTextureDescriptor& desc) {
  return GPUTextureWEB::Create(this, desc);
}

std::shared_ptr<GPUShaderModule> GPUDeviceWEB::CreateShaderModule(
    const GPUShaderModuleDescriptor& desc) {
  return GPUShaderModuleWEB::Create(device_, desc);
}

}  // namespace skity
