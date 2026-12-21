// #601: text input capabilities per backend. Needs no Runtime, window or display.
#include <terreate/platform/runtime.hpp>

#include <cstdio>
#include <cstdlib>

namespace {
using namespace terreate::platform;
int failures = 0;

void check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "platform.text_input: assertion=FAIL: %s\n", message);
  }
}

void expect(PlatformBackend backend, TextInputCapabilities expected, const char *name) {
  const auto result = textInputCapabilities(backend);
  check(result.has_value(), name);
  if (result)
    check(*result == expected, name);
}
} // namespace

int main() {
  expect(PlatformBackend::x11, {true, false, false}, "x11");
  expect(PlatformBackend::wayland, {true, false, false}, "wayland");
  expect(PlatformBackend::win32, {true, false, false}, "win32");
  expect(PlatformBackend::cocoa, {true, false, false}, "cocoa");
  expect(PlatformBackend::null, {false, false, false}, "null");
  const auto automatic = textInputCapabilities(PlatformBackend::automatic);
  check(!automatic.has_value(), "automatic is an error");
  if (!automatic)
    check(automatic.error().code() == make_error_code(PlatformError::invalid_argument),
          "automatic gives invalid_argument");
  if (failures != 0)
    return EXIT_FAILURE;
  std::puts("platform.text_input: capabilities=PASS");
  return EXIT_SUCCESS;
}
