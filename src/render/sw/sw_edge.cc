// Copyright 2006 The Android Open Source Project.
// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/sw/sw_edge.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <utility>

#include "src/geometry/geometry.hpp"
#include "src/geometry/math.hpp"
#include "src/graphic/path_priv.hpp"
#include "src/render/sw/sw_raster.hpp"

namespace skity {

bool SWEdge::SetLine(const Point& p0, const Point& p1) {
  // We must set X/Y using the same way (e.g., times 4, to FDot6, then to Fixed)
  // as Quads. Otherwise the order of the edge might be wrong due to
  // precision limit.
  const int accuracy = kDefaultAccuracy;
  const int multiplier = (1 << kDefaultAccuracy);
  SWFixed x0 = SWFDot6ToFixed(SkScalarToFDot6(p0.x * multiplier)) >> accuracy;
  SWFixed y0 =
      SnapY(SWFDot6ToFixed(SkScalarToFDot6(p0.y * multiplier)) >> accuracy);
  SWFixed x1 = SWFDot6ToFixed(SkScalarToFDot6(p1.x * multiplier)) >> accuracy;
  SWFixed y1 =
      SnapY(SWFDot6ToFixed(SkScalarToFDot6(p1.y * multiplier)) >> accuracy);
  winding = 1;
  SWFDot6 y0y1 = SkFixedToFDot6(y1 - y0);
  // horizontal line
  if (y0y1 == 0) {
    return false;
  }
  SWFDot6 x0x1 = SkFixedToFDot6(x1 - x0);
  SWFixed slope = SWFDot6Div(x0x1, y0y1);

  curve_count = 0;
  curve_shift = 0;
  return UpdateLine(x0, y0, x1, y1, slope);
}

bool SWEdge::SetLineOnLine(double ox0, double oy0, double ox1, double oy1,
                           float ya, float yb) {
  const int accuracy = kDefaultAccuracy;
  const int multiplier = (1 << kDefaultAccuracy);
  SWFixed y0 =
      SnapY(SWFDot6ToFixed(SkScalarToFDot6(ya * multiplier)) >> accuracy);
  SWFixed y1 =
      SnapY(SWFDot6ToFixed(SkScalarToFDot6(yb * multiplier)) >> accuracy);
  winding = 1;
  if (y0 == y1) {
    return false;
  }
  if (y0 > y1) {
    std::swap(y0, y1);
    winding = -1;
  }
  const double slope = (ox1 - ox0) / (oy1 - oy0);
  const double top = static_cast<double>(y0) / SW_Fixed1;
  const double bottom = static_cast<double>(y1) / SW_Fixed1;
  const double x_top = std::fma(top - oy0, slope, ox0);
  const double x_bottom = std::fma(bottom - oy0, slope, ox0);
  auto to_fixed = [](double v) {
    return static_cast<SWFixed>(std::clamp(std::round(v * SW_Fixed1),
                                           static_cast<double>(SW_MinS32),
                                           static_cast<double>(SW_MaxS32)));
  };
  curve_count = 0;
  curve_shift = 0;
  x = upper_x = to_fixed(x_top);
  y = upper_y = y0;
  lower_y = y1;
  dx = to_fixed(slope);
  const SWFDot6 x0x1 = SkFixedToFDot6(to_fixed(x_bottom) - upper_x);
  const SWFDot6 y0y1 = SkFixedToFDot6(y1 - y0);
  dy = (x0x1 == 0 || dx == 0) ? SW_MaxS32 : std::abs(SWFDot6Div(y0y1, x0x1));
  return true;
}

bool SWEdge::UpdateLine(SWFixed x0, SWFixed y0, SWFixed x1, SWFixed y1,
                        SWFixed slope) {
  // We don't chop at y extrema for cubics so the y is not guaranteed to be
  // increasing for them. In that case, we have to swap x/y and negate the
  // winding.
  if (y0 > y1) {
    std::swap(x0, x1);
    std::swap(y0, y1);
    winding = -winding;
  }

  SWFDot6 x0x1 = SkFixedToFDot6(x1 - x0);
  SWFDot6 y0y1 = SkFixedToFDot6(y1 - y0);

  if (y0y1 == 0) {
    return false;
  }

  x = x0;
  y = y0;
  dx = slope;
  dy = (x0x1 == 0 || slope == 0) ? SW_MaxS32 : std::abs(SWFDot6Div(y0y1, x0x1));
  upper_x = x0;
  upper_y = y0;
  lower_y = y1;
  return true;
}

bool SWEdge::CanBeIgnored(const Rect& scan_bounds, SWFixed y0,
                          SWFixed y1) const {
  const int accuracy = kDefaultAccuracy;
  const int multiplier = (1 << kDefaultAccuracy);
  SWFixed start_y =
      SnapY(SWFDot6ToFixed(SkScalarToFDot6(scan_bounds.Top() * multiplier)) >>
            accuracy);
  SWFixed stop_y = SnapY(
      SWFDot6ToFixed(SkScalarToFDot6(scan_bounds.Bottom() * multiplier)) >>
      accuracy);

  if (y0 >= stop_y || y1 <= start_y) {
    return true;
  }

  return false;
}

/*  We store 1<<shift in a (signed) byte, so its maximum value is 1<<6 == 64.
    Note that this limits the number of lines we use to approximate a curve.
    If we need to increase this, we need to store fCurveCount in something
    larger than int8_t.
*/
#define MAX_COEFF_SHIFT 6

static inline SWFDot6 cheap_distance(SWFDot6 dx, SWFDot6 dy) {
  dx = std::abs(dx);
  dy = std::abs(dy);
  // return max + min/2
  return std::max(dx, dy) + (std::min(dx, dy) >> 1);
}

static inline int diff_to_shift(SWFDot6 dx, SWFDot6 dy, int shiftAA = 2) {
  // cheap calc of distance from center of p0-p2 to the center of the curve
  SWFDot6 dist = cheap_distance(dx, dy);

  // shift down dist (it is currently in dot6)
  // down by 3 should give us 1/8 pixel accuracy (assuming our dist is
  // accurate...) this is chosen by heuristic: make it as big as possible (to
  // minimize segments)
  // ... but small enough so that our curves still look smooth
  // When shift > 0, we're using AA and everything is scaled up so we can
  // lower the accuracy.
  dist = (dist + (1 << (2 + shiftAA))) >> (3 + shiftAA);

  // each subdivision (shift value) cuts this dist (error) by 1/4
  return (32 - CLZ(dist)) >> 1;
}

bool SWQuadEdge::SetQuad(const Point pts[3]) {
  SWFDot6 x0, y0, x1, y1, x2, y2;

  float scale = static_cast<float>(1 << (kDefaultAccuracy + 6));
  x0 = static_cast<int>(pts[0].x * scale);
  y0 = static_cast<int>(pts[0].y * scale);
  x1 = static_cast<int>(pts[1].x * scale);
  y1 = static_cast<int>(pts[1].y * scale);
  x2 = static_cast<int>(pts[2].x * scale);
  y2 = static_cast<int>(pts[2].y * scale);

  int w = 1;
  if (y0 > y2) {
    std::swap(x0, x2);
    std::swap(y0, y2);
    w = -1;
  }
  // The decimal part of y0 and y1 is 8 bits, and the decimal part of top and
  // bottom is 2 bits, so if the values ​​​​of top and bottom are less
  // than 1/4, nothing will be drawn.
  int top = SWFDot6Round(y0);
  int bottom = SWFDot6Round(y2);
  if (top == bottom) {
    return false;
  }

  // distance from center of p0-p2 to the center of the curve, it approximately
  // equal to half of the distance from center of p0-p2 to p1.
  SWFDot6 dx = (SWLeftShift(x1, 1) - x0 - x2) >> 2;  // (2 * x1 - x0 - x2) / 4
  SWFDot6 dy = (SWLeftShift(y1, 1) - y0 - y2) >> 2;  // (2 * y1 - y0 - y2) / 4
  int shift = diff_to_shift(dx, dy, kDefaultAccuracy);
  // need at least 1 subdivision for our bias trick
  if (shift == 0) {
    shift = 1;
  } else if (shift > MAX_COEFF_SHIFT) {
    shift = MAX_COEFF_SHIFT;
  }

  winding = w;
  curve_count = 1 << shift;

  /*
   *  We want to reformulate into polynomial form, to make it clear how we
   *  should forward-difference.
   *
   *  p0 (1 - t)^2 + p1 t(1 - t) + p2 t^2 ==> At^2 + Bt + C
   *
   *  A = p0 - 2p1 + p2
   *  B = 2(p1 - p0)
   *  C = p0
   *
   *  Our caller must have constrained our inputs (p0..p2) to all fit into
   *  16.16. However, as seen above, we sometimes compute values that can be
   *  larger (e.g. B = 2*(p1 - p0)). To guard against overflow, we will store
   *  A and B at 1/2 of their actual value, and just apply a 2x scale during
   *  application in updateQuadratic(). Hence we store (shift - 1) in
   *  fCurveShift.
   */
  curve_shift = shift - 1;

  SWFixed A = SWFDot6ToFixedDiv2(x0 - x1 - x1 + x2);  // 1/2 the real value
  SWFixed B = SWFDot6ToFixed(x1 - x0);                // 1/2 the real value

  qx = SWFDot6ToFixed(x0);
  // v = 2At + B
  // if t0 = 0, then v0 = B
  // if t1 = 1/count, then v1 = 2A / count + B
  // so qdx = (v0 + v1) / 2
  //        = A / count + B
  //        = A / 2^shift + B
  //        = B + A >> shift
  qdx = B + (A >> shift);  // biased by shift
  // v = 2At + B
  // if t0 = 0, then v0 = B
  // if t1 = 1/count, then v1 = 2A / count + B
  // so qddx = v1 - v0
  //         = 2A / count
  //         = 2A / 2^shift
  //         = A / 2^(shift-1)
  //         = A >> (shift - 1)
  qddx = A >> (shift - 1);  // biased by shift

  A = SWFDot6ToFixedDiv2(y0 - y1 - y1 + y2);  // 1/2 the real value
  B = SWFDot6ToFixed(y1 - y0);                // 1/2 the real value

  qy = SWFDot6ToFixed(y0);
  qdy = B + (A >> shift);   // biased by shift
  qddy = A >> (shift - 1);  // biased by shift

  q_last_x = SWFDot6ToFixed(x2);
  q_last_y = SWFDot6ToFixed(y2);

  qx >>= kDefaultAccuracy;
  qy >>= kDefaultAccuracy;
  qdx >>= kDefaultAccuracy;
  qdy >>= kDefaultAccuracy;
  qddx >>= kDefaultAccuracy;
  qddy >>= kDefaultAccuracy;
  q_last_x >>= kDefaultAccuracy;
  q_last_y >>= kDefaultAccuracy;
  qy = SnapY(qy);
  q_last_y = SnapY(q_last_y);
  q_first_y = qy;

  snapped_x = qx;
  snapped_y = qy;

  UpdateQuad();

  return true;
}

bool SWQuadEdge::UpdateQuad() {
  int success = 0;  // initialize to fail!
  int count = curve_count;
  SWFixed oldx = qx;
  SWFixed oldy = qy;
  SWFixed dx = qdx;
  SWFixed dy = qdy;
  SWFixed newx, newy, new_snapped_x, new_snapped_y;
  int shift = curve_shift;

  do {
    SWFixed slope;
    if (--count > 0) {
      // newx = oldx + v * t
      newx = oldx + (dx >> shift);
      newy = oldy + (dy >> shift);
      if (std::abs(dy >> shift) >=
          SW_Fixed1 * 2) {  // only snap when dy is large enough
        SWFDot6 diffY = SkFixedToFDot6(newy - snapped_y);
        slope = diffY ? SWFDot6Div(SkFixedToFDot6(newx - snapped_x), diffY)
                      : SW_MaxS32;
        // The precision of new_snapped_y is 1 pixel
        new_snapped_y = std::min<SWFixed>(q_last_y, SWFixedRoundToFixed(newy));
        new_snapped_x = newx - SWFixedMul(slope, newy - new_snapped_y);
      } else {
        // The precision of new_snapped_y is 1/4 pixel
        new_snapped_y = std::min(q_last_y, SnapY(newy));
        new_snapped_x = newx;
        SWFDot6 diffY = SkFixedToFDot6(new_snapped_y - snapped_y);
        slope = diffY ? SWFDot6Div(SkFixedToFDot6(newx - snapped_x), diffY)
                      : SW_MaxS32;
      }
      dx += qddx;
      dy += qddy;
    } else {  // last segment
      newx = q_last_x;
      newy = q_last_y;
      new_snapped_y = newy;
      new_snapped_x = newx;
      SWFDot6 diffY = (newy - snapped_y) >> 10;
      slope = diffY ? SWFDot6Div((newx - snapped_x) >> 10, diffY) : SW_MaxS32;
    }

    if (slope < SW_MaxS32) {
      success = this->UpdateLine(snapped_x, snapped_y, new_snapped_x,
                                 new_snapped_y, slope);
    }
    oldx = newx;
    oldy = newy;
  } while (count > 0 && !success);

  qx = newx;
  qy = newy;
  qdx = dx;
  qdy = dy;
  snapped_x = new_snapped_x;
  snapped_y = new_snapped_y;
  curve_count = count;
  return success;
}

void SWQuadEdge::KeepContinuous() {
  snapped_x = x;
  snapped_y = y;
}

namespace {

// Each halving shrinks a curve by about half, so this many bring any curve
// that reaches the scan bounds into the fixed-point range unless it is more
// than 65536 times larger than the room between those bounds and the range.
constexpr int kMaxQuadSplits = 16;

bool PointInside(const Point& point, const Rect& bounds) {
  return point.x >= bounds.Left() && point.x <= bounds.Right() &&
         point.y >= bounds.Top() && point.y <= bounds.Bottom();
}

// SWQuadEdge::SetQuad shifts each control point, and the step from one control
// point to the next, by the same 18 bits as SWEdge::SetLine.
bool QuadFits(const Point pts[3]) {
  for (int i = 0; i < 3; ++i) {
    if (!PointInside(pts[i], kFixedPointSafeBounds)) {
      return false;
    }
  }
  for (int i = 0; i < 2; ++i) {
    if (std::abs(pts[i + 1].x - pts[i].x) > kFixedPointSafeLimit ||
        std::abs(pts[i + 1].y - pts[i].y) > kFixedPointSafeLimit) {
      return false;
    }
  }
  return true;
}

Point PointAt(const Point& like, float x, float y) {
  Point point = like;
  point.x = x;
  point.y = y;
  return point;
}

// The ratio and the result are computed in double: in float, the point found
// on a line whose ends are 1e9 px away can be pixels off.
Point InterpolateAtY(const Point& a, const Point& b, float y) {
  const double t =
      (static_cast<double>(y) - a.y) / (static_cast<double>(b.y) - a.y);
  return PointAt(
      a, static_cast<float>(std::fma(static_cast<double>(b.x) - a.x, t, a.x)),
      y);
}

Point InterpolateAtX(const Point& a, const Point& b, float x) {
  const double t =
      (static_cast<double>(x) - a.x) / (static_cast<double>(b.x) - a.x);
  return PointAt(
      a, x,
      static_cast<float>(std::fma(static_cast<double>(b.y) - a.y, t, a.y)));
}

// Chop the segment to the vertical range of `bounds`. Portions above or below
// the scan range never produce coverage, so dropping them preserves winding.
bool ClipLineToScanRows(Point* p0, Point* p1, const Rect& bounds) {
  const float top = bounds.Top();
  const float bottom = bounds.Bottom();
  if ((p0->y <= top && p1->y <= top) || (p0->y >= bottom && p1->y >= bottom)) {
    return false;
  }
  if (p0->y < top) {
    *p0 = InterpolateAtY(*p0, *p1, top);
  } else if (p0->y > bottom) {
    *p0 = InterpolateAtY(*p0, *p1, bottom);
  }
  if (p1->y < top) {
    *p1 = InterpolateAtY(*p0, *p1, top);
  } else if (p1->y > bottom) {
    *p1 = InterpolateAtY(*p0, *p1, bottom);
  }
  return true;
}

}  // namespace

// Only lines the fixed-point walk cannot represent are clipped. A line that
// merely crosses the scan bounds stays whole, so the rows it covers do not
// depend on where the clip falls. A clipped line keeps its part inside the
// scan rows, split at the left and right edges. Pieces beyond those edges
// become vertical edges pinned to them, which keeps the winding of the
// clipped-away geometry for every scanline it spans while guaranteeing that no
// edge coordinate leaves the scan bounds.
void SWEdgeBuilder::AddClippedLine(Point p0, Point p1, const Rect& bounds) {
  if (PointInside(p0, kFixedPointSafeBounds) &&
      PointInside(p1, kFixedPointSafeBounds)) {
    const Point line[2] = {p0, p1};
    AddLine(line, bounds);
    return;
  }
  const double ox0 = p0.x, oy0 = p0.y, ox1 = p1.x, oy1 = p1.y;
  if (!ClipLineToScanRows(&p0, &p1, bounds)) {
    return;
  }
  const float left = bounds.Left();
  const float right = bounds.Right();
  if ((p0.x <= left && p1.x <= left) || (p0.x >= right && p1.x >= right)) {
    const float pinned = p0.x <= left ? left : right;
    const Point pinned_points[2] = {PointAt(p0, pinned, p0.y),
                                    PointAt(p1, pinned, p1.y)};
    AddLine(pinned_points, bounds);
    return;
  }
  const bool swapped = p0.x > p1.x;
  const Point a = swapped ? p1 : p0;
  const Point b = swapped ? p0 : p1;
  Point pieces[4];
  int count = 0;
  pieces[count++] = a;
  if (a.x < left && b.x > left) {
    pieces[count++] = InterpolateAtX(a, b, left);
  }
  if (a.x < right && b.x > right) {
    pieces[count++] = InterpolateAtX(a, b, right);
  }
  pieces[count++] = b;
  for (int i = 0; i + 1 < count; ++i) {
    Point u = pieces[i];
    Point v = pieces[i + 1];
    if (v.x <= left) {
      u.x = left;
      v.x = left;
    } else if (u.x >= right) {
      u.x = right;
      v.x = right;
    }
    const Point segment[2] = {swapped ? v : u, swapped ? u : v};
    if (u.x == v.x) {
      AddLine(segment, bounds);
    } else {
      AddLineOnLine(segment, ox0, oy0, ox1, oy1, bounds);
    }
  }
}

// Adds a y-monotonic quad. As with lines, a quad the fixed-point walk can
// represent stays whole. Any other quad is halved until each piece either can
// be represented, and keeps the exact quad walk, or lies wholly above, below
// or beside the scan bounds. A piece above or below adds nothing. A piece
// beside them adds its chord, which AddClippedLine pins to that side: being
// y-monotonic, the piece spans the same rows as its chord with the same
// winding. A piece that still crosses a bound after kMaxQuadSplits halvings
// also adds its chord.
void SWEdgeBuilder::AddClippedQuad(const Point pts[], const Rect& bounds,
                                   int splits) {
  if (QuadFits(pts)) {
    AddQuad(pts, bounds);
    return;
  }
  Rect box;
  if (!box.SetBoundsCheck(pts, 3) ||
      !(box.Bottom() > bounds.Top() && box.Top() < bounds.Bottom())) {
    return;
  }
  if (splits == kMaxQuadSplits || box.Right() <= bounds.Left() ||
      box.Left() >= bounds.Right()) {
    AddClippedLine(pts[0], pts[2], bounds);
    return;
  }
  Point halves[5];
  QuadCoeff::ChopQuadAt(pts, halves, 0.5f);
  AddClippedQuad(halves, bounds, splits + 1);
  AddClippedQuad(&halves[2], bounds, splits + 1);
}

int SWEdgeBuilder::BuildEdges(const Path& path, const Rect& scan_bounds) {
  PathEdgeIter iter(path);
  while (auto e = iter.next()) {
    switch (e.edge) {
      case PathEdgeIter::Edge::kLine: {
        Point line[2] = {ToPoint(e.GetPoint2D(0)), ToPoint(e.GetPoint2D(1))};
        AddClippedLine(line[0], line[1], scan_bounds);
        break;
      }
      case PathEdgeIter::Edge::kQuad: {
        Point quad[3] = {ToPoint(e.GetPoint2D(0)), ToPoint(e.GetPoint2D(1)),
                         ToPoint(e.GetPoint2D(2))};
        Point mono_x[5];
        int n = ChopQuadAtYExtrema(quad, mono_x);
        for (int i = 0; i <= n; i++) {
          this->AddClippedQuad(&mono_x[i * 2], scan_bounds);
        }
        break;
      }
      default:
        break;
    }
  }
  return edges_.size();
}

void SWEdgeBuilder::AddLine(const Point pts[], const Rect& scan_bounds) {
  auto edge = std::make_unique<SWEdge>();
  if (edge->SetLine(pts[0], pts[1]) &&
      !edge->CanBeIgnored(scan_bounds, edge->upper_y, edge->lower_y)) {
    edges_.push_back(std::move(edge));
  }
}

void SWEdgeBuilder::AddLineOnLine(const Point pts[], double ox0, double oy0,
                                  double ox1, double oy1,
                                  const Rect& scan_bounds) {
  auto edge = std::make_unique<SWEdge>();
  if (edge->SetLineOnLine(ox0, oy0, ox1, oy1, pts[0].y, pts[1].y) &&
      !edge->CanBeIgnored(scan_bounds, edge->upper_y, edge->lower_y)) {
    edges_.push_back(std::move(edge));
  }
}

void SWEdgeBuilder::AddQuad(const Point pts[], const Rect& scan_bounds) {
  auto edge = std::make_unique<SWQuadEdge>();
  if (edge->SetQuad(pts) &&
      !edge->CanBeIgnored(scan_bounds, edge->q_first_y, edge->q_last_y)) {
    edges_.push_back(std::move(edge));
  }
}

}  // namespace skity
