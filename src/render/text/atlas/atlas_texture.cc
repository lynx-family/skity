// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/text/atlas/atlas_texture.hpp"

#include <utility>

#include "src/gpu/gpu_device.hpp"

namespace skity {

AtlasTexture::AtlasTexture(uint32_t width, uint32_t height, AtlasFormat format,
                           GPUDevice* gpu_device)
    : width_(width), height_(height), format_(format), gpu_device_(gpu_device) {
  InitTexture();
}

AtlasTexture::~AtlasTexture() = default;

std::shared_ptr<GPUTexture> AtlasTexture::GetTexture() const {
  return texture_;
}

void AtlasTexture::InitTexture() {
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
  texture_ = gpu_device_ ? gpu_device_->CreateTexture(descriptor) : nullptr;
}

AtlasTextureArray::AtlasTextureArray(uint32_t width, uint32_t height,
                                     AtlasFormat format, GPUDevice* gpu_device)
    : width_(width),
      height_(height),
      format_(format),
      gpu_device_(gpu_device) {}

AtlasTextureArray::~AtlasTextureArray() = default;

std::array<std::shared_ptr<GPUTexture>, AtlasConfig::MAX_NUM_TEXTURE_PER_ATLAS>
AtlasTextureArray::GetTextures() const {
  std::array<std::shared_ptr<GPUTexture>,
             AtlasConfig::MAX_NUM_TEXTURE_PER_ATLAS>
      textures{};
  for (size_t index = 0; index < AtlasConfig::MAX_NUM_TEXTURE_PER_ATLAS;
       index++) {
    if (texture_array_[index]) {
      textures[index] = texture_array_[index]->GetTexture();
    }
  }
  return textures;
}

std::shared_ptr<GPUTexture> AtlasTextureArray::EnsureTexture(uint32_t index) {
  if (index >= AtlasConfig::MAX_NUM_TEXTURE_PER_ATLAS) {
    return nullptr;
  }
  if (!texture_array_[index]) {
    auto texture =
        std::make_unique<AtlasTexture>(width_, height_, format_, gpu_device_);
    if (!texture->GetTexture()) {
      return nullptr;
    }
    texture_array_[index] = std::move(texture);
  }
  return texture_array_[index]->GetTexture();
}

bool AtlasTextureArray::UploadAtlas(GPUBlitPass* blit_pass, uint32_t index,
                                    uint32_t x, uint32_t y, uint32_t width,
                                    uint32_t height, uint8_t* data) {
  if (!blit_pass) {
    return false;
  }
  auto texture = EnsureTexture(index);
  return texture && blit_pass->UploadTextureData(std::move(texture), x, y,
                                                 width, height, data);
}

}  // namespace skity
