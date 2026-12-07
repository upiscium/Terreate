#ifndef TERREATE_TESTS_FONT_FIXTURE_BUILDER_HPP
#define TERREATE_TESTS_FONT_FIXTURE_BUILDER_HPP

// Builds a minimal, valid, deterministic TrueType font (and a TrueType Collection) in memory.
// Std-only: no FreeType dependency. No time, no randomness (head.created/modified are 0).
//
// Required tables (verified with FreeType 2.14.3)
//   Probe: FT_New_Memory_Face, then FT_Load_Glyph(NO_BITMAP|NO_HINTING) + FT_Render_Glyph at 16 px.
//   Drop one table at a time from the full font:
//     head, hhea, hmtx, loca : FT_New_Memory_Face FAILS (head err 2, hhea 143, loca 144, hmtx 147).
//     maxp   : open succeeds but num_glyphs == 0 and FT_Load_Glyph fails (err 6). Mandatory in
//     practice. glyf   : open succeeds, glyphs load but are empty (0x0 bitmap). Mandatory for
//     outlines. cmap   : open succeeds, no charmap (FT_Get_Char_Index -> 0); glyph ids still
//     load/render. name   : open succeeds, family_name/style_name/PostScript name are all NULL.
//     post   : open succeeds, names unaffected, underline_position/thickness become 0.
//     OS/2   : open succeeds, glyphs load/render, names unaffected.
//   So: mandatory for open = head, hhea, hmtx, loca (+ maxp/glyf for any usable glyph);
//   optional = cmap (no lookups), name (no names), post (no underline), OS/2.
// Reported for this fixture (and both TTC faces; only family/ps differ):
//   units_per_EM 1024, ascender 880, descender -240, height 1210, underline_position -125
//   (FreeType: post -100 minus thickness/2), underline_thickness 50, num_glyphs 7, num_faces 1
//   (2 for the TTC), face_flags 0x819, style "Regular".
//   Rendering at 16 px/em, NO_HINTING: 'A' 8x12 left=2 top=12; 'B' 9x11 left=1 top=11;
//   'C' 10x12 left=2 top=12; 'D' 10x12 left=2 top=12; 'E' 8x12 left=4 top=13; advance 1024 -> 16
//   px, space advance 512 -> 8 px with zero contours. OS/2 sCapHeight 700, sxHeight 500 are read.
//
// Font layout
//   unitsPerEm 1024, hhea ascender 880 / descender -240 / lineGap 90 (FreeType face->height is
//   ascender - descender + lineGap = 1210 font units).
//   Glyph id : code point : outline (font units, y up, TrueType winding: outer clockwise)
//     0 .notdef : -      : outer box x128..896 y0..768 plus inner counter x192..832 y64..704 (2
//     contours) 1 ' '     : U+0020 : empty (zero-length loca entry), advance 512 2 'A'     : U+0041
//     : rectangle x128..640 y0..768 (pixel aligned at 16 px/em: 8x12 px) 3 'B'     : U+0042 :
//     rectangle x100..613 y0..700 (not pixel aligned) 4 'C'     : U+0043 : triangle (128,0)
//     (128,768) (768,0) 5 'D'     : U+0044 : one contour with on/off-curve quadratic points (see
//     d_contour) 6 'E'     : U+0045 : composite of glyph 2 ('A') translated by (128, 64)
//   Every advance is 1024 except the space (512). lsb == xMin of the glyph (0 for the space).
//   All off-curve points of 'D' lie such that the curve extrema coincide with on-curve points, so
//   the control-point bbox equals the true bbox.
//
// ---- The OpenType/CFF font (buildCff, #534)
// --------------------------------------------------------- A second font, 'OTTO', nine glyphs with
// cubic outlines (see namespace cff for the geometry). Tables: head, hhea, maxp (version 0.5),
// hmtx, cmap (format 4), name, post (format 3), OS/2 (version 4) and 'CFF ' = Header, Name INDEX,
// Top DICT INDEX (Notice, FontBBox, charset, CharStrings, Private), String INDEX, Global Subr INDEX
// (empty), charset (format 0), CharStrings INDEX, Private DICT (defaultWidthX, nominalWidthX). Type
// 2 operators used: hstem, vstem, rmoveto, hmoveto, vmoveto, rlineto, hlineto, rrcurveto,
// endchar; numbers in all four encodings
// (-107..107, 108..1131, -1131..-108, 16-bit). No hintmask, no subroutine, no flex, no
// hhcurveto/vvcurveto.
// What FreeType's CFF driver REQUIRES (probe as for TrueType: FT_New_Memory_Face, FT_Load_Glyph
// with NO_SCALE|NO_HINTING, one table or CFF piece dropped at a time; FreeType 2.14.3):
//   Mandatory: hhea (open fails, error 143), hmtx (147), 'CFF ' (142, Table_Missing). Inside the
//   CFF table: the Top DICT's CharStrings offset. TrueType tables under the 'OTTO' signature fail
//   (142, no 'CFF '), and a CFF table under the 0x00010000 signature fails (error 2).
//   NOT required: head (!), maxp, cmap, name, post, OS/2, the Top DICT's charset and Private, any
//   hstem / vstem. What each missing piece changes:
//     head  : the face still opens, as a bare CFF: units_per_EM 1000 (no FontMatrix), ascender 768
//             and descender 0 (the CFF FontBBox), the family from the CFF Name INDEX, no PostScript
//             name. An OTF without head is not a font anyone should ship.
//     maxp  : the glyph count is the CharStrings INDEX count.
//     cmap  : FreeType builds a Unicode character map from the charset's glyph names (space,
//             A..G here, and U+00A0 for the glyph named `space`); a TrueType font without cmap has
//             no map. Without both cmap and charset (ISOAdobe: glyph i is SID i) A is not mapped.
//     name  : no family, style or PostScript name (the Name INDEX is not used for an sfnt OTF).
//     post  : underline position and thickness 0. OS/2: no cap height or x height.
//     charset operator absent: the predefined ISOAdobe charset. Private absent: no default or
//             nominal width; the advances come from hmtx, so nothing observable changes.
//   Not probed: the four INDEXes after the header are read in sequence, so none can be left out.
// Reported for this fixture: units_per_EM 1024, ascender 880, descender -240, height 1210,
//   underline_position -125 (post -100 minus thickness/2), underline_thickness 50, num_glyphs 9,
//   num_faces 1, face_flags 0x219 (scalable, sfnt, horizontal, glyph names; no HINTER flag, which
//   the TrueType face has: 0x819), FT_Get_Font_Format "CFF", two character maps (the cmap and an
//   Adobe custom one). Every FreeType outline of the CFF font has FT_OUTLINE_REVERSE_FILL and
//   HIGH_PRECISION (flags 0x104); the TrueType outlines have none.
//   Glyph points: all points of a contour are on-curve or cubic controls; a contour that ends at
//   its start (the oval 'G') loses the repeated point: 12 FreeType points for 13 contract points.
// FreeType 2.14.3 against 2.13.3 (Debian 13): no difference found; the CFF bitmaps (hashes logged
// by the test) and every assertion are the same on both. The probes above were run on 2.14.3 and
// are asserted by the tests on both releases.
//
// Checksums: every table checksum is the sum of its big-endian uint32 words (zero padded);
// head.checkSumAdjustment = 0xB1B0AFBA - checksum(whole file) computed with the adjustment
// field set to 0 (head's directory checksum is also computed with it set to 0).
// buildCollection(): the adjustment of the single shared head is computed over the WHOLE ttc
// file with the same rule. FreeType does not verify it; the TrueType spec has no per-face rule.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace terreate::tests::fontfixture {

using Bytes = std::vector<std::uint8_t>;

// Read-only std::byte view of a built font (valid while `bytes` lives).
[[nodiscard]] inline std::span<const std::byte> view(const Bytes &bytes) noexcept {
  return std::as_bytes(std::span<const std::uint8_t>(bytes));
}

// ---- Metrics and names ----------------------------------------------------------------------
inline constexpr std::uint16_t units_per_em = 1024;
inline constexpr std::int16_t ascender = 880;
inline constexpr std::int16_t descender = -240;
inline constexpr std::int16_t line_gap = 90;
inline constexpr std::int16_t line_height = ascender - descender + line_gap; // 1210
inline constexpr std::int16_t cap_height = 700;
inline constexpr std::int16_t x_height = 500;
inline constexpr std::int16_t underline_position = -100;
inline constexpr std::int16_t underline_thickness = 50;

