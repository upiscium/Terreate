#include <terreate/adapter/asset_freetype/rasterizer.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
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

auto makeFontError(asset::FontError code, const char *operation, const std::string &detail)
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
  FreetypeLimits ft_limits;
  // Whether the Unicode character map is selected (glyphIndex uses nothing else).
  bool unicode_cmap = false;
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

namespace {

auto invalidRasterizerError(const char *operation) -> terreate::Error {
  return makeError(FreetypeError::invalid_rasterizer, operation,
                   "the FontRasterizer was moved from");
}

// The glyph must be below the face's glyph count (FreeType would say invalid_argument otherwise).
auto checkGlyphRange(asset::GlyphId glyph, const asset::FontFace &face, const char *operation)
    -> terreate::Result<void> {
  if (glyph.value >= face.glyph_count) {
    return std::unexpected(makeFontError(asset::FontError::glyph_out_of_range, operation,
                                         "glyph " + std::to_string(glyph.value) +
                                             " is not below glyph_count " +
                                             std::to_string(face.glyph_count)));
  }
  return {};
}

auto toInt32(std::int64_t value, const char *operation, std::string_view what)
    -> terreate::Result<std::int32_t> {
  if (value < std::numeric_limits<std::int32_t>::min() ||
      value > std::numeric_limits<std::int32_t>::max()) {
    return std::unexpected(makeFontError(asset::FontError::size_overflow, operation,
                                         std::string(what) + " does not fit a 32-bit integer"));
  }
  return static_cast<std::int32_t>(value);
}

// The largest em the Adapter hands to FreeType whatever the caller's limit says: it keeps
// FreeType's 16.16 scale arithmetic far from overflow.
constexpr float max_supported_em_pixels = 16384.0F;
constexpr std::int64_t coordinate_limit = std::int64_t{1} << 40;
constexpr FT_F26Dot6 dpi = 72; // 72 dpi: points are pixels, so the 26.6 size is the 26.6 em

auto hintingName(HintingMode mode) -> const char * {
  return mode == HintingMode::font_native ? "font_native" : "none";
}

// The pixel box of an outline's control box: the 26.6 box rounded outwards to whole pixels, which
// is the box FreeType's smooth rasterizer renders.
struct PixelBox {
  std::int64_t width = 0;
  std::int64_t height = 0;
};

auto pixelBox(FT_Outline &outline, const char *operation) -> terreate::Result<PixelBox> {
  if (outline.n_points <= 0) {
    return PixelBox{};
  }
  FT_BBox box{};
  FT_Outline_Get_CBox(&outline, &box);
  for (const std::int64_t value :
       {static_cast<std::int64_t>(box.xMin), static_cast<std::int64_t>(box.xMax),
        static_cast<std::int64_t>(box.yMin), static_cast<std::int64_t>(box.yMax)}) {
    if (value > coordinate_limit || value < -coordinate_limit) {
      return std::unexpected(makeError(FreetypeError::limit_exceeded, operation,
                                       "the outline's coordinates are out of range"));
    }
  }
  const auto floor_px = [](FT_Pos value) { return static_cast<std::int64_t>(value) >> 6; };
  const auto ceil_px = [](FT_Pos value) { return (static_cast<std::int64_t>(value) + 63) >> 6; };
  return PixelBox{ceil_px(box.xMax) - floor_px(box.xMin), ceil_px(box.yMax) - floor_px(box.yMin)};
}

} // namespace

auto FontRasterizer::glyphIndex(char32_t codepoint) -> terreate::Result<asset::GlyphId> {
  constexpr const char *operation = "FontRasterizer::glyphIndex";
  if (impl_ == nullptr) {
    return std::unexpected(invalidRasterizerError(operation));
  }
  const bool surrogate = codepoint >= U'\xD800' && codepoint <= U'\xDFFF';
  if (!impl_->unicode_cmap || codepoint > U'\U0010FFFF' || surrogate) {
    return asset::GlyphId{0};
  }
  const FT_UInt index = FT_Get_Char_Index(impl_->face.get(), static_cast<FT_ULong>(codepoint));
  if (index >= impl_->description.glyph_count) {
    return asset::GlyphId{0};
  }
  return asset::GlyphId{static_cast<std::uint32_t>(index)};
}

