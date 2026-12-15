// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_GPU_GPU_BLIT_PASS_HPP
#define SRC_GPU_GPU_BLIT_PASS_HPP

#include <limits>

#include "src/gpu/gpu_buffer.hpp"
#include "src/gpu/gpu_texture.hpp"

namespace skity {

class GPUBlitPass {
 public:
  virtual ~GPUBlitPass() = default;

  // True when the copy was encoded. The caller must also check Submit().
  virtual bool UploadTextureData(std::shared_ptr<GPUTexture> texture,
                                 uint32_t offset_x, uint32_t offset_y,
                                 uint32_t width, uint32_t height,
                                 void* data) = 0;

  // The destination buffer must have GPUBufferUsage::kCopyDst.
  virtual void UploadBufferData(GPUBuffer* buffer, void* data, size_t size) = 0;

  virtual void GenerateMipmaps(const std::shared_ptr<GPUTexture>& texture) = 0;

  struct TextureCopyRegion {
    uint32_t src_x = 0;
    uint32_t src_y = 0;
    uint32_t dst_x = 0;
    uint32_t dst_y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
  };

  virtual void CopyTextureToTexture(std::shared_ptr<GPUTexture> src,
                                    std::shared_ptr<GPUTexture> dst,
                                    const TextureCopyRegion& region) {
    (void)src;
    (void)dst;
    (void)region;
  }

  virtual void End() = 0;

 protected:
  static bool IsValidTextureUpload(const GPUTexture* texture, uint32_t x,
                                   uint32_t y, uint32_t width, uint32_t height,
                                   const void* data) {
    if (!texture || !data || width == 0 || height == 0) {
      return false;
    }
    const auto& desc = texture->GetDescriptor();
    if (desc.format == GPUTextureFormat::kStencil8 ||
        desc.format == GPUTextureFormat::kDepth24Stencil8 ||
        desc.storage_mode == GPUTextureStorageMode::kMemoryless ||
        (desc.usage &
         static_cast<GPUTextureUsageMask>(GPUTextureUsage::kCopyDst)) == 0) {
      return false;
    }
    const auto bpp = GetTextureFormatBytesPerPixel(desc.format);
    return desc.sample_count == 1 && x <= desc.width && y <= desc.height &&
           width <= desc.width - x && height <= desc.height - y && bpp != 0 &&
           bpp <= std::numeric_limits<size_t>::max() / width / height;
  }
};

}  // namespace skity

#endif  // SRC_GPU_GPU_BLIT_PASS_HPP
