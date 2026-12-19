// #560 part 2: the conformance of layoutBidiLines (rules L1 and L2 of UAX #9) against the Unicode
// Consortium's BidiTest.txt, and of bidiResetClass against DerivedBidiClass.txt. The files are NOT
// part of this repository. The Nix devShell sets TERREATE_LINE_BREAK_TEST to
// .../share/unicode/auxiliary/LineBreakTest.txt of the unicode-character-database package, which
// also holds the other files (one directory up); the test finds them by walking up from the
// directory of that path (no flake change, no variable of its own). It reports SKIP (exit code 77:
// CTest shows it as skipped, never as passed) when the variable is not set; a set variable whose
// siblings cannot be found or read, or a file of another Unicode version than the table of
// bidiResetClass (17.0), is a FAILURE.
//
// BidiTest.txt gives, per data line, a sequence of bidi CLASSES, a bit set of paragraph levels
// (1 auto-LTR, 2 ltr, 4 rtl), the resolved LEVELS of the characters ('x' for the ones rule X9
// removes) and the visual ORDER (@Reorder: the indices of the characters that are not 'x', left to
// right) for one line that holds the whole paragraph. The test replaces each class by one
// representative code point, builds one glyph per character and gives layoutBidiLines the levels of
// the FILE (not ICU's) as ShapedRun::bidi_level, so it checks rules L1 and L2 and the glyph
// mapping, not the resolution of levels (that is adapter.asset_icu.bidi_conformance). A character
// with level 'x' gets the level of the character before it (the first one: of the one after it),
// which cannot change the order of the others. Every case is built two ways: one run per
// character, and one run per maximal group of equal levels with the glyphs of a right to left run
// in reverse (visual) order and decreasing clusters, as a shaper writes them; both must give the
// order of the file and the levels of the file after rule L1.
#include <terreate/asset/text_bidi_layout.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {
using namespace terreate::asset;
namespace fs = std::filesystem;

const char *test_name = "asset.text_bidi_conformance";
constexpr int kNoLevel = -1;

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

FontSet makeFonts() {
  FontSet set;
  FontFace face;
  face.id = FontId{1};
  face.units = FontUnits{1000};
  face.metrics.ascender = 800;
  face.metrics.descender = -200;
  face.glyph_count = 0x10000;
  set.faces.push_back(face);
  return set;
}

struct Case {
  std::vector<std::string> classes;
  std::string text;
  std::vector<std::uint32_t> offsets; // byte offset of each character
  std::vector<int> levels;            // from the file, kNoLevel for x
  std::vector<int> order;             // from the file
};

// P2 and P3: the first strong character not inside an isolate decides; none: level 0.
std::uint8_t autoLevel(const std::vector<std::string> &classes) {
  int depth = 0;
  for (const std::string &c : classes) {
    if (c == "LRI" || c == "RLI" || c == "FSI")
      ++depth;
    else if (c == "PDI") {
      if (depth > 0)
        --depth;
    } else if (depth == 0) {
      if (c == "L")
        return 0;
      if (c == "R" || c == "AL")
        return 1;
    }
  }
  return 0;
}

// The levels of the characters with x filled in.
std::vector<std::uint8_t> filledLevels(const Case &item, std::uint8_t paragraph) {
  std::vector<std::uint8_t> levels(item.levels.size(), paragraph);
  int last = -1;
  for (std::size_t i = 0; i < levels.size(); ++i) {
    if (item.levels[i] != kNoLevel)
      last = item.levels[i];
    if (last >= 0)
      levels[i] = static_cast<std::uint8_t>(last);
  }
  // Leading x characters take the level of the first real one.
  std::size_t first_real = 0;
  while (first_real < levels.size() && item.levels[first_real] == kNoLevel)
    ++first_real;
  if (first_real < levels.size())
    for (std::size_t i = 0; i < first_real; ++i)
      levels[i] = static_cast<std::uint8_t>(item.levels[first_real]);
  return levels;
}

