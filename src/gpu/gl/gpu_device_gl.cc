// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/gpu/gl/gpu_device_gl.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <string>

#include "src/gpu/gl/gl_interface.hpp"
#include "src/gpu/gl/gpu_buffer_gl.hpp"
#include "src/gpu/gl/gpu_command_buffer_gl.hpp"
#include "src/gpu/gl/gpu_render_pipeline_gl.hpp"
#include "src/gpu/gl/gpu_sampler_gl.hpp"
#include "src/gpu/gl/gpu_shader_function_gl.hpp"
#include "src/gpu/gl/gpu_texture_gl.hpp"
#include "src/tracing.hpp"

namespace skity {
namespace {

std::string GetGLString(GLenum name) {
  const auto* value = GL_CALL(GetString, name);
  return value ? reinterpret_cast<const char*>(value) : "";
}

constexpr char kClearDrawVertexShader[] = R"(
void main() {
  vec2 position = vec2(-1.0, -1.0);
  if (gl_VertexID == 1) {
    position = vec2(3.0, -1.0);
  } else if (gl_VertexID == 2) {
    position = vec2(-1.0, 3.0);
  }
  gl_Position = vec4(position, -1.0, 1.0);
}
)";

constexpr char kClearDrawFragmentShader[] = R"(
layout(location = 0) out vec4 frag_color;
void main() {
  frag_color = vec4(0.0);
}
)";

GLuint CreateClearDrawProgram(bool is_gles) {
  const char* version = is_gles ? "#version 300 es\n" : "#version 330 core\n";
  const char* fragment_precision = is_gles ? "precision mediump float;\n" : "";
  const std::string vertex_source =
      std::string(version) + kClearDrawVertexShader;
  const std::string fragment_source =
      std::string(version) + fragment_precision + kClearDrawFragmentShader;

  GPUShaderFunctionGL vertex(GPULabel{std::string("GLClearDrawVertex")},
                             GPUShaderStage::kVertex, vertex_source.c_str(),
                             {});
  GPUShaderFunctionGL fragment(GPULabel{std::string("GLClearDrawFragment")},
                               GPUShaderStage::kFragment,
                               fragment_source.c_str(), {});
  if (!vertex.IsValid() || !fragment.IsValid()) {
    return 0;
  }

  return CreateGLProgram(vertex.GetShader(), fragment.GetShader());
}

}  // namespace

GPUDeviceGL::GPUDeviceGL() {
  auto gpu_caps = std::make_unique<GPUCaps>();
  auto* gl_interface = GLInterface::GlobalInterface();
  InitGLVersion();
  InitStorageBufferCaps(*gpu_caps);
  gpu_caps->supports_framebuffer_fetch =
      gl_interface->ext_shader_framebuffer_fetch;
  gpu_caps->supports_native_advanced_blend =
      gl_interface->ext_khr_blend_equation_advanced;
  gpu_caps->supports_native_advanced_blend_coherent =
      gl_interface->ext_khr_blend_equation_advanced_coherent;
  gpu_caps->native_blend_shader_variant =
      gl_interface->ext_khr_blend_equation_advanced;
  gpu_caps->supports_dual_source_blending =
      !is_gles_ || gl_interface->ext_blend_func_extended;

  driver_info_ = GLDriverInfo::FromStrings(GetGLString(GL_VENDOR),
                                           GetGLString(GL_RENDERER),
                                           GetGLString(GL_VERSION));
  driver_workarounds_ = ResolveGLDriverWorkarounds(driver_info_);
  ApplyGLDriverWorkarounds(driver_workarounds_, *gpu_caps);
  LOGW(
      "GPUDeviceGL effective_blend_caps=[fb_fetch={},native={},coherent={},"
      "dual_src={},retain_last_index_buffer={},separate_uniform_buffer={}]",
      gpu_caps->supports_framebuffer_fetch,
      gpu_caps->supports_native_advanced_blend,
      gpu_caps->supports_native_advanced_blend_coherent,
      gpu_caps->supports_dual_source_blending,
      driver_workarounds_.retain_last_index_buffer,
      driver_workarounds_.separate_uniform_buffer);
  InitCaps(std::move(gpu_caps));

  if (driver_workarounds_.use_draw_for_clear) {
    clear_draw_program_ = CreateClearDrawProgram(is_gles_);
    if (clear_draw_program_ == 0) {
      LOGE("Failed to initialize GL clear-as-draw workaround");
    }
  }
}

GPUDeviceGL::~GPUDeviceGL() {
  if (clear_draw_program_ != 0) {
    GL_CALL(DeleteProgram, clear_draw_program_);
  }
}

std::unique_ptr<GPUBuffer> GPUDeviceGL::CreateBuffer(
    const GPUBufferDescriptor& desc) {
  return std::make_unique<GPUBufferGL>(desc);
}

