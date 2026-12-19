// `--ui` (#590): a small user interface laid out by Terreate::Ui, whose text is measured by the
// Asset-Ui Integration and drawn inside the rectangles Ui assigned. CPU only (no Vulkan, no
// window), no font file and no Adapter: the "glyphs" are the five hand-built shapes of
// text_content.hpp, shaped by hand into an asset::ShapeResult (one glyph per character, every
// advance written here), so the example shows the whole chain with exact numbers:
//
//   1. the application owns the shaped texts (`UiTexts`) and a table node -> text (`TextBinding`);
//   2. `ui::layout` asks the measurer (`TextMeasurer`, bound with `MeasureView`) for the size of
//   every
//      content-sized node at the width it will get, in physical pixels;
//   3. `TextMeasurer::layoutMeasured` gives the layout of the text at the width of the last request
//   (the
//      layout the callback measured), and `placeLayout` turns it into glyph placements at the
//      rectangle's corner, which the existing glyph renderer draws as rows of the Scene.
//
// Nothing is cached between steps: the application keeps the shaped text alive and decides when to
// lay out again.
#ifndef TERREATE_EXAMPLES_TEXT_TEXT_UI_HPP
#define TERREATE_EXAMPLES_TEXT_TEXT_UI_HPP

#include <terreate/asset/font.hpp>
#include <terreate/asset/text_layout.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>
#include <terreate/integration/asset_graphics/shaped_placement.hpp>
#include <terreate/integration/asset_ui/text_measure.hpp>
#include <terreate/ui/layout.hpp>

#include "text_content.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace text_example {
namespace ui = terreate::ui;
namespace au = terreate::integration::asset_ui;

/// The size of the example's UI and its text: the window of the example is 640 x 480, the counter
/// line of the scene is at y = 462, so the UI gets the area above it.
inline constexpr float ui_width_px = 640.0F;
inline constexpr float ui_height_px = 440.0F;
inline constexpr float ui_em_px = 24.0F;

/// A hand-shaped text: the glyph of every character, every advance exact in binary.
struct UiText {
  std::string text{};
  asset::ShapeResult shaped{};
  std::vector<asset::BreakOpportunity> breaks{};
};

/// The font of the hand-built shapes: 1000 units per em; the shapes are 28 / 32 of an em above the
/// baseline (ascender 875) and the line is one em high (descender -125, no line gap).
[[nodiscard]] inline asset::FontSet uiFontSet() {
  asset::FontFace face;
  face.id = asset::FontId{1};
  face.units = asset::FontUnits{1000};
  face.metrics.ascender = 875;
  face.metrics.descender = -125;
  face.metrics.line_gap = 0;
  face.glyph_count = 16;
  asset::FontSet set;
  set.faces.push_back(face);
  return set;
}

/// The glyph of the space: it has no ink, so the Scene lists it as `blank`.
[[nodiscard]] inline asset::GlyphKey uiSpaceKey() {
  return asset::GlyphKey{asset::FontId{1}, asset::GlyphId{9}};
}

/// One glyph per character: a letter is one of the five shapes (by its place in the alphabet), a
/// space is blank, 400 units wide; a shape is 875 units wide (the advance of text_content.hpp).
[[nodiscard]] inline terreate::Result<UiText> uiShape(std::string_view text) {
  UiText out;
  out.text = std::string(text);
  asset::ShapedRun run;
  run.font = asset::FontId{1};
  run.units = asset::FontUnits{1000};
  run.direction = asset::Direction::ltr;
  run.script = asset::kScriptLatn;
  run.bidi_level = 0;
  run.text_begin = 0;
  run.text_end = static_cast<std::uint32_t>(text.size());
  run.glyph_begin = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    asset::ShapedGlyph glyph;
    if (c == ' ') {
      glyph.glyph = uiSpaceKey();
      glyph.x_advance = 400;
    } else {
      const auto index =
          static_cast<std::size_t>(static_cast<unsigned char>(c)) % all_shapes.size();
      glyph.glyph = shapeKey(all_shapes[index]);
      glyph.x_advance = 875;
    }
    glyph.cluster = static_cast<std::uint32_t>(i);
    out.shaped.glyphs.push_back(glyph);
  }
  run.glyph_end = static_cast<std::uint32_t>(out.shaped.glyphs.size());
  out.shaped.runs.push_back(run);
  if (auto made = asset::simpleBreakOpportunities(out.text, asset::Utf8Policy::error,
                                                  asset::defaultShapeLimits(), out.breaks);
      !made)
    return std::unexpected(made.error());
  return out;
}

/// A box of the UI as laid out: the node, its rectangle in physical pixels and the lines its text
/// takes there.
struct UiBox {
  std::string name{};
  std::uint32_t node = 0;
  ui::Rect rect{};
  std::size_t lines = 0;
  /// The placements of the box's text (also the row of the Scene).
  std::size_t glyphs = 0;
};

/// What `--ui` draws: the scene content (the rows are the texts of the boxes) and the boxes.
struct UiScene {
  SceneContent content{};
  std::vector<UiBox> boxes{};
};

