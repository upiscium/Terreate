#ifndef TERREATE_INTEGRATION_ASSET_UI_TEXT_MEASURE_HPP
#define TERREATE_INTEGRATION_ASSET_UI_TEXT_MEASURE_HPP

// #590: the Asset-Ui Integration. It makes Asset's text layout (layoutLines, layoutBidiLines) the
// measure callback of the Ui layout (#299), so that a wrapped text gets from Ui exactly the box it
// is drawn in. CPU only: no Vulkan, no Graphics, no Adapter, no third-party include, no hidden
// state and no cache. Ui and Asset do not know each other; this is the one place that includes
// both. Drawing is the application's: `TextBlock` holds the Asset layout that
// asset_graphics::placeLayout / placeBidiLayout (or any other drawing) consumes.
//
// UNITS. Everything here is in PHYSICAL pixels, like the Ui measure callback: the width the
// callback receives is physical, the size it returns is physical, and `TextOptions::em_pixels` is
// the physical size of an em (the logical size times Ui's content_scale, chosen by the caller).

#include <cstdint>
#include <span>
#include <string_view>

#include <terreate/asset/font.hpp>
#include <terreate/asset/text_bidi_layout.hpp>
#include <terreate/asset/text_layout.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>
#include <terreate/integration/asset_ui/asset_ui_error.hpp>
#include <terreate/ui/layout.hpp>
#include <terreate/ui/types.hpp>

