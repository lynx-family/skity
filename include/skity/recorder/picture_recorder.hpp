// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef INCLUDE_SKITY_RECORDER_PICTURE_RECORDER_HPP
#define INCLUDE_SKITY_RECORDER_PICTURE_RECORDER_HPP

#include <memory>
#include <skity/macros.hpp>
#include <skity/recorder/display_list.hpp>
#include <skity/recorder/display_list_storage_pool.hpp>
#include <skity/recorder/recording_canvas.hpp>

namespace skity {

class RecordingCanvas;
struct DisplayListBuilder;

struct SKITY_API DisplayListBuildOptions {
  bool build_rtree = false;
};

class SKITY_API PictureRecorder {
 public:
  PictureRecorder();
  // The recorder shares ownership of the pool. Finished lists can outlive it.
  // A null pool uses the default allocation strategy.
  explicit PictureRecorder(std::shared_ptr<DisplayListStoragePool> pool);
  ~PictureRecorder();

  RecordingCanvas* GetRecordingCanvas();
  bool Empty();
  void BeginRecording();
  void BeginRecording(const Rect& bounds);
  void BeginRecording(const Rect& bounds,
                      const DisplayListBuildOptions& options);
  std::unique_ptr<DisplayList> FinishRecording();

 private:
  struct RecordingState;
  std::unique_ptr<DisplayListBuilder> dp_builder_;
  std::unique_ptr<RecordingState> state_;
};

}  // namespace skity

#endif  // INCLUDE_SKITY_RECORDER_PICTURE_RECORDER_HPP
