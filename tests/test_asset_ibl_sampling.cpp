// #290: the private importance-sampling building blocks of Asset's CPU image-based lighting code
// (modules/asset/src/ibl_sampling.hpp): Hammersley points, GGX half-vector sampling and the
// tangent frame. The expected values are computed by hand or, where marked, by an independent
// calculation with libm in the test. This test links Terreate::Asset and includes the private
// header (a documented exception of the include boundary check); it needs no Vulkan.
#include "ibl_sampling.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
using namespace terreate::asset::detail;

const char *test_name = "asset.ibl_sampling";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

constexpr double kPi = 3.14159265358979323846;

bool near(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }

double length(const Vec3 &v) { return std::sqrt(dot(v, v)); }

void bitReversal() {
  // Exact binary fractions: bit k of the index becomes bit 2^-(k+1).
  check(radicalInverseVdc(0) == 0.0, "vdc(0) == 0");
  check(radicalInverseVdc(1) == 0.5, "vdc(1) == 1/2");
  check(radicalInverseVdc(2) == 0.25, "vdc(2) == 1/4");
  check(radicalInverseVdc(3) == 0.75, "vdc(3) == 3/4");
  check(radicalInverseVdc(4) == 0.125, "vdc(4) == 1/8");
  check(radicalInverseVdc(5) == 0.625, "vdc(5) == 5/8");
  check(radicalInverseVdc(6) == 0.375, "vdc(6) == 3/8");
  check(radicalInverseVdc(7) == 0.875, "vdc(7) == 7/8");
  check(radicalInverseVdc(0x80000000U) == std::ldexp(1.0, -32), "vdc(2^31) == 2^-32 exactly");
  check(radicalInverseVdc(0x00008000U) == std::ldexp(1.0, -16), "vdc(2^15) == 2^-16 exactly");
  check(radicalInverseVdc(0x00010000U) == std::ldexp(1.0, -17), "vdc(2^16) == 2^-17 exactly");
  check(radicalInverseVdc(0xFFFFFFFFU) == 1.0 - std::ldexp(1.0, -32),
        "vdc(2^32 - 1) == 1 - 2^-32 exactly");
  check(radicalInverseVdc(0xFFFFFFFFU) < 1.0, "vdc is always below 1");
  // Against a bit-by-bit definition, for a spread of 32-bit words.
  std::uint32_t state = 12345U;
  bool all = true;
  for (int n = 0; n < 4096; ++n) {
    state = state * 1664525U + 1013904223U;
    double expected = 0.0;
    double weight = 0.5;
    for (unsigned bit = 0; bit < 32; ++bit) {
      if (((state >> bit) & 1U) != 0U)
        expected += weight; // a sum of distinct powers of two: exact
      weight *= 0.5;
    }
    all = all && radicalInverseVdc(state) == expected;
  }
  check(all, "vdc equals the bit-by-bit definition for 4096 words");
  // A permutation property: the first 2^k points of the sequence are the multiples of 2^-k.
  std::array<bool, 64> seen{};
  for (std::uint32_t i = 0; i < 64; ++i)
    seen[static_cast<std::size_t>(radicalInverseVdc(i) * 64.0)] = true;
  check(std::all_of(seen.begin(), seen.end(), [](bool b) { return b; }),
        "vdc(0..63) visits every multiple of 1/64 once");
}

void hammersleyPoints() {
  constexpr std::array<double, 8> expected_v{0.0, 0.5, 0.25, 0.75, 0.125, 0.625, 0.375, 0.875};
  for (std::uint32_t i = 0; i < 8; ++i) {
    const Point2 p = hammersley({i, 8});
    check(p.u1 == static_cast<double>(i) / 8.0,
          "hammersley u1 == i / 8 for i " + std::to_string(i));
    check(p.u2 == expected_v[i], "hammersley u2 for i " + std::to_string(i));
  }
  const Point2 odd = hammersley({2, 3});
  check(odd.u1 == 2.0 / 3.0 && odd.u2 == 0.25, "hammersley (2 of 3) is (2/3, 1/4)");
  const Point2 single = hammersley({0, 1});
  check(single.u1 == 0.0 && single.u2 == 0.0, "the one point of a set of 1 is the origin");
  bool in_range = true;
  for (std::uint32_t i = 0; i < 1000; ++i) {
    const Point2 p = hammersley({i, 1000});
    in_range = in_range && p.u1 >= 0.0 && p.u1 < 1.0 && p.u2 >= 0.0 && p.u2 < 1.0;
  }
  check(in_range, "every point is in [0, 1)^2");
}