inline constexpr std::string_view family_name = "Terreate Fixture";
inline constexpr std::string_view style_name = "Regular";
inline constexpr std::string_view full_name = "Terreate Fixture Regular";
inline constexpr std::string_view postscript_name = "TerreateFixture-Regular";
// Second face of buildCollection().
inline constexpr std::string_view family_name_two = "Terreate Fixture Two";
inline constexpr std::string_view full_name_two = "Terreate Fixture Two Regular";
inline constexpr std::string_view postscript_name_two = "TerreateFixtureTwo-Regular";

// ---- Glyph ids, code points, advances ---------------------------------------------------------
inline constexpr std::uint16_t glyph_count = 7;
inline constexpr std::uint16_t glyph_notdef = 0;
inline constexpr std::uint16_t glyph_space = 1;
inline constexpr std::uint16_t glyph_a = 2;
inline constexpr std::uint16_t glyph_b = 3;
inline constexpr std::uint16_t glyph_c = 4;
inline constexpr std::uint16_t glyph_d = 5;
inline constexpr std::uint16_t glyph_e = 6;

inline constexpr std::uint32_t codepoint_space = 0x20;
inline constexpr std::uint32_t codepoint_a = 0x41;
inline constexpr std::uint32_t codepoint_b = 0x42;
inline constexpr std::uint32_t codepoint_c = 0x43;
inline constexpr std::uint32_t codepoint_d = 0x44;
inline constexpr std::uint32_t codepoint_e = 0x45;

inline constexpr std::uint16_t advance_letter = 1024;
inline constexpr std::uint16_t advance_space = 512;
inline constexpr std::uint16_t advance_notdef = 1024;
inline constexpr std::array<std::uint16_t, glyph_count> glyph_advance_widths{
    advance_notdef, advance_space,  advance_letter, advance_letter,
    advance_letter, advance_letter, advance_letter};

// ---- Geometry ---------------------------------------------------------------------------------
struct Point {
  std::int16_t x;
  std::int16_t y;
  bool on_curve;
};

// .notdef
inline constexpr std::int16_t notdef_outer_x_min = 128;
inline constexpr std::int16_t notdef_outer_x_max = 896;
inline constexpr std::int16_t notdef_outer_y_min = 0;
inline constexpr std::int16_t notdef_outer_y_max = 768;
inline constexpr std::int16_t notdef_inner_x_min = 192;
inline constexpr std::int16_t notdef_inner_x_max = 832;
inline constexpr std::int16_t notdef_inner_y_min = 64;
inline constexpr std::int16_t notdef_inner_y_max = 704;
inline constexpr std::array<Point, 4> notdef_outer{
    {{notdef_outer_x_min, notdef_outer_y_min, true},
     {notdef_outer_x_min, notdef_outer_y_max, true},
     {notdef_outer_x_max, notdef_outer_y_max, true},
     {notdef_outer_x_max, notdef_outer_y_min, true}}};
// Counter-clockwise (hole).
inline constexpr std::array<Point, 4> notdef_inner{
    {{notdef_inner_x_min, notdef_inner_y_min, true},
     {notdef_inner_x_max, notdef_inner_y_min, true},
     {notdef_inner_x_max, notdef_inner_y_max, true},
     {notdef_inner_x_min, notdef_inner_y_max, true}}};

// 'A': pixel aligned at 16 px/em (64 units = 1 px)
inline constexpr std::int16_t a_x_min = 128;
inline constexpr std::int16_t a_x_max = 640;
inline constexpr std::int16_t a_y_min = 0;
inline constexpr std::int16_t a_y_max = 768;
inline constexpr std::array<Point, 4> a_contour{{{a_x_min, a_y_min, true},
                                                 {a_x_min, a_y_max, true},
                                                 {a_x_max, a_y_max, true},
                                                 {a_x_max, a_y_min, true}}};

// 'B': not pixel aligned
inline constexpr std::int16_t b_x_min = 100;
inline constexpr std::int16_t b_x_max = 613;
inline constexpr std::int16_t b_y_min = 0;
inline constexpr std::int16_t b_y_max = 700;
inline constexpr std::array<Point, 4> b_contour{{{b_x_min, b_y_min, true},
                                                 {b_x_min, b_y_max, true},
                                                 {b_x_max, b_y_max, true},
                                                 {b_x_max, b_y_min, true}}};

// 'C': right triangle with a diagonal hypotenuse
inline constexpr std::int16_t c_x_min = 128;
inline constexpr std::int16_t c_x_max = 768;
inline constexpr std::int16_t c_y_min = 0;
inline constexpr std::int16_t c_y_max = 768;
inline constexpr std::array<Point, 3> c_contour{
    {{c_x_min, c_y_min, true}, {c_x_min, c_y_max, true}, {c_x_max, c_y_min, true}}};

// 'D': straight left/top/bottom edges and a rounded right side made of two quadratic segments.
//   (128,0) -> (128,768) -> (512,768) -ctrl(768,768)-> (768,384) -ctrl(768,0)-> (512,0) -> close
inline constexpr std::int16_t d_x_min = 128;
inline constexpr std::int16_t d_x_max = 768;
inline constexpr std::int16_t d_y_min = 0;
inline constexpr std::int16_t d_y_max = 768;
inline constexpr std::array<Point, 7> d_contour{{{128, 0, true},
                                                 {128, 768, true},
                                                 {512, 768, true},
                                                 {768, 768, false},
                                                 {768, 384, true},
                                                 {768, 0, false},
                                                 {512, 0, true}}};

// 'E': composite of glyph_a translated by (e_dx, e_dy); component flags
// ARG_1_AND_2_ARE_WORDS (0x1) | ARGS_ARE_XY_VALUES (0x2), no MORE_COMPONENTS.
inline constexpr std::int16_t e_dx = 128;
inline constexpr std::int16_t e_dy = 64;
inline constexpr std::uint16_t e_component_flags = 0x0003;
inline constexpr std::int16_t e_x_min = a_x_min + e_dx; // 256
inline constexpr std::int16_t e_x_max = a_x_max + e_dx; // 768
inline constexpr std::int16_t e_y_min = a_y_min + e_dy; // 64
inline constexpr std::int16_t e_y_max = a_y_max + e_dy; // 832

// Extra outline glyphs, present only with Options::extra_outline_glyphs (glyph ids 7..9, not mapped
// by the cmap, advance 1024, lsb == xMin == 128). They exercise the contour rules of an outline
// decoder. Coordinates are font units, y up, TrueType winding.
inline constexpr std::uint16_t glyph_count_extended = 10;
inline constexpr std::uint16_t glyph_f = 7;
inline constexpr std::uint16_t glyph_g = 8;
inline constexpr std::uint16_t glyph_h = 9;
// 'F': two CONSECUTIVE off-curve points (384,768) and (640,768): the implied on-curve point is
// their midpoint (512,768). The contour starts on-curve.
inline constexpr std::array<Point, 5> f_contour{
    {{128, 0, true}, {128, 768, true}, {384, 768, false}, {640, 768, false}, {640, 0, true}}};
// 'G': the FIRST point is off-curve and the LAST is on-curve: the contour starts at the last point
// (128,384).
inline constexpr std::array<Point, 5> g_contour{
    {{128, 768, false}, {640, 768, true}, {640, 0, true}, {128, 0, true}, {128, 384, true}}};
// 'H': the first AND the last point are off-curve: the contour starts at their midpoint. The y
// values are negative and their sum is odd, so the midpoint (128, -767 / 2) shows the rounding.
inline constexpr std::array<Point, 4> h_contour{
    {{128, 0, false}, {640, 0, true}, {640, -768, true}, {128, -767, false}}};

// Left side bearings (== xMin; 0 for the empty space glyph).
inline constexpr std::array<std::int16_t, glyph_count> glyph_left_side_bearings{
    notdef_outer_x_min, 0, a_x_min, b_x_min, c_x_min, d_x_min, e_x_min};

// Font bbox (head).
inline constexpr std::int16_t font_x_min = b_x_min; // 100
inline constexpr std::int16_t font_y_min = 0;
inline constexpr std::int16_t font_x_max = notdef_outer_x_max; // 896
inline constexpr std::int16_t font_y_max = e_y_max;            // 832

