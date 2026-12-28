// The UTF-8 decoder of the Wayland committed-text path (src/utf8_decode.hpp). It
// is pure, so it runs without Wayland, GLFW or a display.
#include "utf8_decode.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace {
int failures = 0;

std::u32string decode(std::string_view text) {
  std::u32string out;
  terreate::platform::detail::decodeUtf8(text, [&out](char32_t c) { out.push_back(c); });
  return out;
}

void expect(std::string_view text, const std::u32string &expected, const char *what) {
  if (decode(text) != expected) {
    std::printf("platform.utf8_decode: FAIL %s\n", what);
    ++failures;
  }
}
} // namespace

int main() {
  constexpr char32_t bad = 0xFFFD;
  expect("", U"", "empty");
  expect("abc", U"abc", "ascii");
  expect(std::string_view{"a\0b", 3}, std::u32string{U'a', U'\0', U'b'}, "embedded NUL");
  expect("\xC3\xA9", U"é", "2-byte");
  expect("\xE2\x82\xAC", U"€", "3-byte");
  expect("\xF0\x9F\x98\x80", U"\U0001F600", "4-byte");
  expect("\xE3\x81\x82\xE3\x81\x84\xE3\x81\x86", U"あいう", "japanese");
  expect("x\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E!", U"x日本語!", "mixed");
  expect("\xC2\x80", U"\u0080", "lowest 2-byte");
  expect("\xDF\xBF", U"߿", "highest 2-byte");
  expect("\xF4\x8F\xBF\xBF", U"\U0010FFFF", "highest code point");
  // Ill-formed input: one U+FFFD per maximal invalid subpart.
  expect("\x80", std::u32string{bad}, "lone continuation");
  expect("\x80\x80", std::u32string{bad, bad}, "two continuations");
  expect("\xC0\xAF", std::u32string{bad, bad}, "overlong 2-byte (C0)");
  expect("\xC1\xBF", std::u32string{bad, bad}, "overlong 2-byte (C1)");
  expect("\xE0\x80\xAF", std::u32string{bad, bad, bad}, "overlong 3-byte");
  expect("\xF0\x80\x80\x80", std::u32string{bad, bad, bad, bad}, "overlong 4-byte");
  expect("\xED\xA0\x80", std::u32string{bad, bad, bad}, "surrogate");
  expect("\xF4\x90\x80\x80", std::u32string{bad, bad, bad, bad}, "above U+10FFFF");
  expect("\xF5\x80\x80\x80", std::u32string{bad, bad, bad, bad}, "invalid lead F5");
  expect("\xFF\xFE", std::u32string{bad, bad}, "invalid lead FF FE");
  expect("\xC3", std::u32string{bad}, "truncated 2-byte");
  expect("\xE3\x81", std::u32string{bad}, "truncated 3-byte");
  expect("\xF0\x9F\x98", std::u32string{bad}, "truncated 4-byte");
  expect("\xE3\x81"
         "a",
         std::u32string{bad, U'a'}, "truncated then ascii");
  expect("\xF0\x9F"
         "\xE3\x81\x82",
         std::u32string{bad, U'あ'}, "truncated then valid");
  expect("a\xE3\x81\x82\xE3", std::u32string{U'a', U'あ', bad}, "valid then truncated");
  using terreate::platform::detail::isTextCodepoint;
  const bool filter_ok = !isTextCodepoint(0) && !isTextCodepoint(U'\n') && !isTextCodepoint(31) &&
                         isTextCodepoint(32) && isTextCodepoint(126) && !isTextCodepoint(127) &&
                         !isTextCodepoint(159) && isTextCodepoint(160) && isTextCodepoint(0xFFFD) &&
                         isTextCodepoint(0x3042);
  if (!filter_ok) {
    std::printf("platform.utf8_decode: FAIL text codepoint filter\n");
    ++failures;
  }
  if (failures == 0)
    std::printf("platform.utf8_decode: PASS\n");
  return failures == 0 ? 0 : 1;
}
