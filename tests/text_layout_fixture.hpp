#ifndef TERREATE_TESTS_TEXT_LAYOUT_FIXTURE_HPP
#define TERREATE_TESTS_TEXT_LAYOUT_FIXTURE_HPP

// Hand-built fonts and shaped text for the layout tests (asset.text_layout and
// integration.asset_graphics.placed_layout). No font file: every advance is a number written
// here, chosen so that at 10 pixels per em every pixel value is exact in binary floating point.
//
//   font 1: 1000 units per em, ascender 800, descender -200, line gap 100
//           -> at em 10: ascent 8, descent 2, gap 1, line height 11; a letter is 500 units (5 px),
//              a space 250 (2.5 px), a line terminator 600 (6 px: it has a visible advance on
//              purpose, so a test sees whether a hanging terminator is left out of a width).
//   font 2: 2048 units per em, ascender 1024, descender -512, line gap 0
//           -> at em 10: ascent 5, descent 2.5, gap 0, line height 7.5; a letter is 1024 units
//              (5 px), a space 512 (2.5 px), a line terminator 1228 (about 6 px).

#include <terreate/asset/font.hpp>
#include <terreate/asset/text_shape.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace text_layout_fixture {
namespace asset = terreate::asset;

struct FaceSpec {
  std::uint32_t id;
  std::uint16_t units;
  std::int32_t ascender;
  std::int32_t descender;
  std::int32_t gap;
};

inline asset::FontFace makeFace(const FaceSpec &spec) {
  asset::FontFace face;
  face.id = asset::FontId{spec.id};
  face.units = asset::FontUnits{spec.units};
  face.metrics.ascender = spec.ascender;
  face.metrics.descender = spec.descender;
  face.metrics.line_gap = spec.gap;
  face.glyph_count = 256;
  return face;
}

inline asset::FontSet makeSet() {
  asset::FontSet set;
  set.faces.push_back(makeFace({1, 1000, 800, -200, 100}));
  set.faces.push_back(makeFace({2, 2048, 1024, -512, 0}));
  return set;
}

// One run of ASCII text: one glyph per byte, the cluster the byte offset. A right to left part
// lists its glyphs in reverse (visual) order.
struct Part {
  std::uint32_t font = 1;
  std::string text{};
  bool rtl = false;
};

inline std::int32_t letterAdvance(std::uint32_t font) { return font == 1 ? 500 : 1024; }
inline std::int32_t spaceAdvance(std::uint32_t font) { return font == 1 ? 250 : 512; }
inline std::int32_t terminatorAdvance(std::uint32_t font) { return font == 1 ? 600 : 1228; }

struct GlyphSpec {
  std::uint32_t font;
  char c;
  std::uint32_t cluster;
};

inline asset::ShapedGlyph makeGlyph(const GlyphSpec &spec) {
  asset::ShapedGlyph glyph;
  glyph.glyph = {asset::FontId{spec.font}, asset::GlyphId{static_cast<std::uint32_t>(spec.c)}};
  if (spec.c == ' ')
    glyph.x_advance = spaceAdvance(spec.font);
  else if (spec.c == '\n' || spec.c == '\r')
    glyph.x_advance = terminatorAdvance(spec.font);
  else
    glyph.x_advance = letterAdvance(spec.font);
  glyph.cluster = spec.cluster;
  return glyph;
}

inline asset::ShapeResult build(const std::vector<Part> &parts) {
  asset::ShapeResult result;
  std::uint32_t text_offset = 0;
  for (const Part &part : parts) {
    asset::ShapedRun run;
    run.font = asset::FontId{part.font};
    run.units = asset::FontUnits{part.font == 1 ? std::uint16_t{1000} : std::uint16_t{2048}};
    run.direction = part.rtl ? asset::Direction::rtl : asset::Direction::ltr;
    run.script = asset::kScriptLatn;
    run.bidi_level = part.rtl ? 1 : 0;
    run.text_begin = text_offset;
    run.text_end = text_offset + static_cast<std::uint32_t>(part.text.size());
    run.glyph_begin = static_cast<std::uint32_t>(result.glyphs.size());
    for (std::size_t i = 0; i < part.text.size(); ++i) {
      const std::size_t at = part.rtl ? part.text.size() - 1 - i : i;
      result.glyphs.push_back(
          makeGlyph({part.font, part.text[at], text_offset + static_cast<std::uint32_t>(at)}));
    }
    run.glyph_end = static_cast<std::uint32_t>(result.glyphs.size());
    text_offset = run.text_end;
    result.runs.push_back(run);
  }
  return result;
}

