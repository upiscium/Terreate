// Shared by the Rendering tests (#286): the check/failure counter, the golden-hash helpers and a
// tiny deterministic generator. Header-only; the including test defines `test_name` and `failures`.
#ifndef TERREATE_TESTS_RENDERING_TEST_SUPPORT_HPP
#define TERREATE_TESTS_RENDERING_TEST_SUPPORT_HPP

#include <terreate/core/result.hpp>
#include <terreate/rendering/rendering_error.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Rendering public headers must not pull in Vulkan or GLFW"
#endif

namespace rendering_test {

inline const char *test_name = "";
inline int failures = 0;

inline bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T>
bool hasError(const terreate::Result<T> &result, terreate::rendering::RenderingError error) {
  return !result && result.error().code() == make_error_code(error);
}

template <typename T, typename Code>
bool hasForeignError(const terreate::Result<T> &result, Code error) {
  return !result && result.error().code() == make_error_code(error);
}

inline bool near(float actual, double expected, double tolerance) {
  return std::fabs(static_cast<double>(actual) - expected) <= tolerance;
}

inline constexpr std::uint64_t fnv_offset = 14695981039346656037ULL;
inline constexpr std::uint64_t fnv_prime = 1099511628211ULL;

inline void hashFloat(std::uint64_t &hash, float value) {
  std::uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof bits);
  for (int shift = 0; shift < 32; shift += 8) {
    hash ^= static_cast<std::uint8_t>(bits >> shift);
    hash *= fnv_prime;
  }
}

// A linear congruential generator: fixed inputs in [low, high).
class Lcg {
public:
  explicit Lcg(std::uint64_t seed) : state_(seed) {}
  float next(float low, float high) {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    const auto top = static_cast<std::uint32_t>(state_ >> 40); // 24 bits
    return static_cast<float>(top) / 16777216.0F * (high - low) + low;
  }

private:
  std::uint64_t state_;
};

} // namespace rendering_test

#endif // TERREATE_TESTS_RENDERING_TEST_SUPPORT_HPP