// ---- Options ----------------------------------------------------------------------------------
inline constexpr std::uint16_t head_flags_default =
    0x0003; // bit 0 (baseline y=0), bit 1 (lsb at x=0)
inline constexpr std::uint16_t head_flags_integer_ppem = 0x000B; // + bit 3 (force ppem to integer)

struct Options {
  std::uint16_t head_flags = head_flags_default;
  bool long_loca = false; // false: short loca (offset/2, indexToLocFormat 0)
  // Append the glyphs 'F', 'G' and 'H' (ids 7..9, glyph_count_extended glyphs in all). Off by
  // default, so the standard font keeps its 7 glyphs. hhea's extents ignore them.
  bool extra_outline_glyphs = false;
  // Four-character tags to leave out, e.g. {"name", "post", "OS/2"}. Omitted tables are
  // absent from the directory (numTables shrinks). Ignored tags are simply not matched.
  std::vector<std::string_view> omit_tables{};
};

// ---- Checksums and parsing (test helpers) ------------------------------------------------------
inline constexpr std::uint32_t checksum_adjustment_magic = 0xB1B0AFBAU;

// Sum of big-endian uint32 words, final partial word zero padded, modulo 2^32.
[[nodiscard]] inline std::uint32_t checksum(std::span<const std::uint8_t> data) noexcept {
  std::uint32_t sum = 0;
  std::size_t i = 0;
  for (; i + 4 <= data.size(); i += 4) {
    sum += (static_cast<std::uint32_t>(data[i]) << 24U) |
           (static_cast<std::uint32_t>(data[i + 1]) << 16U) |
           (static_cast<std::uint32_t>(data[i + 2]) << 8U) |
           static_cast<std::uint32_t>(data[i + 3]);
  }
  if (i < data.size()) {
    std::uint32_t word = 0;
    for (std::size_t k = 0; k < 4; ++k) {
      word <<= 8U;
      if (i + k < data.size()) {
        word |= data[i + k];
      }
    }
    sum += word;
  }
  return sum;
}

struct TableRecord {
  std::string tag;
  std::uint32_t checksum;
  std::uint32_t offset;
  std::uint32_t length;
};

