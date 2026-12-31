// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <benchmark/benchmark.h>

#include <skity/skity.hpp>

#include "case/basic/example.hpp"
#include "src/render/sw/sw_raster.hpp"
#include "src/render/sw/sw_raster_clip.hpp"
#include "src/render/sw/sw_span_brush.hpp"
#include "src/render/sw/sw_stack_blur.hpp"

#ifdef SKITY_SW_ACCEL
#include "src/graphic/blend_mode_priv.hpp"
#include "src/graphic/color_priv.hpp"
#include "src/render/sw/accel/sw_accel.hpp"

// The canvas settings of the legacy A/B arm: it draws through the scalar
// paths of the same binary, on a single thread. The accelerated arm uses the
// defaults.
constexpr skity::SoftwareCanvasOptions kLegacyCanvas{false, 1};

// The same for a blur running outside any canvas: the scalar passes.
constexpr skity::SWFilterContext kLegacyFilter{false, 1};
#endif

static void RunExamplePremulScene(
    benchmark::State& state,
    const skity::SoftwareCanvasOptions& canvas_options = {}) {
  skity::Bitmap bitmap(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap, canvas_options);
  skity::Paint paint;
  paint.SetColor(skity::Color_WHITE);
  for (auto _ : state) {
    canvas->DrawPaint(paint);
    skity::example::basic::draw_canvas(canvas.get());
  }
}

static void BM_SWExamplePremulAlpha(benchmark::State& state) {
  RunExamplePremulScene(state);
}
BENCHMARK(BM_SWExamplePremulAlpha)->Unit(benchmark::kMicrosecond);

#ifdef SKITY_SW_ACCEL
// Same scene with the SIMD kernels disabled: the legacy scalar brush runs in
// the same binary. Compare against BM_SWExamplePremulAlpha for the
// accelerator's end-to-end effect (the scene still contains gradient and
// text draws which never take the solid-fill fast path).
static void BM_SWExamplePremulAlphaLegacy(benchmark::State& state) {
  RunExamplePremulScene(state, kLegacyCanvas);
}
BENCHMARK(BM_SWExamplePremulAlphaLegacy)->Unit(benchmark::kMicrosecond);
#endif

// Intersecting fill spans with a run-encoded clip that splits every row into
// about eighty segments of alternating coverage: a fill of one long span per
// row, and one of many short spans per row.
static void ClipSpansScene(benchmark::State& state, int32_t spans_per_row) {
  constexpr int32_t kW = 1000;
  constexpr int32_t kH = 800;
  std::vector<skity::Span> runs;
  for (int32_t y = 0; y < kH; y++) {
    for (int32_t x = 0; x < kW; x += 12) {
      runs.push_back(skity::Span{x, y, 12, x % 24 == 0 ? 255 : 128});
    }
  }
  const skity::RasterClip clip = skity::MakeRunsClip(
      skity::Rect::MakeWH(static_cast<float>(kW), static_cast<float>(kH)),
      std::move(runs));
  const int32_t len = kW / spans_per_row;
  std::vector<skity::Span> fills;
  for (int32_t y = 0; y < kH; y++) {
    for (int32_t x = 0; x < kW; x += len) {
      fills.push_back(skity::Span{x, y, len, 255});
    }
  }
  for (auto _ : state) {
    const std::vector<skity::Span> clipped = skity::ClipSpans(clip, fills);
    benchmark::DoNotOptimize(clipped);
  }
}

static void BM_SWClipSpansRect(benchmark::State& state) {
  ClipSpansScene(state, 1);
}
BENCHMARK(BM_SWClipSpansRect)->Unit(benchmark::kMicrosecond);

static void BM_SWClipSpansStripes(benchmark::State& state) {
  ClipSpansScene(state, 200);
}
BENCHMARK(BM_SWClipSpansStripes)->Unit(benchmark::kMicrosecond);

// A star under a circular path clip, antialiased: every scanline of the fill
// meets the clip's own runs, edge to edge.
static void DrawPathClippedShapes(benchmark::State& state,
                                  const skity::SoftwareCanvasOptions& options) {
  skity::Bitmap bitmap(512, 512, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap, options);
  skity::Path clip_path;
  clip_path.AddCircle(256.f, 256.f, 200.f);
  skity::Path star;
  star.SetFillType(skity::Path::PathFillType::kEvenOdd);
  star.MoveTo(256.f, 36.f);
  star.LineTo(120.f, 460.f);
  star.LineTo(460.f, 180.f);
  star.LineTo(52.f, 180.f);
  star.LineTo(392.f, 460.f);
  star.Close();
  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetColor(skity::ColorSetARGB(180, 60, 130, 220));
  canvas->Save();
  canvas->ClipPath(clip_path);
  for (auto _ : state) {
    canvas->DrawPath(star, paint);
    benchmark::ClobberMemory();
  }
  canvas->Restore();
}

static void BM_SWDrawPathClippedShapes(benchmark::State& state) {
  DrawPathClippedShapes(state, {});
}
BENCHMARK(BM_SWDrawPathClippedShapes)->Unit(benchmark::kMicrosecond);

#ifdef SKITY_SW_ACCEL
// The same draw with the SIMD kernels off: the clip merge and the raster
// run the same, the brush is the scalar one.
static void BM_SWDrawPathClippedShapesLegacy(benchmark::State& state) {
  DrawPathClippedShapes(state, kLegacyCanvas);
}
BENCHMARK(BM_SWDrawPathClippedShapesLegacy)->Unit(benchmark::kMicrosecond);
#endif

// Per-section breakdown of the example scene. Each section is drawn with the
// same transform as in draw_canvas, on the same premul target, so the times
// add up to the full scene and show where the software backend spends its
// time (and which draws the solid-fill accelerator can and cannot reach).
namespace {

using SectionFn = void (*)(skity::Canvas*);

template <SectionFn kSection, int32_t kTx, int32_t kTy>
void RunExampleSection(
    benchmark::State& state,
    const skity::SoftwareCanvasOptions& canvas_options = {}) {
  skity::Bitmap bitmap(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap, canvas_options);
  for (auto _ : state) {
    canvas->Save();
    canvas->Translate(static_cast<float>(kTx), static_cast<float>(kTy));
    kSection(canvas.get());
    canvas->Restore();
  }
}

}  // namespace