namespace terreate::integration::asset_ui {

/// The slack, in pixels, added to every finite width before Asset fits lines to it (1/64 px,
/// exact in binary). Why: Asset's line width is a binary64 sum and `TextLayout::width_px` is that
/// sum rounded to `float`, which can be a hair BELOW the exact sum; a width read back from a
/// layout (the "natural width", which Ui hands back to the callback) or recomputed from a
/// rectangle (`max.x - min.x`, which rounds again) could then wrap the last word. With the slack,
/// a line whose exact width is at most `width + kFitSlackPx` fits; the measure and the final
/// layout use the SAME function (`fitWidth`), so they never disagree. The slack is invisible
/// (smaller than any pixel snapping) and does not change the size a layout reports: the sizes are
/// those of the lines, not of the width.
inline constexpr float kFitSlackPx = 1.0F / 64.0F;

/// The width Asset is asked to fit lines to for a given available width: `kNoWrap` stays
/// `kNoWrap`; a finite `width_px` (0 allowed) becomes `max(width_px + kFitSlackPx,
/// nextafter(width_px, +inf))`, so it is always above 0 (Asset refuses a width of 0). NaN and a
/// negative width are `AssetUiError::invalid_width`.
[[nodiscard]] auto fitWidth(float width_px) -> terreate::Result<float>;

/// Which Asset layout a text uses. REQUIRED; 0 is invalid.
enum class TextKind : std::uint8_t {
  /// `asset::layoutLines`: left to right text without reordering (a right to left run is one
  /// unbreakable unit; see text_layout.hpp). Needs no bidi stage.
  lines = 1,
  /// `asset::layoutBidiLines`: breaking in logical order, reordering per line (UAX #9 L1, L2).
  /// Needs the original text, the paragraphs (with their levels) and runs with bidi levels.
  bidi,
};

/// One text of the application, as BORROWED views. The Integration never copies or owns any of
/// it: the shaped result, the font set, the break list, the text and the paragraphs must outlive
/// every call that reads the source (a `TextMeasurer`, a `TextBlock`'s `shaped`/`fonts` pointers).
/// The application decides when to shape and whether to keep the shaped text between layout
/// passes (that is the cache; the Integration has none).
struct TextSource {
  TextKind kind;
  /// The shaped text (a shaper's, or shapeBidiText's output). Required.
  const asset::ShapeResult *shaped;
  /// The fonts of `shaped`. Required.
  const asset::FontSet *fonts;
  /// The line break opportunities (asset::simpleBreakOpportunities or the ICU Adapter's); may be
  /// empty (then only emergency breaks and no mandatory ones).
  std::span<const asset::BreakOpportunity> breaks;
  /// `TextKind::bidi` only: the original UTF-8 text `shaped` was made from.
  std::string_view text;
  /// `TextKind::bidi` only: the UTF-8 policy `text` is decoded with.
  asset::Utf8Policy utf8;
  /// `TextKind::bidi` only: the paragraphs of `text` with their base levels (partitioning it). For
  /// one paragraph in the direction of the Ui root use `singleParagraph`.
  std::span<const asset::BidiParagraph> paragraphs;
};

/// A `TextKind::lines` source.
[[nodiscard]] constexpr auto makeLinesSource(const asset::ShapeResult &shaped,
                                             const asset::FontSet &fonts,
                                             std::span<const asset::BreakOpportunity> breaks)
    -> TextSource {
  return {TextKind::lines, &shaped, &fonts, breaks, {}, asset::Utf8Policy::error, {}};
}

/// A `TextKind::bidi` source.
[[nodiscard]] constexpr auto
makeBidiSource(const asset::ShapeResult &shaped, const asset::FontSet &fonts, std::string_view text,
               asset::Utf8Policy utf8, std::span<const asset::BidiParagraph> paragraphs,
               std::span<const asset::BreakOpportunity> breaks) -> TextSource {
  return {TextKind::bidi, &shaped, &fonts, breaks, text, utf8, paragraphs};
}

/// The paragraph that covers all of `text` (which must be one paragraph, or must be treated as
/// one) with the base level of a Ui direction: 0 for `Direction::ltr`, 1 for `Direction::rtl`.
/// This is how the layout root's direction becomes the paragraph direction when no bidi stage
/// (the ICU Adapter's resolveBidi) splits the text and picks the levels. The result is a value:
/// keep it alive while the source that spans it is used.
[[nodiscard]] constexpr auto singleParagraph(std::string_view text, ui::Direction direction)
    -> asset::BidiParagraph {
  return {0, static_cast<std::uint32_t>(text.size()),
          static_cast<std::uint8_t>(direction == ui::Direction::rtl ? 1 : 0)};
}

/// One row of the table: the node index and its text.
struct TextBinding {
  /// The Ui node index (`MeasureRequest::node`).
  std::uint32_t node;
  TextSource source;
};

/// How the text is laid out, the same for every node of a measurer. EVERY member is required (no
/// defaults); the checks of the values are Asset's (`TextShapeError::invalid_layout_options`,
/// returned unchanged).
struct TextOptions {
  /// The size of an em in PHYSICAL pixels (finite, above 0).
  float em_pixels;
  /// How the baselines are spaced.
  asset::LineHeight line_height;
  /// What happens to an unbreakable unit wider than the width.
  asset::OverflowPolicy overflow;
  /// The most lines of a layout, at least 1.
  std::uint32_t max_lines;
  /// The bounds of Asset's contract (asset::defaultShapeLimits() or the caller's).
  asset::ShapeLimits limits;
  /// The alignment of a `TextKind::lines` layout. Alignment moves lines inside the width: it
  /// changes where the text is DRAWN, never the size the measure returns (the width of a layout
  /// is the widest line, its height the sum of the line heights).
  asset::TextAlignment alignment;
  /// The alignment of a `TextKind::bidi` layout (`start`/`end` follow the paragraph level).
  asset::BidiAlignment bidi_alignment;
};

/// The Asset layout of one text, with what a drawing function needs. The layout of the used kind
/// is filled and the other one is empty.
struct TextBlock {
  TextKind kind;
  /// Valid when `kind == TextKind::lines`.
  asset::TextLayout lines;
  /// Valid when `kind == TextKind::bidi`.
  asset::BidiTextLayout bidi;
  /// The width of the layout: the widest line (hanging glyphs excluded), physical pixels.
  float width_px;
  /// The height of the layout: the sum of the line heights, physical pixels.
  float height_px;
  /// The top left corner of the layout box in the Ui root's space (the rectangle's `min`) for
  /// `layoutInRect`; `{0, 0}` for `layout`. It is what placeLayout's `LayoutOrigin` takes.
  ui::Vec2 origin;
  /// The borrowed shaped text and fonts of the source, to pass to
  /// asset_graphics::placeLayout / placeBidiLayout.
  const asset::ShapeResult *shaped;
  const asset::FontSet *fonts;
};

/// Lays one source out at `max_width_px` (`asset::kNoWrap` or a finite width, see `fitWidth`).
/// This is the ONE function behind both the measure callback and the final layout, so the two
/// agree by construction. Errors: `invalid_source`, `invalid_width`, and Asset's errors unchanged.
[[nodiscard]] auto layoutText(const TextSource &source, const TextOptions &options,
                              float max_width_px) -> terreate::Result<TextBlock>;

/// How `TextMeasurer::layoutInRect` takes the width from the rectangle Ui assigned. REQUIRED; 0 is
/// invalid.
enum class RectWidth : std::uint8_t {
  /// Wrap to the rectangle: the layout width is `rect.max.x - rect.min.x`. For a node whose
  /// width Ui gave to the callback (stretched, clamped, a flow child that was stretched): the
  /// callback measured at this width, so the drawn layout is the measured layout (see "Snapping"
  /// in docs/architecture/asset_ui.md for the one-pixel case).
  wrap = 1,
  /// Do not wrap: the node was measured UNCONSTRAINED (point-anchored on x, not clamped); the
  /// rectangle is as wide as the text, but a snapped width can be a pixel below it, so wrapping
  /// to it could break the last word. The layout is `asset::kNoWrap`, as the measure was.
  natural,
};

/// What Ui last asked the measurer for a node: the exact request, kept by the application in a
/// table it owns (see `RecordingMeasurer`). `layoutMeasured` breaks lines at this width, so the
/// drawn layout is the measured layout EXACTLY, also under `SnapPolicy::edges` (where the rectangle
/// can be a pixel wider than the floored width Ui measured at).
struct MeasureRecord {
  /// Ui called the callback for the node.
  bool measured;
  /// The last request was constrained (`false`: natural size).
  bool width_constrained;
  /// The width of the last constrained request, physical pixels.
  float available_width_px;
};

/// The measure callable for `ui::MeasureView::bind`. It reads a borrowed, application-owned table
/// of texts keyed by node index and runs Asset's layout for the width Ui gives. Cheap to copy; it
/// owns nothing and keeps no state between calls, so it is as thread-safe as the data it reads.
///
/// `operator()` (the callback): "node N, available width W (or unconstrained) -> (width, height)"
/// in physical pixels, the width of the widest line and the height of all lines of
/// `layoutText(source, options, kNoWrap or W)`. Height for width and determinism hold because
/// Asset's layout is a pure function and the width is mapped by `fitWidth`; measuring at the
/// natural width gives the natural layout (lines end only at mandatory breaks and nothing wraps
/// further).
class TextMeasurer {
public:
  /// Checks the table (sorted by node, no duplicates: `unsorted_table`; every source has a named
  /// kind and its required pointers: `invalid_source`). The options are checked by Asset at the
  /// first layout. The table is BORROWED: it must outlive the measurer.
  [[nodiscard]] static auto create(std::span<const TextBinding> table, const TextOptions &options)
      -> terreate::Result<TextMeasurer>;

