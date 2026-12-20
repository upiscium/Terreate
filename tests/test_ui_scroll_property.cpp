// #300 part 2: a scripted session over a long scrollable list (1000 rows), and randomized
// properties. The layout of random trees of scroll containers is compared with a slow reference
// that works in a different way (place everything unscrolled, then add the translation of every
// scroll ancestor); random sessions of wheel, drag, press, release, leave, focus loss and
// scrollIntoView keep the invariants: the stored offsets are always the effective (clamped)
// ones, laying out again is a fixed point, every press is paired with a pointer_up or a
// cancelled, every drag with its end, and a hit target is never outside its effective clip; and
// wheel events are compared with a brute-force routing. CPU-only: links Ui alone.
#include "ui_scroll_support.hpp"

#include <limits>

namespace {
using namespace ui_test;

// --- a long list ---------------------------------------------------------------------------------

void testLongList() {
  constexpr int rows = 1000;
  std::vector<Node> nodes = {rootNode(), scrollBox(0, 0, 0, 400, 300, ScrollAxes::vertical)};
  for (int i = 0; i < rows; ++i) {
    nodes.push_back(box(1, 0, static_cast<float>(30 * i), 400, 30));
  }
  ScrollRig rig;
  rig.setup(nodes, options(400, 300));
  for (std::size_t i = 2; i < nodes.size(); ++i) {
    rig.flags[i] = pointer_node;
  }
  rig.hide_hover = true;
  check(rig.results[1].scroll.content_size.height == 30000.0F &&
            rig.results[1].scroll.max_offset.y == 29700.0F,
        "1000 rows of 30: content 30000, max 29700");
  rig.send(moveTo(200, 150));

  std::size_t scroll_events = 0;
  float previous = 0.0F;
  for (int step = 1; step <= 1100; ++step) {
    rig.send(wheel(0, 1, ScrollUnit::lines)); // 30 px a line
    for (const InteractionEvent &e : rig.events) {
      if (e.kind == InteractionEventKind::scroll_changed) {
        ++scroll_events;
        check(e.scroll_delta.y > 0.0F && e.scroll_offset.y > previous, "monotonic");
        check(e.scroll_offset.y - previous == e.scroll_delta.y, "the delta is the difference");
        previous = e.scroll_offset.y;
      }
    }
    const float expected = std::min(30.0F * static_cast<float>(step), 29700.0F);
    if (!check(rig.offsets[1].y == expected, "offset after step " + std::to_string(step))) {
      return;
    }
    const auto hit = hitTest(rig.results, rig.flags, {200.0F, 150.0F});
    const auto row = static_cast<std::uint32_t>(std::floor((expected + 150.0F) / 30.0F));
    if (!check(hit.has_value() && hit->target == 2 + row,
               "the row under the pointer after step " + std::to_string(step))) {
      return;
    }
  }
  check(scroll_events == 990, "exactly 990 scroll events: the last 110 wheels are no-ops");
  check(rig.state.hovered == 2 + 995,
        "the hover followed the content under the still pointer (row 995 at the end)");

  // Drag back up by pulling down (content follows the pointer), over many moves.
  rig.send(pressButton());
  rig.send(moveTo(200, 160)); // 10 down: past the threshold, the drag starts here
  check(rig.state.dragged == 1, "the drag starts (at the end, dragging down moves content down)");
  for (int step = 1; step <= 200; ++step) {
    rig.send(moveTo(200, 160.0F + 1.0F * static_cast<float>(step % 100)));
  }
  check(rig.offsets[1].y >= 0.0F && rig.offsets[1].y <= 29700.0F, "inside the range");
  const float offset = rig.offsets[1].y;
  rig.send(releaseButton());
  check(rig.state.dragged == no_node, "released");
  check(rig.offsets[1].y == offset, "the release does not move the content");

  // scrollIntoView of row 500, applied, lays it out inside the viewport.
  const std::uint32_t target = 2 + 500;
  auto into =
      scrollIntoView(rig.nodes, rig.results, rig.offsets, 1, target, ScrollIntoViewOptions{0.0F});
  if (check(into.has_value(), "scrollIntoView on a long list")) {
    rig.offsets[1] = *into;
    rig.relayout();
    check(rig.results[target].rect.min.y >= 0.0F && rig.results[target].rect.max.y <= 300.0F &&
              rig.results[target].visible,
          "row 500 is inside the viewport");
    const auto again =
        scrollIntoView(rig.nodes, rig.results, rig.offsets, 1, target, ScrollIntoViewOptions{0.0F});
    check(again && again->y == rig.offsets[1].y, "scrolling into view is idempotent");
  }
}

// --- the reference layout ------------------------------------------------------------------------

struct Box {
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

struct RefContainer {
  double content_w = 0, content_h = 0, max_x = 0, max_y = 0, off_x = 0, off_y = 0;
};

struct Reference {
  std::vector<Box> rect;
  std::vector<RefContainer> info;
};

/// Places every node unscrolled, derives each container's effective offset from the unscrolled
/// rectangles, and adds the translation of every strict scroll ancestor.
Reference referenceLayout(const std::vector<Node> &nodes, const std::vector<ScrollOffset> &offsets,
                          float root_w, float root_h, bool rtl, double scale) {
  const std::size_t n = nodes.size();
  Reference ref;
  std::vector<Box> unscrolled(n);
  ref.info.assign(n, RefContainer{});
  ref.rect.assign(n, Box{});
  unscrolled[0] = Box{0, 0, root_w, root_h};
  for (std::size_t i = 1; i < n; ++i) {
    const Node &node = nodes[i];
    const Box &p = unscrolled[node.parent];
    const double lo = static_cast<double>(node.position.x) * scale;
    const double w = static_cast<double>(node.size.width) * scale;
    const double lo_y = static_cast<double>(node.position.y) * scale;
    const double h = static_cast<double>(node.size.height) * scale;
    Box b;
    if (rtl && node.horizontal == HorizontalMode::logical) {
      b.x1 = p.x1 - lo;
      b.x0 = b.x1 - w;
    } else {
      b.x0 = p.x0 + lo;
      b.x1 = b.x0 + w;
    }
    b.y0 = p.y0 + lo_y;
    b.y1 = b.y0 + h;
    unscrolled[i] = b;
  }
  for (std::size_t c = 0; c < n; ++c) {
    if (!isScrollContainer(nodes[c])) {
      continue;
    }
    RefContainer &r = ref.info[c];
    double min_x = 1e300, max_x = -1e300, max_y = -1e300;
    bool any = false;
    for (std::size_t i = 1; i < n; ++i) {
      if (nodes[i].parent != c) {
        continue;
      }
      any = true;
      min_x = std::min(min_x, unscrolled[i].x0);
      max_x = std::max(max_x, unscrolled[i].x1);
      max_y = std::max(max_y, unscrolled[i].y1);
    }
    const Box &v = unscrolled[c];
    if (any) {
      r.content_w = std::max(rtl ? v.x1 - min_x : max_x - v.x0, 0.0);
      r.content_h = std::max(max_y - v.y0, 0.0);
    }
    const bool sx =
        nodes[c].scroll == ScrollAxes::horizontal || nodes[c].scroll == ScrollAxes::both;
    const bool sy = nodes[c].scroll == ScrollAxes::vertical || nodes[c].scroll == ScrollAxes::both;
    r.max_x = sx ? std::max(r.content_w - (v.x1 - v.x0), 0.0) : 0.0;
    r.max_y = sy ? std::max(r.content_h - (v.y1 - v.y0), 0.0) : 0.0;
    r.off_x =
        sx ? std::min(std::max(static_cast<double>(offsets[c].x) * scale, 0.0), r.max_x) : 0.0;
    r.off_y =
        sy ? std::min(std::max(static_cast<double>(offsets[c].y) * scale, 0.0), r.max_y) : 0.0;
  }
  for (std::size_t i = 0; i < n; ++i) {
    double tx = 0.0;
    double ty = 0.0;
    for (std::size_t a = i == 0 ? no_node : nodes[i].parent; a != no_node; a = nodes[a].parent) {
      if (isScrollContainer(nodes[a])) {
        tx += rtl ? ref.info[a].off_x : -ref.info[a].off_x;
        ty -= ref.info[a].off_y;
      }
    }
    ref.rect[i] = Box{unscrolled[i].x0 + tx, unscrolled[i].y0 + ty, unscrolled[i].x1 + tx,
                      unscrolled[i].y1 + ty};
  }
  return ref;
}

struct Tree {
  std::vector<Node> nodes;
  LayoutOptions lopts;
  bool rtl;
  double scale;
};

Tree randomTree(Lcg &rng, bool snap) {
  Tree t;
  t.rtl = rng.below(2) == 1;
  static constexpr float scales[] = {1.0F, 1.5F, 2.0F};
  const float scale = scales[rng.below(3)];
  t.scale = static_cast<double>(scale);
  t.lopts = options(400, 300, t.rtl ? Direction::rtl : Direction::ltr, scale,
                    snap ? SnapPolicy::edges : SnapPolicy::none);
  Node root = rootNode();
  if (rng.below(100) < 20) {
    root = makeScrollContainer(root, static_cast<ScrollAxes>(2 + rng.below(3)));
  }
  t.nodes.push_back(root);
  const std::uint32_t count = 4 + rng.below(30);
  for (std::uint32_t i = 1; i < count; ++i) {
    const std::uint32_t parent = rng.below(i);
    const auto mode = rng.below(2) == 1 ? HorizontalMode::logical : HorizontalMode::physical;
    const Vec2 pos{static_cast<float>(rng.below(160)) * 0.5F - 20.0F,
                   static_cast<float>(rng.below(160)) * 0.5F - 20.0F};
    const Size2 size{static_cast<float>(rng.below(300)) * 0.5F + 10.0F,
                     static_cast<float>(rng.below(300)) * 0.5F + 10.0F};
    Node node = makeAbsolute(parent, mode, pos, size);
    const std::uint32_t kind = rng.below(100);
    if (kind < 35) {
      node = makeScrollContainer(node, static_cast<ScrollAxes>(2 + rng.below(3)));
    } else if (kind < 50) {
      node.clip_children = true;
    }
    t.nodes.push_back(node);
  }
  return t;
}

std::vector<ScrollOffset> randomOffsets(Lcg &rng, const std::vector<Node> &nodes) {
  std::vector<ScrollOffset> offsets(nodes.size());
  for (ScrollOffset &o : offsets) {
    o = {static_cast<float>(rng.below(1200)) * 0.5F - 50.0F,
         static_cast<float>(rng.below(1200)) * 0.5F - 50.0F};
  }
  return offsets;
}

void testAgainstReference() {
  Lcg rng(0x5eed);
  std::size_t containers = 0;
  std::size_t clamped = 0;
  for (int trial = 0; trial < 600; ++trial) {
    const Tree t = randomTree(rng, false);
    const auto offsets = randomOffsets(rng, t.nodes);
    const auto at = runScroll(t.nodes, offsets, t.lopts);
    const Reference ref = referenceLayout(t.nodes, offsets, 400, 300, t.rtl, t.scale);
    for (std::size_t i = 0; i < t.nodes.size(); ++i) {
      const Rect expected =
          rect(static_cast<float>(ref.rect[i].x0), static_cast<float>(ref.rect[i].y0),
               static_cast<float>(ref.rect[i].x1), static_cast<float>(ref.rect[i].y1));
      if (!check(near(at[i].rect, expected, 2e-3F),
                 "trial " + std::to_string(trial) + " node " + std::to_string(i) + ": expected " +
                     describe(expected) + " got " + describe(at[i].rect))) {
        return;
      }
      if (!isScrollContainer(t.nodes[i])) {
        check(!at[i].scroll.container, "not a container");
        continue;
      }
      ++containers;
      const RefContainer &r = ref.info[i];
      const ScrollInfo &s = at[i].scroll;
      check(std::fabs(static_cast<double>(s.content_size.width) - r.content_w) < 2e-3 &&
                std::fabs(static_cast<double>(s.content_size.height) - r.content_h) < 2e-3,
            "content size");
      check(std::fabs(static_cast<double>(s.max_offset.x) - r.max_x) < 2e-3 &&
                std::fabs(static_cast<double>(s.max_offset.y) - r.max_y) < 2e-3,
            "max offset");
      check(std::fabs(static_cast<double>(s.offset_px.x) - r.off_x) < 2e-3 &&
                std::fabs(static_cast<double>(s.offset_px.y) - r.off_y) < 2e-3,
            "effective offset (physical)");
      check(s.offset.x >= 0.0F && s.offset.y >= 0.0F, "logical offset not negative");
      clamped += (r.off_x != static_cast<double>(offsets[i].x) * t.scale ||
                  r.off_y != static_cast<double>(offsets[i].y) * t.scale)
                     ? 1U
                     : 0U;
    }
  }
  check(containers > 500 && clamped > 100, "the random trees exercise containers and clamping");
}

// --- random sessions -----------------------------------------------------------------------------

bool insideVisible(const NodeLayout &node, Vec2 p) {
  if (node.clip_state == ClipState::empty) {
    return false;
  }
  const auto in = [&](const Rect &r) {
    return p.x >= r.min.x && p.x < r.max.x && p.y >= r.min.y && p.y < r.max.y;
  };
  return in(node.rect) && (node.clip_state != ClipState::clipped || in(node.clip));
}

void testSessions() {
  Lcg rng(0xfeed);
  std::size_t scrolls = 0;
  std::size_t drags = 0;
  std::size_t wheels = 0;
  std::size_t into_calls = 0;
  for (int trial = 0; trial < 120; ++trial) {
    Tree t = randomTree(rng, rng.below(2) == 1);
    ScrollRig rig;
    rig.setup(t.nodes, t.lopts);
    rig.opts.capture = CapturePolicy::automatic_while_pressed;
    rig.hide_hover = true;
    for (std::size_t i = 1; i < rig.nodes.size(); ++i) {
      rig.flags[i] = rng.below(100) < 70 ? pointer_node : inert_node;
    }
    rig.relayout();
    std::size_t downs = 0;
    std::size_t ends = 0;
    std::size_t drag_started = 0;
    std::size_t drag_ended = 0;
    for (int step = 0; step < 150; ++step) {
      const std::uint32_t pick = rng.below(100);
      std::string text;
      if (pick < 45) {
        text = rig.send(moveTo(static_cast<float>(rng.below(840)) * 0.5F - 10.0F,
                               static_cast<float>(rng.below(640)) * 0.5F - 10.0F));
      } else if (pick < 55) {
        text = rig.send(pressButton());
      } else if (pick < 66) {
        text = rig.send(releaseButton());
      } else if (pick < 80) {
        ++wheels;
        text = rig.send(wheel(static_cast<float>(rng.below(200)) - 100.0F,
                              static_cast<float>(rng.below(200)) - 100.0F,
                              rng.below(2) == 1 ? ScrollUnit::pixels : ScrollUnit::lines));
      } else if (pick < 83) {
        text = rig.send(PointerLeft{});
      } else if (pick < 85) {
        text = rig.send(WindowFocusChanged{rng.below(2) == 1});
      } else {
        // scrollIntoView of a random descendant of a random container, applied.
        const std::uint32_t target =
            1 + rng.below(static_cast<std::uint32_t>(rig.nodes.size() - 1));
        const auto chain =
            scrollIntoViewChain(rig.nodes, rig.results, rig.offsets, target,
                                ScrollIntoViewOptions{static_cast<float>(rng.below(10))});
        if (!check(chain.has_value(), "scrollIntoViewChain succeeds")) {
          return;
        }
        ++into_calls;
        rig.events.clear();
        for (const ScrollChange &c : *chain) {
          rig.offsets[c.node] = c.offset;
        }
        rig.relayout();
        std::vector<InteractionEvent> extra;
        check(revalidate(rig.state, rig.view(), extra).has_value(), "revalidate");
        rig.events = extra;
        if (!chain->empty()) {
          // The target is now inside the viewport of every container that had to move, unless it
          // is larger than that viewport or the container is clipped by an outer one.
          const auto again = scrollIntoViewChain(rig.nodes, rig.results, rig.offsets, target,
                                                 ScrollIntoViewOptions{0.0F});
          check(again.has_value(), "second chain succeeds");
        }
      }
      for (const InteractionEvent &e : rig.events) {
        downs += e.kind == InteractionEventKind::pointer_down ? 1U : 0U;
        ends += (e.kind == InteractionEventKind::pointer_up ||
                 e.kind == InteractionEventKind::cancelled)
                    ? 1U
                    : 0U;
        drag_started += e.kind == InteractionEventKind::drag_started ? 1U : 0U;
        drag_ended += e.kind == InteractionEventKind::drag_ended ? 1U : 0U;
        if (e.kind == InteractionEventKind::scroll_changed) {
          ++scrolls;
          check(e.scroll_delta.x != 0.0F || e.scroll_delta.y != 0.0F, "no zero scroll event");
          check(e.scroll_offset.x >= 0.0F && e.scroll_offset.y >= 0.0F, "offset not negative");
        }
      }
      // After every step: the stored offsets are the effective ones, and laying out is a fixed
      // point.
      for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
        if (!isScrollContainer(rig.nodes[i])) {
          continue;
        }
        const ScrollInfo &s = rig.results[i].scroll;
        if (!check(s.offset.x >= 0.0F && s.offset.y >= 0.0F && s.offset_px.x <= s.max_offset.x &&
                       s.offset_px.y <= s.max_offset.y,
                   "offsets within [0, max] after step " + std::to_string(step))) {
          return;
        }
        if (rig.nodes[i].scroll == ScrollAxes::horizontal ||
            rig.nodes[i].scroll == ScrollAxes::both) {
          check(rig.offsets[i].x >= 0.0F, "stored x not negative");
        }
      }
      const auto fixed = runScroll(rig.nodes, rig.offsets, rig.lopts);
      std::vector<ScrollOffset> stored = rig.offsets;
      for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
        if (isScrollContainer(rig.nodes[i])) {
          stored[i] = {fixed[i].scroll.offset.x, fixed[i].scroll.offset.y};
        }
      }
      const auto restored = runScroll(rig.nodes, stored, rig.lopts);
      if (!check(hashScrolled(fixed) == hashScrolled(restored),
                 "the effective offsets are a fixed point (trial " + std::to_string(trial) +
                     " step " + std::to_string(step) + ")")) {
        return;
      }
      // A hit target is never outside the effective clip.
      for (int p = 0; p < 4; ++p) {
        const Vec2 point{static_cast<float>(rng.below(840)) * 0.5F - 10.0F,
                         static_cast<float>(rng.below(640)) * 0.5F - 10.0F};
        const auto hit = hitTest(rig.results, rig.flags, point);
        if (hit && hit->node != no_node) {
          if (!check(insideVisible(rig.results[hit->node], point),
                     "the hit node is inside its visible area")) {
            return;
          }
        }
      }
    }
    // Close the session: leaving the window cancels a press and ends a drag.
    rig.send(PointerLeft{});
    for (const InteractionEvent &e : rig.events) {
      downs += e.kind == InteractionEventKind::pointer_down ? 1U : 0U;
      ends +=
          (e.kind == InteractionEventKind::pointer_up || e.kind == InteractionEventKind::cancelled)
              ? 1U
              : 0U;
      drag_started += e.kind == InteractionEventKind::drag_started ? 1U : 0U;
      drag_ended += e.kind == InteractionEventKind::drag_ended ? 1U : 0U;
    }
    check(downs == ends, "every pointer_down is paired with a pointer_up or a cancelled (trial " +
                             std::to_string(trial) + "): " + std::to_string(downs) + " vs " +
                             std::to_string(ends));
    check(drag_started == drag_ended, "every drag_started has a drag_ended");
    check(rig.state.dragged == no_node && rig.state.pressed == no_node, "nothing left active");
    drags += drag_started;
  }
  check(scrolls > 200 && drags > 20 && wheels > 1000 && into_calls > 500,
        "the sessions exercise wheels, drags and scrollIntoView (scrolls " +
            std::to_string(scrolls) + ", drags " + std::to_string(drags) + ")");
}

