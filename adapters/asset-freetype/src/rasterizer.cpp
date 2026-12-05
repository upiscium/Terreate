#include <terreate/adapter/asset_freetype/rasterizer.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "freetype_backend.hpp"

namespace terreate::adapter::asset_freetype {
namespace {

namespace ft = terreate::adapter::asset_freetype::backend;

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
auto makeError(FreetypeError code, const char *operation, const std::string &detail)
    -> terreate::Error {
  try {
    return terreate::Error{make_error_code(code), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(code)};
  }
}

auto makeAssetError(asset::DecodeError code, const char *operation, const std::string &detail)
    -> terreate::Error {
  try {
    return terreate::Error{make_error_code(code), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(code)};
  }
}

auto hex(FT_Error code) -> std::string {
  constexpr std::string_view digits = "0123456789ABCDEF";
  std::string text = "0x";
  const auto value = static_cast<unsigned>(code) & 0xFFFFU;
  for (int shift = 12; shift >= 0; shift -= 4) {
    text.push_back(digits[(value >> static_cast<unsigned>(shift)) & 0xFU]);
  }
  return text;
}

// Maps a FreeType error code to a named error. A refused allocation anywhere is out_of_memory,
// whatever FreeType made of it.
auto mapFtError(FT_Error code, const ft::MemoryBudget &budget, const char *operation)
    -> terreate::Error {
  if (budget.exceeded() || (code & 0xFF) == FT_Err_Out_Of_Memory) {
    return makeError(FreetypeError::out_of_memory, operation,
                     "FreeType allocation failed or the memory budget was exceeded");
  }
  switch (code & 0xFF) {
  case FT_Err_Unknown_File_Format:
  case FT_Err_Invalid_File_Format:
  case FT_Err_Invalid_Version:
  case FT_Err_Invalid_Table:
  case FT_Err_Invalid_Offset:
  case FT_Err_Invalid_Stream_Handle:
  case FT_Err_Invalid_Stream_Seek:
  case FT_Err_Invalid_Stream_Skip:
  case FT_Err_Invalid_Stream_Read:
  case FT_Err_Invalid_Stream_Operation:
  case FT_Err_Invalid_Frame_Operation:
  case FT_Err_Invalid_Frame_Read:
  case FT_Err_Invalid_Composite:
  case FT_Err_Invalid_Outline:
  case FT_Err_Table_Missing:
  case FT_Err_Horiz_Header_Missing:
  case FT_Err_Locations_Missing:
  case FT_Err_Name_Table_Missing:
  case FT_Err_CMap_Table_Missing:
  case FT_Err_Hmtx_Table_Missing:
  case FT_Err_Post_Table_Missing:
  case FT_Err_Invalid_Horiz_Metrics:
  case FT_Err_Invalid_Vert_Metrics:
  case FT_Err_Invalid_CharMap_Format:
  case FT_Err_Invalid_Post_Table_Format:
  case FT_Err_Invalid_Post_Table:
    return makeError(FreetypeError::malformed_font, operation,
                     "FreeType rejected the font (error " + hex(code) + ")");
  case FT_Err_Array_Too_Large:
    return makeError(FreetypeError::limit_exceeded, operation,
                     "FreeType refused an oversized table (error " + hex(code) + ")");
  default: {
    std::string detail = "FreeType error " + hex(code);
    const char *text = FT_Error_String(code);
    if (text != nullptr) {
      detail += ": ";
      detail += text;
    }
    return makeError(FreetypeError::backend_failure, operation, detail);
  }
  }
}

constexpr std::uint64_t two_gib = 0x80000000ULL;

auto containerName(asset::FontContainer container) -> std::string_view {
  switch (container) {
  case asset::FontContainer::unknown:
    return "unknown";
  case asset::FontContainer::ttf:
    return "ttf";
  case asset::FontContainer::otf:
    return "otf";
  case asset::FontContainer::ttc:
    return "ttc";
  case asset::FontContainer::woff:
    return "woff";
  case asset::FontContainer::woff2:
    return "woff2";
  case asset::FontContainer::bdf:
    return "bdf";
  case asset::FontContainer::custom:
    return "custom";
  }
  return "unknown";
}

// The default modules minus the drivers and tools this adapter does not use: the formats it
// does not open (Type 1, CID, PFR, Type 42, Windows FNT, PCF, BDF; see the architecture page) and
// the auto-hinter (which can load HarfBuzz). A missing module is not an error.
constexpr std::array<const char *, 8> removed_modules = {"type1",    "t1cid", "pfr", "t42",
                                                         "winfonts", "pcf",   "bdf", "autofitter"};

auto cut(const char *text, std::uint32_t max_bytes, bool &truncated) -> std::string {
  truncated = false;
  if (text == nullptr) {
    return {};
  }
  const std::string_view view(text);
  if (view.size() <= max_bytes) {
    return std::string(view);
  }
  std::size_t end = max_bytes;
  // Do not cut inside a UTF-8 sequence: back up to the start of the character.
  while (end > 0 && (static_cast<unsigned char>(view[end]) & 0xC0U) == 0x80U) {
    --end;
  }
  truncated = true;
  return std::string(view.substr(0, end));
}

auto entry(std::string key, std::string value) -> asset::CustomEntry {
  return asset::CustomEntry{std::move(key), std::move(value)};
}

auto clampToInt32(long value) -> std::int32_t {
  return static_cast<std::int32_t>(std::clamp<long>(value, std::numeric_limits<std::int32_t>::min(),
                                                    std::numeric_limits<std::int32_t>::max()));
}

} // namespace

struct FontRasterizer::Impl {
  explicit Impl(std::uint64_t memory_limit) : budget(memory_limit) {}

