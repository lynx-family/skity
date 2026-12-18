// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <skity/geometry/matrix.hpp>
#include <skity/geometry/rect.hpp>
#include <skity/graphic/path.hpp>
#include <vector>

#include "src/render/sw/sw_coverage_row_buffer.hpp"
#include "src/render/sw/sw_raster.hpp"

namespace {

using skity::CoverageRowBuffer;
using skity::Span;

constexpr int kLeft = 5;
constexpr int kWidth = 40;
constexpr int kTop = 3;

// CoverageRowBuffer replaced the legacy RealSpanBuilder/SpanBuilder pair as
// the rasterizer's single emission sink. Equivalence to the legacy
// accumulation path was pinned by randomized differential tests while both
// implementations existed; these tests cover the semantics directly.

void ExpectSpanListsEqual(const std::vector<Span>& expected,
                          const std::vector<Span>& actual) {
  ASSERT_EQ(expected.size(), actual.size());
  for (size_t i = 0; i < expected.size(); i++) {
    EXPECT_EQ(expected[i].x, actual[i].x) << "span " << i;
    EXPECT_EQ(expected[i].y, actual[i].y) << "span " << i;
    EXPECT_EQ(expected[i].len, actual[i].len) << "span " << i;
    EXPECT_EQ(expected[i].cover, actual[i].cover) << "span " << i;
  }
}

std::vector<Span> Spans(std::initializer_list<Span> spans) {
  return std::vector<Span>(spans);
}

}  // namespace

TEST(SWCoverageRowBuffer, ClampsCoverageAndMergesEqualRuns) {
  CoverageRowBuffer buffer(kLeft, kWidth, kTop);
  // Overlapping contributions sum up and clamp at 255.
  buffer.AddRun(6, 4, 3, 200);
  buffer.AddRun(7, 4, 1, 200);
  // Equal adjacent coverages coalesce into one run.
  buffer.AddAlphas(10, 4, std::vector<uint8_t>{100, 100, 100, 100}.data(), 4);

  std::vector<Span> spans = buffer.TakeSpans();
  ExpectSpanListsEqual(Spans({Span{6, 4, 1, 200}, Span{7, 4, 1, 255},
                              Span{8, 4, 1, 200}, Span{10, 4, 4, 100}}),
                       spans);
}

TEST(SWCoverageRowBuffer, FlushesRowsInOrderAndClearsDirtyExtent) {
  CoverageRowBuffer buffer(kLeft, kWidth, kTop);
  buffer.AddRun(6, 5, 4, 255);
  // Next row touches a subset of the previous dirty extent; the remainder
  // must not leak between rows.
  buffer.AddRun(7, 6, 1, 90);

  std::vector<Span> spans = buffer.TakeSpans();
  ExpectSpanListsEqual(Spans({Span{6, 5, 4, 255}, Span{7, 6, 1, 90}}), spans);
}

TEST(SWCoverageRowBuffer, ClipsOutOfRangePixels) {
  CoverageRowBuffer buffer(kLeft, kWidth, kTop);
  // Partially outside on the left: [3, 13) keeps [left, 13).
  buffer.AddRun(3, 5, 10, 80);
  // Fully outside.
  buffer.AddRun(kLeft + kWidth, 5, 8, 80);
  // Outside on both sides: [-2, 98) keeps the whole [left, left + width).
  buffer.AddRun(-2, 6, 100, 80);
  // Rows above top are dropped.
  buffer.AddRun(6, kTop - 1, 4, 255);

  std::vector<Span> spans = buffer.TakeSpans();
  ExpectSpanListsEqual(
      Spans({Span{kLeft, 5, 8, 80}, Span{kLeft, 6, kWidth, 80}}), spans);
}

TEST(SWCoverageRowBuffer, MergesDirectRunsWithDenseCoverage) {
  CoverageRowBuffer buffer(kLeft, kWidth, kTop);
  // Partial sub-scanline edges accumulate densely; the opaque interior is a
  // direct run; the flush merges both in ascending x order.
  buffer.AddRun(6, 5, 2, 64);
  buffer.AddDirectRun(8, 5, 4, 255);
  buffer.AddRun(12, 5, 2, 128);
  // Adjacent equal direct runs merge, in AddDirectRun and in the flush.
  buffer.AddDirectRun(20, 5, 2, 255);
  buffer.AddDirectRun(22, 5, 3, 255);

  std::vector<Span> spans = buffer.TakeSpans();
  ExpectSpanListsEqual(Spans({Span{6, 5, 2, 64}, Span{8, 5, 4, 255},
                              Span{12, 5, 2, 128}, Span{20, 5, 5, 255}}),
                       spans);
}

TEST(SWCoverageRowBuffer, OverlappingDirectRunFoldsIntoDenseCoverage) {
  // The walker can deliver a full-alpha direct run and dense sub-scanline
  // coverage for the same pixel within one device row (several sub-scanline
  // steps hit the same edge pixel through different blit paths). The flush
  // must emit one span with the summed coverage: two overlapping spans would
  // blend that pixel twice and darken the output.
  CoverageRowBuffer buffer(kLeft, kWidth, kTop);
  buffer.AddRun(7, 5, 2, 48);         // dense extent [7, 9)
  buffer.AddDirectRun(7, 5, 1, 208);  // overlaps the dense extent -> folds

  auto spans = buffer.TakeSpans();
  ExpectSpanListsEqual(Spans({Span{7, 5, 1, 255}, Span{8, 5, 1, 48}}), spans);

  // Same rule in the reverse order: dense coverage arriving on top of an
  // already-appended direct run folds the run into the accumulator. The
  // summed coverage quantizes per pixel (200 stays, 200+100 clamps to 255).
  CoverageRowBuffer reverse(kLeft, kWidth, kTop);
  reverse.AddDirectRun(7, 5, 2, 200);
  reverse.AddRun(8, 5, 1, 100);
  spans = reverse.TakeSpans();
  ExpectSpanListsEqual(Spans({Span{7, 5, 1, 200}, Span{8, 5, 1, 255}}), spans);

  // AddAlphas folds the same way.
  CoverageRowBuffer with_alphas(kLeft, kWidth, kTop);
  with_alphas.AddDirectRun(7, 5, 2, 200);
  const uint8_t alphas[] = {100, 100};
  with_alphas.AddAlphas(8, 5, alphas, 2);
  spans = with_alphas.TakeSpans();
  ExpectSpanListsEqual(
      Spans({Span{7, 5, 1, 200}, Span{8, 5, 1, 255}, Span{9, 5, 1, 100}}),
      spans);
}