namespace detail {

[[nodiscard]] inline std::uint32_t readU32(std::span<const std::uint8_t> b,
                                           std::size_t at) noexcept {
  return (static_cast<std::uint32_t>(b[at]) << 24U) |
         (static_cast<std::uint32_t>(b[at + 1]) << 16U) |
         (static_cast<std::uint32_t>(b[at + 2]) << 8U) | static_cast<std::uint32_t>(b[at + 3]);
}

[[nodiscard]] inline std::uint32_t readU16(std::span<const std::uint8_t> b,
                                           std::size_t at) noexcept {
  return (static_cast<std::uint32_t>(b[at]) << 8U) | static_cast<std::uint32_t>(b[at + 1]);
}

inline void put8(Bytes &out, std::uint32_t v) {
  out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
}
inline void put16(Bytes &out, std::uint32_t v) {
  put8(out, v >> 8U);
  put8(out, v);
}
inline void put16s(Bytes &out, int v) {
  put16(out, static_cast<std::uint32_t>(static_cast<std::uint16_t>(v)));
}
inline void put32(Bytes &out, std::uint32_t v) {
  put16(out, v >> 16U);
  put16(out, v);
}
inline void putTag(Bytes &out, std::string_view tag) {
  for (const char c : tag) {
    put8(out, static_cast<std::uint8_t>(c));
  }
}
inline void padTo4(Bytes &out) {
  while (out.size() % 4 != 0) {
    out.push_back(0);
  }
}

[[nodiscard]] inline std::size_t padded4(std::size_t n) noexcept {
  return (n + 3U) & ~std::size_t{3};
}

struct Table {
  std::string tag;
  Bytes data;
};

struct DirEntry {
  std::string tag;
  std::uint32_t checksum;
  std::uint32_t offset;
  std::uint32_t length;
};

[[nodiscard]] inline bool isOmitted(const Options &options, std::string_view tag) {
  return std::ranges::find(options.omit_tables, tag) != options.omit_tables.end();
}

// ---- glyf ---------------------------------------------------------------------------------------
[[nodiscard]] inline Bytes encodeSimpleGlyph(const std::vector<std::vector<Point>> &contours) {
  int x_min = 32767;
  int y_min = 32767;
  int x_max = -32768;
  int y_max = -32768;
  for (const auto &contour : contours) {
    for (const Point &p : contour) {
      x_min = std::min<int>(x_min, p.x);
      y_min = std::min<int>(y_min, p.y);
      x_max = std::max<int>(x_max, p.x);
      y_max = std::max<int>(y_max, p.y);
    }
  }
  Bytes out;
  put16s(out, static_cast<int>(contours.size()));
  put16s(out, x_min);
  put16s(out, y_min);
  put16s(out, x_max);
  put16s(out, y_max);
  std::uint32_t end = 0;
  for (const auto &contour : contours) {
    end += static_cast<std::uint32_t>(contour.size());
    put16(out, end - 1U);
  }
  put16(out, 0); // instructionLength

  Bytes flags;
  Bytes xs;
  Bytes ys;
  int prev_x = 0;
  int prev_y = 0;
  for (const auto &contour : contours) {
    for (const Point &p : contour) {
      std::uint32_t flag = p.on_curve ? 0x01U : 0x00U;
      const int dx = p.x - prev_x;
      const int dy = p.y - prev_y;
      if (dx == 0) {
        flag |= 0x10U; // x same
      } else if (dx >= -255 && dx <= 255) {
        flag |= 0x02U; // x short
        if (dx > 0) {
          flag |= 0x10U; // positive
        }
        put8(xs, static_cast<std::uint32_t>(dx < 0 ? -dx : dx));
      } else {
        put16s(xs, dx);
      }
      if (dy == 0) {
        flag |= 0x20U;
      } else if (dy >= -255 && dy <= 255) {
        flag |= 0x04U;
        if (dy > 0) {
          flag |= 0x20U;
        }
        put8(ys, static_cast<std::uint32_t>(dy < 0 ? -dy : dy));
      } else {
        put16s(ys, dy);
      }
      put8(flags, flag);
      prev_x = p.x;
      prev_y = p.y;
    }
  }
  out.insert(out.end(), flags.begin(), flags.end());
  out.insert(out.end(), xs.begin(), xs.end());
  out.insert(out.end(), ys.begin(), ys.end());
  padTo4(out);
  return out;
}

[[nodiscard]] inline std::vector<Point> toVector(std::span<const Point> points) {
  return {points.begin(), points.end()};
}

[[nodiscard]] inline Bytes encodeCompositeE() {
  Bytes out;
  put16s(out, -1);
  put16s(out, e_x_min);
  put16s(out, e_y_min);
  put16s(out, e_x_max);
  put16s(out, e_y_max);
  put16(out, e_component_flags);
  put16(out, glyph_a);
  put16s(out, e_dx);
  put16s(out, e_dy);
  padTo4(out);
  return out;
}

[[nodiscard]] inline std::size_t glyphCountOf(const Options &options) noexcept {
  return options.extra_outline_glyphs ? glyph_count_extended : glyph_count;
}

[[nodiscard]] inline std::vector<Bytes> buildGlyphs(const Options &options) {
  std::vector<Bytes> glyphs;
  glyphs.push_back(encodeSimpleGlyph({toVector(notdef_outer), toVector(notdef_inner)}));
  glyphs.emplace_back(); // space: no outline
  glyphs.push_back(encodeSimpleGlyph({toVector(a_contour)}));
  glyphs.push_back(encodeSimpleGlyph({toVector(b_contour)}));
  glyphs.push_back(encodeSimpleGlyph({toVector(c_contour)}));
  glyphs.push_back(encodeSimpleGlyph({toVector(d_contour)}));
  glyphs.push_back(encodeCompositeE());
  if (options.extra_outline_glyphs) {
    glyphs.push_back(encodeSimpleGlyph({toVector(f_contour)}));
    glyphs.push_back(encodeSimpleGlyph({toVector(g_contour)}));
    glyphs.push_back(encodeSimpleGlyph({toVector(h_contour)}));
  }
  return glyphs;
}

// ---- individual tables ------------------------------------------------------------------------
// The head table; the font box and the loca format differ between the TrueType and the CFF font.
struct HeadParams {
  std::uint16_t flags;
  bool long_loca;
  std::array<std::int16_t, 4> box; // xMin, yMin, xMax, yMax
};

[[nodiscard]] inline Bytes buildHeadOf(const HeadParams &params) {
  Bytes t;
  put32(t, 0x00010000U); // version
  put32(t, 0x00010000U); // fontRevision 1.0
  put32(t, 0);           // checkSumAdjustment (patched later)
  put32(t, 0x5F0F3CF5U); // magicNumber
  put16(t, params.flags);
  put16(t, units_per_em);
  put32(t, 0); // created (high)
  put32(t, 0); // created (low)
  put32(t, 0); // modified (high)
  put32(t, 0); // modified (low)
  for (const std::int16_t value : params.box) {
    put16s(t, value);
  }
  put16(t, 0);  // macStyle
  put16(t, 8);  // lowestRecPPEM
  put16s(t, 2); // fontDirectionHint
  put16(t, params.long_loca ? 1U : 0U);
  put16(t, 0); // glyphDataFormat
  return t;
}

[[nodiscard]] inline Bytes buildHead(const Options &options) {
  return buildHeadOf(
      {options.head_flags, options.long_loca, {font_x_min, font_y_min, font_x_max, font_y_max}});
}

[[nodiscard]] inline Bytes buildHhea(const Options &options) {
  int min_lsb = 32767;
  int min_rsb = 32767;
  int x_max_extent = -32768;
  // Glyph extents (xMin, xMax) per glyph, excluding the empty space.
  const std::array<std::array<int, 2>, glyph_count> extents{
      {{notdef_outer_x_min, notdef_outer_x_max},
       {0, 0},
       {a_x_min, a_x_max},
       {b_x_min, b_x_max},
       {c_x_min, c_x_max},
       {d_x_min, d_x_max},
       {e_x_min, e_x_max}}};
  for (std::size_t i = 0; i < glyph_count; ++i) {
    if (i == glyph_space) {
      continue;
    }
    min_lsb = std::min(min_lsb, extents[i][0]);
    min_rsb = std::min(min_rsb, static_cast<int>(glyph_advance_widths[i]) - extents[i][1]);
    x_max_extent = std::max(x_max_extent, extents[i][1]);
  }
  Bytes t;
  put32(t, 0x00010000U);
  put16s(t, ascender);
  put16s(t, descender);
  put16s(t, line_gap);
  put16(t, advance_letter); // advanceWidthMax
  put16s(t, min_lsb);
  put16s(t, min_rsb);
  put16s(t, x_max_extent);
  put16s(t, 1); // caretSlopeRise
  put16s(t, 0); // caretSlopeRun
  put16s(t, 0); // caretOffset
  for (int i = 0; i < 4; ++i) {
    put16s(t, 0); // reserved
  }
  put16s(t, 0);                                                // metricDataFormat
  put16(t, static_cast<std::uint32_t>(glyphCountOf(options))); // numberOfHMetrics
  return t;
}

[[nodiscard]] inline Bytes buildMaxp(const Options &options) {
  Bytes t;
  put32(t, 0x00010000U);
  put16(t, static_cast<std::uint32_t>(glyphCountOf(options)));
  put16(t, static_cast<std::uint32_t>(d_contour.size())); // maxPoints (largest simple glyph)
  put16(t, 2);                                            // maxContours
  put16(t, 4);                                            // maxCompositePoints
  put16(t, 1);                                            // maxCompositeContours
  put16(t, 1);                                            // maxZones
  put16(t, 0);                                            // maxTwilightPoints
  put16(t, 0);                                            // maxStorage
  put16(t, 0);                                            // maxFunctionDefs
  put16(t, 0);                                            // maxInstructionDefs
  put16(t, 0);                                            // maxStackElements
  put16(t, 0);                                            // maxSizeOfInstructions
  put16(t, 1);                                            // maxComponentElements
  put16(t, 1);                                            // maxComponentDepth
  return t;
}

[[nodiscard]] inline Bytes buildHmtx(const Options &options) {
  Bytes t;
  for (std::size_t i = 0; i < glyph_count; ++i) {
    put16(t, glyph_advance_widths[i]);
    put16s(t, glyph_left_side_bearings[i]);
  }
  for (std::size_t i = glyph_count; i < glyphCountOf(options); ++i) {
    put16(t, advance_letter);
    put16s(t, 128); // xMin of the extra glyphs
  }
  return t;
}

// Format 4, platform 3 / encoding 1: U+0020 -> 1, U+0041..`last_codepoint` -> 2.. (three segments).
[[nodiscard]] inline Bytes buildCmap(std::uint32_t last_codepoint = codepoint_e) {
  Bytes t;
  put16(t, 0);  // version
  put16(t, 1);  // numTables
  put16(t, 3);  // platformID
  put16(t, 1);  // encodingID
  put32(t, 12); // subtable offset
  constexpr std::uint32_t seg_count = 3;
  put16(t, 4);                  // format
  put16(t, 14 + 8 * seg_count); // length
  put16(t, 0);                  // language
  put16(t, seg_count * 2);      // segCountX2
  put16(t, 4);                  // searchRange = 2 * 2^floor(log2(3))
  put16(t, 1);                  // entrySelector
  put16(t, 2);                  // rangeShift = segCountX2 - searchRange
  put16(t, codepoint_space);    // endCode
  put16(t, last_codepoint);
  put16(t, 0xFFFFU);
  put16(t, 0);               // reservedPad
  put16(t, codepoint_space); // startCode
  put16(t, codepoint_a);
  put16(t, 0xFFFFU);
  put16(t, glyph_space - codepoint_space); // idDelta (mod 65536)
  put16(t, glyph_a - codepoint_a);
  put16(t, 1);
  put16(t, 0); // idRangeOffset
  put16(t, 0);
  put16(t, 0);
  return t;
}

[[nodiscard]] inline Bytes buildLoca(const std::vector<Bytes> &glyphs, bool long_format) {
  Bytes t;
  std::uint32_t offset = 0;
  for (std::size_t i = 0; i <= glyphs.size(); ++i) {
    if (long_format) {
      put32(t, offset);
    } else {
      put16(t, offset / 2U);
    }
    if (i < glyphs.size()) {
      offset += static_cast<std::uint32_t>(glyphs[i].size());
    }
  }
  return t;
}

[[nodiscard]] inline Bytes buildGlyf(const std::vector<Bytes> &glyphs) {
  Bytes t;
  for (const Bytes &g : glyphs) {
    t.insert(t.end(), g.begin(), g.end());
  }
  return t;
}

inline void putUtf16be(Bytes &out, std::string_view s) {
  for (const char c : s) {
    put16(out, static_cast<std::uint8_t>(c)); // ASCII only
  }
}

[[nodiscard]] inline Table buildName(std::string_view family, std::string_view full,
                                     std::string_view ps) {
  struct Str {
    std::uint32_t id;
    std::string_view text;
  };
  const std::array<Str, 4> strings{{{1, family}, {2, style_name}, {4, full}, {6, ps}}};
  struct Record {
    std::uint32_t platform;
    std::uint32_t encoding;
    std::uint32_t language;
    std::uint32_t id;
    std::uint32_t offset;
    std::uint32_t length;
  };
  std::vector<Record> records;
  Bytes storage;
  // Sorted by platform, encoding, language, name id.
  for (const Str &s : strings) { // Macintosh, Roman, English
    records.push_back({1, 0, 0, s.id, static_cast<std::uint32_t>(storage.size()),
                       static_cast<std::uint32_t>(s.text.size())});
    putTag(storage, s.text);
  }
  for (const Str &s : strings) { // Windows, Unicode BMP, en-US
    records.push_back({3, 1, 0x409, s.id, static_cast<std::uint32_t>(storage.size()),
                       static_cast<std::uint32_t>(s.text.size() * 2)});
    putUtf16be(storage, s.text);
  }
  Table table{"name", {}};
  Bytes &t = table.data;
  put16(t, 0); // format
  put16(t, static_cast<std::uint32_t>(records.size()));
  put16(t, static_cast<std::uint32_t>(6 + 12 * records.size())); // stringOffset
  for (const Record &r : records) {
    put16(t, r.platform);
    put16(t, r.encoding);
    put16(t, r.language);
    put16(t, r.id);
    put16(t, r.length);
    put16(t, r.offset);
  }
  t.insert(t.end(), storage.begin(), storage.end());
  return table;
}

[[nodiscard]] inline Bytes buildPost() {
  Bytes t;
  put32(t, 0x00030000U);
  put32(t, 0); // italicAngle
  put16s(t, underline_position);
  put16s(t, underline_thickness);
  put32(t, 0); // isFixedPitch
  for (int i = 0; i < 4; ++i) {
    put32(t, 0); // min/max mem type 42/1
  }
  return t;
}

struct Os2Params {
  std::uint32_t last_codepoint = codepoint_e;
  int avg_width = (6 * advance_letter + advance_space) / 7;
};

[[nodiscard]] inline Bytes buildOs2(const Os2Params &params = {}) {
  Bytes t;
  put16(t, 4); // version
  put16s(t, params.avg_width);
  put16(t, 400);  // usWeightClass
  put16(t, 5);    // usWidthClass
  put16(t, 0);    // fsType
  put16s(t, 650); // ySubscriptXSize
  put16s(t, 600); // ySubscriptYSize
  put16s(t, 0);   // ySubscriptXOffset
  put16s(t, 75);  // ySubscriptYOffset
  put16s(t, 650); // ySuperscriptXSize
  put16s(t, 600);
  put16s(t, 0);
  put16s(t, 350);
  put16s(t, 50);  // yStrikeoutSize
  put16s(t, 300); // yStrikeoutPosition
  put16s(t, 0);   // sFamilyClass
  for (int i = 0; i < 10; ++i) {
    put8(t, 0); // panose
  }
  put32(t, 1); // ulUnicodeRange1: Basic Latin
  put32(t, 0);
  put32(t, 0);
  put32(t, 0);
  putTag(t, "TRRT");                                // achVendID
  put16(t, 0x0040U);                                // fsSelection: REGULAR
  put16(t, codepoint_space);                        // usFirstCharIndex
  put16(t, params.last_codepoint);                  // usLastCharIndex
  put16s(t, ascender);                              // sTypoAscender
  put16s(t, descender);                             // sTypoDescender
  put16s(t, line_gap);                              // sTypoLineGap
  put16(t, static_cast<std::uint32_t>(ascender));   // usWinAscent
  put16(t, static_cast<std::uint32_t>(-descender)); // usWinDescent
  put32(t, 1);                                      // ulCodePageRange1: Latin 1
  put32(t, 0);
  put16s(t, x_height);
  put16s(t, cap_height);
  put16(t, 0);               // usDefaultChar
  put16(t, codepoint_space); // usBreakChar
  put16(t, 1);               // usMaxContext
  return t;
}

// All tables except 'name' (shared between faces in a collection).
[[nodiscard]] inline std::vector<Table> buildSharedTables(const Options &options) {
  const std::vector<Bytes> glyphs = buildGlyphs(options);
  std::vector<Table> tables;
  tables.push_back({"head", buildHead(options)});
  tables.push_back({"hhea", buildHhea(options)});
  tables.push_back({"maxp", buildMaxp(options)});
  tables.push_back({"hmtx", buildHmtx(options)});
  tables.push_back({"cmap", buildCmap()});
  tables.push_back({"loca", buildLoca(glyphs, options.long_loca)});
  tables.push_back({"glyf", buildGlyf(glyphs)});
  tables.push_back({"post", buildPost()});
  tables.push_back({"OS/2", buildOs2()});
  std::erase_if(tables, [&](const Table &t) { return isOmitted(options, t.tag); });
  return tables;
}

[[nodiscard]] inline std::uint32_t floorLog2(std::uint32_t n) noexcept {
  std::uint32_t r = 0;
  while ((n >> (r + 1U)) != 0U) {
    ++r;
  }
  return r;
}

// sfnt header + sorted table directory.
inline constexpr std::uint32_t sfnt_version_truetype = 0x00010000U;
inline constexpr std::uint32_t sfnt_version_cff = 0x4F54544FU; // 'OTTO'

inline void writeDirectory(Bytes &out, std::vector<DirEntry> entries,
                           std::uint32_t sfnt_version = sfnt_version_truetype) {
  std::ranges::sort(entries, {}, &DirEntry::tag);
  const auto n = static_cast<std::uint32_t>(entries.size());
  const std::uint32_t entry_selector = n == 0 ? 0U : floorLog2(n);
  const std::uint32_t search_range = n == 0 ? 0U : 16U << entry_selector;
  put32(out, sfnt_version);
  put16(out, n);
  put16(out, search_range);
  put16(out, entry_selector);
  put16(out, n * 16U - search_range);
  for (const DirEntry &e : entries) {
    putTag(out, e.tag);
    put32(out, e.checksum);
    put32(out, e.offset);
    put32(out, e.length);
  }
}

// Appends the table data (4-byte padded) to `body`, returns its directory entry.
[[nodiscard]] inline DirEntry placeTable(Bytes &body, std::size_t base, const Table &table) {
  DirEntry e{table.tag, checksum(table.data), static_cast<std::uint32_t>(base + body.size()),
             static_cast<std::uint32_t>(table.data.size())};
  body.insert(body.end(), table.data.begin(), table.data.end());
  padTo4(body);
  return e;
}

inline void patchChecksumAdjustment(Bytes &file, const std::vector<DirEntry> &entries) {
  for (const DirEntry &e : entries) {
    if (e.tag == "head") {
      const std::uint32_t adj = checksum_adjustment_magic - checksum(file);
      const std::size_t at = e.offset + 8U;
      file[at] = static_cast<std::uint8_t>(adj >> 24U);
      file[at + 1] = static_cast<std::uint8_t>(adj >> 16U);
      file[at + 2] = static_cast<std::uint8_t>(adj >> 8U);
      file[at + 3] = static_cast<std::uint8_t>(adj);
    }
  }
}

} // namespace detail

