// #560: the conformance of the ICU Adapter's bidi levels against the Unicode Consortium's
// BidiCharacterTest.txt and BidiTest.txt (the UAX #9 test data of the Unicode Character
// Database). The files are NOT part of this repository. The Nix devShell sets
// TERREATE_LINE_BREAK_TEST to .../share/unicode/auxiliary/LineBreakTest.txt of the
// unicode-character-database package, which also holds the two bidi files (one directory up, in
// .../share/unicode/); the test finds them by walking up from the directory of that path (no flake
// change, no variable of its own). It reports SKIP (exit code 77: CTest shows it as skipped, never
// as passed) when the variable is not set; a set variable whose siblings cannot be found or read,
// or a file for another Unicode version than the loaded ICU's, is a FAILURE.
//
// BidiCharacterTest.txt gives, per line, code points, a paragraph direction (0 ltr, 1 rtl, 2
// auto-LTR), the resolved paragraph level and the resolved level of each code point ('x' for the
// characters rule X9 removes, which have no level to compare). BidiTest.txt gives, per line, a
// sequence of bidi CLASSES and a bit set of paragraph directions (1 auto-LTR, 2 ltr, 4 rtl); the
// test replaces each class by one representative code point (the table below), which is what the
// file's own note allows. Both files assume one paragraph on one line, which is how the Adapter's
// levels are defined (rule L1 as if the paragraph were one line).
#include <terreate/adapter/asset_icu/bidi.hpp>
#include <terreate/asset/text_shape.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace icu = terreate::adapter::asset_icu;
namespace fs = std::filesystem;

const char *test_name = "adapter.asset_icu.bidi_conformance";

// The level of a code point the test data does not specify (X9 removed it).
constexpr int kNoLevel = -1;

struct Case {
  std::string text;
  std::vector<std::uint32_t> offsets; // the byte offset of each code point, then the text size
  std::vector<int> levels;            // per code point, kNoLevel for 'x'
};

bool addCodepoint(Case &item, char32_t cp) {
  item.offsets.push_back(static_cast<std::uint32_t>(item.text.size()));
  return asset::encodeUtf8(cp, item.text).has_value();
}

// The finished case's offsets get their end sentinel.
void finish(Case &item) { item.offsets.push_back(static_cast<std::uint32_t>(item.text.size())); }

struct Counts {
  std::size_t lines = 0;  // lines of the file with data
  std::size_t cases = 0;  // (line, paragraph direction) pairs compared
  std::size_t levels = 0; // levels compared
  std::size_t mismatches = 0;
  std::vector<std::size_t> mismatch_lines; // file line numbers (BidiCharacterTest.txt only)
};

// Resolves `item` and compares the levels (and the base level when `base` >= 0). Returns false on a
// mismatch and records the file line in `counts`.
bool compare(const Case &item, icu::ParagraphDirection direction, int base, Counts &counts,
             const std::string &description, std::size_t file_line) {
  const asset::ShapeLimits limits = asset::defaultShapeLimits();
  const icu::BidiOptions options(direction, asset::Utf8Policy::error);
  icu::BidiResult result;
  if (auto done = icu::resolveBidi(item.text, options, limits, result); !done) {
    std::fprintf(stderr, "%s: assertion=FAIL: %s: %s\n", test_name, done.error().detail().c_str(),
                 description.c_str());
    ++counts.mismatches;
    ++counts.cases;
    counts.mismatch_lines.push_back(file_line);
    return false;
  }
  const std::size_t count = item.offsets.size() - 1;
  std::vector<int> got(count, kNoLevel);
  std::size_t run = 0;
  for (std::size_t i = 0; i < count; ++i) {
    while (run < result.runs.size() && result.runs[run].text_end <= item.offsets[i])
      ++run;
    if (run < result.runs.size())
      got[i] = result.runs[run].level;
  }
  bool same = result.paragraphs.size() == 1;
  if (same && base >= 0)
    same = result.paragraphs[0].base_level == base;
  for (std::size_t i = 0; i < count && same; ++i) {
    if (item.levels[i] == kNoLevel)
      continue;
    ++counts.levels;
    same = got[i] == item.levels[i];
  }
  ++counts.cases;
  if (!same) {
    ++counts.mismatches;
    counts.mismatch_lines.push_back(file_line);
  }
  return same;
}