void importanceSampling() {
  // alpha = 1: D is constant and cos(theta) = sqrt(1 - u2). u2 = 3/4 gives cos 1/2, sin sqrt(3)/2.
  const double s3 = std::sqrt(3.0) / 2.0;
  const auto h0 = importanceSampleGgxTangent({0.0, 0.75}, 1.0);
  check(near(h0[0], s3, 1e-15) && near(h0[1], 0.0, 1e-15) && near(h0[2], 0.5, 1e-15),
        "alpha 1, u (0, 3/4): phi 0");
  const auto h1 = importanceSampleGgxTangent({0.25, 0.75}, 1.0);
  check(near(h1[0], 0.0, 1e-15) && near(h1[1], s3, 1e-15) && near(h1[2], 0.5, 1e-15),
        "alpha 1, u (1/4, 3/4): phi pi/2");
  const auto h2 = importanceSampleGgxTangent({0.5, 0.75}, 1.0);
  check(near(h2[0], -s3, 1e-15) && near(h2[1], 0.0, 1e-15) && near(h2[2], 0.5, 1e-15),
        "alpha 1, u (1/2, 3/4): phi pi");
  const auto h3 = importanceSampleGgxTangent({0.75, 0.75}, 1.0);
  check(near(h3[0], 0.0, 1e-15) && near(h3[1], -s3, 1e-15) && near(h3[2], 0.5, 1e-15),
        "alpha 1, u (3/4, 3/4): phi 3 pi/2");
  const auto pole = importanceSampleGgxTangent({0.3, 0.0}, 0.5);
  check(pole[0] == 0.0 && pole[1] == 0.0 && pole[2] == 1.0, "u2 = 0 is the normal for any alpha");
  // alpha = 1, u2 = 1/2: cos = sqrt(1/2) = sin.
  const double r = std::sqrt(0.5);
  const auto h4 = importanceSampleGgxTangent({0.125, 0.5}, 1.0);
  check(near(h4[0], r * r, 1e-15) && near(h4[1], r * r, 1e-15) && near(h4[2], r, 1e-15),
        "alpha 1, u (1/8, 1/2): phi pi/4 gives (1/2, 1/2, sqrt(1/2))");
  // alpha 0.5: cos^2 = (1 - u2) / (1 + (alpha^2 - 1) u2); u2 = 0.5 -> 0.5 / 0.625 = 0.8.
  const auto h5 = importanceSampleGgxTangent({0.0, 0.5}, 0.5);
  check(near(h5[2], std::sqrt(0.8), 1e-15) && near(h5[0], std::sqrt(0.2), 1e-15),
        "alpha 1/2, u2 1/2: cos^2 == 4/5");

  // Unit length (1e-15) and hemisphere, for many points and alphas, including the extreme
  // alphas of the LUT (roughness 2^-16 -> alpha 2^-32) and the largest u2 (1 - 2^-32).
  double worst_length = 0.0;
  bool hemisphere = true;
  for (const double alpha : {std::ldexp(1.0, -32), 1e-6, 0.01, 0.1, 0.5, 0.9, 1.0}) {
    for (std::uint32_t i = 0; i < 2048; ++i) {
      const auto h = importanceSampleGgxTangent(hammersley({i, 2048}), alpha);
      worst_length = std::max(worst_length, std::fabs(length(h) - 1.0));
      hemisphere = hemisphere && h[2] > 0.0;
    }
    const auto last = importanceSampleGgxTangent({0.7, 1.0 - std::ldexp(1.0, -32)}, alpha);
    worst_length = std::max(worst_length, std::fabs(length(last) - 1.0));
    hemisphere = hemisphere && last[2] > 0.0;
  }
  check(worst_length <= 1e-15, "tangent half vectors are unit length within 1e-15 (worst " +
                                   std::to_string(worst_length) + ")");
  check(hemisphere, "tangent half vectors have z > 0");

  // The CDF in theta (independent numerical integration with libm): the probability of a polar
  // angle up to theta(u2) under pdf = D(theta) cos(theta) sin(theta) 2 pi, D the GGX NDF, is u2.
  for (const double alpha : {0.1, 0.5, 1.0}) {
    for (const double u2 : {0.1, 0.5, 0.9}) {
      const auto h = importanceSampleGgxTangent({0.0, u2}, alpha);
      const double theta = std::atan2(h[0], h[2]);
      const double a2 = alpha * alpha;
      constexpr int steps = 200000;
      double cdf = 0.0;
      for (int k = 0; k < steps; ++k) {
        const double t = theta * (static_cast<double>(k) + 0.5) / steps;
        const double c = std::cos(t);
        const double d = c * c * (a2 - 1.0) + 1.0;
        cdf += a2 / (kPi * d * d) * c * std::sin(t) * 2.0 * kPi * (theta / steps);
      }
      check(near(cdf, u2, 1e-6), "GGX CDF at theta(u2) is u2 for alpha " + std::to_string(alpha) +
                                     " u2 " + std::to_string(u2));
    }
  }
}

