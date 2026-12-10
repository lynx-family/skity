// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/gpu/web/gpu_blit_pass_web.hpp"

#include <cstring>
#include <limits>
#include <memory>
#include <new>

#include "src/gpu/web/gpu_buffer_web.hpp"
#include "src/gpu/web/gpu_command_buffer_web.hpp"
#include "src/gpu/web/gpu_texture_web.hpp"

namespace skity {

GPUBlitPassWEB::GPUBlitPassWEB(WGPUDevice device, WGPUCommandEncoder encoder,
                               GPUCommandBufferWEB* command_buffer)
    : device_(device), encoder_(encoder), command_buffer_(command_buffer) {
  // Add ref to encoder_ to make sure it is not destroyed
  wgpuCommandEncoderAddRef(encoder_);
  // Queue writes are used instead of mappedAtCreation staging below, so the
  // blit pass needs its own queue reference.
  queue_ = wgpuDeviceGetQueue(device_);
}

GPUBlitPassWEB::~GPUBlitPassWEB() {
  wgpuCommandEncoderRelease(encoder_);
  wgpuQueueRelease(queue_);
}

bool GPUBlitPassWEB::UploadTextureData(std::shared_ptr<GPUTexture> texture,
                                       uint32_t offset_x, uint32_t offset_y,
                                       uint32_t width, uint32_t height,
                                       void* data) {
  auto texture_web = dynamic_cast<GPUTextureWEB*>(texture.get());
  if (!IsValidTextureUpload(texture.get(), offset_x, offset_y, width, height,
                            data) ||
      !texture_web || !texture_web->GetTexture() || !queue_ || !encoder_ ||
      !command_buffer_) {
    return false;
  }
  const size_t row_bytes = size_t(width) * GetTextureFormatBytesPerPixel(
                                               texture->GetDescriptor().format);
  // CopyBufferToTexture requires a 256-byte row pitch.
  if (row_bytes > std::numeric_limits<uint32_t>::max() - 255u) {
    return false;
  }
  const uint32_t pitch = (static_cast<uint32_t>(row_bytes) + 255u) & ~255u;
  if (pitch > std::numeric_limits<size_t>::max() / height) {
    return false;
  }
  const size_t size = size_t(pitch) * height;

  // Build the (possibly padded) staging data in linear memory and upload it
  // with a queue write.
  //
  // mappedAtCreation + wgpuBufferGetMappedRange must be avoided here: the
  // emdawnwebgpu port (as shipped with emsdk 4.0.18) zero-fills out of
  // bounds in emwgpuBufferGetMappedRange (HEAPU8.fill(0, data, byteLength)
  // treats the length as an absolute end address), which corrupts the wasm
  // heap whenever the mapping is larger than the allocated address.
  std::unique_ptr<uint8_t[]> staging;
  if (pitch != row_bytes) {
    staging.reset(new (std::nothrow) uint8_t[size]());
    if (!staging) {
      return false;
    }
    for (uint32_t y = 0; y < height; ++y) {
      std::memcpy(staging.get() + size_t(y) * pitch,
                  static_cast<const uint8_t*>(data) + y * row_bytes, row_bytes);
    }
    data = staging.get();
  }

  // create a stage buffer
  WGPUBufferDescriptor desc = {};
  desc.size = size;
  // CopyDst: written via wgpuQueueWriteBuffer below; CopySrc: read back out
  // by the CopyBufferToTexture. Missing CopyDst makes the queue write a
  // validation no-op, silently leaving the stage buffer zeroed.
  desc.usage = WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;

  WGPUBuffer stage_buffer = wgpuDeviceCreateBuffer(device_, &desc);

  if (!stage_buffer) {
    return false;
  }

  wgpuQueueWriteBuffer(queue_, stage_buffer, 0, data, size);

  WGPUTexelCopyBufferInfo src_info{};
  src_info.buffer = stage_buffer;
  src_info.layout.offset = 0;
  src_info.layout.bytesPerRow = pitch;
  src_info.layout.rowsPerImage = height;

  WGPUTexelCopyTextureInfo dst_info{};
  dst_info.texture = texture_web->GetTexture();
  dst_info.mipLevel = 0;
  dst_info.origin.x = offset_x;
  dst_info.origin.y = offset_y;
  dst_info.origin.z = 0;
  dst_info.aspect = WGPUTextureAspect_All;

  WGPUExtent3D copy_size = {width, height, 1};

  wgpuCommandEncoderCopyBufferToTexture(encoder_, &src_info, &dst_info,
                                        &copy_size);

  command_buffer_->RecordStageBuffer(stage_buffer);
  return true;
}

void GPUBlitPassWEB::UploadBufferData(GPUBuffer* buffer, void* data,
                                      size_t size) {
  auto buffer_web = dynamic_cast<GPUBufferWEB*>(buffer);

  if (!buffer_web) {
    // check buffer is valid
    return;
  }

  buffer_web->ResizeIfNeeded(device_, size);

  // Upload with a queue write; it happens before any later submit, so the
  // encoded commands observe the new contents just like the previous
  // stage-buffer copy did. See UploadTextureData for why the mapped staging
  // path must not be used.
  wgpuQueueWriteBuffer(queue_, buffer_web->GetBuffer(), 0, data, size);
}

void GPUBlitPassWEB::GenerateMipmaps(
    const std::shared_ptr<GPUTexture>& texture) {
  // TODO(skity): generate mipmaps manually
}

void GPUBlitPassWEB::End() {}

}  // namespace skity