// ---- The CFF (OpenType, 'OTTO') font: geometry and options
// ----------------------------------------
//
// A second, independent font: nine glyphs with cubic outlines in Type 2 charstrings. The font units
// are the same 1024 as the TrueType font (head.unitsPerEm; the CFF has no FontMatrix, so FreeType
// takes the head value), so 64 font units are one pixel at 16 px/em and the rectangle 'A' has the
// geometry of the TrueType 'A'. Coordinates are font units, y up. CFF winding: an OUTER contour is
// counter-clockwise (S > 0 in this y-up plane), a hole clockwise (the TrueType font is the other
// way). A point with on_curve == false is a cubic control point (always two in a row).
namespace cff {

inline constexpr std::uint16_t glyph_count = 9;
inline constexpr std::uint16_t glyph_notdef = 0;
inline constexpr std::uint16_t glyph_space = 1;
inline constexpr std::uint16_t glyph_a = 2; // rectangle, hmoveto + hlineto/vlineto
inline constexpr std::uint16_t glyph_b = 3; // triangle, rmoveto + rlineto
inline constexpr std::uint16_t glyph_c = 4; // two cubic segments (rrcurveto) and two lines
inline constexpr std::uint16_t glyph_d = 5; // outer box and a hole
inline constexpr std::uint16_t glyph_e = 6; // L shape with hstem / vstem, alternating h/vlineto
inline constexpr std::uint16_t glyph_f = 7; // vmoveto with a width, 16-bit numbers
inline constexpr std::uint16_t glyph_g = 8; // an oval of four cubics that ends at its start

inline constexpr std::uint32_t codepoint_f = 0x46;
inline constexpr std::uint32_t codepoint_g = 0x47;

inline constexpr std::uint16_t advance_f = 1408;
inline constexpr std::array<std::uint16_t, glyph_count> glyph_advance_widths{
    advance_notdef, advance_space,  advance_letter, advance_letter, advance_letter,
    advance_letter, advance_letter, advance_f,      advance_letter};
// Private DICT: a glyph whose advance is the default has no width operand in its charstring; any
// other advance is written as (advance - nominal) in front of its first stack-clearing operator.
inline constexpr int default_width_x = 1024;
inline constexpr int nominal_width_x = 1000;

// .notdef: one box (no counter), x 128..896, y 0..768.
inline constexpr std::array<Point, 4> notdef_contour{
    {{128, 0, true}, {896, 0, true}, {896, 768, true}, {128, 768, true}}};
// 'A': x 128..640, y 0..768 (8 x 12 px at 16 px/em). The TrueType 'A' read backwards from its
// start.
inline constexpr std::array<Point, 4> a_contour{
    {{128, 0, true}, {640, 0, true}, {640, 768, true}, {128, 768, true}}};
// 'B': a triangle (128,0) (768,0) (128,768), the TrueType triangle mirrored in direction.
inline constexpr std::array<Point, 3> b_contour{{{128, 0, true}, {768, 0, true}, {128, 768, true}}};
// 'C': (128,0) line (512,0), cubic [(653,0) (768,172)] to (768,384), cubic [(768,596) (653,768)] to
// (512,768), line (128,768), implicit closing line to (128,0). The curve is a quarter-ellipse pair
// (radius 256 in x, 384 in y, control offsets 141 and 212 = 0.5523 of the radii), so the extrema
// are the on-curve points and the control-point box is the true box.
inline constexpr std::array<Point, 9> c_contour{{{128, 0, true},
                                                 {512, 0, true},
                                                 {653, 0, false},
                                                 {768, 172, false},
                                                 {768, 384, true},
                                                 {768, 596, false},
                                                 {653, 768, false},
                                                 {512, 768, true},
                                                 {128, 768, true}}};
// 'D': an outer box x 128..896, y 0..768 (counter-clockwise) and a hole x 192..832, y 64..704
// (clockwise).
inline constexpr std::array<Point, 4> d_outer{
    {{128, 0, true}, {896, 0, true}, {896, 768, true}, {128, 768, true}}};
inline constexpr std::array<Point, 4> d_hole{
    {{192, 64, true}, {192, 704, true}, {832, 704, true}, {832, 64, true}}};
// 'E': an L shape: (128,0) (640,0) (640,256) (384,256) (384,768) (128,768); stems y 0..256 and
// x 128..384.
inline constexpr std::array<Point, 6> e_contour{{{128, 0, true},
                                                 {640, 0, true},
                                                 {640, 256, true},
                                                 {384, 256, true},
                                                 {384, 768, true},
                                                 {128, 768, true}}};
// 'F': a wide bar x 0..1280, y 128..384, advance 1408 (an explicit width operand; 1280 needs the
// 16-bit number encoding). 1280 / 64 = 20 px and 256 / 64 = 4 px at 16 px/em.
inline constexpr std::array<Point, 4> f_contour{
    {{0, 128, true}, {1280, 128, true}, {1280, 384, true}, {0, 384, true}}};
// 'G': an oval, four cubics; the last one ends at the first point. x 256..768, y 0..768.
inline constexpr std::array<Point, 13> g_contour{{{768, 384, true},
                                                  {768, 596, false},
                                                  {653, 768, false},
                                                  {512, 768, true},
                                                  {371, 768, false},
                                                  {256, 596, false},
                                                  {256, 384, true},
                                                  {256, 172, false},
                                                  {371, 0, false},
                                                  {512, 0, true},
                                                  {653, 0, false},
                                                  {768, 172, false},
                                                  {768, 384, true}}};

// Glyph boxes (xMin, xMax; every glyph but F and the space has y 0..768), indexed by glyph id.
inline constexpr std::array<std::int16_t, glyph_count> glyph_x_min{128, 0,   128, 128, 128,
                                                                   128, 128, 0,   256};
inline constexpr std::array<std::int16_t, glyph_count> glyph_x_max{896, 0,   640,  768, 768,
                                                                   896, 640, 1280, 768};
inline constexpr std::int16_t font_x_min = 0;
inline constexpr std::int16_t font_x_max = 1280;
inline constexpr std::int16_t font_y_min = 0;
inline constexpr std::int16_t font_y_max = 768;

inline constexpr std::string_view family_name = "Terreate Fixture CFF";
inline constexpr std::string_view full_name = "Terreate Fixture CFF Regular";
inline constexpr std::string_view postscript_name = "TerreateFixtureCff-Regular";
// The Top DICT's Notice string (SID 391, the first string after the 391 standard strings).
inline constexpr std::string_view notice = "Terreate CFF fixture";

} // namespace cff

