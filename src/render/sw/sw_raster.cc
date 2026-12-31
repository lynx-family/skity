// Copyright 2006 The Android Open Source Project.
// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/sw/sw_raster.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>

#include "src/logging.hpp"
#include "src/render/sw/sw_coverage_row_buffer.hpp"
#include "src/tracing.hpp"

namespace skity {

static Alpha get_partial_alpha(Alpha alpha, SWFixed partialHeight) {
  return static_cast<Alpha>(SWFixedRoundToInt(alpha * partialHeight));
}

static Alpha get_partial_alpha(Alpha alpha, Alpha fullAlpha) {
  return (alpha * fullAlpha) >> 8;
}

static void update_next_next_y(SWFixed y, SWFixed next_y,
                               SWFixed* next_next_y) {
  *next_next_y = y > next_y && y < *next_next_y ? y : *next_next_y;
}

static void check_intersection(const SWEdge* edge, SWFixed next_y,
                               SWFixed* next_next_y) {
  if (edge->prev->prev && edge->prev->x + edge->prev->dx > edge->x + edge->dx) {
    *next_next_y = next_y + (SW_Fixed1 >> SWEdge::kDefaultAccuracy);
  }
}

static inline void remove_edge(SWEdge* edge) {
  edge->prev->next = edge->next;
  edge->next->prev = edge->prev;
}

static inline void insert_edge_after(SWEdge* edge, SWEdge* after_me) {
  edge->prev = after_me;
  edge->next = after_me->next;
  after_me->next->prev = edge;
  after_me->next = edge;
}

void backward_insert_edge_based_on_x(SWEdge* edge) {
  SWFixed x = edge->x;
  SWEdge* prev = edge->prev;
  while (prev->prev && prev->x > x) {
    prev = prev->prev;
  }
  if (prev->next != edge) {
    remove_edge(edge);
    insert_edge_after(edge, prev);
  }
}

// Start from the right side, searching backwards for the point to begin the
// new edge list insertion, marching forwards from here. The implementation
// could have started from the left of the prior insertion, and search to the
// right, or with some additional caching, binary search the starting point.
// More work could be done to determine optimal new edge insertion.
SWEdge* backward_insert_start(SWEdge* prev, SWFixed x) {
  while (prev->prev && prev->x > x) {
    prev = prev->prev;
  }
  return prev;
}

static void insert_new_edges(SWEdge* newEdge, SWFixed y, SWFixed* next_next_y) {
  if (newEdge->upper_y > y) {
    update_next_next_y(newEdge->upper_y, y, next_next_y);
    return;
  }
  SWEdge* prev = newEdge->prev;
  if (prev->x <= newEdge->x) {
    while (newEdge->upper_y <= y) {
      check_intersection(newEdge, y, next_next_y);
      update_next_next_y(newEdge->lower_y, y, next_next_y);
      newEdge = newEdge->next;
    }
    update_next_next_y(newEdge->upper_y, y, next_next_y);
    return;
  }
  // find first x pos to insert
  SWEdge* start = backward_insert_start(prev, newEdge->x);
  // insert the lot, fixing up the links as we go
  do {
    SWEdge* next = newEdge->next;
    do {
      if (start->next == newEdge) {
        goto nextEdge;
      }
      SWEdge* after = start->next;
      if (after->x >= newEdge->x) {
        break;
      }
      DEBUG_CHECK(start != after);
      start = after;
    } while (true);
    remove_edge(newEdge);
    insert_edge_after(newEdge, start);
  nextEdge:
    check_intersection(newEdge, y, next_next_y);
    update_next_next_y(newEdge->lower_y, y, next_next_y);
    start = newEdge;
    newEdge = next;
  } while (newEdge->upper_y <= y);
  update_next_next_y(newEdge->upper_y, y, next_next_y);
}

static Alpha fixed_to_alpha(SWFixed f) { return get_partial_alpha(0xFF, f); }

// Suppose that line (l1, y)-(r1, y+1) intersects with (l2, y)-(r2, y+1),
// approximate (very coarsely) the x coordinate of the intersection.
static SWFixed approximate_intersection(SWFixed l1, SWFixed r1, SWFixed l2,
                                        SWFixed r2) {
  if (l1 > r1) {
    std::swap(l1, r1);
  }
  if (l2 > r2) {
    std::swap(l2, r2);
  }
  return (std::max(l1, l2) + std::min(r1, r2)) / 2;
}

// Return the alpha of a trapezoid whose height is 1
static Alpha trapezoid_to_alpha(SWFixed l1, SWFixed l2) {
  DEBUG_CHECK(l1 >= 0 && l2 >= 0);
  SWFixed area = (l1 + l2) / 2;
  return static_cast<Alpha>(area >> 8);
}

// The alpha of right-triangle (a, a*b)
static Alpha partial_triangle_to_alpha(SWFixed a, SWFixed b) {
  DEBUG_CHECK(a <= SW_Fixed1);
  // Approximating...
  // SWFixed area = SWFixedMul(a, SWFixedMul(a,b)) / 2;
  SWFixed area = (a >> 11) * (a >> 11) * (b >> 11);
  return static_cast<Alpha>((area >> 8) & 0xFF);
}

// Scales a partial-triangle alpha by the sub-scanline height. Matches the
// legacy direct-emission path which skipped the multiplication at full alpha.
static inline Alpha scale_partial_alpha(Alpha alpha, Alpha fullAlpha) {
  return fullAlpha == 0xFF ? alpha : get_partial_alpha(alpha, fullAlpha);
}

static void blit_single_alpha(CoverageRowBuffer* buffer, int y, int x,
                              Alpha alpha, Alpha fullAlpha) {
  alpha = scale_partial_alpha(alpha, fullAlpha);
  if (fullAlpha == 0xFF) {
    buffer->AddDirectRun(x, y, 1, alpha);
  } else {
    buffer->AddRun(x, y, 1, alpha);
  }
}

static void blit_two_alphas(CoverageRowBuffer* buffer, int y, int x, Alpha a1,
                            Alpha a2, Alpha fullAlpha) {
  // The raw a1/a2 are already expressed per sub-scanline slice by the
  // caller's geometry, and the legacy accumulator received them unscaled on
  // both paths (the direct path is unscaled too; scale_partial_alpha would
  // be a no-op there). Scaling them for the accumulated path halved the
  // coverage of diagonal stroke edges - the ClipPathDifference golden
  // regression - so they pass through untouched, exactly like the legacy
  // SpanBuilder sink.
  if (fullAlpha == 0xFF) {
    buffer->AddDirectRun(x, y, 1, a1);
    buffer->AddDirectRun(x + 1, y, 1, a2);
  } else {
    buffer->AddRun(x, y, 1, a1);
    buffer->AddRun(x + 1, y, 1, a2);
  }
}

static void blit_full_alpha(CoverageRowBuffer* buffer, int y, int x, int len,
                            Alpha fullAlpha) {
  if (fullAlpha == 0xFF) {
    buffer->AddDirectRun(x, y, len, fullAlpha);
  } else {
    buffer->AddRun(x, y, len, fullAlpha);
  }
}

// Here we always send in l < SW_Fixed1, and the first alpha we want to
// compute is alphas[0]
static void compute_alpha_above_line(Alpha* alphas, SWFixed l, SWFixed r,
                                     SWFixed dY, Alpha fullAlpha) {
  DEBUG_CHECK(l <= r);
  DEBUG_CHECK(l >> 16 == 0);
  int R = SWFixedCeilToInt(r);
  if (R == 0) {
    return;
  } else if (R == 1) {
    alphas[0] = get_partial_alpha(((R << 17) - l - r) >> 9, fullAlpha);
  } else {
    SWFixed first =
        SW_Fixed1 - l;  // horizontal edge length of the left-most triangle
    SWFixed last =
        r -
        ((R - 1) << 16);  // horizontal edge length of the right-most triangle
    SWFixed firstH =
        SWFixedMul(first, dY);  // vertical edge of the left-most triangle
    alphas[0] = SWFixedMul(first, firstH) >> 9;  // triangle alpha
    SWFixed alpha16 = firstH + (dY >> 1);        // rectangle plus triangle
    for (int i = 1; i < R - 1; ++i) {
      alphas[i] = alpha16 >> 8;
      alpha16 += dY;
    }
    alphas[R - 1] = fullAlpha - partial_triangle_to_alpha(last, dY);
  }
}

// Here we always send in l < SW_Fixed1, and the first alpha we want to
// compute is alphas[0]
static void compute_alpha_below_line(Alpha* alphas, SWFixed l, SWFixed r,
                                     SWFixed dY, Alpha fullAlpha) {
  DEBUG_CHECK(l <= r);
  DEBUG_CHECK(l >> 16 == 0);
  int R = SWFixedCeilToInt(r);
  if (R == 0) {
    return;
  } else if (R == 1) {
    alphas[0] = get_partial_alpha(trapezoid_to_alpha(l, r), fullAlpha);
  } else {
    SWFixed first =
        SW_Fixed1 - l;  // horizontal edge length of the left-most triangle
    SWFixed last =
        r -
        ((R - 1) << 16);  // horizontal edge length of the right-most triangle
    SWFixed lastH =
        SWFixedMul(last, dY);  // vertical edge of the right-most triangle
    alphas[R - 1] = SWFixedMul(last, lastH) >> 9;  // triangle alpha
    SWFixed alpha16 = lastH + (dY >> 1);           // rectangle plus triangle
    for (int i = R - 2; i > 0; i--) {
      alphas[i] = (alpha16 >> 8) & 0xFF;
      alpha16 += dY;
    }
    alphas[0] = fullAlpha - partial_triangle_to_alpha(first, dY);
  }
}

static void blit_aaa_trapezoid_row(CoverageRowBuffer* buffer, int y, SWFixed ul,
                                   SWFixed ur, SWFixed ll, SWFixed lr,
                                   SWFixed lDY, SWFixed rDY, Alpha fullAlpha) {
  int L = SWFixedFloorToInt(ul), R = SWFixedCeilToInt(lr);
  int len = R - L;
  if (len == 1) {
    Alpha alpha = trapezoid_to_alpha(ur - ul, lr - ll);
    blit_single_alpha(buffer, y, L, alpha, fullAlpha);
    return;
  }

  const int kQuickLen = 31;
  Alpha quickMemory[(kQuickLen + 1) * 2];
  Alpha* alphas;
  std::vector<Alpha> heapAlphas;

  if (len <= kQuickLen) {
    alphas = quickMemory;
  } else {
    heapAlphas.resize(static_cast<size_t>(len + 1) * 2);
    alphas = heapAlphas.data();
  }

  Alpha* tempAlphas = alphas + len + 1;

  for (int i = 0; i < len; ++i) {
    alphas[i] = fullAlpha;
  }

  int uL = SWFixedFloorToInt(ul);
  int lL = SWFixedCeilToInt(ll);
  if (uL + 2 == lL) {  // We only need to compute two triangles, accelerate
                       // this special case
    SWFixed first = SWIntToFixed(uL) + SW_Fixed1 - ul;
    SWFixed second = ll - ul - first;
    Alpha a1 = fullAlpha - partial_triangle_to_alpha(first, lDY);
    Alpha a2 = partial_triangle_to_alpha(second, lDY);
    alphas[0] = alphas[0] > a1 ? alphas[0] - a1 : 0;
    alphas[1] = alphas[1] > a2 ? alphas[1] - a2 : 0;
  } else {
    compute_alpha_below_line(tempAlphas + uL - L, ul - SWIntToFixed(uL),
                             ll - SWIntToFixed(uL), lDY, fullAlpha);
    for (int i = uL; i < lL; ++i) {
      if (alphas[i - L] > tempAlphas[i - L]) {
        alphas[i - L] -= tempAlphas[i - L];
      } else {
        alphas[i - L] = 0;
      }
    }
  }

  int uR = SWFixedFloorToInt(ur);
  int lR = SWFixedCeilToInt(lr);
  if (uR + 2 == lR) {  // We only need to compute two triangles, accelerate
                       // this special case
    SWFixed first = SWIntToFixed(uR) + SW_Fixed1 - ur;
    SWFixed second = lr - ur - first;
    Alpha a1 = partial_triangle_to_alpha(first, rDY);
    Alpha a2 = fullAlpha - partial_triangle_to_alpha(second, rDY);
    alphas[len - 2] = alphas[len - 2] > a1 ? alphas[len - 2] - a1 : 0;
    alphas[len - 1] = alphas[len - 1] > a2 ? alphas[len - 1] - a2 : 0;
  } else {
    compute_alpha_above_line(tempAlphas + uR - L, ur - SWIntToFixed(uR),
                             lr - SWIntToFixed(uR), rDY, fullAlpha);
    for (int i = uR; i < lR; ++i) {
      if (alphas[i - L] > tempAlphas[i - L]) {
        alphas[i - L] -= tempAlphas[i - L];
      } else {
        alphas[i - L] = 0;
      }
    }
  }

  if (fullAlpha == 0xFF) {
    for (int i = 0; i < len; ++i) {
      if (alphas[i] != 0) {
        buffer->AddDirectRun(L + i, y, 1, alphas[i]);
      }
    }
  } else {
    buffer->AddAlphas(L, y, alphas, len);
  }
}

static void blit_trapezoid_row(CoverageRowBuffer* buffer, int y, SWFixed ul,
                               SWFixed ur, SWFixed ll, SWFixed lr, SWFixed lDY,
                               SWFixed rDY, Alpha fullAlpha) {
  DEBUG_CHECK(lDY >= 0 &&
              rDY >= 0);  // We should only send in the absolte value

  // "ul > ur" is invalid
  if (ul > ur) {
    return;
  }

  // Edge crosses. Approximate it. This should only happend due to precision
  // limit, so the approximation could be very coarse.
  if (ll > lr) {
    ll = lr = approximate_intersection(ul, ll, ur, lr);
  }

  if (ul == ur && ll == lr) {
    return;  // empty trapzoid
  }

  // The swap here will not affect the final calculation result, but it can
  // simplify the logic. After the swap, ul <= ll, lr <= ur
  if (ul > ll) {
    std::swap(ul, ll);
  }
  if (ur > lr) {
    std::swap(ur, lr);
  }

  // ceil left bottm
  SWFixed joinLeft = SWFixedCeilToFixed(ll);
  // floor right top
  SWFixed joinRite = SWFixedFloorToFixed(ur);
  if (joinLeft <= joinRite) {  // There's a rect from joinLeft to joinRite
                               // that we can blit
    if (ul < joinLeft) {
      int len = SWFixedCeilToInt(joinLeft - ul);
      if (len == 1) {
        // In this case, ul and ll pass through the same pixel
        Alpha alpha = trapezoid_to_alpha(joinLeft - ul, joinLeft - ll);
        blit_single_alpha(buffer, y, ul >> 16, alpha, fullAlpha);
      } else if (len == 2) {
        // In this case, ul and ll pass through two pixels, first is the size
        // from ul to ceil(ul), second is the size from floor(ll) to ll, and
        // then through these two values ​​​​and the slope, we can
        // calculate the triangle , further calculate the pixel area
        SWFixed first = joinLeft - SW_Fixed1 - ul;
        SWFixed second = ll - ul - first;
        Alpha a1 = partial_triangle_to_alpha(first, lDY);
        Alpha a2 = fullAlpha - partial_triangle_to_alpha(second, lDY);
        blit_two_alphas(buffer, y, ul >> 16, a1, a2, fullAlpha);
      } else {
        blit_aaa_trapezoid_row(buffer, y, ul, joinLeft, ll, joinLeft, lDY,
                               SW_MaxS32, fullAlpha);
      }
    }
    if (joinLeft < joinRite) {
      blit_full_alpha(buffer, y, SWFixedFloorToInt(joinLeft),
                      SWFixedFloorToInt(joinRite - joinLeft), fullAlpha);
    }
    if (lr > joinRite) {
      int len = SWFixedCeilToInt(lr - joinRite);
      if (len == 1) {
        Alpha alpha = trapezoid_to_alpha(ur - joinRite, lr - joinRite);
        blit_single_alpha(buffer, y, joinRite >> 16, alpha, fullAlpha);
      } else if (len == 2) {
        SWFixed first = joinRite + SW_Fixed1 - ur;
        SWFixed second = lr - ur - first;
        Alpha a1 = fullAlpha - partial_triangle_to_alpha(first, rDY);
        Alpha a2 = partial_triangle_to_alpha(second, rDY);
        blit_two_alphas(buffer, y, joinRite >> 16, a1, a2, fullAlpha);
      } else {
        blit_aaa_trapezoid_row(buffer, y, joinRite, ur, joinRite, lr, SW_MaxS32,
                               rDY, fullAlpha);
      }
    }
  } else {
    blit_aaa_trapezoid_row(buffer, y, ul, ur, ll, lr, lDY, rDY, fullAlpha);
  }
}

void WalkEdges(SWEdge* prev_head, SWEdge* next_tail,
               Path::PathFillType fill_type, CoverageRowBuffer* buffer,
               int start_y, int stop_y, SWFixed left_clip, SWFixed right_clip) {
  prev_head->x = prev_head->upper_x = left_clip;
  next_tail->x = next_tail->upper_x = right_clip;
  // During each scan, the scanning line consists of two parallel lines. The
  // upper line is denoted by y, and the lower line by next_y. For the
  // subsequent scan, next_y and next_next_y form the two lines involved.
  SWFixed y = std::max(prev_head->next->upper_y, SWIntToFixed(start_y));
  SWFixed next_next_y = SW_MaxS32;
  {
    SWEdge* edge;
    for (edge = prev_head->next; edge->upper_y <= y; edge = edge->next) {
      edge->GoY(y);
      update_next_next_y(edge->lower_y, y, &next_next_y);
    }
    update_next_next_y(edge->upper_y, y, &next_next_y);
  }

  int winding_mask = fill_type == Path::PathFillType::kEvenOdd ? 1 : -1;

  while (true) {
    int w = 0;
    bool in_interval = false;
    SWFixed prev_x = prev_head->x;
    SWFixed next_y = std::min(next_next_y, SWFixedCeilToFixed(y + 1));
    SWEdge* curr_edge = prev_head->next;
    SWEdge* left_edge = prev_head;
    SWFixed left = left_clip;
    SWFixed left_dy = 0;
    next_next_y = SW_MaxS32;
    // The y_shift here is used to calculate the x value during GoY(). If
    // next_y is 1, then x = x + dx, if it is not an integer, x = x + dx >>
    // y_shift
    int y_shift = 0;
    if ((next_y - y) & (SW_Fixed1 >> 2)) {  // next_y = y + 1/4
      y_shift = 2;
      next_y = y + (SW_Fixed1 >> 2);
    } else if ((next_y - y) & (SW_Fixed1 >> 1)) {  // next_y = y + 1/2
      y_shift = 1;
    }
    // now next_y may be y+1/4 or y+1/2 or y+1
    Alpha full_alpha = fixed_to_alpha(next_y - y);

    while (curr_edge->upper_y <= y) {
      DEBUG_CHECK(curr_edge->lower_y >= next_y);
      DEBUG_CHECK(curr_edge->y == y);
      w += curr_edge->winding;
      bool prev_in_interval = in_interval;
      in_interval = w & winding_mask;

      bool is_left = in_interval && !prev_in_interval;
      bool is_right = !in_interval && prev_in_interval;

      if (is_left) {
        left = std::max(curr_edge->x, left_clip);
        left_dy = curr_edge->dy;
        left_edge = curr_edge;
        curr_edge->GoY(next_y, y_shift);
      } else if (is_right) {
        SWFixed right = std::min(right_clip, curr_edge->x);
        curr_edge->GoY(next_y, y_shift);
        SWFixed next_left = std::max(left_clip, left_edge->x);
        SWFixed next_right = std::min(right_clip, curr_edge->x);
        SWFixed right_dy = curr_edge->dy;
        blit_trapezoid_row(buffer, y >> 16, left, right, next_left, next_right,
                           left_dy, right_dy, full_alpha);
      } else {
        curr_edge->GoY(next_y, y_shift);
      }

      SWEdge* next = curr_edge->next;
      SWFixed new_x;

      while (curr_edge->lower_y <= next_y) {
        if (curr_edge->curve_count > 0) {
          SWQuadEdge* quadEdge = static_cast<SWQuadEdge*>(curr_edge);
          quadEdge->KeepContinuous();
          if (!quadEdge->UpdateQuad()) {
            break;
          }
        } else {
          break;
        }
      }
      DEBUG_CHECK(curr_edge->y == next_y);

      if (curr_edge->lower_y <= next_y) {
        remove_edge(curr_edge);
      } else {
        update_next_next_y(curr_edge->lower_y, next_y, &next_next_y);
        new_x = curr_edge->x;
        DEBUG_CHECK(curr_edge->lower_y > next_y);
        if (new_x < prev_x) {  // ripple currE backwards until it is x-sorted
          backward_insert_edge_based_on_x(curr_edge);
        } else {
          prev_x = new_x;
        }
        check_intersection(curr_edge, next_y, &next_next_y);
      }

      curr_edge = next;
      DEBUG_CHECK(curr_edge);
    }

    // was our right-edge culled away?
    if (in_interval) {
      blit_trapezoid_row(buffer, y >> 16, left, right_clip,
                         std::max(left_clip, left_edge->x), right_clip, left_dy,
                         0, full_alpha);
    }

    y = next_y;
    if (y >= SWIntToFixed(stop_y)) {
      break;
    }

    // now currE points to the first edge with a fUpperY larger than the
    // previous y
    insert_new_edges(curr_edge, y, &next_next_y);
  }
}

static void SortEdges(std::vector<SWEdge*>& edges) {
  std::sort(edges.begin(), edges.end(), [](const SWEdge* a, const SWEdge* b) {
    int valuea = a->upper_y;
    int valueb = b->upper_y;

    if (valuea == valueb) {
      valuea = a->x;
      valueb = b->x;
    }

    if (valuea == valueb) {
      valuea = a->dx;
      valueb = b->dx;
    }

    return valuea < valueb;
  });
  size_t count = edges.size();

  for (size_t i = 1; i < count; i++) {
    edges[i - 1]->next = edges[i];
    edges[i]->prev = edges[i - 1];
  }
}

static void ProcessEdges(std::vector<SWEdge*>& edges, SWEdge& head,
                         SWEdge& tail) {
  SortEdges(edges);
  SWEdge* first = edges[0];
  SWEdge* last = edges.back();

  head.prev = nullptr;
  head.next = first;
  head.upper_y = head.lower_y = SW_MinS32;
  head.x = SW_MinS32;
  head.dx = 0;
  head.dy = SW_MaxS32;
  head.upper_x = SW_MinS32;
  first->prev = &head;

  tail.prev = last;
  tail.next = nullptr;
  tail.upper_y = tail.lower_y = SW_MaxS32;
  tail.x = SW_MaxS32;
  tail.dx = 0;
  tail.dy = SW_MaxS32;
  tail.upper_x = SW_MaxS32;
  last->next = &tail;
}

void SWRaster::RastePath(Path const& path, Matrix const& transform,
                         const Rect& clip_bounds) {
  SKITY_TRACE_EVENT(SWRaster_RastePath);

  // Edges are 16.16 fixed point built through a x256 step, and the slopes
  // and curve coefficients double the coordinates once more, so a coordinate
  // beyond 4095px from the origin wraps. Clip the edges to that range, grown
  // to hold the clip bounds: it holds the scan bounds, which are only known
  // once the path has been walked, and a clip reaching beyond the range makes
  // no difference since the scan clamps to it anyway. Paths inside the range
  // are built as they are.
  // The range never grows past what a coordinate can hold: a path reaching
  // beyond it is clipped there.
  constexpr float kMaxEdgeCoord = 4095.f;
  constexpr float kMaxFixedCoord = SWEdge::kMaxCoord;
  const Rect clip = Rect::MakeLTRB(
      std::floor(clip_bounds.Left()), std::floor(clip_bounds.Top()),
      std::ceil(clip_bounds.Right()), std::ceil(clip_bounds.Bottom()));
  const Rect edge_clip = Rect::MakeLTRB(
      std::max(-kMaxFixedCoord, std::min(-kMaxEdgeCoord, clip.Left())),
      std::max(-kMaxFixedCoord, std::min(-kMaxEdgeCoord, clip.Top())),
      std::min(kMaxFixedCoord, std::max(kMaxEdgeCoord, clip.Right())),
      std::min(kMaxFixedCoord, std::max(kMaxEdgeCoord, clip.Bottom())));

  // One pass over the path builds its edges and collects its bounds. Edges
  // missing the clip bounds miss the scan bounds too, which are narrowed to
  // once they are known.
  SWEdgeBuilder builder;
  const int count = builder.BuildEdges(path, transform, edge_clip, clip);
  Rect scan_bounds = builder.GetBounds();
  bounds_ = Rect::MakeLTRB(
      std::floor(scan_bounds.Left()), std::floor(scan_bounds.Top()),
      std::ceil(scan_bounds.Right()), std::ceil(scan_bounds.Bottom()));

  if (!scan_bounds.Intersect(clip_bounds)) {
    scan_bounds.SetEmpty();
  }
  scan_bounds = Rect::MakeLTRB(
      std::floor(scan_bounds.Left()), std::floor(scan_bounds.Top()),
      std::ceil(scan_bounds.Right()), std::ceil(scan_bounds.Bottom()));
  if (scan_bounds.IsEmpty() || count == 0) {
    return;
  }
  builder.DiscardEdgesOutside(scan_bounds);
  auto& edges = builder.GetEdges();
  if (edges.empty()) {
    return;
  }
  SWEdge head;
  SWEdge tail;
  ProcessEdges(edges, head, tail);

  int start_y;
  int stop_y;
  SWFixed left_bound;
  SWFixed right_bound;
  CoverageRowBuffer coverage_buffer(static_cast<int>(scan_bounds.Left()),
                                    static_cast<int>(scan_bounds.Width()),
                                    static_cast<int>(scan_bounds.Top()));

  // It makes more sense to start scanning from scan_bounds.Top(), but currently
  // WalkEdges does not support it. If we start from scan_bounds.Top(), the
  // order of edges needs to be rearranged, and the logic of updating quad
  // also needs to be modified.
  // The path bounds can lie far outside the fixed point range though. No
  // edge starts above the edge clip, so keep the start inside it; the stop
  // and the x bounds stay inside it too, so that their conversion to fixed
  // point cannot overflow. The x bounds go through int: a negative bound
  // converted to unsigned is undefined.
  start_y = static_cast<int>(
      std::clamp(bounds_.Top(), edge_clip.Top(), edge_clip.Bottom()));
  stop_y = static_cast<int>(
      std::clamp(scan_bounds.Bottom(), edge_clip.Top(), edge_clip.Bottom()));
  left_bound = static_cast<int>(std::clamp(scan_bounds.Left(), edge_clip.Left(),
                                           edge_clip.Right())) *
               SW_Fixed1;
  right_bound = static_cast<int>(std::clamp(
                    scan_bounds.Right(), edge_clip.Left(), edge_clip.Right())) *
                SW_Fixed1;

  WalkEdges(&head, &tail, path.GetFillType(), &coverage_buffer, start_y, stop_y,
            left_bound, right_bound);
  spans_ = coverage_buffer.TakeSpans();
}

bool SWRaster::RasterIntRect(const Rect& rect, const Rect& clip_bounds) {
  // RastePath clips the edges to this range. Inside it the walk of the
  // rectangle is exactly the rows written below; outside it the clipped
  // edges are the path's to deal with.
  constexpr float kMaxEdgeCoord = 4095.f;
  if (!(rect.Left() >= -kMaxEdgeCoord && rect.Top() >= -kMaxEdgeCoord &&
        rect.Right() <= kMaxEdgeCoord && rect.Bottom() <= kMaxEdgeCoord)) {
    return false;
  }
  bounds_ = Rect::MakeLTRB(std::floor(rect.Left()), std::floor(rect.Top()),
                           std::ceil(rect.Right()), std::ceil(rect.Bottom()));
  spans_.clear();
  // Rows above the scan bounds are dropped on the way into the coverage
  // buffer, rows below its end are never walked.
  Rect scan = rect;
  if (!scan.Intersect(clip_bounds)) {
    return true;
  }
  const int32_t left = static_cast<int32_t>(std::floor(scan.Left()));
  const int32_t top = static_cast<int32_t>(std::floor(scan.Top()));
  const int32_t right = static_cast<int32_t>(std::ceil(scan.Right()));
  const int32_t bottom = static_cast<int32_t>(std::ceil(scan.Bottom()));
  spans_.reserve(static_cast<size_t>(std::max(0, bottom - top)));
  for (int32_t y = top; y < bottom; y++) {
    spans_.push_back(Span{left, y, right - left, 255});
  }
  return true;
}

}  // namespace skity
