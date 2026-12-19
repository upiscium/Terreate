// Shared helpers of the Ui tests (#299): the check macro, rectangle comparison, the FNV hash and
// a fake text measurer with a fixed character width (a wrapping text of equal-width characters).
#ifndef TERREATE_TESTS_UI_TEST_SUPPORT_HPP
#define TERREATE_TESTS_UI_TEST_SUPPORT_HPP

#include <terreate/ui/layout.hpp>
#include <terreate/ui/node.hpp>
#include <terreate/ui/ui_error.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Ui public headers must not pull in Vulkan or GLFW"
#endif

namespace ui_test {
using namespace terreate::ui;

inline int failures = 0;
inline const char *test_name = "ui";

inline bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T> bool hasError(const terreate::Result<T> &result, UiError error) {
  return !result && result.error().code() == make_error_code(error);
}

inline Rect rect(float x0, float y0, float x1, float y1) { return Rect{{x0, y0}, {x1, y1}}; }

inline std::string describe(const Rect &r) {
  char buffer[128];
  std::snprintf(buffer, sizeof buffer, "[%g,%g,%g,%g]", static_cast<double>(r.min.x),
                static_cast<double>(r.min.y), static_cast<double>(r.max.x),
                static_cast<double>(r.max.y));
  return buffer;
}

inline bool near(const Rect &a, const Rect &b, float tolerance = 1e-3F) {
  return std::fabs(a.min.x - b.min.x) <= tolerance && std::fabs(a.min.y - b.min.y) <= tolerance &&
         std::fabs(a.max.x - b.max.x) <= tolerance && std::fabs(a.max.y - b.max.y) <= tolerance;
}

inline bool same(const Rect &a, const Rect &b) {
  return a.min.x == b.min.x && a.min.y == b.min.y && a.max.x == b.max.x && a.max.y == b.max.y;
}

inline bool checkRect(const std::string &what, const Rect &actual, const Rect &expected,
                      float tolerance = 1e-3F) {
  return check(near(actual, expected, tolerance),
               what + ": expected " + describe(expected) + " got " + describe(actual));
}

inline Node rootNode() {
  Node node = makeAnchored(no_parent, HorizontalMode::physical, {{0, 0}, {1, 1}}, {0, 0, 0, 0});
  return node;
}

inline Node stackRoot(StackDirection direction, MainAlign align, float spacing,
                      Offsets padding = {0, 0, 0, 0}) {
  Node node = rootNode();
  node.container = Container::stack;
  node.stack = {direction, align, spacing, padding};
  return node;
}

inline LayoutOptions options(float width, float height, Direction direction = Direction::ltr,
                             float scale = 1.0F, SnapPolicy snap = SnapPolicy::none) {
  return LayoutOptions{{width, height}, direction, scale, snap};
}

/// A measurer of wrapping text made of characters of equal width: node `n` has `chars[n]`
/// characters, `char_w` wide, one line `line_h` high. Unconstrained: one line. Constrained to W:
/// `floor(W / char_w)` characters per line (at least 1), the widest line is full unless the text
/// is shorter, `ceil(chars / per_line)` lines.
struct Measurer {
  float char_w = 10.0F;
  float line_h = 20.0F;
  std::vector<std::uint32_t> chars;
  std::vector<MeasureRequest> calls;

  terreate::Result<Size2> operator()(const MeasureRequest &request) {
    calls.push_back(request);
    const auto count = request.node < chars.size() ? chars[request.node] : 0U;
    if (!request.width_constrained) {
      return Size2{static_cast<float>(count) * char_w, line_h};
    }
    const auto per_line = std::max<std::uint32_t>(
        1U, static_cast<std::uint32_t>(std::floor(request.available_width_px / char_w)));
    const auto lines = count == 0 ? 1U : (count + per_line - 1U) / per_line;
    const auto widest = std::min(count, per_line);
    return Size2{static_cast<float>(widest) * char_w, static_cast<float>(lines) * line_h};
  }

  [[nodiscard]] std::size_t callsFor(std::uint32_t node) const {
    return static_cast<std::size_t>(std::count_if(
        calls.begin(), calls.end(), [&](const MeasureRequest &r) { return r.node == node; }));
  }
};

constexpr std::uint64_t fnv_offset = 14695981039346656037ULL;
constexpr std::uint64_t fnv_prime = 1099511628211ULL;

inline void hashBytes(std::uint64_t &hash, const void *data, std::size_t size) {
  const auto *bytes = static_cast<const unsigned char *>(data);
  for (std::size_t i = 0; i < size; ++i) {
    hash ^= bytes[i];
    hash *= fnv_prime;
  }
}
inline void hashFloat(std::uint64_t &hash, float value) {
  std::uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof bits);
  hashBytes(hash, &bits, sizeof bits);
}
inline void hashRect(std::uint64_t &hash, const Rect &r) {
  hashFloat(hash, r.min.x);
  hashFloat(hash, r.min.y);
  hashFloat(hash, r.max.x);
  hashFloat(hash, r.max.y);
}
inline std::uint64_t hashResults(const std::vector<NodeLayout> &results) {
  std::uint64_t hash = fnv_offset;
  for (const NodeLayout &r : results) {
    hashRect(hash, r.rect);
    hashRect(hash, r.local_rect);
    hashRect(hash, r.clip);
    const auto state = static_cast<std::uint8_t>(r.clip_state);
    hashBytes(hash, &state, 1);
    const std::uint8_t flags =
        static_cast<std::uint8_t>((r.visible ? 1U : 0U) | (r.measured ? 2U : 0U));
    hashBytes(hash, &flags, 1);
    hashFloat(hash, r.content_size.width);
    hashFloat(hash, r.content_size.height);
  }
  return hash;
}

/// Runs a layout that must succeed.
inline std::vector<NodeLayout> run(const std::vector<Node> &nodes, const LayoutOptions &opts,
                                   MeasureView measure = {}) {
  auto result = layout(nodes, opts, measure);
  if (!check(result.has_value(), "layout succeeds")) {
    if (!result) {
      std::fprintf(stderr, "  error: %s / %s\n", result.error().context().c_str(),
                   result.error().detail().c_str());
    }
    return std::vector<NodeLayout>(nodes.size());
  }
  check(validate(*result).has_value(), "the result validates");
  return std::move(*result);
}

inline int finish(const char *name) {
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return 1;
  }
  std::printf("%s: %s=PASS\n", test_name, name);
  return 0;
}

} // namespace ui_test

#endif // TERREATE_TESTS_UI_TEST_SUPPORT_HPP
