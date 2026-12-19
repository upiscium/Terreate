// #299: the node array, its validation, every UiError, the options, the result validation and the
// text dump. CPU-only: this test links Terreate::Ui alone.
#include "ui_test_support.hpp"

#include <limits>
#include <type_traits>
#include <utility>

namespace {
using namespace ui_test;

// The tests build values that are not named enumerators on purpose (0 and out of range), which the
// static analyser reports as an out of range enum cast.
// NOLINTBEGIN(clang-analyzer-optin.core.EnumCastOutOfRange)
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

std::vector<Node> twoNodes() {
  return {rootNode(), makeAnchored(0, HorizontalMode::physical, {{0, 0}, {1, 1}}, {0, 0, 0, 0})};
}

bool refused(const std::vector<Node> &nodes, UiError error, const std::string &what) {
  const auto direct = validate(nodes);
  const auto through = layout(nodes, options(100, 100), {});
  const bool ok = hasError(direct, error) && hasError(through, error);
  return check(ok, what + ": validate and layout report the error");
}

void testErrorEnumeration() {
  check(std::string(ui_error_category().name()) == "terreate.ui", "category name");
  check(static_cast<int>(UiError::non_finite_input) == 1, "values start at 1");
  const UiError all[] = {
      UiError::non_finite_input, UiError::invalid_size,      UiError::invalid_range,
      UiError::invalid_scale,    UiError::invalid_option,    UiError::invalid_parent,
      UiError::empty_tree,       UiError::measure_not_bound, UiError::invalid_measure_result,
      UiError::invalid_result,   UiError::too_many_nodes,    UiError::value_overflow};
  int expected = 1;
  for (const UiError error : all) {
    check(static_cast<int>(error) == expected++, "values are consecutive and appended only");
    check(!make_error_code(error).message().empty() &&
              make_error_code(error).message() != "unknown ui error",
          "every value has a message");
    check(make_error_code(error).category() == ui_error_category(), "category of the code");
  }
  const std::error_code converted = UiError::empty_tree;
  check(converted == make_error_code(UiError::empty_tree), "UiError converts to error_code");
}

void testTreeShape() {
  // The minimum tree: the root alone.
  auto alone = layout(std::vector<Node>{rootNode()}, options(640, 480), {});
  if (check(alone.has_value(), "a root alone lays out")) {
    check(alone->size() == 1, "one result");
    checkRect("root", (*alone)[0].rect, rect(0, 0, 640, 480));
    check((*alone)[0].visible && (*alone)[0].clip_state == ClipState::unclipped, "root visible");
  }
  check(hasError(validate(std::span<const Node>{}), UiError::empty_tree), "empty array");
  check(hasError(layout({}, options(10, 10), {}), UiError::empty_tree), "layout of nothing");

  auto nodes = twoNodes();
  nodes[0].parent = 0;
  refused(nodes, UiError::invalid_parent, "the root has a parent");
  nodes = twoNodes();
  nodes[1].parent = no_parent;
  refused(nodes, UiError::invalid_parent, "a second root");
  nodes = twoNodes();
  nodes[1].parent = 1;
  refused(nodes, UiError::invalid_parent, "a node is its own parent (a cycle of length 1)");
  nodes = twoNodes();
  nodes[1].parent = 7;
  refused(nodes, UiError::invalid_parent, "a parent index outside the array");

  // A cycle 1 -> 2 -> 1 and a forward parent are both parent >= index.
  nodes = {rootNode(), makeAnchored(2, HorizontalMode::physical, {{0, 0}, {1, 1}}, {0, 0, 0, 0}),
           makeAnchored(1, HorizontalMode::physical, {{0, 0}, {1, 1}}, {0, 0, 0, 0})};
  refused(nodes, UiError::invalid_parent, "a cycle");
  const auto failed = validate(nodes);
  check(!failed && failed.error().detail().find("node 1") != std::string::npos,
        "the detail names the node");
  nodes = {rootNode(), makeAnchored(2, HorizontalMode::physical, {{0, 0}, {1, 1}}, {0, 0, 0, 0}),
           makeAnchored(0, HorizontalMode::physical, {{0, 0}, {1, 1}}, {0, 0, 0, 0})};
  refused(nodes, UiError::invalid_parent, "a parent that comes later (no cycle, still refused)");

  // More nodes than a 32-bit index: refused before any element is read.
  const Node single = rootNode();
  const std::span<const Node> huge(&single, static_cast<std::size_t>(0xFFFFFFFFULL));
  check(hasError(validate(huge), UiError::too_many_nodes), "too many nodes");
}

void testNodeFields() {
  auto base = twoNodes();
  auto with = [&](auto &&edit) {
    auto nodes = base;
    edit(nodes[1]);
    return nodes;
  };
  refused(with([](Node &n) { n.placement = static_cast<Placement>(0); }), UiError::invalid_option,
          "placement 0");
  refused(with([](Node &n) { n.placement = static_cast<Placement>(9); }), UiError::invalid_option,
          "placement unnamed");
  refused(with([](Node &n) { n.horizontal = static_cast<HorizontalMode>(0); }),
          UiError::invalid_option, "horizontal 0");
  refused(with([](Node &n) { n.container = static_cast<Container>(0); }), UiError::invalid_option,
          "container 0");
  refused(with([](Node &n) { n.anchors.min.x = kNaN; }), UiError::non_finite_input, "NaN anchor");
  refused(with([](Node &n) { n.anchors.max.y = kInf; }), UiError::non_finite_input,
          "infinite anchor");
  refused(with([](Node &n) { n.offsets.max_x = -kInf; }), UiError::non_finite_input,
          "infinite offset");
  refused(with([](Node &n) { n.min_size.width = -1; }), UiError::invalid_size, "negative min");
  refused(with([](Node &n) { n.max_size.height = -1; }), UiError::invalid_size, "negative max");
  refused(with([](Node &n) { n.min_size.height = kNaN; }), UiError::non_finite_input, "NaN min");
  refused(with([](Node &n) { n.max_size.width = kNaN; }), UiError::non_finite_input, "NaN max");
  refused(with([](Node &n) {
            n.min_size = {10, 0};
            n.max_size = {5, 100};
          }),
          UiError::invalid_range, "min above max");
  check(validate(with([](Node &n) { n.max_size = {kInf, kInf}; })).has_value(),
        "an infinite max is unbounded");
  check(
      hasError(validate(with([](Node &n) { n.min_size.width = kInf; })), UiError::non_finite_input),
      "an infinite min is refused");

  // Absolute.
  refused(with([](Node &n) { n = makeAbsolute(0, HorizontalMode::physical, {kNaN, 0}, {1, 1}); }),
          UiError::non_finite_input, "NaN position");
  refused(with([](Node &n) { n = makeAbsolute(0, HorizontalMode::physical, {0, 0}, {-1, 1}); }),
          UiError::invalid_size, "negative absolute size");
  // Members that the placement does not read are not validated.
  check(validate(with([](Node &n) {
          n.size = {-5, kNaN};
          n.weight = kNaN;
        })).has_value(),
        "a member of another placement is not read");

  // Flow.
  auto stack =
      std::vector<Node>{stackRoot(StackDirection::left_to_right, MainAlign::start, 0),
                        makeFlow(0, HorizontalMode::physical, {10, 10}, 1, CrossAlign::stretch)};
  check(validate(stack).has_value(), "a valid stack");
  auto edit = [&](auto &&fn) {
    auto nodes = stack;
    fn(nodes);
    return nodes;
  };
  refused(edit([](auto &n) { n[1].weight = -1; }), UiError::invalid_size, "negative weight");
  refused(edit([](auto &n) { n[1].weight = kNaN; }), UiError::non_finite_input, "NaN weight");
  refused(edit([](auto &n) { n[1].size.width = -2; }), UiError::invalid_size, "negative flow size");
  refused(edit([](auto &n) { n[1].cross_align = static_cast<CrossAlign>(0); }),
          UiError::invalid_option, "cross align 0");
  refused(edit([](auto &n) { n[1].cross_align = CrossAlign::left; }), UiError::invalid_option,
          "left on a horizontal stack");
  refused(edit([](auto &n) { n[1].cross_align = CrossAlign::start; }), UiError::invalid_option,
          "start on a horizontal stack");
  check(validate(edit([](auto &n) { n[1].cross_align = CrossAlign::bottom; })).has_value(),
        "bottom on a horizontal stack");
  refused(edit([](auto &n) {
            n[0].stack.direction = StackDirection::top_to_bottom;
            n[1].cross_align = CrossAlign::top;
          }),
          UiError::invalid_option, "top on a vertical stack");
  check(validate(edit([](auto &n) {
          n[0].stack.direction = StackDirection::bottom_to_top;
          n[1].cross_align = CrossAlign::end;
        })).has_value(),
        "end on a vertical stack");
  refused(edit([](auto &n) { n[0].container = Container::none; }), UiError::invalid_option,
          "a flow child of a non-stack");
  refused(edit([](auto &n) { n[0].stack.direction = static_cast<StackDirection>(0); }),
          UiError::invalid_option, "direction 0");
  refused(edit([](auto &n) { n[0].stack.direction = static_cast<StackDirection>(7); }),
          UiError::invalid_option, "direction unnamed");
  refused(edit([](auto &n) { n[0].stack.main_align = static_cast<MainAlign>(0); }),
          UiError::invalid_option, "main align 0");
  refused(edit([](auto &n) { n[0].stack.spacing = -1; }), UiError::invalid_size,
          "negative spacing");
  refused(edit([](auto &n) { n[0].stack.spacing = kNaN; }), UiError::non_finite_input,
          "NaN spacing");
  refused(edit([](auto &n) { n[0].stack.padding.max_y = -1; }), UiError::invalid_size,
          "negative padding");
  refused(edit([](auto &n) { n[0].stack.padding.min_x = kInf; }), UiError::non_finite_input,
          "infinite padding");
  // A stack member of a container that is not a stack is not read.
  check(validate(edit([](auto &n) {
          n[1].container = Container::none;
          n[1].stack.spacing = -3;
        })).has_value(),
        "stack options of a non-stack are not read");
  // The root's placement, min and max are not read.
  check(validate(edit([](auto &n) {
          n[0].placement = static_cast<Placement>(0);
          n[0].min_size = {5, 5};
          n[0].max_size = {1, 1};
        })).has_value(),
        "the root's placement, min and max are not read");
}

void testOptions() {
  const auto nodes = twoNodes();
  auto bad = [&](LayoutOptions o, UiError error, const char *what) {
    const auto result = layout(nodes, o, {});
    check(hasError(result, error) && hasError(validate(o), error), what);
  };
  bad(options(100, 100, Direction::ltr, 0.0F), UiError::invalid_scale, "scale 0");
  bad(options(100, 100, Direction::ltr, -2.0F), UiError::invalid_scale, "negative scale");
  bad(options(100, 100, Direction::ltr, kNaN), UiError::non_finite_input, "NaN scale");
  bad(options(100, 100, Direction::ltr, kInf), UiError::non_finite_input, "infinite scale");
  bad(options(-1, 100), UiError::invalid_size, "negative root width");
  bad(options(100, -0.5F), UiError::invalid_size, "negative root height");
  bad(options(kNaN, 100), UiError::non_finite_input, "NaN root width");
  bad(options(100, kInf), UiError::non_finite_input, "infinite root height");
  bad(options(100, 100, static_cast<Direction>(0)), UiError::invalid_option, "direction 0");
  bad(options(100, 100, static_cast<Direction>(3)), UiError::invalid_option, "direction unnamed");
  bad(options(100, 100, Direction::ltr, 1.0F, static_cast<SnapPolicy>(0)), UiError::invalid_option,
      "snap 0");
  bad(options(100, 100, Direction::ltr, 1.0F, static_cast<SnapPolicy>(5)), UiError::invalid_option,
      "snap unnamed");
  check(layout(nodes, options(0, 0), {}).has_value(), "a zero root size is allowed");
  check(!layout(nodes, options(0, 0), {})->at(0).visible, "and it is not visible");
}

void testOverflow() {
  auto nodes = twoNodes();
  nodes[1].offsets = {0, 0, 3.0e38F, 0};
  check(hasError(layout(nodes, options(100, 100, Direction::ltr, 10.0F), {}),
                 UiError::value_overflow),
        "a coordinate that overflows a float");
  // Snapping needs whole pixels to be exact: beyond 2^24 it is refused.
  nodes[1].offsets = {0, 0, 40000000.0F, 0};
  check(hasError(layout(nodes, options(100, 100, Direction::ltr, 1.0F, SnapPolicy::edges), {}),
                 UiError::value_overflow),
        "a snapped edge beyond 2^24");
  check(layout(nodes, options(100, 100), {}).has_value(), "the same tree without snapping is fine");
}

struct FailingMeasurer {
  terreate::Result<Size2> operator()(const MeasureRequest &) const {
    return std::unexpected(
        terreate::Error{std::make_error_code(std::errc::io_error), "app", "disk"});
  }
};
struct NegativeMeasurer {
  float width = -1.0F;
  float height = 1.0F;
  terreate::Result<Size2> operator()(const MeasureRequest &) const { return Size2{width, height}; }
};

template <typename T> constexpr bool bindableLvalue = requires(T &t) { MeasureView::bind(t); };
template <typename T>
constexpr bool bindableTemporary = requires { MeasureView::bind(std::declval<T>()); };

void testMeasureErrors() {
  auto nodes = twoNodes();
  nodes[1].content_sized = true;
  nodes[1].anchors = {{0, 0}, {0, 0}};
  check(hasError(layout(nodes, options(100, 100), {}), UiError::measure_not_bound),
        "content-sized without a callback");
  check(hasError(layout(nodes, options(100, 100), MeasureView{}), UiError::measure_not_bound),
        "an unbound view");
  check(!MeasureView{} && !MeasureView{}.measure({0, false, 0}).has_value(), "unbound view fails");
  FailingMeasurer failing;
  const auto passed = layout(nodes, options(100, 100), MeasureView::bind(failing));
  check(!passed && passed.error().code() == std::make_error_code(std::errc::io_error) &&
            passed.error().context() == "app",
        "an error of the callback is returned unchanged");
  NegativeMeasurer negative;
  check(hasError(layout(nodes, options(100, 100), MeasureView::bind(negative)),
                 UiError::invalid_measure_result),
        "negative width");
  negative = {1.0F, kNaN};
  check(hasError(layout(nodes, options(100, 100), MeasureView::bind(negative)),
                 UiError::invalid_measure_result),
        "NaN height");
  negative = {kInf, 1.0F};
  check(hasError(layout(nodes, options(100, 100), MeasureView::bind(negative)),
                 UiError::invalid_measure_result),
        "infinite width");
  // No content-sized node: an unbound view is fine and is never called.
  check(layout(twoNodes(), options(100, 100), {}).has_value(),
        "no content-sized node, no callback needed");

  // The view binds a non-const lvalue only.
  struct Callable {
    terreate::Result<Size2> operator()(const MeasureRequest &) const { return Size2{1, 1}; }
  };
  static_assert(!bindableLvalue<const Callable>, "a const object is refused");
  static_assert(!bindableTemporary<Callable>, "a temporary is refused");
  static_assert(bindableLvalue<Callable>, "a non-const lvalue binds");
  static_assert(std::is_trivially_copyable_v<MeasureView>, "the view is cheap to copy");
}

void testResultValidationAndDump() {
  auto nodes =
      std::vector<Node>{rootNode(), makeAbsolute(0, HorizontalMode::physical, {10, 20}, {30, 40}),
                        makeAbsolute(1, HorizontalMode::physical, {100, 0}, {5, 5})};
  nodes[1].clip_children = true;
  const auto results = run(nodes, options(200, 100));
  const std::string text = dump(results);
  const std::string expected =
      "ui layout: 3 nodes\n"
      "#0 rect=[0,0,200,100] local=[0,0,200,100] clip=none visible\n"
      "#1 rect=[10,20,40,60] local=[10,20,40,60] clip=none visible\n"
      "#2 rect=[110,20,115,25] local=[100,0,105,5] clip=[10,20,40,60] hidden\n";
  check(text == expected, "dump text: " + text);
  check(dump(results) == text, "dump is deterministic");
  check(dump({}) == "ui layout: 0 nodes\n", "dump of nothing");

  check(validate(std::span<const NodeLayout>{}).has_value(), "no results validate");
  auto broken = results;
  broken[1].rect.min.x = 50;
  check(hasError(validate(broken), UiError::invalid_result), "min above max");
  broken = results;
  broken[1].rect.max.y = kNaN;
  check(hasError(validate(broken), UiError::non_finite_input), "NaN");
  broken = results;
  broken[2].clip_state = ClipState::empty;
  check(hasError(validate(broken), UiError::invalid_result), "empty state with a clip rectangle");
  broken = results;
  broken[2].clip = rect(0, 0, 0, 0);
  check(hasError(validate(broken), UiError::invalid_result), "clipped state without a clip area");
  broken = results;
  broken[0].content_size = {1, 1};
  check(hasError(validate(broken), UiError::invalid_result), "content size without measured");
  broken = results;
  broken[0].clip_state = static_cast<ClipState>(0);
  check(hasError(validate(broken), UiError::invalid_result), "clip state 0");
  broken = results;
  broken[1].rect = rect(5, 5, 5, 9);
  broken[1].visible = true;
  check(hasError(validate(broken), UiError::invalid_result), "visible but empty");
}

// NOLINTEND(clang-analyzer-optin.core.EnumCastOutOfRange)

} // namespace

int main() {
  test_name = "ui.nodes";
  testErrorEnumeration();
  testTreeShape();
  testNodeFields();
  testOptions();
  testOverflow();
  testMeasureErrors();
  testResultValidationAndDump();
  return finish("nodes");
}