auto FontRasterizer::metrics(asset::GlyphId glyph) -> terreate::Result<asset::GlyphMetrics> {
  constexpr const char *operation = "FontRasterizer::metrics";
  try {
    if (impl_ == nullptr) {
      return std::unexpected(invalidRasterizerError(operation));
    }
    if (auto range = checkGlyphRange(glyph, impl_->description, operation); !range) {
      return std::unexpected(range.error());
    }
    impl_->budget.resetExceeded();
    FT_Face face = impl_->face.get();
    if (const FT_Error code = FT_Load_Glyph(
            face, glyph.value, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP);
        code != 0) {
      return std::unexpected(mapFtError(code, impl_->budget, operation));
    }
    if (impl_->budget.exceeded()) {
      return std::unexpected(makeError(FreetypeError::out_of_memory, operation,
                                       "the memory budget was exceeded loading the glyph"));
    }
    const FT_Glyph_Metrics &raw = face->glyph->metrics;
    asset::GlyphMetrics out;
    out.glyph = glyph;
    const auto advance_x = toInt32(raw.horiAdvance, operation, "the horizontal advance");
    const auto bearing_x = toInt32(raw.horiBearingX, operation, "the left bearing");
    const auto bearing_y =
        toInt32(-static_cast<std::int64_t>(raw.horiBearingY), operation, "the top bearing");
    const auto width = toInt32(raw.width, operation, "the width");
    const auto height = toInt32(raw.height, operation, "the height");
    for (const auto *part : {&advance_x, &bearing_x, &bearing_y, &width, &height}) {
      if (!part->has_value()) {
        return std::unexpected(part->error());
      }
    }
    out.advance_x = *advance_x;
    out.bearing_x = *bearing_x;
    out.bearing_y = *bearing_y;
    out.width = *width;
    out.height = *height;
    if (FT_HAS_VERTICAL(face) != 0) {
      const auto advance_y = toInt32(raw.vertAdvance, operation, "the vertical advance");
      if (!advance_y) {
        return std::unexpected(advance_y.error());
      }
      out.advance_y = *advance_y;
    }
    out.has_outline = face->glyph->format == FT_GLYPH_FORMAT_OUTLINE;
    out.is_color = false;
    if (auto valid = asset::validate(out, impl_->description); !valid) {
      return std::unexpected(valid.error());
    }
    return out;
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{make_error_code(FreetypeError::out_of_memory)});
  }
}