std::vector<std::string> split(const std::string &text, char separator) {
  std::vector<std::string> parts;
  std::string part;
  std::istringstream stream(text);
  while (std::getline(stream, part, separator))
    parts.push_back(part);
  return parts;
}

icu::ParagraphDirection swapped(icu::ParagraphDirection direction) {
  return direction == icu::ParagraphDirection::ltr ? icu::ParagraphDirection::rtl
                                                   : icu::ParagraphDirection::ltr;
}

// BidiCharacterTest.txt. `control` resolves every line with the other fixed direction.
bool runCharacterTest(const std::string &path, bool control, Counts &counts) {
  std::ifstream file(path);
  if (!file) {
    std::fprintf(stderr, "%s: assertion=FAIL: cannot read %s\n", test_name, path.c_str());
    return false;
  }
  std::string line;
  std::size_t number = 0;
  while (std::getline(file, line)) {
    ++number;
    if (line.empty() || line[0] == '#')
      continue;
    const std::vector<std::string> fields = split(line, ';');
    if (fields.size() < 4) {
      std::fprintf(stderr, "%s: assertion=FAIL: cannot parse: %s\n", test_name, line.c_str());
      return false;
    }
    Case item;
    std::istringstream codepoints(fields[0]);
    std::string token;
    while (codepoints >> token) {
      if (!addCodepoint(item, static_cast<char32_t>(std::strtoul(token.c_str(), nullptr, 16)))) {
        std::fprintf(stderr, "%s: assertion=FAIL: cannot encode: %s\n", test_name, line.c_str());
        return false;
      }
    }
    finish(item);
    std::istringstream levels(fields[3]);
    while (levels >> token)
      item.levels.push_back(token == "x" ? kNoLevel : std::atoi(token.c_str()));
    const int kind = std::atoi(fields[1].c_str());
    const int base = std::atoi(fields[2].c_str());
    if (item.levels.size() + 1 != item.offsets.size() || kind < 0 || kind > 2) {
      std::fprintf(stderr, "%s: assertion=FAIL: cannot parse: %s\n", test_name, line.c_str());
      return false;
    }
    icu::ParagraphDirection direction = kind == 0   ? icu::ParagraphDirection::ltr
                                        : kind == 1 ? icu::ParagraphDirection::rtl
                                                    : icu::ParagraphDirection::auto_first_strong;
    if (control)
      direction = swapped(direction);
    ++counts.lines;
    compare(item, direction, control ? -1 : base, counts, line, number);
  }
  return true;
}

// One representative code point per bidi class of BidiTest.txt: none of them is a bracket (the
// file assumes there are no paired brackets) and the explicit and isolate controls are the
// controls themselves. The class `B` is U+2029 (the file puts it last, so it is one paragraph).
const std::map<std::string, char32_t> &representatives() {
  static const std::map<std::string, char32_t> table = {
      {"L", U'a'},     {"R", 0x05D0},   {"AL", 0x0627},  {"EN", U'1'},    {"ES", U'+'},
      {"ET", U'$'},    {"AN", 0x0661},  {"CS", U','},    {"NSM", 0x0300}, {"BN", 0x00AD},
      {"B", 0x2029},   {"S", U'\t'},    {"WS", U' '},    {"ON", U'!'},    {"LRE", 0x202A},
      {"LRO", 0x202D}, {"RLE", 0x202B}, {"RLO", 0x202E}, {"PDF", 0x202C}, {"LRI", 0x2066},
      {"RLI", 0x2067}, {"FSI", 0x2068}, {"PDI", 0x2069},
  };
  return table;
}

