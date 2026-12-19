#ifndef TERREATE_ADAPTER_ASSET_ICU_ICU_SUPPORT_HPP
#define TERREATE_ADAPTER_ASSET_ICU_ICU_SUPPORT_HPP

// Internal helpers shared by the functions of the Adapter (not installed): error construction and
// the check of the loaded ICU release. Includes ICU through icu_backend.hpp only.
#include <terreate/adapter/asset_icu/line_break.hpp>
#include <terreate/core/result.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <string>

#include "icu_backend.hpp"

namespace terreate::adapter::asset_icu::support {

// The most bytes ICU indexes: its lengths and offsets are int32_t.
inline constexpr std::size_t kMaxIcuBytes =
    static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max());

// Never throws: a failure to build the detail text drops the detail, not the error.
template <typename Code>
auto makeError(Code code, const char *operation, const std::string &detail) -> terreate::Error {
  try {
    return terreate::Error{make_error_code(code), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(code)};
  }
}

// An ICU failure: out_of_memory for U_MEMORY_ALLOCATION_ERROR, backend_failure otherwise.
inline auto backendError(const char *operation, const char *what, UErrorCode status)
    -> terreate::Error {
  const IcuError code =
      status == U_MEMORY_ALLOCATION_ERROR ? IcuError::out_of_memory : IcuError::backend_failure;
  try {
    return terreate::Error{make_error_code(code), operation,
                           std::string(what) + ": " + u_errorName(status)};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(code)};
  }
}

// The loaded library must be at least the release of the headers (the symbols carry the major
// version, so the major numbers agree; the minor release can differ).
inline auto checkLoadedVersion(const char *operation) -> terreate::Result<void> {
  UVersionInfo loaded;
  u_getVersion(loaded);
  if (loaded[0] < U_ICU_VERSION_MAJOR_NUM ||
      (loaded[0] == U_ICU_VERSION_MAJOR_NUM && loaded[1] < U_ICU_VERSION_MINOR_NUM)) {
    try {
      return std::unexpected(makeError(IcuError::backend_version_mismatch, operation,
                                       std::string("the loaded ICU is ") +
                                           std::string(backendVersion()) + ", the headers are " +
                                           U_ICU_VERSION));
    } catch (const std::bad_alloc &) {
      return std::unexpected(Error{make_error_code(IcuError::backend_version_mismatch)});
    }
  }
  return {};
}

} // namespace terreate::adapter::asset_icu::support

#endif // TERREATE_ADAPTER_ASSET_ICU_ICU_SUPPORT_HPP