void frames() {
  const auto axis = makeTangentFrame({0.0, 0.0, 1.0});
  check(axis.tangent == Vec3{0.0, -1.0, 0.0} && axis.bitangent == Vec3{1.0, 0.0, 0.0} &&
            axis.normal == Vec3{0.0, 0.0, 1.0},
        "the frame of +z is (0, -1, 0), (1, 0, 0), (0, 0, 1)");
  const auto down = makeTangentFrame({0.0, 0.0, -1.0});
  check(down.tangent == Vec3{0.0, 1.0, 0.0}, "the frame of -z has tangent (0, 1, 0)");
  // The tangent-space +z maps to the normal for any normal; orthonormal and right-handed.
  std::uint32_t state = 77U;
  const auto next = [&state] {
    state = state * 1664525U + 1013904223U;
    return static_cast<double>(state >> 8U) / 16777216.0 * 2.0 - 1.0;
  };
  double worst = 0.0;
  bool handed = true;
  bool pole_maps = true;
  bool above = true;
  std::array<Vec3, 8> normals{Vec3{1, 0, 0},
                              Vec3{-1, 0, 0},
                              Vec3{0, 1, 0},
                              Vec3{0, 0, 1},
                              Vec3{0, 0, -1},
                              Vec3{0.0447, 0.0, 0.999},
                              Vec3{0.0, 0.0447, -0.999},
                              Vec3{0.6, 0.0, 0.8}};
  for (int n = 0; n < 500; ++n) {
    Vec3 v = n < 8 ? normals[static_cast<std::size_t>(n)] : Vec3{next(), next(), next()};
    if (dot(v, v) < 1e-3)
      continue;
    const Vec3 normal = normalize(v);
    const auto f = makeTangentFrame(normal);
    worst = std::max({worst, std::fabs(length(f.tangent) - 1.0),
                      std::fabs(length(f.bitangent) - 1.0), std::fabs(dot(f.tangent, f.bitangent)),
                      std::fabs(dot(f.tangent, normal)), std::fabs(dot(f.bitangent, normal))});
    const Vec3 tb = cross(f.tangent, f.bitangent);
    handed = handed && near(tb[0], normal[0], 1e-15) && near(tb[1], normal[1], 1e-15) &&
             near(tb[2], normal[2], 1e-15);
    const Vec3 up = tangentToWorld(f, {0.0, 0.0, 1.0});
    pole_maps = pole_maps && up == normal;
    for (const double alpha : {0.05, 1.0}) {
      const Vec3 h =
          importanceSampleGgx(hammersley({static_cast<std::uint32_t>(n), 500}), alpha, normal);
      worst = std::max(worst, std::fabs(length(h) - 1.0));
      above = above && dot(h, normal) > 0.0;
    }
  }
  check(worst <= 1e-15, "frames are orthonormal and world half vectors unit within 1e-15 (worst " +
                            std::to_string(worst) + ")");
  check(handed, "tangent x bitangent == normal within 1e-15");
  check(pole_maps, "tangent-space +z maps to the normal exactly");
  check(above, "world half vectors lie in the hemisphere of the normal");
}

} // namespace

int main() {
  bitReversal();
  hammersleyPoints();
  importanceSampling();
  frames();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: ibl-sampling=PASS\n", test_name);
  return EXIT_SUCCESS;
}
