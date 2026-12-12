#ifndef TERREATE_ADAPTER_ASSET_HARFBUZZ_SHAPER_HPP
#define TERREATE_ADAPTER_ASSET_HARFBUZZ_SHAPER_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <system_error>

#include <terreate/asset/decode.hpp>
#include <terreate/asset/font.hpp>
#include <terreate/asset/text_itemize.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/asset/text_shaper.hpp>
#include <terreate/core/result.hpp>

/// The HarfBuzz Adapter (#301 part 5): a shaper for Asset's `asset::ShaperView` that shapes one run
/// with HarfBuzz and hands the glyphs back in the form of the text shaping contract
/// (docs/architecture/asset.md, "Text shaping contract (#301)"). HarfBuzz is a private
/// implementation detail: no public header includes it and a consumer of Asset alone needs no
/// HarfBuzz.
///
/// The Adapter reads only the font bytes it is given (`HarfbuzzShaper::addFace`). It never opens a
/// file, creates no thread, keeps no state of its own that is shared between shapers (HarfBuzz
/// itself interns language tags process-wide) and reads no environment variable or locale
/// (HarfBuzz's own "default language" is never consulted: a run without a language is shaped with
/// no language). It does not depend on the FreeType Adapter: both read the same font bytes, and a
/// glyph id of a TrueType or OpenType/CFF font is the index in the font file for both, so the
/// `asset::GlyphKey` of a shaped glyph is the key the FreeType Adapter's `FontRasterizer` (and so
/// an atlas) uses for the same font.
///
/// HarfBuzz is NOT sandboxed and has no time bound. This Adapter is a baseline, not a hardened
/// shaper: fonts and texts from untrusted sources should be processed in a separate, restricted
/// process. See the architecture page (asset_harfbuzz.md).
namespace terreate::adapter::asset_harfbuzz {

/// The failures of this Adapter. Values start at 1; new values are appended, never reordered.
/// A size failure of the input is the shared `asset::DecodeError::input_too_large`; shaping also
/// returns the `asset::TextShapeError` values named at `HarfbuzzShaper::operator()` unchanged.
enum class HarfbuzzError : std::uint8_t {
  /// The bytes are not a font HarfBuzz can open: too short, truncated or without any glyph.
  malformed_font = 1,
  /// The container is not one this Adapter opens (WOFF, WOFF2 and unrecognized signatures; the
  /// message names it).
  unsupported_container,
  /// `FontSource::face_index` is not a face of the container, or selects a named instance
  /// (a nonzero upper 16 bits).
  invalid_face_index,
  /// `FontSource::container` names a container that the bytes contradict.
  container_mismatch,
  /// An option is not allowed: the `FaceOptions::id` is 0 or already added.
  invalid_option,
  /// An allocation failed.
  out_of_memory,
  /// A count is above a limit of `HarfbuzzLimits` (the faces of the shaper, the glyphs of a run);
  /// the message names it.
  limit_exceeded,
  /// HarfBuzz reported a failure that has no more specific name (the shaper refused the run, or its
  /// output broke an invariant the Adapter relies on); the message names it.
  backend_failure,
  /// HarfBuzz produced a glyph the contract cannot express: a negative `x_advance` (a kerning that
  /// exceeds the glyph's advance) or a nonzero `y_advance`. The contract never repairs
  /// (`asset::ShapedGlyph`), and neither does this Adapter: the whole run fails and the message
  /// names the glyph.
  unrepresentable_output,
  /// The HarfBuzz library loaded at run time is older than the minimum the Adapter was built for.
  backend_version_mismatch,
  /// A HarfbuzzShaper that was moved from was used.
  invalid_shaper,
};

/// The category of HarfbuzzError codes (name "terreate.adapter.asset_harfbuzz").
[[nodiscard]] auto harfbuzz_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a HarfbuzzError.
[[nodiscard]] auto make_error_code(HarfbuzzError error) noexcept -> std::error_code;

/// The bounds this Adapter puts on the shaper itself (the bounds of the input are
/// `asset::DecodeLimits`, those of a request `asset::ShapeLimits`). A value-initialized
/// HarfbuzzLimits holds the conservative numbers below and `defaultHarfbuzzLimits()` returns them.
/// Fields are appended when later work needs them.
struct HarfbuzzLimits {
  /// The most faces one shaper holds: 64.
  std::uint32_t max_faces = 64;
  /// The most glyphs one run may produce: 262144, the `asset::defaultShapeLimits()` glyph limit.
  /// HarfBuzz can make up to 64 glyphs per code point, so this bounds the memory of one run
  /// before `asset::shapeText` can apply its own limit; more fails with
  /// `HarfbuzzError::limit_exceeded`.
  std::uint32_t max_run_glyphs = 262'144;
};

/// The conservative default limits (a value-initialized HarfbuzzLimits).
[[nodiscard]] auto defaultHarfbuzzLimits() noexcept -> HarfbuzzLimits;

/// The options of one `HarfbuzzShaper::addFace`. Plain data with documented defaults, except for
/// the id.
struct FaceOptions {
  /// The identity of the face in the application's `asset::FontSet`: the `FontId` of the runs this
  /// face shapes; required, not 0 and not added before (`HarfbuzzError::invalid_option`).
  asset::FontId id{};
  /// The limits of the input (`max_input_bytes` is the one used). Inputs of 2 GiB and more are
  /// always refused, whatever the limit says.
  asset::DecodeLimits limits{};
};

/// A shaper backed by HarfBuzz: a move-only owner of its faces (each a private copy of the font
/// bytes and the HarfBuzz objects made from it) and of one reusable HarfBuzz buffer. It is a
/// callable for `asset::ShaperView::bind(shaper)` (the signature of `asset::ShaperView`), reports
/// `capabilities()` for `asset::shapeText`, and is interchangeable with `asset::SimpleShaper`
/// behind the same view.
///
/// Threading: one HarfbuzzShaper is for one thread at a time. `operator()` is not const, because it
/// reuses a buffer, and it is not safe for concurrent calls; parallel use means one HarfbuzzShaper
/// per thread (each is independent: nothing of the Adapter is shared; HarfBuzz interns each
/// distinct language tag process-wide). That also means a ShaperView bound to it must not be shared
/// across threads.
///
/// A HarfbuzzShaper that was moved from owns nothing: `valid()` is false and shaping fails with
/// `HarfbuzzError::invalid_shaper`. The bound ShaperView points at the object, so the object must
/// not be moved or destroyed while a view of it is used.
class HarfbuzzShaper {
public:
  /// Makes a shaper without faces. Fails with `HarfbuzzError::backend_version_mismatch` when the
  /// HarfBuzz library loaded at run time is older than the minimum of the build,
  /// `HarfbuzzError::invalid_option` for limits of 0, and `HarfbuzzError::out_of_memory`.
  [[nodiscard]] static auto create(const HarfbuzzLimits &limits = {})
      -> terreate::Result<HarfbuzzShaper>;

