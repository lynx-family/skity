// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/sw/sw_raster.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <skity/geometry/matrix.hpp>
#include <skity/geometry/rect.hpp>
#include <skity/graphic/path.hpp>
#include <vector>

namespace {

// A small closed outline with one curve, shaped like a glyph contour.
skity::Path GlyphLikePath() {
  skity::Path path;
  path.MoveTo(1.f, 1.f);
  path.LineTo(9.f, 1.f);
  path.QuadTo(11.f, 5.f, 9.f, 9.f);
  path.LineTo(1.f, 9.f);
  path.Close();
  return path;
}

// Coordinates a 16.16 fixed-point scanline raster can represent after the
// edge builder's extra two accuracy bits.
constexpr int32_t kFixedSafeLimit = 8192;

bool SpansWithin(const std::vector<skity::Span>& spans, int32_t left,
                 int32_t top, int32_t right, int32_t bottom) {
  for (const skity::Span& span : spans) {
    if (span.y < top || span.y >= bottom || span.x < left ||
        span.x + span.len > right || span.len <= 0) {
      return false;
    }
  }
  return true;
}

}  // namespace

TEST(SWRaster, FarOffscreenRotatedPathProducesNoSpansInsideClip) {
  skity::SWRaster raster;
  const skity::Matrix transform =
      skity::Matrix::Translate(8.f, -120000.f) * skity::Matrix::RotateDeg(45.f);
  raster.RastePath(GlyphLikePath(), transform,
                   skity::Rect::MakeWH(1024.f, 768.f));
  EXPECT_TRUE(raster.CurrentSpans().empty());
}

TEST(SWRaster, FarOffscreenRotatedPathWithDefaultCullStaysInFixedRange) {
  skity::SWRaster raster;
  const skity::Matrix transform =
      skity::Matrix::Translate(8.f, -120000.f) * skity::Matrix::RotateDeg(45.f);
  raster.RastePath(GlyphLikePath(), transform);
  EXPECT_TRUE(SpansWithin(raster.CurrentSpans(), -kFixedSafeLimit,
                          -kFixedSafeLimit, kFixedSafeLimit, kFixedSafeLimit));
}

TEST(SWRaster, HugePartiallyVisibleTriangleIsClippedToScanBounds) {
  skity::Path path;
  path.MoveTo(10.f, 10.f);
  path.LineTo(200000.f, 150000.f);
  path.LineTo(-100000.f, 120000.f);
  path.Close();
  skity::SWRaster raster;
  raster.RastePath(path, skity::Matrix{}, skity::Rect::MakeWH(64.f, 64.f));
  EXPECT_FALSE(raster.CurrentSpans().empty());
  EXPECT_TRUE(SpansWithin(raster.CurrentSpans(), 0, 0, 64, 64));
}

TEST(SWRaster, HugeCurvedPathIsClippedToScanBounds) {
  skity::Path path;
  path.MoveTo(-50000.f, 20.f);
  path.QuadTo(30.f, -90000.f, 70000.f, 40.f);
  path.LineTo(20.f, 150000.f);
  path.Close();
  skity::SWRaster raster;
  raster.RastePath(path, skity::Matrix{}, skity::Rect::MakeWH(64.f, 64.f));
  EXPECT_TRUE(SpansWithin(raster.CurrentSpans(), 0, 0, 64, 64));
}

TEST(SWRaster, ClippedVisiblePortionMatchesUnclippedRaster) {
  // A rectangle that extends beyond the clip on every side must cover the
  // whole clip exactly as an equivalent in-range rectangle does.
  skity::Path huge;
  huge.AddRect(skity::Rect::MakeLTRB(-100000.f, -100000.f, 100000.f, 100000.f));
  skity::Path fitted;
  fitted.AddRect(skity::Rect::MakeLTRB(-4.f, -4.f, 20.f, 20.f));
  skity::SWRaster huge_raster;
  huge_raster.RastePath(huge, skity::Matrix{}, skity::Rect::MakeWH(16.f, 16.f));
  skity::SWRaster fitted_raster;
  fitted_raster.RastePath(fitted, skity::Matrix{},
                          skity::Rect::MakeWH(16.f, 16.f));
  std::array<int32_t, 16 * 16> huge_cover{};
  std::array<int32_t, 16 * 16> fitted_cover{};
  const auto accumulate = [](const std::vector<skity::Span>& spans,
                             std::array<int32_t, 16 * 16>& cover) {
    for (const skity::Span& span : spans) {
      for (int32_t x = span.x; x < span.x + span.len; ++x) {
        if (span.y >= 0 && span.y < 16 && x >= 0 && x < 16) {
          cover[static_cast<size_t>(span.y * 16 + x)] += span.cover;
        }
      }
    }
  };
  accumulate(huge_raster.CurrentSpans(), huge_cover);
  accumulate(fitted_raster.CurrentSpans(), fitted_cover);
  EXPECT_EQ(huge_cover, fitted_cover);
  EXPECT_EQ(huge_cover[0], 255);
  EXPECT_EQ(huge_cover[16 * 16 - 1], 255);
}

