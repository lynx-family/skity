// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/graphic/bitmap_sampler.hpp"

#include "src/geometry/math.hpp"

namespace skity {

namespace {
float RemapFloatTile(float t, TileMode tile_mode) {
  if (tile_mode == TileMode::kClamp) {
    t = std::clamp(t, 0.0f, 1.0f);
  } else if (tile_mode == TileMode::kRepeat) {
    t = FloatFract(t);
  } else if (tile_mode == TileMode::kMirror) {
    float t1 = t - 1;
    float t2 = t1 - 2 * std::floor(t1 * 0.5) - 1;
    t = std::abs(t2);
  }
  return t;
}

Color ReadColorXY(Bitmap& bitmap, Vec2 xy) {
  const uint32_t x = std::clamp<double>(xy.x, 0, bitmap.Width() - 1);
  const uint32_t y = std::clamp<double>(xy.y, 0, bitmap.Height() - 1);
  return bitmap.GetPixel(x, y);
}
}  // namespace

Vec4 BitmapSampler::SampleXY(Vec2 xy) const {
  return Color4fFromColor(ReadColorXY(bitmap_, xy));
}

Vec4 BitmapSampler::SampleUnitNearest(Vec2 uv) const {
  uint32_t w = bitmap_.Width();
  uint32_t h = bitmap_.Height();
  return SampleXY({uv.x * w, uv.y * h});
}

Vec4 BitmapSampler::SampleUnitLinear(Vec2 uv) const {
  uint32_t w = bitmap_.Width();
  uint32_t h = bitmap_.Height();

  float x = uv.x * w;
  float y = uv.y * h;

  float i0 = glm::floor(x - 0.5f);
  float j0 = glm::floor(y - 0.5f);

  if (x_tile_mode_ == TileMode::kRepeat) {
    i0 = glm::mod(i0, static_cast<float>(w));
  }

  if (y_tile_mode_ == TileMode::kRepeat) {
    j0 = glm::mod(j0, static_cast<float>(h));
  }

  float i1 = i0 + 1.0f;
  float j1 = j0 + 1.0f;

  if (x_tile_mode_ == TileMode::kRepeat) {
    i1 = glm::mod(i1, static_cast<float>(w));
  }

  if (y_tile_mode_ == TileMode::kRepeat) {
    j1 = glm::mod(j1, static_cast<float>(h));
  }

  float a = glm::fract(x - 0.5f);
  float b = glm::fract(y - 0.5f);

  // Decal filtering blends individual transparent taps at the image edge.
  // Rejecting the whole sample loses the covered part of fractional pixels.
  const auto read_linear = [&](float ix, float iy) {
    if ((x_tile_mode_ == TileMode::kDecal && (ix < 0 || ix >= w)) ||
        (y_tile_mode_ == TileMode::kDecal && (iy < 0 || iy >= h))) {
      return Color_TRANSPARENT;
    }
    return ReadColorXY(bitmap_, {ix, iy});
  };
  const Color ci0j0 = read_linear(i0, j0);
  const Color ci1j0 = read_linear(i1, j0);
  const Color ci0j1 = read_linear(i0, j1);
  const Color ci1j1 = read_linear(i1, j1);
  // Only fully zero texels qualify. Alpha-only or equal-color shortcuts can
  // change interpolation/premultiplication and are deliberately excluded.
  if ((ci0j0 | ci1j0 | ci0j1 | ci1j1) == 0 && std::isfinite(a) &&
      std::isfinite(b)) {
    return Vec4{};
  }
  // Interpolate premultiplied values, so a transparent tap does not darken
  // the color of its neighbors. The result goes back to the stored alpha
  // type, which is what the caller converts and quantizes.
  const bool unpremul = alpha_type_ == kUnpremul_AlphaType;
  const auto sample = [unpremul](Color color) {
    Vec4 value = Color4fFromColor(color);
    if (unpremul) {
      value.x *= value.w;
      value.y *= value.w;
      value.z *= value.w;
    }
    return value;
  };
  Vec4 result = ((1 - a) * (1 - b) * sample(ci0j0)) +  //
                (a * (1 - b) * sample(ci1j0)) +        //
                ((1 - a) * b * sample(ci0j1)) +        //
                (a * b * sample(ci1j1));
  if (unpremul && result.w > 0.f) {
    result.x /= result.w;
    result.y /= result.w;
    result.z /= result.w;
  }
  return result;
}

Color BitmapSampler::GetColor(Vec2 uv) const {
  if (!std::isfinite(uv.x) || !std::isfinite(uv.y) || bitmap_.Width() == 0 ||
      bitmap_.Height() == 0)
    return Color_TRANSPARENT;
  // Cubic options are filtered bilinearly below, so they share the reach.
  const bool linear = sampling_options_.UseCubic() ||
                      sampling_options_.filter == FilterMode::kLinear;
  if (linear && ((x_tile_mode_ == TileMode::kDecal &&
                  (uv.x <= -0.5f / bitmap_.Width() ||
                   uv.x >= 1 + 0.5f / bitmap_.Width())) ||
                 (y_tile_mode_ == TileMode::kDecal &&
                  (uv.y <= -0.5f / bitmap_.Height() ||
                   uv.y >= 1 + 0.5f / bitmap_.Height())))) {
    return Color_TRANSPARENT;
  }
  if (!linear &&
      ((x_tile_mode_ == TileMode::kDecal && (uv.x < 0.0 || uv.x >= 1.0)) ||
       (y_tile_mode_ == TileMode::kDecal && (uv.y < 0.0 || uv.y >= 1.0)))) {
    return Color_TRANSPARENT;
  }

  uv = Vec2{RemapFloatTile(uv.x, x_tile_mode_),
            RemapFloatTile(uv.y, y_tile_mode_)};
  Vec4 sampled{};
  // The SW backend does not implement cubic resampling; fall back to bilinear.
  if (sampling_options_.UseCubic()) {
    sampled = SampleUnitLinear(uv);
  } else {
    switch (sampling_options_.filter) {
      case FilterMode::kNearest:
        sampled = SampleUnitNearest(uv);
        break;
      case FilterMode::kLinear:
        sampled = SampleUnitLinear(uv);
        break;
    }
  }
  // Convert the sampled color into the target space after filtering, the
  // same semantics as the GPU texture decode (filter in the stored space).
  if (!steps_.IsNoop()) {
    if (alpha_type_ == kPremul_AlphaType) {
      // Transfer functions are defined on unpremultiplied values; feeding
      // premultiplied ones scales the curve by alpha and can push channels
      // above their alpha. Convert in the unpremultiplied domain and scale
      // back; a zero-alpha sample keeps its exact zeros.
      if (sampled.w > 0.f) {
        Color4f unpremul =
            steps_.Apply(Color4f{sampled.x / sampled.w, sampled.y / sampled.w,
                                 sampled.z / sampled.w, sampled.w});
        // Out-of-gamut conversions exceed [0,1] (ColorSpace keeps the
        // extended range by contract), but the software blend path needs
        // canonical premultiplied channels (RGB <= A). Clamp in the
        // unpremultiplied domain before scaling back — the same clamp the
        // GPU decode applies before its re-premultiply.
        unpremul.r = std::clamp(unpremul.r, 0.f, 1.f);
        unpremul.g = std::clamp(unpremul.g, 0.f, 1.f);
        unpremul.b = std::clamp(unpremul.b, 0.f, 1.f);
        sampled = Color4f{unpremul.r * sampled.w, unpremul.g * sampled.w,
                          unpremul.b * sampled.w, sampled.w};
      }
    } else {
      // Unpremultiplied output stays extended-range: the quantization
      // clamp at the end keeps every channel in [0,255], which is enough
      // for the downstream premultiply to preserve RGB <= A.
      sampled = steps_.Apply(sampled);
    }
  }
  return Color4fToColor(sampled);
}

}  // namespace skity