ShapedGlyph glyphOf(const Case &item, std::size_t index) {
  ShapedGlyph glyph;
  glyph.glyph = {FontId{1}, GlyphId{static_cast<std::uint32_t>(index) + 1U}};
  glyph.x_advance = 500;
  glyph.cluster = item.offsets[index];
  return glyph;
}

// groups: one run per character (false) or per maximal group of equal levels (true).
ShapeResult buildResult(const Case &item, const std::vector<std::uint8_t> &levels, bool groups) {
  ShapeResult result;
  const std::size_t n = levels.size();
  const auto end_of = [&](std::size_t i) {
    return i + 1 < item.offsets.size() ? item.offsets[i + 1]
                                       : static_cast<std::uint32_t>(item.text.size());
  };
  for (std::size_t begin = 0; begin < n;) {
    std::size_t end = begin + 1;
    while (groups && end < n && levels[end] == levels[begin])
      ++end;
    ShapedRun run;
    run.font = FontId{1};
    run.units = FontUnits{1000};
    run.direction = (levels[begin] & 1U) != 0 ? Direction::rtl : Direction::ltr;
    run.script = kScriptLatn;
    run.bidi_level = levels[begin];
    run.text_begin = item.offsets[begin];
    run.text_end = end_of(end - 1);
    run.glyph_begin = static_cast<std::uint32_t>(result.glyphs.size());
    for (std::size_t k = 0; k < end - begin; ++k) {
      const std::size_t at = run.direction == Direction::rtl ? end - 1 - k : begin + k;
      result.glyphs.push_back(glyphOf(item, at));
    }
    run.glyph_end = static_cast<std::uint32_t>(result.glyphs.size());
    result.runs.push_back(run);
    begin = end;
  }
  return result;
}

struct Counts {
  std::size_t lines = 0;
  std::size_t cases = 0;
  std::size_t built_runs = 0;
  std::size_t built_groups = 0;
  std::size_t order_matched = 0;
  std::size_t level_matched = 0;
  std::size_t nontrivial = 0; // cases whose expected order is not the logical order
  std::size_t failures = 0;
};

void report(Counts &counts, const std::string &what, const Case &item, std::uint8_t paragraph) {
  ++counts.failures;
  if (counts.failures > 10)
    return;
  std::string classes;
  for (const std::string &c : item.classes)
    classes += c + " ";
  std::fprintf(stderr, "%s: assertion=FAIL: %s: %s(paragraph %d)\n", test_name, what.c_str(),
               classes.c_str(), static_cast<int>(paragraph));
}