#define SKITY_BENCH_SECTION(name, fn, tx, ty)                            \
  static void BM_SWSection_##name(benchmark::State& state) {             \
    RunExampleSection<skity::example::basic::fn, tx, ty>(state);         \
  }                                                                      \
  BENCHMARK(BM_SWSection_##name)->Unit(benchmark::kMicrosecond);         \
  static void BM_SWSection_##name##_Legacy(benchmark::State& state) {    \
    RunExampleSection<skity::example::basic::fn, tx, ty>(state,          \
                                                         kLegacyCanvas); \
  }                                                                      \
  BENCHMARK(BM_SWSection_##name##_Legacy)->Unit(benchmark::kMicrosecond);

#ifdef SKITY_SW_ACCEL
SKITY_BENCH_SECTION(BasicShapes, draw_basic_example, 0, 0)
SKITY_BENCH_SECTION(PathEffect, draw_path_effect_example, 300, 0)
SKITY_BENCH_SECTION(DashStroke, draw_dash_start_example, 0, 300)
SKITY_BENCH_SECTION(Text, draw_simple_text, 520, 0)
SKITY_BENCH_SECTION(Gradient, draw_linear_gradient_example, 400, 300)
SKITY_BENCH_SECTION(EvenOddFill, draw_even_odd_fill, 800, 0)
#endif

// Pure blend cost, isolated from rasterization: a fixed span list is pushed
// through FillSolidSpans, and through the per-pixel scalar blend the legacy
// brush performs (PorterDuffBlend on each pixel). Measures the kernels
// themselves rather than what fraction of a scene reaches them.
#ifdef SKITY_SW_ACCEL
namespace {

constexpr int32_t kBlendW = 1000;
constexpr int32_t kBlendH = 800;

std::vector<skity::Span> BlendBenchSpans() {
  // Long interior runs with a short AA-style tail, i.e. the span shape the
  // walker emits for an opaque shape edge.
  std::vector<skity::Span> spans;
  spans.reserve(kBlendH * 2);
  for (int32_t y = 0; y < kBlendH; y++) {
    spans.push_back(skity::Span{8, y, 980, 255});
    spans.push_back(skity::Span{988, y, 3, 128});
  }
  return spans;
}

template <bool kUseAccel, skity::BlendMode kMode, bool kOpaqueSrc>
void RunSolidBlend(benchmark::State& state) {
  std::vector<uint32_t> pixels(kBlendW * kBlendH);
  const std::vector<skity::Span> spans = BlendBenchSpans();
  // Half-transparent src keeps the blend arithmetic from being short-
  // circuited; opaque src exercises the common opaque-fill case.
  const uint32_t src_pm = kOpaqueSrc ? 0xff3366ccu : 0x803366ccu;
  uint8_t* base = reinterpret_cast<uint8_t*>(pixels.data());

  for (auto _ : state) {
    if constexpr (kUseAccel) {
      skity::sw_accel::FillSolidSpans(kMode, src_pm, base, kBlendW * 4, kBlendW,
                                      kBlendH, spans.data(), spans.size());
    } else {
      for (const skity::Span& span : spans) {
        uint32_t* row =
            pixels.data() + static_cast<size_t>(span.y) * kBlendW + span.x;
        const uint32_t src =
            span.cover == 255 ? src_pm : skity::AlphaMulQ(src_pm, span.cover);
        for (int32_t i = 0; i < span.len; i++) {
          // Memory words are kRGBA; blend in the PMColor convention.
          row[i] = skity::PMColorSwapRB(
              skity::PorterDuffBlend(src, skity::PMColorSwapRB(row[i]), kMode));
        }
      }
    }
    // Passing an lvalue binds DoNotOptimize to the non-deprecated overload
    // and keeps the buffer writes observable across iterations.
    uint32_t* sink = pixels.data();
    benchmark::DoNotOptimize(sink);
    benchmark::ClobberMemory();
  }
  state.SetItemsProcessed(state.iterations() *
                          static_cast<int64_t>(spans.size()) * 983);
}

}  // namespace

#define SKITY_BENCH_BLEND(name, mode, opaque)                            \
  static void BM_SWSolidBlend_##name(benchmark::State& state) {          \
    RunSolidBlend<true, skity::BlendMode::mode, opaque>(state);          \
  }                                                                      \
  BENCHMARK(BM_SWSolidBlend_##name)->Unit(benchmark::kMicrosecond);      \
  static void BM_SWSolidBlend_##name##_Scalar(benchmark::State& state) { \
    RunSolidBlend<false, skity::BlendMode::mode, opaque>(state);         \
  }                                                                      \
  BENCHMARK(BM_SWSolidBlend_##name##_Scalar)->Unit(benchmark::kMicrosecond);

SKITY_BENCH_BLEND(SrcOver, kSrcOver, false)
SKITY_BENCH_BLEND(SrcOverOpaque, kSrcOver, true)
SKITY_BENCH_BLEND(SrcIn, kSrcIn, false)
SKITY_BENCH_BLEND(Modulate, kModulate, false)
SKITY_BENCH_BLEND(Overlay, kOverlay, false)
SKITY_BENCH_BLEND(ColorDodge, kColorDodge, false)
#endif

static void BM_SWExampleUnpremulAlpha(benchmark::State& state) {
  skity::Bitmap bitmap(1000, 800, skity::AlphaType::kUnpremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap);
  skity::Paint paint;
  paint.SetColor(skity::Color_WHITE);
  for (auto _ : state) {
    canvas->DrawPaint(paint);
    skity::example::basic::draw_canvas(canvas.get());
  }
}
BENCHMARK(BM_SWExampleUnpremulAlpha)->Unit(benchmark::kMicrosecond);

static void BM_SWExampleUnpremulAlphaWithClip(benchmark::State& state) {
  skity::Bitmap bitmap(1000, 800, skity::AlphaType::kUnpremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap);
  skity::Paint paint;
  paint.SetColor(skity::Color_WHITE);
  for (auto _ : state) {
    canvas->ClipRect(skity::Rect::MakeLTRB(100, 100, 200, 200));
    canvas->DrawPaint(paint);
    skity::example::basic::draw_canvas(canvas.get());
  }
}
BENCHMARK(BM_SWExampleUnpremulAlphaWithClip)->Unit(benchmark::kMicrosecond);

static void BM_SWRasterBigTriangle(benchmark::State& state) {
  skity::Bitmap bitmap(1000, 800, skity::AlphaType::kUnpremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap);
  skity::Path path;
  path.MoveTo(500, 0);
  path.LineTo(0, 800);
  path.LineTo(1000, 800);
  path.Close();

  for (auto _ : state) {
    skity::SWRaster raster;
    raster.RastePath(path, skity::Matrix{});
  }
}
BENCHMARK(BM_SWRasterBigTriangle)->Unit(benchmark::kMicrosecond);

static void BM_SWRasterStar(benchmark::State& state) {
  skity::Bitmap bitmap(1000, 800, skity::AlphaType::kUnpremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap);
  skity::Path star1;
  star1.MoveTo(100, 10);
  star1.LineTo(40, 180);
  star1.LineTo(190, 60);
  star1.LineTo(10, 60);
  star1.LineTo(160, 180);
  star1.Close();

  skity::Path star2 = star1;
  star2.SetFillType(skity::Path::PathFillType::kEvenOdd);

  for (auto _ : state) {
    skity::SWRaster raster1;
    raster1.RastePath(star1, skity::Matrix{});
    skity::SWRaster raster2;
    raster2.RastePath(star2, skity::Matrix{});
  }
}
BENCHMARK(BM_SWRasterStar)->Unit(benchmark::kMicrosecond);

// 400 small triangles: 1200 line edges, so building and sorting the edges
// weighs as much as the scan.
static void BM_SWRasterPolygons(benchmark::State& state) {
  skity::Path path;
  for (int i = 0; i < 400; i++) {
    const float x = (i % 20) * 50.f + 5.f;
    const float y = (i / 20) * 40.f + 5.f;
    path.MoveTo(x, y).LineTo(x + 40.f, y + 10.f).LineTo(x + 10.f, y + 30.f);
    path.Close();
  }

  for (auto _ : state) {
    skity::SWRaster raster;
    raster.RastePath(path, skity::Matrix{});
  }
}
BENCHMARK(BM_SWRasterPolygons)->Unit(benchmark::kMicrosecond);

// 100 circles of four conics, about 1600 quad edges after the conversion.
static void BM_SWRasterCircles(benchmark::State& state) {
  skity::Path path;
  for (int i = 0; i < 100; i++) {
    path.AddCircle((i % 10) * 50.f + 25.f, (i / 10) * 50.f + 25.f, 20.f);
  }

  for (auto _ : state) {
    skity::SWRaster raster;
    raster.RastePath(path, skity::Matrix{});
  }
}
BENCHMARK(BM_SWRasterCircles)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawBigImage(benchmark::State& state) {
  skity::Bitmap bitmap1(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas1 = skity::Canvas::MakeSoftwareCanvas(&bitmap1);

  skity::Paint paint;
  paint.SetColor(skity::Color_WHITE);
  canvas1->DrawPaint(paint);
  skity::example::basic::draw_canvas(canvas1.get());

  skity::Bitmap bitmap2(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas2 = skity::Canvas::MakeSoftwareCanvas(&bitmap2);
  std::shared_ptr<skity::Image> image =
      skity::Image::MakeImage(bitmap1.GetPixmap());

  for (auto _ : state) {
    canvas2->DrawImage(image,
                       skity::Rect::MakeWH(image->Width(), image->Height()));
  }
}
BENCHMARK(BM_SWDrawBigImage)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawBigImageLinear(benchmark::State& state) {
  skity::Bitmap bitmap1(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas1 = skity::Canvas::MakeSoftwareCanvas(&bitmap1);

  skity::Paint paint;
  paint.SetColor(skity::Color_WHITE);
  canvas1->DrawPaint(paint);
  skity::example::basic::draw_canvas(canvas1.get());

  skity::Bitmap bitmap2(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas2 = skity::Canvas::MakeSoftwareCanvas(&bitmap2);
  std::shared_ptr<skity::Image> image =
      skity::Image::MakeImage(bitmap1.GetPixmap());

  skity::SamplingOptions options{skity::FilterMode::kLinear,
                                 skity::MipmapMode::kNone};

  for (auto _ : state) {
    canvas2->DrawImage(
        image, skity::Rect::MakeWH(image->Width(), image->Height()), options);
  }
}
BENCHMARK(BM_SWDrawBigImageLinear)->Unit(benchmark::kMicrosecond);

static void DrawBigImageWithBlur(
    benchmark::State& state,
    const skity::SoftwareCanvasOptions& canvas_options = {}) {
  skity::Bitmap bitmap1(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas1 = skity::Canvas::MakeSoftwareCanvas(&bitmap1);

  skity::Paint paint;
  paint.SetColor(skity::Color_WHITE);
  canvas1->DrawPaint(paint);
  skity::example::basic::draw_canvas(canvas1.get());

  skity::Bitmap bitmap2(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas2 = skity::Canvas::MakeSoftwareCanvas(&bitmap2, canvas_options);
  std::shared_ptr<skity::Image> image =
      skity::Image::MakeImage(bitmap1.GetPixmap());
  auto mask_filter = skity::MaskFilter::MakeBlur(skity::BlurStyle::kNormal, 20);
  paint.SetMaskFilter(mask_filter);
  for (auto _ : state) {
    canvas2->DrawImage(
        image, skity::Rect::MakeWH(image->Width(), image->Height()), &paint);
  }
}
static void BM_SWDrawBigImageWithBlur(benchmark::State& state) {
  DrawBigImageWithBlur(state);
}
BENCHMARK(BM_SWDrawBigImageWithBlur)->Unit(benchmark::kMicrosecond);

#ifdef SKITY_SW_ACCEL
// The blur of a masked image draw is a filter: the scalar arm reaches it
// through the canvas settings the filter is handed.
static void BM_SWDrawBigImageWithBlurLegacy(benchmark::State& state) {
  DrawBigImageWithBlur(state, kLegacyCanvas);
}
BENCHMARK(BM_SWDrawBigImageWithBlurLegacy)->Unit(benchmark::kMicrosecond);

// The two blur passes on their own: 512x512, radius 20, through the
// accelerator and through the scalar passes of the same binary.
static void RunStackBlur(benchmark::State& state,
                         const skity::SWFilterContext& ctx) {
  skity::Bitmap src(512, 512, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&src);
  skity::Paint bg;
  bg.SetColor(skity::Color_WHITE);
  canvas->DrawPaint(bg);
  skity::example::basic::draw_canvas(canvas.get());

  skity::Bitmap dst(512, 512, skity::AlphaType::kPremul_AlphaType);
  for (auto _ : state) {
    skity::SWStackBlur(&src, &dst, 20).Blur(ctx);
  }
}

static void BM_SWStackBlur(benchmark::State& state) {
  RunStackBlur(state, skity::SWFilterContext{true, 1});
}
BENCHMARK(BM_SWStackBlur)->Unit(benchmark::kMicrosecond);

static void BM_SWStackBlurLegacy(benchmark::State& state) {
  RunStackBlur(state, kLegacyFilter);
}
BENCHMARK(BM_SWStackBlurLegacy)->Unit(benchmark::kMicrosecond);
#endif

// A shape with a drop shadow: the layer is blurred, tinted into the shadow
// color and composited twice per draw.
static void DrawPathWithDropShadow(
    benchmark::State& state,
    const skity::SoftwareCanvasOptions& canvas_options = {}) {
  skity::Bitmap bitmap(440, 340, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap, canvas_options);
  skity::Paint paint;
  paint.SetAntiAlias(true);
  paint.SetColor(skity::ColorSetARGB(255, 40, 90, 200));
  paint.SetImageFilter(skity::ImageFilters::DropShadow(
      4.f, 6.f, 8.f, 8.f, skity::ColorSetARGB(160, 20, 40, 60), nullptr));
  skity::Path path;
  path.AddRect(skity::Rect::MakeXYWH(20.f, 20.f, 400.f, 300.f));
  for (auto _ : state) {
    canvas->DrawPath(path, paint);
  }
}

static void BM_SWDrawPathWithDropShadow(benchmark::State& state) {
  DrawPathWithDropShadow(state);
}
BENCHMARK(BM_SWDrawPathWithDropShadow)->Unit(benchmark::kMicrosecond);

#ifdef SKITY_SW_ACCEL
static void BM_SWDrawPathWithDropShadowLegacy(benchmark::State& state) {
  DrawPathWithDropShadow(state, kLegacyCanvas);
}
BENCHMARK(BM_SWDrawPathWithDropShadowLegacy)->Unit(benchmark::kMicrosecond);
#endif

// A square through erode / dilate: the draw rasterizes the enlarged bounds
// and runs the two passes of the morphology. Radius 3 takes the small-window
// sweep of the kernels, radius 15 the doubling levels.
static void RunMorphologyScene(
    benchmark::State& state, float radius, bool dilate,
    const skity::SoftwareCanvasOptions& canvas_options = {}) {
  skity::Bitmap bitmap(256, 256, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap, canvas_options);
  skity::Paint bg;
  bg.SetColor(skity::Color_WHITE);
  canvas->DrawPaint(bg);
  skity::Paint paint;
  paint.SetColor(skity::ColorSetARGB(255, 200, 40, 80));
  paint.SetImageFilter(dilate ? skity::ImageFilters::Dilate(radius, radius)
                              : skity::ImageFilters::Erode(radius, radius));
  for (auto _ : state) {
    canvas->DrawRect(skity::Rect::MakeXYWH(28, 28, 200, 200), paint);
  }
}

static void BM_SWMorphDilateR3(benchmark::State& state) {
  RunMorphologyScene(state, 3.f, true);
}
BENCHMARK(BM_SWMorphDilateR3)->Unit(benchmark::kMicrosecond);

static void BM_SWMorphDilateR15(benchmark::State& state) {
  RunMorphologyScene(state, 15.f, true);
}
BENCHMARK(BM_SWMorphDilateR15)->Unit(benchmark::kMicrosecond);

static void BM_SWMorphErodeR15(benchmark::State& state) {
  RunMorphologyScene(state, 15.f, false);
}
BENCHMARK(BM_SWMorphErodeR15)->Unit(benchmark::kMicrosecond);

#ifdef SKITY_SW_ACCEL
static void BM_SWMorphDilateR3Legacy(benchmark::State& state) {
  RunMorphologyScene(state, 3.f, true, kLegacyCanvas);
}
BENCHMARK(BM_SWMorphDilateR3Legacy)->Unit(benchmark::kMicrosecond);

static void BM_SWMorphDilateR15Legacy(benchmark::State& state) {
  RunMorphologyScene(state, 15.f, true, kLegacyCanvas);
}
BENCHMARK(BM_SWMorphDilateR15Legacy)->Unit(benchmark::kMicrosecond);

static void BM_SWMorphErodeR15Legacy(benchmark::State& state) {
  RunMorphologyScene(state, 15.f, false, kLegacyCanvas);
}
BENCHMARK(BM_SWMorphErodeR15Legacy)->Unit(benchmark::kMicrosecond);
#endif

// An image under a matrix color filter: the filter is a row stage between
// the fetch and the blend with the accelerator, a per-pixel call without.
static void DrawImageWithColorFilter(
    benchmark::State& state,
    const skity::SoftwareCanvasOptions& canvas_options = {}) {
  skity::Bitmap bitmap(256, 256, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap, canvas_options);
  skity::Paint bg;
  bg.SetColor(skity::Color_WHITE);
  canvas->DrawPaint(bg);
  skity::example::basic::draw_canvas(canvas.get());
  auto image = skity::Image::MakeImage(bitmap.GetPixmap());

  const float matrix[20] = {0.7f,  -0.2f, 0.1f,  0.f,  10.f,  -0.3f, 0.9f,
                            -0.1f, 0.f,   -20.f, 0.1f, -0.2f, 0.8f,  0.1f,
                            5.f,   0.f,   0.f,   0.f,  1.f,   0.f};
  skity::Paint paint;
  paint.SetColorFilter(skity::ColorFilters::Matrix(matrix));
  for (auto _ : state) {
    canvas->DrawImage(image, skity::Rect::MakeXYWH(28, 28, 200, 200),
                      skity::SamplingOptions{skity::FilterMode::kLinear,
                                             skity::MipmapMode::kNone},
                      &paint);
  }
}

static void BM_SWImageColorFilter(benchmark::State& state) {
  DrawImageWithColorFilter(state);
}
BENCHMARK(BM_SWImageColorFilter)->Unit(benchmark::kMicrosecond);

#ifdef SKITY_SW_ACCEL
static void BM_SWImageColorFilterLegacy(benchmark::State& state) {
  DrawImageWithColorFilter(state, kLegacyCanvas);
}
BENCHMARK(BM_SWImageColorFilterLegacy)->Unit(benchmark::kMicrosecond);
#endif

// A square through an outer blur mask filter: the layer is blurred, then
// the style pass clears whatever the square covers.
static void DrawRectWithOuterBlur(
    benchmark::State& state,
    const skity::SoftwareCanvasOptions& canvas_options = {}) {
  skity::Bitmap bitmap(256, 256, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap, canvas_options);
  skity::Paint bg;
  bg.SetColor(skity::Color_WHITE);
  canvas->DrawPaint(bg);
  skity::Paint paint;
  paint.SetColor(skity::ColorSetARGB(255, 200, 40, 80));
  paint.SetMaskFilter(
      skity::MaskFilter::MakeBlur(skity::BlurStyle::kOuter, 8.f));
  for (auto _ : state) {
    canvas->DrawRect(skity::Rect::MakeXYWH(28, 28, 200, 200), paint);
  }
}

static void BM_SWDrawRectWithOuterBlur(benchmark::State& state) {
  DrawRectWithOuterBlur(state);
}
BENCHMARK(BM_SWDrawRectWithOuterBlur)->Unit(benchmark::kMicrosecond);

#ifdef SKITY_SW_ACCEL
static void BM_SWDrawRectWithOuterBlurLegacy(benchmark::State& state) {
  DrawRectWithOuterBlur(state, kLegacyCanvas);
}
BENCHMARK(BM_SWDrawRectWithOuterBlurLegacy)->Unit(benchmark::kMicrosecond);
#endif

// Down-scaled linear sampling: the fetch costs per pixel, not per source
// image, so a half-size destination isolates the scaled-sampling path from
// the 1:1 blit measured by BM_SWDrawBigImageLinear.
static void BM_SWDrawImageScaledLinear(benchmark::State& state) {
  skity::Bitmap bitmap1(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas1 = skity::Canvas::MakeSoftwareCanvas(&bitmap1);

  skity::Paint paint;
  paint.SetColor(skity::Color_WHITE);
  canvas1->DrawPaint(paint);
  skity::example::basic::draw_canvas(canvas1.get());

  skity::Bitmap bitmap2(500, 400, skity::AlphaType::kPremul_AlphaType);
  auto canvas2 = skity::Canvas::MakeSoftwareCanvas(&bitmap2);
  std::shared_ptr<skity::Image> image =
      skity::Image::MakeImage(bitmap1.GetPixmap());
  skity::SamplingOptions options{skity::FilterMode::kLinear,
                                 skity::MipmapMode::kNone};

  for (auto _ : state) {
    canvas2->DrawImage(image, skity::Rect::MakeWH(500.f, 400.f), options);
  }
}
BENCHMARK(BM_SWDrawImageScaledLinear)->Unit(benchmark::kMicrosecond);

#ifdef SKITY_SW_ACCEL
// Same scaled draw with the SIMD fetch/blend kernels disabled: the legacy
// scalar sampler + per-pixel blend runs in the same binary. Compare against
// BM_SWDrawImageScaledLinear for the accelerator's end-to-end effect.
static void BM_SWDrawImageScaledLinearLegacy(benchmark::State& state) {
  skity::Bitmap bitmap1(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas1 = skity::Canvas::MakeSoftwareCanvas(&bitmap1);

  skity::Paint paint;
  paint.SetColor(skity::Color_WHITE);
  canvas1->DrawPaint(paint);
  skity::example::basic::draw_canvas(canvas1.get());

  skity::Bitmap bitmap2(500, 400, skity::AlphaType::kPremul_AlphaType);
  auto canvas2 = skity::Canvas::MakeSoftwareCanvas(&bitmap2, kLegacyCanvas);
  std::shared_ptr<skity::Image> image =
      skity::Image::MakeImage(bitmap1.GetPixmap());
  skity::SamplingOptions options{skity::FilterMode::kLinear,
                                 skity::MipmapMode::kNone};

  for (auto _ : state) {
    canvas2->DrawImage(image, skity::Rect::MakeWH(500.f, 400.f), options);
  }
}
BENCHMARK(BM_SWDrawImageScaledLinearLegacy)->Unit(benchmark::kMicrosecond);

// A 512x512 scene image multiplied over a copy of itself, 1:1 and linear:
// the fetch goes through the kernels and the blend through the Multiply
// engine; the _Legacy arm runs the scalar sampler and blend per pixel.
static void DrawImageMultiply(benchmark::State& state,
                              const skity::SoftwareCanvasOptions& options,
                              bool color_filter = false) {
  skity::Bitmap source(512, 512, skity::AlphaType::kPremul_AlphaType);
  auto source_canvas = skity::Canvas::MakeSoftwareCanvas(&source);
  source_canvas->Clear(skity::Color_WHITE);
  skity::example::basic::draw_canvas(source_canvas.get());
  std::shared_ptr<skity::Image> image =
      skity::Image::MakeImage(source.GetPixmap());

  skity::Bitmap target(512, 512, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&target, options);
  canvas->DrawImage(image, skity::Rect::MakeWH(512.f, 512.f));
  skity::Paint paint;
  paint.SetBlendMode(skity::BlendMode::kMultiply);
  if (color_filter) {
    // A blend filter: the kernels composite it over each row themselves.
    paint.SetColorFilter(skity::ColorFilters::Blend(
        skity::ColorSetARGB(180, 60, 140, 220), skity::BlendMode::kSrcATop));
  }
  skity::SamplingOptions sampling{skity::FilterMode::kLinear,
                                  skity::MipmapMode::kNone};
  for (auto _ : state) {
    canvas->DrawImage(image, skity::Rect::MakeWH(512.f, 512.f), sampling,
                      &paint);
  }
}

static void BM_SWDrawImageMultiply(benchmark::State& state) {
  DrawImageMultiply(state, {});
}
BENCHMARK(BM_SWDrawImageMultiply)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawImageMultiplyLegacy(benchmark::State& state) {
  DrawImageMultiply(state, kLegacyCanvas);
}
BENCHMARK(BM_SWDrawImageMultiplyLegacy)->Unit(benchmark::kMicrosecond);

// The same draw under a blend color filter: the row is filtered through the
// solid kernels before the blend; the _Legacy arm filters per pixel.
static void BM_SWDrawImageMultiplyColorFilter(benchmark::State& state) {
  DrawImageMultiply(state, {}, true);
}
BENCHMARK(BM_SWDrawImageMultiplyColorFilter)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawImageMultiplyColorFilterLegacy(benchmark::State& state) {
  DrawImageMultiply(state, kLegacyCanvas, true);
}
BENCHMARK(BM_SWDrawImageMultiplyColorFilterLegacy)
    ->Unit(benchmark::kMicrosecond);

// The 1:1 draw of BM_SWDrawBigImage with the kernels disabled, for the
// accelerator's end-to-end effect on a plain blit.
static void BM_SWDrawBigImageLegacy(benchmark::State& state) {
  skity::Bitmap bitmap1(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas1 = skity::Canvas::MakeSoftwareCanvas(&bitmap1);

  skity::Paint paint;
  paint.SetColor(skity::Color_WHITE);
  canvas1->DrawPaint(paint);
  skity::example::basic::draw_canvas(canvas1.get());

  skity::Bitmap bitmap2(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas2 = skity::Canvas::MakeSoftwareCanvas(&bitmap2, kLegacyCanvas);
  std::shared_ptr<skity::Image> image =
      skity::Image::MakeImage(bitmap1.GetPixmap());

  for (auto _ : state) {
    canvas2->DrawImage(image,
                       skity::Rect::MakeWH(image->Width(), image->Height()));
  }
}
BENCHMARK(BM_SWDrawBigImageLegacy)->Unit(benchmark::kMicrosecond);
#endif

// Per-draw overhead: ten thousand small shapes stress the fixed cost of one
// draw call (state stack, path conversion, rasterizer setup, brush
// construction, span materialization) rather than pixel throughput.
static void BM_SWDrawManySmallRects(benchmark::State& state) {
  skity::Bitmap bitmap(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap);
  skity::Paint paint;
  paint.SetColor(skity::Color_BLUE);
  paint.SetAntiAlias(true);

  constexpr int kRows = 100;
  constexpr int kCols = 100;
  std::vector<skity::Rect> rects;
  rects.reserve(kRows * kCols);
  for (int r = 0; r < kRows; r++) {
    for (int c = 0; c < kCols; c++) {
      rects.push_back(skity::Rect::MakeXYWH(
          static_cast<float>(c * 10), static_cast<float>(r * 8), 6.f, 5.f));
    }
  }

  for (auto _ : state) {
    for (const skity::Rect& rect : rects) {
      canvas->DrawRect(rect, paint);
    }
  }
  state.SetItemsProcessed(state.iterations() * kRows * kCols);
}
BENCHMARK(BM_SWDrawManySmallRects)->Unit(benchmark::kMicrosecond);

// Ten thousand small images into whole-pixel destination rectangles, 1:1:
// the per-draw overhead of the path an image shader fills.
static void BM_SWDrawManySmallImages(benchmark::State& state) {
  skity::Bitmap bitmap(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap);
  skity::Bitmap tiles(16, 16, skity::AlphaType::kPremul_AlphaType);
  auto tile_canvas = skity::Canvas::MakeSoftwareCanvas(&tiles);
  skity::Paint paint;
  paint.SetColor(skity::ColorSetARGB(255, 230, 20, 60));
  tile_canvas->Clear(skity::ColorSetARGB(255, 20, 200, 60));
  tile_canvas->DrawRect(skity::Rect::MakeXYWH(0.f, 0.f, 8.f, 8.f), paint);
  std::shared_ptr<skity::Image> image =
      skity::Image::MakeImage(tiles.GetPixmap());
  const skity::Rect src = skity::Rect::MakeWH(16.f, 16.f);

  constexpr int kRows = 100;
  constexpr int kCols = 100;
  std::vector<skity::Rect> dsts;
  dsts.reserve(kRows * kCols);
  for (int r = 0; r < kRows; r++) {
    for (int c = 0; c < kCols; c++) {
      dsts.push_back(skity::Rect::MakeXYWH(
          static_cast<float>(c * 10), static_cast<float>(r * 8), 6.f, 5.f));
    }
  }

  for (auto _ : state) {
    for (const skity::Rect& dst : dsts) {
      canvas->DrawImageRect(image, src, dst, skity::SamplingOptions{}, nullptr);
    }
  }
  state.SetItemsProcessed(state.iterations() * kRows * kCols);
}
BENCHMARK(BM_SWDrawManySmallImages)->Unit(benchmark::kMicrosecond);

// Antialiased solid fills: two grids at fractional coordinates, so every rect
// has partial-coverage edge spans around an antialiased interior (`dx`/`dy`
// at zero give whole-pixel edges instead). The
// accelerator used to hand such draws back to the scalar brush as a whole, so
// the _Legacy arms (kernels disabled) are what these fills cost before.
// `gradient` fills the rects with a linear gradient instead of the color:
// those draws used to fall back as a whole in the same way. `color_filter`
// adds a matrix filter, which the scalar path runs once per pixel.
static void DrawAARects(benchmark::State& state, int cols, int rows, float w,
                        float h,
                        const skity::SoftwareCanvasOptions& canvas_options = {},
                        bool gradient = false, bool color_filter = false,
                        float dx = 0.4f, float dy = 0.6f) {
  skity::Bitmap bitmap(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap, canvas_options);
  skity::Paint paint;
  paint.SetColor(skity::Color_BLUE);
  paint.SetAntiAlias(true);
  if (gradient) {
    const skity::Vec4 colors[] = {
        skity::Vec4{0.9f, 0.1f, 0.2f, 1.f},
        skity::Vec4{0.1f, 0.8f, 0.3f, 0.7f},
        skity::Vec4{0.2f, 0.3f, 0.9f, 1.f},
    };
    skity::Point pts[] = {
        skity::Point{0.f, 0.f, 0.f, 1.f},
        skity::Point{1000.f, 800.f, 0.f, 1.f},
    };
    paint.SetShader(skity::Shader::MakeLinear(pts, colors, nullptr, 3,
                                              skity::TileMode::kClamp));
  }
  if (color_filter) {
    // Swaps red and blue and lifts the red channel.
    const float matrix[20] = {0.f, 0.f, 1.f, 0.f, 24.f / 255.f, 0.f, 1.f,
                              0.f, 0.f, 0.f, 1.f, 0.f,          0.f, 0.f,
                              0.f, 0.f, 0.f, 0.f, 1.f,          0.f};
    paint.SetColorFilter(skity::ColorFilters::Matrix(matrix));
  }

  std::vector<skity::Rect> rects;
  rects.reserve(static_cast<size_t>(rows) * cols);
  for (int r = 0; r < rows; r++) {
    for (int c = 0; c < cols; c++) {
      rects.push_back(skity::Rect::MakeXYWH(c * (1000.f / cols) + dx,
                                            r * (800.f / rows) + dy, w, h));
    }
  }

  for (auto _ : state) {
    for (const skity::Rect& rect : rects) {
      canvas->DrawRect(rect, paint);
    }
  }
  state.SetItemsProcessed(state.iterations() * rects.size());
}

static void BM_SWDrawManySmallAARects(benchmark::State& state) {
  DrawAARects(state, 100, 100, 6.5f, 5.2f);
}
BENCHMARK(BM_SWDrawManySmallAARects)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawLargeAARects(benchmark::State& state) {
  DrawAARects(state, 10, 8, 96.5f, 96.2f);
}
BENCHMARK(BM_SWDrawLargeAARects)->Unit(benchmark::kMicrosecond);

// A gradient over whole-pixel rectangles: no fast path of its own, the fill
// goes through the path, which a rectangle now skips.
static void BM_SWDrawManySmallIntGradientRects(benchmark::State& state) {
  DrawAARects(state, 100, 100, 6.f, 5.f, {}, true, false, 0.f, 0.f);
}
BENCHMARK(BM_SWDrawManySmallIntGradientRects)->Unit(benchmark::kMicrosecond);

// A solid fill of the whole surface, on its own: every frame starts with one,
// so its fixed cost is not amortized over other draws. `small` is a surface
// where the walk of the surface rectangle costs more than its pixels,
// `translucent` blends instead of overwriting, and `clipped` narrows the fill
// with an integer clip.
static void DrawSolidPaint(benchmark::State& state, int width, int height,
                           uint8_t alpha, bool clipped) {
  skity::Bitmap bitmap(width, height, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap);
  skity::Paint paint;
  paint.SetColor(skity::ColorSetARGB(alpha, 230, 20, 60));
  if (clipped) {
    const float inset = 20.f;
    canvas->ClipRect(skity::Rect::MakeXYWH(inset, inset, width - 2 * inset,
                                           height - 2 * inset));
  }
  for (auto _ : state) {
    canvas->DrawPaint(paint);
    benchmark::ClobberMemory();
  }
}

static void BM_SWDrawPaintSolid(benchmark::State& state) {
  DrawSolidPaint(state, 1000, 800, 255, false);
}
BENCHMARK(BM_SWDrawPaintSolid)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawPaintSolidSmall(benchmark::State& state) {
  DrawSolidPaint(state, 300, 200, 255, false);
}
BENCHMARK(BM_SWDrawPaintSolidSmall)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawPaintSolidSmallTranslucent(benchmark::State& state) {
  DrawSolidPaint(state, 300, 200, 140, false);
}
BENCHMARK(BM_SWDrawPaintSolidSmallTranslucent)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawPaintSolidSmallClipped(benchmark::State& state) {
  DrawSolidPaint(state, 300, 200, 255, true);
}
BENCHMARK(BM_SWDrawPaintSolidSmallClipped)->Unit(benchmark::kMicrosecond);

#ifdef SKITY_SW_ACCEL
static void BM_SWDrawManySmallAARects_Legacy(benchmark::State& state) {
  DrawAARects(state, 100, 100, 6.5f, 5.2f, kLegacyCanvas);
}
BENCHMARK(BM_SWDrawManySmallAARects_Legacy)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawLargeAARects_Legacy(benchmark::State& state) {
  DrawAARects(state, 10, 8, 96.5f, 96.2f, kLegacyCanvas);
}
BENCHMARK(BM_SWDrawLargeAARects_Legacy)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawManySmallAAGradientRects(benchmark::State& state) {
  DrawAARects(state, 100, 100, 6.5f, 5.2f, {}, true);
}
BENCHMARK(BM_SWDrawManySmallAAGradientRects)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawManySmallAAGradientRects_Legacy(benchmark::State& state) {
  DrawAARects(state, 100, 100, 6.5f, 5.2f, kLegacyCanvas, true);
}
BENCHMARK(BM_SWDrawManySmallAAGradientRects_Legacy)
    ->Unit(benchmark::kMicrosecond);

static void BM_SWDrawLargeAAGradientRects(benchmark::State& state) {
  DrawAARects(state, 10, 8, 96.5f, 96.2f, {}, true);
}
BENCHMARK(BM_SWDrawLargeAAGradientRects)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawLargeAAGradientRects_Legacy(benchmark::State& state) {
  DrawAARects(state, 10, 8, 96.5f, 96.2f, kLegacyCanvas, true);
}
BENCHMARK(BM_SWDrawLargeAAGradientRects_Legacy)->Unit(benchmark::kMicrosecond);

// The same fills under a matrix color filter. A solid fill folds the filter
// into its color and a gradient bakes it into a table once per draw, so the
// accelerator arms cost about what the unfiltered fills do; the _Legacy arms
// filter every pixel.
static void BM_SWDrawLargeAARectsWithColorFilter(benchmark::State& state) {
  DrawAARects(state, 10, 8, 96.5f, 96.2f, {}, false, true);
}
BENCHMARK(BM_SWDrawLargeAARectsWithColorFilter)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawLargeAARectsWithColorFilter_Legacy(
    benchmark::State& state) {
  DrawAARects(state, 10, 8, 96.5f, 96.2f, kLegacyCanvas, false, true);
}
BENCHMARK(BM_SWDrawLargeAARectsWithColorFilter_Legacy)
    ->Unit(benchmark::kMicrosecond);

static void BM_SWDrawLargeAAGradientRectsWithColorFilter(
    benchmark::State& state) {
  DrawAARects(state, 10, 8, 96.5f, 96.2f, {}, true, true);
}
BENCHMARK(BM_SWDrawLargeAAGradientRectsWithColorFilter)
    ->Unit(benchmark::kMicrosecond);

static void BM_SWDrawLargeAAGradientRectsWithColorFilter_Legacy(
    benchmark::State& state) {
  DrawAARects(state, 10, 8, 96.5f, 96.2f, kLegacyCanvas, true, true);
}
BENCHMARK(BM_SWDrawLargeAAGradientRectsWithColorFilter_Legacy)
    ->Unit(benchmark::kMicrosecond);
#endif

// Hairlines: every span is a long partially covered run, the shape that
// exercises the partial-coverage kernels (the fused SrcOver one, and the
// staged blend + interpolation of the modes whose kernel is the brush's
// formula). _Legacy = kernels off.
static void DrawHairlines(
    benchmark::State& state, skity::BlendMode mode,
    const skity::SoftwareCanvasOptions& canvas_options = {}) {
  skity::Bitmap bitmap(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap, canvas_options);
  skity::Paint paint;
  paint.SetColor(skity::ColorSetARGB(200, 30, 90, 220));
  paint.SetAntiAlias(true);
  paint.SetBlendMode(mode);

  std::vector<skity::Rect> lines;
  lines.reserve(400);
  for (int r = 0; r < 400; r++) {
    lines.push_back(skity::Rect::MakeXYWH(0.3f, r * 2.f + 0.25f, 999.4f, 0.5f));
  }

  for (auto _ : state) {
    for (const skity::Rect& rect : lines) {
      canvas->DrawRect(rect, paint);
    }
  }
  state.SetItemsProcessed(state.iterations() * lines.size());
}

#define SKITY_BENCH_HAIRLINES(name, mode)                          \
  static void BM_SWSolidHairlines##name(benchmark::State& state) { \
    DrawHairlines(state, skity::BlendMode::mode);                  \
  }                                                                \
  BENCHMARK(BM_SWSolidHairlines##name)->Unit(benchmark::kMicrosecond);

SKITY_BENCH_HAIRLINES(, kSrcOver)
SKITY_BENCH_HAIRLINES(Multiply, kMultiply)

#ifdef SKITY_SW_ACCEL
#define SKITY_BENCH_HAIRLINES_LEGACY(name, mode)                            \
  static void BM_SWSolidHairlines##name##_Legacy(benchmark::State& state) { \
    DrawHairlines(state, skity::BlendMode::mode, kLegacyCanvas);            \
  }                                                                         \
  BENCHMARK(BM_SWSolidHairlines##name##_Legacy)->Unit(benchmark::kMicrosecond);

SKITY_BENCH_HAIRLINES_LEGACY(, kSrcOver)
SKITY_BENCH_HAIRLINES_LEGACY(Multiply, kMultiply)
#endif

// Text through the legacy path-rasterization pipeline (M2-2 replaces it with
// the A8 glyph atlas): per-glyph path load, path rasterization and mask
// blending at a steady state, with the scaler cache warm. The kPlus variant
// takes the staged mask path of the accelerator.
static void DrawTextBlobFill(benchmark::State& state,
                             const skity::SoftwareCanvasOptions& options,
                             skity::BlendMode mode) {
  skity::Bitmap bitmap(1000, 800, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap, options);
  auto typeface = skity::Typeface::GetDefaultTypeface();
  if (typeface == nullptr) {
    state.SkipWithError("no default typeface on this host");
    return;
  }

  skity::Paint paint;
  paint.SetTypeface(typeface);
  paint.SetTextSize(24.f);
  paint.SetAntiAlias(true);
  paint.SetColor(skity::Color_BLACK);
  if (mode != skity::BlendMode::kSrcOver) {
    // A backdrop and a lit color, so the mode has something to blend.
    canvas->Clear(skity::ColorSetARGB(255, 40, 44, 52));
    paint.SetColor(skity::ColorSetARGB(255, 230, 120, 40));
  }
  paint.SetBlendMode(mode);

  skity::TextBlobBuilder builder;
  auto blob =
      builder.BuildTextBlob("Hello software renderer, bench 0123", paint);
  if (!blob) {
    state.SkipWithError("text blob build failed");
    return;
  }

  for (auto _ : state) {
    canvas->DrawTextBlob(blob.get(), 20.f, 64.f, paint);
  }
}

static void BM_SWDrawTextBlobFill(benchmark::State& state) {
  DrawTextBlobFill(state, {}, skity::BlendMode::kSrcOver);
}
BENCHMARK(BM_SWDrawTextBlobFill)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawTextBlobPlus(benchmark::State& state) {
  DrawTextBlobFill(state, {}, skity::BlendMode::kPlus);
}
BENCHMARK(BM_SWDrawTextBlobPlus)->Unit(benchmark::kMicrosecond);

#ifdef SKITY_SW_ACCEL
// The same text on the scalar glyph-mask blend.
static void BM_SWDrawTextBlobFillLegacy(benchmark::State& state) {
  DrawTextBlobFill(state, kLegacyCanvas, skity::BlendMode::kSrcOver);
}
BENCHMARK(BM_SWDrawTextBlobFillLegacy)->Unit(benchmark::kMicrosecond);

static void BM_SWDrawTextBlobPlusLegacy(benchmark::State& state) {
  DrawTextBlobFill(state, kLegacyCanvas, skity::BlendMode::kPlus);
}
BENCHMARK(BM_SWDrawTextBlobPlusLegacy)->Unit(benchmark::kMicrosecond);
#endif

class GradientSpanTest : public skity::GradientColorBrush {
 public:
  GradientSpanTest(skity::Shader::GradientInfo info,
                   skity::Shader::GradientType type)
      : GradientColorBrush(MakeArgs(std::move(info), type)) {}

  ~GradientSpanTest() override = default;

  void TestLoop(float x, float y) { this->CalculateColor(x, y); }

 private:
  // No spans and no target: the benchmark only calls CalculateColor.
  static skity::GradientBrushArgs MakeArgs(skity::Shader::GradientInfo info,
                                           skity::Shader::GradientType type) {
    skity::GradientBrushArgs args;
    args.info = std::move(info);
    args.type = type;
    return args;
  }
};

static void BM_SWGradientSpanBrush(benchmark::State& state) {
  skity::Vec4 colors[] = {
      skity::Vec4{0.f, 1.f, 1.f, 0.f},
      skity::Vec4{0.f, 0.f, 1.f, 1.f},
      skity::Vec4{1.f, 0.f, 0.f, 1.f},
  };
  float positions[] = {0.f, 0.65f, 1.f};

  float blockX = 100.f;
  float blockY = 100.f;

  std::vector<skity::Point> pts = {
      skity::Point{blockX, blockY, 0.f, 1.f},
      skity::Point{blockX + 50, blockY + 100, 0.f, 1.f},
  };

  auto lgs = skity::Shader::MakeLinear(pts.data(), colors, positions, 3,
                                       skity::TileMode::kClamp);

  skity::Shader::GradientInfo info;

  auto type = lgs->AsGradient(&info);

  GradientSpanTest test_brush(info, type);

  for (auto _ : state) {
    for (size_t i = 0; i < 500 * 500; i++) {
      test_brush.TestLoop(105.f, 105.f);
    }
  }
}

BENCHMARK(BM_SWGradientSpanBrush)->Unit(benchmark::kMicrosecond);

// Full-screen gradient fill under an advanced blend mode: rides the staged
// path (fetch kernels into dense color rows, then the per-pixel-src
// engines) when the accelerator is on, and is the scalar gradient brush
// chain end to end without it. The _Legacy arm forces the scalar chain in
// an accelerator build for the side-by-side comparison.
static void BM_SWDrawGradientMultiply(benchmark::State& state) {
  skity::Bitmap bitmap(400, 300, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap);

  skity::Paint bg;
  bg.SetColor(skity::ColorSetARGB(255, 200, 180, 160));
  canvas->DrawPaint(bg);

  skity::Vec4 colors[] = {
      skity::Vec4{0.9f, 0.1f, 0.2f, 1.f},
      skity::Vec4{0.1f, 0.8f, 0.3f, 0.7f},
      skity::Vec4{0.2f, 0.3f, 0.9f, 1.f},
  };
  skity::Point pts[] = {
      skity::Point{0.f, 0.f, 0.f, 1.f},
      skity::Point{400.f, 300.f, 0.f, 1.f},
  };
  skity::Paint paint;
  paint.SetBlendMode(skity::BlendMode::kMultiply);
  paint.SetShader(skity::Shader::MakeLinear(pts, colors, nullptr, 3,
                                            skity::TileMode::kClamp));

  for (auto _ : state) {
    canvas->DrawRect(skity::Rect::MakeWH(400.f, 300.f), paint);
  }
}
BENCHMARK(BM_SWDrawGradientMultiply)->Unit(benchmark::kMicrosecond);

#ifdef SKITY_SW_ACCEL
static void BM_SWDrawGradientMultiplyLegacy(benchmark::State& state) {
  skity::Bitmap bitmap(400, 300, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap, kLegacyCanvas);

  skity::Paint bg;
  bg.SetColor(skity::ColorSetARGB(255, 200, 180, 160));
  canvas->DrawPaint(bg);

  skity::Vec4 colors[] = {
      skity::Vec4{0.9f, 0.1f, 0.2f, 1.f},
      skity::Vec4{0.1f, 0.8f, 0.3f, 0.7f},
      skity::Vec4{0.2f, 0.3f, 0.9f, 1.f},
  };
  skity::Point pts[] = {
      skity::Point{0.f, 0.f, 0.f, 1.f},
      skity::Point{400.f, 300.f, 0.f, 1.f},
  };
  skity::Paint paint;
  paint.SetBlendMode(skity::BlendMode::kMultiply);
  paint.SetShader(skity::Shader::MakeLinear(pts, colors, nullptr, 3,
                                            skity::TileMode::kClamp));

  for (auto _ : state) {
    canvas->DrawRect(skity::Rect::MakeWH(400.f, 300.f), paint);
  }
}
BENCHMARK(BM_SWDrawGradientMultiplyLegacy)->Unit(benchmark::kMicrosecond);

// Sweep and conical gradients end to end: the accel arm runs the vector
// Atan2 / conical kernels through the lookup table, the _Legacy arm the
// scalar per-pixel chain. The fullscreen rect pins the per-pixel fetch cost.
static void RunAngularGradientScene(
    benchmark::State& state, bool sweep,
    const skity::SoftwareCanvasOptions& options) {
  skity::Bitmap bitmap(400, 300, skity::AlphaType::kPremul_AlphaType);
  auto canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap, options);

  skity::Vec4 colors[] = {
      skity::Vec4{0.9f, 0.1f, 0.2f, 1.f},
      skity::Vec4{0.1f, 0.8f, 0.3f, 0.7f},
      skity::Vec4{0.2f, 0.3f, 0.9f, 1.f},
  };
  skity::Paint paint;
  paint.SetAntiAlias(true);
  if (sweep) {
    paint.SetShader(skity::Shader::MakeSweep(200.f, 150.f, 45.f, 315.f, colors,
                                             nullptr, 3,
                                             skity::TileMode::kClamp));
  } else {
    paint.SetShader(skity::Shader::MakeTwoPointConical(
        skity::Point{120.f, 100.f, 0.f, 1.f}, 10.f,
        skity::Point{240.f, 200.f, 0.f, 1.f}, 260.f, colors, nullptr, 3,
        skity::TileMode::kClamp, 0));
  }

  for (auto _ : state) {
    canvas->DrawRect(skity::Rect::MakeWH(400.f, 300.f), paint);
  }
}

#define ANGULAR_GRADIENT_BENCHMARKS(name, sweep)                 \
  static void BM_SWDraw##name(benchmark::State& state) {         \
    RunAngularGradientScene(state, sweep, {});                   \
  }                                                              \
  BENCHMARK(BM_SWDraw##name)->Unit(benchmark::kMicrosecond);     \
                                                                 \
  static void BM_SWDraw##name##Legacy(benchmark::State& state) { \
    RunAngularGradientScene(state, sweep, kLegacyCanvas);        \
  }                                                              \
  BENCHMARK(BM_SWDraw##name##Legacy)->Unit(benchmark::kMicrosecond);

ANGULAR_GRADIENT_BENCHMARKS(SweepGradient, true)
ANGULAR_GRADIENT_BENCHMARKS(ConicalGradient, false)
#endif