// --- wheel routing against a brute-force reference -----------------------------------------------

void testWheelReference() {
  Lcg rng(0xc0ffee);
  std::size_t chained = 0;
  std::size_t routed = 0;
  for (int trial = 0; trial < 300; ++trial) {
    Tree t = randomTree(rng, false);
    // Only scroll containers matter, and every node is inert: no node swallows a hit.
    std::vector<ScrollOffset> offsets = randomOffsets(rng, t.nodes);
    ScrollRig rig;
    rig.setup(t.nodes, t.lopts);
    rig.offsets = offsets;
    rig.relayout();
    rig.apply = false;
    for (int e = 0; e < 8; ++e) {
      const Vec2 point{static_cast<float>(rng.below(800)) * 0.5F,
                       static_cast<float>(rng.below(600)) * 0.5F};
      rig.send(moveTo(point.x, point.y));
      const float dx = static_cast<float>(rng.below(400)) - 200.0F;
      const float dy = static_cast<float>(rng.below(400)) - 200.0F;
      // Brute force: the container that is under the point with the highest index, its chain, and
      // per axis the first that can move.
      std::uint32_t innermost = no_node;
      for (std::uint32_t i = 0; i < rig.nodes.size(); ++i) {
        if (isScrollContainer(rig.nodes[i]) && insideVisible(rig.results[i], point)) {
          innermost = i;
        }
      }
      struct Expect {
        std::uint32_t node;
        double nx, ny;
        bool has_x, has_y;
      };
      std::vector<Expect> expect;
      if (innermost != no_node) {
        const bool rtl = rig.results[innermost].scroll.reversed_x;
        const double ox = rtl ? -static_cast<double>(dx) : static_cast<double>(dx);
        const double oy = static_cast<double>(dy);
        std::uint32_t take_x = no_node;
        std::uint32_t take_y = no_node;
        std::vector<std::uint32_t> chain;
        for (std::uint32_t c = innermost; c != no_node; c = rig.nodes[c].parent) {
          if (isScrollContainer(rig.nodes[c])) {
            chain.push_back(c);
          }
        }
        for (const std::uint32_t c : chain) {
          const ScrollInfo &s = rig.results[c].scroll;
          const double scale = static_cast<double>(s.content_scale);
          const double cur_x = std::min(std::max(static_cast<double>(offsets[c].x) * scale, 0.0),
                                        static_cast<double>(s.max_offset.x));
          const double cur_y = std::min(std::max(static_cast<double>(offsets[c].y) * scale, 0.0),
                                        static_cast<double>(s.max_offset.y));
          const double nx =
              std::min(std::max(cur_x + ox, 0.0), static_cast<double>(s.max_offset.x));
          const double ny =
              std::min(std::max(cur_y + oy, 0.0), static_cast<double>(s.max_offset.y));
          const bool sx = rig.nodes[c].scroll == ScrollAxes::horizontal ||
                          rig.nodes[c].scroll == ScrollAxes::both;
          const bool sy = rig.nodes[c].scroll == ScrollAxes::vertical ||
                          rig.nodes[c].scroll == ScrollAxes::both;
          if (take_x == no_node && sx && ox != 0.0 && std::fabs(nx - cur_x) > 1e-4) {
            take_x = c;
          }
          if (take_y == no_node && sy && oy != 0.0 && std::fabs(ny - cur_y) > 1e-4) {
            take_y = c;
          }
        }
        for (const std::uint32_t c : chain) {
          if (c != take_x && c != take_y) {
            continue;
          }
          const ScrollInfo &s = rig.results[c].scroll;
          const double scale = static_cast<double>(s.content_scale);
          const double cur_x = std::min(std::max(static_cast<double>(offsets[c].x) * scale, 0.0),
                                        static_cast<double>(s.max_offset.x));
          const double cur_y = std::min(std::max(static_cast<double>(offsets[c].y) * scale, 0.0),
                                        static_cast<double>(s.max_offset.y));
          Expect ex{c, cur_x, cur_y, c == take_x, c == take_y};
          if (c == take_x) {
            ex.nx = std::min(std::max(cur_x + ox, 0.0), static_cast<double>(s.max_offset.x));
          }
          if (c == take_y) {
            ex.ny = std::min(std::max(cur_y + oy, 0.0), static_cast<double>(s.max_offset.y));
          }
          expect.push_back(ex);
        }
        chained += chain.size() > 1 && take_x != innermost && take_y != innermost ? 1U : 0U;
      }
      rig.send(wheel(dx, dy));
      std::vector<const InteractionEvent *> got;
      for (const InteractionEvent &ev : rig.events) {
        if (ev.kind == InteractionEventKind::scroll_changed) {
          got.push_back(&ev);
        }
      }
      if (!check(got.size() == expect.size(),
                 "trial " + std::to_string(trial) + ": " + std::to_string(got.size()) +
                     " scroll events, expected " + std::to_string(expect.size()))) {
        return;
      }
      for (std::size_t k = 0; k < got.size(); ++k) {
        const ScrollInfo &s = rig.results[expect[k].node].scroll;
        const double scale = static_cast<double>(s.content_scale);
        check(got[k]->node == expect[k].node, "the same container");
        check(std::fabs(static_cast<double>(got[k]->scroll_offset.x) * scale - expect[k].nx) <
                      2e-3 &&
                  std::fabs(static_cast<double>(got[k]->scroll_offset.y) * scale - expect[k].ny) <
                      2e-3,
              "the same new offset");
        ++routed;
      }
    }
  }
  check(routed > 100 && chained > 5, "the routing reference covered chains (" +
                                         std::to_string(routed) + " events, " +
                                         std::to_string(chained) + " chained)");
}

} // namespace

int main() {
  test_name = "ui.scroll_property";
  testLongList();
  testAgainstReference();
  testSessions();
  testWheelReference();
  return finish("scroll_property");
}
