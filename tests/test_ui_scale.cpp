// #299: properties of the layout over random trees (against a slow, independent reference
// implementation of anchors, absolute placement and stacks; neighbours of a stack never gap or
// overlap at any content scale; clip metadata recomputed by walking the ancestors), the golden
// hash of a fixed tree, a large tree (100000 nodes, nesting 100000 deep, no recursion), and the
// thread statement. CPU-only: this test links Terreate::Ui alone.
#include "ui_test_support.hpp"

#include <algorithm>
#include <chrono>
#include <limits>
#include <thread>

namespace {
using namespace ui_test;

class Lcg {
public:
  explicit Lcg(std::uint64_t seed) : state_(seed) {}
  std::uint32_t next() {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<std::uint32_t>(state_ >> 33);
  }
  std::uint32_t below(std::uint32_t n) { return next() % n; }
  bool chance(std::uint32_t percent) { return below(100) < percent; }
  /// A multiple of 0.25 in [lo, hi].
  float quarter(float lo, float hi) {
    const auto steps = static_cast<std::uint32_t>((hi - lo) * 4.0F);
    return lo + static_cast<float>(below(steps + 1)) * 0.25F;
  }

private:
  std::uint64_t state_;
};

bool horizontalMain(StackDirection d) {
  return d != StackDirection::top_to_bottom && d != StackDirection::bottom_to_top;
}

bool isForward(StackDirection d, bool rtl) {
  switch (d) {
  case StackDirection::left_to_right:
  case StackDirection::top_to_bottom:
    return true;
  case StackDirection::right_to_left:
  case StackDirection::bottom_to_top:
    return false;
  case StackDirection::start_to_end:
    return !rtl;
  case StackDirection::end_to_start:
    return rtl;
  }
  return true;
}

void randomStack(Lcg &rng, Node &node) {
  node.container = Container::stack;
  node.stack.direction = static_cast<StackDirection>(1 + rng.below(6));
  node.stack.main_align = static_cast<MainAlign>(1 + rng.below(3));
  node.stack.spacing = rng.chance(50) ? 0.0F : rng.quarter(0, 8);
  node.stack.padding = rng.chance(50) ? Offsets{0, 0, 0, 0}
                                      : Offsets{rng.quarter(0, 6), rng.quarter(0, 6),
                                                rng.quarter(0, 6), rng.quarter(0, 6)};
}

CrossAlign randomCross(Lcg &rng, StackDirection direction) {
  if (horizontalMain(direction)) {
    static constexpr CrossAlign choices[] = {CrossAlign::stretch, CrossAlign::center,
                                             CrossAlign::top, CrossAlign::bottom};
    return choices[rng.below(4)];
  }
  static constexpr CrossAlign choices[] = {CrossAlign::stretch, CrossAlign::center,
                                           CrossAlign::left,    CrossAlign::right,
                                           CrossAlign::start,   CrossAlign::end};
  return choices[rng.below(6)];
}

struct Generated {
  std::vector<Node> nodes;
  std::vector<std::uint32_t> chars;
};

/// A random valid tree. `flat`: every node is a child of the root and there is no content-sized
/// node (the shape the reference implementation handles).
Generated randomTree(Lcg &rng, std::size_t count, bool flat) {
  Generated g;
  Node root = rootNode();
  if (rng.chance(60)) {
    randomStack(rng, root);
  }
  root.clip_children = rng.chance(30);
  root.horizontal = rng.chance(50) ? HorizontalMode::logical : HorizontalMode::physical;
  g.nodes.push_back(root);
  g.chars.push_back(0);
  static constexpr float fractions[] = {0.0F, 0.25F, 0.5F, 0.75F, 1.0F};
  for (std::size_t i = 1; i < count; ++i) {
    const std::uint32_t parent = flat ? 0U : rng.below(static_cast<std::uint32_t>(i));
    const Node &p = g.nodes[parent];
    const auto horizontal = rng.chance(50) ? HorizontalMode::logical : HorizontalMode::physical;
    Node node;
    const std::uint32_t kind = p.container == Container::stack ? rng.below(10) : 6 + rng.below(4);
    if (kind < 6) {
      node = makeFlow(parent, horizontal, {rng.quarter(0, 60), rng.quarter(0, 60)},
                      rng.chance(30) ? 0.0F : rng.quarter(0.25F, 4),
                      randomCross(rng, p.stack.direction));
    } else if (kind < 8) {
      node = makeAnchored(
          parent, horizontal,
          {{fractions[rng.below(5)], fractions[rng.below(5)]},
           {fractions[rng.below(5)], fractions[rng.below(5)]}},
          {rng.quarter(-20, 20), rng.quarter(-20, 20), rng.quarter(-20, 20), rng.quarter(-20, 20)});
    } else {
      node = makeAbsolute(parent, horizontal, {rng.quarter(-20, 80), rng.quarter(-20, 80)},
                          {rng.quarter(0, 80), rng.quarter(0, 80)});
    }
    node.min_size = {rng.chance(40) ? rng.quarter(0, 12) : 0.0F,
                     rng.chance(40) ? rng.quarter(0, 12) : 0.0F};
    if (rng.chance(40)) {
      node.max_size = {node.min_size.width + rng.quarter(0, 60),
                       node.min_size.height + rng.quarter(0, 60)};
    }
    node.clip_children = rng.chance(25);
    if (!flat && rng.chance(15)) {
      node.content_sized = true;
    }
    if (!flat && rng.chance(30)) {
      randomStack(rng, node);
    }
    g.nodes.push_back(node);
    g.chars.push_back(1 + rng.below(40));
  }
  return g;
}

// ---- The slow reference (flat trees, no content-sized node) --------------------------------

struct RefBox {
  double x0, y0, x1, y1;
};

double clampD(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

struct RefSpan {
  double lo_x;
  double hi_x;
  double lo_y;
  double hi_y;
};

RefBox refAxisBox(const Node &n, const RefBox &P, bool rtl, double s, const RefSpan &span) {
  const double lo_x = span.lo_x;
  const double hi_x = span.hi_x;
  const double lo_y = span.lo_y;
  const double hi_y = span.hi_y;
  const double pw = P.x1 - P.x0;
  const double ex = clampD(std::max(hi_x - lo_x, 0.0), n.min_size.width * s, n.max_size.width * s);
  const double ey =
      clampD(std::max(hi_y - lo_y, 0.0), n.min_size.height * s, n.max_size.height * s);
  double x0 = lo_x;
  double x1 = lo_x + ex;
  if (n.horizontal == HorizontalMode::logical && rtl) {
    const double mirrored0 = pw - x1;
    x1 = pw - x0;
    x0 = mirrored0;
  }
  return {P.x0 + x0, P.y0 + lo_y, P.x0 + x1, P.y0 + lo_y + ey};
}

RefBox refAnchored(const Node &n, const RefBox &P, bool rtl, double s) {
  const double pw = P.x1 - P.x0;
  const double ph = P.y1 - P.y0;
  return refAxisBox(
      n, P, rtl, s,
      {pw * n.anchors.min.x + n.offsets.min_x * s, pw * n.anchors.max.x + n.offsets.max_x * s,
       ph * n.anchors.min.y + n.offsets.min_y * s, ph * n.anchors.max.y + n.offsets.max_y * s});
}

RefBox refAbsolute(const Node &n, const RefBox &P, bool rtl, double s) {
  return refAxisBox(n, P, rtl, s,
                    {n.position.x * s, n.position.x * s + n.size.width * s, n.position.y * s,
                     n.position.y * s + n.size.height * s});
}

/// The flow children of the stack that is node 0, by the textbook algorithm: grow the weighted
/// children by the common level, freeze every child above its maximum, repeat (quadratic).
void refStack(const std::vector<Node> &nodes, const RefBox &P, bool rtl, double s,
              std::vector<RefBox> &out) {
  const Node &c = nodes[0];
  const StackOptions &st = c.stack;
  const bool mirror = c.horizontal == HorizontalMode::logical && rtl;
  const double pl = (mirror ? st.padding.max_x : st.padding.min_x) * s;
  const double pr = (mirror ? st.padding.min_x : st.padding.max_x) * s;
  const double pt = st.padding.min_y * s;
  const double pb = st.padding.max_y * s;
  const double cx0 = P.x0 + pl;
  const double cw = std::max((P.x1 - P.x0) - (pl + pr), 0.0);
  const double cy0 = P.y0 + pt;
  const double ch = std::max((P.y1 - P.y0) - (pt + pb), 0.0);
  const bool hm = horizontalMain(st.direction);
  const bool forward = isForward(st.direction, rtl);
  const double L = hm ? cw : ch;
  const double X = hm ? ch : cw;
  const double spacing = st.spacing * s;

  std::vector<std::size_t> flow;
  for (std::size_t i = 1; i < nodes.size(); ++i) {
    if (nodes[i].placement == Placement::flow) {
      flow.push_back(i);
    }
  }
  const std::size_t n = flow.size();
  std::vector<double> base(n), cap(n), weight(n), size(n);
  double total = 0.0;
  for (std::size_t k = 0; k < n; ++k) {
    const Node &f = nodes[flow[k]];
    const double lo = (hm ? f.min_size.width : f.min_size.height) * s;
    const double hi = (hm ? f.max_size.width : f.max_size.height) * s;
    base[k] = clampD((hm ? f.size.width : f.size.height) * s, lo, hi);
    cap[k] = hi;
    weight[k] = f.weight;
    size[k] = base[k];
    total += base[k];
  }
  const double free_space = L - total - (n > 0 ? spacing * static_cast<double>(n - 1) : 0.0);
  double leftover = 0.0;
  if (free_space > 0.0 && n > 0) {
    std::vector<bool> active(n);
    std::size_t live = 0;
    for (std::size_t k = 0; k < n; ++k) {
      active[k] = weight[k] > 0.0;
      live += active[k] ? 1U : 0U;
    }
    double remaining = free_space;
    while (live > 0) {
      double w = 0.0;
      for (std::size_t k = 0; k < n; ++k) {
        w += active[k] ? weight[k] : 0.0;
      }
      const double level = std::max(remaining, 0.0) / w;
      bool froze = false;
      for (std::size_t k = 0; k < n; ++k) {
        if (active[k] && base[k] + level * weight[k] > cap[k]) {
          size[k] = cap[k];
          remaining -= cap[k] - base[k];
          active[k] = false;
          --live;
          froze = true;
        }
      }
      if (!froze) {
        for (std::size_t k = 0; k < n; ++k) {
          if (active[k]) {
            size[k] = base[k] + level * weight[k];
          }
        }
        remaining = 0.0;
        break;
      }
    }
    leftover = std::max(remaining, 0.0);
  }
  double u = 0.0;
  if (leftover > 0.0) {
    u = st.main_align == MainAlign::center ? leftover / 2.0
                                           : (st.main_align == MainAlign::end ? leftover : 0.0);
  }
  for (std::size_t k = 0; k < n; ++k) {
    const Node &f = nodes[flow[k]];
    const double start = u;
    const double end = start + size[k];
    u = end + spacing;
    const double lo_main = hm ? cx0 : cy0;
    const double len = L;
    double m0 = forward ? lo_main + start : lo_main + len - end;
    double m1 = forward ? lo_main + end : lo_main + len - start;
    const double cross_lo = hm ? f.min_size.height : f.min_size.width;
    const double cross_hi = hm ? f.max_size.height : f.max_size.width;
    const double natural = (hm ? f.size.height : f.size.width) * s;
    const double ext =
        clampD(f.cross_align == CrossAlign::stretch ? X : natural, cross_lo * s, cross_hi * s);
    double fraction = 0.0;
    switch (f.cross_align) {
    case CrossAlign::center:
      fraction = 0.5;
      break;
    case CrossAlign::right:
    case CrossAlign::bottom:
      fraction = 1.0;
      break;
    case CrossAlign::start:
      fraction = rtl ? 1.0 : 0.0;
      break;
    case CrossAlign::end:
      fraction = rtl ? 0.0 : 1.0;
      break;
    case CrossAlign::stretch:
      fraction = hm ? 0.0 : (rtl ? 1.0 : 0.0);
      break;
    case CrossAlign::left:
    case CrossAlign::top:
      fraction = 0.0;
      break;
    }
    const double c0 = (hm ? cy0 : cx0) + fraction * (X - ext);
    const double c1 = c0 + ext;
    out[flow[k]] = hm ? RefBox{m0, c0, m1, c1} : RefBox{c0, m0, c1, m1};
  }
}

bool matches(float got, double expected, bool snapped) {
  if (!snapped) {
    return std::fabs(static_cast<double>(got) - expected) <= 2e-3;
  }
  const double fraction = expected - std::floor(expected);
  if (std::fabs(fraction - 0.5) < 1e-6) {
    return std::fabs(static_cast<double>(got) - expected) <= 0.5 + 1e-6; // a tie: either side
  }
  return static_cast<double>(got) == std::floor(expected + 0.5);
}

void testAgainstReference() {
  Lcg rng(0x5EEDC0FFEEULL);
  const float scales[] = {1.0F, 1.5F, 2.0F, 1.25F};
  int compared = 0;
  for (int round = 0; round < 3000; ++round) {
    const Generated g = randomTree(rng, 2 + rng.below(14), true);
    const float scale = scales[rng.below(4)];
    const bool snapped = rng.chance(50);
    const bool rtl = rng.chance(50);
    const float w = rng.quarter(40, 400);
    const float h = rng.quarter(40, 400);
    const auto opts = options(w, h, rtl ? Direction::rtl : Direction::ltr, scale,
                              snapped ? SnapPolicy::edges : SnapPolicy::none);
    auto result = layout(g.nodes, opts, {});
    if (!check(result.has_value(), "random flat tree lays out")) {
      continue;
    }
    const double s = scale;
    const RefBox root{0, 0, snapped ? std::floor(w + 0.5) : static_cast<double>(w),
                      snapped ? std::floor(h + 0.5) : static_cast<double>(h)};
    // The layout works on the unsnapped root rectangle; the reference does too.
    const RefBox ideal_root{0, 0, w, h};
    std::vector<RefBox> ref(g.nodes.size(), RefBox{0, 0, 0, 0});
    if (g.nodes[0].container == Container::stack) {
      refStack(g.nodes, ideal_root, rtl, s, ref);
    }
    for (std::size_t i = 1; i < g.nodes.size(); ++i) {
      if (g.nodes[i].placement == Placement::anchored) {
        ref[i] = refAnchored(g.nodes[i], ideal_root, rtl, s);
      } else if (g.nodes[i].placement == Placement::absolute) {
        ref[i] = refAbsolute(g.nodes[i], ideal_root, rtl, s);
      }
    }
    (void)root;
    for (std::size_t i = 1; i < g.nodes.size(); ++i) {
      const Rect &r = (*result)[i].rect;
      const bool ok = matches(r.min.x, ref[i].x0, snapped) &&
                      matches(r.min.y, ref[i].y0, snapped) &&
                      matches(r.max.x, ref[i].x1, snapped) && matches(r.max.y, ref[i].y1, snapped);
      if (!check(ok, "round " + std::to_string(round) + " node " + std::to_string(i) + " got " +
                         describe(r) + " expected [" + std::to_string(ref[i].x0) + "," +
                         std::to_string(ref[i].y0) + "," + std::to_string(ref[i].x1) + "," +
                         std::to_string(ref[i].y1) + "]")) {
        return;
      }
      ++compared;
    }
  }
  check(compared > 20000, "enough rectangles were compared");
}

// ---- Properties over nested trees with content-sized nodes ---------------------------------

Rect intersect(const Rect &a, const Rect &b) {
  return Rect{{std::max(a.min.x, b.min.x), std::max(a.min.y, b.min.y)},
              {std::min(a.max.x, b.max.x), std::min(a.max.y, b.max.y)}};
}
bool area(const Rect &r) { return r.max.x > r.min.x && r.max.y > r.min.y; }

void testProperties() {
  Lcg rng(0xA11CE5ULL);
  const float scales[] = {1.0F, 1.5F, 2.0F};
  std::size_t neighbours = 0;
  for (int round = 0; round < 1500; ++round) {
    const Generated g = randomTree(rng, 2 + rng.below(40), false);
    const float scale = scales[rng.below(3)];
    const bool snapped = rng.chance(60);
    const bool rtl = rng.chance(50);
    const auto opts =
        options(rng.quarter(30, 500), rng.quarter(30, 500), rtl ? Direction::rtl : Direction::ltr,
                scale, snapped ? SnapPolicy::edges : SnapPolicy::none);
    Measurer m;
    m.chars = g.chars;
    auto first = layout(g.nodes, opts, MeasureView::bind(m));
    if (!check(first.has_value(), "random tree lays out")) {
      continue;
    }
    const std::vector<NodeLayout> &r = *first;
    check(validate(r).has_value(), "results validate");
    Measurer m2;
    m2.chars = g.chars;
    const auto again = layout(g.nodes, opts, MeasureView::bind(m2));
    check(again.has_value() && hashResults(*again) == hashResults(r), "deterministic");
    check(m.calls.size() == m2.calls.size(), "same number of measure calls");

    for (std::size_t i = 0; i < g.nodes.size(); ++i) {
      const Rect &rc = r[i].rect;
      if (snapped) {
        check(rc.min.x == std::floor(rc.min.x) && rc.min.y == std::floor(rc.min.y) &&
                  rc.max.x == std::floor(rc.max.x) && rc.max.y == std::floor(rc.max.y),
              "snapped edges are whole pixels");
      }
      if (i == 0) {
        continue;
      }
      const Node &n = g.nodes[i];
      const Rect &pr = r[n.parent].rect;
      const bool local_ok =
          snapped ? (r[i].local_rect.min.x == rc.min.x - pr.min.x &&
                     r[i].local_rect.max.y == rc.max.y - pr.min.y)
                  : (std::fabs(r[i].local_rect.min.x - (rc.min.x - pr.min.x)) < 2e-3F &&
                     std::fabs(r[i].local_rect.max.y - (rc.max.y - pr.min.y)) < 2e-3F);
      check(local_ok, "local space is root space minus the parent origin");
      if (!snapped) {
        const float width = rc.max.x - rc.min.x;
        const float height = rc.max.y - rc.min.y;
        const float tol = 4e-3F;
        check(width >= n.min_size.width * scale - tol &&
                  height >= n.min_size.height * scale - tol &&
                  width <= n.max_size.width * scale + tol &&
                  height <= n.max_size.height * scale + tol,
              "min and max hold");
      }
      // The clip, recomputed by walking the ancestors.
      bool any = false;
      Rect clip{};
      for (std::uint32_t a = n.parent;; a = g.nodes[a].parent) {
        if (g.nodes[a].clip_children) {
          clip = any ? intersect(clip, r[a].rect) : r[a].rect;
          any = true;
        }
        if (a == 0) {
          break;
        }
      }
      const bool empty = any && !area(clip);
      const ClipState expected =
          !any ? ClipState::unclipped : (empty ? ClipState::empty : ClipState::clipped);
      check(r[i].clip_state == expected, "clip state");
      if (expected == ClipState::clipped) {
        check(same(r[i].clip, clip),
              "effective clip is the intersection of the clipping ancestors");
      }
      bool visible = area(rc);
      if (expected == ClipState::empty) {
        visible = false;
      } else if (expected == ClipState::clipped) {
        visible = visible && area(intersect(rc, clip));
      }
      check(r[i].visible == visible, "visible flag");
    }

    // Neighbours of a stack with no spacing share their edge exactly (the property of the pixel
    // snapping: no gap, no overlap), in either direction.
    for (std::size_t p = 0; p < g.nodes.size(); ++p) {
      const Node &c = g.nodes[p];
      if (c.container != Container::stack || c.stack.spacing != 0.0F) {
        continue;
      }
      const bool hm = horizontalMain(c.stack.direction);
      const bool forward = isForward(c.stack.direction, rtl);
      std::size_t previous = 0;
      for (std::size_t i = 1; i < g.nodes.size(); ++i) {
        if (g.nodes[i].parent != p || g.nodes[i].placement != Placement::flow) {
          continue;
        }
        if (previous != 0) {
          const Rect &a = r[previous].rect;
          const Rect &b = r[i].rect;
          const float edge_a = hm ? (forward ? a.max.x : a.min.x) : (forward ? a.max.y : a.min.y);
          const float edge_b = hm ? (forward ? b.min.x : b.max.x) : (forward ? b.min.y : b.max.y);
          check(edge_a == edge_b, "neighbours share the edge");
          ++neighbours;
        }
        previous = i;
      }
    }
  }
  check(neighbours > 1000, "enough neighbouring pairs were checked");
}

// ---- Golden hash ---------------------------------------------------------------------------

struct Panel {
  std::vector<Node> nodes;
  std::vector<std::uint32_t> chars;
};

Panel makePanel() {
  Panel p;
  auto add = [&](Node n, std::uint32_t chars = 0) {
    p.nodes.push_back(n);
    p.chars.push_back(chars);
    return static_cast<std::uint32_t>(p.nodes.size() - 1);
  };
  Node root = stackRoot(StackDirection::top_to_bottom, MainAlign::start, 4, {8, 8, 8, 8});
  root.horizontal = HorizontalMode::logical;
  add(root); // 0
  Node header = makeFlow(0, HorizontalMode::logical, {0, 32}, 0, CrossAlign::stretch);
  header.container = Container::stack;
  header.horizontal = HorizontalMode::logical;
  header.stack = {StackDirection::start_to_end, MainAlign::start, 6, {4, 0, 4, 0}};
  const auto h = add(header);                                                 // 1
  add(makeFlow(h, HorizontalMode::logical, {24, 24}, 0, CrossAlign::center)); // 2
  Node title = makeFlow(h, HorizontalMode::logical, {0, 0}, 1, CrossAlign::center);
  title.content_sized = true;
  add(title, 11);                                                             // 3
  add(makeFlow(h, HorizontalMode::logical, {24, 24}, 0, CrossAlign::center)); // 4
  Node body = makeFlow(0, HorizontalMode::logical, {0, 0}, 1, CrossAlign::stretch);
  body.clip_children = true;
  const auto b = add(body); // 5
  Node text = makeAnchored(b, HorizontalMode::logical, {{0, 0}, {1, 0}}, {8, 8, -8, 0});
  text.content_sized = true;
  add(text, 90);                                                      // 6
  add(makeAbsolute(b, HorizontalMode::logical, {12, 200}, {64, 20})); // 7
  add(makeAnchored(b, HorizontalMode::physical, {{0.5F, 0.5F}, {0.5F, 0.5F}},
                   {-50, -25, 50, 25})); // 8
  Node footer = makeFlow(0, HorizontalMode::logical, {0, 40}, 0, CrossAlign::stretch);
  footer.container = Container::stack;
  footer.stack = {StackDirection::end_to_start, MainAlign::start, 8, {0, 0, 0, 0}};
  const auto f = add(footer);                                                 // 9
  add(makeFlow(f, HorizontalMode::logical, {80, 0}, 0, CrossAlign::stretch)); // 10
  add(makeFlow(f, HorizontalMode::logical, {80, 0}, 0, CrossAlign::stretch)); // 11
  Node spacer = makeFlow(f, HorizontalMode::logical, {0, 0}, 1, CrossAlign::stretch);
  spacer.max_size = {200, unbounded_size.height};
  add(spacer); // 12
  return p;
}

std::uint64_t panelHash(Direction d, float scale, SnapPolicy snap, std::string *dumped = nullptr) {
  const Panel p = makePanel();
  Measurer m;
  m.chars = p.chars;
  const auto result = run(p.nodes, options(300, 480, d, scale, snap), MeasureView::bind(m));
  if (dumped != nullptr) {
    *dumped = dump(result);
  }
  return hashResults(result);
}

void testGolden() {
  const std::uint64_t a = panelHash(Direction::ltr, 1.5F, SnapPolicy::edges);
  const std::uint64_t b = panelHash(Direction::rtl, 1.5F, SnapPolicy::edges);
  const std::uint64_t c = panelHash(Direction::rtl, 2.0F, SnapPolicy::none);
  check(a == panelHash(Direction::ltr, 1.5F, SnapPolicy::edges), "the panel is repeatable");
  check(a != b && b != c, "direction and scale change the result");
  constexpr std::uint64_t golden_ltr_15_edges = 0x1d88f1dbc2eeccbbULL;
  constexpr std::uint64_t golden_rtl_15_edges = 0x5b8581a5c75abed5ULL;
  constexpr std::uint64_t golden_rtl_2_none = 0xd04b8faa9e051700ULL;
  check(a == golden_ltr_15_edges, "golden hash, ltr, scale 1.5, snapped");
  check(b == golden_rtl_15_edges, "golden hash, rtl, scale 1.5, snapped");
  check(c == golden_rtl_2_none, "golden hash, rtl, scale 2, not snapped");
  // The same panel as text (hand-checked: padding 12 px, a 48 px header, a 60 px footer, the body
  // takes the rest; the footer runs from the end side).
  std::string text;
  (void)panelHash(Direction::ltr, 1.5F, SnapPolicy::edges, &text);
  const std::string expected_text =
      "ui layout: 13 nodes\n"
      "#0 rect=[0,0,300,480] local=[0,0,300,480] clip=none visible\n"
      "#1 rect=[12,12,288,60] local=[12,12,288,60] clip=none visible\n"
      "#2 rect=[18,18,54,54] local=[6,6,42,42] clip=none visible\n"
      "#3 rect=[63,26,237,46] local=[51,14,225,34] clip=none visible content=110x20\n"
      "#4 rect=[246,18,282,54] local=[234,6,270,42] clip=none visible\n"
      "#5 rect=[12,66,288,402] local=[12,66,288,402] clip=none visible\n"
      "#6 rect=[24,78,276,158] local=[12,12,264,92] clip=[12,66,288,402] visible content=250x80\n"
      "#7 rect=[30,366,126,396] local=[18,300,114,330] clip=[12,66,288,402] visible\n"
      "#8 rect=[75,197,225,272] local=[63,131,213,206] clip=[12,66,288,402] visible\n"
      "#9 rect=[12,408,288,468] local=[12,408,288,468] clip=none visible\n"
      "#10 rect=[168,408,288,468] local=[156,0,276,60] clip=none visible\n"
      "#11 rect=[36,408,156,468] local=[24,0,144,60] clip=none visible\n"
      "#12 rect=[12,408,24,468] local=[0,0,12,60] clip=none visible\n";
  check(text == expected_text, "the panel text:\n" + text);
}

// ---- A large tree, no recursion ------------------------------------------------------------

void testLargeTrees() {
  constexpr std::size_t count = 100000;
  using Clock = std::chrono::steady_clock;
  // Nesting 100000 deep: a chain of fills, every one clipping its children.
  std::vector<Node> chain;
  chain.reserve(count);
  chain.push_back(rootNode());
  for (std::size_t i = 1; i < count; ++i) {
    Node n = makeAnchored(static_cast<std::uint32_t>(i - 1), HorizontalMode::physical,
                          {{0, 0}, {1, 1}}, {0, 0, 0, 0});
    n.clip_children = true;
    chain.push_back(n);
  }
  auto start = Clock::now();
  auto deep = layout(chain, options(64, 32), {});
  const auto deep_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
  if (check(deep.has_value(), "a chain 100000 deep lays out")) {
    check(deep->size() == count, "one result per node");
    checkRect("the deepest node", deep->back().rect, rect(0, 0, 64, 32));
    check(deep->back().clip_state == ClipState::clipped && deep->back().visible,
          "clipped and visible");
    checkRect("its clip", deep->back().clip, rect(0, 0, 64, 32));
    checkRect("its local rectangle", deep->back().local_rect, rect(0, 0, 64, 32));
  }

  // A flat stack of 100000 weighted children over 100000 pixels: one pixel each.
  std::vector<Node> wide;
  wide.reserve(count);
  wide.push_back(stackRoot(StackDirection::left_to_right, MainAlign::start, 0));
  for (std::size_t i = 1; i < count; ++i) {
    wide.push_back(makeFlow(0, HorizontalMode::physical, {0, 0}, 1, CrossAlign::stretch));
  }
  start = Clock::now();
  auto row = layout(
      wide, options(static_cast<float>(count - 1), 20, Direction::ltr, 1.0F, SnapPolicy::edges),
      {});
  const auto wide_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
  if (check(row.has_value(), "a stack of 99999 children lays out")) {
    bool exact = true;
    for (std::size_t i = 1; i < count; ++i) {
      exact = exact && (*row)[i].rect.min.x == static_cast<float>(i - 1) &&
              (*row)[i].rect.max.x == static_cast<float>(i);
    }
    check(exact, "every child is exactly one pixel wide, no gap and no overlap");
  }

  // Content-sized children: one call per child when the width is the natural one.
  Measurer m;
  m.chars.assign(count, 3);
  std::vector<Node> labels;
  labels.reserve(count);
  labels.push_back(rootNode());
  for (std::size_t i = 1; i < count; ++i) {
    Node n = makeAnchored(0, HorizontalMode::physical, {{0, 0}, {0, 0}}, {0, 0, 0, 0});
    n.content_sized = true;
    labels.push_back(n);
  }
  auto lab = layout(labels, options(100, 100), MeasureView::bind(m));
  check(lab.has_value() && m.calls.size() == count - 1, "one measure call per natural-size label");

  // Linear time: the bound is very generous
  // (a Debug build on a loaded machine); a quadratic algorithm misses it by orders of magnitude.
  check(deep_ms < 20000 && wide_ms < 20000,
        "the large trees take seconds at most, not quadratic time");
  std::printf("large: chain=%lld ms, stack=%lld ms\n", static_cast<long long>(deep_ms),
              static_cast<long long>(wide_ms));
}

// ---- The thread statement ------------------------------------------------------------------

void testThreads() {
  // layout is a pure function: calls on the same const array run on several threads, each with its
  // own callable, and give the result of a single-threaded call. (This shows no shared state in
  // the results; it is not a race detector run.)
  const Panel p = makePanel();
  const std::uint64_t expected = panelHash(Direction::ltr, 1.5F, SnapPolicy::edges);
  std::vector<std::uint64_t> hashes(4, 0);
  std::vector<std::thread> threads;
  threads.reserve(hashes.size());
  for (std::size_t t = 0; t < hashes.size(); ++t) {
    threads.emplace_back([&, t] {
      std::uint64_t last = 0;
      for (int i = 0; i < 50; ++i) {
        Measurer m;
        m.chars = p.chars;
        const auto result =
            layout(p.nodes, options(300, 480, Direction::ltr, 1.5F, SnapPolicy::edges),
                   MeasureView::bind(m));
        last = result ? hashResults(*result) : 0;
      }
      hashes[t] = last;
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }
  for (const std::uint64_t hash : hashes) {
    check(hash == expected, "a result computed on another thread is the same");
  }
}

} // namespace

int main() {
  test_name = "ui.scale";
  testAgainstReference();
  testProperties();
  testGolden();
  testLargeTrees();
  testThreads();
  return finish("scale");
}