inline asset::ShapeResult build(std::string_view text) {
  return build({Part{1, std::string(text), false}});
}

// FNV-1a over raw bytes, the hash of the golden tests.
class Fnv1a {
public:
  void add(const void *data, std::size_t size) {
    const auto *bytes = static_cast<const unsigned char *>(data);
    for (std::size_t i = 0; i < size; ++i) {
      hash_ ^= bytes[i];
      hash_ *= 0x100000001b3ULL;
    }
  }
  template <typename T> void addValue(const T &value) { add(&value, sizeof value); }
  [[nodiscard]] std::uint64_t value() const { return hash_; }

private:
  std::uint64_t hash_ = 0xcbf29ce484222325ULL;
};

// A fixed-seed linear congruential generator (Knuth's MMIX constants); the same numbers on every
// platform.
class Lcg {
public:
  explicit Lcg(std::uint64_t seed) : state_(seed) {}
  std::uint32_t next() {
    state_ = (state_ * 6364136223846793005ULL) + 1442695040888963407ULL;
    return static_cast<std::uint32_t>(state_ >> 33U);
  }
  // A value in [0, bound).
  std::uint32_t below(std::uint32_t bound) { return next() % bound; }

private:
  std::uint64_t state_;
};

// A random text of ASCII letters, spaces, hyphens and terminators in one to three runs; some
// pairs of letters are one cluster (a ligature).
struct Sample {
  asset::ShapeResult shaped;
  std::string text;
};

inline Sample randomSample(Lcg &rng) {
  static const std::array<char, 12> alphabet{'a', 'b', 'c', 'd', 'e',  ' ',
                                             ' ', 'f', '-', 'g', '\n', 'h'};
  const std::uint32_t length = 1 + rng.below(40);
  std::string text;
  for (std::uint32_t i = 0; i < length; ++i)
    text.push_back(alphabet[rng.below(static_cast<std::uint32_t>(alphabet.size()))]);
  const std::uint32_t run_count = 1 + rng.below(3);
  std::vector<Part> parts;
  std::size_t begin = 0;
  for (std::uint32_t r = 0; r < run_count && begin < text.size(); ++r) {
    const bool last = r + 1 == run_count;
    const std::size_t take =
        last ? text.size() - begin : std::min<std::size_t>(text.size() - begin, 1 + rng.below(15));
    parts.push_back({1 + rng.below(2), text.substr(begin, take), false});
    begin += take;
  }
  Sample sample{build(parts), text};
  // Merge some neighbouring glyphs of one run into one cluster (one glyph, summed advance).
  asset::ShapeResult merged;
  merged.runs = sample.shaped.runs;
  std::uint32_t removed = 0;
  for (asset::ShapedRun &run : merged.runs) {
    const std::uint32_t first = run.glyph_begin;
    const std::uint32_t last_glyph = run.glyph_end;
    run.glyph_begin -= removed;
    for (std::uint32_t g = first; g < last_glyph; ++g) {
      asset::ShapedGlyph glyph = sample.shaped.glyphs[g];
      if (g + 1 < last_glyph && rng.below(6) == 0 && glyph.x_advance < 1500) {
        glyph.x_advance += sample.shaped.glyphs[g + 1].x_advance;
        ++g;
        ++removed;
      }
      merged.glyphs.push_back(glyph);
    }
    run.glyph_end = last_glyph - removed;
  }
  sample.shaped = merged;
  return sample;
}

} // namespace text_layout_fixture

#endif // TERREATE_TESTS_TEXT_LAYOUT_FIXTURE_HPP
