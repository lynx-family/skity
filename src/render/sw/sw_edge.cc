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

#include "src/geometry/conic.hpp"
#include "src/geometry/cubic.hpp"
#include "src/geometry/geometry.hpp"
#include "src/geometry/math.hpp"
#include "src/graphic/path_priv.hpp"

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

// The scan bound converts like the edges' y. Beyond the coordinate range
// the conversion overflows, and no representable edge reaches such a bound,
// so it becomes the `beyond` limit instead.
static SWFixed ScanBoundToFixed(float value, SWFixed beyond) {
  if (!(std::abs(value) <= SWEdge::kMaxCoord)) {
    return beyond;
  }
  const int accuracy = SWEdge::kDefaultAccuracy;
  const int multiplier = (1 << SWEdge::kDefaultAccuracy);
  return SWEdge::SnapY(SWFDot6ToFixed(SkScalarToFDot6(value * multiplier)) >>
                       accuracy);
}

bool SWEdge::CanBeIgnored(const Rect& scan_bounds, SWFixed y0,
                          SWFixed y1) const {
  const SWFixed start_y = ScanBoundToFixed(scan_bounds.Top(), SW_MinS32);
  const SWFixed stop_y = ScanBoundToFixed(scan_bounds.Bottom(), SW_MaxS32);

  return y0 >= stop_y || y1 <= start_y;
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

bool InsideRect(const Point& p, const Rect& clip) {
  return clip.Left() <= p.x && p.x <= clip.Right() && clip.Top() <= p.y &&
         p.y <= clip.Bottom();
}

// Clips the segment p0-p1 to the vertical range of `clip` and folds the
// parts left and right of it onto its side boundaries. The result is the
// original edge with x clamped to [left, right], as up to three segments
// that keep the original direction, so every scanline crosses the same
// winding. Returns the number of points written, at most four; 0 when the
// segment is horizontal or misses the clip vertically.
int ClipSegment(const Point& p0, const Point& p1, const Rect& clip,
                Point out[4]) {
  if (!std::isfinite(p0.x) || !std::isfinite(p0.y) || !std::isfinite(p1.x) ||
      !std::isfinite(p1.y)) {
    return 0;
  }
  const bool down = p0.y <= p1.y;
  const Point& a = down ? p0 : p1;
  const Point& b = down ? p1 : p0;
  const float top = std::max(a.y, clip.Top());
  const float bottom = std::min(b.y, clip.Bottom());
  if (!(top < bottom)) {
    return 0;
  }

  // x where the segment crosses the clipped top and bottom. In double: the
  // cut points lie on the clip while the ends may be far away, so the
  // difference eats most of a float's precision.
  const double dx = static_cast<double>(b.x) - a.x;
  const double dy = static_cast<double>(b.y) - a.y;
  const double top_d = top;
  const double bottom_d = bottom;
  const double ay = a.y;
  const double x0 = top == a.y ? a.x : a.x + dx * ((top_d - ay) / dy);
  const double x1 = bottom == b.y ? b.x : a.x + dx * ((bottom_d - ay) / dy);

  // Where the segment crosses the sides of the clip, as a fraction of the
  // way from the clipped top to the clipped bottom. The sides are visited
  // in the order the segment runs, so the crossings come out ascending. A
  // segment crosses each side at most once.
  double at[4] = {0., 1.};
  int count = 2;
  const std::array<float, 2> sides =
      x0 < x1 ? std::array<float, 2>{clip.Left(), clip.Right()}
              : std::array<float, 2>{clip.Right(), clip.Left()};
  for (float bound : sides) {
    const double t = (bound - x0) / (x1 - x0);
    if (t > 0. && t < 1.) {
      at[count - 1] = t;
      at[count++] = 1.;
    }
  }

  const double left = clip.Left();
  const double right = clip.Right();
  for (int i = 0; i < count; i++) {
    const double x =
        i == 0 ? x0 : (i == count - 1 ? x1 : x0 + (x1 - x0) * at[i]);
    const double y =
        i == 0
            ? top_d
            : (i == count - 1 ? bottom_d : top_d + (bottom_d - top_d) * at[i]);
    out[i] = Point{static_cast<float>(std::min(std::max(x, left), right)),
                   static_cast<float>(y), 0.f, 1.f};
  }
  if (!down) {
    for (int i = 0; i < count / 2; i++) {
      std::swap(out[i], out[count - 1 - i]);
    }
  }
  return count;
}

}  // namespace

