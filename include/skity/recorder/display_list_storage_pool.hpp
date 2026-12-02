// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef INCLUDE_SKITY_RECORDER_DISPLAY_LIST_STORAGE_POOL_HPP
#define INCLUDE_SKITY_RECORDER_DISPLAY_LIST_STORAGE_POOL_HPP

#include <cstddef>
#include <mutex>
#include <skity/macros.hpp>

namespace skity {

class DisplayListStorage;

// Reuses contiguous recording buffers across PictureRecorders sharing this
// pool. Buffers are acquired on first write and returned after op destruction,
// which may happen on a different thread.
class SKITY_API DisplayListStoragePool {
 public:
  // Starts empty. The limits bound the number of idle buffers and the sum of
  // their allocated capacities in bytes. Either limit may be zero to disable
  // retention. Active recordings can grow on demand.
  DisplayListStoragePool(size_t max_count, size_t max_bytes);
  ~DisplayListStoragePool();

  DisplayListStoragePool(const DisplayListStoragePool&) = delete;
  DisplayListStoragePool& operator=(const DisplayListStoragePool&) = delete;

 private:
  friend class DisplayList;
  friend struct DisplayListBuilder;
  struct IdleBlock;

  size_t Acquire(DisplayListStorage& storage);
  void Recycle(DisplayListStorage& storage, size_t capacity);

  const size_t max_count_;
  const size_t max_bytes_;
  std::mutex mutex_;
  IdleBlock* head_ = nullptr;
  size_t idle_count_ = 0;
  size_t idle_bytes_ = 0;
};

}  // namespace skity

#endif  // INCLUDE_SKITY_RECORDER_DISPLAY_LIST_STORAGE_POOL_HPP
