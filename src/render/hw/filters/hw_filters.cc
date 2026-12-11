// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/hw/filters/hw_filters.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <skity/effect/color_filter.hpp>
#include <skity/effect/image_filter.hpp>
#include <skity/effect/mask_filter.hpp>

#include "src/effect/image_filter_base.hpp"
#include "src/render/hw/filters/hw_down_sampler_filter.hpp"
#include "src/render/hw/filters/hw_matrix_filter.hpp"
#include "src/render/hw/filters/hw_merge_filter.hpp"

namespace skity {

std::shared_ptr<HWFilter> HWFilters::HandleMaskFilter(
    std::shared_ptr<HWFilter> input, std::shared_ptr<MaskFilter> mask_filter,
    Vec2 scale) {
  const float sigma = ConvertRadiusToSigma(mask_filter->GetBlurRadius());
  return HWFilters::Blur(sigma, sigma, scale, input);
}
std::shared_ptr<HWFilter> HWFilters::HandleColorFilter(
    std::shared_ptr<HWFilter> input,
    std::shared_ptr<skity::ColorFilter> color_filter) {
  return HWFilters::ColorFilter(color_filter, input);
}

std::shared_ptr<HWFilter> HWFilters::HandleImageFilter(
    std::shared_ptr<HWFilter> input, std::shared_ptr<ImageFilter> image_filter,
    Vec2 scale) {
  auto image_filter_type =
      static_cast<ImageFilterBase*>(image_filter.get())->GetType();
  switch (image_filter_type) {
    case ImageFilterType::kBlur: {
      BlurImageFilter* blur_image_filter =
          static_cast<BlurImageFilter*>(image_filter.get());
      return HWFilters::Blur(blur_image_filter->GetSigmaX(),
                             blur_image_filter->GetSigmaY(), scale, input);
    }
    case ImageFilterType::kColorFilter: {
      auto cf = static_cast<ColorFilterImageFilter*>(image_filter.get())
                    ->GetColorFilter();
      return HWFilters::ColorFilter(cf, input);
    }
    case ImageFilterType::kMatix: {
      auto matrix =
          static_cast<MatrixImageFilter*>(image_filter.get())->GetMatrix();
      return HWFilters::Matrix(matrix, input);
    }
    case ImageFilterType::kDropShadow: {
      DropShadowImageFilter* drop_shadow_image_filter =
          static_cast<DropShadowImageFilter*>(image_filter.get());

      auto sigma_x = drop_shadow_image_filter->GetSigmaX();
      auto sigma_y = drop_shadow_image_filter->GetSigmaY();
      auto offset_x = drop_shadow_image_filter->GetOffsetX();
      auto offset_y = drop_shadow_image_filter->GetOffsetY();
      return HWFilters::DropShadow(sigma_x, sigma_y, offset_x, offset_y, scale,
                                   drop_shadow_image_filter->GetColor4f(),
                                   drop_shadow_image_filter->GetColorSpace(),
                                   input);
    }
    case ImageFilterType::kCompose: {
      ComposeImageFilter* compose_image_filter =
          static_cast<ComposeImageFilter*>(image_filter.get());
      auto outer = compose_image_filter->GetOuter();
      auto inner = compose_image_filter->GetInner();
      if (!outer && !inner) {
        return input;
      }
      if (!outer) {
        return HandleImageFilter(input, inner, scale);
      }
      if (!inner) {
        return HandleImageFilter(input, outer, scale);
      }
      return HandleImageFilter(HandleImageFilter(input, inner, scale), outer,
                               scale);
    }
    default:
      break;
  }
  return input;
}

std::shared_ptr<HWFilter> HWFilters::ConvertPaintToHWFilter(const Paint& paint,
                                                            Vec2 scale) {
  std::shared_ptr<HWFilter> result;
  if (paint.GetMaskFilter()) {
    result = HandleMaskFilter(result, paint.GetMaskFilter(), scale);
  }

  if (paint.GetImageFilter()) {
    result = HandleImageFilter(result, paint.GetImageFilter(), scale);
  }

  if (paint.GetColorFilter()) {
    result = HandleColorFilter(result, paint.GetColorFilter());
  }

  return result ? result : nullptr;
}

std::shared_ptr<HWFilter> HWFilters::Blur(float sigma_x, float sigma_y,
                                          Vec2 scale,
                                          std::shared_ptr<HWFilter> input) {
  const bool has_x =
      static_cast<double>(sigma_x) * std::abs(scale.x) > kMinBlurSigma;
  const bool has_y =
      static_cast<double>(sigma_y) * std::abs(scale.y) > kMinBlurSigma;
  if (!has_x && !has_y) {
    return input;
  }

  const float safe_sigma_x = has_x ? sigma_x : 0.f;
  const float safe_sigma_y = has_y ? sigma_y : 0.f;

  /**
   * This downsampler optimize is not 100% accurate, but it is good enough to
   * improve the performance.
   * To 100% accurate downsampler, we need to do more calculations and do
   * upsampler.
   *
   * For now we restrict the condition to trigger this downsampler pass to make
   * sure most blur case is rendered correct.
   */
  const float min_scale = std::min(
      CalculateBlurDownsampleScale(static_cast<double>(safe_sigma_x) *
                                   std::abs(scale.x)),
      CalculateBlurDownsampleScale(static_cast<double>(safe_sigma_y) *
                                   std::abs(scale.y)));
  for (float remaining_min_scale = min_scale; remaining_min_scale < 1.f;
       remaining_min_scale *= 2.f) {
    input = std::make_shared<HWDownSamplerFilter>(
        input, Vec2{safe_sigma_x, safe_sigma_y}, remaining_min_scale);
  }

  if (has_x) {
    input = std::make_shared<HWBlurFilter>(safe_sigma_x, Vec2{1, 0}, input);
  }
  if (has_y) {
    input = std::make_shared<HWBlurFilter>(safe_sigma_y, Vec2{0, 1}, input);
  }

  return input;
}

std::shared_ptr<HWFilter> HWFilters::ColorFilter(
    std::shared_ptr<skity::ColorFilter> cf, std::shared_ptr<HWFilter> input) {
  return std::make_shared<HWColorFilter>(cf, input);
}

std::shared_ptr<HWFilter> HWFilters::Matrix(const skity::Matrix& matrix,
                                            std::shared_ptr<HWFilter> input) {
  return std::make_shared<HWMatrixFilter>(matrix, input);
}

std::shared_ptr<HWFilter> HWFilters::DropShadow(
    float sigma_x, float sigma_y, float offset_x, float offset_y, Vec2 scale,
    const Color4f& color, const std::shared_ptr<const ColorSpace>& color_space,
    std::shared_ptr<HWFilter> input) {
  input = HWFilters::Blur(sigma_x, sigma_y, scale, input);
  // The shadow color resolves into the render target's space when the
  // blend filter is bound, same as a directly declared blend filter color.
  input = HWFilters::ColorFilter(
      ColorFilters::Blend(color, BlendMode::kSrcIn, color_space), input);
  input = HWFilters::Matrix(Matrix::Translate(offset_x, offset_y), input);
  input = HWFilters::Merge({input, std::shared_ptr<HWFilter>()});
  return input;
}

std::shared_ptr<HWFilter> HWFilters::Merge(
    std::vector<std::shared_ptr<HWFilter>> inputs) {
  return std::make_shared<HWMergeFilter>(std::move(inputs));
}

}  // namespace skity
