#ifndef TERREATE_UI_SRC_MAKE_ERROR_HPP
#define TERREATE_UI_SRC_MAKE_ERROR_HPP

#include <string>
#include <utility>

#include <terreate/core/error.hpp>
#include <terreate/ui/ui_error.hpp>

namespace terreate::ui::detail {

/// An `Error` with the named code, the operation as context and a detail text.
[[nodiscard]] inline auto makeError(UiError code, const char *operation, std::string detail)
    -> Error {
  return Error{make_error_code(code), operation, std::move(detail)};
}

} // namespace terreate::ui::detail

#endif // TERREATE_UI_SRC_MAKE_ERROR_HPP
