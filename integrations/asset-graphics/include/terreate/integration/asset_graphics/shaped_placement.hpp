#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_SHAPED_PLACEMENT_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_SHAPED_PLACEMENT_HPP

#include <array>
#include <cstdint>
#include <vector>

#include <terreate/asset/font.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>
#include <terreate/integration/asset_graphics/glyph_placement.hpp>

// #301 part 3: the glue between a shaper's output (asset::ShapeResult, font units) and the glyph
// renderer's input (GlyphPlacement, pixels). CPU only: no Vulkan, no Graphics, no third-party
// include, no font file. It is the one place that turns font units into pixels for drawing.

namespace terreate::integration::asset_graphics {

/// Whether `placeShaped` snaps the final position of each glyph to a whole pixel. EXPLICIT: there
/// is no default (`PlaceOptions` needs it). The enumerators start at 1, so a zero value is refused
/// as `GlyphInstanceError::invalid_options`.
enum class PenRounding : std::uint8_t {
  /// The position is the exact binary64 value rounded ONCE to float. Use it for distance fields,
  /// which are drawn at any subpixel position.
  none = 1,
  /// The final x and the final y of every glyph are rounded to the nearest integer pixel, HALF UP
  /// (`floor(v + 0.5)` in binary64, so -0.5 gives 0 and 2.5 gives 3), after the sum of the origin,
  /// the pen and the offset. Use it for a coverage atlas drawn at its baked size, where a glyph
  /// must start on a pixel boundary. The pen itself is NOT rounded: only the position each glyph
  /// is drawn at, so rounding errors never accumulate along a line.
  round_pen_to_pixel,
};

/// The pen start of `PlaceOptions`, in pixels of the render target, y DOWN, on the baseline.
struct PenOrigin {
  float x = 0.0F;
  float y = 0.0F;
};

/// How `placeShaped` places a shaped text. Constructor-required, like the other option structs:
/// the size, the colour and the rounding have no default.
struct PlaceOptions {
  /// The pen at the start of the FIRST run, in pixels, on the baseline, y down; finite.
  float origin_x;
  float origin_y;
  /// The size every glyph is DRAWN at, in pixels per em; finite and above 0. The same for every
  /// font of the result in this version: a run's font units are converted with its own
  /// `units_per_em`, so a 1000 unit em and a 2048 unit em both become `em_pixels` pixels.
  float em_pixels;
  /// Copied unconverted to every `GlyphPlacement`.
  std::array<std::uint8_t, 4> color;
  PenRounding rounding;

  constexpr PlaceOptions(const PenOrigin &origin, float size_em_pixels,
                         const std::array<std::uint8_t, 4> &glyph_color,
                         PenRounding pen_rounding) noexcept
      : origin_x(origin.x), origin_y(origin.y), em_pixels(size_em_pixels), color(glyph_color),
        rounding(pen_rounding) {}
};

/// Appends one `GlyphPlacement` for every glyph of every run of `shaped`, in run order and, inside
/// a run, in glyph (visual) order, to `out`.
///
/// What a placement holds. `glyph` is `ShapedGlyph::glyph` UNCHANGED: the key of the face that
/// supplied the glyph (the fallback face for a fallback glyph), which is exactly the key the glyph
/// atlas holds, so a renderer needs no knowledge of the fallback. `em_pixels` and `color` are the
/// options'. A glyph flagged `notdef` is placed like any other (its id is the face's glyph 0);
/// whether the atlas draws it is the policy of `buildGlyphInstances` (`MissingGlyphPolicy`).
///
/// The arithmetic, exactly (deterministic: binary64 with no fused multiply-add, one rounding to
/// float, no dependence on the glyph count or on the order of any sum other than the one below).
/// For a run with `units_per_em` U:
///   - `px(v) = double(v) * double(em_pixels) / double(U)` for an integer `v` of font units, the
///     formula of `asset::fontUnitsToPixels`, kept in binary64;
///   - inside the run the pen is an EXACT `std::int64_t` count of font units: it starts at 0 and
///     grows by `x_advance` after each glyph; nothing is accumulated in floating point;
///   - the glyph's x is `run_x + px(pen) + px(x_offset)` and its y is `origin_y + px(y_offset)`
///     (the offsets are y DOWN, like the contract: a positive `y_offset` moves the glyph down),
///     each quantity converted ONCE and the three added left to right in binary64;
///   - the first run has `run_x = origin_x`; the next run's `run_x` is this run's `run_x +
///     px(total advance of this run)`, in binary64. So the pen at a run boundary is a pixel value
///     (the one number carried over), and a run is exact in its own font units: two runs of
///     different `units_per_em` are each converted with their own.
/// The result is rounded to float ONCE (after `PenRounding::round_pen_to_pixel`, if chosen).
/// A position that is not finite as a float is `GlyphInstanceError::size_overflow`.
///
/// This function does not run `asset::validate(ShapeResult, ...)` (it needs limits and the text);
/// the output of `shapeText` already passed it. It checks what its arithmetic needs: the run's
/// face is in `set` (`asset::TextShapeError::unknown_font`), the run's units equal the face's and
/// are not 0 (`asset::TextShapeError::invalid_run`), glyph ranges lie inside `shaped.glyphs`, a
/// glyph's font is its run's font, `x_advance >= 0` and `y_advance == 0`
/// (`asset::TextShapeError::invalid_shape_result`), and the options (non-finite origin or size, a
/// size not above 0: `GlyphInstanceError::invalid_placement`; a rounding value that is not an
/// enumerator: `GlyphInstanceError::invalid_options`). Glyphs outside every run are not placed.
///
/// Strong guarantee: on any failure `out` is exactly as it was (size and contents); a
/// `std::bad_alloc` propagates with `out` unchanged. An empty result appends nothing.
///
/// Threads: no hidden state; the arguments are only read, `out` is the caller's.
[[nodiscard]] auto placeShaped(const asset::ShapeResult &shaped, const asset::FontSet &set,
                               const PlaceOptions &options, std::vector<GlyphPlacement> &out)
    -> terreate::Result<void>;

} // namespace terreate::integration::asset_graphics

#endif // TERREATE_INTEGRATION_ASSET_GRAPHICS_SHAPED_PLACEMENT_HPP