auto FontRasterizer::rasterize(asset::GlyphId glyph, const RasterizeOptions &options)
    -> terreate::Result<std::optional<asset::GlyphBitmap>> {
  constexpr const char *operation = "FontRasterizer::rasterize";
  try {
    if (impl_ == nullptr) {
      return std::unexpected(invalidRasterizerError(operation));
    }
    if (auto scale = asset::validate(options.scale); !scale) {
      return std::unexpected(scale.error());
    }
    const auto em_q6 = asset::quantizeEmPixels(options.scale.em_pixels);
    if (!em_q6) {
      return std::unexpected(em_q6.error());
    }
    const RasterLimits &limits = options.limits;
    // The comparisons are written so that NaN fails them.
    if (!(limits.max_em_pixels > 0.0F && limits.max_em_pixels <= max_supported_em_pixels)) {
      return std::unexpected(
          makeError(FreetypeError::invalid_option, operation,
                    "RasterLimits::max_em_pixels must be finite and in (0, 16384]"));
    }
    const auto max_em_q6 = asset::quantizeEmPixels(limits.max_em_pixels);
    if (!max_em_q6) {
      return std::unexpected(makeError(FreetypeError::invalid_option, operation,
                                       "RasterLimits::max_em_pixels is below 1/128 pixel"));
    }
    if (*em_q6 > *max_em_q6) {
      return std::unexpected(makeError(FreetypeError::limit_exceeded, operation,
                                       "em_pixels " + std::to_string(options.scale.em_pixels) +
                                           " is above RasterLimits::max_em_pixels " +
                                           std::to_string(limits.max_em_pixels)));
    }
    if (auto range = checkGlyphRange(glyph, impl_->description, operation); !range) {
      return std::unexpected(range.error());
    }

    ft::MemoryBudget &budget = impl_->budget;
    budget.resetExceeded();
    FT_Face face = impl_->face.get();
    // ppem = em_q6 / 64 at 72 dpi; the same em_q6 therefore gives the same bitmap.
    const auto size = static_cast<FT_F26Dot6>(*em_q6);
    if (const FT_Error code = FT_Set_Char_Size(face, size, size, dpi, dpi); code != 0) {
      return std::unexpected(mapFtError(code, budget, operation));
    }
    if (options.hinting != HintingMode::none && options.hinting != HintingMode::font_native) {
      return std::unexpected(makeError(FreetypeError::invalid_option, operation,
                                       "RasterizeOptions::hinting is not a HintingMode"));
    }
    FT_Int32 load_flags = FT_LOAD_NO_AUTOHINT | FT_LOAD_NO_BITMAP;
    if (options.hinting == HintingMode::none) {
      load_flags |= FT_LOAD_NO_HINTING;
    }
    if (const FT_Error code = FT_Load_Glyph(face, glyph.value, load_flags); code != 0) {
      return std::unexpected(mapFtError(code, budget, operation));
    }
    if (budget.exceeded()) {
      return std::unexpected(makeError(FreetypeError::out_of_memory, operation,
                                       "the memory budget was exceeded loading the glyph"));
    }
    FT_GlyphSlot slot = face->glyph;
    if (slot->format != FT_GLYPH_FORMAT_OUTLINE) {
      return std::unexpected(makeError(FreetypeError::unsupported_glyph, operation,
                                       "the glyph is not an outline glyph"));
    }
    if (static_cast<std::uint64_t>(slot->outline.n_points) > impl_->ft_limits.max_outline_points) {
      return std::unexpected(
          makeError(FreetypeError::limit_exceeded, operation,
                    "the outline has " + std::to_string(slot->outline.n_points) +
                        " points, more than FreetypeLimits::max_outline_points"));
    }
    if (static_cast<std::uint64_t>(slot->outline.n_contours) > impl_->ft_limits.max_contours) {
      return std::unexpected(makeError(FreetypeError::limit_exceeded, operation,
                                       "the outline has " +
                                           std::to_string(slot->outline.n_contours) +
                                           " contours, more than FreetypeLimits::max_contours"));
    }

    // The size of the bitmap is known from the outline before anything is rendered.
    const auto box = pixelBox(slot->outline, operation);
    if (!box) {
      return std::unexpected(box.error());
    }
    if (box->width == 0 || box->height == 0) {
      return std::optional<asset::GlyphBitmap>{}; // no ink (a space)
    }
    asset::DecodeLimits bitmap_limits;
    bitmap_limits.max_dimension = limits.max_bitmap_dimension;
    bitmap_limits.max_pixels = limits.max_bitmap_pixels;
    constexpr auto saturateU32 = [](std::int64_t value) {
      return static_cast<std::uint32_t>(
          std::min<std::int64_t>(value, std::numeric_limits<std::uint32_t>::max()));
    };
    if (auto fits = asset::checkImageSize(saturateU32(box->width), saturateU32(box->height), 1,
                                          bitmap_limits);
        !fits) {
      return std::unexpected(fits.error());
    }
    // Both factors are within the limits now, so the product cannot wrap. FreeType may pad a row
    // to a multiple of 4 bytes.
    const auto row_bytes = static_cast<std::uint64_t>((box->width + 3) & ~std::int64_t{3});
    const std::uint64_t estimate = row_bytes * static_cast<std::uint64_t>(box->height);
    if (estimate > budget.remaining()) {
      return std::unexpected(makeError(FreetypeError::out_of_memory, operation,
                                       "the bitmap (" + std::to_string(estimate) +
                                           " bytes) does not fit the FreeType memory budget"));
    }

    if (const FT_Error code = FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL); code != 0) {
      return std::unexpected(mapFtError(code, budget, operation));
    }
    if (budget.exceeded()) {
      return std::unexpected(makeError(FreetypeError::out_of_memory, operation,
                                       "the memory budget was exceeded rendering the glyph"));
    }
    const FT_Bitmap &bitmap = slot->bitmap;
    if (slot->format != FT_GLYPH_FORMAT_BITMAP || bitmap.pixel_mode != FT_PIXEL_MODE_GRAY ||
        (bitmap.rows != 0 && bitmap.buffer == nullptr)) {
      return std::unexpected(makeError(FreetypeError::backend_failure, operation,
                                       "FreeType did not produce an 8-bit gray bitmap"));
    }
    if (bitmap.width == 0 || bitmap.rows == 0) {
      return std::optional<asset::GlyphBitmap>{};
    }
    // The estimate and the bitmap agree; the check is repeated on what was actually made.
    if (auto fits = asset::checkImageSize(bitmap.width, bitmap.rows, 1, bitmap_limits); !fits) {
      return std::unexpected(fits.error());
    }
    const std::int64_t pitch = bitmap.pitch;
    if (pitch > -static_cast<std::int64_t>(bitmap.width) &&
        pitch < static_cast<std::int64_t>(bitmap.width)) {
      return std::unexpected(makeError(FreetypeError::backend_failure, operation,
                                       "FreeType's bitmap pitch is smaller than its width"));
    }
    const auto top =
        toInt32(-static_cast<std::int64_t>(slot->bitmap_top), operation, "the top bearing");
    if (!top) {
      return std::unexpected(top.error());
    }

    asset::GlyphBitmap out;
    out.key = asset::GlyphKey{impl_->description.id, glyph};
    out.kind = asset::GlyphRasterKind::coverage;
    out.bearing_x_px = slot->bitmap_left;
    out.bearing_y_px = *top;
    const std::size_t width = bitmap.width;
    const std::size_t rows = bitmap.rows;
    out.image.format = asset::PixelFormat::r8;
    out.image.interpretation = asset::ColorInterpretation::linear;
    out.image.alpha = asset::AlphaMode::none;
    out.image.extent = asset::ImageExtent{bitmap.width, bitmap.rows, 1};
    out.image.array_layers = 1;
    out.image.mip_levels = 1;
    out.image.data.resize(width * rows);
    // `pitch` is the offset to add to go one row down, whatever the flow, and `buffer` is the top
    // row.
    const unsigned char *source = bitmap.buffer;
    for (std::size_t row = 0; row < rows; ++row) {
      const unsigned char *line = source + static_cast<std::ptrdiff_t>(row) * pitch;
      std::memcpy(out.image.data.data() + row * width, line, width);
    }
    asset::ImageSubresource level;
    level.mip = 0;
    level.layer = 0;
    level.offset = 0;
    level.row_pitch = width;
    level.slice_pitch = width * rows;
    out.image.subresources.push_back(level);
    out.custom.push_back(entry("freetype.hinting", hintingName(options.hinting)));
    if (auto valid = asset::validate(out); !valid) {
      return std::unexpected(valid.error());
    }
    return std::optional<asset::GlyphBitmap>{std::move(out)};
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{make_error_code(FreetypeError::out_of_memory)});
  }
}

