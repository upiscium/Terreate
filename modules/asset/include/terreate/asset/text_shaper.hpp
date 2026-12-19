#ifndef TERREATE_ASSET_TEXT_SHAPER_HPP
#define TERREATE_ASSET_TEXT_SHAPER_HPP

// The pluggable shaper contract of #301 (part 2): ShaperView (a non-owning view of an application
// or adapter shaper), ShaperCapabilities, GlyphSourceView (the cmap and advance lookup a shaper
// without a font parser uses), the reference SimpleShaper (one glyph per code point, left to
// right, no ligatures or kerning) and shapeText, which ties validation, UTF-8 decoding, font
// itemization, the shaper and the validation of its output together. CPU-only, deterministic, no
// hidden state, no threads and no third-party include. The rules are in
// docs/architecture/asset.md, "Text shaping contract (#301)".

#include <concepts>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

#include <terreate/asset/font.hpp>
#include <terreate/asset/text_itemize.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// `Cyrl`, the Cyrillic script.
inline constexpr ScriptTag kScriptCyrl{0x4379726CU};
/// `Grek`, the Greek script.
inline constexpr ScriptTag kScriptGrek{0x4772656BU};

/// Whether `script` is one of the scripts a shaper WITHOUT ShaperCapabilities::complex_scripts is
/// trusted with: `Latn`, `Cyrl`, `Grek`, `Zyyy` (common) and `Zinh` (inherited). They are written
/// left to right with one glyph per code point in the plain case (no contextual forms, no
/// reordering). Accented Latin, Cyrillic or Greek written with combining marks gets the marks as
/// glyphs of their own, drawn at the pen, not attached to the base: attaching marks needs a
/// shaper with mark positioning (ShaperCapabilities::complex_scripts).
[[nodiscard]] auto isSimpleScript(ScriptTag script) noexcept -> bool;

/// What a shaper was asked to do for one run, besides the run itself. Borrowed: valid for the
/// call only.
struct RunShapeHints {
  /// The direction of the whole request.
  Direction direction = Direction::ltr;
  /// The script of the whole request.
  ScriptTag script{};
  /// The language of the whole request; empty when unspecified.
  std::string_view language{};
  /// ALL features of the request, unfiltered; their `start` and `end` are byte offsets into the
  /// original text, so the shaper applies a feature to the part inside the run's text range.
  /// A shaper without the feature support ignores them.
  std::span<const ShapeFeature> features{};
};

/// What a shaper returns for one run. The framework (shapeText) fills the ShapedRun (font, units,
/// direction, script, bidi level, text and glyph ranges) around it, so a shaper only produces the
/// glyphs.
struct ShapedRunOut {
  /// The glyphs of the run in the VISUAL order of the contract (ShapeResult): the shaper APPENDS
  /// to this vector (shapeText passes it empty). Every glyph's key has the run's font.
  std::vector<ShapedGlyph> glyphs{};
};

/// What a shaper can do. The facts are reported by the shaper object (SimpleShaper::capabilities)
/// and handed to shapeText, which rejects a request the shaper cannot serve BEFORE any shaping.
/// A default-constructed value is the reference shaper: everything false.
struct ShaperCapabilities {
  /// The shaper applies pair kerning. Informational: features are never rejected.
  bool kerning = false;
  /// The shaper forms ligatures. Informational.
  bool ligatures = false;
  /// The shaper handles scripts outside isSimpleScript (contextual forms, reordering, mark
  /// positioning). Without it shapeText rejects such a script with unsupported_script.
  bool complex_scripts = false;
  /// The shaper handles Direction::rtl runs (glyphs in visual order, decreasing clusters). Without
  /// it shapeText rejects rtl with unsupported_direction. It does NOT mean the shaper runs the
  /// bidirectional algorithm: one request is one direction.
  bool bidi = false;
  /// The shaper can split a text by script itself. RESERVED: shapeText shapes one script per
  /// request and does not consult it yet.
  bool script_itemize = false;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const ShaperCapabilities &,
                                                 const ShaperCapabilities &) noexcept = default;
};

/// A non-owning view of a shaper, a callable
/// `Result<void>(const TextRun &run, std::span<const DecodedCodepoint> codepoints,
/// const RunShapeHints &hints, ShapedRunOut &out)`, in the style of FallbackSelector.
///
/// `codepoints` is the WHOLE decoded text (context for the shaper); the run is
/// `codepoints[run.cp_begin, run.cp_end)`, and its text range and font are in `run`. The shaper
/// appends the glyphs of the run to `out.glyphs` in visual order, with `cluster` values that are
/// byte offsets into the original text (DecodedCodepoint::byte_offset) and glyph keys of
/// `run.font`; shapeText validates the whole result afterwards.
///
/// The view never owns the callable: the caller keeps it alive for as long as the view is used,
/// and the view is cheap to copy. `bind` takes a non-const lvalue (a temporary or a const object
/// is refused at compile time). The callable must be thread-safe when the view is shared across
/// threads. An exception thrown by the callable propagates unchanged.
class ShaperView {
private:
  using Callback = terreate::Result<void> (*)(const TextRun &, std::span<const DecodedCodepoint>,
                                              const RunShapeHints &, ShapedRunOut &, void *);