// BidiTest.txt. `control` as above.
bool runClassTest(const std::string &path, bool control, Counts &counts) {
  std::ifstream file(path);
  if (!file) {
    std::fprintf(stderr, "%s: assertion=FAIL: cannot read %s\n", test_name, path.c_str());
    return false;
  }
  std::vector<int> levels;
  std::string line;
  while (std::getline(file, line)) {
    if (line.empty() || line[0] == '#')
      continue;
    if (line[0] == '@') {
      if (line.rfind("@Levels:", 0) == 0) {
        levels.clear();
        std::istringstream stream(line.substr(8));
        std::string token;
        while (stream >> token)
          levels.push_back(token == "x" ? kNoLevel : std::atoi(token.c_str()));
      }
      continue; // @Reorder and anything else is ignored (the file says so)
    }
    const std::size_t semicolon = line.find(';');
    if (semicolon == std::string::npos) {
      std::fprintf(stderr, "%s: assertion=FAIL: cannot parse: %s\n", test_name, line.c_str());
      return false;
    }
    Case item;
    std::istringstream classes(line.substr(0, semicolon));
    std::string token;
    while (classes >> token) {
      const auto found = representatives().find(token);
      if (found == representatives().end() || !addCodepoint(item, found->second)) {
        std::fprintf(stderr, "%s: assertion=FAIL: unknown class '%s': %s\n", test_name,
                     token.c_str(), line.c_str());
        return false;
      }
    }
    finish(item);
    item.levels = levels;
    const int bits = std::atoi(line.substr(semicolon + 1).c_str());
    if (item.levels.size() + 1 != item.offsets.size() || bits < 1 || bits > 7) {
      std::fprintf(stderr, "%s: assertion=FAIL: the levels do not fit the line: %s\n", test_name,
                   line.c_str());
      return false;
    }
    ++counts.lines;
    struct Variant {
      int bit;
      icu::ParagraphDirection direction;
    };
    for (const Variant variant :
         {Variant{1, icu::ParagraphDirection::auto_first_strong},
          Variant{2, icu::ParagraphDirection::ltr}, Variant{4, icu::ParagraphDirection::rtl}}) {
      if ((bits & variant.bit) == 0)
        continue;
      const icu::ParagraphDirection direction =
          control ? swapped(variant.direction == icu::ParagraphDirection::auto_first_strong
                                ? icu::ParagraphDirection::ltr
                                : variant.direction)
                  : variant.direction;
      compare(item, direction, -1, counts, line, 0);
    }
  }
  return true;
}

// The file `name` next to the Unicode data of `variable_path`: found by walking up from the
// directory of the path (the LineBreakTest.txt of auxiliary/ is one level below the bidi files).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::string findSibling(const std::string &variable_path, const std::string &name) {
  fs::path directory = fs::path(variable_path).parent_path();
  for (int up = 0; up < 4 && !directory.empty(); ++up) {
    std::error_code error;
    const fs::path candidate = directory / name;
    if (fs::is_regular_file(candidate, error))
      return candidate.string();
    const fs::path auxiliary = directory / "auxiliary" / name;
    if (fs::is_regular_file(auxiliary, error))
      return auxiliary.string();
    if (directory == directory.parent_path())
      break;
    directory = directory.parent_path();
  }
  return {};
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
bool headerMatches(const std::string &path, const std::string &prefix) {
  std::ifstream file(path);
  std::string header;
  if (!file || !std::getline(file, header)) {
    std::fprintf(stderr, "%s: assertion=FAIL: cannot read %s\n", test_name, path.c_str());
    return false;
  }
  std::printf("%s: file=%s (%s)\n", test_name, path.c_str(), header.c_str());
  if (header.rfind(prefix, 0) != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: the file is not for Unicode %s (header '%s')\n",
                 test_name, std::string(icu::unicodeVersion()).c_str(), header.c_str());
    return false;
  }
  return true;
}

