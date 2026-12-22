// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/gpu/gl/gpu_render_pass_gl.hpp"

#include <cstdint>
#include <utility>

#include "src/gpu/gl/formats_gl.h"
#include "src/gpu/gl/gpu_buffer_gl.hpp"
#include "src/gpu/gl/gpu_device_gl.hpp"
#include "src/gpu/gl/gpu_render_pipeline_gl.hpp"
#include "src/gpu/gl/gpu_sampler_gl.hpp"
#include "src/gpu/gl/gpu_texture_gl.hpp"
#include "src/logging.hpp"
#include "src/tracing.hpp"

namespace skity {

namespace {

constexpr bool IsDualSourceBlendFactor(GPUBlendFactor factor) {
  return factor == GPUBlendFactor::kSrc1 ||
         factor == GPUBlendFactor::kOneMinusSrc1 ||
         factor == GPUBlendFactor::kSrc1Alpha ||
         factor == GPUBlendFactor::kOneMinusSrc1Alpha;
}

}  // namespace

void GPURenderPassGL::EncodeCommands(std::optional<GPUViewport> viewport,
                                     std::optional<GPUScissorRect> scissor) {
  SKITY_TRACE_EVENT(GPURenderPassGL_EncodeCommands);
  GL_CALL(BindFramebuffer, GL_FRAMEBUFFER, target_fbo_);

  // Skity does not use more than 8 texture units in a render pass, so a
  // uint8_t bitmask is enough to track the units touched by this pass.
  uint8_t touched_texture_units = 0;
  auto track_texture_unit = [&touched_texture_units](uint32_t unit) {
    DEBUG_CHECK(unit < 8);
    if (unit >= 8) {
      return;
    }

    touched_texture_units |= static_cast<uint8_t>(1u << unit);
  };

  auto target_width = GetDescriptor().GetTargetWidth();
  auto target_height = GetDescriptor().GetTargetHeight();

  GPUViewport v = viewport.value_or(GPUViewport{
      0,
      0,
      static_cast<float>(target_width),
      static_cast<float>(target_height),
      0,
      1,
  });
  GPUScissorRect s = scissor.value_or(GPUScissorRect{
      0,
      0,
      target_width,
      target_height,
  });

  SetScissorBox(s.x, target_height - s.y - s.height, s.width, s.height);

  ResetState();
  Clear();
  GL_CALL(Viewport, v.x,                   // x
          target_height - v.y - v.height,  // y
          v.width,                         // width
          v.height);                       // height
  if (after_cleanup_action_) {
    after_cleanup_action_();
  }

  const auto& workarounds = device_->GetDriverWorkarounds();
  uint32_t fetch_draws = 0;
  for (auto command : GetCommands()) {
    SKITY_TRACE_EVENT(GPURenderPassGL_Drawcommand);
    if (!command->IsValid()) {
      continue;
    }

    // set scissor
    SetScissorBox(
        command->scissor_rect.x,
        target_height - command->scissor_rect.y - command->scissor_rect.height,
        command->scissor_rect.width, command->scissor_rect.height);

    auto pipeline = static_cast<skity::GPURenderPipelineGL*>(command->pipeline);
    // Set blending
    SetBlendFunc(pipeline->GetDescriptor().target.src_blend_factor,
                 pipeline->GetDescriptor().target.dst_blend_factor);
    SetBlendEquation(
        ToGLBlendEquation(pipeline->GetDescriptor().target.blend_op));

    // color mask
    SetColorWriteMask(pipeline->GetDescriptor().target.write_mask != 0);

    auto const& depth_stencil = pipeline->GetDescriptor().depth_stencil;

    SetStencilState(depth_stencil.enable_stencil, depth_stencil.stencil_state,
                    command->stencil_reference);

    SetDepthState(depth_stencil.enable_depth,
                  depth_stencil.depth_state.enableWrite,
                  depth_stencil.depth_state.compare);

    // Set program
    UseProgram(pipeline->GetProgramId());

    BindBuffer(GL_ARRAY_BUFFER,
               static_cast<GPUBufferGL*>(command->vertex_buffer.buffer)
                   ->GetBufferId());

    // Set vertex
    auto const& buffer_layouts = *pipeline->GetDescriptor().buffers;
    for (auto& buffer_layout : buffer_layouts) {
      bool is_instance =
          buffer_layout.step_mode == GPUVertexStepMode::kInstance;
      const auto& buffer =
          is_instance ? command->instance_buffer : command->vertex_buffer;
      BindBuffer(GL_ARRAY_BUFFER,
                 static_cast<GPUBufferGL*>(buffer.buffer)->GetBufferId());

      for (auto& attribute : buffer_layout.attributes) {
        GL_CALL(EnableVertexAttribArray, attribute.shader_location);
        auto format = ToGLVertexFormatInfo(attribute.format);
        auto offset = reinterpret_cast<void*>(buffer.offset + attribute.offset);
        if (format.integer) {
          GL_CALL(VertexAttribIPointer, attribute.shader_location,
                  format.component_count, format.component_type,
                  buffer_layout.array_stride, offset);
        } else {
          GL_CALL(VertexAttribPointer, attribute.shader_location,
                  format.component_count, format.component_type, GL_FALSE,
                  buffer_layout.array_stride, offset);
        }
        GL_CALL(VertexAttribDivisor, attribute.shader_location,
                is_instance ? 1 : 0);
      }
    }

    // Bind uniforms
    for (auto& binding : command->uniform_bindings) {
      if (!pipeline->SupportBindingSlotInShader()) {
        GL_CALL(UniformBlockBinding, pipeline->GetProgramId(),
                pipeline->GetProgram()->GetUniformBlockIndex(binding.name),
                binding.index);
      }

      BindBuffer(
          GL_UNIFORM_BUFFER,
          static_cast<GPUBufferGL*>(binding.buffer.buffer)->GetBufferId());

      GL_CALL(BindBufferRange, GL_UNIFORM_BUFFER, binding.index,
              static_cast<GPUBufferGL*>(binding.buffer.buffer)->GetBufferId(),
              binding.buffer.offset, binding.buffer.range);
    }

    // WGX assigns a flat storage slot across both stages, independently of
    // UBOs.
    for (const auto& binding : command->storage_bindings) {
      const auto& view = binding.buffer;
      auto* buffer = static_cast<GPUBufferGL*>(view.buffer);
      GL_CALL(BindBufferRange, GL_SHADER_STORAGE_BUFFER, binding.index,
              buffer->GetBufferId(), view.offset, view.range);
    }

    // Bind textures and samplers separately
    for (auto& binding : command->texture_bindings) {
      auto texture = static_cast<GPUTextureGL*>(binding.texture.get());

      GL_CALL(ActiveTexture, GL_TEXTURE0 + binding.index);
      track_texture_unit(binding.index);
      texture->Bind();
      // Texture-only bindings must not inherit a previous draw's sampler.
      // Explicit samplers for this draw are applied below.
      GL_CALL(BindSampler, binding.index, 0);

      if (!pipeline->SupportBindingSlotInShader()) {
        // only query uniform location if ubo slot binding is not supported
        GL_CALL(Uniform1i,
                pipeline->GetProgram()->GetUniformLocation(binding.name),
                binding.index);
      }
    }

    for (auto& binding : command->sampler_bindings) {
      auto sampler = static_cast<GPUSamplerGL*>(binding.sampler.get());

      if (binding.uints) {
        const auto& units = *binding.uints;

        for (auto unit : units) {
          track_texture_unit(unit);
          GL_CALL(BindSampler, unit, sampler->GetSamplerID());
        }
      } else {
        track_texture_unit(binding.index);
        GL_CALL(BindSampler, binding.index, sampler->GetSamplerID());
      }
    }

    auto* index_buffer = command->index_buffer.buffer;
    BindBuffer(GL_ELEMENT_ARRAY_BUFFER,
               static_cast<GPUBufferGL*>(index_buffer)->GetBufferId());

    // Non-coherent advanced blend needs a barrier so the next draw/blit reads
    // the blended result. Coherent mode issues no barrier.
    auto const& target = pipeline->GetDescriptor().target;
    auto* gl = GLInterface::GlobalInterface();
    if (IsAdvancedBlendOperation(target.blend_op) &&
        gl->ext_khr_blend_equation_advanced &&
        !gl->ext_khr_blend_equation_advanced_coherent && gl->fBlendBarrierKHR) {
      gl->fBlendBarrierKHR();
    }

    // Draw elements
    if (command->IsInstanced()) {
      GL_CALL(DrawElementsInstanced, GL_TRIANGLES, command->index_count,
              GL_UNSIGNED_INT,
              reinterpret_cast<void*>(command->index_buffer.offset),
              command->instance_count);
    } else {
      GL_CALL(DrawElements, GL_TRIANGLES, command->index_count, GL_UNSIGNED_INT,
              reinterpret_cast<void*>(command->index_buffer.offset));
    }
    if (workarounds.max_fetch_draws_per_flush &&
        pipeline->UsesFramebufferFetch() &&
        ++fetch_draws == workarounds.max_fetch_draws_per_flush) {
      GL_CALL(Flush);
      fetch_draws = 0;
    }
    // VirGL skips incomplete triangles before updating its index buffer.
    if (workarounds.retain_last_index_buffer && command->index_count >= 3) {
      if (auto owner = index_buffer->weak_from_this().lock()) {
        device_->DidDrawIndexedBuffer(std::move(owner));
      }
    }
  }

  SetScissorBox(s.x, target_height - s.y - s.height, s.width, s.height);

  if (GetDescriptor().stencil_attachment.texture &&
      GetDescriptor().stencil_attachment.store_op == GPUStoreOp::kDiscard &&
      target_fbo_ != 0) {
    // Core in GLES 3.0; optional on desktop GL before 4.3.
    if (GLInterface::GlobalInterface()->fInvalidateFramebuffer != nullptr) {
      // Use separate attachments for compatibility with iOS drivers.
      const GLenum attachments[] = {GL_STENCIL_ATTACHMENT, GL_DEPTH_ATTACHMENT};
      GL_CALL(InvalidateFramebuffer, GL_FRAMEBUFFER, 2, attachments);
    }
  }

  for (uint32_t unit = 0; unit < 8; ++unit) {
    if ((touched_texture_units & static_cast<uint8_t>(1u << unit)) == 0) {
      continue;
    }

    GL_CALL(ActiveTexture, GL_TEXTURE0 + unit);
    GL_CALL(BindSampler, unit, 0);
    GL_CALL(BindTexture, GL_TEXTURE_2D, 0);
  }
  GL_CALL(ActiveTexture, GL_TEXTURE0);
  GL_CALL(BindFramebuffer, GL_FRAMEBUFFER, 0);
}

void GPURenderPassGL::Clear() {
  if (device_->GetDriverWorkarounds().use_draw_for_clear) {
    ClearWithDraw();
    return;
  }

  const auto& desc = GetDescriptor();
  GLuint clear_mask = 0;

  if (desc.color_attachment.load_op == GPULoadOp::kClear) {
    clear_mask |= GL_COLOR_BUFFER_BIT;

    const auto& color = desc.color_attachment.clear_value;
    GL_CALL(ClearColor, color.r, color.g, color.b, color.a);
  }

  if (desc.stencil_attachment.load_op == GPULoadOp::kClear) {
    clear_mask |= GL_STENCIL_BUFFER_BIT;

    GL_CALL(ClearStencil, desc.stencil_attachment.clear_value);
  }

  if (desc.depth_attachment.load_op == GPULoadOp::kClear) {
    clear_mask |= GL_DEPTH_BUFFER_BIT;

    GL_CALL(ClearDepthf, desc.depth_attachment.clear_value);
  }

  if (clear_mask) {
    GL_CALL(Clear, clear_mask);
  }
}

void GPURenderPassGL::ClearWithDraw() {
  const auto& desc = GetDescriptor();
  const bool clear_color = desc.color_attachment.texture &&
                           desc.color_attachment.load_op == GPULoadOp::kClear;
  const bool clear_depth = desc.depth_attachment.texture &&
                           desc.depth_attachment.load_op == GPULoadOp::kClear;
  const bool clear_stencil =
      desc.stencil_attachment.texture &&
      desc.stencil_attachment.load_op == GPULoadOp::kClear;
  if (!clear_color && !clear_depth && !clear_stencil) {
    return;
  }

  DEBUG_CHECK(!clear_color || (desc.color_attachment.clear_value.r == 0.0 &&
                               desc.color_attachment.clear_value.g == 0.0 &&
                               desc.color_attachment.clear_value.b == 0.0 &&
                               desc.color_attachment.clear_value.a == 0.0));
  DEBUG_CHECK(!clear_depth || desc.depth_attachment.clear_value == 0.f);
  DEBUG_CHECK(!clear_stencil || desc.stencil_attachment.clear_value == 0u);

  const GLuint program = device_->GetClearDrawProgram();
  DEBUG_CHECK(program != 0);
  if (program == 0) {
    LOGE("GL clear-as-draw is unavailable; skipping attachment clear");
    return;
  }

  GL_CALL(Disable, GL_BLEND);
  SetColorWriteMask(clear_color);
  SetDepthState(clear_depth, true, GPUCompareFunction::kAlways);
  if (clear_stencil) {
    GL_CALL(Enable, GL_STENCIL_TEST);
    GL_CALL(StencilFunc, GL_ALWAYS, 0, 0xFF);
    GL_CALL(StencilOp, GL_REPLACE, GL_REPLACE, GL_REPLACE);
    GL_CALL(StencilMask, 0xFF);
  } else {
    GL_CALL(Disable, GL_STENCIL_TEST);
  }
  UseProgram(program);
  GL_CALL(Viewport, 0, 0, desc.GetTargetWidth(), desc.GetTargetHeight());
  GL_CALL(DrawArrays, GL_TRIANGLES, 0, 3);

  // The synthetic clear bypasses the render-pass state cache.
  ResetState();
}

void GPURenderPassGL::ResetState() {
  GL_CALL(Disable, GL_STENCIL_TEST);
  GL_CALL(StencilFunc, GL_ALWAYS, 0, 0xFF);
  GL_CALL(StencilOp, GL_KEEP, GL_KEEP, GL_KEEP);
  GL_CALL(StencilMask, 0xFF);
  GL_CALL(ColorMask, 1, 1, 1, 1);
  GL_CALL(Enable, GL_BLEND);
  GL_CALL(BlendFunc, GL_ZERO, GL_ZERO);
  SetDepthState(true, true, GPUCompareFunction::kAlways);

  enable_color_write_ = true;
  enable_stencil_test_ = false;
  stencil_reference_ = 0;
  stencil_state_ = {};
  blend_src_ = GPUBlendFactor::kZero;
  blend_dst_ = GPUBlendFactor::kZero;
  disable_blend_ = false;
}

void GPURenderPassGL::SetScissorBox(uint32_t x, uint32_t y, uint32_t width,
                                    uint32_t height) {
  if (scissor_box_.x == x && scissor_box_.y == y &&
      scissor_box_.width == width && scissor_box_.height == height) {
    return;
  }

  GL_CALL(Scissor, x, y, width, height);

  scissor_box_.x = x;
  scissor_box_.y = y;
  scissor_box_.width = width;
  scissor_box_.height = height;
}

void GPURenderPassGL::SetColorWriteMask(bool enable) {
  if (enable == enable_color_write_) {
    return;
  }

  if (enable) {
    GL_CALL(ColorMask, 1, 1, 1, 1);
  } else {
    GL_CALL(ColorMask, 0, 0, 0, 0);
  }

  enable_color_write_ = enable;
}

void GPURenderPassGL::UseProgram(uint32_t program) {
  if (used_program_ == program) {
    return;
  }

  GL_CALL(UseProgram, program);

  used_program_ = program;
}

void GPURenderPassGL::SetStencilState(bool enable, const GPUStencilState& state,
                                      uint32_t ref) {
  if (enable == enable_stencil_test_ && state == stencil_state_ &&
      ref == stencil_reference_) {
    return;
  }

  if (enable) {
    GL_CALL(Enable, GL_STENCIL_TEST);
  } else {
    GL_CALL(Disable, GL_STENCIL_TEST);
  }

  // Set front stencil
  auto& front = state.front;
  GL_CALL(StencilFuncSeparate, GL_FRONT, ToCompareFunction(front.compare), ref,
          front.stencil_read_mask);
  GL_CALL(StencilOpSeparate, GL_FRONT, ToStencilOp(front.fail_op),
          ToStencilOp(front.depth_fail_op), ToStencilOp(front.pass_op));
  GL_CALL(StencilMaskSeparate, GL_FRONT, front.stencil_write_mask);

  // Set back stencil
  auto& back = state.back;
  GL_CALL(StencilFuncSeparate, GL_BACK, ToCompareFunction(back.compare), ref,
          back.stencil_read_mask);
  GL_CALL(StencilOpSeparate, GL_BACK, ToStencilOp(back.fail_op),
          ToStencilOp(back.depth_fail_op), ToStencilOp(back.pass_op));
  GL_CALL(StencilMaskSeparate, GL_BACK, back.stencil_write_mask);

  enable_stencil_test_ = enable;
  stencil_state_ = state;
  stencil_reference_ = ref;
}

void GPURenderPassGL::SetBlendFunc(GPUBlendFactor src, GPUBlendFactor dst) {
  bool disable = src == GPUBlendFactor::kOne && dst == GPUBlendFactor::kZero;
  if (disable != disable_blend_) {
    if (disable) {
      // Adreno 5xx, 620, and 640 drivers may keep using Src1 factors after
      // GL_BLEND is disabled. Reset them first so an opaque draw does not
      // accidentally reuse a previous dual-source blend state.
      if (IsDualSourceBlendFactor(blend_src_) ||
          IsDualSourceBlendFactor(blend_dst_)) {
        GL_CALL(BlendFunc, GL_ONE, GL_ZERO);
        blend_src_ = GPUBlendFactor::kOne;
        blend_dst_ = GPUBlendFactor::kZero;
      }
      GL_CALL(Disable, GL_BLEND);
    } else {
      GL_CALL(Enable, GL_BLEND);
    }
    disable_blend_ = disable;
  }

  if (disable_blend_) {
    return;
  }

  if (src == blend_src_ && dst == blend_dst_) {
    return;
  }

  GL_CALL(BlendFunc, ToBlendFactor(src), ToBlendFactor(dst));

  blend_src_ = src;
  blend_dst_ = dst;
}

void GPURenderPassGL::SetBlendEquation(uint32_t eq) {
  if (eq == blend_equation_) {
    return;
  }
  blend_equation_ = eq;

  auto* gl = GLInterface::GlobalInterface();
  // The GL_KHR_blend_equation_advanced spec requires the advanced equations
  // (GL_MULTIPLY_KHR ...) to be set through glBlendEquation.
  // glBlendEquationSeparate rejects them with GL_INVALID_ENUM (0x500): its base
  // spec only accepts the five basic equations
  // (ADD/SUBTRACT/REVERSE_SUBTRACT/MIN/MAX). Under an advanced equation the
  // spec composites alpha as source-over and ignores the blend factors, so a
  // single glBlendEquation call covers both channels and matches the shader.
  // For the plain GL_FUNC_ADD case it is equivalent to the previous
  // separate(FUNC_ADD, FUNC_ADD).
  if (gl->fBlendEquation) {
    gl->fBlendEquation(eq);
  }
}

void GPURenderPassGL::BindBuffer(uint32_t target, uint32_t buffer) {
  auto it = bound_buffer_.find(target);

  if (it != bound_buffer_.end() && it->second == buffer) {
    return;
  }

  GL_CALL(BindBuffer, target, buffer);

  bound_buffer_.insert_or_assign(target, buffer);
}

void GPURenderPassGL::SetDepthState(bool enable, bool writable,
                                    GPUCompareFunction func) {
  if (!enable) {
    GL_CALL(Disable, GL_DEPTH_TEST);
    return;
  }

  GL_CALL(Enable, GL_DEPTH_TEST);

  GL_CALL(DepthMask, writable);

  GL_CALL(DepthFunc, ToCompareFunction(func));
}

void GPURenderPassGL::BlitFramebuffer(uint32_t src_fbo, uint32_t dst_fbo,
                                      const Rect& src_rect,
                                      const Rect& dst_rect,
                                      uint32_t target_width,
                                      uint32_t target_height) {
  GL_CALL(BindFramebuffer, GL_READ_FRAMEBUFFER, src_fbo);
  GL_CALL(BindFramebuffer, GL_DRAW_FRAMEBUFFER, dst_fbo);
  GL_CALL(BlitFramebuffer, 0, 0, target_width, target_height, 0, 0,
          target_width, target_height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

GLMSAAResolveRenderPass::GLMSAAResolveRenderPass(
    const skity::GPURenderPassDescriptor& desc, uint32_t target_fbo,
    uint32_t resolve_fbo, GPUDeviceGL* device)
    : GPURenderPassGL(desc, target_fbo, device), resolve_fbo_(resolve_fbo) {}

void GLMSAAResolveRenderPass::EncodeCommands(
    std::optional<GPUViewport> viewport,
    std::optional<GPUScissorRect> scissor) {
  GPURenderPassGL::EncodeCommands(viewport, scissor);

  auto target_width = GetDescriptor().GetTargetWidth();
  auto target_height = GetDescriptor().GetTargetHeight();
  auto src_rect = Rect::MakeLTRB(0, 0, target_width, target_height);
  auto dst_rect = src_rect;
  BlitFramebuffer(target_fbo_, resolve_fbo_, src_rect, dst_rect, target_width,
                  target_height);
  GL_CALL(BindFramebuffer, GL_FRAMEBUFFER, 0);
}

}  // namespace skity
