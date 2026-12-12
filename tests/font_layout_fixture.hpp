#ifndef TERREATE_TESTS_FONT_LAYOUT_FIXTURE_HPP
#define TERREATE_TESTS_FONT_LAYOUT_FIXTURE_HPP

// Small OpenType layout tables (GPOS, GSUB) and a replacement cmap, added to the fixture fonts of
// font_fixture_builder.hpp (#301 part 5). The base fonts have no layout table, so a shaper only
// sees what these add: a kerning pair, a ligature and the joining forms of an Arabic letter.
// Std-only, no HarfBuzz, no randomness. The glyph ids are the ones of the base fonts: 1 space,
// 2 'A', 3 'B', 4 'C', 5 'D', 6 'E', and (extra_outline_glyphs, or always in the CFF font) 7 'F',
// 8 'G'.
//
// Tables (all with `DFLT` unless noted; no GDEF):
//   GPOS  kern  PairPos format 1: A followed by C: xAdvance of A -100; A followed by E: xAdvance
//               of A -2000 (A's advance is 1024, so the advance would be negative).
//   GPOS  ss01  SinglePos: B is raised by 100 font units (yPlacement +100, y up).
//   GSUB  liga  Ligature: B followed by D becomes glyph 7 ('F').
//   GSUB (script `arab`, the Arabic font only) init: glyph 2 -> 3, medi: glyph 2 -> 4,
//               fina: glyph 2 -> 5; the cmap maps U+0628 (ARABIC LETTER BEH, a dual joining
//               letter) to glyph 2.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "font_fixture_builder.hpp"

