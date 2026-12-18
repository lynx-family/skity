// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// Keep this switch in skity. Putting it in skity_sw_accel would give tests
// and benchmarks that link the kernel objects their own copy of the state.

#include <atomic>

#include "src/render/sw/accel/sw_accel.hpp"

namespace skity {
namespace sw_accel {

namespace {
std::atomic<bool> g_runtime_enabled{true};
}  // namespace

void SetEnabled(bool enabled) {
  g_runtime_enabled.store(enabled, std::memory_order_relaxed);
}

bool IsEnabled() { return g_runtime_enabled.load(std::memory_order_relaxed); }

}  // namespace sw_accel
}  // namespace skity
