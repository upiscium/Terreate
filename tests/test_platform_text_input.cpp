// #601: text input capabilities per backend. The first part needs no Runtime,
// window or display; the second creates a null-backend Runtime.
#include <terreate/platform/runtime.hpp>

#include <cstdio>

namespace tp = terreate::platform;

namespace {
int failures = 0;
void check(bool ok, const char *what) {
  if (!ok) {
    std::printf("platform.text_input: FAIL %s\n", what);
    ++failures;
  }
}
void expect(tp::PlatformBackend b, bool c, bool p, bool w, const char *what) {
  auto r = tp::textInputCapabilities(b);
  check(r.has_value(), what);
  if (r)
    check(r->committed_text == c && r->preedit == p && r->candidate_window_position == w, what);
}
} // namespace

int main() {
  using B = tp::PlatformBackend;
  expect(B::x11, true, false, false, "x11");
  expect(B::wayland, true, false, false, "wayland");
  expect(B::win32, true, false, false, "win32");
  expect(B::cocoa, true, false, false, "cocoa");
  expect(B::null, false, false, false, "null");
  check(!tp::textInputCapabilities(B::automatic).has_value(), "automatic is an error");

  tp::RuntimeDescription description;
  description.backend = B::null;
  auto runtime = tp::createRuntime(description);
  check(runtime.has_value(), "null runtime");
  if (runtime) {
    auto r = runtime->textInputCapabilities();
    check(r.has_value() && *r == *tp::textInputCapabilities(runtime->backend()),
          "runtime matches free function");
  }
  if (failures == 0)
    std::printf("platform.text_input: PASS\n");
  return failures == 0 ? 0 : 1;
}
