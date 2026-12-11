// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/layer/hw_sub_layer.hpp"

#include "src/gpu/gpu_context_impl.hpp"
#include "src/logging.hpp"
#include "src/render/hw/draw/fragment/wgsl_texture_fragment.hpp"
#include "src/render/hw/draw/hw_dynamic_path_draw.hpp"
#include "src/render/hw/hw_render_pass_builder.hpp"

namespace skity {

void HWSubLayer::SetContentBounds(const Rect& bounds) {
  content_bounds_ = bounds;
  AddRectClip(bounds, Matrix{});
}

HWDrawState HWSubLayer::PrepareLayer(HWDrawContext* context,
                                     const SamplingOptions& sampling) {
  InitTexture(context->gpuContext, context->pool);

  // If either the color attachment or the layer back texture cannot be created
  // (e.g. GPU texture allocation failure), there is nothing meaningful to
  // render, so discard this layer entirely.
  if (!color_texture_ || !layer_back_draw_texture_) {
    LOGE(
        "HWSubLayer::OnPrepare: failed to allocate layer texture ({}, {}), "
        "discarding layer",
        GetWidth(), GetHeight());
    return HWDrawState::kDrawStateError;
  }

  // prepare layer back draw
  {
    auto texture_bounds = GetLayerBackDrawBounds();
    auto draw_bounds = texture_bounds;
    Path path;
    path.AddRect(draw_bounds);

    Paint paint;
    paint.SetBlendMode(GetBlendPlan().blend_mode);
    paint.SetAlphaF(alpha_);
    paint.SetStyle(Paint::kFill_Style);
    paint.SetShader(CreateDrawLayerShader(context->gpuContext,
                                          layer_back_draw_texture_,
                                          texture_bounds, sampling));

    layer_back_draw_ = context->arena_allocator->Make<HWDynamicPathDraw>(
        GetTransform(), std::move(path), std::move(paint), false, false);
  }

  layer_back_draw_->SetClipDepth(GetClipDepth());
  layer_back_draw_->SetSampleCount(GetSampleCount());
  layer_back_draw_->SetColorFormat(GetColorFormat());
  layer_back_draw_->SetColorSpace(GetColorSpace());
  layer_back_draw_->SetScissorBox(GetScissorBox());

  layer_back_draw_->SetBlendPlan(GetBlendPlan());

  auto state = layer_back_draw_->Prepare(context);

  // need to prepare self before all children
  // so can make sure self layer texture is not used by children layer
  state |= HWLayer::OnPrepare(context);

  PrepareRenderPassDesc(context);

  return state;
}

void HWSubLayer::OnGenerateCommand(HWDrawContext* context, HWDrawState state) {
  if (!color_texture_ || !layer_back_draw_texture_) {
    return;
  }

  HWLayer::OnGenerateCommand(context, state);

  layer_back_draw_->GenerateCommand(context, state);
}

void HWSubLayer::Draw(GPURenderPass* render_pass, GPUCommandBuffer* cmd) {
  if (!color_texture_ || !layer_back_draw_texture_) {
    return;
  }

  HWLayer::Draw(render_pass, cmd);
}

std::shared_ptr<GPURenderPass> HWSubLayer::OnBeginRenderPass(
    GPUCommandBuffer* cmd, bool force_load) {
  if (force_load && GetSampleCount() == 1) {
    render_pass_desc_.color_attachment.load_op = GPULoadOp::kLoad;
  }
  return cmd->BeginRenderPass(render_pass_desc_);
}

bool HWSubLayer::OnCopyToDstTexture(GPUCommandBuffer* cmd,
                                    std::shared_ptr<GPUTexture> dst_texture,
                                    GPURegion copy_region) const {
  return CopyRegionToDstTexture(cmd, layer_back_draw_texture_,
                                std::move(dst_texture), copy_region);
}

void HWSubLayer::OnPostDraw(GPURenderPass* render_pass, GPUCommandBuffer* cmd) {
  layer_back_draw_->Draw(render_pass, cmd);
}

void HWSubLayer::InitTexture(GPUContextImpl* gpu_context,
                             HWRenderTargetCache::Pool* pool) {
  if (color_texture_ && layer_back_draw_texture_) {
    return;
  }

  auto render_target = gpu_context->GetRenderTargetCache()->ObtainResource(
      GetColorTextureDesc(), pool);
  color_texture_ = render_target->GetValue();
  layer_back_draw_texture_ = color_texture_;
}

void HWSubLayer::PrepareRenderPassDesc(HWDrawContext* context) {
  HWRenderPassBuilder builder(context, color_texture_);

  builder.SetSampleCount(GetSampleCount())
      .SetDrawState(GetLayerDrawState())
      .Build(render_pass_desc_);

  render_pass_desc_.label = "HWSubLayer";
}

}  // namespace skity
