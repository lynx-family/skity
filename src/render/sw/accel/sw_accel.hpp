// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_SW_ACCEL_SW_ACCEL_HPP
#define SRC_RENDER_SW_ACCEL_SW_ACCEL_HPP

#include <stddef.h>
#include <stdint.h>

#include <skity/effect/mask_filter.hpp>
#include <skity/graphic/blend_mode.hpp>
#include <skity/graphic/tile_mode.hpp>
#include <skity/macros.hpp>

#include "src/render/sw/sw_subpixel.hpp"

// Windows exports the kernel entry points through skity.dll. On other
// platforms in-tree callers link the hidden kernel objects directly. Unified
// builds keep the C++ symbols private.
#if defined(SKITY_HIDE_CXX_API)
#define SW_ACCEL_ENTRY_API
#elif defined(SKITY_WIN) || defined(_MSC_VER)
#define SW_ACCEL_ENTRY_API SKITY_API
#else
#define SW_ACCEL_ENTRY_API
#endif

namespace skity {
namespace sw_accel {

// Known-answer health check over the dispatched SIMD target. Called by the
// renderer before the kernels are used (a failed check must disable the
// accelerator and fall back to the scalar path), and by unit tests. Returns
// false on mismatch.
SW_ACCEL_ENTRY_API bool Validate();

// Returns true once Validate() has passed; the first call runs the check
// (std::call_once). All accelerator entry points are no-ops / return false
// when this returns false.
SW_ACCEL_ENTRY_API bool Available();

// Fills a span list into a premul destination with a constant premul color.
// Coverage follows the scalar brush's write-side chain: a full-coverage
// span blends the color as is; a partial one (an AA edge) blends the full
// color first and then interpolates the result with the destination by the
// span's coverage (ApplyCoverage), bit-exactly like the brush. The
// destination must be ColorType::kRGBA (memory bytes [R, G, B, A],
// little-endian u32 0xAABBGGRR); src_pm is a PMColor word (0xAARRGGBB).
// Spans are clamped to [0, width) x [0, height) like SWSpanBrush::Brush.
//
// Supported modes today: every blend mode (including the kDst no-op). The
// caller must have the accelerator enabled on its canvas (the kernels do
// not read the canvas' settings). Returns false (and does
// nothing) when the mode is unsupported or the accelerator is unavailable
// (Validate fuse), in which case the caller must use the legacy brush path.
SW_ACCEL_ENTRY_API bool FillSolidSpans(BlendMode mode, uint32_t src_pm,
                                       uint8_t* dst_base, size_t row_bytes,
                                       int32_t width, int32_t height,
                                       const Span* spans, size_t span_count);

// Returns true when FillSolidSpans supports the blend mode.
SW_ACCEL_ENTRY_API bool SupportsSolidMode(BlendMode mode);

// Precomputed, POD description of one gradient draw, built by the software
// brush after resolving the shader into stops and a device-space transform.
//
// The per-pixel t keeps the legacy evaluation order exactly (MapPoint of
// {x + 0.5f, y + 0.5f}, nearly-zero snapping, tile remap). The color for a
// given t comes from a 512-entry LUT built per draw by BuildGradientLUT()
// from the legacy chain (tile handling, stop scan, lerp, u8 conversion,
// rounding premul), interpolated between adjacent entries - the same design
// as Skia/blend2D CPU gradients. This trades bit-exactness with the scalar
// brush for speed: the difference is bounded by about 2 per channel, within
// the GPU cross-tolerance.
struct GradientParams {
  // 0 = linear (t = u), 1 = radial (t = sqrt(u*u + v*v)), 2 = sweep (t =
  // (Atan2(-v, -u) * 1/2pi + 0.5 + sweep_bias) * sweep_scale), 3 to 5 = the
  // conical cases described below.
  int32_t type;
  // Entries of points_to_unit_ (the unit-space matrix in device coordinates).
  // u = ((x + 0.5f) * m00 + (y + 0.5f) * m01) + m02, likewise v with m1x.
  // For the conical types this is the device-to-local map and the case map
  // (n00..n12) is applied to (u, v) after it: two maps, never composed, so
  // the scalar chain's float order is kept.
  float m00, m01, m02;
  float m10, m11, m12;
  // skity::TileMode value (kClamp / kRepeat / kMirror / kDecal).
  int32_t tile_mode;
  // Paint alpha (255 * paint.GetAlphaF(), the GPU's gradient global_alpha
  // uniform). The kernels fold it into the fetched color with the scalar
  // brush's rounding - never into the LUT, which stays keyed on the stop
  // table so an animated alpha reuses one cache entry. Defaults to opaque,
  // so a zero-initialized struct renders like a paint without alpha.
  uint8_t global_alpha = 255;