struct CffOptions {
  std::uint16_t head_flags = head_flags_default;
  // Four-character sfnt tags to leave out, e.g. {"name", "OS/2"}; "CFF " is the outline table.
  std::vector<std::string_view> omit_tables{};
  // No charset operator in the Top DICT: the predefined ISOAdobe charset (offset 0).
  bool omit_charset = false;
  // No Private operator in the Top DICT: no Private DICT (and no default / nominal width).
  bool omit_private = false;
  // 'E' without its hstem / vstem declarations (otherwise the same outline).
  bool omit_stems = false;
};

namespace detail {

// ---- CFF: numbers, INDEX, DICT, charstrings ---------------------------------------------------
inline constexpr std::uint8_t cs_hstem = 1;
inline constexpr std::uint8_t cs_vstem = 3;
inline constexpr std::uint8_t cs_vmoveto = 4;
inline constexpr std::uint8_t cs_rlineto = 5;
inline constexpr std::uint8_t cs_hlineto = 6;
inline constexpr std::uint8_t cs_rrcurveto = 8;
inline constexpr std::uint8_t cs_endchar = 14;
inline constexpr std::uint8_t cs_rmoveto = 21;
inline constexpr std::uint8_t cs_hmoveto = 22;

// A Type 2 charstring / CFF DICT integer: one byte for -107..107, two for 108..1131 and
// -1131..-108, otherwise 28 and a 16-bit value (the operand must fit 16 bits).
inline void putCffNumber(Bytes &out, int value) {
  if (value >= -107 && value <= 107) {
    put8(out, static_cast<std::uint32_t>(value + 139));
  } else if (value >= 108 && value <= 1131) {
    const int rest = value - 108;
    put8(out, static_cast<std::uint32_t>(247 + (rest >> 8)));
    put8(out, static_cast<std::uint32_t>(rest & 0xFF));
  } else if (value >= -1131 && value <= -108) {
    const int rest = -value - 108;
    put8(out, static_cast<std::uint32_t>(251 + (rest >> 8)));
    put8(out, static_cast<std::uint32_t>(rest & 0xFF));
  } else {
    put8(out, 28);
    put16s(out, value);
  }
}

// A DICT offset: operator 29 and a 32-bit value, so the Top DICT's size does not depend on it.
inline void putDictOffset(Bytes &out, std::uint32_t value) {
  put8(out, 29);
  put32(out, value);
}

// An INDEX: count (u16), offSize, offsets (1-based), data. An empty INDEX is the count only.
[[nodiscard]] inline Bytes buildIndex(const std::vector<Bytes> &items) {
  Bytes out;
  put16(out, static_cast<std::uint32_t>(items.size()));
  if (items.empty()) {
    return out;
  }
  std::size_t total = 0;
  for (const Bytes &item : items) {
    total += item.size();
  }
  const std::uint32_t off_size = total + 1 <= 0xFFU ? 1U : (total + 1 <= 0xFFFFU ? 2U : 3U);
  const auto put_offset = [&](std::size_t value) {
    for (std::uint32_t k = off_size; k > 0; --k) {
      put8(out, static_cast<std::uint32_t>(value >> (8U * (k - 1U))));
    }
  };
  put8(out, off_size);
  std::size_t offset = 1;
  put_offset(offset);
  for (const Bytes &item : items) {
    offset += item.size();
    put_offset(offset);
  }
  for (const Bytes &item : items) {
    out.insert(out.end(), item.begin(), item.end());
  }
  return out;
}

[[nodiscard]] inline Bytes bytesOf(std::string_view text) {
  Bytes out;
  putTag(out, text);
  return out;
}

// operands, then the operator
inline void csOp(Bytes &cs, const std::vector<int> &operands, std::uint8_t op) {
  for (const int operand : operands) {
    putCffNumber(cs, operand);
  }
  put8(cs, op);
}

// The width operand of a glyph with an advance other than the default (empty otherwise).
[[nodiscard]] inline std::vector<int> widthOperand(std::uint16_t advance) {
  if (advance == cff::default_width_x) {
    return {};
  }
  return {static_cast<int>(advance) - cff::nominal_width_x};
}

// The generic encoder: every contour starts with an rmoveto from the current point (the last point
// of the previous contour), on-curve points are rlineto, two off-curve points and an on-curve point
// are an rrcurveto; consecutive runs of one kind share an operator. The closing line is implicit.
class ContourEncoder {
public:
  explicit ContourEncoder(Bytes &cs, std::vector<int> pending_width)
      : cs_(cs), operands_(std::move(pending_width)) {}

