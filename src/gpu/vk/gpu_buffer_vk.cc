// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/gpu/vk/gpu_buffer_vk.hpp"

#include "src/gpu/vk/vulkan_context_state.hpp"
#include "src/logging.hpp"

namespace skity {

namespace {

VkBufferUsageFlags ConvertGPUBufferUsageMask(GPUBufferUsageMask usage) {
  VkBufferUsageFlags flags = 0;

  if ((usage & GPUBufferUsage::kVertexBuffer) != 0) {
    flags |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
  }

  if ((usage & GPUBufferUsage::kUniformBuffer) != 0) {
    flags |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
  }

  if ((usage & GPUBufferUsage::kIndexBuffer) != 0) {
    flags |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
  }

  if ((usage & GPUBufferUsage::kStorageBuffer) != 0) {
    flags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  }

  if ((usage & GPUBufferUsage::kCopySrc) != 0) {
    flags |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  }

  if ((usage & GPUBufferUsage::kCopyDst) != 0) {
    flags |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  }

  return flags;
}

}  // namespace

GPUBufferVK::GPUBufferVK(const GPUBufferDescriptor& desc,
                         std::shared_ptr<const VulkanContextState> state)
    : GPUBuffer(desc), GPUObjectVK(std::move(state)) {}

GPUBufferVK::~GPUBufferVK() { DestroyBuffer(); }

bool GPUBufferVK::ResizeIfNeeded(size_t size) {
  if (size == 0) {
    return true;
  }

  if (size_ >= size && IsValid()) {
    return true;
  }

  return CreateBuffer(size);
}

bool GPUBufferVK::UploadData(const void* data, size_t size) {
  if (data == nullptr || size == 0) {
    LOGW("Uploading data to Vulkan buffer with empty source");
    return false;
  }

  if (!ResizeIfNeeded(size)) {
    return false;
  }

  const auto state = LockState();
  if (state == nullptr || state->GetAllocator() == nullptr ||
      allocation_ == nullptr) {
    LOGE("Failed to upload Vulkan buffer data: allocator is unavailable");
    return false;
  }

  if (GetStorageMode() != GPUBufferStorageMode::kHostVisible) {
    LOGE(
        "Failed to upload Vulkan buffer data: destination buffer is not "
        "host visible");
    return false;
  }

  const VkResult result = vmaCopyMemoryToAllocation(state->GetAllocator(), data,
                                                    allocation_, 0, size);
  if (result != VK_SUCCESS) {
    LOGE("Failed to upload {} bytes to Vulkan buffer: {}", size,
         static_cast<int32_t>(result));
    return false;
  }

  return true;
}

bool GPUBufferVK::CreateBuffer(VkDeviceSize size) {
  // The replaced allocation may still be referenced by an in-flight
  // submission (the staging buffers are resized while earlier frames still
  // execute); defer its destruction until those submissions complete instead
  // of destroying the handles right away.
  if (buffer_ != VK_NULL_HANDLE || allocation_ != nullptr) {
    if (const auto state = LockState(); state != nullptr) {
      state->RetireBufferAllocation(buffer_, allocation_);
    }
    buffer_ = VK_NULL_HANDLE;
    allocation_ = nullptr;
    mapped_data_ = nullptr;
    size_ = 0;
  }

  const auto state = LockState();
  if (state == nullptr || state->GetLogicalDevice() == VK_NULL_HANDLE ||
      state->GetAllocator() == nullptr) {
    LOGE("Failed to create Vulkan buffer: device or allocator is unavailable");
    return false;
  }

  VkBufferCreateInfo buffer_info = {};
  buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  buffer_info.size = size;
  buffer_info.usage = ConvertGPUBufferUsageMask(GetUsage());
  buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

  VmaAllocationCreateInfo allocation_info = {};
  if (GetStorageMode() == GPUBufferStorageMode::kHostVisible) {
    allocation_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    allocation_info.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
    // Prefer write-combined memory for staging buffers used only for uploads.
    allocation_info.flags |=
        GetUsage() == GPUBufferUsage::kCopySrc
            ? VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
            : VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
  } else {
    allocation_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
  }

  VmaAllocationInfo vma_info = {};
  const VkResult result =
      vmaCreateBuffer(state->GetAllocator(), &buffer_info, &allocation_info,
                      &buffer_, &allocation_, &vma_info);
  if (result != VK_SUCCESS || buffer_ == VK_NULL_HANDLE ||
      allocation_ == nullptr) {
    LOGE("Failed to create Vulkan buffer with size {}: {}",
         static_cast<uint64_t>(size), static_cast<int32_t>(result));
    DestroyBuffer();
    return false;
  }

  mapped_data_ = vma_info.pMappedData;
  size_ = size;
  return true;
}

void GPUBufferVK::DestroyBuffer() {
  const auto state = LockState();
  if (state != nullptr && state->GetAllocator() != nullptr &&
      buffer_ != VK_NULL_HANDLE && allocation_ != nullptr) {
    vmaDestroyBuffer(state->GetAllocator(), buffer_, allocation_);
  }

  buffer_ = VK_NULL_HANDLE;
  allocation_ = nullptr;
  mapped_data_ = nullptr;
  size_ = 0;
}

}  // namespace skity
