#include <terreate/asset/text_shaper.hpp>

#include <new>
#include <string>
#include <utility>

#include "text_shape_pieces.hpp"

namespace terreate::asset {
namespace {

std::unexpected<Error> fail(TextShapeError error, const char *operation,
                            const std::string &detail) {
  try {
    return std::unexpected(Error{make_error_code(error), operation, detail});
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(error)});
  }
}

// The text of an underlying error for the message of invalid_shape_result.
std::string describe(const Error &error) {
  std::string text = error.code().message();
  if (!error.detail().empty())
    text += ": " + error.detail();
  return text;
}

// One run as the framework assembles it, before the glyph range is known.
ShapedRun makeRun(const detail::ShapePiece &piece, const FontFace &face,
                  const ShapeRequest &request) {
  ShapedRun shaped;
  shaped.font = piece.run.font;
  shaped.units = face.units;
  shaped.direction = piece.direction;
  shaped.script = request.script;
  shaped.bidi_level = piece.level;
  shaped.text_begin = piece.run.text_begin;
  shaped.text_end = piece.run.text_end;
  return shaped;
}

// The capability gate of step 3.
terreate::Result<void> gate(const ShapeRequest &request, const ShaperCapabilities &capabilities) {
  if (request.direction == Direction::rtl && !capabilities.bidi)
    return fail(TextShapeError::unsupported_direction, "shapeText",
                "the shaper cannot shape right-to-left text (ShaperCapabilities::bidi)");
  if (!capabilities.complex_scripts && !isSimpleScript(request.script))
    return fail(TextShapeError::unsupported_script, "shapeText",
                "the shaper cannot shape this script (ShaperCapabilities::complex_scripts)");
  return {};
}

// Shapes every piece into `result`.
terreate::Result<void> shapeRuns(const ShapeRequest &request, const FontSet &set, ShaperView shaper,
                                 const ShapeLimits &limits,
                                 std::span<const DecodedCodepoint> codepoints,
                                 std::span<const detail::ShapePiece> pieces, ShapeResult &result) {
  ShapedRunOut out;
  for (const detail::ShapePiece &piece : pieces) {
    const RunShapeHints hints{piece.direction, request.script, request.language.view(),
                              request.features};
    const FontFace *face = set.find(piece.run.font);
    if (face == nullptr)
      return fail(TextShapeError::unknown_font, "shapeText",
                  "font " + std::to_string(piece.run.font.value) + " is not in the font set");
    out.glyphs.clear();
    if (const auto shaped = shaper.shape(piece.run, codepoints, hints, out); !shaped)
      return shaped;
    // result.glyphs.size() <= max_glyphs holds here, so the subtraction cannot wrap.
    if (out.glyphs.size() > limits.max_glyphs - result.glyphs.size())
      return fail(TextShapeError::limit_exceeded, "shapeText",
                  "more than " + std::to_string(limits.max_glyphs) + " glyphs");
    ShapedRun shaped_run = makeRun(piece, *face, request);
    shaped_run.glyph_begin = static_cast<std::uint32_t>(result.glyphs.size());
    result.glyphs.insert(result.glyphs.end(), out.glyphs.begin(), out.glyphs.end());
    shaped_run.glyph_end = static_cast<std::uint32_t>(result.glyphs.size());
    result.runs.push_back(shaped_run);
  }
  return {};
}

terreate::Result<ShapeResult> shapeChecked(const ShapeRequest &request, const FontSet &set,
                                           FallbackSelector selector, ShaperView shaper,
                                           const ShapeLimits &limits) {
  std::vector<DecodedCodepoint> codepoints;
  if (const auto decoded = decodeUtf8(request.text, request.utf8, codepoints, limits); !decoded)
    return std::unexpected(decoded.error());
  const auto runs = itemizeFonts(codepoints, set, request.font, selector, request.missing, limits);
  if (!runs)
    return std::unexpected(runs.error());
  std::vector<detail::ShapePiece> pieces;
  pieces.reserve(runs->size());
  const std::uint8_t level = request.direction == Direction::rtl ? 1 : 0;
  for (const TextRun &run : *runs)
    pieces.push_back({run, request.direction, level});
  return detail::shapePieces(request, set, shaper, limits, codepoints, pieces);
}

} // namespace