  // Sweep (type 2): t = ((Atan2(-v, -u) * 1/2pi + 0.5f) + sweep_bias) *
  // sweep_scale, the scalar brush's expression order.
  float sweep_bias;
  float sweep_scale;

  // Conical (types 3 to 5): the case map applied to (u, v), u2 = (u * n00 +
  // v * n01) + n02 and likewise v2 with n1x. Type 4 leaves it unused.
  float n00, n01, n02;
  float n10, n11, n12;
  // General case (type 3): f = r0 / (r0 - r1), the renormalized r1 squared,
  // and the ends swap (t flips to 1 - t at the end).
  float conical_f;
  float conical_r1sq;
  // The renormalized r1 against 1: 0 = near one (xt = (u2^2 + v2^2) / 2),
  // 1 = above one (a single root), 2 = below one (two roots, accepted only
  // where the discriminant is positive; xt < 0 is transparent).
  int32_t conical_r1_kind;
  int32_t conical_swap01;
  // Concentric circles (type 4): scale = 1 / |r1 - r0|, bias = r0 /
  // |r1 - r0|, sign = +1 when the radius grows from r0 to r1 and -1 when it
  // shrinks; t = (|(p - c0) * scale| - bias) * sign with c0 the center.
  float conical_scale;
  float conical_sign;
  float conical_bias;
  float conical_c0x;
  float conical_c0y;
  // Equal radii (type 5): r2 = (r0 / |c1 - c0|)^2, t = u2 + sqrt(r2 - v2^2),
  // transparent where r2 - v2^2 < 0.
  float conical_r2;

  // Stop table consumed by BuildGradientLUT (the kernels only read the LUT).
  bool use_offsets;  // explicit offsets present (legacy early-out applies)
  float first_offset;
  // True when the stop table is already premultiplied (the non-zero
  // interpolation flag): interpolation stays in that domain and the
  // trailing rounding premul is skipped.
  bool premul_stops;
  // color_count >= 2 stops; colors is color_count * 4 floats (r, g, b, a).
  int32_t color_count;
  const float* seg_start;  // color_count - 1 entries
  const float* seg_end;    // color_count - 1 entries
  const float* colors;