  void contour(std::span<const Point> points) {
    operands_.push_back(points[0].x - x_);
    operands_.push_back(points[0].y - y_);
    csOp(cs_, operands_, cs_rmoveto);
    operands_.clear();
    x_ = points[0].x;
    y_ = points[0].y;
    std::size_t i = 1;
    while (i < points.size()) {
      const bool curve = !points[i].on_curve;
      if (curve != in_curves_) {
        flush();
        in_curves_ = curve;
      }
      const std::size_t take = curve ? 3 : 1;
      for (std::size_t k = 0; k < take; ++k) {
        operands_.push_back(points[i + k].x - x_);
        operands_.push_back(points[i + k].y - y_);
        x_ = points[i + k].x;
        y_ = points[i + k].y;
      }
      i += take;
    }
    flush();
    in_curves_ = false;
  }

  void end() {
    csOp(cs_, operands_, cs_endchar);
    operands_.clear();
  }

private:
  void flush() {
    if (!operands_.empty()) {
      csOp(cs_, operands_, in_curves_ ? cs_rrcurveto : cs_rlineto);
      operands_.clear();
    }
  }

  Bytes &cs_;
  std::vector<int> operands_;
  int x_ = 0;
  int y_ = 0;
  bool in_curves_ = false;
};

[[nodiscard]] inline Bytes encodeContours(const std::vector<std::span<const Point>> &contours,
                                          std::uint16_t advance) {
  Bytes cs;
  ContourEncoder encoder(cs, widthOperand(advance));
  for (const std::span<const Point> contour : contours) {
    encoder.contour(contour);
  }
  encoder.end();
  return cs;
}

// 'A': hmoveto, then one hlineto with alternating horizontal / vertical lines.
[[nodiscard]] inline Bytes encodeCffA() {
  Bytes cs;
  csOp(cs, {cff::a_contour[0].x}, cs_hmoveto);
  csOp(cs,
       {cff::a_contour[1].x - cff::a_contour[0].x, cff::a_contour[2].y - cff::a_contour[1].y,
        cff::a_contour[3].x - cff::a_contour[2].x},
       cs_hlineto);
  csOp(cs, {}, cs_endchar);
  return cs;
}

// 'E': hstem and vstem, hmoveto, one hlineto of five alternating lines.
[[nodiscard]] inline Bytes encodeCffE(bool stems) {
  Bytes cs;
  if (stems) {
    csOp(cs, {0, 256}, cs_hstem);   // y 0..256
    csOp(cs, {128, 256}, cs_vstem); // x 128..384
  }
  const auto &p = cff::e_contour;
  csOp(cs, {p[0].x}, cs_hmoveto);
  csOp(cs, {p[1].x - p[0].x, p[2].y - p[1].y, p[3].x - p[2].x, p[4].y - p[3].y, p[5].x - p[4].x},
       cs_hlineto);
  csOp(cs, {}, cs_endchar);
  return cs;
}

// 'F': vmoveto with the width operand, hlineto of three alternating lines.
[[nodiscard]] inline Bytes encodeCffF() {
  Bytes cs;
  const auto &p = cff::f_contour;
  std::vector<int> move = widthOperand(cff::advance_f);
  move.push_back(p[0].y);
  csOp(cs, move, cs_vmoveto);
  csOp(cs, {p[1].x - p[0].x, p[2].y - p[1].y, p[3].x - p[2].x}, cs_hlineto);
  csOp(cs, {}, cs_endchar);
  return cs;
}

[[nodiscard]] inline std::vector<Bytes> buildCharStrings(const CffOptions &options) {
  using std::span;
  std::vector<Bytes> glyphs;
  glyphs.push_back(encodeContours({span<const Point>(cff::notdef_contour)}, advance_notdef));
  glyphs.push_back(encodeContours({}, advance_space)); // the space: a width and endchar
  glyphs.push_back(encodeCffA());
  glyphs.push_back(encodeContours({span<const Point>(cff::b_contour)}, advance_letter));
  glyphs.push_back(encodeContours({span<const Point>(cff::c_contour)}, advance_letter));
  glyphs.push_back(encodeContours({span<const Point>(cff::d_outer), span<const Point>(cff::d_hole)},
                                  advance_letter));
  glyphs.push_back(encodeCffE(!options.omit_stems));
  glyphs.push_back(encodeCffF());
  glyphs.push_back(encodeContours({span<const Point>(cff::g_contour)}, advance_letter));
  return glyphs;
}

// The standard string ids of the glyph names after .notdef: space 1, A 34 ... G 40 (SID = code
// point - 31).
inline constexpr std::array<std::uint16_t, cff::glyph_count - 1> cff_charset_sids{1,  34, 35, 36,
                                                                                  37, 38, 39, 40};

struct CffTopDictOffsets {
  std::uint32_t charset;
  std::uint32_t charstrings;
  std::uint32_t private_dict;
  std::uint32_t private_size;
};

[[nodiscard]] inline Bytes buildTopDict(const CffOptions &options, const CffTopDictOffsets &at) {
  Bytes dict;
  putCffNumber(dict, 391); // Notice: the first custom string
  put8(dict, 1);
  for (const int value : {static_cast<int>(cff::font_x_min), static_cast<int>(cff::font_y_min),
                          static_cast<int>(cff::font_x_max), static_cast<int>(cff::font_y_max)}) {
    putCffNumber(dict, value);
  }
  put8(dict, 5); // FontBBox
  if (!options.omit_charset) {
    putDictOffset(dict, at.charset);
    put8(dict, 15); // charset
  }
  putDictOffset(dict, at.charstrings);
  put8(dict, 17); // CharStrings
  if (!options.omit_private) {
    putCffNumber(dict, static_cast<int>(at.private_size));
    putDictOffset(dict, at.private_dict);
    put8(dict, 18); // Private: size, offset
  }
  return dict;
}

[[nodiscard]] inline Bytes buildPrivateDict() {
  Bytes dict;
  putCffNumber(dict, cff::default_width_x);
  put8(dict, 20); // defaultWidthX
  putCffNumber(dict, cff::nominal_width_x);
  put8(dict, 21); // nominalWidthX
  return dict;
}

// The 'CFF ' table: Header, Name INDEX, Top DICT INDEX, String INDEX, Global Subr INDEX (empty),
// then charset (format 0), CharStrings INDEX and the Private DICT at the offsets the Top DICT
// gives.
[[nodiscard]] inline Bytes buildCffTable(const CffOptions &options) {
  Bytes table;
  put8(table, 1); // major
  put8(table, 0); // minor
  put8(table, 4); // hdrSize
  put8(table, 4); // offSize
  const Bytes name = buildIndex({bytesOf(cff::postscript_name)});
  const Bytes strings = buildIndex({bytesOf(cff::notice)});
  const Bytes global_subrs = buildIndex({});
  Bytes charset;
  put8(charset, 0); // format 0: one SID per glyph after .notdef
  for (const std::uint16_t sid : cff_charset_sids) {
    put16(charset, sid);
  }
  const Bytes charstrings = buildIndex(buildCharStrings(options));
  const Bytes private_dict = buildPrivateDict();
  // The Top DICT has fixed-size offsets, so its INDEX size is known before the offsets are.
  const std::size_t top_size = buildIndex({buildTopDict(options, {})}).size();
  CffTopDictOffsets at{};
  at.charset = static_cast<std::uint32_t>(table.size() + name.size() + top_size + strings.size() +
                                          global_subrs.size());
  at.charstrings = at.charset + static_cast<std::uint32_t>(charset.size());
  at.private_dict = at.charstrings + static_cast<std::uint32_t>(charstrings.size());
  at.private_size = static_cast<std::uint32_t>(private_dict.size());
  const Bytes top = buildIndex({buildTopDict(options, at)});
  const std::array<const Bytes *, 6> parts{&name,         &top,     &strings,
                                           &global_subrs, &charset, &charstrings};
  for (const Bytes *part : parts) {
    table.insert(table.end(), part->begin(), part->end());
  }
  table.insert(table.end(), private_dict.begin(), private_dict.end());
  return table;
}

[[nodiscard]] inline Bytes buildHheaCff() {
  int min_rsb = 32767;
  for (std::size_t i = 0; i < cff::glyph_count; ++i) {
    if (i != cff::glyph_space) {
      min_rsb = std::min(min_rsb, static_cast<int>(cff::glyph_advance_widths[i]) -
                                      static_cast<int>(cff::glyph_x_max[i]));
    }
  }
  Bytes t;
  put32(t, 0x00010000U);
  put16s(t, ascender);
  put16s(t, descender);
  put16s(t, line_gap);
  put16(t, cff::advance_f);   // advanceWidthMax
  put16s(t, cff::font_x_min); // minLeftSideBearing
  put16s(t, min_rsb);         // minRightSideBearing
  put16s(t, cff::font_x_max); // xMaxExtent
  put16s(t, 1);               // caretSlopeRise
  put16s(t, 0);               // caretSlopeRun
  put16s(t, 0);               // caretOffset
  for (int i = 0; i < 4; ++i) {
    put16s(t, 0); // reserved
  }
  put16s(t, 0); // metricDataFormat
  put16(t, cff::glyph_count);
  return t;
}

[[nodiscard]] inline Bytes buildMaxpCff() {
  Bytes t;
  put32(t, 0x00005000U); // version 0.5: the CFF maxp has the glyph count only
  put16(t, cff::glyph_count);
  return t;
}

[[nodiscard]] inline Bytes buildHmtxCff() {
  Bytes t;
  for (std::size_t i = 0; i < cff::glyph_count; ++i) {
    put16(t, cff::glyph_advance_widths[i]);
    put16s(t, cff::glyph_x_min[i]); // lsb == xMin (0 for the space)
  }
  return t;
}

[[nodiscard]] inline std::vector<Table> buildCffSfntTables(const CffOptions &options) {
  int advance_sum = 0;
  for (const std::uint16_t advance : cff::glyph_advance_widths) {
    advance_sum += advance;
  }
  std::vector<Table> tables;
  tables.push_back({"head", buildHeadOf({options.head_flags,
                                         false,
                                         {cff::font_x_min, cff::font_y_min, cff::font_x_max,
                                          cff::font_y_max}})});
  tables.push_back({"hhea", buildHheaCff()});
  tables.push_back({"maxp", buildMaxpCff()});
  tables.push_back({"hmtx", buildHmtxCff()});
  tables.push_back({"cmap", buildCmap(cff::codepoint_g)});
  tables.push_back({"post", buildPost()});
  tables.push_back({"OS/2", buildOs2({cff::codepoint_g, advance_sum / cff::glyph_count})});
  tables.push_back({"CFF ", buildCffTable(options)});
  tables.push_back(buildName(cff::family_name, cff::full_name, cff::postscript_name));
  return tables;
}

} // namespace detail

