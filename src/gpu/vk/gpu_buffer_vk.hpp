// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_GPU_VK_GPU_BUFFER_VK_HPP
#define SRC_GPU_VK_GPU_BUFFER_VK_HPP

#include <vk_mem_alloc.h>

#include <memory>

#include "src/gpu/gpu_buffer.hpp"
#include "src/gpu/vk/gpu_object_vk.hpp"

namespace skity {

class VulkanContextState;

class GPUBufferVK : public GPUBuffer, public GPUObjectVK {
 public:
  GPUBufferVK(const GPUBufferDescriptor& desc,
              std::shared_ptr<const VulkanContextState> state);

  ~GPUBufferVK() override;

  bool ResizeIfNeeded(size_t size);

  bool UploadData(const void* data, size_t size);

  bool IsValid() const {
    return buffer_ != VK_NULL_HANDLE && allocation_ != VK_NULL_HANDLE;
  }

  VkBuffer GetBuffer() const { return buffer_; }

  VmaAllocation GetAllocation() const { return allocation_; }

  void* GetMappedData() const { return mapped_data_; }

  VkDeviceSize GetSize() const { return size_; }

 private:
  bool CreateBuffer(VkDeviceSize size);
  void DestroyBuffer();

  VkBuffer buffer_ = VK_NULL_HANDLE;
  VmaAllocation allocation_ = nullptr;
  void* mapped_data_ = nullptr;
  VkDeviceSize size_ = 0;
};

}  // namespace skity

#endif  // SRC_GPU_VK_GPU_BUFFER_VK_HPP