int SWEdgeBuilder::BuildEdges(const Path& path, const Matrix& transform,
                              const Rect& clip, const Rect& ignore_bounds) {
  float min_x = std::numeric_limits<float>::infinity();
  float min_y = std::numeric_limits<float>::infinity();
  float max_x = -std::numeric_limits<float>::infinity();
  float max_y = -std::numeric_limits<float>::infinity();
  bool finite = true;
  // The bounds of the quad path: a point that is not finite leaves them
  // empty, as Path::GetBounds() does.
  const auto grow = [&](const Point& p) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
      finite = false;
      return;
    }
    min_x = std::min(min_x, p.x);
    min_y = std::min(min_y, p.y);
    max_x = std::max(max_x, p.x);
    max_y = std::max(max_y, p.y);
  };
  const auto add_quad = [&](const Point quad[3]) {
    Point mono_x[5];
    int n = ChopQuadAtYExtrema(quad, mono_x);
    for (int i = 0; i <= n; i++) {
      AddQuadInClip(&mono_x[i * 2], clip, ignore_bounds, 0);
    }
  };

  // A move that opens no contour is in the quad path, though no edge carries
  // it. A trailing move is not: Path::Iter, which builds that path, does not
  // report it.
  const auto* verb = path.VerbsBegin();
  const auto* const verbs_stop = path.VerbsEnd();
  const Point* pts = path.Points();
  for (; verb != verbs_stop; verb++) {
    switch (*verb) {
      case Path::Verb::kMove:
        if (verb + 1 != verbs_stop && verb[1] == Path::Verb::kClose) {
          grow(transform * *pts);
        }
        pts += 1;
        break;
      case Path::Verb::kLine:
        pts += 1;
        break;
      case Path::Verb::kQuad:
      case Path::Verb::kConic:
        pts += 2;
        break;
      case Path::Verb::kCubic:
        pts += 3;
        break;
      case Path::Verb::kClose:
      case Path::Verb::kDone:
        break;
    }
  }

  // Where the quad path stands, the start of its next segment: the point
  // the previous segment ended with, which need not be the point the path
  // holds there (a cubic's last piece ends on its evaluated end point).
  Point current;
  PathEdgeIter iter(path);
  while (true) {
    auto e = iter.next();
    if (!e || !finite) {
      break;
    }
    const Point* src = e.points;
    if (e.is_new_contour) {
      current = transform * src[0];
      grow(current);
    }
    switch (e.edge) {
      case PathEdgeIter::Edge::kLine: {
        const Point line[2] = {current, transform * src[1]};
        grow(line[1]);
        if (finite) {
          AddLine(line, clip, ignore_bounds);
        }
        current = line[1];
        break;
      }
      case PathEdgeIter::Edge::kQuad: {
        const Point quad[3] = {current, transform * src[1], transform * src[2]};
        grow(quad[1]);
        grow(quad[2]);
        if (finite) {
          add_quad(quad);
        }
        current = quad[2];
        break;
      }
      case PathEdgeIter::Edge::kConic: {
        // The two quads Stroke::QuadPath makes of it, chopped before the
        // transform so that they match its points.
        const Vec2 conic_pts[3] = {Vec2{src[0]}, Vec2{src[1]}, Vec2{src[2]}};
        Conic conic;
        conic.Set(conic_pts, iter.conicWeight());
        Point points[5];
        conic.ChopIntoQuadsPOW2(points, 1);
        Point quad[5] = {current, {}, {}, {}, {}};
        for (int i = 1; i < 5; i++) {
          quad[i] = transform * points[i];
          grow(quad[i]);
        }
        if (finite) {
          add_quad(&quad[0]);
          add_quad(&quad[2]);
        }
        current = quad[4];
        break;
      }
      case PathEdgeIter::Edge::kCubic: {
        const Vec2 cubic_pts[4] = {Vec2{src[0]}, Vec2{src[1]}, Vec2{src[2]},
                                   Vec2{src[3]}};
        Cubic cubic(cubic_pts[0], cubic_pts[1], cubic_pts[2], cubic_pts[3]);
        // Every piece starts where the previous one ended.
        Point quad[3] = {current, {}, {}};
        for (const auto& q : cubic.ToQuads()) {
          quad[1] = transform * Point{q[1].x, q[1].y, 0.f, 1.f};
          quad[2] = transform * Point{q[2].x, q[2].y, 0.f, 1.f};
          grow(quad[1]);
          grow(quad[2]);
          if (!finite) {
            break;
          }
          add_quad(quad);
          quad[0] = quad[2];
        }
        current = quad[0];
        break;
      }
      default:
        break;
    }
  }

  bounds_ = Rect::MakeEmpty();
  if (finite && min_x <= max_x) {
    bounds_ = Rect::MakeLTRB(min_x, min_y, max_x, max_y);
  }
  return finite ? static_cast<int>(edges_.size()) : 0;
}

