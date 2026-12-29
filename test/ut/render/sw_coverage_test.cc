// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <vector>

#include "src/render/sw/sw_coverage_row_buffer.hpp"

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

  // A direct run that would merge into the previous one but reaches into the
  // dense extent sums there instead: merging would leave the dense
  // contribution of its pixel out of the sum.
  CoverageRowBuffer merge_into_dense(kLeft, kWidth, kTop);
  merge_into_dense.AddDirectRun(10, 5, 2, 200);
  merge_into_dense.AddRun(12, 5, 2, 100);
  merge_into_dense.AddDirectRun(12, 5, 1, 200);
  spans = merge_into_dense.TakeSpans();
  ExpectSpanListsEqual(
      Spans({Span{10, 5, 2, 200}, Span{12, 5, 1, 255}, Span{13, 5, 1, 100}}),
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

uint32_t NextRandom(uint32_t& state) {
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return state;
}

// One recorded call on the buffer; direct runs use `alpha`, per-pixel
// alphas use `alphas`.
struct CoverageOp {
  enum Kind { kDirect, kRun, kAlphas } kind;
  int32_t x;
  int32_t y;
  int32_t len;
  uint8_t alpha;
  std::vector<uint8_t> alphas;
};

void ApplyOps(CoverageRowBuffer* buffer, const std::vector<CoverageOp>& ops) {
  for (const CoverageOp& op : ops) {
    switch (op.kind) {
      case CoverageOp::kDirect:
        buffer->AddDirectRun(op.x, op.y, op.len, op.alpha);
        break;
      case CoverageOp::kRun:
        buffer->AddRun(op.x, op.y, op.len, op.alpha);
        break;
      case CoverageOp::kAlphas:
        buffer->AddAlphas(op.x, op.y, op.alphas.data(), op.len);
        break;
    }
  }
}

// The buffer's contract as a plain model: every contribution of a row summed
// per pixel (dense coverage and direct runs alike, so an overlap counts
// once), clamped at 255, zeros dropped, and run-length encoded per row. Rows
// ascend and direct runs of a row ascend, as the rasterizer emits them.
std::vector<Span> ModelSpans(const std::vector<CoverageOp>& ops, int left,
                             int width, int top, int rows) {
  std::vector<int> dense(static_cast<size_t>(width) * rows, 0);
  const auto add = [&](int32_t x, int32_t y, int32_t len, int32_t alpha) {
    for (int32_t i = 0; i < len; i++) {
      if (y < top || x + i < left || x + i >= left + width) {
        continue;
      }
      dense[static_cast<size_t>(y - top) * width + (x + i - left)] += alpha;
    }
  };
  int32_t max_y = top - 1;
  for (const CoverageOp& op : ops) {
    if (op.kind == CoverageOp::kDirect && op.y >= top) {
      // Direct runs are in range by contract and skip zero alpha.
      add(op.x, op.y, op.len, op.alpha);
    } else if (op.kind == CoverageOp::kRun) {
      add(op.x, op.y, op.len, op.alpha);
    } else {
      for (int32_t i = 0; i < op.len; i++) {
        add(op.x + i, op.y, 1, op.alphas[static_cast<size_t>(i)]);
      }
    }
    max_y = std::max(max_y, op.y);
  }
  std::vector<Span> spans;
  for (int32_t y = top; y <= max_y; y++) {
    const int* row = dense.data() + static_cast<size_t>(y - top) * width;
    for (int32_t x = 0; x < width;) {
      const int value = row[x];
      if (value == 0) {
        x++;
        continue;
      }
      const int32_t start = x;
      // Clamped coverage: a run continues while the clamped value holds.
      while (x < width && row[x] != 0 && (row[x] >= 255) == (value >= 255) &&
             (value >= 255 || row[x] == value)) {
        x++;
      }
      spans.push_back(Span{left + start, y, x - start,
                           static_cast<int32_t>(value >= 255 ? 255 : value)});
    }
  }
  return spans;
}

// Random streams of direct runs, constant runs and per-pixel alphas over
// rows ascending, on three shapes: a narrow buffer, one as wide as the
// inline dense row, and one wider than it (the heap row). The buffer must
// emit the model's spans.
TEST(SWCoverageRowBuffer, RandomStreamsMatchTheModel) {
  struct Shape {
    int left;
    int width;
    int top;
    int ops;
  };
  const Shape shapes[] = {
      {5, 40, 3, 150}, {0, 1024, 0, 400}, {-7, 1500, 2, 600}};
  uint32_t state = 0x9e3779b9u;
  for (const Shape& shape : shapes) {
    for (int32_t round = 0; round < 30; round++) {
      SCOPED_TRACE(testing::Message()
                   << "width " << shape.width << " round " << round);
      std::vector<CoverageOp> ops;
      int32_t y = shape.top;
      int32_t direct_cursor = shape.left;
      for (int32_t n = 0; n < shape.ops; n++) {
        CoverageOp op;
        op.y = y;
        const uint32_t kind = NextRandom(state) % 10;
        const bool long_run = NextRandom(state) % 7 == 0;
        if (kind < 5) {
          // Direct runs ascend in x, touching or overlapping the previous
          // one by at most a pixel, and stay inside the buffer; one that
          // would run past its right edge is dropped.
          op.kind = CoverageOp::kDirect;
          const int32_t max_len = std::min(long_run ? 200 : 40, shape.width);
          op.len =
              long_run
                  ? 20 + static_cast<int32_t>(
                             NextRandom(state) %
                             static_cast<uint32_t>(max_len - 19))
                  : 1 + static_cast<int32_t>(NextRandom(state) %
                                             static_cast<uint32_t>(max_len));
          op.x =
              direct_cursor + static_cast<int32_t>(NextRandom(state) % 3) - 1;
          if (op.x < shape.left || op.x + op.len > shape.left + shape.width) {
            continue;
          }
          direct_cursor = op.x + op.len;
          op.alpha = static_cast<uint8_t>(
              NextRandom(state) % 4 == 0 ? 255 : 1 + NextRandom(state) % 255);
        } else {
          // Dense coverage lands anywhere, past the buffer's edges too.
          op.kind = kind < 8 ? CoverageOp::kRun : CoverageOp::kAlphas;
          op.len = long_run
                       ? 100 + static_cast<int32_t>(NextRandom(state) % 500)
                       : 1 + static_cast<int32_t>(NextRandom(state) % 60);
          op.x = shape.left - 5 +
                 static_cast<int32_t>(NextRandom(state) %
                                      static_cast<uint32_t>(shape.width + 10));
          op.alpha = static_cast<uint8_t>(1 + NextRandom(state) % 255);
          if (op.kind == CoverageOp::kAlphas) {
            op.alphas.resize(static_cast<size_t>(op.len));
            for (auto& a : op.alphas) {
              a = static_cast<uint8_t>(NextRandom(state) % 256);
            }
          }
        }
        ops.push_back(op);
        if (NextRandom(state) % 6 == 0) {
          // On to the next row, now and then skipping one.
          y += 1 + static_cast<int32_t>(NextRandom(state) % 2);
          direct_cursor = shape.left;
        }
      }

      CoverageRowBuffer buffer(shape.left, shape.width, shape.top);
      ApplyOps(&buffer, ops);
      const std::vector<Span> expect =
          ModelSpans(ops, shape.left, shape.width, shape.top, shape.ops + 4);
      ExpectSpanListsEqual(expect, buffer.TakeSpans());
    }
  }
}
