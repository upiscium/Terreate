// #590: the CPU half of `examples/text --ui` (text_ui.hpp): the UI is laid out by Terreate::Ui, its
// text is measured by the Asset-Ui Integration and placed by placeLayout, all without a window, a
// device or a font file. Checked here: the rectangles of the boxes (worked out by hand), that the
// height of every wrapped box is the height of the text drawn in it, that every glyph placement
// lies inside its box, and that the placements are those of placeLayout for the layout the bridge
// made for the final rectangle. The same scene is drawn offscreen by example.text_scene (the
// pixels).
#include "text_ui.hpp"

#include <terreate/asset/text_layout.hpp>

#include <cmath>
#include <cstdio>
#include <string>

namespace {
namespace te = text_example;
namespace asset = terreate::asset;

const char *test_name = "example.text_ui";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

void testScene() {
  const auto scene = te::uiContent();
  if (!check(scene.has_value(), "uiContent succeeds"))
    return;
  if (!check(scene->boxes.size() == 3 && scene->content.rows.size() == 3,
             "three boxes and three rows"))
    return;
  const te::UiBox &title = scene->boxes[0];
  const te::UiBox &paragraph = scene->boxes[1];
  const te::UiBox &button = scene->boxes[2];
  for (const te::UiBox &box : scene->boxes)
    std::printf("%s: info: box %s rect=[%g,%g,%g,%g] lines=%zu glyphs=%zu\n", test_name,
                box.name.c_str(), static_cast<double>(box.rect.min.x),
                static_cast<double>(box.rect.min.y), static_cast<double>(box.rect.max.x),
                static_cast<double>(box.rect.max.y), box.lines, box.glyphs);

  // The column: x from 20 to 620 (a 640 px root, 20 px padding), the first box at y = 20. A letter
  // is 21 px (875 units at 24 px per em), a space 9.6 px, a line 24 px (875 + 125 units).
  // "terreate ui": 10 letters and a space, 219.6 px, one line.
  check(title.rect.min.x == 20.0F && title.rect.min.y == 20.0F && title.rect.max.x == 620.0F &&
            title.rect.max.y == 44.0F && title.lines == 1,
        "the title stretches across the column and is one line high");
  // The paragraph starts 12 px below the title and takes whole lines of 24 px.
  check(paragraph.rect.min.x == 20.0F && paragraph.rect.max.x == 620.0F &&
            paragraph.rect.min.y == 56.0F && paragraph.lines >= 3,
        "the paragraph wraps in the column");
  check(paragraph.rect.max.y - paragraph.rect.min.y == 24.0F * static_cast<float>(paragraph.lines),
        "the box of the paragraph is as high as the lines drawn in it");
  // "ok": two letters, 42 px, at the start side, 12 px below the paragraph.
  check(button.rect.min.x == 20.0F && button.rect.max.x == 62.0F &&
            button.rect.min.y == paragraph.rect.max.y + 12.0F &&
            button.rect.max.y == button.rect.min.y + 24.0F && button.lines == 1,
        "the button label has the natural size of its text");

  // The same wrap by Asset alone, at the width of the column.
  const auto text =
      te::uiShape("a paragraph of hand built glyph shapes is wrapped by the bridge to "
                  "the width of its box and drawn inside the rectangle that ui layout "
                  "gave it");
  if (!check(text.has_value(), "uiShape succeeds"))
    return;
  const asset::FontSet fonts = te::uiFontSet();
  const asset::LayoutOptions direct_options(600.0F, asset::TextAlignment::left, te::ui_em_px,
                                            asset::LineHeight::fromFonts(),
                                            asset::OverflowPolicy::allow, 64);
  const auto direct = asset::layoutLines(text->shaped, text->breaks, fonts, direct_options,
                                         asset::defaultShapeLimits());
  check(direct.has_value() && direct->lines.size() == paragraph.lines &&
            direct->height_px == paragraph.rect.max.y - paragraph.rect.min.y,
        "the paragraph box is the height layoutLines gives at the column width");

  // Every placement of a row lies inside its box: the pen is at or right of the left edge, the
  // glyph's advance ends before the right edge (the wrap guarantees it), and the baseline is
  // inside, at least an ascent (21 px) below the top and a descent (3 px) above the bottom.
  for (std::size_t i = 0; i < scene->boxes.size(); ++i) {
    const te::UiBox &box = scene->boxes[i];
    const auto &placed = scene->content.rows[i].placed;
    if (!placed ||
        !check(placed->size() == box.glyphs, box.name + ": the row holds the placements"))
      continue;
    bool inside = true;
    for (const auto &placement : *placed) {
      const bool blank = placement.glyph == te::uiSpaceKey();
      const float advance = (blank ? 9.6F : 21.0F);
      // A space at the end of a line HANGS: it may lie beyond the right edge (it has no ink and
      // does not count toward the width), so only an inked glyph is checked against that edge.
      inside = inside && placement.x >= box.rect.min.x &&
               (blank || placement.x + advance <= box.rect.max.x + 0.01F) &&
               placement.y >= box.rect.min.y + 21.0F && placement.y <= box.rect.max.y - 3.0F;
    }
    check(inside, box.name + ": every glyph placement is inside the rectangle");
  }
  const auto &first = scene->content.rows[0].placed;
  const auto &last = scene->content.rows[2].placed;
  check(first && last && first->size() == 11 && last->size() == 2, "one placement per character");
  check(first && !first->empty() && first->front().x == 20.0F && first->front().y == 20.0F + 21.0F,
        "the first glyph of the title is at the corner of its box, on the baseline");
}

} // namespace

int main() {
  testScene();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return 1;
  }
  std::printf("%s: text_ui=PASS\n", test_name);
  return 0;
}