namespace {

// Coverage of one row-clipped raster, written into `rows`. A row a clip owns
// must hold what the unclipped raster holds there.
void AccumulateClipRows(const skity::Path& path, const skity::Matrix& transform,
                        const skity::Rect& clip,
                        std::vector<std::vector<int32_t>>& rows) {
  skity::SWRaster raster;
  raster.RastePath(path, transform, clip);
  for (const skity::Span& span : raster.CurrentSpans()) {
    ASSERT_GE(span.y, clip.Top());
    ASSERT_LT(span.y, clip.Bottom());
    auto& row = rows[static_cast<size_t>(span.y)];
    for (int32_t x = span.x; x < span.x + span.len; ++x) {
      row[static_cast<size_t>(x)] += span.cover;
    }
  }
}

// Every pixel of the row-clipped rasters must be within `tolerance` (of 255)
// of the unclipped raster.
void ExpectClipsMatchWhole(const skity::Path& path,
                           const skity::Matrix& transform, int32_t size,
                           int32_t rows_per_clip, int32_t tolerance = 0) {
  const auto blank = std::vector<std::vector<int32_t>>(
      static_cast<size_t>(size),
      std::vector<int32_t>(static_cast<size_t>(size)));
  auto whole = blank;
  const float extent = static_cast<float>(size);
  AccumulateClipRows(path, transform, skity::Rect::MakeWH(extent, extent),
                     whole);
  auto clipped = blank;
  for (int32_t top = 0; top < size; top += rows_per_clip) {
    const int32_t bottom = std::min(top + rows_per_clip, size);
    AccumulateClipRows(
        path, transform,
        skity::Rect::MakeLTRB(0.f, static_cast<float>(top), extent,
                              static_cast<float>(bottom)),
        clipped);
  }
  for (int32_t y = 0; y < size; ++y) {
    const auto& expected = whole[static_cast<size_t>(y)];
    const auto& actual = clipped[static_cast<size_t>(y)];
    int32_t max_diff = 0;
    for (size_t x = 0; x < expected.size(); ++x) {
      max_diff = std::max(max_diff, std::abs(expected[x] - actual[x]));
    }
    EXPECT_LE(max_diff, tolerance)
        << "row " << y << " with " << rows_per_clip << " rows per clip";
  }
}

}  // namespace

TEST(SWRaster, RowClipsMatchWholeRasterForSlantedLines) {
  // A line that crosses a clip keeps its own slope instead of restarting at the
  // clip, where the fixed-point slope would round from a different point.
  skity::Path path;
  path.MoveTo(3.3f, 2.7f);
  path.LineTo(91.1f, 13.9f);
  path.LineTo(37.7f, 94.3f);
  path.Close();
  for (const int32_t rows_per_clip : {1, 7, 16, 32}) {
    ExpectClipsMatchWhole(path, skity::Matrix{}, 96, rows_per_clip);
  }
}

TEST(SWRaster, RowClipsMatchWholeRasterForOutOfRangeLines) {
  // Every corner is outside the fixed-point range, so the edges are clipped
  // before they are walked. A clipped piece takes its slope and position from
  // the whole line rather than from where the clip cut it, so the rows a clip
  // owns match the whole raster up to the rounding of the snapped start row.
  skity::Path path;
  path.MoveTo(-19990.f, -25600.f);
  path.LineTo(20027.f, 25600.f);
  path.LineTo(25600.f, -15950.f);
  path.Close();
  for (const int32_t rows_per_clip : {1, 7, 16, 32}) {
    ExpectClipsMatchWhole(path, skity::Matrix{}, 96, rows_per_clip, 1);
  }
}

