// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_SW_SW_FILTER_CONTEXT_HPP
#define SRC_RENDER_SW_SW_FILTER_CONTEXT_HPP

#include <cstdint>

namespace skity {

// The settings of the software canvas a filter runs for: what the filter may
// use while it works on the layer. The canvas fills it in when it hands the
// layer over; a filter that opens a canvas of its own for an inner filter
// gives that canvas the same settings. The defaults grant nothing.
struct SWFilterContext {
  // Whether the SIMD accelerator may be used.
  bool accel_enabled = false;

  // Threads the filter may split its work over, never less than 1.
  uint32_t thread_count = 1;
};

}  // namespace skity

#endif  // SRC_RENDER_SW_SW_FILTER_CONTEXT_HPP