void GPUDeviceGL::DidDrawIndexedBuffer(std::shared_ptr<GPUBuffer> buffer) {
  if (!driver_workarounds_.retain_last_index_buffer) {
    return;
  }
  // Old VirGL caches the last drawn index resource by wire handle alone.
  // Keep it alive to prevent reuse of that handle, until a different resource
  // has actually been drawn and has replaced the driver's cached reference.
  last_index_buffer_ = std::move(buffer);
}

std::shared_ptr<GPUShaderFunction> GPUDeviceGL::CreateShaderFunction(
    const GPUShaderFunctionDescriptor& desc) {
  if (desc.source_type == GPUShaderSourceType::kWGX) {
    return CreateShaderFunctionFromModule(desc);
  }

  const GPUShaderSourceRaw* source =
      reinterpret_cast<const GPUShaderSourceRaw*>(desc.shader_source);

  auto function = std::make_shared<GPUShaderFunctionGL>(
      desc.label, desc.stage, source->source, desc.error_callback,
      desc.features.framebuffer_fetch);

  if (!function->IsValid()) {
    return nullptr;
  }

  // If using pre-compiled shader
  // OpenGL version is 330 core
  // OpenGLES version is 300 es
  if (is_gles_) {
    function->SetupGLVersion(3, 0, true);
  } else {
    function->SetupGLVersion(3, 3, false);
  }

  return function;
}

std::unique_ptr<GPURenderPipeline> GPUDeviceGL::CreateRenderPipeline(
    const GPURenderPipelineDescriptor& desc) {
  auto pipeline = std::make_unique<GPURenderPipelineGL>(desc);
  if (!pipeline->IsValid()) {
    return nullptr;
  }
  return pipeline;
}

std::unique_ptr<GPURenderPipeline> GPUDeviceGL::ClonePipeline(
    GPURenderPipeline* base, const GPURenderPipelineDescriptor& desc) {
  if (!base->IsValid()) {
    return std::unique_ptr<GPURenderPipeline>();
  }

  // OpenGL don't need to recreate pipeline if stencil and blending changes
  auto pipeline_gl = static_cast<GPURenderPipelineGL*>(base);

  return std::make_unique<GPURenderPipelineGL>(pipeline_gl->GetProgram(), desc);
}

std::shared_ptr<GPUCommandBuffer> GPUDeviceGL::CreateCommandBuffer() {
  return std::make_shared<GPUCommandBufferGL>(this);
}

std::shared_ptr<GPUSampler> GPUDeviceGL::CreateSampler(
    const GPUSamplerDescriptor& desc) {
  auto it = sampler_map_.find(desc);
  if (it != sampler_map_.end()) {
    return it->second;
  }
  auto sampler = GPUSamplerGL::Create(desc);
  sampler_map_.insert({desc, sampler});
  return sampler;
}

std::shared_ptr<GPUTexture> GPUDeviceGL::CreateTexture(
    const GPUTextureDescriptor& desc) {
#if defined(SKITY_ANDROID) || defined(SKITY_HARMONY)
  // Tile MSAA only needs a placeholder for the multisampled color attachment.
  if (desc.storage_mode == GPUTextureStorageMode::kMemoryless &&
      desc.sample_count > 1 && desc.format != GPUTextureFormat::kStencil8 &&
      desc.format != GPUTextureFormat::kDepth24Stencil8 &&
      GLInterface::GlobalInterface()->ext_multisampled_render_to_texture) {
    return std::make_shared<GPUTexturePlaceholderGL>(desc);
  }
#endif

  // Texture only support depth_and_stencil combined format
  // but render buffer can support stencil only format
  // to save some memory, in GL backend, we use RenderBuffer in stencil
  // attachment
  if (desc.format == GPUTextureFormat::kStencil8 ||
      desc.format == GPUTextureFormat::kDepth24Stencil8) {
    return GPUTextureRenderBufferGL::Create(desc);
  } else if (desc.sample_count > 1) {
    // use renderbuffer to optimize color attachment
    return GPUTextureRenderBufferGL::Create(desc);
  }

  return GPUTextureGL::Create(desc);
}

bool GPUDeviceGL::CanUseMSAA() {
  return GLInterface::GlobalInterface()->CanUseMSAA();
}

uint32_t GPUDeviceGL::GetBufferAlignment() {
  if (ubo_offset_ == 0) {
    GLint offset = 0;
    GL_CALL(GetIntegerv, GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &offset);

    ubo_offset_ = offset;
  }

  if (ubo_offset_ == 0) {
    // Fix div0 crash when driver not return currect value
    ubo_offset_ = 256;
  }

  return ubo_offset_;
}

