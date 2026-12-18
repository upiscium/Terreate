// #561: the conformance of the ICU Adapter against the Unicode Consortium's LineBreakTest.txt (the
// UAX #14 test data, in the Unicode Character Database under auxiliary/). The file is NOT part of
// this repository: the test reads it from the path the environment variable
// TERREATE_LINE_BREAK_TEST names (the Nix devShell sets it to the file of the
// unicode-character-database package, so the test runs in the gate under Nix) and reports SKIP
// (exit code 77, which CTest shows as skipped, never as passed) when the variable is not set. A set
// variable with an unreadable file, or a file for another Unicode version than the loaded ICU's, is
// a failure. A control at `normal` must differ from the file, or the comparison proves nothing.
//
// The file lists, per line, a sequence of code points with "×" (no break) or "÷" (break) between
// them. The test makes the text, calls the Adapter with the root locale and the `strict` level
// (the file assumes UAX #14's default, in which a small kana and the prolonged sound mark are
// class NS: ICU's `strict`) and compares the opportunities with the "÷" positions inside the
// text. The break at the end of the text is compared only where the Adapter gives one (after
// hanging text). Every line the Adapter does not reproduce fails the test (the first 20 are
// printed with the rules of the file).
#include <terreate/adapter/asset_icu/line_break.hpp>
#include <terreate/asset/text_layout.hpp>
#include <terreate/asset/text_shape.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace icu = terreate::adapter::asset_icu;

const char *test_name = "adapter.asset_icu.conformance";

struct TestLine {
  std::vector<char32_t> codepoints;
  std::vector<bool>
      breaks; // size = codepoints + 1: a break at the position before cp i (and the end)
};

// Parses "× 0023 × 0020 ÷ 0041 ÷ # ..." (the part before '#').
bool parse(const std::string &line, TestLine &out) {
  const std::size_t hash = line.find('#');
  std::string body = line.substr(0, hash);
  std::istringstream stream(body);
  std::string token;
  out = {};
  while (stream >> token) {
    if (token == "\xC3\x97") // ×
      out.breaks.push_back(false);
    else if (token == "\xC3\xB7") // ÷
      out.breaks.push_back(true);
    else
      out.codepoints.push_back(static_cast<char32_t>(std::strtoul(token.c_str(), nullptr, 16)));
  }
  return !out.codepoints.empty() && out.breaks.size() == out.codepoints.size() + 1;
}

// Counts the lines of the file the Adapter does not reproduce at `strictness` (-1 on an error).
long countMismatches(const char *path, icu::LineBreakStrictness strictness, std::size_t &lines,
                     bool print) {
  const auto tag = asset::makeLanguageTag("", asset::defaultShapeLimits());
  const icu::LineBreakOptions options(*tag, strictness, asset::Utf8Policy::error);
  const asset::ShapeLimits limits = asset::defaultShapeLimits();
  lines = 0;
  std::size_t mismatches = 0;
  std::ifstream file(path);
  if (!file) {
    std::fprintf(stderr, "%s: assertion=FAIL: cannot read %s\n", test_name, path);
    return -1;
  }
  std::string text_line;
  while (std::getline(file, text_line)) {
    if (text_line.empty() || text_line[0] == '#')
      continue;
    TestLine parsed;
    if (!parse(text_line, parsed)) {
      std::fprintf(stderr, "%s: assertion=FAIL: cannot parse: %s\n", test_name, text_line.c_str());
      return -1;
    }
    ++lines;
    std::string text;
    std::vector<std::uint32_t> offsets;
    for (const char32_t cp : parsed.codepoints) {
      offsets.push_back(static_cast<std::uint32_t>(text.size()));
      if (!asset::encodeUtf8(cp, text)) {
        std::fprintf(stderr, "%s: assertion=FAIL: cannot encode: %s\n", test_name,
                     text_line.c_str());
        return -1;
      }
    }
    offsets.push_back(static_cast<std::uint32_t>(text.size()));
    std::vector<asset::BreakOpportunity> got;
    if (auto done = icu::lineBreakOpportunities(text, options, limits, got); !done) {
      std::fprintf(stderr, "%s: assertion=FAIL: %s: %s\n", test_name, done.error().detail().c_str(),
                   text_line.c_str());
      return -1;
    }
    std::set<std::uint32_t> got_offsets;
    for (const auto &item : got)
      got_offsets.insert(item.text_offset);
    bool same = true;
    for (std::size_t i = 1; i + 1 < offsets.size(); ++i)
      same = same && (parsed.breaks[i] == (got_offsets.count(offsets[i]) != 0));
    // The end of the text: an opportunity only where text hangs, and then a break is expected.
    const bool at_end = got_offsets.count(offsets.back()) != 0;
    if (at_end)
      same = same && parsed.breaks.back();
    if (!same) {
      ++mismatches;
      if (print && mismatches <= 20)
        std::fprintf(stderr, "%s: mismatch: %s\n", test_name, text_line.c_str());
    }
  }
  return static_cast<long>(mismatches);
}

} // namespace

int main() {
  const char *path = std::getenv("TERREATE_LINE_BREAK_TEST");
  if (path == nullptr || *path == '\0') {
    std::printf("%s: conformance=SKIP (TERREATE_LINE_BREAK_TEST is not set; the Nix devShell sets "
                "it)\n",
                test_name);
    return 77;
  }
  // The variable is set: from here a missing or unreadable file is a failure, never a skip.
  std::string header;
  {
    std::ifstream file(path);
    if (!file || !std::getline(file, header)) {
      std::fprintf(stderr, "%s: assertion=FAIL: cannot read %s\n", test_name, path);
      return 1;
    }
  }
  std::printf("%s: icu=%s unicode=%s file=%s (%s)\n", test_name,
              std::string(icu::backendVersion()).c_str(),
              std::string(icu::unicodeVersion()).c_str(), path, header.c_str());
  // The data file must be the one of the Unicode version of the ICU that is tested.
  const std::string expected = "# LineBreakTest-" + std::string(icu::unicodeVersion()) + ".";
  if (header.rfind(expected, 0) != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: the file is not for Unicode %s (header '%s')\n",
                 test_name, std::string(icu::unicodeVersion()).c_str(), header.c_str());
    return 1;
  }
  std::size_t lines = 0;
  const long mismatches = countMismatches(path, icu::LineBreakStrictness::strict, lines, true);
  if (mismatches < 0)
    return 1;
  std::printf("%s: lines=%zu mismatches=%ld\n", test_name, lines, mismatches);
  if (mismatches != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %ld lines differ from LineBreakTest.txt\n", test_name,
                 mismatches);
    return 1;
  }
  // Control: at `normal` (small kana and the prolonged sound mark may break) the file must NOT
  // match, or the comparison could not tell anything.
  std::size_t control_lines = 0;
  const long control =
      countMismatches(path, icu::LineBreakStrictness::normal, control_lines, false);
  std::printf("%s: control normal mismatches=%ld\n", test_name, control);
  if (control <= 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: the control (normal) did not differ\n", test_name);
    return 1;
  }
  std::printf("%s: conformance=PASS lines=%zu\n", test_name, lines);
  return 0;
}