// Node indices of the UI.
inline constexpr std::uint32_t ui_root = 0;
inline constexpr std::uint32_t ui_title = 1;
inline constexpr std::uint32_t ui_paragraph = 2;
inline constexpr std::uint32_t ui_button = 3;

/// Lays the UI out and builds the scene content: a column (20 px padding, 12 px spacing) with a
/// title and a paragraph that stretch across it (they wrap to its width) and a button label of its
/// natural size at the start side. Every text is measured by the bridge at the width Ui gives it.
[[nodiscard]] inline terreate::Result<UiScene> uiContent() {
  auto title = uiShape("terreate ui");
  auto paragraph =
      uiShape("a paragraph of hand built glyph shapes is wrapped by the bridge to the "
              "width of its box and drawn inside the rectangle that ui layout gave it");
  auto button = uiShape("ok");
  if (!title)
    return std::unexpected(title.error());
  if (!paragraph)
    return std::unexpected(paragraph.error());
  if (!button)
    return std::unexpected(button.error());
  const asset::FontSet fonts = uiFontSet();

  // 1. The table: node -> borrowed shaped text, sorted by node.
  const std::array<au::TextBinding, 3> table{{
      {ui_title, au::makeLinesSource(title->shaped, fonts, title->breaks)},
      {ui_paragraph, au::makeLinesSource(paragraph->shaped, fonts, paragraph->breaks)},
      {ui_button, au::makeLinesSource(button->shaped, fonts, button->breaks)},
  }};
  auto measurer = au::TextMeasurer::create(
      table,
      {ui_em_px, asset::LineHeight::fromFonts(), asset::OverflowPolicy::allow, 64,
       asset::defaultShapeLimits(), asset::TextAlignment::left, asset::BidiAlignment::start});
  if (!measurer)
    return std::unexpected(measurer.error());

  // 2. The tree and the layout. Whole pixel edges (SnapPolicy::edges), scale 1.
  ui::Node root =
      ui::makeAnchored(ui::no_parent, ui::HorizontalMode::logical, {{0, 0}, {1, 1}}, {0, 0, 0, 0});
  root.container = ui::Container::stack;
  root.stack = {ui::StackDirection::top_to_bottom, ui::MainAlign::start, 12.0F, {20, 20, 20, 20}};
  const auto text_node = [](ui::CrossAlign cross) {
    ui::Node node = ui::makeFlow(ui_root, ui::HorizontalMode::logical, {0, 0}, 0.0F, cross);
    node.content_sized = true;
    return node;
  };
  const std::array<ui::Node, 4> nodes{root, text_node(ui::CrossAlign::stretch),
                                      text_node(ui::CrossAlign::stretch),
                                      text_node(ui::CrossAlign::start)};
  const ui::LayoutOptions options{
      {ui_width_px, ui_height_px}, ui::Direction::ltr, 1.0F, ui::SnapPolicy::edges};
  std::vector<au::MeasureRecord> records(nodes.size());
  au::RecordingMeasurer recorder(*measurer, records);
  auto laid = ui::layout(nodes, options, ui::MeasureView::bind(recorder));
  if (!laid)
    return std::unexpected(laid.error());

  // 3. The text of every box in its rectangle, as placements of the glyph renderer.
  UiScene scene;
  auto content = handBuiltContent();
  if (!content)
    return std::unexpected(content.error());
  scene.content = std::move(*content);
  scene.content.source = "hand-built shapes laid out by Ui, measured by the Asset-Ui bridge";
  scene.content.rows.clear();
  scene.content.blank.push_back(uiSpaceKey());
  struct Entry {
    std::uint32_t node;
    const char *name;
    std::array<std::uint8_t, 4> color;
  };
  const std::array<Entry, 3> entries{{{ui_title, "title", {255, 235, 190, 255}},
                                      {ui_paragraph, "paragraph", {190, 235, 255, 255}},
                                      {ui_button, "button", {255, 170, 170, 255}}}};
  for (const Entry &entry : entries) {
    const ui::NodeLayout &placed = (*laid)[entry.node];
    const auto block = measurer->layoutMeasured(entry.node, placed, records[entry.node]);
    if (!block)
      return std::unexpected(block.error());
    TextRow row;
    row.atlas = AtlasSlot::field;
    row.em_pixels = ui_em_px;
    row.x = block->origin.x;
    row.y = block->origin.y;
    row.color = entry.color;
    std::vector<ag::GlyphPlacement> placements;
    const ag::PlaceLayoutOptions place(ag::LayoutOrigin{block->origin.x, block->origin.y},
                                       entry.color, ag::PenRounding::none);
    if (auto done = ag::placeLayout(*block->shaped, block->lines, *block->fonts, place, placements);
        !done)
      return std::unexpected(done.error());
    scene.boxes.push_back(
        {entry.name, entry.node, placed.rect, block->lines.lines.size(), placements.size()});
    row.placed = std::move(placements);
    scene.content.rows.push_back(std::move(row));
  }
  return scene;
}

} // namespace text_example

#endif // TERREATE_EXAMPLES_TEXT_TEXT_UI_HPP