  // Premul memory words (0xAABBGGRR); entries is 512 and lut[i] is the
  // color at t = i / 511 (the last entry is the result at t = 1 for kClamp
  // and the left limit there for the other tile modes). BuildGradientLUT
  // bakes the stop table; a caller may hand over a table of its own with
  // the paint alpha and a color filter already applied to every entry
  // (then it sets global_alpha to 255). The kernels interpolate between
  // entries, so a color jump between two entries - a hard stop - would
  // smear across its cell: the software brush keeps such stop tables on
  // the scalar path.
  const uint32_t* lut;
  int32_t lut_entries;
};

// Builds the 512-entry gradient LUT for the stop table in params (which must
// describe a supported gradient: color_count >= 2, finite transform, and
// seg tables covering every stop). Returns false without touching lut on
// unsupported input.
SW_ACCEL_ENTRY_API bool BuildGradientLUT(const GradientParams& params,
                                         uint32_t* lut);

// Returns a pointer to the 512-entry LUT for the stop table in params,
// building it on a cache miss. The LUT depends only on the stop table and
// tile mode - not on the transform - so animated gradients (same stops,
// moving matrix) reuse one entry across draws. The cache is per-thread and
// holds a few entries; the pointer stays valid only until this thread has
// acquired a few other gradients, so treat it as valid for the current
// draw. Returns nullptr on unsupported input (caller falls back).
SW_ACCEL_ENTRY_API const uint32_t* AcquireGradientLUT(
    const GradientParams& params);

// Fills a span list with gradient colors fetched per pixel and blended with
// the given mode. params.global_alpha is folded into every fetched color
// first, exactly like the scalar brush applies the paint alpha. Destination
// contract is the same as FillSolidSpans (premul ColorType::kRGBA; spans
// clamped to the surface). A full-coverage span takes the fused kernels
// below. A partially covered span follows the scalar brush's write-side
// coverage: its row is fetched and blended at full coverage, then the
// destination is interpolated toward that by the span's cover (bit-exact
// with the brush for kSrc and kSrcOver; the other modes run the brush's
// blend per pixel on such a span). A span with zero cover paints nothing.
//
// kSrc/kSrcOver fuse the fetch and the blend in one pass. Every other mode
// fetches each span row into a dense color buffer (the same fetch kernels)
// and blends it through the per-pixel-src engines - the row-buffer handoff
// keeps one blend call per chunk instead of per-pixel virtual work. The
// cross-channel HSL modes keep a scalar blend. Like FillSolidSpans, the
// caller must have the accelerator enabled on its canvas. Returns false
// (without touching pixels) when the gradient type or blend mode is
// unsupported or the accelerator is unavailable (Validate fuse), in which
// case the caller must use the legacy brush path.
SW_ACCEL_ENTRY_API bool FillGradientSpans(const GradientParams& params,
                                          BlendMode mode, uint8_t* dst_base,
                                          size_t row_bytes, int32_t width,
                                          int32_t height, const Span* spans,
                                          size_t span_count);

// Returns true when FillGradientSpans supports the blend mode (every mode:
// fused kSrc/kSrcOver, variable-src engines for the rest, scalar HSL).
SW_ACCEL_ENTRY_API bool SupportsGradientMode(BlendMode mode);

// How ImageParams::color_filter filters a sampled row before the blend.
enum class ColorFilterKind : int32_t {
  kNone,
  // A blend color filter: its color is the source of blend_mode composited
  // over every pixel, like BlendColorFilter::OnFilterColor.
  kBlend,
  // Any other filter, as a callback over the row's memory words.
  kCallback,
};

struct ColorFilterParams {
  ColorFilterKind kind = ColorFilterKind::kNone;
  // PMColor word (0xAARRGGBB), for kBlend.
  uint32_t blend_color_pm = 0;
  BlendMode blend_mode = BlendMode::kSrcOver;
  // Filters `count` memory words (0xAABBGGRR) in place, for kCallback.
  void (*callback)(uint32_t* row, size_t count, const void* ctx) = nullptr;
  const void* callback_ctx = nullptr;
};

// A blend color filter over `count` words of a row in place: the filter's
// color, a PMColor word, composited over every pixel with its blend mode
// through the full-coverage kernels of FillSolidSpans. The words are
// ColorType::kRGBA memory (0xAABBGGRR). Returns false (without touching
// pixels) when the accelerator is unavailable (Validate fuse), in which
// case the caller runs the filter's scalar call.
SW_ACCEL_ENTRY_API bool BlendColorFilterRow(uint32_t* words, size_t count,
                                            uint32_t color_pm, BlendMode mode);

// The matrix color filter's per-pixel math as a row kernel over `count`
// in-place kRGBA memory words: the unpremultiplication through the
// reciprocal table, the int16 coefficient dot, the truncating /255, the
// offset and the clamp, then the premultiplication, byte for byte the
// filter's scalar call. matrix is the filter's row-major int16 form
// ([out channel][R, G, B, A, offset]). Same return contract as
// BlendColorFilterRow.
SW_ACCEL_ENTRY_API bool ApplyMatrixColorFilterRow(uint32_t* words, size_t count,
                                                  const int16_t* matrix);

// The same for the sRGB gamma color filters: lut is the filter's shared
// 256-entry table for the straight color channels, the alpha passes
// through.
SW_ACCEL_ENTRY_API bool ApplyGammaColorFilterRow(uint32_t* words, size_t count,
                                                 const uint8_t* lut);

// The pass of a blur mask filter after the blur, for the solid, outer and
// inner styles: the blurred image (`blurred`, 4-byte pixels, in place)
// against the raw layer it was blurred from (`raw`, 4-byte pixels, read
// only; both images width x height with their row strides). A solid style
// keeps the raw color wherever the raw layer has alpha; an outer style
// clears wherever the raw alpha is at least the blurred alpha; an inner
// style scales the blurred color by both alphas and clears the rest.
// Bit-exact with the scalar per-pixel loops the filter keeps as its
// fallback. The normal style has no such pass. Same return contract as
// BlendColorFilterRow, and false for the normal style.
SW_ACCEL_ENTRY_API bool MaskFilterStyleRows(const uint8_t* raw,
                                            size_t raw_row_bytes,
                                            uint8_t* blurred, size_t row_bytes,
                                            int32_t width, int32_t height,
                                            BlurStyle style);

// Precomputed, POD description of one image draw, built by the software
// brush from the shader's pixmap, transform and sampling options. The fetch
// reproduces the legacy PixmapBrush chain bit-exactly (the sampled color and
// its premul fold), so accelerated and legacy output are identical for
// kSrc / kSrcOver - unlike the gradient LUT, there is no rounding headroom.
struct ImageParams {
  // Texture base pointer, ColorType::kRGBA memory (bytes [R, G, B, A],
  // little-endian u32 0xAABBGGRR) with tex_row_bytes stride.
  const uint8_t* texels;
  uint32_t tex_row_bytes;
  int32_t tex_width;
  int32_t tex_height;
  // Entries of points_to_unit_ (device pixel center -> unit uv), evaluated
  // exactly like the scalar MapPoint:
  // u = ((x + 0.5f) * m00 + (y + 0.5f) * m01) + m02, likewise v with m1x.
  float m00, m01, m02;
  float m10, m11, m12;
  // skity::TileMode values for the u (x) and v (y) axes.
  int32_t x_tile_mode;
  int32_t y_tile_mode;
  // FilterMode::kLinear (false = kNearest). Cubic sampling is not
  // accelerated; the scalar sampler handles it.
  bool bilinear;
  // Texture alpha type == kPremul (kUnpremul textures premultiply the
  // sampled color after filtering, like the scalar brush).
  bool src_premul;
  // Paint alpha (255 * paint.GetAlphaF(), the brush's global_alpha_). The
  // kernel folds it into the fetched color with PMColorMul (MulDiv255Round
  // per channel) before blending, exactly like SWSpanBrush::BrushH; the
  // span cover travels to the kernels raw and lands in the ApplyCoverage
  // weighted sum, also like the scalar chain. Defaults to opaque, so a
  // zero-initialized struct renders like a paint without alpha.
  uint8_t global_alpha = 255;
  // The paint's color filter, resolved into the target's color space. It
  // runs on every sampled row after the premul and paint-alpha folds, before
  // the blend - the brush's order. kNone draws unfiltered.
  ColorFilterParams color_filter;
};

// Returns true when FillImageSpans supports the blend mode (every mode).
SW_ACCEL_ENTRY_API bool SupportsImageMode(BlendMode mode);

// Fills a span list with image colors fetched per pixel (nearest or bilinear
// filtering) and blended with the given mode. Destination contract is the
// same as FillSolidSpans (premul ColorType::kRGBA; spans clamped to the
// surface). kSrc / kSrcOver are bit-exact with the legacy scalar brush at any
// coverage. The other modes blend a fetched row like FillGradientSpans does:
// at full coverage through the engines (which round a few coefficient modes
// one level differently from the brush), at partial coverage with the
// brush's own write-side chain. A draw at unit scale with an integer
// translation reads its rows straight from the texture instead of sampling,
// and a color filter runs on the materialized row like the brush's.
//
// Like FillSolidSpans, the caller must have the accelerator enabled on
// its canvas. Returns false (without touching pixels) when the configuration
// is unsupported or
// the accelerator is unavailable (Validate fuse), in which case the caller
// must use the legacy brush path.
SW_ACCEL_ENTRY_API bool FillImageSpans(const ImageParams& params,
                                       BlendMode mode, uint8_t* dst_base,
                                       size_t row_bytes, int32_t width,
                                       int32_t height, const Span* spans,
                                       size_t span_count);

// Returns true when BlendMaskRect serves the blend mode: kSrc / kSrcOver,
// kDst, and the separable modes whose full-coverage kernel rounds like the
// brush (not the cross-channel HSL ones, whose kernels are scalar loops).
SW_ACCEL_ENTRY_API bool SupportsMaskMode(BlendMode mode);

// Blends a dense A8 glyph mask (one coverage byte per pixel, mask_stride
// bytes between rows) with a constant premul color the way the scalar path
// pipeline blends a solid fill: every pixel gets
//   ApplyCoverage(PorterDuffBlend(src_pm, dst, mode), dst, mask)
// so text and a shape of the same color round identically, and a zero mask
// byte leaves the destination untouched. src_pm is the fill color with the
// paint alpha already folded in (PMColor word 0xAARRGGBB); the destination
// is premul ColorType::kRGBA memory.
//
// The rect is clipped to the destination surface and the mask pointer
// follows the clip, so the caller may pass the unclipped rect with the mask
// covering it. Like FillSolidSpans, the caller must have the accelerator
// enabled on its canvas. Returns false (without touching pixels) when the
// mode is one of those whose kernel rounds differently from the brush at
// full coverage, the arguments are invalid, or the accelerator is
// unavailable (Validate fuse), in which case the caller must use the scalar
// mask blend. kDst returns true and writes nothing.
SW_ACCEL_ENTRY_API bool BlendMaskRect(BlendMode mode, uint32_t src_pm,
                                      uint8_t* dst_base, size_t row_bytes,
                                      int32_t dst_width, int32_t dst_height,
                                      int32_t x, int32_t y, const uint8_t* mask,
                                      size_t mask_stride, int32_t width,
                                      int32_t height);

// One pass of StackBlur over a 4-byte-per-pixel image (RGBA or BGRA, premul
// or not: every byte channel runs the same arithmetic), bit-exact with the
// scalar SWStackBlur passes. The horizontal pass blurs rows [y_begin, y_end)
// of the height rows, reading rows src_row_bytes apart from src and writing
// them dst_row_bytes apart to dst; the vertical pass blurs columns
// [x_begin, x_end) of the width rows of dst in place, row_bytes apart. The
// radius is the window's, 2..254. Rows are independent in the horizontal
// pass and columns in the vertical one, so the strips may run in parallel
// on distinct ranges.
//
// Like FillSolidSpans, the caller must have the accelerator enabled on its
// canvas. Returns false (without touching pixels) when the arguments are
// invalid or the accelerator is unavailable (Validate fuse), in which case
// the caller must use the scalar pass. An empty range returns true and
// writes nothing.
SW_ACCEL_ENTRY_API bool StackBlurHorizontal(const uint8_t* src,
                                            size_t src_row_bytes, uint8_t* dst,
                                            size_t dst_row_bytes, int32_t width,
                                            int32_t height, int32_t radius,
                                            int32_t y_begin, int32_t y_end);

SW_ACCEL_ENTRY_API bool StackBlurVertical(uint8_t* dst, size_t row_bytes,
                                          int32_t width, int32_t height,
                                          int32_t radius, int32_t x_begin,
                                          int32_t x_end);

// The tint pass of the drop shadow, in place over the blurred
// 4-byte-per-pixel image: a pixel's fourth byte (the alpha) is its
// coverage, its new alpha is MulDiv255Round(coverage, the alpha of
// shadow_color) and its color channels become shadow_color's, straight
// (not premultiplied); a pixel whose new alpha is 0 becomes exactly 0.
// Only the fourth byte is read, so [R, G, B, A] and [B, G, R, A] words
// both serve. shadow_color is a Color word (0xAARRGGBB, straight).
// Bit-exact with the scalar per-pixel loop the filter keeps as its
// fallback.
//
// Like FillSolidSpans, the caller must have the accelerator enabled on
// its canvas. Returns false (without touching pixels) when the arguments
// are invalid or the accelerator is unavailable (Validate fuse), in which
// case the caller runs its scalar loop.
SW_ACCEL_ENTRY_API bool TintShadowRows(uint8_t* dst_base, size_t row_bytes,
                                       int32_t width, int32_t height,
                                       uint32_t shadow_color);

// One pass of the erode / dilate morphology over 4-byte-per-pixel images:
// every byte channel takes the min (erode) or the max (dilate) over the
// radius pixels on either side along the pass, clamped to the edge like
// the scalar pass, which makes the result the same byte for byte whatever
// the channel order or alpha type. The horizontal pass writes rows
// [y_begin, y_end) of the height rows, reading src_row_bytes-strided rows
// from src and writing dst_row_bytes-strided rows to dst; the vertical pass
// writes the byte columns [x_begin, x_end) of the width * 4 a row holds,
// in place when src and dst are the same buffer. The radius is clamped to
// the extent of the pass minus one. Rows are independent in the horizontal
// pass and byte columns in the vertical one, so the strips may run in
// parallel on distinct ranges.
//
// Like FillSolidSpans, the caller must have the accelerator enabled on
// its canvas. Returns false (without touching pixels) when the arguments
// are invalid, the pass has no extent to filter (radius <= 0, or one
// pixel along the pass) or the accelerator is unavailable (Validate
// fuse), in which case the caller runs its scalar pass. An empty range
// returns true and writes nothing.
SW_ACCEL_ENTRY_API bool MorphHorizontalRows(const uint8_t* src,
                                            size_t src_row_bytes, uint8_t* dst,
                                            size_t dst_row_bytes, int32_t width,
                                            int32_t height, int32_t radius,
                                            bool dilate, int32_t y_begin,
                                            int32_t y_end);

SW_ACCEL_ENTRY_API bool MorphVerticalRows(const uint8_t* src,
                                          size_t src_row_bytes, uint8_t* dst,
                                          size_t dst_row_bytes, int32_t width,
                                          int32_t height, int32_t radius,
                                          bool dilate, int32_t x_begin,
                                          int32_t x_end);

}  // namespace sw_accel
}  // namespace skity

#endif  // SRC_RENDER_SW_ACCEL_SW_ACCEL_HPP