  constexpr ShaperView(Callback callback, void *state) noexcept
      : callback_(callback), state_(state) {}

  template <typename Target>
  static auto invoke(const TextRun &run, std::span<const DecodedCodepoint> codepoints,
                     const RunShapeHints &hints, ShapedRunOut &out, void *state)
      -> terreate::Result<void> {
    return std::invoke(*static_cast<Target *>(state), run, codepoints, hints, out);
  }

  Callback callback_ = nullptr;
  void *state_ = nullptr;

public:
  /// An unbound view: shaping through it fails with TextShapeError::shaper_not_bound.
  constexpr ShaperView() noexcept = default;

  /// Binds a borrowed callable object without allocating or taking ownership.
  template <typename Target>
    requires std::is_object_v<Target> && std::is_same_v<Target, std::remove_cv_t<Target>> &&
             std::is_invocable_r_v<terreate::Result<void>, Target &, const TextRun &,
                                   std::span<const DecodedCodepoint>, const RunShapeHints &,
                                   ShapedRunOut &>
  [[nodiscard]] static constexpr ShaperView bind(Target &target) noexcept {
    return ShaperView{&invoke<Target>, static_cast<void *>(std::addressof(target))};
  }

  /// Whether a callable is bound.
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return callback_ != nullptr; }

  /// Calls the bound callable (TextShapeError::shaper_not_bound when unbound).
  [[nodiscard]] auto shape(const TextRun &run, std::span<const DecodedCodepoint> codepoints,
                           const RunShapeHints &hints, ShapedRunOut &out) const
      -> terreate::Result<void>;
};

/// A non-owning view of the font data a shaper without a font parser needs: the character map and
/// the advances. Asset has no font parser, so this is how the SimpleShaper reads a font; a later
/// Adapter binds it to FreeType. Like ShaperView it never owns the object and is cheap to copy.
///
/// The bound object has two members, callable on a non-const lvalue:
/// - `Result<GlyphId> glyphIndex(FontId font, char32_t codepoint)`: the glyph of `font` for the
///   code point; GlyphId{0} (`.notdef`) for a code point the font does not map.
/// - `Result<std::int32_t> glyphAdvance(FontId font, GlyphId glyph)`: the horizontal advance of
///   the glyph in FONT UNITS of `font`.
/// Kerning is not part of this version (pair adjustment is a third callable that can be added
/// later without changing these two). `bind` takes a non-const lvalue (a temporary or a const
/// object is refused at compile time). Errors of the object are returned unchanged; an exception
/// propagates.
class GlyphSourceView {
private:
  using IndexCallback = terreate::Result<GlyphId> (*)(void *, FontId, char32_t);
  using AdvanceCallback = terreate::Result<std::int32_t> (*)(void *, FontId, GlyphId);

  constexpr GlyphSourceView(IndexCallback index, AdvanceCallback advance, void *state) noexcept
      : index_(index), advance_(advance), state_(state) {}

  template <typename Target>
  static auto indexOf(void *state, FontId font, char32_t codepoint) -> terreate::Result<GlyphId> {
    return static_cast<Target *>(state)->glyphIndex(font, codepoint);
  }

  template <typename Target>
  static auto advanceOf(void *state, FontId font, GlyphId glyph) -> terreate::Result<std::int32_t> {
    return static_cast<Target *>(state)->glyphAdvance(font, glyph);
  }

  IndexCallback index_ = nullptr;
  AdvanceCallback advance_ = nullptr;
  void *state_ = nullptr;

public:
  /// An unbound view: its functions fail with TextShapeError::glyph_source_not_bound.
  constexpr GlyphSourceView() noexcept = default;

  /// Binds a borrowed object without allocating or taking ownership.
  template <typename Target>
    requires std::is_object_v<Target> && std::is_same_v<Target, std::remove_cv_t<Target>> &&
             requires(Target &target, FontId font, char32_t codepoint, GlyphId glyph) {
               { target.glyphIndex(font, codepoint) } -> std::same_as<terreate::Result<GlyphId>>;
               { target.glyphAdvance(font, glyph) } -> std::same_as<terreate::Result<std::int32_t>>;
             }
  [[nodiscard]] static constexpr GlyphSourceView bind(Target &target) noexcept {
    return GlyphSourceView{&indexOf<Target>, &advanceOf<Target>,
                           static_cast<void *>(std::addressof(target))};
  }

