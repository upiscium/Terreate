#ifndef TERREATE_ASSET_IMAGE_MATH_HPP
#define TERREATE_ASSET_IMAGE_MATH_HPP

// Private to the Asset library (not installed): the deterministic arithmetic shared by the CPU
// image processing functions (resize, format conversion, cubemap conversion; #324).
//
// Determinism notes (the full rules are in docs/architecture/asset.md, "Determinism of the CPU
// baseline"): every value is computed with IEEE binary64 operations (+, -, *, /, comparison,
// floor, ldexp, frexp, which are exactly specified), in a fixed order. No libm function whose
// result may differ between libraries (sin, cos, pow, exp, log) is called: the few
// transcendental functions needed are the fixed series below. The build must not contract
// a * b + c into an FMA (Asset is compiled with -ffp-contract=off on GCC and Clang) and must
// not use -ffast-math.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <string>

#include <terreate/asset/image_process.hpp>
#include <terreate/asset/image_resize.hpp>
#include <terreate/core/error.hpp>

namespace terreate::asset::detail {

class Sizes {
public:
  static constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
  static constexpr std::uint64_t mul(std::uint64_t a, std::uint64_t b) noexcept {
    if (a != 0 && b > kMax / a)
      return kMax;
    return a * b;
  }
  static constexpr std::uint64_t add(std::uint64_t a, std::uint64_t b) noexcept {
    return a > kMax - b ? kMax : a + b;
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned,
// which does not allocate.
inline Error makeError(ImageProcessError error, const char *operation, const std::string &detail) {
  try {
    return Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

// ---- Deterministic elementary functions (basic IEEE operations only) ----

constexpr double kPi = 3.14159265358979323846;
constexpr double kLn2Hi = 6.93147180369123816490e-01;
constexpr double kLn2Lo = 1.90821492927058770002e-10;
constexpr double kLn2 = kLn2Hi + kLn2Lo;
constexpr double kInvLn2 = 1.44269504088896338700e+00;

// sin(pi * r) for |r| <= 0.5: the Maclaurin series of sin(t), t = pi * r, nested so
// that every step is one multiplication, one division by an integer and one subtraction.
inline double sinPiReduced(double r) noexcept {
  const double t = kPi * r;
  const double t2 = t * t;
  double s = 1.0;
  for (int k = 11; k >= 1; --k)
    s = 1.0 - (t2 / static_cast<double>((2 * k) * (2 * k + 1))) * s;
  return t * s;
}

// sin(pi * x) for x >= 0: exactly 0 at every integer.
inline double sinPi(double x) noexcept {
  const double n = std::floor(x + 0.5);
  const double r = x - n; // exact
  const double s = sinPiReduced(r);
  return (n - 2.0 * std::floor(n * 0.5)) != 0.0 ? -s : s;
}

// sin(pi * x) for any finite x with |x| below 2^50: odd extension of sinPi.
inline double sinPiSigned(double x) noexcept { return x < 0.0 ? -sinPi(-x) : sinPi(x); }

// cos(pi * x) = sin(pi * (1/2 - x)), exactly 0 at x = +-1/2.
inline double cosPi(double x) noexcept { return sinPiSigned(0.5 - x); }

// atan(t) for 0 <= t <= 1: two argument halvings atan(t) = 2 atan(t / (1 + sqrt(1 + t^2))) bring
// the argument below tan(pi / 16), then the Maclaurin series. sqrt is exactly specified.
inline double atanUnit(double t) noexcept {
  for (int halving = 0; halving < 2; ++halving)
    t = t / (1.0 + std::sqrt(1.0 + t * t));
  const double t2 = t * t;
  double p = 0.0;
  for (int k = 13; k >= 0; --k)
    p = ((k % 2 == 0) ? 1.0 : -1.0) / static_cast<double>(2 * k + 1) + t2 * p;
  return 4.0 * (t * p);
}

// atan2(y, x) in radians, (-pi, pi]; 0 for (0, 0). The sign of a zero is ignored: a zero y gives
// 0 or pi, never -pi.
inline double detAtan2(double y, double x) noexcept {
  const double ax = std::fabs(x);
  const double ay = std::fabs(y);
  if (ax == 0.0 && ay == 0.0)
    return 0.0;
  double angle = ay <= ax ? atanUnit(ay / ax) : 0.5 * kPi - atanUnit(ax / ay);
  if (x < 0.0)
    angle = kPi - angle;
  return y < 0.0 ? -angle : angle;
}

// Natural logarithm of x > 0 (not subnormal): x = m * 2^e, m in [sqrt(.5), sqrt(2)),
// log m = 2 atanh((m - 1) / (m + 1)) as a series.
inline double detLog(double x) noexcept {
  int e = 0;
  double m = std::frexp(x, &e); // [0.5, 1)
  if (m < 0.70710678118654752440) {
    m *= 2.0;
    --e;
  }
  const double s = (m - 1.0) / (m + 1.0);
  const double s2 = s * s;
  double p = 0.0;
  for (int k = 12; k >= 0; --k)
    p = 1.0 / static_cast<double>(2 * k + 1) + s2 * p;
  return static_cast<double>(e) * kLn2 + 2.0 * s * p;
}

// e^y for |y| < 700: y = k ln2 + r, |r| <= 0.35, a Taylor series for e^r, then the exact
// scaling 2^k.
inline double detExp(double y) noexcept {
  const double k = std::floor(y * kInvLn2 + 0.5);
  const double r = (y - k * kLn2Hi) - k * kLn2Lo;
  double p = 1.0;
  for (int n = 18; n >= 1; --n)
    p = 1.0 + (r / static_cast<double>(n)) * p;
  return std::ldexp(p, static_cast<int>(k));
}

// x^y for x > 0 (0 for x == 0 and y > 0).
inline double detPow(double x, double y) noexcept {
  if (x <= 0.0)
    return 0.0;
  return detExp(y * detLog(x));
}

inline double srgbToLinear(double c) noexcept {
  return c <= 0.04045 ? c / 12.92 : detPow((c + 0.055) / 1.055, 2.4);
}

inline double linearToSrgb(double l) noexcept {
  return l <= 0.0031308 ? 12.92 * l : 1.055 * detPow(l, 1.0 / 2.4) - 0.055;
}

struct Decode {
  std::array<double, 256> srgb{};
  Decode() {
    for (std::size_t i = 0; i < srgb.size(); ++i)
      srgb[i] = srgbToLinear(static_cast<double>(i) / 255.0);
  }
};

// The one decode table of 8-bit sRGB codes (an immutable function-local static: thread-safe
// initialization).
inline const Decode &srgbDecodeTable() {
  static const Decode decode;
  return decode;
}

// ---- Kernels ----

inline double triangle(double ax) noexcept { return ax < 1.0 ? 1.0 - ax : 0.0; }

inline double catmullRom(double ax) noexcept {
  if (ax < 1.0)
    return (((3.0 * ax - 5.0) * ax) * ax + 2.0) / 2.0;
  if (ax < 2.0)
    return ((((-ax + 5.0) * ax) - 8.0) * ax + 4.0) / 2.0;
  return 0.0;
}

inline double mitchell(double ax) noexcept {
  if (ax < 1.0)
    return (((21.0 * ax - 36.0) * ax) * ax + 16.0) / 18.0;
  if (ax < 2.0)
    return ((((-7.0 * ax + 36.0) * ax) - 60.0) * ax + 32.0) / 18.0;
  return 0.0;
}

inline double lanczos3(double ax) noexcept {
  if (ax == 0.0)
    return 1.0;
  if (ax >= 3.0)
    return 0.0;
  return 3.0 * sinPi(ax) * sinPi(ax / 3.0) / (kPi * kPi * ax * ax);
}

inline double radius(ResizeFilter filter) noexcept {
  switch (filter) {
  case ResizeFilter::triangle:
    return 1.0;
  case ResizeFilter::catmull_rom:
  case ResizeFilter::mitchell:
    return 2.0;
  case ResizeFilter::lanczos3:
    return 3.0;
  case ResizeFilter::nearest:
  case ResizeFilter::box:
    return 0.5;
  }
  return 0.5;
}

inline double kernel(ResizeFilter filter, double x) noexcept {
  const double ax = std::fabs(x);
  switch (filter) {
  case ResizeFilter::triangle:
    return triangle(ax);
  case ResizeFilter::catmull_rom:
    return catmullRom(ax);
  case ResizeFilter::mitchell:
    return mitchell(ax);
  case ResizeFilter::lanczos3:
    return lanczos3(ax);
  case ResizeFilter::nearest:
  case ResizeFilter::box:
    break;
  }
  return 0.0;
}

inline bool isKnown(ResizeFilter filter) noexcept {
  switch (filter) {
  case ResizeFilter::nearest:
  case ResizeFilter::box:
  case ResizeFilter::triangle:
  case ResizeFilter::catmull_rom:
  case ResizeFilter::mitchell:
  case ResizeFilter::lanczos3:
    return true;
  }
  return false;
}

template <std::uint32_t Max> inline std::uint32_t roundClamp(double x) noexcept {
  if (!(x > 0.0)) // also NaN
    return 0;
  const double rounded = std::floor(x + 0.5);
  return rounded >= static_cast<double>(Max) ? Max : static_cast<std::uint32_t>(rounded);
}

inline float toFloat(double x) noexcept {
  constexpr double limit = static_cast<double>(std::numeric_limits<float>::max());
  if (std::isnan(x))
    return std::numeric_limits<float>::quiet_NaN();
  if (x > limit)
    return std::numeric_limits<float>::infinity();
  if (x < -limit)
    return -std::numeric_limits<float>::infinity();
  return static_cast<float>(x);
}

} // namespace terreate::asset::detail

#endif // TERREATE_ASSET_IMAGE_MATH_HPP
