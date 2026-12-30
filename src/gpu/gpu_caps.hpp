// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_GPU_GPU_CAPS_HPP
#define SRC_GPU_GPU_CAPS_HPP

#include <cstdint>

namespace skity {

struct GPUCaps {
  bool supports_framebuffer_fetch = false;
  bool supports_host_visible_buffer = false;
  bool supports_native_advanced_blend = false;
  // true => advanced blend is coherent, no per-draw barrier required.
  bool supports_native_advanced_blend_coherent = false;
  bool supports_dual_source_blending = false;
  // Native advanced blend needs a distinct shader variant only on GL (it must
  // inject #extension GL_KHR_blend_equation_advanced). Vulkan/Metal express it
  // purely through pipeline blend state, so their native-blend fragment shader
  // is identical to the plain one and must NOT occupy a separate cache slot.
  bool native_blend_shader_variant = false;
  // A buffer can be larger than the range exposed by one storage binding.
  uint32_t max_buffer_size = 0;
  uint32_t max_storage_buffer_binding_size = 0;
  // Byte alignment required in addition to the shader element's alignment.
  uint32_t min_storage_buffer_offset_alignment = 1;
  bool supports_vertex_storage_buffer = false;
  bool supports_fragment_storage_buffer = false;
  // Stream uniform block data through its own GPUBuffer instead of the shared
  // vertex/uniform stage buffer. Enabled for drivers that misread a buffer
  // object that is bound as a uniform block and used as a vertex attribute
  // source at the same time.
  bool separate_uniform_buffer = false;
};

// Features a shader function may request at CreateShaderFunction time.
// Each member mirrors a capability in GPUCaps (supports_*): a device must
// advertise the matching capability before a shader may request the feature.
// How a backend satisfies a request (extension declaration, pipeline state,
// ...) is an implementation detail and is not described here.
struct GPUShaderFeature {
  // Mirrors GPUCaps::supports_framebuffer_fetch — the fragment shader reads
  // back the current destination pixel.
  bool framebuffer_fetch = false;
  // Mirrors GPUCaps::supports_native_advanced_blend — the fragment shader
  // uses the device's native advanced blend equations.
  bool native_advanced_blend = false;
  // Mirrors GPUCaps::supports_dual_source_blending. GL ES uses this request
  // to emit GL_EXT_blend_func_extended; other backends express the feature in
  // their native shader output and pipeline state.
  bool dual_source_blending = false;
};

}  // namespace skity

#endif  // SRC_GPU_GPU_CAPS_HPP
