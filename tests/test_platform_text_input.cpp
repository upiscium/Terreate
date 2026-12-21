// #601: textInputCapabilities is a pure function of the backend. No Runtime,
// window or display is created.
#include <terreate/platform/runtime.hpp>

#include <cstdio>
#include <cstdlib>

using namespace terreate::platform;

namespace {
int failures = 0;
void check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "platform.text_input: assertion=FAIL: %s\n", message);
  }
}
void expect(PlatformBackend backend, TextInputCapabilities expected, const char *name) {
  const auto result = textInputCapabilities(backend);
  check(result.has_value() && *result == expected, name);
}
} // namespace

int main() {
  const TextInputCapabilities committed_only{true, false, false};
  expect(PlatformBackend::x11, committed_only, "x11");
  expect(PlatformBackend::wayland, committed_only, "wayland");
  expect(PlatformBackend::win32, committed_only, "win32");
  expect(PlatformBackend::cocoa, committed_only, "cocoa");
  expect(PlatformBackend::null, TextInputCapabilities{false, false, false}, "null");
  const auto automatic = textInputCapabilities(PlatformBackend::automatic);
  check(!automatic && automatic.error().code() == make_error_code(PlatformError::invalid_argument),
        "automatic is invalid_argument");
  if (failures != 0)
    return EXIT_FAILURE;
  std::puts("platform.text_input: capabilities=PASS");
  return EXIT_SUCCESS;
}
