// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#if !__has_feature(objc_arc)
#error ARC must be enabled!
#endif

#include "src/gpu/mtl/gpu_blit_pass_mtl.h"

#include "src/gpu/mtl/gpu_buffer_mtl.h"
#include "src/gpu/mtl/gpu_texture_mtl.h"
#include "src/logging.hpp"

namespace skity {

GPUBlitPassMTL::GPUBlitPassMTL(id<MTLDevice> mtl_device, id<MTLBlitCommandEncoder> blit_encoder)
    : mtl_device_(mtl_device), blit_encoder_(blit_encoder) {}

bool GPUBlitPassMTL::UploadTextureData(std::shared_ptr<GPUTexture> texture, uint32_t offset_x,
                                       uint32_t offset_y, uint32_t width, uint32_t height,
                                       void* data) {
  if (!blit_encoder_ ||
      !IsValidTextureUpload(texture.get(), offset_x, offset_y, width, height, data)) {
    return false;
  }
  id<MTLTexture> mtl_texture = static_cast<GPUTextureMTL*>(texture.get())->GetMTLTexture();
  if (!mtl_texture) return false;
  const size_t row_bytes =
      size_t(width) * GetTextureFormatBytesPerPixel(texture->GetDescriptor().format);
  id<MTLBuffer> upload_buffer = [mtl_device_ newBufferWithBytes:data
                                                         length:row_bytes * height
                                                        options:MTLResourceStorageModeShared];
  if (!upload_buffer) return false;
  [blit_encoder_ copyFromBuffer:upload_buffer
                   sourceOffset:0
              sourceBytesPerRow:row_bytes
            sourceBytesPerImage:row_bytes * height
                     sourceSize:MTLSizeMake(width, height, 1)
                      toTexture:mtl_texture
               destinationSlice:0
               destinationLevel:0
              destinationOrigin:MTLOriginMake(offset_x, offset_y, 0)];
  return true;
}

void GPUBlitPassMTL::UploadBufferData(GPUBuffer* buffer, void* data, size_t size) {
  if (size == 0 || data == nullptr) {
    LOGE("UploadBufferData called with empty size or data");
    return;
  }

  auto gpu_buffer_metal = static_cast<GPUBufferMTL*>(buffer);
  gpu_buffer_metal->RecreateBufferIfNeeded(size);

  id<MTLBuffer> stage_buffer = [mtl_device_ newBufferWithBytes:data
                                                        length:size
                                                       options:MTLResourceStorageModeShared];
  [blit_encoder_ copyFromBuffer:stage_buffer
                   sourceOffset:0
                       toBuffer:gpu_buffer_metal->GetMTLBuffer()
              destinationOffset:0
                           size:size];
}

void GPUBlitPassMTL::GenerateMipmaps(const std::shared_ptr<GPUTexture>& texture) {
  id<MTLTexture> mtl_texture = static_cast<GPUTextureMTL*>(texture.get())->GetMTLTexture();

  [blit_encoder_ generateMipmapsForTexture:mtl_texture];
}

void GPUBlitPassMTL::CopyTextureToTexture(std::shared_ptr<GPUTexture> src,
                                          std::shared_ptr<GPUTexture> dst,
                                          const GPUBlitPass::TextureCopyRegion& region) {
  if (!src || !dst) {
    LOGE("CopyTextureToTexture called with empty src or dst");
    return;
  }

  if (region.width == 0 || region.height == 0) {
    LOGE("CopyTextureToTexture called with empty width or height");
    return;
  }

  id<MTLTexture> mtl_src_texture = static_cast<GPUTextureMTL*>(src.get())->GetMTLTexture();
  id<MTLTexture> mtl_dst_texture = static_cast<GPUTextureMTL*>(dst.get())->GetMTLTexture();
  [blit_encoder_ copyFromTexture:mtl_src_texture
                     sourceSlice:0
                     sourceLevel:0
                    sourceOrigin:MTLOriginMake(region.src_x, region.src_y, 0)
                      sourceSize:MTLSizeMake(region.width, region.height, 1)
                       toTexture:mtl_dst_texture
                destinationSlice:0
                destinationLevel:0
               destinationOrigin:MTLOriginMake(region.dst_x, region.dst_y, 0)];
}

void GPUBlitPassMTL::End() { [blit_encoder_ endEncoding]; }

}  // namespace skity
