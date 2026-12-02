// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <skity/recorder/picture_recorder.hpp>
#include <utility>

#include "src/recorder/display_list_builder.hpp"

namespace skity {

struct PictureRecorder::RecordingState {
  explicit RecordingState(std::shared_ptr<DisplayListStoragePool> pool)
      : pool(std::move(pool)) {}
  RecordingCanvas canvas;
  std::shared_ptr<DisplayListStoragePool> pool;
};

PictureRecorder::PictureRecorder() : PictureRecorder(nullptr) {}
PictureRecorder::PictureRecorder(std::shared_ptr<DisplayListStoragePool> pool)
    : state_(std::make_unique<RecordingState>(std::move(pool))) {}
PictureRecorder::~PictureRecorder() = default;

void PictureRecorder::BeginRecording() {
  return BeginRecording(DisplayListBuilder::kMaxCullRect,
                        DisplayListBuildOptions{});
}

void PictureRecorder::BeginRecording(const Rect& bounds) {
  return BeginRecording(bounds, DisplayListBuildOptions{});
}

void PictureRecorder::BeginRecording(const Rect& bounds,
                                     const DisplayListBuildOptions& options) {
  dp_builder_ =
      std::make_unique<DisplayListBuilder>(bounds, options, state_->pool);
  state_->canvas.BindDisplayListBuilder(dp_builder_.get());
}

RecordingCanvas* PictureRecorder::GetRecordingCanvas() {
  return &state_->canvas;
}

std::unique_ptr<DisplayList> PictureRecorder::FinishRecording() {
  while (!dp_builder_->save_op_stack_.empty()) {
    const int32_t save_offset = dp_builder_->save_op_stack_.back();
    dp_builder_->save_op_stack_.pop_back();
    dp_builder_->SetSaveRestoreOffset(save_offset,
                                      static_cast<int32_t>(dp_builder_->used_));
  }
  std::unique_ptr<DisplayList> dl = dp_builder_->GetDisplayList();
  dp_builder_.reset(nullptr);
  return dl;
}

bool PictureRecorder::Empty() { return dp_builder_->used_ == 0; }

}  // namespace skity
