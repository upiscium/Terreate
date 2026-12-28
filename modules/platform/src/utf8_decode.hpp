#ifndef TERREATE_PLATFORM_UTF8_DECODE_HPP
#define TERREATE_PLATFORM_UTF8_DECODE_HPP

#include <cstddef>
#include <string_view>

namespace terreate::platform::detail {

// Decodes UTF-8 `text` and calls `emit(char32_t)` once per code point, in
// order. Pure and allocation-free; no Wayland or GLFW is involved, so it is
// unit-tested directly (tests/test_platform_utf8_decode.cpp).
//
// Ill-formed input never stops the decoding: every maximal invalid subpart
// (Unicode 15, section 3.9, "U+FFFD substitution of maximal subparts") becomes
// one U+FFFD. Overlong forms, surrogates (U+D800..U+DFFF) and values above
// U+10FFFF are ill-formed, and so is a sequence the text ends in the middle of.
// Whether a decoded code point is text for CharacterInput. Like GLFW's _glfwInputChar, C0 and
// C1 controls (below 32, and 127..159) are dropped, so a committed "\n" yields no event.
constexpr bool isTextCodepoint(char32_t codepoint) noexcept {
  return codepoint >= 32 && (codepoint < 127 || codepoint > 159);
}

template <typename Emit> void decodeUtf8(std::string_view text, Emit &&emit) {
  constexpr char32_t replacement = 0xFFFD;
  const auto at = [&text](std::size_t index) { return static_cast<unsigned char>(text[index]); };
  const std::size_t size = text.size();
  std::size_t index = 0;
  while (index < size) {
    const unsigned char lead = at(index);
    ++index;
    if (lead < 0x80) {
      emit(static_cast<char32_t>(lead));
      continue;
    }
    std::size_t continuation = 0;
    unsigned char lower = 0x80;
    unsigned char upper = 0xBF;
    char32_t value = 0;
    if (lead >= 0xC2 && lead <= 0xDF) {
      continuation = 1;
      value = lead & 0x1Fu;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
      continuation = 2;
      value = lead & 0x0Fu;
      if (lead == 0xE0)
        lower = 0xA0; // not overlong
      if (lead == 0xED)
        upper = 0x9F; // not a surrogate
    } else if (lead >= 0xF0 && lead <= 0xF4) {
      continuation = 3;
      value = lead & 0x07u;
      if (lead == 0xF0)
        lower = 0x90; // not overlong
      if (lead == 0xF4)
        upper = 0x8F; // not above U+10FFFF
    } else {
      emit(replacement); // 0x80..0xC1 and 0xF5..0xFF never start a sequence
      continue;
    }
    bool complete = true;
    for (std::size_t seen = 0; seen < continuation; ++seen) {
      if (index >= size || at(index) < lower || at(index) > upper) {
        complete = false; // the offending byte is examined again as a lead
        break;
      }
      value = (value << 6) | (at(index) & 0x3Fu);
      lower = 0x80;
      upper = 0xBF;
      ++index;
    }
    emit(complete ? value : replacement);
  }
}

} // namespace terreate::platform::detail

#endif // TERREATE_PLATFORM_UTF8_DECODE_HPP
