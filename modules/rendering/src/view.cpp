#include <terreate/rendering/view.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <limits>

#include <terreate/geometry/matrix_ops.hpp>

#include "make_error.hpp"

namespace terreate::rendering {
namespace {

using Vec3d = std::array<double, 3>;

bool isNamed(DepthRange depth) noexcept {
  return depth == DepthRange::zero_to_one || depth == DepthRange::minus_one_to_one;
}

auto widen(const Vec3 &value) noexcept -> Vec3d {
  return {static_cast<double>(value[0]), static_cast<double>(value[1]),
          static_cast<double>(value[2])};
}

double dot(const Vec3d &lhs, const Vec3d &rhs) noexcept {
  return (lhs[0] * rhs[0] + lhs[1] * rhs[1]) + lhs[2] * rhs[2];
}

Vec3d cross(const Vec3d &lhs, const Vec3d &rhs) noexcept {
  return {lhs[1] * rhs[2] - lhs[2] * rhs[1], lhs[2] * rhs[0] - lhs[0] * rhs[2],
          lhs[0] * rhs[1] - lhs[1] * rhs[0]};
}

// One rounding to float; false when the value does not fit (NaN or beyond the float range).
bool storeRounded(double value, float &out) noexcept {
  if (!(std::fabs(value) <= static_cast<double>(std::numeric_limits<float>::max()))) {
    return false;
  }
  out = static_cast<float>(value);
  return true;
}

auto degenerate(const char *operation, const char *detail_text) -> Error {
  return detail::makeError(RenderingError::degenerate_view, operation, detail_text);
}

auto lookToImpl(const char *operation, const Vec3 &eye_in, const Vec3d &forward_in,
                const Vec3 &up_in) -> Result<Mat4> {
  const Vec3d eye = widen(eye_in);
  const Vec3d up = widen(up_in);
  const double forward_length = std::sqrt(dot(forward_in, forward_in));
  if (!(forward_length > 0.0) || !std::isfinite(forward_length)) {
    return std::unexpected(degenerate(operation, "the forward direction is zero"));
  }
  const Vec3d f = {forward_in[0] / forward_length, forward_in[1] / forward_length,
                   forward_in[2] / forward_length};
  const double up_length = std::sqrt(dot(up, up));
  const Vec3d side = cross(f, up);
  const double side_length = std::sqrt(dot(side, side));
  if (!(up_length > 0.0)) {
    return std::unexpected(degenerate(operation, "the up vector is zero"));
  }
  // `f` is a unit vector, so `side_length / up_length` is the sine of the angle between them.
  if (!(side_length > view_parallel_tolerance * up_length)) {
    return std::unexpected(degenerate(operation, "the up vector is parallel to the forward "
                                                 "direction"));
  }
  const Vec3d r = {side[0] / side_length, side[1] / side_length, side[2] / side_length};
  const Vec3d u = cross(r, f);

  Mat4 m{};
  const double elements[16] = {r[0],         u[0],         -f[0],       0.0,  r[1],  u[1],
                               -f[1],        0.0,          r[2],        u[2], -f[2], 0.0,
                               -dot(r, eye), -dot(u, eye), dot(f, eye), 1.0};
  for (std::size_t index = 0; index < 16; ++index) {
    if (!storeRounded(elements[index], m[index])) {
      return std::unexpected(degenerate(operation, "an element of the view matrix does not fit "
                                                   "in a float"));
    }
  }
  return m;
}

auto invalidProjection(const char *operation, const char *detail_text) -> Error {
  return detail::makeError(RenderingError::invalid_projection, operation, detail_text);
}

// The coefficients of z_clip = a * z_view + b.
struct DepthCoefficients {
  double a;
  double b;
};

// The parameters shared by both perspective forms; `tangent` is tan(fov_y / 2) in binary64.
struct PerspectiveShape {
  double tangent;
  float aspect;
  float near_distance;
  float far_distance;
};

// The depth coefficients of a perspective projection.
void perspectiveDepth(const ProjectionOptions &options, double n, double f,
                      DepthCoefficients &out) noexcept {
  double &a = out.a;
  double &b = out.b;
  if (options.depth == DepthRange::zero_to_one) {
    if (options.infinite_far) {
      a = options.reversed_z ? 0.0 : -1.0;
      b = options.reversed_z ? n : -n;
    } else if (options.reversed_z) {
      a = n / (f - n);
      b = (n * f) / (f - n);
    } else {
      a = f / (n - f);
      b = (n * f) / (n - f);
    }
  } else {
    if (options.infinite_far) {
      a = options.reversed_z ? 1.0 : -1.0;
      b = options.reversed_z ? 2.0 * n : -(2.0 * n);
    } else {
      a = -(f + n) / (f - n);
      b = ((-2.0 * f) * n) / (f - n);
      if (options.reversed_z) {
        a = -a;
        b = -b;
      }
    }
  }
}

// The depth coefficients of an orthographic projection.
void orthographicDepth(const ProjectionOptions &options, double n, double f,
                       DepthCoefficients &out) noexcept {
  double &a = out.a;
  double &b = out.b;
  if (options.depth == DepthRange::zero_to_one) {
    if (options.reversed_z) {
      a = 1.0 / (f - n);
      b = f / (f - n);
    } else {
      a = -1.0 / (f - n);
      b = (0.0 - n) / (f - n);
    }
  } else {
    a = -2.0 / (f - n);
    b = (0.0 - (f + n)) / (f - n);
    if (options.reversed_z) {
      a = -a;
      b = 0.0 - b;
    }
  }
}

// Shared by both perspective forms; `tangent` is tan(fov_y / 2) in binary64.
auto perspectiveImpl(const char *operation, const PerspectiveShape &shape,
                     const ProjectionOptions &options) -> Result<Mat4> {
  const double tangent = shape.tangent;
  const float aspect_in = shape.aspect;
  const float near_in = shape.near_distance;
  const float far_in = shape.far_distance;
  if (!isNamed(options.depth)) {
    return std::unexpected(detail::makeError(RenderingError::invalid_option, operation,
                                             "options.depth is not a named DepthRange"));
  }
  const auto aspect = static_cast<double>(aspect_in);
  const auto n = static_cast<double>(near_in);
  const auto f = static_cast<double>(far_in);
  if (!(std::isfinite(tangent) && tangent > 0.0)) {
    return std::unexpected(invalidProjection(operation, "the field of view is out of range"));
  }
  if (!(std::isfinite(aspect) && aspect > 0.0)) {
    return std::unexpected(invalidProjection(operation, "the aspect ratio is not positive"));
  }
  if (!(std::isfinite(n) && n > 0.0)) {
    return std::unexpected(invalidProjection(operation, "the near distance is not positive"));
  }
  if (!options.infinite_far && !(std::isfinite(f) && f > n)) {
    return std::unexpected(invalidProjection(operation, "the far distance is not finite and "
                                                        "greater than the near distance"));
  }
  DepthCoefficients depth{};
  perspectiveDepth(options, n, f, depth);
  const double a = depth.a;
  const double b = depth.b;
  const double elements[16] = {1.0 / (tangent * aspect),
                               0.0,
                               0.0,
                               0.0,
                               0.0,
                               -1.0 / tangent,
                               0.0,
                               0.0,
                               0.0,
                               0.0,
                               a,
                               -1.0,
                               0.0,
                               0.0,
                               b,
                               0.0};
  Mat4 m{};
  for (std::size_t index = 0; index < 16; ++index) {
    if (!storeRounded(elements[index], m[index])) {
      return std::unexpected(invalidProjection(operation, "an element of the projection does "
                                                          "not fit in a float"));
    }
  }
  return m;
}

} // namespace

auto lookTo(const Vec3 &eye, const Vec3 &forward, const Vec3 &up) -> Result<Mat4> {
  constexpr const char *operation = "rendering::lookTo";
  if (!geometry::isFinite(eye) || !geometry::isFinite(forward) || !geometry::isFinite(up)) {
    return std::unexpected(detail::makeError(RenderingError::non_finite_input, operation,
                                             "an input component is NaN or infinite"));
  }
  return lookToImpl(operation, eye, widen(forward), up);
}

auto lookAt(const Vec3 &eye, const Vec3 &target, const Vec3 &up) -> Result<Mat4> {
  constexpr const char *operation = "rendering::lookAt";
  if (!geometry::isFinite(eye) || !geometry::isFinite(target) || !geometry::isFinite(up)) {
    return std::unexpected(detail::makeError(RenderingError::non_finite_input, operation,
                                             "an input component is NaN or infinite"));
  }
  const Vec3d e = widen(eye);
  const Vec3d t = widen(target);
  return lookToImpl(operation, eye, {t[0] - e[0], t[1] - e[1], t[2] - e[2]}, up);
}

auto perspectiveFov(const PerspectiveFov &parameters, const ProjectionOptions &options)
    -> Result<Mat4> {
  constexpr const char *operation = "rendering::perspectiveFov";
  constexpr double pi = 3.14159265358979323846;
  const auto fov = static_cast<double>(parameters.fov_y);
  if (!(std::isfinite(fov) && fov > 0.0 && fov < pi)) {
    if (!isNamed(options.depth)) {
      return std::unexpected(detail::makeError(RenderingError::invalid_option, operation,
                                               "options.depth is not a named DepthRange"));
    }
    return std::unexpected(invalidProjection(operation, "fov_y is not strictly between 0 and pi"));
  }
  return perspectiveImpl(
      operation,
      {std::tan(0.5 * fov), parameters.aspect, parameters.near_distance, parameters.far_distance},
      options);
}

auto perspectiveTan(const PerspectiveTan &parameters, const ProjectionOptions &options)
    -> Result<Mat4> {
  return perspectiveImpl("rendering::perspectiveTan",
                         {static_cast<double>(parameters.tan_half_fov_y), parameters.aspect,
                          parameters.near_distance, parameters.far_distance},
                         options);
}

auto orthographic(const Orthographic &parameters, const ProjectionOptions &options)
    -> Result<Mat4> {
  constexpr const char *operation = "rendering::orthographic";
  if (!isNamed(options.depth)) {
    return std::unexpected(detail::makeError(RenderingError::invalid_option, operation,
                                             "options.depth is not a named DepthRange"));
  }
  if (options.infinite_far) {
    return std::unexpected(detail::makeError(RenderingError::invalid_option, operation,
                                             "an orthographic projection has no infinite far "
                                             "plane"));
  }
  const auto l = static_cast<double>(parameters.left);
  const auto r = static_cast<double>(parameters.right);
  const auto b = static_cast<double>(parameters.bottom);
  const auto t = static_cast<double>(parameters.top);
  const auto n = static_cast<double>(parameters.near_distance);
  const auto f = static_cast<double>(parameters.far_distance);
  if (!(std::isfinite(l) && std::isfinite(r) && std::isfinite(b) && std::isfinite(t) &&
        std::isfinite(n) && std::isfinite(f))) {
    return std::unexpected(invalidProjection(operation, "a parameter is NaN or infinite"));
  }
  if (!(r > l) || !(t > b)) {
    return std::unexpected(invalidProjection(operation, "the extent is empty or inverted"));
  }
  if (!(f > n)) {
    return std::unexpected(invalidProjection(operation, "far distance is not greater than the "
                                                        "near distance"));
  }
  DepthCoefficients depth{};
  orthographicDepth(options, n, f, depth);
  const double a = depth.a;
  const double c = depth.b;
  const double elements[16] = {2.0 / (r - l),
                               0.0,
                               0.0,
                               0.0,
                               0.0,
                               -2.0 / (t - b),
                               0.0,
                               0.0,
                               0.0,
                               0.0,
                               a,
                               0.0,
                               (0.0 - (r + l)) / (r - l),
                               (t + b) / (t - b),
                               c,
                               1.0};
  Mat4 m{};
  for (std::size_t index = 0; index < 16; ++index) {
    if (!storeRounded(elements[index], m[index])) {
      return std::unexpected(invalidProjection(operation, "an element of the projection does "
                                                          "not fit in a float"));
    }
  }
  return m;
}

auto makeView(const Mat4 &view, const Mat4 &projection, const ProjectionOptions &options)
    -> Result<View> {
  constexpr const char *operation = "rendering::makeView";
  if (!geometry::isFinite(view) || !geometry::isFinite(projection)) {
    return std::unexpected(detail::makeError(RenderingError::non_finite_input, operation,
                                             "a matrix element is NaN or infinite"));
  }
  if (!isNamed(options.depth)) {
    return std::unexpected(detail::makeError(RenderingError::invalid_option, operation,
                                             "options.depth is not a named DepthRange"));
  }
  if (!geometry::isAffine(view)) {
    return std::unexpected(detail::makeError(RenderingError::invalid_matrix, operation,
                                             "the view matrix is not affine"));
  }
  return View{view, projection, options};
}

auto viewProjection(const View &view) noexcept -> Mat4 {
  return geometry::multiply(view.projection, view.view);
}

auto inverseViewProjection(const View &view) -> Result<Mat4> {
  return geometry::invert(viewProjection(view));
}

} // namespace terreate::rendering
