// Copyright 2006 The Android Open Source Project.
// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SRC_RENDER_SW_SW_EDGE_HPP
#define SRC_RENDER_SW_SW_EDGE_HPP

#include <memory>
#include <skity/geometry/matrix.hpp>
#include <skity/graphic/color.hpp>
#include <skity/graphic/path.hpp>
#include <vector>

#include "src/render/sw/sw_subpixel.hpp"

namespace skity {

struct SWEdge {
  SWEdge* prev;
  SWEdge* next;

  SWFixed x;
  SWFixed y;
  SWFixed dx;
  SWFixed dy;
  SWFixed upper_x;
  SWFixed upper_y;
  SWFixed lower_y;

  int8_t curve_count;
  uint8_t curve_shift;
  int8_t winding;

  static const int kDefaultAccuracy = 2;

  // Coordinates convert through FDot6 x4 and a 10-bit shift before the
  // accuracy shift, so they have to stay within this range.
  static constexpr float kMaxCoord = 8191.f;

  static inline SWFixed SnapY(SWFixed y) {
    const int accuracy = kDefaultAccuracy;
    // Keep 2 bits as decimal after rounding, so precision is 1/4.
    return ((unsigned)y + (SW_Fixed1 >> (accuracy + 1))) >>
           (16 - accuracy) << (16 - accuracy);
  }

  inline void GoY(SWFixed dst_y) {
    if (dst_y == y + SW_Fixed1) {
      x = x + dx;
      y = dst_y;
    } else if (y != dst_y) {
      x = upper_x + SWFixedMul(dx, y - upper_y);
      y = dst_y;
    }
  }

  // The value of y_shift here may be 0, 1 or 2, which means that y increases
  // by 1, 1/2 or 1/4 respectively.
  inline void GoY(SWFixed dst_y, int y_shift) {
    y = dst_y;
    x += dx >> y_shift;
  }

  bool SetLine(const Point& p0, const Point& p1);
  bool UpdateLine(SWFixed x0, SWFixed y0, SWFixed x1, SWFixed y1, SWFixed slop);
  bool CanBeIgnored(const Rect& scan_bounds, SWFixed y0, SWFixed y1) const;
};

struct SWQuadEdge : public SWEdge {
  SWFixed qx, qy;
  SWFixed qdx, qdy;
  SWFixed qddx, qddy;
  SWFixed q_first_y;
  SWFixed q_last_x, q_last_y;

  // snap y to integer points in the middle of the curve to accelerate AAA
  // path filling
  SWFixed snapped_x, snapped_y;

  bool SetQuad(const Point pts[3]);

  bool UpdateQuad();

  void KeepContinuous();
};

class SWEdgeBuilder {
 public:
  // Builds the edges of `path` under `transform` in a single pass, turning
  // conics and cubics into quads the way Stroke::QuadPath does, and collects
  // the bounds of the transformed points into GetBounds(): the points of the
  // quad path a two-pass build would have made, empty when one is not
  // finite.
  //
  // Geometry outside `clip`, the range the 16.16 fixed point edges can hold,
  // is clipped to it in float, before the conversion would overflow: the
  // parts left and right of it are folded onto its side boundaries, so every
  // scanline keeps the same winding. Edges inside it are built exactly as
  // they were.
  //
  // Edges entirely outside `ignore_bounds`, any range holding the scan
  // bounds, are not built; the scan bounds themselves are only known after
  // the pass, so DiscardEdgesOutside() narrows the rest.
  int BuildEdges(const Path& path, const Matrix& transform, const Rect& clip,
                 const Rect& ignore_bounds);
  // Drops the built edges that do not reach `scan_bounds`.
  void DiscardEdgesOutside(const Rect& scan_bounds);
  // The bounds collected by the last BuildEdges().
  const Rect& GetBounds() const { return bounds_; }
  // The built edges. They live in the builder's storage and stay valid as
  // long as it does.
  std::vector<SWEdge*>& GetEdges() { return edges_; }

 private:
  void AddLine(const Point pts[2], const Rect& clip, const Rect& ignore_bounds);
  void PushLine(const Point& p0, const Point& p1, const Rect& ignore_bounds);
  void AddQuad(const Point pts[3], const Rect& ignore_bounds);
  void AddQuadInClip(const Point pts[3], const Rect& clip,
                     const Rect& ignore_bounds, int depth);

  // Line and quad edges are allocated in blocks of this many, so a path
  // pays one allocation per block instead of one per edge.
  static constexpr size_t kEdgesPerBlock = 64;
  SWEdge* AllocLine();
  SWQuadEdge* AllocQuad();

  std::vector<std::unique_ptr<SWEdge[]>> line_blocks_;
  size_t line_count_ = 0;
  std::vector<std::unique_ptr<SWQuadEdge[]>> quad_blocks_;
  size_t quad_count_ = 0;
  std::vector<SWEdge*> edges_;
  Rect bounds_ = Rect::MakeEmpty();
};

}  // namespace skity

#endif  // SRC_RENDER_SW_SW_EDGE_HPP