void runCase(const Case &item, std::uint8_t paragraph, const FontSet &set,
             const ShapeLimits &limits, Counts &counts) {
  ++counts.cases;
  const std::vector<std::uint8_t> levels = filledLevels(item, paragraph);
  const std::vector<BidiParagraph> paragraphs{
      {0, static_cast<std::uint32_t>(item.text.size()), paragraph}};
  const BidiLayoutOptions options(kNoWrap, BidiAlignment::left, 10.0F, LineHeight::fromFonts(),
                                  OverflowPolicy::allow, 4);
  std::vector<int> logical;
  for (std::size_t i = 0; i < item.levels.size(); ++i)
    if (item.levels[i] != kNoLevel)
      logical.push_back(static_cast<int>(i));
  if (logical != item.order)
    ++counts.nontrivial;
  for (const bool groups : {false, true}) {
    const ShapeResult shaped = buildResult(item, levels, groups);
    const auto layout =
        layoutBidiLines(shaped, item.text, Utf8Policy::error, paragraphs, {}, set, options, limits);
    if (!layout || layout->lines.size() != 1) {
      report(counts, groups ? "layout (groups) failed" : "layout (runs) failed", item, paragraph);
      continue;
    }
    std::vector<int> order;
    std::vector<int> got_levels(item.levels.size(), kNoLevel);
    for (const LineSegment &segment : layout->lines[0].segments) {
      for (std::uint32_t g = segment.glyph_begin; g < segment.glyph_end; ++g) {
        const int index = static_cast<int>(shaped.glyphs[g].glyph.glyph.value) - 1;
        got_levels[static_cast<std::size_t>(index)] = segment.level;
        if (item.levels[static_cast<std::size_t>(index)] != kNoLevel)
          order.push_back(index);
      }
    }
    ++(groups ? counts.built_groups : counts.built_runs);
    if (order == item.order)
      ++counts.order_matched;
    else
      report(counts, groups ? "visual order differs (groups)" : "visual order differs (runs)", item,
             paragraph);
    bool same_levels = true;
    for (std::size_t i = 0; i < item.levels.size(); ++i)
      if (item.levels[i] != kNoLevel && got_levels[i] != item.levels[i])
        same_levels = false;
    if (same_levels)
      ++counts.level_matched;
    else
      report(counts, groups ? "levels after L1 differ (groups)" : "levels after L1 differ (runs)",
             item, paragraph);
  }
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::string findFile(const std::string &variable_path, const std::string &name) {
  fs::path directory = fs::path(variable_path).parent_path();
  for (int up = 0; up < 4 && !directory.empty(); ++up) {
    std::error_code error;
    for (const char *sub : {"", "auxiliary", "extracted"}) {
      const fs::path candidate = directory / sub / name;
      if (fs::is_regular_file(candidate, error))
        return candidate.string();
    }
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
    std::fprintf(stderr,
                 "%s: assertion=FAIL: the file is not for Unicode 17.0, the version of the table "
                 "of bidiResetClass (header '%s')\n",
                 test_name, header.c_str());
    return false;
  }
  return true;
}

std::vector<int> numbers(const std::string &text) {
  std::vector<int> values;
  std::istringstream stream(text);
  std::string token;
  while (stream >> token)
    values.push_back(token == "x" ? kNoLevel : std::atoi(token.c_str()));
  return values;
}

bool runBidiTest(const std::string &path, Counts &counts) {
  std::ifstream file(path);
  if (!file) {
    std::fprintf(stderr, "%s: assertion=FAIL: cannot read %s\n", test_name, path.c_str());
    return false;
  }
  const FontSet set = makeFonts();
  ShapeLimits limits = defaultShapeLimits();
  limits.max_runs = 4096;
  limits.max_glyphs = 4096;
  std::vector<int> levels;
  std::vector<int> order;
  std::string line;
  while (std::getline(file, line)) {
    if (line.empty() || line[0] == '#')
      continue;
    if (line[0] == '@') {
      if (line.rfind("@Levels:", 0) == 0)
        levels = numbers(line.substr(8));
      else if (line.rfind("@Reorder:", 0) == 0)
        order = numbers(line.substr(9));
      continue;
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
      if (found == representatives().end()) {
        std::fprintf(stderr, "%s: assertion=FAIL: unknown class '%s'\n", test_name, token.c_str());
        return false;
      }
      item.classes.push_back(token);
      item.offsets.push_back(static_cast<std::uint32_t>(item.text.size()));
      if (!encodeUtf8(found->second, item.text))
        return false;
    }
    item.levels = levels;
    item.order = order;
    const int bits = std::atoi(line.substr(semicolon + 1).c_str());
    if (item.levels.size() != item.classes.size() || bits < 1 || bits > 7) {
      std::fprintf(stderr, "%s: assertion=FAIL: the levels do not fit the line: %s\n", test_name,
                   line.c_str());
      return false;
    }
    ++counts.lines;
    if ((bits & 1) != 0)
      runCase(item, autoLevel(item.classes), set, limits, counts);
    if ((bits & 2) != 0)
      runCase(item, 0, set, limits, counts);
    if ((bits & 4) != 0)
      runCase(item, 1, set, limits, counts);
  }
  return true;
}

// DerivedBidiClass.txt: the class of every code point against bidiResetClass.
bool runClassTable(const std::string &path) {
  std::ifstream file(path);
  if (!file) {
    std::fprintf(stderr, "%s: assertion=FAIL: cannot read %s\n", test_name, path.c_str());
    return false;
  }
  std::vector<BidiResetClass> expected(0x110000, BidiResetClass::other);
  std::string line;
  std::size_t listed = 0;
  while (std::getline(file, line)) {
    const std::size_t hash = line.find('#');
    if (hash != std::string::npos)
      line.resize(hash);
    const std::size_t semicolon = line.find(';');
    if (semicolon == std::string::npos)
      continue;
    std::istringstream range(line.substr(0, semicolon));
    std::string span;
    range >> span;
    std::istringstream cls(line.substr(semicolon + 1));
    std::string name;
    cls >> name;
    BidiResetClass value = BidiResetClass::other;
    if (name == "S" || name == "B")
      value = BidiResetClass::separator;
    else if (name == "WS" || name == "BN" || name == "LRE" || name == "RLE" || name == "LRO" ||
             name == "RLO" || name == "PDF" || name == "LRI" || name == "RLI" || name == "FSI" ||
             name == "PDI")
      value = BidiResetClass::whitespace;
    else
      continue;
    const std::size_t dots = span.find("..");
    const unsigned long first = std::strtoul(span.substr(0, dots).c_str(), nullptr, 16);
    const unsigned long last = dots == std::string::npos
                                   ? first
                                   : std::strtoul(span.substr(dots + 2).c_str(), nullptr, 16);
    if (first > last || last > 0x10FFFF)
      return false;
    for (unsigned long cp = first; cp <= last; ++cp) {
      expected[cp] = value;
      ++listed;
    }
  }
  std::size_t differing = 0;
  for (char32_t cp = 0; cp <= 0x10FFFF; ++cp) {
    if (bidiResetClass(cp) != expected[cp]) {
      if (++differing <= 10)
        std::fprintf(stderr, "%s: assertion=FAIL: bidiResetClass(U+%04X) differs from the file\n",
                     test_name, static_cast<unsigned>(cp));
    }
  }
  std::printf("%s: DerivedBidiClass.txt: %zu code points of the 13 classes listed, %zu differ\n",
              test_name, listed, differing);
  return listed > 0 && differing == 0;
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
  const std::string class_path = findFile(variable, "BidiTest.txt");
  const std::string derived_path = findFile(variable, "DerivedBidiClass.txt");
  if (class_path.empty() || derived_path.empty()) {
    std::fprintf(stderr,
                 "%s: assertion=FAIL: BidiTest.txt and DerivedBidiClass.txt were not found above "
                 "%s\n",
                 test_name, variable);
    return 1;
  }
  if (!headerMatches(class_path, "# BidiTest-17.0.") ||
      !headerMatches(derived_path, "# DerivedBidiClass-17.0."))
    return 1;
  bool ok = runClassTable(derived_path);
  Counts counts;
  ok = runBidiTest(class_path, counts) && ok;
  std::printf("%s: BidiTest.txt: lines=%zu cases=%zu (paragraph levels) built as runs=%zu and as "
              "groups=%zu; visual order matched=%zu levels after L1 matched=%zu; cases whose order "
              "is not the logical one=%zu; failures=%zu\n",
              test_name, counts.lines, counts.cases, counts.built_runs, counts.built_groups,
              counts.order_matched, counts.level_matched, counts.nontrivial, counts.failures);
  // Each case is built twice; every build must match in order and in levels, and the data must
  // contain reordering cases (so the comparison cannot pass vacuously).
  if (counts.cases == 0 || counts.failures != 0 || counts.order_matched != 2 * counts.cases ||
      counts.level_matched != 2 * counts.cases || counts.nontrivial < 1000) {
    std::fprintf(stderr, "%s: assertion=FAIL: the conformance did not hold\n", test_name);
    return 1;
  }
  if (!ok)
    return 1;
  std::printf("%s: conformance=PASS\n", test_name);
  return 0;
}
