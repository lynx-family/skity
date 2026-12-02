// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cstdlib>
#include <new>
#include <skity/recorder/display_list.hpp>
#include <skity/recorder/display_list_storage_pool.hpp>

namespace skity {

// The free-list link fits in the now-unused op storage, so recycling from a
// display list destructor does not need an allocation.
struct DisplayListStoragePool::IdleBlock {
  IdleBlock* next;
  size_t capacity;
};

DisplayListStoragePool::DisplayListStoragePool(size_t max_count,
                                               size_t max_bytes)
    : max_count_(max_count), max_bytes_(max_bytes) {}

DisplayListStoragePool::~DisplayListStoragePool() {
  while (head_) {
    IdleBlock* block = head_;
    head_ = block->next;
    std::free(block);
  }
}

size_t DisplayListStoragePool::Acquire(DisplayListStorage& storage) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!head_) {
    return 0;
  }
  IdleBlock* block = head_;
  const size_t capacity = block->capacity;
  head_ = block->next;
  --idle_count_;
  idle_bytes_ -= capacity;
  block->~IdleBlock();
  storage.ptr_.reset(reinterpret_cast<uint8_t*>(block));
  return capacity;
}

void DisplayListStoragePool::Recycle(DisplayListStorage& storage,
                                     size_t capacity) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (idle_count_ == max_count_ || capacity > max_bytes_ - idle_bytes_ ||
      capacity < sizeof(IdleBlock)) {
    return;
  }
  head_ = new (storage.ptr_.release()) IdleBlock{head_, capacity};
  ++idle_count_;
  idle_bytes_ += capacity;
}

}  // namespace skity