// ---- Public builders ----------------------------------------------------------------------------

// Single-face OpenType font with CFF outlines (sfnt version 'OTTO'), see the namespace cff.
[[nodiscard]] inline Bytes buildCff(const CffOptions &options = {}) {
  std::vector<detail::Table> tables = detail::buildCffSfntTables(options);
  std::erase_if(tables, [&](const detail::Table &t) {
    return std::ranges::find(options.omit_tables, t.tag) != options.omit_tables.end();
  });
  const std::size_t dir_size = 12U + 16U * tables.size();
  Bytes body;
  std::vector<detail::DirEntry> entries;
  entries.reserve(tables.size());
  for (const detail::Table &t : tables) {
    entries.push_back(detail::placeTable(body, dir_size, t));
  }
  Bytes file;
  detail::writeDirectory(file, entries, detail::sfnt_version_cff);
  file.insert(file.end(), body.begin(), body.end());
  detail::patchChecksumAdjustment(file, entries);
  return file;
}

// Single-face TrueType font (sfnt version 0x00010000).
[[nodiscard]] inline Bytes build(const Options &options = {}) {
  std::vector<detail::Table> tables = detail::buildSharedTables(options);
  if (!detail::isOmitted(options, "name")) {
    tables.push_back(detail::buildName(family_name, full_name, postscript_name));
  }
  const std::size_t dir_size = 12U + 16U * tables.size();
  Bytes body;
  std::vector<detail::DirEntry> entries;
  entries.reserve(tables.size());
  for (const detail::Table &t : tables) {
    entries.push_back(detail::placeTable(body, dir_size, t));
  }
  Bytes file;
  detail::writeDirectory(file, entries);
  file.insert(file.end(), body.begin(), body.end());
  detail::patchChecksumAdjustment(file, entries);
  return file;
}

// TrueType Collection ('ttcf' v1.0, 2 faces). Shared: head, hhea, maxp, hmtx, cmap, loca, glyf,
// post, OS/2. Own 'name' per face (family_name / family_name_two). Options apply to both faces.
[[nodiscard]] inline Bytes buildCollection(const Options &options = {}) {
  const std::vector<detail::Table> shared = detail::buildSharedTables(options);
  const bool with_name = !detail::isOmitted(options, "name");
  const std::size_t face_tables = shared.size() + (with_name ? 1U : 0U);
  constexpr std::size_t header_size = 12 + 4 * 2;
  const std::size_t dir_size = 12U + 16U * face_tables;
  const std::size_t base = header_size + 2U * dir_size;

  Bytes body;
  std::vector<detail::DirEntry> shared_entries;
  shared_entries.reserve(shared.size());
  for (const detail::Table &t : shared) {
    shared_entries.push_back(detail::placeTable(body, base, t));
  }
  std::array<detail::DirEntry, 2> names{};
  if (with_name) {
    names[0] =
        detail::placeTable(body, base, detail::buildName(family_name, full_name, postscript_name));
    names[1] = detail::placeTable(
        body, base, detail::buildName(family_name_two, full_name_two, postscript_name_two));
  }

  Bytes file;
  detail::putTag(file, "ttcf");
  detail::put32(file, 0x00010000U);
  detail::put32(file, 2);
  detail::put32(file, static_cast<std::uint32_t>(header_size));
  detail::put32(file, static_cast<std::uint32_t>(header_size + dir_size));
  for (const detail::DirEntry &name : names) {
    std::vector<detail::DirEntry> face = shared_entries;
    if (with_name) {
      face.push_back(name);
    }
    detail::writeDirectory(file, face);
  }
  file.insert(file.end(), body.begin(), body.end());
  detail::patchChecksumAdjustment(file, shared_entries);
  return file;
}

// Byte offsets of the faces of a 'ttcf' file (empty if `bytes` is not a collection).
[[nodiscard]] inline std::vector<std::uint32_t>
collectionFaceOffsets(std::span<const std::uint8_t> bytes) {
  std::vector<std::uint32_t> offsets;
  if (bytes.size() < 12 || bytes[0] != 't' || bytes[1] != 't' || bytes[2] != 'c' ||
      bytes[3] != 'f') {
    return offsets;
  }
  const std::uint32_t count = detail::readU32(bytes, 8);
  for (std::uint32_t i = 0; i < count && 12U + 4U * (i + 1U) <= bytes.size(); ++i) {
    offsets.push_back(detail::readU32(bytes, 12U + 4U * i));
  }
  return offsets;
}

// Parses the table directory of the face whose sfnt header starts at `face_offset`.
// Returns an empty vector if the directory does not fit in `bytes`.
[[nodiscard]] inline std::vector<TableRecord> parseDirectory(std::span<const std::uint8_t> bytes,
                                                             std::size_t face_offset = 0) {
  std::vector<TableRecord> records;
  if (face_offset + 12U > bytes.size()) {
    return records;
  }
  const std::size_t count = detail::readU16(bytes, face_offset + 4U);
  if (face_offset + 12U + 16U * count > bytes.size()) {
    return records;
  }
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t at = face_offset + 12U + 16U * i;
    records.push_back(
        TableRecord{std::string(reinterpret_cast<const char *>(bytes.data() + at), 4), // NOLINT
                    detail::readU32(bytes, at + 4U), detail::readU32(bytes, at + 8U),
                    detail::readU32(bytes, at + 12U)});
  }
  return records;
}

// Directory entry for `tag`, or nullptr.
[[nodiscard]] inline const TableRecord *findTable(const std::vector<TableRecord> &records,
                                                  std::string_view tag) noexcept {
  const auto it = std::ranges::find(records, tag, &TableRecord::tag);
  return it == records.end() ? nullptr : &*it;
}

} // namespace terreate::tests::fontfixture

#endif // TERREATE_TESTS_FONT_FIXTURE_BUILDER_HPP