namespace {

// Receives FreeType's decomposition of an outline (FT_Outline_Decompose, shift 0, delta 0, so the
// numbers are the font units) and writes the Asset contours: y is negated, the order is kept. The
// callbacks are called from C code and must not throw: a failure is recorded and a nonzero value
// stops the decomposition.
class OutlineBuilder {
public:
  [[nodiscard]] auto overflowed() const noexcept -> bool { return overflow_; }
  [[nodiscard]] auto outOfMemory() const noexcept -> bool { return out_of_memory_; }

  // The decomposition ended: the last contour's closing line is dropped.
  void finish() noexcept { dropClosingLine(); }

  [[nodiscard]] auto take() noexcept -> std::vector<asset::OutlineContour> {
    return std::move(contours_);
  }

  static auto moveTo(const FT_Vector *to, void *user) noexcept -> int {
    return self(user).begin(*to);
  }

  static auto lineTo(const FT_Vector *to, void *user) noexcept -> int {
    return self(user).add(asset::OutlineSegmentKind::line, {nullptr, nullptr}, *to);
  }

  // FreeType fixes these signatures (adjacent pointers of one type); distinct template parameters
  // keep the points from being swappable by mistake.
  template <typename Control = FT_Vector, typename To = FT_Vector>
  static auto conicTo(const Control *control, const To *to, void *user) noexcept -> int {
    return self(user).add(asset::OutlineSegmentKind::quadratic, {control, nullptr}, *to);
  }