  HarfbuzzShaper(const HarfbuzzShaper &) = delete;
  HarfbuzzShaper &operator=(const HarfbuzzShaper &) = delete;
  /// Takes over the faces and the buffer; `other` becomes invalid.
  HarfbuzzShaper(HarfbuzzShaper &&other) noexcept;
  /// Releases the current faces and buffer and takes over those of `other`.
  HarfbuzzShaper &operator=(HarfbuzzShaper &&other) noexcept;
  /// Releases the faces and the buffer.
  ~HarfbuzzShaper();

  /// The release of the HarfBuzz library loaded at run time (for example "13.2.1"); it is the
  /// release that shapes, whatever the headers of the build said. For logs and diagnostics.
  [[nodiscard]] static auto backendVersion() noexcept -> std::string_view;

  /// Whether this object owns its state (false after it was moved from).
  [[nodiscard]] auto valid() const noexcept -> bool;
  /// The number of faces added (0 for an invalid shaper).
  [[nodiscard]] auto faceCount() const noexcept -> std::size_t;

  /// Adds the face `source.face_index` of `source.bytes` under `options.id`.
  ///
  /// The order is fixed and every step that can reject does so before the next allocates: the
  /// shaper (`invalid_shaper`), the options (`invalid_option`, also for an id that was added
  /// before), the face limit (`limit_exceeded`), the input size
  /// (`asset::DecodeError::input_too_large` against `options.limits`, and always at 2 GiB), the
  /// signature (`malformed_font` for fewer than 4 bytes, `container_mismatch` when
  /// `source.container` is not `unknown` and differs from it, `unsupported_container` for WOFF,
  /// WOFF2 and unrecognized signatures), the face index
  /// (`invalid_face_index` for a nonzero upper 16 bits or an index not below the face count of the
  /// container), then HarfBuzz (`out_of_memory`, and `malformed_font` for a face without glyphs).
  /// A failed call changes nothing.
  ///
  /// `source.bytes` is copied; the caller may free it after the call. HarfBuzz is lenient about
  /// broken tables (it ignores what it cannot read), so a font that opens may still shape without
  /// its layout tables. The glyph count the face reports is not compared with the
  /// `asset::FontFace` of the application's FontSet: both describe the same bytes.
  [[nodiscard]] auto addFace(const asset::FontSource &source, const FaceOptions &options)
      -> terreate::Result<void>;

