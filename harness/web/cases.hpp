// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef HARNESS_WEB_CASES_HPP
#define HARNESS_WEB_CASES_HPP

#include <cstdint>
#include <memory>
#include <skity/gpu/gpu_context_web.hpp>
#include <skity/graphic/color_space.hpp>
#include <skity/render/canvas.hpp>

namespace skity {
namespace web_harness {

/**
 * A smoke test case. Canvas cases use the public API without text, image
 * files or codecs. GPU cases draw directly into the same readback target.
 *
 * Draw logic is extracted from the corresponding test/golden cases; keep the
 * golden case names to make tracing back easy.
 */
struct GeometryCase {
  const char* name;
  uint32_t width;
  uint32_t height;
  void (*render)(Canvas* canvas);
  /**
   * Color space the case's surface is created in: the render target's
   * encoding and the working space of every draw. The default (null,
   * undeclared) keeps the sRGB behavior.
   */
  std::shared_ptr<const ColorSpace> target_space;

  // Optional GPU-level test. Returns an error message or nullptr on success.
  const char* (*render_gpu)(GPUContext*, WGPUTexture) = nullptr;
};

const char* DrawStorageBuffer(GPUContext* context, WGPUTexture target);

/** Table of the smoke test cases, terminated implicitly by GetCaseCount(). */
const GeometryCase* GetGeometryCases();

uint32_t GetCaseCount();

}  // namespace web_harness
}  // namespace skity

#endif  // HARNESS_WEB_CASES_HPP