  template <typename First = FT_Vector, typename Second = FT_Vector, typename To = FT_Vector>
  static auto cubicTo(const First *first, const Second *second, const To *to, void *user) noexcept
      -> int {
    return self(user).add(asset::OutlineSegmentKind::cubic, {first, second}, *to);
  }

private:
  static auto self(void *user) noexcept -> OutlineBuilder & {
    return *static_cast<OutlineBuilder *>(user);
  }

  // y is negated; both coordinates must fit int32 (the range check of the contract itself,
  // asset::outline_coordinate_limit, is validate's).
  auto convert(const FT_Vector &vector, asset::OutlinePoint &out) noexcept -> bool {
    const auto x = static_cast<std::int64_t>(vector.x);
    const auto y = -static_cast<std::int64_t>(vector.y);
    constexpr std::int64_t lowest = std::numeric_limits<std::int32_t>::min();
    constexpr std::int64_t highest = std::numeric_limits<std::int32_t>::max();
    if (x < lowest || x > highest || y < lowest || y > highest) {
      overflow_ = true;
      return false;
    }
    out.x = static_cast<std::int32_t>(x);
    out.y = static_cast<std::int32_t>(y);
    return true;
  }

  // FreeType ends every contour that does not end in a curve with a line to the start point. The
  // contract closes a contour implicitly, so that line is not stored; a contour never loses its
  // only segment.
  void dropClosingLine() noexcept {
    if (contours_.empty()) {
      return;
    }
    auto &segments = contours_.back().segments;
    if (segments.size() > 1 && segments.back().kind == asset::OutlineSegmentKind::line &&
        segments.back().end == contours_.back().start) {
      segments.pop_back();
    }
  }

  auto begin(const FT_Vector &to) noexcept -> int {
    dropClosingLine();
    try {
      asset::OutlineContour contour;
      if (!convert(to, contour.start)) {
        return 1;
      }
      contour.closed = true;
      contours_.push_back(std::move(contour));
      return 0;
    } catch (...) { // nothing may escape into C code
      out_of_memory_ = true;
      return 1;
    }
  }

  // `controls` are the control points the kind uses (null for the unused ones).
  auto add(asset::OutlineSegmentKind kind, const std::array<const FT_Vector *, 2> &controls,
           const FT_Vector &to) noexcept -> int {
    asset::OutlineSegment segment;
    segment.kind = kind;
    if ((controls[0] != nullptr && !convert(*controls[0], segment.c1)) ||
        (controls[1] != nullptr && !convert(*controls[1], segment.c2)) ||
        !convert(to, segment.end)) {
      return 1;
    }
    try {
      contours_.back().segments.push_back(segment);
      return 0;
    } catch (...) { // bad_alloc, or length_error: nothing may escape into C code
      out_of_memory_ = true;
      return 1;
    }
  }

  std::vector<asset::OutlineContour> contours_;
  bool overflow_ = false;
  bool out_of_memory_ = false;
};

} // namespace

