#ifndef TERREATE_RENDERING_SRC_MAKE_ERROR_HPP
#define TERREATE_RENDERING_SRC_MAKE_ERROR_HPP

#include <string>
#include <utility>

#include <terreate/core/error.hpp>
#include <terreate/rendering/rendering_error.hpp>

namespace terreate::rendering::detail {

/// An `Error` with the named code, the operation as context and a detail text.
[[nodiscard]] inline auto makeError(RenderingError code, const char *operation, std::string detail)
    -> Error {
  return Error{make_error_code(code), operation, std::move(detail)};
}

} // namespace terreate::rendering::detail

#endif // TERREATE_RENDERING_SRC_MAKE_ERROR_HPP