uint32_t GPUDeviceGL::GetMaxTextureSize() {
  if (max_texture_size_ == 0) {
    GLint max_size = 0;
    GL_CALL(GetIntegerv, GL_MAX_TEXTURE_SIZE, &max_size);
    max_texture_size_ = max_size;
  }

  return max_texture_size_;
}

std::shared_ptr<GPUShaderFunction> GPUDeviceGL::CreateShaderFunctionFromModule(
    const GPUShaderFunctionDescriptor& desc) {
  SKITY_TRACE_EVENT(GPUDeviceGL_CreateShaderFunctionFromModuleWGX);

  if (desc.source_type != GPUShaderSourceType::kWGX) {
    return {};
  }

  GPUShaderSourceWGX* source =
      reinterpret_cast<GPUShaderSourceWGX*>(desc.shader_source);

  if (!source->module || source->module->GetProgram() == nullptr ||
      source->entry_point == nullptr) {
    return {};
  }

  wgx::GlslOptions options{};

  options.standard = is_gles_ ? wgx::GlslOptions::Standard::kES
                              : wgx::GlslOptions::Standard::kDesktop;
  options.major_version = gl_version_major_;
  options.minor_version = gl_version_minor_;
  if (desc.features.native_advanced_blend) {
    options.extensions.push_back("GL_KHR_blend_equation_advanced");
  }
  if (desc.features.framebuffer_fetch) {
    options.extensions.push_back("GL_EXT_shader_framebuffer_fetch");
  }
  if (is_gles_ && desc.features.dual_source_blending) {
    options.extensions.push_back("GL_EXT_blend_func_extended");
  }

  auto wgx_result = source->module->GetProgram()->WriteToGlsl(
      source->entry_point, options, source->context);

  if (!wgx_result.success) {
    if (desc.error_callback) {
      desc.error_callback("WGX translate error");
    }

    return {};
  }

  LOGD("WGX shader_module ( {} ) translate function ( {} ) result:\n{}",
       source->module->GetLabel(), source->entry_point, wgx_result.content);

  auto function = std::make_shared<GPUShaderFunctionGL>(
      desc.label, desc.stage, wgx_result.content.c_str(), desc.error_callback,
      desc.features.framebuffer_fetch);

  if (!function->IsValid()) {
    return {};
  }

  function->SetBindGroups(wgx_result.bind_groups);
  function->SetWGXContext(wgx_result.context);

  // pass the wgx context to caller
  source->context = wgx_result.context;

  function->SetupGLVersion(gl_version_major_, gl_version_minor_, is_gles_);

  return function;
}

void GPUDeviceGL::InitGLVersion() {
  GL_CALL(GetIntegerv, GL_MAJOR_VERSION, &gl_version_major_);
  GL_CALL(GetIntegerv, GL_MINOR_VERSION, &gl_version_minor_);

  auto version = GL_CALL(GetString, GL_VERSION);

  if (version != nullptr && std::strstr(reinterpret_cast<const char*>(version),
                                        "OpenGL ES") != nullptr) {
    is_gles_ = true;
  }
}

void GPUDeviceGL::InitStorageBufferCaps(GPUCaps& caps) {
  auto* gl = GLInterface::GlobalInterface();
  const int version = gl_version_major_ * 10 + gl_version_minor_;
  // Shader storage buffers are core in GLES 3.1 and desktop GL 4.3.
  const int min_version = is_gles_ ? 31 : 43;
  if (version < min_version || !gl->fGetInteger64v || !gl->fBindBufferRange) {
    return;
  }

  GLint vertex_blocks = 0, fragment_blocks = 0, alignment = 0;
  GLint64 block_size = 0;
  GL_CALL(GetIntegerv, GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &vertex_blocks);
  GL_CALL(GetIntegerv, GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS, &fragment_blocks);
  GL_CALL(GetIntegerv, GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &alignment);
  GL_CALL(GetInteger64v, GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &block_size);
  if (alignment <= 0 || block_size <= 0 ||
      (vertex_blocks <= 0 && fragment_blocks <= 0)) {
    return;
  }

  // GL limits the size of one block independently of the buffer allocation.
  // BufferData takes a signed GLsizeiptr, while Skity uses 32-bit views.
  caps.max_buffer_size = static_cast<uint32_t>(
      std::min<GLint64>(std::numeric_limits<GLsizeiptr>::max(), UINT32_MAX));
  caps.max_storage_buffer_binding_size = static_cast<uint32_t>(
      std::min<GLint64>(block_size, caps.max_buffer_size));
  caps.min_storage_buffer_offset_alignment = alignment;
  caps.supports_vertex_storage_buffer = vertex_blocks > 0;
  caps.supports_fragment_storage_buffer = fragment_blocks > 0;
}

}  // namespace skity