auto FontRasterizer::outline(asset::GlyphId glyph, const OutlineOptions &options)
    -> terreate::Result<asset::GlyphOutline> {
  constexpr const char *operation = "FontRasterizer::outline";
  try {
    if (impl_ == nullptr) {
      return std::unexpected(invalidRasterizerError(operation));
    }
    if (auto range = checkGlyphRange(glyph, impl_->description, operation); !range) {
      return std::unexpected(range.error());
    }
    ft::MemoryBudget &budget = impl_->budget;
    budget.resetExceeded();
    FT_Face face = impl_->face.get();
    if (const FT_Error code = FT_Load_Glyph(
            face, glyph.value, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP);
        code != 0) {
      return std::unexpected(mapFtError(code, budget, operation));
    }
    if (budget.exceeded()) {
      return std::unexpected(makeError(FreetypeError::out_of_memory, operation,
                                       "the memory budget was exceeded loading the glyph"));
    }
    FT_GlyphSlot slot = face->glyph;
    if (slot->format != FT_GLYPH_FORMAT_OUTLINE) {
      return std::unexpected(makeError(FreetypeError::unsupported_glyph, operation,
                                       "the glyph is not an outline glyph"));
    }
    FT_Outline &raw = slot->outline;
    if (raw.n_points < 0 || raw.n_contours < 0) {
      return std::unexpected(makeError(FreetypeError::malformed_font, operation,
                                       "FreeType reported a negative point or contour count"));
    }
    if (static_cast<std::uint64_t>(raw.n_points) > impl_->ft_limits.max_outline_points) {
      return std::unexpected(
          makeError(FreetypeError::limit_exceeded, operation,
                    "the outline has " + std::to_string(raw.n_points) +
                        " points, more than FreetypeLimits::max_outline_points"));
    }
    if (static_cast<std::uint64_t>(raw.n_contours) > impl_->ft_limits.max_contours) {
      return std::unexpected(makeError(FreetypeError::limit_exceeded, operation,
                                       "the outline has " + std::to_string(raw.n_contours) +
                                           " contours, more than FreetypeLimits::max_contours"));
    }
    if (static_cast<std::uint64_t>(raw.n_contours) > options.limits.max_contours) {
      return std::unexpected(makeFontError(asset::FontError::outline_limit_exceeded, operation,
                                           "the outline has " + std::to_string(raw.n_contours) +
                                               " contours, more than OutlineLimits::max_contours " +
                                               std::to_string(options.limits.max_contours)));
    }

    OutlineBuilder builder;
    FT_Outline_Funcs funcs{};
    funcs.move_to = &OutlineBuilder::moveTo;
    funcs.line_to = &OutlineBuilder::lineTo;
    funcs.conic_to = &OutlineBuilder::conicTo<>;
    funcs.cubic_to = &OutlineBuilder::cubicTo<>;
    funcs.shift = 0;
    funcs.delta = 0;
    const FT_Error code =
        raw.n_contours == 0 ? FT_Error{0} : FT_Outline_Decompose(&raw, &funcs, &builder);
    builder.finish();
    if (builder.overflowed()) {
      return std::unexpected(makeFontError(asset::FontError::size_overflow, operation,
                                           "an outline coordinate does not fit a 32-bit integer"));
    }
    if (builder.outOfMemory() || budget.exceeded()) {
      return std::unexpected(makeError(FreetypeError::out_of_memory, operation,
                                       "memory ran out converting the outline"));
    }
    if (code != 0) {
      return std::unexpected(mapFtError(code, budget, operation));
    }

    asset::GlyphOutline out;
    out.glyph = glyph;
    out.contours = builder.take();
    out.fill_rule = asset::OutlineFillRule::non_zero;
    if (auto valid = asset::validate(out, options.limits, impl_->description); !valid) {
      return std::unexpected(valid.error());
    }
    return out;
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{make_error_code(FreetypeError::out_of_memory)});
  }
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
    impl->ft_limits = options.ft_limits;
    impl->unicode_cmap = FT_Select_Charmap(raw_face, FT_ENCODING_UNICODE) == 0;
    return FontRasterizer(std::move(impl));
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{make_error_code(FreetypeError::out_of_memory)});
  }
}

} // namespace terreate::adapter::asset_freetype