TEST(SWRaster, RowClipsMatchWholeRasterUnderScaleAndRotation) {
  skity::Path path;
  path.AddRoundRect(skity::Rect::MakeLTRB(4.f, 4.f, 44.f, 30.f), 9.f, 9.f);
  const skity::Matrix transform = skity::Matrix::Translate(48.f, 18.f) *
                                  skity::Matrix::RotateDeg(27.f) *
                                  skity::Matrix::Scale(1.5f, 1.25f);
  for (const int32_t rows_per_clip : {1, 7, 16, 32}) {
    ExpectClipsMatchWhole(path, transform, 128, rows_per_clip);
  }
}

namespace {

// Covered pixels (coverage / 255) in each row of `clip`.
std::vector<double> RowCoverage(const skity::Path& path,
                                const skity::Rect& clip) {
  skity::SWRaster raster;
  raster.RastePath(path, skity::Matrix{}, clip);
  std::vector<double> rows(static_cast<size_t>(clip.Height()), 0.0);
  for (const skity::Span& span : raster.CurrentSpans()) {
    const int32_t row = span.y - static_cast<int32_t>(clip.Top());
    if (row < 0 || row >= static_cast<int32_t>(rows.size())) {
      ADD_FAILURE() << "span in row " << span.y << " is outside the clip";
      continue;
    }
    rows[static_cast<size_t>(row)] += span.len * (span.cover / 255.0);
  }
  return rows;
}

// Each row of `clip` must cover what lies right of x = edge_x(y) in that row,
// or left of it when `fill_left` is set, within `tolerance` pixels.
template <typename EdgeX>
void ExpectRowsFollowEdge(const skity::Path& path, const skity::Rect& clip,
                          EdgeX edge_x, bool fill_left, double tolerance) {
  const std::vector<double> rows = RowCoverage(path, clip);
  for (size_t i = 0; i < rows.size(); ++i) {
    const double x = edge_x(clip.Top() + static_cast<double>(i) + 0.5);
    const double width = clip.Width();
    const double left = std::min(width, std::max(0.0, x - clip.Left()));
    EXPECT_NEAR(rows[i], fill_left ? left : width - left, tolerance)
        << "row " << clip.Top() + static_cast<float>(i);
  }
}

}  // namespace

TEST(SWRaster, EdgesUpToTheFixedPointLimitAreDrawn) {
  // 8191 is the largest whole pixel that 32-bit fixed point with 18 fraction
  // bits represents; everything below it must still be drawn in full.
  for (const float at : {8050.f, 8170.f}) {
    skity::Path below;
    below.AddRect(skity::Rect::MakeLTRB(10.f, at, 30.f, at + 20.f));
    skity::Path beside;
    beside.AddRect(skity::Rect::MakeLTRB(at, 10.f, at + 20.f, 30.f));
    double below_cover = 0;
    for (double row : RowCoverage(
             below, skity::Rect::MakeLTRB(0.f, at - 10.f, 64.f, at + 30.f))) {
      below_cover += row;
    }
    double beside_cover = 0;
    for (double row : RowCoverage(
             beside, skity::Rect::MakeLTRB(at - 10.f, 0.f, at + 30.f, 64.f))) {
      beside_cover += row;
    }
    EXPECT_DOUBLE_EQ(below_cover, 400.0) << "rows from " << at;
    EXPECT_DOUBLE_EQ(beside_cover, 400.0) << "columns from " << at;
  }
}

TEST(SWRaster, HugeLineKeepsItsPositionInsideTheClip) {
  // Every corner is far outside the fixed-point range; one edge crosses the
  // clip diagonally from (10, 0) to (60, 64) and the inside lies right of it.
  skity::Path path;
  path.MoveTo(-19990.f, -25600.f);
  path.LineTo(20010.f, 25600.f);
  path.LineTo(25600.f, -15950.f);
  path.Close();
  ExpectRowsFollowEdge(
      path, skity::Rect::MakeWH(64.f, 64.f),
      [](double y) { return -19990.0 + (y + 25600.0) * (40000.0 / 51200.0); },
      false, 0.25);
}