void SWEdgeBuilder::DiscardEdgesOutside(const Rect& scan_bounds) {
  // A quad edge carries the rows it spans in its own fields.
  const auto outside = [&](const SWEdge* edge) {
    if (edge->curve_count == 0) {
      return edge->CanBeIgnored(scan_bounds, edge->upper_y, edge->lower_y);
    }
    const auto* quad = static_cast<const SWQuadEdge*>(edge);
    return edge->CanBeIgnored(scan_bounds, quad->q_first_y, quad->q_last_y);
  };
  edges_.erase(std::remove_if(edges_.begin(), edges_.end(), outside),
               edges_.end());
}

void SWEdgeBuilder::AddLine(const Point pts[2], const Rect& clip,
                            const Rect& ignore_bounds) {
  // The common case keeps the original points untouched.
  if (InsideRect(pts[0], clip) && InsideRect(pts[1], clip)) {
    PushLine(pts[0], pts[1], ignore_bounds);
    return;
  }
  Point seg[4];
  const int count = ClipSegment(pts[0], pts[1], clip, seg);
  for (int i = 1; i < count; i++) {
    PushLine(seg[i - 1], seg[i], ignore_bounds);
  }
}

SWEdge* SWEdgeBuilder::AllocLine() {
  const size_t block = line_count_ / kEdgesPerBlock;
  if (block == line_blocks_.size()) {
    line_blocks_.push_back(std::make_unique<SWEdge[]>(kEdgesPerBlock));
  }
  return &line_blocks_[block][line_count_++ % kEdgesPerBlock];
}

SWQuadEdge* SWEdgeBuilder::AllocQuad() {
  const size_t block = quad_count_ / kEdgesPerBlock;
  if (block == quad_blocks_.size()) {
    quad_blocks_.push_back(std::make_unique<SWQuadEdge[]>(kEdgesPerBlock));
  }
  return &quad_blocks_[block][quad_count_++ % kEdgesPerBlock];
}

void SWEdgeBuilder::PushLine(const Point& p0, const Point& p1,
                             const Rect& ignore_bounds) {
  SWEdge edge{};
  if (edge.SetLine(p0, p1) &&
      !edge.CanBeIgnored(ignore_bounds, edge.upper_y, edge.lower_y)) {
    SWEdge* slot = AllocLine();
    *slot = edge;
    edges_.push_back(slot);
  }
}

void SWEdgeBuilder::AddQuad(const Point pts[3], const Rect& ignore_bounds) {
  SWQuadEdge edge{};
  if (edge.SetQuad(pts) &&
      !edge.CanBeIgnored(ignore_bounds, edge.q_first_y, edge.q_last_y)) {
    SWQuadEdge* slot = AllocQuad();
    *slot = edge;
    edges_.push_back(slot);
  }
}

// A quad goes to its edge as is while it stays inside `clip`. Beyond that it
// is split until its pieces do. The pieces that miss `clip` vertically are
// dropped, and the ones entirely left or right of it become the vertical edge
// the scan would have clamped them to, so the winding of every scanline is
// preserved. Only curves beyond the fixed point range pay for this; the depth
// cap hands the last straddling piece over as its chord.
void SWEdgeBuilder::AddQuadInClip(const Point pts[3], const Rect& clip,
                                  const Rect& ignore_bounds, int depth) {
  constexpr int kMaxDepth = 16;

  // The curve stays inside the convex hull of its control points.
  float left = pts[0].x;
  float right = left;
  float top = pts[0].y;
  float bottom = top;
  for (int i = 0; i < 3; i++) {
    if (!std::isfinite(pts[i].x) || !std::isfinite(pts[i].y)) {
      return;
    }
    left = std::min(left, pts[i].x);
    right = std::max(right, pts[i].x);
    top = std::min(top, pts[i].y);
    bottom = std::max(bottom, pts[i].y);
  }

  if (left >= clip.Left() && right <= clip.Right() && top >= clip.Top() &&
      bottom <= clip.Bottom()) {
    AddQuad(pts, ignore_bounds);
    return;
  }
  if (bottom <= clip.Top() || top >= clip.Bottom()) {
    return;  // entirely above or below the clip
  }
  if (right <= clip.Left() || left >= clip.Right()) {
    // Entirely left or right of the clip: the scan clamps such an edge to
    // the boundary it faces, which a vertical edge on it reproduces.
    const float x = right <= clip.Left() ? clip.Left() : clip.Right();
    const Point edge[2] = {Point{x, pts[0].y, 0.f, 1.f},
                           Point{x, pts[2].y, 0.f, 1.f}};
    AddLine(edge, clip, ignore_bounds);
    return;
  }
  if (depth >= kMaxDepth) {
    const Point chord[2] = {pts[0], pts[2]};
    AddLine(chord, clip, ignore_bounds);
    return;
  }
  Point halves[5];
  QuadCoeff::ChopQuadAt(pts, halves, 0.5f);
  AddQuadInClip(halves, clip, ignore_bounds, depth + 1);
  AddQuadInClip(halves + 2, clip, ignore_bounds, depth + 1);
}

}  // namespace skity
