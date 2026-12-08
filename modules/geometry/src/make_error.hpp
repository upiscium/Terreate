#ifndef TERREATE_GEOMETRY_SRC_MAKE_ERROR_HPP
#define TERREATE_GEOMETRY_SRC_MAKE_ERROR_HPP

#include <string>
#include <utility>

#include <terreate/core/error.hpp>
#include <terreate/geometry/geometry_error.hpp>

namespace terreate::geometry::detail {

/// An `Error` with the named code, the operation as context and a detail text.
[[nodiscard]] inline auto makeError(GeometryError code, const char *operation, std::string detail)
    -> Error {
  return Error{make_error_code(code), operation, std::move(detail)};
}

} // namespace terreate::geometry::detail

#endif // TERREATE_GEOMETRY_SRC_MAKE_ERROR_HPP