TEST(SWRaster, HugeLineKeepsItsPositionAtAnyMagnitude) {
  // One edge passes near (40, 50) with its ends `reach` pixels away; the other
  // two edges stay far right of the clip, so each row covers what lies right
  // of that edge. Finding where the edge enters the clip must not lose its
  // position to rounding, however far away its ends are.
  for (const double reach : {1e7, 1e9, 1e12}) {
    const float ax = static_cast<float>(40.0 - 0.6 * reach);
    const float ay = static_cast<float>(50.0 - 0.8 * reach);
    const float bx = static_cast<float>(40.0 + 0.6 * reach);
    const float by = static_cast<float>(50.0 + 0.8 * reach);
    skity::Path path;
    path.MoveTo(ax, ay);
    path.LineTo(bx, by);
    path.LineTo(static_cast<float>(40.0 + 1.5 * reach), ay);
    path.Close();
    const double slope =
        (static_cast<double>(bx) - ax) / (static_cast<double>(by) - ay);
    SCOPED_TRACE(reach);
    ExpectRowsFollowEdge(
        path, skity::Rect::MakeWH(96.f, 96.f),
        [&](double y) { return ax + (y - ay) * slope; }, false, 0.25);
  }
}

TEST(SWRaster, TriangleNearFloatMaxCoversItsSideOfTheClip) {
  // The corners are finite, but their differences overflow float. The inside
  // is where x > y.
  skity::Path path;
  path.MoveTo(-3e38f, -3e38f);
  path.LineTo(3e38f, 3e38f);
  path.LineTo(3e38f, -3e38f);
  path.Close();
  ExpectRowsFollowEdge(
      path, skity::Rect::MakeWH(96.f, 96.f), [](double y) { return y; }, false,
      0.25);
}

TEST(SWRaster, HugeCurveKeepsItsShapeInsideTheClip) {
  // The quad (0, -40000) -> (6000, 0) -> (0, 40000) follows
  // x = 3000 (1 - (y / 40000)^2); its ends lie far outside the fixed-point
  // range.
  skity::Path path;
  path.MoveTo(0.f, -40000.f);
  path.QuadTo(6000.f, 0.f, 0.f, 40000.f);
  path.LineTo(-10.f, 40000.f);
  path.LineTo(-10.f, -40000.f);
  path.Close();
  const auto curve_x = [](double y) {
    return 3000.0 * (1.0 - (y / 40000.0) * (y / 40000.0));
  };
  for (const double y : {0.0, 2500.0, -7500.0}) {
    const float left = static_cast<float>(std::floor(curve_x(y))) - 32.f;
    const float top = static_cast<float>(std::floor(y)) - 32.f;
    ExpectRowsFollowEdge(
        path, skity::Rect::MakeLTRB(left, top, left + 64.f, top + 64.f),
        curve_x, true, 0.25);
  }
}

TEST(SWRaster, CurveWithLongControlStepsKeepsItsShape) {
  // Every control point of (-5000, -4000) -> (5000, 0) -> (-5000, 4000) is in
  // range, but each step between them is 10000 px wide, beyond what the
  // fixed-point quad setup represents.
  skity::Path path;
  path.MoveTo(-5000.f, -4000.f);
  path.QuadTo(5000.f, 0.f, -5000.f, 4000.f);
  path.LineTo(-6000.f, 4000.f);
  path.LineTo(-6000.f, -4000.f);
  path.Close();
  const auto curve_x = [](double y) {
    const double t = (y + 4000.0) / 8000.0;
    return -5000.0 + 20000.0 * t * (1.0 - t);
  };
  for (const double y : {0.0, 1000.0, -2000.0}) {
    const float left = static_cast<float>(std::floor(curve_x(y))) - 32.f;
    const float top = static_cast<float>(std::floor(y)) - 32.f;
    ExpectRowsFollowEdge(
        path, skity::Rect::MakeLTRB(left, top, left + 64.f, top + 64.f),
        curve_x, true, 0.5);
  }
}

TEST(SWRaster, NegativeCoordinatesWithDefaultCullAreDrawn) {
  // Without a clip the scan bounds start left of x = 0. Each rectangle covers
  // 200 px; half-covered pixels may round by a fraction of a pixel.
  for (const float left : {-20.f, -0.5f}) {
    skity::Path path;
    path.AddRect(skity::Rect::MakeLTRB(left, 0.f, left + 20.f, 10.f));
    skity::SWRaster raster;
    raster.RastePath(path, skity::Matrix{});
    double cover = 0;
    for (const skity::Span& span : raster.CurrentSpans()) {
      cover += span.len * (span.cover / 255.0);
    }
    EXPECT_NEAR(cover, 200.0, 0.5) << "rect from x = " << left;
  }
}
