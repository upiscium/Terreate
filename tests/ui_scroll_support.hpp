// Shared helpers of the Ui scrolling tests (#300 part 2): builders for scroll containers, a layout
// run with scroll offsets, a hash that includes the scroll state, and a rig that owns the node
// array, the application's offset array, the layout, the interaction state and the event log, and
// applies `scroll_changed` events the way an application would (store, relayout).
#ifndef TERREATE_TESTS_UI_SCROLL_SUPPORT_HPP
#define TERREATE_TESTS_UI_SCROLL_SUPPORT_HPP

#include "ui_interaction_support.hpp"

namespace ui_test {

class Lcg {
public:
  explicit Lcg(std::uint64_t seed) : state_(seed) {}
  std::uint32_t next() {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<std::uint32_t>(state_ >> 33);
  }
  std::uint32_t below(std::uint32_t n) { return next() % n; }

private:
  std::uint64_t state_;
};

/// An absolute scroll container.
inline Node scrollBox(std::uint32_t parent, float x, float y, float w, float h, ScrollAxes axes) {
  return makeScrollContainer(makeAbsolute(parent, HorizontalMode::physical, {x, y}, {w, h}), axes);
}

/// 0 root; 1 the list, 100 x 100 at the origin, vertical; 2.. `rows` rows of 100 x 30, stacked.
inline std::vector<Node> listTree(int rows, ScrollAxes axes = ScrollAxes::vertical) {
  std::vector<Node> nodes = {rootNode(), scrollBox(0, 0, 0, 100, 100, axes)};
  for (int i = 0; i < rows; ++i) {
    nodes.push_back(box(1, 0, static_cast<float>(30 * i), 100, 30));
  }
  return nodes;
}

inline std::vector<ScrollOffset> zeros(const std::vector<Node> &nodes) {
  return std::vector<ScrollOffset>(nodes.size(), ScrollOffset{0.0F, 0.0F});
}

/// Lays out with scroll offsets; the layout must succeed.
inline std::vector<NodeLayout> runScroll(const std::vector<Node> &nodes,
                                         const std::vector<ScrollOffset> &offsets,
                                         const LayoutOptions &opts) {
  auto result = layout(nodes, opts, offsets, {});
  if (!check(result.has_value(), "scrolled layout succeeds")) {
    if (!result) {
      std::fprintf(stderr, "  error: %s / %s\n", result.error().context().c_str(),
                   result.error().detail().c_str());
    }
    return std::vector<NodeLayout>(nodes.size());
  }
  check(validate(*result).has_value(), "the scrolled result validates");
  return std::move(*result);
}

inline void hashVec(std::uint64_t &hash, const Vec2 &v) {
  hashFloat(hash, v.x);
  hashFloat(hash, v.y);
}

/// `hashResults` plus the scroll state of every node.
inline std::uint64_t hashScrolled(const std::vector<NodeLayout> &results) {
  std::uint64_t hash = hashResults(results);
  for (const NodeLayout &r : results) {
    const std::uint8_t flags =
        static_cast<std::uint8_t>((r.scroll.container ? 1U : 0U) | (r.scroll.reversed_x ? 2U : 0U));
    hashBytes(hash, &flags, 1);
    hashFloat(hash, r.scroll.content_scale);
    hashFloat(hash, r.scroll.content_size.width);
    hashFloat(hash, r.scroll.content_size.height);
    hashVec(hash, r.scroll.max_offset);
    hashVec(hash, r.scroll.offset_px);
    hashVec(hash, r.scroll.offset);
  }
  return hash;
}

inline bool sameOffset(const ScrollOffset &a, const ScrollOffset &b) {
  return a.x == b.x && a.y == b.y;
}

inline constexpr InteractionOptions scroll_options{CapturePolicy::none, FocusOnPress::never,
                                                   TabWrap::wrap, 30.0F, 4.0F};

/// The application side of a scrolling UI.
struct ScrollRig {
  std::vector<Node> nodes;
  std::vector<ScrollOffset> offsets;
  std::vector<NodeLayout> results;
  std::vector<NodeInteraction> flags;
  InteractionState state;
  InteractionOptions opts = scroll_options;
  LayoutOptions lopts = options(400, 300);
  std::vector<InteractionEvent> events;
  /// Whether `send` stores the offsets of `scroll_changed` events and lays out again.
  bool apply = true;
  /// Whether the text `send` returns leaves out the `hover_enter` / `hover_leave` lines (the
  /// events are all kept in `events`).
  bool hide_hover = false;

  void setup(std::vector<Node> tree, const LayoutOptions &layout_options) {
    nodes = std::move(tree);
    lopts = layout_options;
    offsets.assign(nodes.size(), ScrollOffset{0.0F, 0.0F});
    flags.assign(nodes.size(), inert_node);
    relayout();
  }
  void relayout() { results = runScroll(nodes, offsets, lopts); }
  [[nodiscard]] InteractionView view() const {
    return InteractionView{nodes, results, flags, offsets};
  }

  /// Sends one event that must succeed, applies its scroll events, returns the text of the events
  /// it produced.
  std::string send(const InputEvent &event) {
    events.clear();
    const auto result = processEvent(state, view(), opts, event, events);
    if (!check(result.has_value(), "processEvent succeeds")) {
      if (!result) {
        std::fprintf(stderr, "  error: %s\n", result.error().detail().c_str());
      }
      return {};
    }
    if (apply) {
      for (const InteractionEvent &e : events) {
        if (e.kind == InteractionEventKind::scroll_changed) {
          offsets[e.node] = ScrollOffset{e.scroll_offset.x, e.scroll_offset.y};
        }
      }
      relayout();
      std::vector<InteractionEvent> extra;
      check(revalidate(state, view(), extra).has_value(), "revalidate succeeds");
      for (const InteractionEvent &e : extra) {
        events.push_back(e);
      }
    }
    std::string text = dump(events);
    if (hide_hover) {
      std::string kept;
      std::size_t begin = 0;
      while (begin < text.size()) {
        const std::size_t end = text.find('\n', begin) + 1;
        const std::string line = text.substr(begin, end - begin);
        if (line.rfind("hover_", 0) != 0) {
          kept += line;
        }
        begin = end;
      }
      text = kept;
    }
    return text;
  }
};

inline InputEvent wheel(float dx, float dy, ScrollUnit unit = ScrollUnit::pixels) {
  return Scrolled{{dx, dy}, unit};
}

} // namespace ui_test

#endif // TERREATE_TESTS_UI_SCROLL_SUPPORT_HPP
