// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/codec/webp/webp_decoder.hpp"

#include <cstring>
#include <skity/io/pixmap.hpp>

#include "src/codec/core_bridge.hpp"

namespace skity {

namespace {

using WebPAnimDecoderPTR =
    std::unique_ptr<WebPAnimDecoder, decltype(&WebPAnimDecoderDelete)>;

WebPAnimDecoderPTR CreateAnimDecoder(const Data* data) {
  if (data == nullptr) {
    return {nullptr, WebPAnimDecoderDelete};
  }

  WebPAnimDecoderOptions options;
  if (!WebPAnimDecoderOptionsInit(&options)) {
    return {nullptr, WebPAnimDecoderDelete};
  }

  options.color_mode = MODE_RGBA;

  WebPData webp_data{data->Bytes(), data->Size()};
  return {WebPAnimDecoderNew(&webp_data, &options), WebPAnimDecoderDelete};
}

std::shared_ptr<Pixmap> CopyDecodedFrame(const uint8_t* frame,
                                         std::shared_ptr<Pixmap> pixmap,
                                         int32_t width, int32_t height) {
  const auto row_bytes = static_cast<size_t>(width) * 4;
  if (!pixmap || pixmap->Width() != width || pixmap->Height() != height ||
      pixmap->GetColorType() != ColorType::kRGBA ||
      pixmap->RowBytes() < row_bytes) {
    pixmap = core_bridge::MakePixmapAlloc(
        static_cast<uint32_t>(width), static_cast<uint32_t>(height),
        AlphaType::kUnpremul_AlphaType, ColorType::kRGBA);
  } else {
    core_bridge::SetPixmapColorInfo(
        pixmap.get(), AlphaType::kUnpremul_AlphaType, ColorType::kRGBA);
  }

  if (!pixmap || !pixmap->Addr()) {
    return nullptr;
  }

  if (pixmap->RowBytes() == row_bytes) {
    std::memcpy(core_bridge::PixmapWritableAddr8(pixmap.get(), 0, 0), frame,
                row_bytes * height);
  } else {
    for (int32_t y = 0; y < height; ++y) {
      std::memcpy(core_bridge::PixmapWritableAddr8(pixmap.get(), 0, y),
                  frame + static_cast<size_t>(y) * row_bytes, row_bytes);
    }
  }
  return pixmap;
}

}  // namespace

WebpDecoder::WebpDecoder(WebPDemuxerPTR demuxer, std::shared_ptr<Data> data)
    : demuxer_(std::move(demuxer)), data_(std::move(data)) {
  frame_width_ = WebPDemuxGetI(demuxer_.get(), WEBP_FF_CANVAS_WIDTH);
  frame_height_ = WebPDemuxGetI(demuxer_.get(), WEBP_FF_CANVAS_HEIGHT);
  frame_count_ = WebPDemuxGetI(demuxer_.get(), WEBP_FF_FRAME_COUNT);

  // A legal animation may hold a single ANMF frame; frame_count alone cannot
  // distinguish it from a static WebP. The VP8X animation flag can.
  is_animation_ = (WebPDemuxGetI(demuxer_.get(), WEBP_FF_FORMAT_FLAGS) &
                   ANIMATION_FLAG) != 0;

  // query all frame info

  for (int32_t i = 0; i < frame_count_; i++) {
    WebPIterator iter;

    WebPDIteratorPTR auto_iter(&iter);

    if (!WebPDemuxGetFrame(demuxer_.get(), i + 1, &iter)) {
      return;
    }

    if (!iter.complete) {
      return;
    }

    frames_.emplace_back(i, iter);

    SetAlphaAndRequiredFrame(&frames_.back());
  }
}

int32_t WebpDecoder::GetWidth() const { return frame_width_; }

int32_t WebpDecoder::GetHeight() const { return frame_height_; }

int32_t WebpDecoder::GetFrameCount() const { return frame_count_; }

const CodecFrame* WebpDecoder::GetFrameInfo(int32_t frame_id) const {
  if (frame_id < 0 || frame_id >= frame_count_) {
    return nullptr;
  }

  return &frames_[frame_id];
}

std::shared_ptr<Pixmap> WebpDecoder::DecodeFrame(
    const CodecFrame* frame, std::shared_ptr<Pixmap> prev_pixmap) {
  if (!frame) {
    return nullptr;
  }

  auto index = frame->GetFrameID();
  if (index < 0 || index >= frame_count_) {
    return nullptr;
  }

  int timestamp = 0;
  if (frame_count_ == 1) {
    auto decoder = CreateAnimDecoder(data_.get());
    uint8_t* decoded_frame = nullptr;
    if (!decoder ||
        !WebPAnimDecoderGetNext(decoder.get(), &decoded_frame, &timestamp)) {
      return nullptr;
    }
    return CopyDecodedFrame(decoded_frame, std::move(prev_pixmap), frame_width_,
                            frame_height_);
  }

  std::lock_guard<std::mutex> lock(animation_mutex_);
  if (!anim_decoder_) {
    anim_decoder_ = CreateAnimDecoder(data_.get());
    if (!anim_decoder_) {
      return nullptr;
    }
  } else if (index < decoded_frame_index_) {
    // A backward seek or a new animation loop starts at the first frame.
    WebPAnimDecoderReset(anim_decoder_.get());
    decoded_frame_index_ = -1;
    decoded_frame_ = nullptr;
  }

  // Let libwebp apply blending and disposal for every intervening frame.
  // A request for the current frame can copy the canvas without decoding.
  while (decoded_frame_index_ < index) {
    if (!WebPAnimDecoderGetNext(anim_decoder_.get(), &decoded_frame_,
                                &timestamp)) {
      anim_decoder_.reset();
      decoded_frame_index_ = -1;
      decoded_frame_ = nullptr;
      return nullptr;
    }
    ++decoded_frame_index_;
  }

  return CopyDecodedFrame(decoded_frame_, std::move(prev_pixmap), frame_width_,
                          frame_height_);
}

std::shared_ptr<Pixmap> WebpDecoder::DecodeFirstFrameScaled(
    int32_t target_width, int32_t target_height) {
  // Animated files — including single-frame ones — must not take this path:
  // the fragment covers the frame rect only, so decoding it scaled to the
  // canvas-derived target would drop the offset, background and blend
  // semantics. Fall back to the anim-decoder canvas path.
  if (frame_count_ != 1 || is_animation_ || target_width <= 0 ||
      target_height <= 0) {
    return nullptr;
  }

  WebPIterator iter;
  WebPDIteratorPTR auto_iter(&iter);

  if (!WebPDemuxGetFrame(demuxer_.get(), 1, &iter) || !iter.complete) {
    return nullptr;
  }

  // libwebp's rescaler decodes straight to the requested size — any ratio,
  // no second pass. MODE_RGBA output is unpremultiplied, matching the
  // module's canonical pixmap.
  WebPDecoderConfig config;
  if (!WebPInitDecoderConfig(&config)) {
    return nullptr;
  }

  config.output.colorspace = MODE_RGBA;
  config.options.use_scaling = 1;
  config.options.scaled_width = target_width;
  config.options.scaled_height = target_height;

  if (WebPDecode(iter.fragment.bytes, iter.fragment.size, &config) !=
      VP8_STATUS_OK) {
    WebPFreeDecBuffer(&config.output);
    return nullptr;
  }

  auto pixmap = core_bridge::MakePixmapAlloc(
      static_cast<uint32_t>(config.output.width),
      static_cast<uint32_t>(config.output.height),
      AlphaType::kUnpremul_AlphaType, ColorType::kRGBA);

  // Stride is width * 4 for an internal RGBA buffer, but copy row by row to
  // stay independent of that assumption.
  const uint8_t* rgba = config.output.u.RGBA.rgba;
  int stride = config.output.u.RGBA.stride;
  for (int i = 0; i < config.output.height; i++) {
    std::memcpy(core_bridge::PixmapWritableAddr8(pixmap.get(), 0, i),
                rgba + static_cast<size_t>(i) * stride,
                static_cast<size_t>(config.output.width) * 4);
  }

  WebPFreeDecBuffer(&config.output);

  return pixmap;
}

}  // namespace skity