namespace terreate::tests::fontfixture::layout {

using detail::put16;
using detail::put16s;
using detail::put32;
using detail::putTag;

struct Script {
  std::string_view tag;
  std::vector<std::uint16_t> features; // indices into the feature list (default LangSys)
};
struct Feature {
  std::string_view tag;
  std::vector<std::uint16_t> lookups; // indices into the lookup list
};
struct Lookup {
  std::uint16_t type;
  std::vector<Bytes> subtables;
};

// ScriptList, FeatureList and LookupList behind the GPOS/GSUB 1.0 header.
[[nodiscard]] inline Bytes buildLayoutTable(const std::vector<Script> &scripts,
                                            const std::vector<Feature> &features,
                                            const std::vector<Lookup> &lookups) {
  Bytes script_list;
  put16(script_list, static_cast<std::uint32_t>(scripts.size()));
  std::vector<Bytes> script_tables;
  for (const Script &script : scripts) {
    Bytes table;
    put16(table, 4);       // defaultLangSysOffset (after defaultLangSys, langSysCount)
    put16(table, 0);       // langSysCount
    put16(table, 0);       // lookupOrderOffset
    put16(table, 0xFFFFU); // requiredFeatureIndex
    put16(table, static_cast<std::uint32_t>(script.features.size()));
    for (const std::uint16_t index : script.features) {
      put16(table, index);
    }
    script_tables.push_back(std::move(table));
  }
  std::size_t at = 2 + 6 * scripts.size();
  for (std::size_t i = 0; i < scripts.size(); ++i) {
    putTag(script_list, scripts[i].tag);
    put16(script_list, static_cast<std::uint32_t>(at));
    at += script_tables[i].size();
  }
  for (const Bytes &table : script_tables) {
    script_list.insert(script_list.end(), table.begin(), table.end());
  }

  Bytes feature_list;
  put16(feature_list, static_cast<std::uint32_t>(features.size()));
  std::vector<Bytes> feature_tables;
  for (const Feature &feature : features) {
    Bytes table;
    put16(table, 0); // featureParamsOffset
    put16(table, static_cast<std::uint32_t>(feature.lookups.size()));
    for (const std::uint16_t index : feature.lookups) {
      put16(table, index);
    }
    feature_tables.push_back(std::move(table));
  }
  at = 2 + 6 * features.size();
  for (std::size_t i = 0; i < features.size(); ++i) {
    putTag(feature_list, features[i].tag);
    put16(feature_list, static_cast<std::uint32_t>(at));
    at += feature_tables[i].size();
  }
  for (const Bytes &table : feature_tables) {
    feature_list.insert(feature_list.end(), table.begin(), table.end());
  }

  Bytes lookup_list;
  put16(lookup_list, static_cast<std::uint32_t>(lookups.size()));
  std::vector<Bytes> lookup_tables;
  for (const Lookup &lookup : lookups) {
    Bytes table;
    put16(table, lookup.type);
    put16(table, 0); // lookupFlag
    put16(table, static_cast<std::uint32_t>(lookup.subtables.size()));
    std::size_t sub_at = 6 + 2 * lookup.subtables.size();
    for (const Bytes &sub : lookup.subtables) {
      put16(table, static_cast<std::uint32_t>(sub_at));
      sub_at += sub.size();
    }
    for (const Bytes &sub : lookup.subtables) {
      table.insert(table.end(), sub.begin(), sub.end());
    }
    lookup_tables.push_back(std::move(table));
  }
  at = 2 + 2 * lookups.size();
  for (const Bytes &table : lookup_tables) {
    put16(lookup_list, static_cast<std::uint32_t>(at));
    at += table.size();
  }
  for (const Bytes &table : lookup_tables) {
    lookup_list.insert(lookup_list.end(), table.begin(), table.end());
  }

  Bytes out;
  put32(out, 0x00010000U);
  put16(out, 10);
  put16(out, static_cast<std::uint32_t>(10 + script_list.size()));
  put16(out, static_cast<std::uint32_t>(10 + script_list.size() + feature_list.size()));
  out.insert(out.end(), script_list.begin(), script_list.end());
  out.insert(out.end(), feature_list.begin(), feature_list.end());
  out.insert(out.end(), lookup_list.begin(), lookup_list.end());
  return out;
}

// Coverage table format 1 of sorted glyph ids.
[[nodiscard]] inline Bytes coverage(const std::vector<std::uint16_t> &glyphs) {
  Bytes out;
  put16(out, 1);
  put16(out, static_cast<std::uint32_t>(glyphs.size()));
  for (const std::uint16_t glyph : glyphs) {
    put16(out, glyph);
  }
  return out;
}

struct KernPair {
  std::uint16_t first;
  std::uint16_t second;
  int x_advance;
};

// PairPos format 1 with the xAdvance of the first glyph (valueFormat1 0x0004).
[[nodiscard]] inline Bytes pairPosSubtable(const std::vector<KernPair> &pairs) {
  std::map<std::uint16_t, std::vector<KernPair>> by_first;
  for (const KernPair &pair : pairs) {
    by_first[pair.first].push_back(pair);
  }
  std::vector<std::uint16_t> firsts;
  std::vector<Bytes> sets;
  for (auto &[first, list] : by_first) {
    firsts.push_back(first);
    std::ranges::sort(list, {}, &KernPair::second);
    Bytes set;
    put16(set, static_cast<std::uint32_t>(list.size()));
    for (const KernPair &pair : list) {
      put16(set, pair.second);
      put16s(set, pair.x_advance);
    }
    sets.push_back(std::move(set));
  }
  const Bytes cover = coverage(firsts);
  Bytes out;
  put16(out, 1);
  put16(out, static_cast<std::uint32_t>(10 + 2 * sets.size())); // coverageOffset
  put16(out, 0x0004U);
  put16(out, 0);
  put16(out, static_cast<std::uint32_t>(sets.size()));
  std::size_t at = 10 + 2 * sets.size() + cover.size();
  for (const Bytes &set : sets) {
    put16(out, static_cast<std::uint32_t>(at));
    at += set.size();
  }
  out.insert(out.end(), cover.begin(), cover.end());
  for (const Bytes &set : sets) {
    out.insert(out.end(), set.begin(), set.end());
  }
  return out;
}

struct Ligature {
  std::uint16_t first;
  std::vector<std::uint16_t> rest; // the components after the first
  std::uint16_t glyph;
};

// LigatureSubst format 1 (one ligature per first glyph).
[[nodiscard]] inline Bytes ligatureSubtable(const std::vector<Ligature> &ligatures) {
  std::vector<std::uint16_t> firsts;
  std::vector<Bytes> sets;
  for (const Ligature &ligature : ligatures) {
    firsts.push_back(ligature.first);
    Bytes lig;
    put16(lig, ligature.glyph);
    put16(lig, static_cast<std::uint32_t>(ligature.rest.size() + 1));
    for (const std::uint16_t component : ligature.rest) {
      put16(lig, component);
    }
    Bytes set;
    put16(set, 1);
    put16(set, 4);
    set.insert(set.end(), lig.begin(), lig.end());
    sets.push_back(std::move(set));
  }
  const Bytes cover = coverage(firsts);
  Bytes out;
  put16(out, 1);
  put16(out, static_cast<std::uint32_t>(6 + 2 * sets.size()));
  put16(out, static_cast<std::uint32_t>(sets.size()));
  std::size_t at = 6 + 2 * sets.size() + cover.size();
  for (const Bytes &set : sets) {
    put16(out, static_cast<std::uint32_t>(at));
    at += set.size();
  }
  out.insert(out.end(), cover.begin(), cover.end());
  for (const Bytes &set : sets) {
    out.insert(out.end(), set.begin(), set.end());
  }
  return out;
}

// SingleSubst format 2: `from` is replaced by `to`.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
[[nodiscard]] inline Bytes singleSubstSubtable(std::uint16_t from, std::uint16_t to) {
  const Bytes cover = coverage({from});
  Bytes out;
  put16(out, 2);
  put16(out, 8); // coverageOffset
  put16(out, 1);
  put16(out, to);
  out.insert(out.end(), cover.begin(), cover.end());
  return out;
}

// SinglePos format 1 with a yPlacement (HarfBuzz y up) for one glyph (valueFormat 0x0002).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
[[nodiscard]] inline Bytes singlePosYSubtable(std::uint16_t glyph, int y_placement) {
  const Bytes cover = coverage({glyph});
  Bytes out;
  put16(out, 1);
  put16(out, 8); // coverageOffset
  put16(out, 0x0002U);
  put16s(out, y_placement);
  out.insert(out.end(), cover.begin(), cover.end());
  return out;
}

// A format 4 cmap with one segment per code point (BMP only), sorted by code point.
[[nodiscard]] inline Bytes buildCmap4(const std::map<std::uint16_t, std::uint16_t> &map) {
  const std::uint32_t seg_count = static_cast<std::uint32_t>(map.size()) + 1U;
  Bytes t;
  put16(t, 0);
  put16(t, 1);
  put16(t, 3);
  put16(t, 1);
  put32(t, 12);
  put16(t, 4);
  put16(t, 16 + 8 * seg_count);
  put16(t, 0);
  put16(t, seg_count * 2);
  const std::uint32_t entry_selector = detail::floorLog2(seg_count);
  const std::uint32_t search_range = 2U << entry_selector;
  put16(t, search_range);
  put16(t, entry_selector);
  put16(t, seg_count * 2 - search_range);
  for (const auto &[code, glyph] : map) {
    put16(t, code); // endCode
  }
  put16(t, 0xFFFFU);
  put16(t, 0); // reservedPad
  for (const auto &[code, glyph] : map) {
    put16(t, code); // startCode
  }
  put16(t, 0xFFFFU);
  for (const auto &[code, glyph] : map) {
    put16(t, static_cast<std::uint32_t>(glyph - code)); // idDelta (mod 65536)
  }
  put16(t, 1);
  for (std::uint32_t i = 0; i < seg_count; ++i) {
    put16(t, 0); // idRangeOffset
  }
  return t;
}

// The font bytes with the tables of `replacements` added (or replacing the table of the same tag).
// Only a single-face sfnt is supported.
[[nodiscard]] inline Bytes withTables(const Bytes &font, std::vector<detail::Table> replacements) {
  const std::span<const std::uint8_t> bytes{font};
  const std::vector<TableRecord> records = parseDirectory(bytes);
  std::vector<detail::Table> tables;
  for (const TableRecord &record : records) {
    const bool replaced = std::ranges::any_of(
        replacements, [&](const detail::Table &t) { return t.tag == record.tag; });
    if (replaced) {
      continue;
    }
    tables.push_back(
        detail::Table{record.tag, Bytes(font.begin() + record.offset,
                                        font.begin() + record.offset + record.length)});
  }
  for (detail::Table &table : replacements) {
    tables.push_back(std::move(table));
  }
  const std::size_t dir_size = 12U + 16U * tables.size();
  Bytes body;
  std::vector<detail::DirEntry> entries;
  entries.reserve(tables.size());
  for (const detail::Table &table : tables) {
    entries.push_back(detail::placeTable(body, dir_size, table));
  }
  Bytes file;
  detail::writeDirectory(file, entries, detail::readU32(bytes, 0));
  file.insert(file.end(), body.begin(), body.end());
  detail::patchChecksumAdjustment(file, entries);
  return file;
}

inline constexpr std::uint16_t glyph_liga = 7; // 'F'
inline constexpr int glyph_b_raise = 100;      // the yPlacement of 'B' under `ss01`, y up

// The kerning and ligature tables described above.
[[nodiscard]] inline std::vector<detail::Table> kernAndLigatureTables() {
  const std::vector<Lookup> kern_lookups{
      {2, {pairPosSubtable({{glyph_a, glyph_c, -100}, {glyph_a, glyph_e, -2000}})}},
      {1, {singlePosYSubtable(glyph_b, glyph_b_raise)}}};
  const std::vector<Lookup> liga_lookups{
      {4, {ligatureSubtable({{glyph_b, {glyph_d}, glyph_liga}})}}};
  std::vector<detail::Table> tables;
  tables.push_back(
      {"GPOS", buildLayoutTable({{"DFLT", {0, 1}}}, {{"kern", {0}}, {"ss01", {1}}}, kern_lookups)});
  tables.push_back({"GSUB", buildLayoutTable({{"DFLT", {0}}}, {{"liga", {0}}}, liga_lookups)});
  return tables;
}

// The Arabic joining forms and a cmap for U+0628, the space and A..E.
inline constexpr std::uint16_t codepoint_beh = 0x0628;
inline constexpr std::uint16_t glyph_beh = glyph_a;
inline constexpr std::uint16_t glyph_beh_init = glyph_b;
inline constexpr std::uint16_t glyph_beh_medi = glyph_c;
inline constexpr std::uint16_t glyph_beh_fina = glyph_d;

[[nodiscard]] inline std::vector<detail::Table> arabicTables() {
  const std::vector<Lookup> lookups{{1, {singleSubstSubtable(glyph_beh, glyph_beh_init)}},
                                    {1, {singleSubstSubtable(glyph_beh, glyph_beh_medi)}},
                                    {1, {singleSubstSubtable(glyph_beh, glyph_beh_fina)}}};
  std::vector<detail::Table> tables;
  tables.push_back(
      {"GSUB", buildLayoutTable({{"arab", {0, 1, 2}}},
                                {{"init", {0}}, {"medi", {1}}, {"fina", {2}}}, lookups)});
  tables.push_back({"cmap", buildCmap4({{codepoint_space, glyph_space},
                                        {codepoint_a, glyph_a},
                                        {codepoint_b, glyph_b},
                                        {codepoint_c, glyph_c},
                                        {codepoint_d, glyph_d},
                                        {codepoint_e, glyph_e},
                                        {codepoint_beh, glyph_beh}})});
  return tables;
}

} // namespace terreate::tests::fontfixture::layout

#endif // TERREATE_TESTS_FONT_LAYOUT_FIXTURE_HPP