// The lines of BidiCharacterTest-17.0.0.txt (by line number in the file) that ICU 78.3 does NOT
// reproduce. They are known and pinned: the test fails when any other line differs, and when one of
// these now matches (so a new ICU shrinks the list). They fall in four groups, each a limit of
// ICU's ubidi and not of the Adapter (the same text and options give the same levels from
// ubidi_setPara and ubidi_getLevels directly):
//  - 61-64: an isolate (FSI/LRI) between two embeddings or overrides ("isolates tightly flanked by
//    embeddings", UBA 8.0): ICU, which keeps the embedding controls in the text, gives the isolate
//    initiator and the PDI the level of the characters around them.
//  - 67-82: a paired bracket (N0) whose characters are under LRE/RLE/LRO/RLO and PDF ("explicit
//    directional overrides applied to paired brackets", UBA 8.0): ICU pairs the brackets without
//    the override that the rule N0 respects, so the bracket gets the pair's direction.
//  - 85-90 and 104, 110, 115: a nonspacing mark after a bracket or after a ZWJ/ZWSP that follows a
//    bracket, at the end of the line: ICU gives the mark the paragraph level (rule L1 on the mark)
//    where the algorithm gives it the level of the bracket.
//  - 122: 64 nested bracket pairs, one more than the 63 the UBA's bracket stack holds (BD16): ICU
//    has a stack of another size.
std::vector<std::size_t> knownDeviations() {
  std::vector<std::size_t> lines;
  for (std::size_t number = 61; number <= 64; ++number)
    lines.push_back(number);
  for (std::size_t number = 67; number <= 82; ++number)
    lines.push_back(number);
  for (std::size_t number = 85; number <= 90; ++number)
    lines.push_back(number);
  for (const std::size_t number : {104, 110, 115, 122})
    lines.push_back(number);
  return lines;
}

bool conform(const char *label, const std::string &path,
             bool (*run)(const std::string &, bool, Counts &),
             const std::vector<std::size_t> &known_deviations) {
  Counts counts;
  if (!run(path, false, counts))
    return false;
  std::printf("%s: %s lines=%zu cases=%zu levels=%zu mismatches=%zu\n", test_name, label,
              counts.lines, counts.cases, counts.levels, counts.mismatches);
  // Exactly the known deviations may differ: a new one is a regression, and a known one that now
  // matches means ICU changed (the list must shrink).
  if (counts.lines == 0 || counts.mismatch_lines != known_deviations) {
    std::fprintf(stderr,
                 "%s: assertion=FAIL: %s: %zu of %zu cases differ, %zu are the known ICU "
                 "deviations (lines differing:",
                 test_name, label, counts.mismatches, counts.cases, known_deviations.size());
    for (const std::size_t number : counts.mismatch_lines)
      std::fprintf(stderr, " %zu", number);
    std::fprintf(stderr, ")\n");
    return false;
  }
  // Control: the other fixed paragraph direction must NOT match, or the comparison could not tell
  // anything.
  Counts control;
  if (!run(path, true, control))
    return false;
  std::printf("%s: %s control (other direction) mismatches=%zu\n", test_name, label,
              control.mismatches);
  if (control.mismatches == 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %s: the control did not differ\n", test_name, label);
    return false;
  }
  return true;
}

} // namespace

int main() {
  const char *variable = std::getenv("TERREATE_LINE_BREAK_TEST");
  if (variable == nullptr || *variable == '\0') {
    std::printf("%s: conformance=SKIP (TERREATE_LINE_BREAK_TEST is not set; the Nix devShell sets "
                "it and the bidi test files are next to the file it names)\n",
                test_name);
    return 77;
  }
  // The variable is set: from here a missing or unreadable file is a failure, never a skip.
  std::printf("%s: icu=%s unicode=%s\n", test_name, std::string(icu::backendVersion()).c_str(),
              std::string(icu::unicodeVersion()).c_str());
  const std::string character_path = findSibling(variable, "BidiCharacterTest.txt");
  const std::string class_path = findSibling(variable, "BidiTest.txt");
  if (character_path.empty() || class_path.empty()) {
    std::fprintf(stderr,
                 "%s: assertion=FAIL: BidiCharacterTest.txt and BidiTest.txt were not found "
                 "above %s\n",
                 test_name, variable);
    return 1;
  }
  const std::string version(icu::unicodeVersion());
  if (!headerMatches(character_path, "# BidiCharacterTest-" + version + ".") ||
      !headerMatches(class_path, "# BidiTest-" + version + "."))
    return 1;
  const bool character_ok =
      conform("BidiCharacterTest.txt", character_path, runCharacterTest, knownDeviations());
  const bool class_ok = conform("BidiTest.txt", class_path, runClassTest, {});
  if (!character_ok || !class_ok)
    return 1;
  std::printf("%s: conformance=PASS\n", test_name);
  return 0;
}