auto detail::shapePieces(const ShapeRequest &request, const FontSet &set, ShaperView shaper,
                         const ShapeLimits &limits, std::span<const DecodedCodepoint> codepoints,
                         std::span<const ShapePiece> pieces) -> terreate::Result<ShapeResult> {
  ShapeResult result;
  if (const auto done = shapeRuns(request, set, shaper, limits, codepoints, pieces, result); !done)
    return std::unexpected(done.error());
  if (const auto valid = validate(result, request.text.size(), set, limits); !valid)
    return fail(TextShapeError::invalid_shape_result, "shapeText",
                "the shaper's output breaks the contract: " + describe(valid.error()));
  return result;
}

auto isSimpleScript(ScriptTag script) noexcept -> bool {
  return script == kScriptLatn || script == kScriptCyrl || script == kScriptGrek ||
         script == kScriptZyyy || script == kScriptZinh;
}

auto ShaperView::shape(const TextRun &run, std::span<const DecodedCodepoint> codepoints,
                       const RunShapeHints &hints, ShapedRunOut &out) const
    -> terreate::Result<void> {
  if (callback_ == nullptr)
    return fail(TextShapeError::shaper_not_bound, "ShaperView::shape", "no shaper is bound");
  return callback_(run, codepoints, hints, out, state_);
}

auto GlyphSourceView::glyphIndex(FontId font, char32_t codepoint) const
    -> terreate::Result<GlyphId> {
  if (index_ == nullptr)
    return fail(TextShapeError::glyph_source_not_bound, "GlyphSourceView::glyphIndex",
                "no glyph source is bound");
  return index_(state_, font, codepoint);
}

auto GlyphSourceView::glyphAdvance(FontId font, GlyphId glyph) const
    -> terreate::Result<std::int32_t> {
  if (advance_ == nullptr)
    return fail(TextShapeError::glyph_source_not_bound, "GlyphSourceView::glyphAdvance",
                "no glyph source is bound");
  return advance_(state_, font, glyph);
}

auto SimpleShaper::operator()(const TextRun &run, std::span<const DecodedCodepoint> codepoints,
                              const RunShapeHints &hints, ShapedRunOut &out) const
    -> terreate::Result<void> {
  if (hints.direction != Direction::ltr)
    return fail(TextShapeError::unsupported_direction, "SimpleShaper",
                "the simple shaper shapes left-to-right text only");
  if (!isSimpleScript(hints.script))
    return fail(TextShapeError::unsupported_script, "SimpleShaper",
                "the simple shaper shapes Latn, Cyrl, Grek, Zyyy and Zinh only");
  if (run.cp_begin > run.cp_end || run.cp_end > codepoints.size())
    return fail(TextShapeError::invalid_run, "SimpleShaper",
                "the run's code point range is not inside the decoded text");
  const std::size_t before = out.glyphs.size();
  try {
    out.glyphs.reserve(before + (run.cp_end - run.cp_begin));
    for (std::uint32_t i = run.cp_begin; i < run.cp_end; ++i) {
      const DecodedCodepoint &point = codepoints[i];
      const auto glyph = source_.glyphIndex(run.font, point.cp);
      if (!glyph) {
        out.glyphs.resize(before);
        return std::unexpected(glyph.error());
      }
      const auto advance = source_.glyphAdvance(run.font, *glyph);
      if (!advance) {
        out.glyphs.resize(before);
        return std::unexpected(advance.error());
      }
      ShapedGlyph shaped;
      shaped.glyph = GlyphKey{run.font, *glyph};
      shaped.x_advance = *advance;
      shaped.cluster = point.byte_offset;
      shaped.flags = glyph->value == 0 ? ShapedGlyphFlags::notdef : ShapedGlyphFlags::none;
      out.glyphs.push_back(shaped);
    }
  } catch (const std::bad_alloc &) {
    out.glyphs.resize(before);
    return fail(TextShapeError::size_overflow, "SimpleShaper",
                "memory for the glyphs could not be allocated");
  }
  return {};
}

auto shapeText(const ShapeRequest &request, const FontSet &set, FallbackSelector selector,
               ShaperView shaper, const ShaperCapabilities &capabilities, const ShapeLimits &limits)
    -> terreate::Result<ShapeResult> {
  if (const auto valid = validate(request, set, limits); !valid)
    return std::unexpected(valid.error());
  if (!shaper)
    return fail(TextShapeError::shaper_not_bound, "shapeText", "no shaper is bound");
  if (const auto allowed = gate(request, capabilities); !allowed)
    return std::unexpected(allowed.error());
  try {
    return shapeChecked(request, set, selector, shaper, limits);
  } catch (const std::bad_alloc &) {
    return fail(TextShapeError::size_overflow, "shapeText",
                "memory for the result could not be allocated");
  }
}

} // namespace terreate::asset