  /// The Ui measure callback. Errors: `missing_text` (no entry for the node), `invalid_width`
  /// (a NaN or negative constrained width), and the errors of `layoutText`.
  [[nodiscard]] auto operator()(const ui::MeasureRequest &request) const
      -> terreate::Result<ui::Size2>;

  /// The entry of a node, or null.
  [[nodiscard]] auto find(std::uint32_t node) const noexcept -> const TextSource *;

  /// The layout of a node at a width (`asset::kNoWrap` or finite): what the callback measured.
  /// Errors: `missing_text` and those of `layoutText`.
  [[nodiscard]] auto layout(std::uint32_t node, float max_width_px) const
      -> terreate::Result<TextBlock>;

  /// The final layout of a node inside the rectangle Ui assigned (`NodeLayout::rect`): the width
  /// comes from `mode`, `TextBlock::origin` is `rect.min`. Draw it with placeLayout /
  /// placeBidiLayout at that origin. Errors: `missing_text`, `invalid_option` (`mode`),
  /// `invalid_width` (a rectangle that is not finite or has `max < min`) and those of
  /// `layoutText`.
  [[nodiscard]] auto layoutInRect(std::uint32_t node, const ui::NodeLayout &placed,
                                  RectWidth mode) const -> terreate::Result<TextBlock>;

  /// The layout of a node at the width of its LAST measure request (`record`: unconstrained ->
  /// `kNoWrap`, constrained -> that width), placed at the rectangle's corner. It is the very layout
  /// the callback answered with (same function, same width: equal line for line, equal heights, bit
  /// for bit), so the text fits its box exactly. The rectangle supplies only the corner. Lines are
  /// aligned inside the measured width, which is at most the rectangle's width (Ui floors the width
  /// it measures at, and a snapped rectangle is that wide or one pixel wider), so ink stays inside
  /// the rectangle for a constrained node; a node measured unconstrained can have a snapped
  /// rectangle up to one pixel narrower than its natural width, so its ink can exceed the rectangle
  /// by less than a pixel. Errors: `missing_record` (`!record.measured`), `invalid_width`
  /// (rectangle), `missing_text`, those of `layoutText`.
  [[nodiscard]] auto layoutMeasured(std::uint32_t node, const ui::NodeLayout &placed,
                                    const MeasureRecord &record) const
      -> terreate::Result<TextBlock>;

  /// The options the measurer was made with.
  [[nodiscard]] auto options() const noexcept -> const TextOptions & { return options_; }

private:
  TextMeasurer(std::span<const TextBinding> table, const TextOptions &options) noexcept
      : table_(table), options_(options) {}

  std::span<const TextBinding> table_;
  TextOptions options_;
};

/// A measure callable that records the last request per node into a table the APPLICATION owns,
/// then delegates to a `TextMeasurer`. Bind this one (`MeasureView::bind`) when the text is drawn
/// with `layoutMeasured`. The table has one `MeasureRecord` per node index (value-initialise it:
/// `std::vector<MeasureRecord>(nodes.size())`); the recorder borrows it and the measurer, owns
/// nothing and allocates nothing. A node index outside the table is `missing_record`. Not
/// thread-safe for the same table (it writes it).
class RecordingMeasurer {
public:
  RecordingMeasurer(const TextMeasurer &measurer, std::span<MeasureRecord> records) noexcept
      : measurer_(&measurer), records_(records) {}

  [[nodiscard]] auto operator()(const ui::MeasureRequest &request) const
      -> terreate::Result<ui::Size2>;

private:
  const TextMeasurer *measurer_;
  std::span<MeasureRecord> records_;
};

} // namespace terreate::integration::asset_ui

#endif // TERREATE_INTEGRATION_ASSET_UI_TEXT_MEASURE_HPP
