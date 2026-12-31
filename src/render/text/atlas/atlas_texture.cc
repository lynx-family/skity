// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/text/atlas/atlas_texture.hpp"

#include "src/gpu/gpu_device.hpp"

namespace skity {

AtlasTextureArray::AtlasTextureArray(uint32_t width, uint32_t height,
                                     AtlasFormat format, GPUDevice* gpu_device)
    : width_(width),
      height_(height),
      format_(format),
      gpu_device_(gpu_device) {}

std::shared_ptr<GPUTexture> AtlasTextureArray::CreateTexture() const {
  GPUTextureDescriptor descriptor;
  descriptor.width = width_;
  descriptor.height = height_;
  switch (format_) {
    case AtlasFormat::A8:
      descriptor.format = GPUTextureFormat::kR8Unorm;
      break;
    case AtlasFormat::RGBA32:
      descriptor.format = GPUTextureFormat::kRGBA8Unorm;
      break;
  }
  descriptor.usage =
      static_cast<GPUTextureUsageMask>(GPUTextureUsage::kTextureBinding) |
      static_cast<GPUTextureUsageMask>(GPUTextureUsage::kCopyDst);
  descriptor.storage_mode = GPUTextureStorageMode::kPrivate;
  return gpu_device_ ? gpu_device_->CreateTexture(descriptor) : nullptr;
}

bool AtlasTextureArray::EnsureTexture(uint32_t index) {
  if (index >= textures_.size()) {
    return false;
  }
  if (!textures_[index]) {
    textures_[index] = CreateTexture();
  }
  return textures_[index] != nullptr;
}

bool AtlasTextureArray::UploadAtlas(GPUBlitPass* blit_pass, uint32_t index,
                                    uint32_t x, uint32_t y, uint32_t width,
                                    uint32_t height, uint8_t* data) {
  return blit_pass && EnsureTexture(index) &&
         blit_pass->UploadTextureData(textures_[index], x, y, width, height,
                                      data);
}

}  // namespace skity