  /// What this shaper can do: kerning, ligatures, complex scripts and rtl are true (`bidi` means
  /// "shapes an rtl run in visual order with decreasing clusters", not the UAX #9 algorithm);
  /// `script_itemize` is false (reserved by `asset::shapeText`, which shapes one script per
  /// request).
  [[nodiscard]] static constexpr auto capabilities() noexcept -> asset::ShaperCapabilities {
    return asset::ShaperCapabilities{.kerning = true,
                                     .ligatures = true,
                                     .complex_scripts = true,
                                     .bidi = true,
                                     .script_itemize = false};
  }

  /// Shapes one run (the `asset::ShaperView` callable signature), appending to `out.glyphs`.
  ///
  /// What HarfBuzz is given: the code points of the run, with up to 5 code points of the text on
  /// either side as context (the text before and after the run, which HarfBuzz may consult for
  /// joining and mark positioning; code points of another face's run are context only); the
  /// beginning and end of the whole text; the direction, script and language of `hints` (an
  /// invalid script is `asset::TextShapeError::unsupported_script`; an empty language means none,
  /// never the locale's); and the features of `hints`, each restricted to the run (a feature
  /// whose byte range does not intersect the run is dropped; one that covers the whole run is
  /// global). A feature's `start` and `end` are byte offsets of the original text: they select the
  /// code points whose first byte is in `[start, end)`. Features are passed through as given, so
  /// `kern`, `liga` and the rest switch the corresponding lookups on or off as in any HarfBuzz
  /// client; a tag the font does not have is ignored. The `ot` shaper is requested by name (no
  /// fallback or Graphite shaper), clusters are monotone (HarfBuzz's MONOTONE_CHARACTERS level) and
  /// the dotted circle HarfBuzz may insert for an ill-formed cluster is switched off, so every
  /// glyph stands for text of the run.
  ///
  /// What comes back, in the units of the contract (`asset::ShapedGlyph`): the glyph id of the font
  /// file, advances and offsets in the font's units per em (head.unitsPerEm, the `units` of the
  /// FontSet's face for the same bytes), y DOWN (HarfBuzz's y offset is negated), glyphs in visual
  /// order (for an rtl run HarfBuzz returns them reversed, so clusters decrease along the run), and
  /// `cluster` the byte offset in the original text (DecodedCodepoint::byte_offset of the first
  /// code point of the cluster). Monotone clusters are what HarfBuzz's cluster level guarantees:
  /// a cluster that reordering or ligation would make non-monotone is already merged by HarfBuzz
  /// (the whole group takes the lowest value); the Adapter checks the order and fails with
  /// `HarfbuzzError::backend_failure` rather than return output the contract would reject.
  /// `ShapedGlyphFlags::unsafe_to_break` is set from HarfBuzz's HB_GLYPH_FLAG_UNSAFE_TO_BREAK
  /// (HB_GLYPH_FLAG_UNSAFE_TO_CONCAT is not mapped), and `ShapedGlyphFlags::notdef` for glyph 0.
  /// HarfBuzz hides default-ignorable code points (ZWJ, ZWNJ, variation selectors and so on) as an
  /// invisible glyph with no advance or removes them; a run that would be left without any glyph
  /// is shaped again with HarfBuzz's "preserve default ignorables" flag, so the run has glyphs (the
  /// font's own, or `.notdef`). HarfBuzz also mirrors paired characters in an rtl run (a
  /// parenthesis gets the glyph of its counterpart), which `asset::SimpleShaper` never does.
  ///
  /// Fails with `asset::TextShapeError::invalid_run` (the code point range of the run is not a
  /// non-empty range inside `codepoints`), `asset::TextShapeError::unknown_font` (no face was added
  /// for `run.font`), `asset::TextShapeError::unsupported_direction`,
  /// `asset::TextShapeError::unsupported_script`, `asset::TextShapeError::invalid_language`
  /// (longer than 255 bytes), `HarfbuzzError::invalid_shaper`, `HarfbuzzError::limit_exceeded`
  /// (more than `HarfbuzzLimits::max_run_glyphs` glyphs), `HarfbuzzError::out_of_memory`,
  /// `HarfbuzzError::unrepresentable_output` and `HarfbuzzError::backend_failure`. On failure
  /// `out.glyphs` is restored to its size before the call (not for an exception, which
  /// propagates).
  [[nodiscard]] auto operator()(const asset::TextRun &run,
                                std::span<const asset::DecodedCodepoint> codepoints,
                                const asset::RunShapeHints &hints, asset::ShapedRunOut &out)
      -> terreate::Result<void>;

private:
  struct Impl;
  explicit HarfbuzzShaper(std::unique_ptr<Impl> impl) noexcept;
  std::unique_ptr<Impl> impl_;
};

} // namespace terreate::adapter::asset_harfbuzz

namespace std {
/// Lets HarfbuzzError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::adapter::asset_harfbuzz::HarfbuzzError> : true_type {};
} // namespace std

#endif // TERREATE_ADAPTER_ASSET_HARFBUZZ_SHAPER_HPP