TEST(SWCoverageRowBuffer, EmptyTakeSpans) {
  CoverageRowBuffer buffer(kLeft, kWidth, kTop);
  EXPECT_TRUE(buffer.TakeSpans().empty());
  EXPECT_FALSE(buffer.HasPendingRow());

  buffer.AddRun(6, 5, 2, 10);
  EXPECT_TRUE(buffer.HasPendingRow());
  EXPECT_FALSE(buffer.TakeSpans().empty());
  // A second take yields nothing and the buffer stays usable.
  EXPECT_TRUE(buffer.TakeSpans().empty());
  buffer.AddRun(6, 6, 2, 10);
  EXPECT_EQ(1u, buffer.TakeSpans().size());
}

namespace {

struct PolygonPoint {
  double x;
  double y;
};

// Clips a convex polygon to one side of an axis-aligned line (Sutherland-
// Hodgman). Keeps the points where `axis` (0 for x, 1 for y) is >= `value`
// if `keep_greater`, else the points where it is <= `value`.
std::vector<PolygonPoint> ClipPolygon(const std::vector<PolygonPoint>& polygon,
                                      int axis, double value,
                                      bool keep_greater) {
  auto coord = [axis](const PolygonPoint& p) { return axis == 0 ? p.x : p.y; };
  auto inside = [&](const PolygonPoint& p) {
    return keep_greater ? coord(p) >= value : coord(p) <= value;
  };
  std::vector<PolygonPoint> result;
  for (size_t i = 0; i < polygon.size(); i++) {
    const PolygonPoint& a = polygon[i];
    const PolygonPoint& b = polygon[(i + 1) % polygon.size()];
    if (inside(a)) {
      result.push_back(a);
    }
    if (inside(a) != inside(b)) {
      double t = (value - coord(a)) / (coord(b) - coord(a));
      result.push_back({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t});
    }
  }
  return result;
}

// Exact area of a convex polygon inside the pixel [x, x + 1) x [y, y + 1).
double PixelArea(const std::vector<PolygonPoint>& polygon, int x, int y) {
  std::vector<PolygonPoint> p = ClipPolygon(polygon, 0, x, true);
  p = ClipPolygon(p, 0, x + 1, false);
  p = ClipPolygon(p, 1, y, true);
  p = ClipPolygon(p, 1, y + 1, false);
  double area = 0;
  for (size_t i = 0; i < p.size(); i++) {
    const PolygonPoint& a = p[i];
    const PolygonPoint& b = p[(i + 1) % p.size()];
    area += a.x * b.y - b.x * a.y;
  }
  return std::abs(area) / 2;
}

}  // namespace

TEST(SWRasterCoverage, EdgeCrossingTwoPixelsInPartialRowKeepsItsCoverage) {
  // The top of this parallelogram lies a quarter pixel into row 2 and its
  // bottom a quarter pixel into row 10, so the rasterizer walks those rows in
  // partial sub-rows. In the first sub-row, both slanted sides cross a pixel
  // boundary, so their coverage goes through the two-pixel case of the
  // trapezoid walker.
  const std::vector<PolygonPoint> polygon = {
      {4.875, 2.25}, {30.875, 2.25}, {42.875, 10.25}, {16.875, 10.25}};
  constexpr int kWidth = 48;
  constexpr int kHeight = 12;

  skity::Path path;
  path.MoveTo(polygon[0].x, polygon[0].y);
  for (size_t i = 1; i < polygon.size(); i++) {
    path.LineTo(polygon[i].x, polygon[i].y);
  }
  path.Close();

  skity::SWRaster raster;
  raster.RastePath(path, skity::Matrix{}, skity::Rect::MakeWH(kWidth, kHeight));
  std::vector<int> coverage(kWidth * kHeight, 0);
  for (const Span& span : raster.CurrentSpans()) {
    ASSERT_GE(span.y, 0);
    ASSERT_LT(span.y, kHeight);
    for (int x = span.x; x < span.x + span.len; x++) {
      ASSERT_GE(x, 0);
      ASSERT_LT(x, kWidth);
      coverage[span.y * kWidth + x] += span.cover;
    }
  }

  // Each pixel's coverage must match the exact area of the polygon inside it.
  // The trapezoid walker approximates its triangle areas, so allow a small
  // error; dropping part of a sub-row's coverage costs far more than this.
  constexpr int kTolerance = 2;
  for (int y = 0; y < kHeight; y++) {
    for (int x = 0; x < kWidth; x++) {
      double expected = PixelArea(polygon, x, y) * 255;
      EXPECT_NEAR(coverage[y * kWidth + x], expected, kTolerance)
          << "pixel (" << x << ", " << y << ")";
    }
  }
}
