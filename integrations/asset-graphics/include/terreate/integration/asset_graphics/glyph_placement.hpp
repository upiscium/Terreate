#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_PLACEMENT_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_PLACEMENT_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <system_error>

#include <terreate/asset/font.hpp>

// The CPU-only inputs of glyph quad generation (#344, part 1): where an already shaped glyph is
// drawn, how a missing glyph is treated, and what a build reports. No Vulkan, Graphics or
// third-party include: these headers are usable and testable without a device. The part that
// turns the placements into instance data is glyph_index.hpp.

namespace terreate::integration::asset_graphics {

/// One glyph to draw, as a shaper (#301) or the application decided it: WHICH glyph, WHERE its pen
/// origin is and HOW LARGE it is drawn. Nothing here is shaped or laid out by this library.
///
/// Conventions, all in pixels of the render target (or of whatever space the application's shader
/// maps to clip space): x grows to the right, y grows DOWN, and `(x, y)` is the pen origin ON THE
/// BASELINE (the glyph's bearings are relative to that point; see `GlyphQuadInfo`). The colour is
/// four straight 8-bit components in the order the application's shader reads them; it is passed
/// through to the instance UNCONVERTED (no sRGB, no premultiplication, no clamping).
///
/// A value-initialized placement is not usable (`em_pixels` 0 is refused); set the members.
struct GlyphPlacement {
  /// The glyph (the font and the glyph id the shaper reported).
  asset::GlyphKey glyph{};
  /// X of the pen origin, in pixels; finite.
  float x = 0.0F;
  /// Y of the pen origin on the baseline, in pixels, y DOWN; finite.
  float y = 0.0F;
  /// The size the glyph is DRAWN at, in pixels per em; finite and above 0. It is independent of
  /// the size the atlas was baked at: a distance-field atlas is drawn at any size, a coverage
  /// atlas is looked up at this size (see `CoverageScalePolicy`).
  float em_pixels = 0.0F;
  /// The colour handed to the shader, unconverted.
  std::array<std::uint8_t, 4> color{255, 255, 255, 255};
};

/// What to do with a placement whose glyph has no entry in the index. EXPLICIT: there is no
/// default; the documentation recommends `error`, so that a missing glyph is never invisible.
enum class MissingGlyphPolicy : std::uint8_t {
  /// The build fails with `GlyphInstanceError::missing_glyph`; the detail names the first missing
  /// glyph (font id, glyph id) and the placement index. Nothing is appended.
  error,
  /// The placement is skipped and counted in `GlyphBuildReport::skipped_missing`.
  skip,
  /// The glyph `.notdef` (`GlyphId{0}`) of the SAME font, with the same raster condition
  /// (kind and size), is drawn instead and counted in `GlyphBuildReport::notdef_substituted`. If
  /// that is absent too, the build fails with `missing_glyph`.
  use_notdef,
};

/// Which coverage (or colour) glyphs may be drawn when the atlas has no entry of the requested
/// draw size. It does not matter for the distance-field kinds, which are always drawn at any size.
/// EXPLICIT: there is no default.
enum class CoverageScalePolicy : std::uint8_t {
  /// The atlas must hold the glyph at exactly the draw size
  /// (`quantizeEmPixels(placement.em_pixels)`); without it the glyph is missing (see
  /// `MissingGlyphPolicy`). The quad is then drawn at scale 1: texels map to pixels.
  exact,
  /// The glyph of the atlas's single raster size is scaled to the draw size (`k = em / raster
  /// em`). The result is blurry when `k` is not 1; opt-in. It needs an atlas whose entries all
  /// share one size (`GlyphIndex::bakeEmQ6()` present), otherwise the build fails with
  /// `GlyphInstanceError::invalid_options`.
  scale,
};

/// All the choices of one `buildGlyphInstances` call. EXPLICIT: construct it with every value,
/// there is no default policy.
struct GlyphQuadOptions {
  /// What to do with a glyph that is not in the index.
  MissingGlyphPolicy missing;
  /// How coverage glyphs are matched to the draw size.
  CoverageScalePolicy coverage_scale;
  /// Whether to round the quad's position to whole pixels (half up: `floor(v + 0.5)`, after the
  /// scaled bearings are added). The size is never rounded. Use it for crisp unscaled coverage
  /// text; it also makes the output independent of fractional pen positions.
  bool pixel_snap;
  /// Glyphs that have NO ink (a space) and are therefore legal to be absent from the atlas. A
  /// placement of one of these that is missing from the index is counted in
  /// `GlyphBuildReport::skipped_blank` and is never an error, whatever `missing` says. The span is
  /// borrowed for the duration of the call only; it may be empty. A blank glyph that IS in the
  /// index is drawn like any other.
  std::span<const asset::GlyphKey> blank_glyphs;

  /// All values are required.
  constexpr GlyphQuadOptions(MissingGlyphPolicy missing_policy, CoverageScalePolicy scale_policy,
                             bool snap_to_pixels,
                             std::span<const asset::GlyphKey> blank_keys) noexcept
      : missing(missing_policy), coverage_scale(scale_policy), pixel_snap(snap_to_pixels),
        blank_glyphs(blank_keys) {}
};

/// What one successful `buildGlyphInstances` call did. Every placement is counted exactly once:
/// `emitted + skipped_blank + skipped_missing` equals the number of placements, and
/// `notdef_substituted` is a subset of `emitted`.
struct GlyphBuildReport {
  /// The instances appended (including substituted `.notdef`).
  std::size_t emitted = 0;
  /// Placements skipped because the glyph is listed in `blank_glyphs` and has no entry.
  std::size_t skipped_blank = 0;
  /// Placements skipped under `MissingGlyphPolicy::skip`.
  std::size_t skipped_missing = 0;
  /// Instances that show `.notdef` under `MissingGlyphPolicy::use_notdef`.
  std::size_t notdef_substituted = 0;
};

/// The failures of glyph quad generation. Failures of the Asset validators that a build delegates
/// to (`asset::validate(GlyphAtlas)`, `asset::uvFromRect`, `asset::validate(DistanceFieldInfo)`)
/// are returned as the `asset::FontError` they raise, unchanged. Values start at 1; new values are
/// appended.
enum class GlyphInstanceError : std::uint8_t {
  /// A glyph has no entry in the index and the policy is `error`, or `use_notdef` found no
  /// `.notdef` either. The detail names the glyph and the placement index.
  missing_glyph = 1,
  /// A placement has a non-finite `x`, `y` or `em_pixels`, or an `em_pixels` that is not above 0,
  /// or
  /// (coverage with `CoverageScalePolicy::exact` only) below 1/128. The detail names the index.
  invalid_placement,
  /// An options member is not an enumerator, or `CoverageScalePolicy::scale` is used with an atlas
  /// that has no single raster size.
  invalid_options,
  /// The atlas has no entry: there is nothing to draw.
  empty_atlas,
  /// A computed position, size or count does not fit its type (the float of the instance, the
  /// size of the output vector).
  size_overflow,
};

/// The category of GlyphInstanceError codes (name
/// "terreate.integration.asset_graphics.glyph_instance").
[[nodiscard]] auto glyph_instance_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a GlyphInstanceError.
[[nodiscard]] auto make_error_code(GlyphInstanceError error) noexcept -> std::error_code;

} // namespace terreate::integration::asset_graphics

namespace std {
/// Lets GlyphInstanceError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::integration::asset_graphics::GlyphInstanceError> : true_type {};
} // namespace std

#endif // TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_PLACEMENT_HPP
