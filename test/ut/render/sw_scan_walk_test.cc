// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <skity/geometry/matrix.hpp>
#include <skity/geometry/rect.hpp>
#include <skity/graphic/path.hpp>

#include "src/render/sw/sw_raster.hpp"

namespace {

constexpr int kWidth = 96;
constexpr int kHeight = 32;

struct Row {
  double area = 0;  // Coverage summed over the row, in pixels.
  int covered = 0;  // Columns with any coverage.
};

// Rasterizes the path into a 96 x 32 clip and sums the coverage of each row.
std::array<Row, kHeight> Raster(const skity::Path& path) {
  skity::SWRaster raster;
  raster.RastePath(path, skity::Matrix{},
                   skity::Rect::MakeWH(static_cast<float>(kWidth),
                                       static_cast<float>(kHeight)));
  std::array<Row, kHeight> rows;
  std::array<std::array<int, kWidth>, kHeight> alpha = {};
  for (const auto& span : raster.CurrentSpans()) {
    EXPECT_GE(span.y, 0);
    EXPECT_LT(span.y, kHeight);
    EXPECT_GE(span.x, 0);
    EXPECT_LE(span.x + span.len, kWidth);
    if (span.y < 0 || span.y >= kHeight) {
      continue;
    }
    for (int x = std::max(span.x, 0); x < std::min(span.x + span.len, kWidth);
         ++x) {
      alpha[span.y][x] += span.cover;
    }
  }
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      rows[y].area += alpha[y][x] / 255.0;
      rows[y].covered += alpha[y][x] > 0 ? 1 : 0;
    }
  }
  return rows;
}

void ExpectOnlyRowCovered(const std::array<Row, kHeight>& rows, int only) {
  for (int y = 0; y < kHeight; ++y) {
    if (y != only) {
      EXPECT_EQ(rows[y].covered, 0) << "row " << y;
    }
  }
}

}  // namespace

// The right edge of a half-pixel sliver enters the clip from its left within
// one scan step: x = -100 at y = 10 and x = 300 at y = 10.5. Inside the clip
// the sliver covers 0.25 + (96 - x) / 800 of column x, 30.24 pixels in all.
TEST(SWScanWalk, RightEdgeEnteringTheClipKeepsItsStep) {
  skity::Path path;
  path.MoveTo(-100, 10).LineTo(300, 10.5f).LineTo(-100, 10.5f).Close();

  auto rows = Raster(path);

  EXPECT_EQ(rows[10].covered, kWidth);
  EXPECT_NEAR(rows[10].area, 30.24, 1.0);
  ExpectOnlyRowCovered(rows, 10);
}

// The mirror case: the left edge enters the clip from its right, from
// x = 200 at y = 10 to x = -200 at y = 10.5. Column x is covered for
// 0.25 + x / 800 of the row, 29.76 pixels in all.
TEST(SWScanWalk, LeftEdgeEnteringTheClipKeepsItsStep) {
  skity::Path path;
  path.MoveTo(200, 10).LineTo(-200, 10.5f).LineTo(200, 10.5f).Close();

  auto rows = Raster(path);

  EXPECT_EQ(rows[10].covered, kWidth);
  EXPECT_NEAR(rows[10].area, 29.76, 1.0);
  ExpectOnlyRowCovered(rows, 10);
}

// A steep right edge, x = y - 15.5, enters the clip half way down row 15.
// Row 15 holds the triangle below the entry point (0.125 pixels) and row 16
// the next full trapezoid (1 pixel).
TEST(SWScanWalk, EdgeEnteringMidRowCoversItsTriangle) {
  skity::Path path;
  path.MoveTo(-5.5f, 10).LineTo(16.5f, 32).LineTo(-5.5f, 32).Close();

  auto rows = Raster(path);

  EXPECT_GT(rows[15].covered, 0);
  EXPECT_NEAR(rows[15].area, 0.125, 0.06);
  EXPECT_NEAR(rows[16].area, 1.0, 0.06);
  for (int y = 0; y < 15; ++y) {
    EXPECT_EQ(rows[y].covered, 0) << "row " << y;
  }
}

// The right edge leaves the clip to its left within one step: x = 100 at
// y = 10 and x = -8000 at y = 10.5. Inside the clip the shape is a thin
// wedge of (100 - x) / 16200 per column, 0.31 pixels in all; clamping only
// the ends of the edge would cover a 24-pixel triangle.
TEST(SWScanWalk, EdgeLeavingTheClipCoversOnlyItsArea) {
  skity::Path path;
  path.MoveTo(100, 10).LineTo(-8000, 10.5f).LineTo(-8000, 10).Close();

  auto rows = Raster(path);

  EXPECT_LT(rows[10].area, 1.0);
  ExpectOnlyRowCovered(rows, 10);
}