  // Destruction order is the reverse of this order: face, library, allocator, bytes.
  std::vector<std::byte> bytes;
  ft::MemoryBudget budget;
  ft::LibraryHandle library;
  ft::FaceHandle face;
  asset::FontFace description;
};

namespace {

// Reads the Unicode character map into merged ranges.
auto readCoverage(FT_Face face, const ft::MemoryBudget &budget, const asset::FontLimits &limits)
    -> terreate::Result<std::optional<asset::FontCoverage>> {
  if (FT_Select_Charmap(face, FT_ENCODING_UNICODE) != 0) {
    return std::optional<asset::FontCoverage>{};
  }
  asset::FontCoverage coverage;
  constexpr FT_ULong max_code_point = 0x10FFFF;
  constexpr std::uint32_t max_iterations = 0x110000;
  FT_UInt glyph = 0;
  FT_ULong code = FT_Get_First_Char(face, &glyph);
  for (std::uint32_t step = 0; glyph != 0 && code <= max_code_point && step < max_iterations;
       ++step) {
    const auto point = static_cast<char32_t>(code);
    if (!coverage.ranges.empty() && coverage.ranges.back().last + 1 == point) {
      coverage.ranges.back().last = point;
    } else {
      if (coverage.ranges.size() >= limits.max_coverage_ranges) {
        return std::unexpected(makeError(FreetypeError::limit_exceeded, "FontRasterizer::open",
                                         "the Unicode character map has more than " +
                                             std::to_string(limits.max_coverage_ranges) +
                                             " ranges (FontLimits::max_coverage_ranges)"));
      }
      coverage.ranges.push_back(asset::CodepointRange{point, point});
    }
    code = FT_Get_Next_Char(face, code, &glyph);
  }
  if (budget.exceeded()) {
    return std::unexpected(makeError(FreetypeError::out_of_memory, "FontRasterizer::open",
                                     "the memory budget was exceeded reading the character map"));
  }
  return std::optional<asset::FontCoverage>{std::move(coverage)};
}

struct FaceFacts {
  asset::FontContainer container = asset::FontContainer::unknown;
  std::uint32_t face_index = 0;
  std::uint32_t num_faces = 1;
};

auto describe(FT_Face face, const FaceFacts &facts, const FontOpenOptions &options,
              const ft::MemoryBudget &budget, const char *version)
    -> terreate::Result<asset::FontFace> {
  asset::FontFace out;
  out.id = options.id;
  bool truncated = false;
  out.family = cut(face->family_name, options.ft_limits.max_name_bytes, truncated);
  const bool family_truncated = truncated;
  out.style = cut(face->style_name, options.ft_limits.max_name_bytes, truncated);
  const bool style_truncated = truncated;

  out.units.units_per_em = face->units_per_EM;
  out.metrics.ascender = face->ascender;
  out.metrics.descender = face->descender;
  const long natural = static_cast<long>(face->ascender) - static_cast<long>(face->descender);
  const long gap = static_cast<long>(face->height) - natural;
  bool gap_clamped = false;
  if (gap < 0) {
    gap_clamped = true;
  }
  out.metrics.line_gap = gap < 0 ? 0 : clampToInt32(gap);
  if (face->underline_position != 0 || face->underline_thickness != 0) {
    out.metrics.underline_position = face->underline_position;
    if (face->underline_thickness >= 0) {
      out.metrics.underline_thickness = face->underline_thickness;
    }
  } else {
    // The face states no underline (no post table or zeros): nothing is claimed.
    out.metrics.underline_position = std::nullopt;
    out.metrics.underline_thickness = std::nullopt;
  }
  const auto *os2 = static_cast<const TT_OS2 *>(FT_Get_Sfnt_Table(face, FT_SFNT_OS2));
  if (os2 != nullptr && os2->version >= 2) {
    if (os2->sCapHeight >= 0) {
      out.metrics.cap_height = os2->sCapHeight;
    }
    if (os2->sxHeight >= 0) {
      out.metrics.x_height = os2->sxHeight;
    }
  }
  out.glyph_count = face->num_glyphs < 0
                        ? 0U
                        : static_cast<std::uint32_t>(std::min<long>(
                              face->num_glyphs, std::numeric_limits<std::uint32_t>::max()));

  out.flags.scalable = true;
  out.flags.color = FT_HAS_COLOR(face) != 0;
  out.flags.variable = FT_HAS_MULTIPLE_MASTERS(face) != 0;
  out.flags.vertical = FT_HAS_VERTICAL(face) != 0;
  if (out.flags.color) {
    out.unsupported.push_back(asset::UnsupportedFeature{
        "color_glyphs", "color", "color glyph tables are not rendered; only outlines are used"});
  }
  if (out.flags.variable) {
    out.unsupported.push_back(asset::UnsupportedFeature{
        "variable_axes", "multiple_masters",
        "the default instance is described; no variation axis is ever set"});
  }

  auto coverage = readCoverage(face, budget, options.font_limits);
  if (!coverage) {
    return std::unexpected(coverage.error());
  }
  if (coverage->has_value()) {
    out.coverage = std::move(**coverage);
  } else {
    out.unsupported.push_back(asset::UnsupportedFeature{"cmap.no_unicode", "unicode_charmap",
                                                        "the face has no Unicode character map"});
  }

  out.custom.push_back(entry("freetype.version", version));
  const char *format = FT_Get_Font_Format(face);
  out.custom.push_back(entry("freetype.format", format != nullptr ? format : ""));
  out.custom.push_back(entry("freetype.container", std::string(containerName(facts.container))));
  out.custom.push_back(entry("freetype.face_index", std::to_string(facts.face_index)));
  out.custom.push_back(entry("freetype.num_faces", std::to_string(facts.num_faces)));
  bool ps_truncated = false;
  const char *ps_name = FT_Get_Postscript_Name(face);
  if (ps_name != nullptr) {
    out.custom.push_back(entry("freetype.postscript_name",
                               cut(ps_name, options.ft_limits.max_name_bytes, ps_truncated)));
  }
  if (gap_clamped) {
    out.custom.push_back(entry("freetype.line_gap_clamped", std::to_string(gap)));
  }
  if (family_truncated) {
    out.custom.push_back(entry("freetype.family_truncated", "true"));
  }
  if (style_truncated) {
    out.custom.push_back(entry("freetype.style_truncated", "true"));
  }
  if (ps_truncated) {
    out.custom.push_back(entry("freetype.postscript_name_truncated", "true"));
  }
  if (budget.exceeded()) {
    return std::unexpected(makeError(FreetypeError::out_of_memory, "FontRasterizer::open",
                                     "the memory budget was exceeded"));
  }
  return out;
}

} // namespace

FontRasterizer::FontRasterizer(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
FontRasterizer::FontRasterizer(FontRasterizer &&other) noexcept = default;
FontRasterizer &FontRasterizer::operator=(FontRasterizer &&other) noexcept = default;
FontRasterizer::~FontRasterizer() = default;

auto FontRasterizer::valid() const noexcept -> bool { return impl_ != nullptr; }

auto FontRasterizer::check() const -> terreate::Result<void> {
  if (impl_ == nullptr) {
    return std::unexpected(makeError(FreetypeError::invalid_rasterizer, "FontRasterizer::check",
                                     "the FontRasterizer was moved from"));
  }
  return {};
}

auto FontRasterizer::face() const noexcept -> const asset::FontFace & {
  if (impl_ == nullptr) {
    static const asset::FontFace empty{};
    return empty;
  }
  return impl_->description;
}

auto FontRasterizer::open(const asset::FontSource &source, const FontOpenOptions &options)
    -> terreate::Result<FontRasterizer> {
  constexpr const char *operation = "FontRasterizer::open";
  try {
    if (!options.id.valid()) {
      return std::unexpected(
          makeError(FreetypeError::invalid_option, operation, "FontOpenOptions::id must not be 0"));
    }
    if (auto size = asset::checkInputSize(source.bytes, options.limits); !size) {
      return std::unexpected(size.error());
    }
    if (source.bytes.size() >= two_gib) {
      return std::unexpected(makeAssetError(asset::DecodeError::input_too_large, operation,
                                            "font input of 2 GiB or more is always refused"));
    }
    const auto info = inspectFontContainer(source.bytes);
    if (!info) {
      return std::unexpected(info.error());
    }
    const asset::FontContainer actual = info->container;
    if (source.container != asset::FontContainer::unknown && source.container != actual) {
      return std::unexpected(
          makeError(FreetypeError::container_mismatch, operation,
                    "FontSource::container is " + std::string(containerName(source.container)) +
                        " but the bytes are " + std::string(containerName(actual))));
    }
    if (actual == asset::FontContainer::woff || actual == asset::FontContainer::woff2) {
      return std::unexpected(
          makeError(FreetypeError::unsupported_container, operation,
                    std::string(containerName(actual)) +
                        " is not opened; supply the decompressed sfnt (TrueType/OpenType) bytes"));
    }
    if (actual == asset::FontContainer::unknown) {
      return std::unexpected(makeError(FreetypeError::unsupported_container, operation,
                                       "unrecognized font signature (not TrueType, OpenType or "
                                       "a collection)"));
    }
    if ((source.face_index >> 16U) != 0) {
      return std::unexpected(makeError(FreetypeError::invalid_face_index, operation,
                                       "a nonzero upper 16 bits of the face index (a "
                                       "named-instance selector) is not supported"));
    }
    if (actual == asset::FontContainer::ttc) {
      if (info->face_count > options.font_limits.max_faces) {
        return std::unexpected(makeError(FreetypeError::limit_exceeded, operation,
                                         "the collection announces " +
                                             std::to_string(info->face_count) +
                                             " faces, more than FontLimits::max_faces (" +
                                             std::to_string(options.font_limits.max_faces) + ")"));
      }
      if (source.face_index >= info->face_count) {
        return std::unexpected(makeError(FreetypeError::invalid_face_index, operation,
                                         "face index " + std::to_string(source.face_index) +
                                             " is not below the face count " +
                                             std::to_string(info->face_count)));
      }
    }

    auto impl = std::make_unique<Impl>(options.ft_limits.max_memory_bytes);
    impl->bytes.assign(source.bytes.begin(), source.bytes.end());

    FT_Library raw_library = nullptr;
    if (const FT_Error code = FT_New_Library(impl->budget.memory(), &raw_library); code != 0) {
      return std::unexpected(mapFtError(code, impl->budget, operation));
    }
    impl->library.reset(raw_library);
    // NOT FT_Init_FreeType / FT_Set_Default_Properties: they read the FREETYPE_PROPERTIES
    // environment variable, which would be a hidden input.
    FT_Add_Default_Modules(raw_library);
    for (const char *name : removed_modules) {
      if (FT_Module module = FT_Get_Module(raw_library, name); module != nullptr) {
        (void)FT_Remove_Module(raw_library, module);
      }
    }
    FT_Int major = 0;
    FT_Int minor = 0;
    FT_Int patch = 0;
    FT_Library_Version(raw_library, &major, &minor, &patch);
    if (major != FREETYPE_MAJOR || minor != FREETYPE_MINOR || patch != FREETYPE_PATCH) {
      return std::unexpected(makeError(FreetypeError::backend_version_mismatch, operation,
                                       "built with FreeType " + std::to_string(FREETYPE_MAJOR) +
                                           "." + std::to_string(FREETYPE_MINOR) + "." +
                                           std::to_string(FREETYPE_PATCH) + " headers, loaded " +
                                           std::to_string(major) + "." + std::to_string(minor) +
                                           "." + std::to_string(patch)));
    }
    const std::string version =
        std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);

    const auto *data = reinterpret_cast<const FT_Byte *>(impl->bytes.data());
    const auto size = static_cast<FT_Long>(impl->bytes.size());

    // Index -1 reads the face count only.
    FT_Long num_faces = 0;
    {
      FT_Face probe = nullptr;
      const FT_Error code = FT_New_Memory_Face(raw_library, data, size, -1, &probe);
      const ft::FaceHandle probe_owner(probe);
      if (code != 0) {
        return std::unexpected(mapFtError(code, impl->budget, operation));
      }
      num_faces = probe->num_faces;
    }
    if (num_faces <= 0) {
      return std::unexpected(
          makeError(FreetypeError::malformed_font, operation, "the font has no face"));
    }
    if (static_cast<std::uint64_t>(num_faces) > options.font_limits.max_faces) {
      return std::unexpected(makeError(FreetypeError::limit_exceeded, operation,
                                       "the font has " + std::to_string(num_faces) +
                                           " faces, more than FontLimits::max_faces (" +
                                           std::to_string(options.font_limits.max_faces) + ")"));
    }
    if (static_cast<std::uint64_t>(source.face_index) >= static_cast<std::uint64_t>(num_faces)) {
      return std::unexpected(makeError(FreetypeError::invalid_face_index, operation,
                                       "face index " + std::to_string(source.face_index) +
                                           " is not below the face count " +
                                           std::to_string(num_faces)));
    }

    FT_Face raw_face = nullptr;
    if (const FT_Error code = FT_New_Memory_Face(
            raw_library, data, size, static_cast<FT_Long>(source.face_index), &raw_face);
        code != 0) {
      const ft::FaceHandle owner(raw_face);
      return std::unexpected(mapFtError(code, impl->budget, operation));
    }
    impl->face.reset(raw_face);
    if (!FT_IS_SCALABLE(raw_face)) {
      return std::unexpected(makeError(FreetypeError::unsupported_font_kind, operation,
                                       "the face is not a scalable outline face"));
    }

    const FaceFacts facts{actual, source.face_index, static_cast<std::uint32_t>(num_faces)};
    auto description = describe(raw_face, facts, options, impl->budget, version.c_str());
    if (!description) {
      return std::unexpected(description.error());
    }
    if (auto valid = asset::validate(*description, options.font_limits); !valid) {
      return std::unexpected(valid.error());
    }
    impl->description = std::move(*description);
    return FontRasterizer(std::move(impl));
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{make_error_code(FreetypeError::out_of_memory)});
  }
}

} // namespace terreate::adapter::asset_freetype
