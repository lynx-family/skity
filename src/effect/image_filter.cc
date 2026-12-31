/*
 * Copyright 2012 The Android Open Source Project
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <skity/effect/mask_filter.hpp>
#include <skity/geometry/matrix.hpp>
#include <skity/graphic/bitmap.hpp>
#include <skity/graphic/paint.hpp>
#include <skity/graphic/path.hpp>
#include <skity/graphic/tile_mode.hpp>
#include <skity/render/canvas.hpp>

#include "src/effect/color_filter_base.hpp"
#include "src/effect/image_filter_base.hpp"

#if defined(SKITY_CPU)
#include <cstring>

#include "src/base/fixed_types.hpp"
#include "src/graphic/color_priv.hpp"
#include "src/render/sw/sw_stack_blur.hpp"

#ifdef SKITY_SW_ACCEL
#include "src/render/sw/accel/sw_accel.hpp"
#endif
#endif

namespace skity {

// static
Rect ImageFilterBase::ApproximateFilteredBounds(const Rect& src, float radius_x,
                                                float radius_y) {
  float l = std::floor(src.Left() - radius_x);
  float t = std::floor(src.Top() - radius_y);
  float r = std::ceil(src.Right() + radius_x);
  float b = std::ceil(src.Bottom() + radius_y);

  return Rect::MakeLTRB(l, t, r, b);
}

std::shared_ptr<ImageFilter> ImageFilters::Blur(float sigma_x, float sigma_y) {
  // Only a negative sigma is invalid; sigma == 0 is legal and means no blur on
  // that axis (the filter degenerates to a pass-through).
  if (sigma_x < 0.f || sigma_y < 0.f) {
    return nullptr;
  }
  return std::make_shared<BlurImageFilter>(sigma_x, sigma_y);
}

std::shared_ptr<ImageFilter> ImageFilters::DropShadow(
    float dx, float dy, float sigma_x, float sigma_y, Color color,
    std::shared_ptr<ImageFilter> input, const Rect& crop_rect) {
  // sigma == 0 only skips the blur pass; offset, tinting and the final
  // composite must still run, so it must not be rejected here.
  if (sigma_x < 0.f || sigma_y < 0.f) {
    return nullptr;
  }
  return std::make_shared<DropShadowImageFilter>(dx, dy, sigma_x, sigma_y,
                                                 color, input, crop_rect);
}

std::shared_ptr<ImageFilter> ImageFilters::DropShadow(
    float dx, float dy, float sigma_x, float sigma_y, Color4f color,
    std::shared_ptr<ImageFilter> input, const DropShadowOptions& options) {
  if (sigma_x < 0.f || sigma_y < 0.f) {
    return nullptr;
  }
  return std::make_shared<DropShadowImageFilter>(dx, dy, sigma_x, sigma_y,
                                                 color, options.color_space,
                                                 input, options.crop_rect);
}

DropShadowImageFilter::DropShadowImageFilter(float dx, float dy, float sigma_x,
                                             float sigma_y, Color color,
                                             std::shared_ptr<ImageFilter> input,
                                             const Rect& crop_rect)
    : DropShadowImageFilter(dx, dy, sigma_x, sigma_y, Color4fFromColor(color),
                            nullptr, std::move(input), crop_rect) {}

DropShadowImageFilter::DropShadowImageFilter(
    float dx, float dy, float sigma_x, float sigma_y, Color4f color,
    std::shared_ptr<const ColorSpace> color_space,
    std::shared_ptr<ImageFilter> input, const Rect& crop_rect)
    : ImageFilterBase({input.get()}),
      dx_(dx),
      dy_(dy),
      sigma_x_(sigma_x),
      sigma_y_(sigma_y),
      color_(color),
      color_space_(std::move(color_space)),
      crop_rect_(crop_rect) {}

std::shared_ptr<ImageFilter> ImageFilters::Dilate(float radius_x,
                                                  float radius_y) {
  if (radius_x < 0 || radius_y < 0) {
    return nullptr;
  }
  return std::make_shared<MorphologyImageFilter>(ImageFilterType::kDilate,
                                                 radius_x, radius_y);
}

std::shared_ptr<ImageFilter> ImageFilters::Erode(float radius_x,
                                                 float radius_y) {
  if (radius_x < 0 || radius_y < 0) {
    return nullptr;
  }
  return std::make_shared<MorphologyImageFilter>(ImageFilterType::kErode,
                                                 radius_x, radius_y);
}

std::shared_ptr<ImageFilter> ImageFilters::MatrixTransform(
    const Matrix& matrix) {
  return std::make_shared<MatrixImageFilter>(matrix);
}

std::shared_ptr<ImageFilter> ImageFilters::ColorFilter(
    std::shared_ptr<class ColorFilter> color_filter) {
  return std::make_shared<ColorFilterImageFilter>(color_filter);
}

std::shared_ptr<ImageFilter> ImageFilters::Compose(
    std::shared_ptr<ImageFilter> outer, std::shared_ptr<ImageFilter> inner) {
  return std::make_shared<ComposeImageFilter>(outer, inner);
}

std::shared_ptr<ImageFilter> ImageFilters::LocalMatrix(
    std::shared_ptr<ImageFilter> image_filter, const Matrix& local_matrix) {
  if (!image_filter) {
    return nullptr;
  }

  if (local_matrix.IsIdentity()) {
    return image_filter;
  }

  ImageFilterBase* image_filter_base =
      static_cast<ImageFilterBase*>(image_filter.get());
  switch (image_filter_base->GetType()) {
    case ImageFilterType::kIdentity:
      return image_filter;
    case ImageFilterType::kBlur: {
      if (local_matrix.OnlyScaleAndTranslate()) {
        BlurImageFilter* blur_image_filter =
            static_cast<BlurImageFilter*>(image_filter_base);
        float sigma_x =
            std::abs(local_matrix.GetScaleX()) * blur_image_filter->GetSigmaX();
        float sigma_y =
            std::abs(local_matrix.GetScaleY()) * blur_image_filter->GetSigmaY();
        return ImageFilters::Blur(sigma_x, sigma_y);
      }
      return nullptr;
    }
    case ImageFilterType::kDropShadow: {
      if (local_matrix.OnlyScaleAndTranslate()) {
        DropShadowImageFilter* drop_shadow_image_filter =
            static_cast<DropShadowImageFilter*>(image_filter_base);
        float scale_x = local_matrix.GetScaleX();
        float scale_y = local_matrix.GetScaleY();
        float dx = scale_x * drop_shadow_image_filter->GetOffsetX();
        float dy = scale_y * drop_shadow_image_filter->GetOffsetY();
        float sigma_x =
            std::abs(scale_x) * drop_shadow_image_filter->GetSigmaX();
        float sigma_y =
            std::abs(scale_y) * drop_shadow_image_filter->GetSigmaY();
        return ImageFilters::DropShadow(
            dx, dy, sigma_x, sigma_y, drop_shadow_image_filter->GetColor4f(),
            nullptr,
            DropShadowOptions{drop_shadow_image_filter->GetColorSpace()});
      }
      return nullptr;
    }
    case ImageFilterType::kColorFilter:
      return image_filter;
    case ImageFilterType::kMatix: {
      MatrixImageFilter* matrix_image_filter =
          static_cast<MatrixImageFilter*>(image_filter_base);
      Matrix inv_local_matrx;
      if (local_matrix.Invert(&inv_local_matrx)) {
        Matrix matrix =
            local_matrix * matrix_image_filter->GetMatrix() * inv_local_matrx;
        return ImageFilters::MatrixTransform(matrix);
      }
      return nullptr;
    }
    case ImageFilterType::kCompose: {
      ComposeImageFilter* compose_image_filter =
          static_cast<ComposeImageFilter*>(image_filter_base);
      if (!compose_image_filter->GetInner()) {
        return ImageFilters::LocalMatrix(compose_image_filter->GetOuter(),
                                         local_matrix);
      }
      if (!compose_image_filter->GetOuter()) {
        return ImageFilters::LocalMatrix(compose_image_filter->GetInner(),
                                         local_matrix);
      }

      auto outer = ImageFilters::LocalMatrix(compose_image_filter->GetOuter(),
                                             local_matrix);
      auto inner = ImageFilters::LocalMatrix(compose_image_filter->GetInner(),
                                             local_matrix);

      if (outer && inner) {
        return ImageFilters::Compose(outer, inner);
      }
      return nullptr;
    }
    case ImageFilterType::kDilate:
    case ImageFilterType::kErode:
      return nullptr;
  }
  return nullptr;
}

#if defined(SKITY_CPU)

bool ImageFilterBase::InheritColorSpace(Bitmap& bitmap, const Bitmap& source) {
  return bitmap.GetPixmap()->SetColorInfo(bitmap.GetAlphaType(),
                                          bitmap.GetColorType(),
                                          source.GetPixmap()->GetColorSpace());
}

// static
void ImageFilterBase::BlurBitmapToCanvas(Canvas* canvas, Bitmap& bitmap,
                                         const Rect& filter_bounds,
                                         const Paint& paint, float radius_x,
                                         float radius_y,
                                         const SWFilterContext& ctx) {
  Bitmap filtered_bitmap(bitmap.Width(), bitmap.Height(), kPremul_AlphaType);
  if (!InheritColorSpace(filtered_bitmap, bitmap)) {
    return;
  }
  SWStackBlur(&bitmap, &filtered_bitmap, std::round(radius_x),
              std::round(radius_y))
      .Blur(ctx);
  canvas->DrawImage(Image::MakeImage(filtered_bitmap.GetPixmap()),
                    filter_bounds, &paint);
}

void ImageFilterBase::FlattenToBuffer(WriteBuffer& buffer) const {
  buffer.WriteInt32(static_cast<int32_t>(inputs_.size()));

  for (size_t i = 0; i < inputs_.size(); ++i) {
    auto input = inputs_[i];
    buffer.WriteBool(input != nullptr);

    if (input != nullptr) {
      buffer.WriteFlattenable(input);
    }
  }
}

void MatrixImageFilter::OnFilter(Canvas* canvas, Bitmap& bitmap,
                                 const Rect& bounds, const Paint& paint,
                                 const SWFilterContext&) const {
  const auto previous_matrix = canvas->GetTotalMatrix();
  canvas->Concat(matrix_);
  canvas->DrawImage(Image::MakeImage(bitmap.GetPixmap()), bounds, &paint);
  canvas->SetMatrix(previous_matrix);
}

void ColorFilterImageFilter::OnFilter(Canvas* canvas, Bitmap& bitmap,
                                      const Rect& bounds, const Paint& paint,
                                      const SWFilterContext&) const {
  Paint result = paint;
  result.SetColorFilter(
      ColorFilters::Compose(paint.GetColorFilter(), color_filter_));
  canvas->DrawImage(Image::MakeImage(bitmap.GetPixmap()), bounds, &result);
}

void ComposeImageFilter::OnFilter(Canvas* canvas, Bitmap& bitmap,
                                  const Rect& bounds, const Paint& paint,
                                  const SWFilterContext& ctx) const {
  auto image = Image::MakeImage(bitmap.GetPixmap());
  Paint result = paint;
  if (!inner_ || !outer_) {
    result.SetImageFilter(inner_ ? inner_ : outer_);
    canvas->DrawImage(image, bounds, &result);
    return;
  }

  Rect intermediate_bounds = inner_->ComputeFastBounds(bounds);
  intermediate_bounds.RoundOut();
  Bitmap intermediate(float_saturate2int(intermediate_bounds.Width()),
                      float_saturate2int(intermediate_bounds.Height()),
                      kPremul_AlphaType);
  if (!InheritColorSpace(intermediate, bitmap)) {
    return;
  }
  // The inner filter runs on this canvas: it hands the settings on.
  auto surface = Canvas::MakeSoftwareCanvas(
      &intermediate,
      SoftwareCanvasOptions{ctx.accel_enabled, ctx.thread_count});
  surface->Translate(-intermediate_bounds.Left(), -intermediate_bounds.Top());
  Paint input;
  input.SetImageFilter(inner_);
  surface->DrawImage(image, bounds, &input);

  result.SetImageFilter(outer_);
  canvas->DrawImage(Image::MakeImage(intermediate.GetPixmap()),
                    intermediate_bounds, &result);
}

void BlurImageFilter::OnFilter(Canvas* canvas, Bitmap& bitmap,
                               const Rect& filter_bounds, const Paint& paint,
                               const SWFilterContext& ctx) const {
  BlurBitmapToCanvas(canvas, bitmap, filter_bounds, paint,
                     ConvertSigmaToStackBlurRadius(sigma_x_),
                     ConvertSigmaToStackBlurRadius(sigma_y_), ctx);
}

std::string_view BlurImageFilter::ProcName() const {
  return "SkBlurImageFilter";
}

void BlurImageFilter::FlattenToBuffer(WriteBuffer& buffer) const {
  ImageFilterBase::FlattenToBuffer(buffer);

  buffer.WriteFloat(sigma_x_);
  buffer.WriteFloat(sigma_y_);

  // pass default value
  buffer.WriteInt32(static_cast<int32_t>(TileMode::kDecal));
}

void DropShadowImageFilter::OnFilter(Canvas* canvas, Bitmap& bitmap,
                                     const Rect& filter_bounds,
                                     const Paint& paint,
                                     const SWFilterContext& ctx) const {
  Bitmap filtered_bitmap(bitmap.Width(), bitmap.Height());
  SWStackBlur(&bitmap, &filtered_bitmap,
              std::round(ConvertSigmaToStackBlurRadius(sigma_x_)),
              std::round(ConvertSigmaToStackBlurRadius(sigma_y_)))
      .Blur(ctx);

  const auto& target = bitmap.GetPixmap()->GetColorSpace();
  filtered_bitmap.GetPixmap()->SetColorInfo(kUnpremul_AlphaType,
                                            ColorType::kRGBA, target);
  const Color color =
      Color4fToColor(ColorSpace::Convert(color_space_, color_, target));
  // Over 4-byte pixels the tint pass takes the SIMD kernel; the per-pixel
  // loop is its fallback and gives the same bytes. The blurred bytes keep
  // the layout of the source, and the alpha is the fourth byte in both of
  // the 4-byte types.
  bool tinted = false;
#ifdef SKITY_SW_ACCEL
  if (ctx.accel_enabled && (bitmap.GetColorType() == ColorType::kRGBA ||
                            bitmap.GetColorType() == ColorType::kBGRA)) {
    tinted = sw_accel::TintShadowRows(
        filtered_bitmap.GetPixelAddr(), filtered_bitmap.RowBytes(),
        static_cast<int32_t>(filtered_bitmap.Width()),
        static_cast<int32_t>(filtered_bitmap.Height()), color);
  }
#endif
  if (!tinted) {
    for (size_t y = 0; y < bitmap.Height(); ++y) {
      for (size_t x = 0; x < bitmap.Width(); ++x) {
        auto coverage = ColorGetA(filtered_bitmap.GetPixel(x, y));
        auto alpha = MulDiv255Round(coverage, ColorGetA(color));
        filtered_bitmap.SetPixel(
            x, y, alpha ? ColorSetA(color, alpha) : Color_TRANSPARENT);
      }
    }
  }

  Rect offset_bounds = filter_bounds;
  offset_bounds.Offset(GetOffsetX(), GetOffsetY());
  canvas->DrawImage(Image::MakeImage(filtered_bitmap.GetPixmap()),
                    offset_bounds, &paint);

  canvas->DrawImage(Image::MakeImage(bitmap.GetPixmap()), filter_bounds,
                    &paint);
}

std::string_view DropShadowImageFilter::ProcName() const {
  // The last filter used to flatten is MatrixTransformImageFilter so we return
  // SkMatrixTransformImageFilter as ProcName
  return "SkMatrixTransformImageFilter";
}

void DropShadowImageFilter::FlattenToBuffer(WriteBuffer& buffer) const {
  BlurImageFilter blur(sigma_x_, sigma_y_);

  // The declared space rides the blend filter's own serialization: the
  // color is written as sRGB-converted extended-range floats there, so a
  // wide-gamut shadow survives the trip for wide-gamut replay targets.
  ColorFilterImageFilter color_filter(
      &blur, ColorFilters::Blend(color_, BlendMode::kSrcIn, color_space_));

  MatrixImageFilter matrix_filter(
      &color_filter, Matrix::Translate(GetOffsetX(), GetOffsetY()));

  matrix_filter.FlattenToBuffer(buffer);
}

enum class MorphDirection { kX, kY };

static void call_proc_X(MorphologyImageFilter::Proc procX, const Bitmap& src,
                        Bitmap* dst, int radiusX, const Rect& bounds) {
  auto src_addr = reinterpret_cast<const PMColor*>(
      src.GetPixelAddr() + int32_t(bounds.Top()) * src.GetPixmap()->RowBytes() +
      int32_t(bounds.Left()));
  auto dst_addr = reinterpret_cast<PMColor*>(dst->GetPixelAddr());
  procX(src_addr, dst_addr, radiusX, bounds.Width(), bounds.Height(),
        src.GetPixmap()->RowBytes() / 4, dst->GetPixmap()->RowBytes() / 4);
}

static void call_proc_Y(MorphologyImageFilter::Proc procY, const PMColor* src,
                        int srcRowBytesAsPixels, Bitmap* dst, int radiusY,
                        const Rect& bounds) {
  procY(src, reinterpret_cast<PMColor*>(dst->GetPixelAddr()), radiusY,
        bounds.Height(), bounds.Width(), srcRowBytesAsPixels,
        dst->GetPixmap()->RowBytes() / 4);
}

template <ImageFilterType type, MorphDirection direction>
static void morph(const PMColor* src, PMColor* dst, int radius, int width,
                  int height, int srcStride, int dstStride) {
  const int srcStrideX = direction == MorphDirection::kX ? 1 : srcStride;
  const int dstStrideX = direction == MorphDirection::kX ? 1 : dstStride;
  const int srcStrideY = direction == MorphDirection::kX ? srcStride : 1;
  const int dstStrideY = direction == MorphDirection::kX ? dstStride : 1;
  radius = std::min(radius, width - 1);
  const PMColor* upperSrc = src + radius * srcStrideX;
  for (int x = 0; x < width; ++x) {
    const PMColor* lp = src;
    const PMColor* up = upperSrc;
    PMColor* dptr = dst;
    for (int y = 0; y < height; ++y) {
      // If we're maxing (dilate), start from 0; if minning (erode), start
      // from 255.
      const int start = (type == ImageFilterType::kDilate) ? 0 : 255;
      int B = start, G = start, R = start, A = start;
      for (const PMColor* p = lp; p <= up; p += srcStrideX) {
        int b = ColorGetB(*p), g = ColorGetG(*p), r = ColorGetR(*p),
            a = ColorGetA(*p);
        if (type == ImageFilterType::kDilate) {
          B = std::max(b, B);
          G = std::max(g, G);
          R = std::max(r, R);
          A = std::max(a, A);
        } else {
          B = std::min(b, B);
          G = std::min(g, G);
          R = std::min(r, R);
          A = std::min(a, A);
        }
      }
      *dptr = ColorSetARGB(A, R, G, B);
      dptr += dstStrideY;
      lp += srcStrideY;
      up += srcStrideY;
    }
    if (x >= radius) {
      src += srcStrideX;
    }
    if (x + radius < width - 1) {
      upperSrc += srcStrideX;
    }
    dst += dstStrideX;
  }
}

// One morphology pass: through the accelerator when the source is 4-byte
// pixels and the canvas allows it, else the scalar proc. Both give the
// same bytes.
static void RunMorphPass(MorphologyImageFilter::Proc proc, bool vertical,
                         bool dilate, const Bitmap& src, Bitmap* dst,
                         float radiusf, const Rect& bounds,
                         const SWFilterContext& ctx) {
  const int radius = static_cast<int>(radiusf);
#ifdef SKITY_SW_ACCEL
  const ColorType color_type = src.GetColorType();
  if (ctx.accel_enabled &&
      (color_type == ColorType::kRGBA || color_type == ColorType::kBGRA)) {
    const int32_t width = static_cast<int32_t>(bounds.Width());
    const int32_t height = static_cast<int32_t>(bounds.Height());
    const bool accelerated =
        vertical ? sw_accel::MorphVerticalRows(
                       src.GetPixelAddr(), src.GetPixmap()->RowBytes(),
                       dst->GetPixelAddr(), dst->GetPixmap()->RowBytes(), width,
                       height, radius, dilate, 0, width * 4)
                 : sw_accel::MorphHorizontalRows(
                       src.GetPixelAddr(), src.GetPixmap()->RowBytes(),
                       dst->GetPixelAddr(), dst->GetPixmap()->RowBytes(), width,
                       height, radius, dilate, 0, height);
    if (accelerated) {
      return;
    }
  }
#else
  (void)ctx;
#endif
  if (vertical) {
    call_proc_Y(proc, reinterpret_cast<const PMColor*>(src.GetPixelAddr()),
                src.GetPixmap()->RowBytes() / 4, dst, radius, bounds);
  } else {
    call_proc_X(proc, src, dst, radius, bounds);
  }
}

void MorphologyImageFilter::OnFilter(Canvas* canvas, Bitmap& bitmap,
                                     const Rect& filter_bounds,
                                     const Paint& paint,
                                     const SWFilterContext& ctx) const {
  Bitmap filtered_bitmap(filter_bounds.Width(), filter_bounds.Height());

  Proc procX, procY;

  const bool dilate = ImageFilterType::kDilate == GetType();
  if (dilate) {
    procX = &morph<ImageFilterType::kDilate, MorphDirection::kX>;
    procY = &morph<ImageFilterType::kDilate, MorphDirection::kY>;
  } else {
    procX = &morph<ImageFilterType::kErode, MorphDirection::kX>;
    procY = &morph<ImageFilterType::kErode, MorphDirection::kY>;
  }

  Rect src_bounds = Rect::MakeWH(filter_bounds.Width(), filter_bounds.Height());
  if (radius_x_ > 0 && radius_y_ > 0) {
    Bitmap tmp(filter_bounds.Width(), filter_bounds.Height(),
               AlphaType::kPremul_AlphaType);

    RunMorphPass(procX, false, dilate, bitmap, &tmp, radius_x_, src_bounds,
                 ctx);
    Rect tmp_bounds = Rect::MakeWH(src_bounds.Width(), src_bounds.Height());
    RunMorphPass(procY, true, dilate, tmp, &filtered_bitmap, radius_y_,
                 tmp_bounds, ctx);
  } else if (radius_x_ > 0) {
    RunMorphPass(procX, false, dilate, bitmap, &filtered_bitmap, radius_x_,
                 src_bounds, ctx);
  } else if (radius_y_ > 0) {
    RunMorphPass(procY, true, dilate, bitmap, &filtered_bitmap, radius_y_,
                 src_bounds, ctx);
  }

  canvas->DrawImage(Image::MakeImage(filtered_bitmap.GetPixmap()),
                    filter_bounds, &paint);
}

#endif

std::string_view MorphologyImageFilter::ProcName() const {
  return "SkMorphologyImageFilter";
}

void MorphologyImageFilter::FlattenToBuffer(WriteBuffer& buffer) const {
  ImageFilterBase::FlattenToBuffer(buffer);

  buffer.WriteFloat(radius_x_);
  buffer.WriteFloat(radius_y_);

  if (type_ == ImageFilterType::kDilate) {
    buffer.WriteInt32(1);  // MorphType::kDilate
  } else if (type_ == ImageFilterType::kErode) {
    buffer.WriteInt32(0);  // MorphType::kErode
  }
}

MatrixImageFilter::MatrixImageFilter(const Matrix& matrix)
    : ImageFilterBase({nullptr}), matrix_(matrix) {}

MatrixImageFilter::MatrixImageFilter(ImageFilter* input, const Matrix& matrix)
    : ImageFilterBase({input}), matrix_(matrix) {}

std::string_view MatrixImageFilter::ProcName() const {
  return "SkMatrixTransformImageFilter";
}

void MatrixImageFilter::FlattenToBuffer(WriteBuffer& buffer) const {
  ImageFilterBase::FlattenToBuffer(buffer);

  buffer.WriteMatrix(matrix_);
  buffer.WriteSampling(SamplingOptions{});
}

ColorFilterImageFilter::ColorFilterImageFilter(std::shared_ptr<ColorFilter> cf)
    : ImageFilterBase({nullptr}), color_filter_(std::move(cf)) {}

ColorFilterImageFilter::ColorFilterImageFilter(ImageFilter* input,
                                               std::shared_ptr<ColorFilter> cf)
    : ImageFilterBase({input}), color_filter_(cf) {}

std::string_view ColorFilterImageFilter::ProcName() const {
  return "SkColorFilterImageFilter";
}

void ColorFilterImageFilter::FlattenToBuffer(WriteBuffer& buffer) const {
  ImageFilterBase::FlattenToBuffer(buffer);

  buffer.WriteFlattenable(color_filter_.get());
}

}  // namespace skity