  /// Whether an object is bound.
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return index_ != nullptr; }

  /// The glyph for a code point (GlyphId{0} when unmapped), or the object's error.
  [[nodiscard]] auto glyphIndex(FontId font, char32_t codepoint) const -> terreate::Result<GlyphId>;
  /// The x advance of a glyph in font units, or the object's error.
  [[nodiscard]] auto glyphAdvance(FontId font, GlyphId glyph) const
      -> terreate::Result<std::int32_t>;
};

/// The reference shaper: one glyph per code point, left to right, nothing else. It is a callable
/// for ShaperView::bind (`ShaperView::bind(simple)`) and holds a borrowed GlyphSourceView.
///
/// For each code point of the run, in text order: `glyph = glyphIndex(run.font, cp)`,
/// `x_advance = glyphAdvance(run.font, glyph)`, `cluster = DecodedCodepoint::byte_offset`, no
/// offsets, `y_advance` 0. A glyph 0 (unmapped) gets ShapedGlyphFlags::notdef. Control
/// characters and zero-width code points are mapped like any other: the font decides (a font
/// without a glyph for U+200D gives a visible `.notdef`). No ligatures, no kerning, no mark
/// positioning, no default-ignorable removal, no mirroring.
///
/// It serves ONLY Direction::ltr (otherwise unsupported_direction) and the scripts of
/// isSimpleScript (`Latn`, `Cyrl`, `Grek`, `Zyyy`, `Zinh`; otherwise unsupported_script), so that
/// a request it cannot shape correctly is an error, never silently wrong output. A negative
/// advance from the source is not checked here; shapeText's validation rejects it.
class SimpleShaper {
public:
  /// A shaper reading the font data through `source` (borrowed: it must outlive the shaper's use).
  explicit SimpleShaper(GlyphSourceView source) noexcept : source_(source) {}

  /// What the reference shaper can do: everything false.
  [[nodiscard]] static constexpr auto capabilities() noexcept -> ShaperCapabilities { return {}; }

  /// Shapes one run (the ShaperView callable signature), appending to `out.glyphs`. Fails with
  /// unsupported_direction, unsupported_script, invalid_run (the code point range of the run is
  /// not inside `codepoints`), glyph_source_not_bound, or the source's own errors; on failure
  /// `out.glyphs` is restored to its size before the call (not for an exception from the source).
  [[nodiscard]] auto operator()(const TextRun &run, std::span<const DecodedCodepoint> codepoints,
                                const RunShapeHints &hints, ShapedRunOut &out) const
      -> terreate::Result<void>;

private:
  GlyphSourceView source_;
};

/// Shapes a request: validates it, decodes the text, itemizes it by font, shapes each run with
/// `shaper` and validates the assembled result.
///
/// Steps, in order, each failing with its named error and no partial result:
/// 1. `validate(request, set, limits)`.
/// 2. `shaper` is bound (TextShapeError::shaper_not_bound).
/// 3. The capability gate: Direction::rtl needs `capabilities.bidi` (unsupported_direction), and a
///    script outside isSimpleScript needs `capabilities.complex_scripts` (unsupported_script).
/// 4. `decodeUtf8(request.text, request.utf8, ...)`; offsets index the ORIGINAL text.
/// 5. `itemizeFonts` with `selector` (explicit; selectFallbackByCoverage is the reference policy),
///    `request.font` and `request.missing`; `limits.max_runs` applies.
/// 6. Per run, in order, `shaper` is called with the run, ALL decoded code points and the
///    RunShapeHints of the request. The framework builds the ShapedRun: the run's font, the
///    face's units, the request's direction and script, bidi level 0 (ltr) or 1 (rtl), the run's
///    byte range and the glyph range of what the shaper appended. A shaper's own error is
///    returned unchanged. More than `limits.max_glyphs` glyphs in total fail with limit_exceeded
///    as soon as a run's output exceeds it.
/// 7. `validate(result, request.text.size(), set, limits)` on the assembled result: any
///    violation (a run without glyphs, a glyph of another font, a glyph id outside its face, a
///    negative advance, clusters not on the rules) is returned as
///    TextShapeError::invalid_shape_result whose message holds the underlying code and detail
///    (the shaper is at fault, not the request).
///
/// Runs are kept in LOGICAL (text) order for both directions: a multi-run rtl text is not reordered
/// visually (layoutBidiLines in text_bidi_layout.hpp, #560 part 2, does that per line;
/// shapeBidiText in text_bidi.hpp is the variant of this function for a text with embedding levels,
/// part 1). An unbound selector fails even for an empty text. An empty text is valid and gives an
/// empty ShapeResult (no runs, no glyphs): the shaper is not called. Memory and work are bounded by
/// `limits` and the shaper; an allocation failure is size_overflow. There is no hidden state and no
/// thread.
[[nodiscard]] auto shapeText(const ShapeRequest &request, const FontSet &set,
                             FallbackSelector selector, ShaperView shaper,
                             const ShaperCapabilities &capabilities, const ShapeLimits &limits)
    -> terreate::Result<ShapeResult>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_TEXT_SHAPER_HPP
