// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_TEXT_ATLAS_ATLAS_TEXTURE_HPP
#define SRC_RENDER_TEXT_ATLAS_ATLAS_TEXTURE_HPP

#include <array>
#include <memory>

#include "src/gpu/gpu_texture.hpp"
#include "src/render/text/atlas/atlas_glyph.hpp"

namespace skity {

class GPUBlitPass;
class GPUDevice;

class AtlasTextureArray {
 public:
  using Textures = std::array<std::shared_ptr<GPUTexture>,
                              AtlasConfig::MAX_NUM_TEXTURE_PER_ATLAS>;

  AtlasTextureArray(uint32_t width, uint32_t height, AtlasFormat format,
                    GPUDevice* gpu_device);

  const Textures& GetTextures() const { return textures_; }

  uint32_t GetWidth() const { return width_; }

  uint32_t GetHeight() const { return height_; }

  bool EnsureTexture(uint32_t index);

  bool UploadAtlas(GPUBlitPass* blit_pass, uint32_t index, uint32_t x,
                   uint32_t y, uint32_t width, uint32_t height, uint8_t* data);

 private:
  std::shared_ptr<GPUTexture> CreateTexture() const;

  uint32_t width_;
  uint32_t height_;
  AtlasFormat format_;
  GPUDevice* gpu_device_;
  Textures textures_{};
};

}  // namespace skity

#endif  // SRC_RENDER_TEXT_ATLAS_ATLAS_TEXTURE_HPP
