// #590: the Asset-Ui Integration (text_measure.hpp). A small Ui tree (a column with a label, a
// wrapping paragraph, a natural-size button and a button with a minimum width; an rtl root with
// bidirectional paragraphs) is laid out by Ui with the measure callback bound to a TextMeasurer
// over REAL shaped text (shapeText with the reference SimpleShaper and shapeBidiText with the
// right to left capable fixture shaper, both over a programmatic font: no font file, no Adapter,
// no GPU). The key property under test: the size the callback answers for a width equals the size
// of the layout that is drawn in the rectangle Ui assigned, so wrapped text fits its box.
//
// The font is bidi_shaping_fixture's: 1000 units per em, ascender 800, descender -200, no line
// gap, 500 units (half an em) for every glyph of font 1: at 10 px per em a character is 5 px and
// a line 10 px high. This test links Terreate::IntegrationAssetUi (Asset and Ui) and nothing else.
#include <terreate/asset/text_bidi.hpp>
#include <terreate/asset/text_shaper.hpp>
#include <terreate/integration/asset_ui/asset_ui_error.hpp>
#include <terreate/integration/asset_ui/text_measure.hpp>
#include <terreate/ui/layout.hpp>

#include "bidi_shaping_fixture.hpp"
#include "ui_test_support.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "the Asset-Ui Integration must not expose Vulkan or GLFW"
#endif

namespace {
namespace asset = terreate::asset;
namespace bridge = terreate::integration::asset_ui;
namespace fx = bidi_shaping_fixture;
namespace ui = terreate::ui;
using bridge::AssetUiError;
using ui_test::check;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kNoWrap = asset::kNoWrap;

// A value that is not an enumerator, to test that it is refused.
template <typename E> E invalidEnum(std::underlying_type_t<E> value) {
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  return static_cast<E>(value);
}

template <typename T, typename E> bool hasCode(const terreate::Result<T> &result, E error) {
  return !result && result.error().code() == make_error_code(error);
}

std::string S(std::u8string_view text) { return {text.begin(), text.end()}; }

// ---- Real shaped text ---------------------------------------------------------------------------

struct Selector {
  terreate::Result<asset::FontId> operator()(char32_t codepoint, asset::FontId requested,
                                             const asset::FontSet &set) {
    return asset::selectFallbackByCoverage(codepoint, requested, set);
  }
};

// One shaped text with everything a TextSource borrows, kept alive together (and never moved after
// the sources are made: the vectors live in a std::vector of stable heap blocks).
struct Text {
  std::string text;
  asset::ShapeResult shaped;
  std::vector<asset::BreakOpportunity> breaks;
  std::vector<asset::BidiParagraph> paragraphs;
};

struct Env {
  asset::FontSet set = fx::makeSet();
  fx::Source source{};
  asset::SimpleShaper simple{asset::GlyphSourceView::bind(source)};
  fx::LevelShaper level_shaper{asset::GlyphSourceView::bind(source)};
  Selector selector{};
  asset::ShapeLimits limits = asset::defaultShapeLimits();

  [[nodiscard]] auto request(std::string_view text, asset::Direction direction) const {
    return asset::ShapeRequest(text, asset::FontId{1}, direction, asset::kScriptZyyy,
                               asset::LanguageTag{}, {}, asset::Utf8Policy::error,
                               asset::MissingCoverage::notdef);
  }

  // Left to right text through shapeText and the SimpleShaper.
  [[nodiscard]] auto ltr(const std::string &text) -> Text {
    Text out;
    out.text = text;
    asset::SimpleShaper &shaper = simple;
    auto shaped = asset::shapeText(
        request(text, asset::Direction::ltr), set, asset::FallbackSelector::bind(selector),
        asset::ShaperView::bind(shaper), asset::SimpleShaper::capabilities(), limits);
    check(shaped.has_value(), "shapeText succeeds");
    if (shaped)
      out.shaped = std::move(*shaped);
    breaksOf(out);
    return out;
  }

  // Text with levels (pieces of (text, level)) through shapeBidiText; the paragraph covers it all
  // with the base level of `direction` (ui::singleParagraph).
  [[nodiscard]] auto bidi(const std::vector<std::pair<std::string, std::uint8_t>> &pieces,
                          ui::Direction direction) -> Text {
    Text out;
    std::vector<asset::BidiLevelRun> levels;
    for (const auto &[piece, level] : pieces) {
      const auto begin = static_cast<std::uint32_t>(out.text.size());
      out.text += piece;
      levels.push_back({begin, static_cast<std::uint32_t>(out.text.size()), level});
    }
    auto shaped = asset::shapeBidiText(request(out.text, asset::Direction::ltr), levels, set,
                                       asset::FallbackSelector::bind(selector),
                                       asset::ShaperView::bind(level_shaper),
                                       fx::LevelShaper::capabilities(), limits);
    check(shaped.has_value(), "shapeBidiText succeeds");
    if (shaped)
      out.shaped = std::move(*shaped);
    out.paragraphs = {bridge::singleParagraph(out.text, direction)};
    breaksOf(out);
    return out;
  }

  void breaksOf(Text &out) const {
    const auto made =
        asset::simpleBreakOpportunities(out.text, asset::Utf8Policy::error, limits, out.breaks);
    check(made.has_value(), "simpleBreakOpportunities succeeds");
  }
};

bridge::TextSource linesSource(const Env &env, const Text &text) {
  return bridge::makeLinesSource(text.shaped, env.set, text.breaks);
}
bridge::TextSource bidiSource(const Env &env, const Text &text) {
  return bridge::makeBidiSource(text.shaped, env.set, text.text, asset::Utf8Policy::error,
                                text.paragraphs, text.breaks);
}

bridge::TextOptions textOptions(float em, asset::TextAlignment alignment,
                                asset::BidiAlignment bidi_alignment) {
  return {em,
          asset::LineHeight::fromFonts(),
          asset::OverflowPolicy::allow,
          512,
          asset::defaultShapeLimits(),
          alignment,
          bidi_alignment};
}

// ---- The scene ----------------------------------------------------------------------------------

constexpr const char *kTitle = "Settings";
constexpr const char *kBody =
    "the quick brown fox jumps over the lazy dog and keeps running far away";
constexpr const char *kButton = "OK";
constexpr const char *kWide = "Cancel";

// Node indices of the scene.
constexpr std::uint32_t kRoot = 0;
constexpr std::uint32_t kLabel = 1;
constexpr std::uint32_t kParagraph = 2;
constexpr std::uint32_t kNaturalButton = 3;
constexpr std::uint32_t kClampedButton = 4;

std::vector<ui::Node> sceneNodes() {
  ui::Node root =
      ui::makeAnchored(ui::no_parent, ui::HorizontalMode::logical, {{0, 0}, {1, 1}}, {0, 0, 0, 0});
  root.container = ui::Container::stack;
  root.stack = {ui::StackDirection::top_to_bottom, ui::MainAlign::start, 4.0F, {8, 8, 8, 8}};
  auto text = [](ui::CrossAlign cross) {
    ui::Node node = ui::makeFlow(kRoot, ui::HorizontalMode::logical, {0, 0}, 0.0F, cross);
    node.content_sized = true;
    return node;
  };
  std::vector<ui::Node> nodes{root, text(ui::CrossAlign::stretch), text(ui::CrossAlign::stretch),
                              text(ui::CrossAlign::start), text(ui::CrossAlign::start)};
  nodes[kClampedButton].min_size = {70.0F, 0.0F}; // a logical minimum width wider than the text
  return nodes;
}

// How each text node is drawn: wrapped to its rectangle, or as measured without a width.
bridge::RectWidth modeOf(std::uint32_t node) {
  return node == kNaturalButton ? bridge::RectWidth::natural : bridge::RectWidth::wrap;
}

// Records the calls Ui makes, then answers with the bridge.
struct Recorder {
  const bridge::TextMeasurer *measurer;
  std::vector<ui::MeasureRequest> calls;
  terreate::Result<ui::Size2> operator()(const ui::MeasureRequest &request) {
    calls.push_back(request);
    return (*measurer)(request);
  }
  // The last request for a node.
  [[nodiscard]] const ui::MeasureRequest *last(std::uint32_t node) const {
    for (std::size_t i = calls.size(); i > 0; --i)
      if (calls[i - 1].node == node)
        return &calls[i - 1];
    return nullptr;
  }
};

bool sameLines(const bridge::TextBlock &a, const bridge::TextBlock &b) {
  if (a.kind != b.kind || a.width_px != b.width_px || a.height_px != b.height_px)
    return false;
  if (a.kind == bridge::TextKind::bidi) {
    // The same lines and segments; the x offsets may differ in the last bit when a width was
    // recomputed from a rectangle (alignment is computed from the width).
    if (a.bidi.lines.size() != b.bidi.lines.size())
      return false;
    for (std::size_t i = 0; i < a.bidi.lines.size(); ++i) {
      const asset::BidiLine &x = a.bidi.lines[i];
      const asset::BidiLine &y = b.bidi.lines[i];
      if (x.width_px != y.width_px || x.hang_width_px != y.hang_width_px ||
          x.baseline_y_px != y.baseline_y_px || x.text_begin != y.text_begin ||
          x.text_end != y.text_end || x.segments.size() != y.segments.size())
        return false;
      for (std::size_t s = 0; s < x.segments.size(); ++s)
        if (x.segments[s].run != y.segments[s].run ||
            x.segments[s].glyph_begin != y.segments[s].glyph_begin ||
            x.segments[s].glyph_end != y.segments[s].glyph_end ||
            x.segments[s].level != y.segments[s].level)
          return false;
    }
    return true;
  }
  if (a.lines.lines.size() != b.lines.lines.size())
    return false;
  for (std::size_t i = 0; i < a.lines.lines.size(); ++i) {
    const asset::TextLine &x = a.lines.lines[i];
    const asset::TextLine &y = b.lines.lines[i];
    if (x.glyph_begin != y.glyph_begin || x.glyph_end != y.glyph_end || x.width_px != y.width_px ||
        x.baseline_y_px != y.baseline_y_px)
      return false;
  }
  return true;
}

std::size_t lineCount(const bridge::TextBlock &block) {
  return block.kind == bridge::TextKind::lines ? block.lines.lines.size() : block.bidi.lines.size();
}

// The result of one scene run, for the checks and the golden hash.
struct SceneRun {
  std::vector<ui::NodeLayout> results;
  std::vector<bridge::TextBlock> blocks; // per text node 1..4
  std::vector<ui::MeasureRequest> calls;
};

// Lays the scene out and checks the key property for every text node.
SceneRun runScene(const std::vector<bridge::TextBinding> &table, float em_physical,
                  const ui::LayoutOptions &options, const std::string &what,
                  asset::TextAlignment alignment = asset::TextAlignment::left,
                  asset::BidiAlignment bidi_alignment = asset::BidiAlignment::start) {
  SceneRun run;
  const auto measurer =
      bridge::TextMeasurer::create(table, textOptions(em_physical, alignment, bidi_alignment));
  if (!check(measurer.has_value(), what + ": the measurer is created"))
    return run;
  Recorder recorder{&*measurer, {}};
  const auto nodes = sceneNodes();
  auto laid = ui::layout(nodes, options, ui::MeasureView::bind(recorder));
  if (!check(laid.has_value(), what + ": the layout succeeds")) {
    if (!laid)
      std::fprintf(stderr, "  error: %s / %s\n", laid.error().context().c_str(),
                   laid.error().detail().c_str());
    return run;
  }
  run.results = std::move(*laid);
  run.calls = recorder.calls;
  const bool snapped = options.snap == ui::SnapPolicy::edges;
  for (std::uint32_t node = kLabel; node <= kClampedButton; ++node) {
    const ui::NodeLayout &placed = run.results[node];
    const std::string tag = what + ", node " + std::to_string(node);
    auto block = measurer->layoutInRect(node, placed, modeOf(node));
    if (!check(block.has_value(), tag + ": the text lays out in its rectangle"))
      continue;
    const ui::MeasureRequest *last = recorder.last(node);
    check(last != nullptr && placed.measured, tag + ": the node was measured");
    // (b) The size the callback answered last is the size of the layout that is drawn.
    check(snapped || (placed.content_size.width == block->width_px &&
                      placed.content_size.height == block->height_px),
          tag + ": the last answer is the drawn layout size");
    const float rect_w = placed.rect.max.x - placed.rect.min.x;
    const float rect_h = placed.rect.max.y - placed.rect.min.y;
    check(block->origin.x == placed.rect.min.x && block->origin.y == placed.rect.min.y,
          tag + ": the layout origin is the rectangle's corner");
    if (!snapped) {
      check(std::fabs(rect_h - block->height_px) <= 1e-3F,
            tag + ": the rectangle is exactly as high as the drawn layout (" +
                std::to_string(rect_h) + " vs " + std::to_string(block->height_px) + ")");
      check(block->width_px <= rect_w + bridge::kFitSlackPx + 1e-3F,
            tag + ": the drawn layout fits the rectangle's width");
      if (last != nullptr) {
        // The drawn layout is the one measured at the last width, line for line.
        const auto measured =
            measurer->layout(node, last->width_constrained ? last->available_width_px : kNoWrap);
        check(measured.has_value() && sameLines(*measured, *block),
              tag + ": the drawn layout is the measured layout, line for line");
      }
    } else {
      // Under snapping Ui floors the width it hands to the callback and the rectangle is
      // floor(w) or ceil(w) wide: the drawn text still fits within a pixel in both directions.
      check(block->height_px <= rect_h + 1.0F,
            tag + ": the drawn layout fits the snapped rectangle's height");
      check(block->width_px <= rect_w + 1.0F,
            tag + ": the drawn layout fits the snapped rectangle's width");
      if (last != nullptr && last->width_constrained && rect_w == last->available_width_px) {
        const auto measured = measurer->layout(node, last->available_width_px);
        check(measured.has_value() && sameLines(*measured, *block),
              tag + ": a snapped rectangle as wide as the measured width draws the measured lines");
      }
    }
    run.blocks.push_back(std::move(*block));
  }
  return run;
}

// ---- Tests
// ----------------------------------------------------------------------------------------

// (a) The callback against direct layoutLines, at several widths, and the options that matter.
void testAgainstDirectLayout() {
  Env env;
  const Text body = env.ltr(kBody);
  const std::vector<bridge::TextBinding> table{{kParagraph, linesSource(env, body)}};
  const auto options = textOptions(10.0F, asset::TextAlignment::left, asset::BidiAlignment::start);
  const auto measurer = bridge::TextMeasurer::create(table, options);
  if (!check(measurer.has_value(), "a: the measurer is created"))
    return;
  for (const float width : {1000.0F, 340.0F, 200.0F, 125.0F, 80.0F, 47.5F, 20.0F, 5.0F, 0.0F}) {
    const auto answer = (*measurer)({kParagraph, true, width});
    // layoutLines needs a width above 0; the bridge's fitWidth(0) is the slack alone.
    const float direct_width = width == 0.0F ? bridge::kFitSlackPx : width;
    const asset::LayoutOptions direct_options(direct_width, asset::TextAlignment::left, 10.0F,
                                              asset::LineHeight::fromFonts(),
                                              asset::OverflowPolicy::allow, 512);
    const auto direct =
        asset::layoutLines(body.shaped, body.breaks, env.set, direct_options, env.limits);
    if (check(answer.has_value() && direct.has_value(),
              "a: both succeed at " + std::to_string(width))) {
      check(answer->width == direct->width_px && answer->height == direct->height_px,
            "a: the callback is layoutLines at " + std::to_string(width) + ": " +
                std::to_string(answer->width) + "x" + std::to_string(answer->height) + " vs " +
                std::to_string(direct->width_px) + "x" + std::to_string(direct->height_px));
      check(answer->width <= std::max(width, 5.0F) + bridge::kFitSlackPx,
            "a: the width never exceeds the limit (but for one cluster that cannot be split)");
    }
  }
  // The text is 71 characters of 5 px; at 200 px it is wrapped to several lines of 10 px.
  const auto narrow = (*measurer)({kParagraph, true, 200.0F});
  check(narrow.has_value() && narrow->height > 10.0F && std::fmod(narrow->height, 10.0F) == 0.0F,
        "a: a wrapped paragraph is whole lines of 10 px");
  // (d) Unconstrained: the natural size, the same as direct layout without a width.
  const auto natural = (*measurer)({kParagraph, false, 0.0F});
  const asset::LayoutOptions natural_options(kNoWrap, asset::TextAlignment::left, 10.0F,
                                             asset::LineHeight::fromFonts(),
                                             asset::OverflowPolicy::allow, 512);
  const auto direct_natural =
      asset::layoutLines(body.shaped, body.breaks, env.set, natural_options, env.limits);
  check(natural.has_value() && direct_natural.has_value() &&
            natural->width == direct_natural->width_px &&
            natural->height == direct_natural->height_px && natural->height == 10.0F &&
            natural->width == 5.0F * static_cast<float>(std::string_view(kBody).size()),
        "d: unconstrained is the natural size: one line of 71 characters");
  // The width given is ignored when unconstrained.
  const auto ignored = (*measurer)({kParagraph, false, 12.0F});
  check(ignored.has_value() && ignored->width == natural->width &&
            ignored->height == natural->height,
        "d: the available width is ignored when the request is unconstrained");
  // Alignment moves the lines, it does not change the size.
  for (const asset::TextAlignment alignment :
       {asset::TextAlignment::center, asset::TextAlignment::right}) {
    const auto aligned = bridge::TextMeasurer::create(
        table, textOptions(10.0F, alignment, asset::BidiAlignment::start));
    const auto size = (*aligned)({kParagraph, true, 200.0F});
    check(size.has_value() && narrow.has_value() && size->width == narrow->width &&
              size->height == narrow->height,
          "alignment does not change the measured size");
  }
  const auto centered = bridge::TextMeasurer::create(
      table, textOptions(10.0F, asset::TextAlignment::center, asset::BidiAlignment::start));
  const auto drawn = centered->layout(kParagraph, 200.0F);
  check(drawn.has_value() && drawn->lines.lines.size() > 1 &&
            drawn->lines.lines[0].x_offset_px > 0.0F,
        "alignment is applied to the drawn layout (centre gives a positive offset)");
  // A fixed line height is honoured by the measure.
  auto fixed_options = options;
  fixed_options.line_height = asset::LineHeight::fixedPx(14.0F);
  const auto fixed = bridge::TextMeasurer::create(table, fixed_options);
  const auto fixed_size = (*fixed)({kParagraph, true, 200.0F});
  check(fixed_size.has_value() && narrow.has_value() &&
            fixed_size->height == 14.0F * (narrow->height / 10.0F),
        "a fixed line height of 14 px: the same lines, 14 px each");
}

// (e) Measuring at the natural width gives the natural height, also where the float sum of the
// natural width is below the exact sum (inexact advances at odd sizes).
void testNaturalWidthContract() {
  Env env;
  const std::vector<Text> texts{env.ltr(kTitle), env.ltr(kBody), env.ltr(kWide),
                                env.ltr("two\nlines of text\nand a third")};
  std::vector<bridge::TextBinding> table;
  table.reserve(texts.size());
  for (std::uint32_t i = 0; i < texts.size(); ++i)
    table.push_back({i, linesSource(env, texts[i])});
  std::size_t cases = 0;
  std::size_t asset_alone_would_wrap = 0;
  for (int step = 0; step < 60; ++step) {
    const float em = 7.0F + (0.37F * static_cast<float>(step));
    const auto measurer = bridge::TextMeasurer::create(
        table, textOptions(em, asset::TextAlignment::left, asset::BidiAlignment::start));
    for (std::uint32_t node = 0; node < texts.size(); ++node) {
      const auto natural = (*measurer)({node, false, 0.0F});
      if (!check(natural.has_value(), "e: the natural measure succeeds"))
        continue;
      const auto at_natural = (*measurer)({node, true, natural->width});
      ++cases;
      check(at_natural.has_value() && at_natural->height == natural->height &&
                at_natural->width == natural->width,
            "e: measuring at the natural width gives the natural size (em " + std::to_string(em) +
                ", node " + std::to_string(node) + ")");
      // The same text, measured by Asset alone at the float width: for some sizes it wraps.
      const asset::LayoutOptions bare(natural->width, asset::TextAlignment::left, em,
                                      asset::LineHeight::fromFonts(), asset::OverflowPolicy::allow,
                                      512);
      const auto direct =
          asset::layoutLines(texts[node].shaped, texts[node].breaks, env.set, bare, env.limits);
      if (direct && direct->height_px != natural->height)
        ++asset_alone_would_wrap;
    }
  }
  check(cases > 100, "e: enough natural-width cases ran");
  check(asset_alone_would_wrap > 0,
        "e: Asset alone does wrap at its own float width for some sizes (the slack is needed)");
  // This is why the bridge adds the slack: report that the effect is real (it is not an error).
  std::printf("integration.asset_ui: info: %zu of %zu natural-width cases wrap in Asset alone\n",
              asset_alone_would_wrap, cases);
}

// The whole chain: Ui layout of the column, (b) the final rectangle is the drawn layout, at three
// scales, with and without snapping, at several root widths.
void testLtrScene() {
  Env env;
  const Text title = env.ltr(kTitle);
  const Text body = env.ltr(kBody);
  const Text button = env.ltr(kButton);
  const Text wide = env.ltr(kWide);
  // The paragraph is a bidirectional text with a Hebrew word inside: the bidi path in an ltr tree.
  const Text mixed = env.bidi({{"the quick brown ", 0},
                               {S(u8"אבג דהו"), 1},
                               {" jumps over the lazy dog and keeps running", 0}},
                              ui::Direction::ltr);
  const std::vector<bridge::TextBinding> table{{kLabel, linesSource(env, title)},
                                               {kParagraph, linesSource(env, body)},
                                               {kNaturalButton, linesSource(env, button)},
                                               {kClampedButton, linesSource(env, wide)}};
  const std::vector<bridge::TextBinding> bidi_table{{kLabel, linesSource(env, title)},
                                                    {kParagraph, bidiSource(env, mixed)},
                                                    {kNaturalButton, linesSource(env, button)},
                                                    {kClampedButton, linesSource(env, wide)}};
  std::size_t wrapped_paragraphs = 0;
  for (const float scale : {1.0F, 1.5F, 2.0F}) {
    for (const auto snap : {ui::SnapPolicy::none, ui::SnapPolicy::edges}) {
      for (const float width : {120.0F, 163.0F, 200.0F, 257.0F, 333.0F, 800.0F}) {
        const ui::LayoutOptions options{{width, 600.0F}, ui::Direction::ltr, scale, snap};
        const std::string what = "ltr scale " + std::to_string(scale) +
                                 (snap == ui::SnapPolicy::edges ? " snapped" : " exact") +
                                 " width " + std::to_string(width);
        for (const auto *which : {&table, &bidi_table}) {
          const auto run = runScene(*which, 10.0F * scale, options,
                                    what + (which == &table ? " lines" : " bidi"));
          if (run.blocks.size() == 4 && lineCount(run.blocks[1]) > 1)
            ++wrapped_paragraphs;
        }
      }
    }
  }
  check(wrapped_paragraphs > 20, "the paragraph wraps in many of the cases");
}

// (c) The snapped width the callback sees is floored, and the text measured at it fits the snapped
// rectangle (a rectangle one pixel wider than the measured width draws the same or fewer lines).
void testSnapping() {
  Env env;
  const Text body = env.ltr(kBody);
  const Text title = env.ltr(kTitle);
  const Text button = env.ltr(kButton);
  const Text wide = env.ltr(kWide);
  const std::vector<bridge::TextBinding> table{{kLabel, linesSource(env, title)},
                                               {kParagraph, linesSource(env, body)},
                                               {kNaturalButton, linesSource(env, button)},
                                               {kClampedButton, linesSource(env, wide)}};
  for (const float scale : {1.5F, 2.0F}) {
    const ui::LayoutOptions options{
        {211.0F, 500.0F}, ui::Direction::ltr, scale, ui::SnapPolicy::edges};
    const auto measurer = bridge::TextMeasurer::create(
        table, textOptions(10.0F * scale, asset::TextAlignment::left, asset::BidiAlignment::start));
    Recorder recorder{&*measurer, {}};
    const auto nodes = sceneNodes();
    const auto laid = ui::layout(nodes, options, ui::MeasureView::bind(recorder));
    if (!check(laid.has_value(), "c: the layout succeeds"))
      continue;
    bool floored = true;
    for (const ui::MeasureRequest &call : recorder.calls)
      if (call.width_constrained && call.available_width_px != std::floor(call.available_width_px))
        floored = false;
    check(floored && !recorder.calls.empty(),
          "c: every width the callback receives is a whole pixel");
    for (std::uint32_t node = kLabel; node <= kClampedButton; ++node) {
      const ui::Rect &r = (*laid)[node].rect;
      check(r.min.x == std::floor(r.min.x) && r.max.x == std::floor(r.max.x) &&
                r.min.y == std::floor(r.min.y) && r.max.y == std::floor(r.max.y),
            "c: snapped edges are whole pixels");
    }
    // The paragraph: stretched to the column width; the rectangle height is the measured height
    // (a whole number of 10 * scale pixel lines, rounded by the edges).
    const ui::NodeLayout &para = (*laid)[kParagraph];
    const auto drawn = measurer->layoutInRect(kParagraph, para, bridge::RectWidth::wrap);
    check(drawn.has_value() && drawn->height_px <= (para.rect.max.y - para.rect.min.y) + 1.0F,
          "c: the paragraph fits the snapped rectangle");
  }
}

// (f) An rtl root: the bidi path, paragraph direction from the root direction.
void testRtlScene() {
  Env env;
  const Text title = env.bidi({{S(u8"אבג דהו"), 1}}, ui::Direction::rtl);
  const Text body = env.bidi({{S(u8"אבג דהו זחט יכל מנס עפצ קרש תאב גדה "), 1},
                              {"ok go", 2},
                              {S(u8" וזח טיכ למנ סעפ צקר שתא בגד הוז חטי כלמ"), 1}},
                             ui::Direction::rtl);
  const Text button = env.bidi({{S(u8"אב"), 1}}, ui::Direction::rtl);
  const Text wide = env.bidi({{S(u8"אבג דהו"), 1}}, ui::Direction::rtl);
  const std::vector<bridge::TextBinding> table{{kLabel, bidiSource(env, title)},
                                               {kParagraph, bidiSource(env, body)},
                                               {kNaturalButton, bidiSource(env, button)},
                                               {kClampedButton, bidiSource(env, wide)}};
  // The paragraph direction is the root direction.
  check(body.paragraphs.size() == 1 && body.paragraphs[0].base_level == 1 &&
            bridge::singleParagraph("abc", ui::Direction::ltr).base_level == 0 &&
            bridge::singleParagraph("abc", ui::Direction::rtl).text_end == 3,
        "f: singleParagraph takes the level from the root direction");
  std::size_t wrapped = 0;
  for (const float scale : {1.0F, 1.5F, 2.0F}) {
    for (const auto snap : {ui::SnapPolicy::none, ui::SnapPolicy::edges}) {
      for (const float width : {150.0F, 211.0F, 300.0F}) {
        const ui::LayoutOptions options{{width, 600.0F}, ui::Direction::rtl, scale, snap};
        const auto run =
            runScene(table, 10.0F * scale, options,
                     "rtl scale " + std::to_string(scale) + " width " + std::to_string(width),
                     asset::TextAlignment::left, asset::BidiAlignment::start);
        if (run.blocks.size() == 4 && lineCount(run.blocks[1]) > 1)
          ++wrapped;
        // The natural button sits at the START (right) side of an rtl column.
        if (run.results.size() == 5)
          check(run.results[kNaturalButton].rect.max.x >
                    run.results[kRoot].rect.max.x - 8.0F * scale - 1.0F,
                "f: the start-aligned button is at the right edge of the rtl column");
      }
    }
  }
  check(wrapped > 3, "f: the rtl paragraph wraps");
  // The callback is layoutBidiLines at the width, with the paragraph level of the source.
  const auto measurer = bridge::TextMeasurer::create(
      table, textOptions(10.0F, asset::TextAlignment::left, asset::BidiAlignment::start));
  for (const float width : {1000.0F, 120.0F, 60.0F, 25.0F}) {
    const auto answer = (*measurer)({kParagraph, true, width});
    const asset::BidiLayoutOptions direct_options(width, asset::BidiAlignment::start, 10.0F,
                                                  asset::LineHeight::fromFonts(),
                                                  asset::OverflowPolicy::allow, 512);
    const auto direct =
        asset::layoutBidiLines(body.shaped, body.text, asset::Utf8Policy::error, body.paragraphs,
                               body.breaks, env.set, direct_options, env.limits);
    check(answer.has_value() && direct.has_value() && answer->width == direct->width_px &&
              answer->height == direct->height_px,
          "f: the callback is layoutBidiLines at " + std::to_string(width));
  }
  // Alignment (start in an rtl paragraph is the right side) does not change the size.
  const auto at_end = bridge::TextMeasurer::create(
      table, textOptions(10.0F, asset::TextAlignment::left, asset::BidiAlignment::end));
  const auto a = (*measurer)({kParagraph, true, 120.0F});
  const auto b = (*at_end)({kParagraph, true, 120.0F});
  check(a.has_value() && b.has_value() && a->width == b->width && a->height == b->height,
        "f: bidi alignment does not change the size");
  const auto start_layout = measurer->layout(kParagraph, 120.0F);
  const auto end_layout = at_end->layout(kParagraph, 120.0F);
  check(start_layout.has_value() && end_layout.has_value() && !start_layout->bidi.lines.empty() &&
            start_layout->bidi.lines[0].x_offset_px != end_layout->bidi.lines[0].x_offset_px,
        "f: but it changes where the lines are drawn");
}

// (g) The errors.
void testErrors() {
  Env env;
  const Text body = env.ltr(kBody);
  const Text title = env.ltr(kTitle);
  const auto options = textOptions(10.0F, asset::TextAlignment::left, asset::BidiAlignment::start);

  // A node with no entry: the error comes out of Ui's layout unchanged.
  {
    const std::vector<bridge::TextBinding> table{{kLabel, linesSource(env, title)},
                                                 {kParagraph, linesSource(env, body)}};
    auto measurer = bridge::TextMeasurer::create(table, options);
    const auto nodes = sceneNodes(); // nodes 3 and 4 have no entry
    if (!check(measurer.has_value(), "g: the measurer is created"))
      return;
    auto measured =
        ui::layout(nodes, {{300.0F, 400.0F}, ui::Direction::ltr, 1.0F, ui::SnapPolicy::none},
                   ui::MeasureView::bind(*measurer));
    check(hasCode(measured, AssetUiError::missing_text),
          "g: a node without an entry is missing_text");
    if (!measured)
      check(measured.error().detail().find("node 3") != std::string::npos,
            "g: the message names the node");
    check(measurer.has_value() && measurer->find(kLabel) != nullptr &&
              measurer->find(kNaturalButton) == nullptr,
          "g: find returns the entry or null");
    check(hasCode(measurer->layout(kNaturalButton, 10.0F), AssetUiError::missing_text),
          "g: layout of a missing node");
    check(hasCode(measurer->layoutInRect(kNaturalButton, {}, bridge::RectWidth::wrap),
                  AssetUiError::missing_text),
          "g: layoutInRect of a missing node");
  }
  // An unbound view is Ui's own error (the bridge is not involved).
  {
    const auto nodes = sceneNodes();
    const auto unbound =
        ui::layout(nodes, {{300.0F, 400.0F}, ui::Direction::ltr, 1.0F, ui::SnapPolicy::none}, {});
    check(!unbound && unbound.error().code() == make_error_code(ui::UiError::measure_not_bound),
          "g: an unbound view stays Ui's measure_not_bound");
  }
  // The table.
  {
    const std::vector<bridge::TextBinding> unsorted{{3, linesSource(env, title)},
                                                    {1, linesSource(env, body)}};
    check(hasCode(bridge::TextMeasurer::create(unsorted, options), AssetUiError::unsorted_table),
          "g: an unsorted table");
    const std::vector<bridge::TextBinding> twice{{2, linesSource(env, title)},
                                                 {2, linesSource(env, body)}};
    check(hasCode(bridge::TextMeasurer::create(twice, options), AssetUiError::unsorted_table),
          "g: a node named twice");
    bridge::TextSource bad_kind = linesSource(env, title);
    bad_kind.kind = invalidEnum<bridge::TextKind>(0);
    check(hasCode(bridge::TextMeasurer::create(std::vector<bridge::TextBinding>{{1, bad_kind}},
                                               options),
                  AssetUiError::invalid_source),
          "g: kind 0 is invalid_source");
    bad_kind.kind = invalidEnum<bridge::TextKind>(9);
    check(hasCode(bridge::TextMeasurer::create(std::vector<bridge::TextBinding>{{1, bad_kind}},
                                               options),
                  AssetUiError::invalid_source),
          "g: an unnamed kind is invalid_source");
    bridge::TextSource no_shape = linesSource(env, title);
    no_shape.shaped = nullptr;
    check(hasCode(bridge::TextMeasurer::create(std::vector<bridge::TextBinding>{{1, no_shape}},
                                               options),
                  AssetUiError::invalid_source),
          "g: a missing shaped result is invalid_source");
    no_shape = linesSource(env, title);
    no_shape.fonts = nullptr;
    check(hasCode(bridge::TextMeasurer::create(std::vector<bridge::TextBinding>{{1, no_shape}},
                                               options),
                  AssetUiError::invalid_source),
          "g: a missing font set is invalid_source");
    check(bridge::TextMeasurer::create({}, options).has_value(), "g: an empty table is valid");
    check(hasCode(bridge::layoutText(no_shape, options, 10.0F), AssetUiError::invalid_source),
          "g: layoutText checks the source too");
  }
  // Widths.
  {
    const std::vector<bridge::TextBinding> table{{1, linesSource(env, body)}};
    const auto measurer = bridge::TextMeasurer::create(table, options);
    check(hasCode((*measurer)({1, true, kNaN}), AssetUiError::invalid_width), "g: a NaN width");
    check(hasCode((*measurer)({1, true, -1.0F}), AssetUiError::invalid_width),
          "g: a negative width");
    check((*measurer)({1, true, 5.0F}).has_value(), "g: a finite width");
    check((*measurer)({1, true, std::numeric_limits<float>::infinity()}).has_value(),
          "g: an infinite constrained width is no limit");
    check((*measurer)({1, false, kNaN}).has_value(),
          "g: the width of an unconstrained request is not read");
    check(hasCode(bridge::fitWidth(kNaN), AssetUiError::invalid_width), "g: fitWidth NaN");
    check(bridge::fitWidth(0.0F).value_or(0.0F) == bridge::kFitSlackPx,
          "g: fitWidth(0) is the slack");
    check(bridge::fitWidth(kNoWrap).value_or(0.0F) == kNoWrap, "g: fitWidth keeps no wrap");
    check(bridge::fitWidth(100.0F).value_or(0.0F) == 100.0F + bridge::kFitSlackPx,
          "g: fitWidth adds the slack");
    const float huge = 3.0e9F;
    check(bridge::fitWidth(huge).value_or(0.0F) > huge,
          "g: fitWidth grows a huge width by one ulp");
    // Rectangles and modes.
    ui::NodeLayout placed{};
    placed.rect = {{0, 0}, {10, 10}};
    check(measurer->layoutInRect(1, placed, bridge::RectWidth::wrap).has_value(), "g: a rectangle");
    check(hasCode(measurer->layoutInRect(1, placed, invalidEnum<bridge::RectWidth>(0)),
                  AssetUiError::invalid_option),
          "g: RectWidth 0");
    check(hasCode(measurer->layoutInRect(1, placed, invalidEnum<bridge::RectWidth>(7)),
                  AssetUiError::invalid_option),
          "g: an unnamed RectWidth");
    placed.rect = {{kNaN, 0}, {10, 10}};
    check(hasCode(measurer->layoutInRect(1, placed, bridge::RectWidth::wrap),
                  AssetUiError::invalid_width),
          "g: a NaN rectangle");
    placed.rect = {{20, 0}, {10, 10}};
    check(hasCode(measurer->layoutInRect(1, placed, bridge::RectWidth::wrap),
                  AssetUiError::invalid_width),
          "g: a rectangle with max below min");
  }
  // Asset's errors pass through unchanged, with their own category.
  {
    const std::vector<bridge::TextBinding> table{{1, linesSource(env, body)}};
    auto bad = options;
    bad.em_pixels = 0.0F;
    const auto measurer = bridge::TextMeasurer::create(table, bad);
    const auto answer = (*measurer)({1, true, 100.0F});
    check(hasCode(answer, asset::TextShapeError::invalid_layout_options),
          "g: an invalid em is Asset's invalid_layout_options, unchanged");
    bad = options;
    bad.alignment = invalidEnum<asset::TextAlignment>(0);
    check(hasCode((*bridge::TextMeasurer::create(table, bad))({1, true, 100.0F}),
                  asset::TextShapeError::invalid_layout_options),
          "g: alignment 0 is Asset's invalid_layout_options");
    bad = options;
    bad.max_lines = 2;
    check(hasCode((*bridge::TextMeasurer::create(table, bad))({1, true, 40.0F}),
                  asset::TextShapeError::limit_exceeded),
          "g: more lines than max_lines is Asset's limit_exceeded");
    bad = options;
    bad.overflow = asset::OverflowPolicy::error;
    // A single 5 px cluster does not fit 3 px: with the error policy the layout fails.
    check(hasCode((*bridge::TextMeasurer::create(table, bad))({1, true, 3.0F}),
                  asset::TextShapeError::layout_overflow),
          "g: the overflow policy error is Asset's layout_overflow");
    // A bidirectional source without paragraphs for a non-empty text.
    const Text mixed = env.bidi({{"ab", 0}}, ui::Direction::ltr);
    bridge::TextSource no_paragraph = bidiSource(env, mixed);
    no_paragraph.paragraphs = {};
    check(hasCode(bridge::layoutText(no_paragraph, options, 10.0F),
                  asset::TextShapeError::invalid_run),
          "g: a bidi source without paragraphs is Asset's invalid_run");
  }
  // The messages exist and the category is named.
  for (const AssetUiError error :
       {AssetUiError::missing_text, AssetUiError::invalid_source, AssetUiError::unsorted_table,
        AssetUiError::invalid_width, AssetUiError::invalid_option})
    check(!make_error_code(error).message().empty() &&
              make_error_code(error).message() != "unknown asset-ui error",
          "g: every error has a message");
  check(std::string(bridge::asset_ui_error_category().name()) == "terreate.integration.asset_ui" &&
            make_error_code(static_cast<AssetUiError>(99)).message() == "unknown asset-ui error",
        "g: the category name and the unknown value");
  static_assert(std::is_error_code_enum_v<AssetUiError>);
  static_assert(AssetUiError::missing_text == static_cast<AssetUiError>(1) &&
                AssetUiError::invalid_option == static_cast<AssetUiError>(5));
}

// The measurer is a cheap, non-owning value: binding it is Ui's rule (a non-const lvalue).
void testBinding() {
  static_assert(std::is_trivially_destructible_v<bridge::TextSource>);
  static_assert(std::is_copy_constructible_v<bridge::TextMeasurer>);
  static_assert(std::is_invocable_r_v<terreate::Result<ui::Size2>, const bridge::TextMeasurer &,
                                      const ui::MeasureRequest &>);
  Env env;
  const Text title = env.ltr("a b");
  const std::vector<bridge::TextBinding> table{{0, linesSource(env, title)}};
  auto measurer = bridge::TextMeasurer::create(
      table, textOptions(10.0F, asset::TextAlignment::left, asset::BidiAlignment::start));
  const auto view = ui::MeasureView::bind(*measurer);
  check(static_cast<bool>(view), "the view is bound");
  const auto answer = view.measure({0, false, 0.0F});
  check(answer.has_value() && answer->width == 15.0F && answer->height == 10.0F,
        "a b: 3 characters of 5 px, one line of 10 px");
  // An empty text has no lines: size 0 x 0.
  const Text empty = env.ltr("");
  const std::vector<bridge::TextBinding> empty_table{{0, linesSource(env, empty)}};
  const auto empty_measurer = bridge::TextMeasurer::create(
      empty_table, textOptions(10.0F, asset::TextAlignment::left, asset::BidiAlignment::start));
  const auto zero = (*empty_measurer)({0, true, 50.0F});
  check(zero.has_value() && zero->width == 0.0F && zero->height == 0.0F, "an empty text is 0 x 0");
  // A text that does not fit its box at all (a single wide cluster) overflows rather than fails.
  const auto tiny = (*measurer)({0, true, 2.0F});
  check(tiny.has_value() && tiny->width == 5.0F && tiny->height == 30.0F,
        "a narrow width: one cluster per line, each wider than the width (policy allow)");
}

// (h) The golden hash of the whole chain: the Ui results, the sizes and the lines of every text.
std::uint64_t hashRun(const SceneRun &run) {
  std::uint64_t hash = ui_test::hashResults(run.results);
  for (const bridge::TextBlock &block : run.blocks) {
    ui_test::hashFloat(hash, block.width_px);
    ui_test::hashFloat(hash, block.height_px);
    ui_test::hashFloat(hash, block.origin.x);
    ui_test::hashFloat(hash, block.origin.y);
    const std::uint32_t count = static_cast<std::uint32_t>(lineCount(block));
    ui_test::hashBytes(hash, &count, sizeof count);
    if (block.kind == bridge::TextKind::lines) {
      for (const asset::TextLine &line : block.lines.lines) {
        ui_test::hashBytes(hash, &line.glyph_begin, sizeof line.glyph_begin);
        ui_test::hashBytes(hash, &line.glyph_end, sizeof line.glyph_end);
        ui_test::hashFloat(hash, line.width_px);
        ui_test::hashFloat(hash, line.x_offset_px);
        ui_test::hashFloat(hash, line.baseline_y_px);
      }
    } else {
      for (const asset::BidiLine &line : block.bidi.lines) {
        ui_test::hashFloat(hash, line.width_px);
        ui_test::hashFloat(hash, line.x_offset_px);
        ui_test::hashFloat(hash, line.baseline_y_px);
        for (const asset::LineSegment &segment : line.segments) {
          ui_test::hashBytes(hash, &segment.run, sizeof segment.run);
          ui_test::hashBytes(hash, &segment.glyph_begin, sizeof segment.glyph_begin);
          ui_test::hashBytes(hash, &segment.glyph_end, sizeof segment.glyph_end);
          ui_test::hashFloat(hash, segment.x_px);
        }
      }
    }
  }
  return hash;
}

void testGolden() {
  Env env;
  const Text title = env.ltr(kTitle);
  const Text body = env.ltr(kBody);
  const Text button = env.ltr(kButton);
  const Text wide = env.ltr(kWide);
  const std::vector<bridge::TextBinding> ltr_table{{kLabel, linesSource(env, title)},
                                                   {kParagraph, linesSource(env, body)},
                                                   {kNaturalButton, linesSource(env, button)},
                                                   {kClampedButton, linesSource(env, wide)}};
  const Text rtl_title = env.bidi({{S(u8"אבג דהו"), 1}}, ui::Direction::rtl);
  const Text rtl_body = env.bidi({{S(u8"אבג דהו זחט יכל מנס עפצ קרש תאב גדה "), 1},
                                  {"ok go", 2},
                                  {S(u8" וזח טיכ למנ סעפ צקר שתא בגד הוז חטי כלמ"), 1}},
                                 ui::Direction::rtl);
  const Text rtl_button = env.bidi({{S(u8"אב"), 1}}, ui::Direction::rtl);
  const Text rtl_wide = env.bidi({{S(u8"אבג דהו"), 1}}, ui::Direction::rtl);
  const std::vector<bridge::TextBinding> rtl_table{{kLabel, bidiSource(env, rtl_title)},
                                                   {kParagraph, bidiSource(env, rtl_body)},
                                                   {kNaturalButton, bidiSource(env, rtl_button)},
                                                   {kClampedButton, bidiSource(env, rtl_wide)}};
  const auto run_a =
      runScene(ltr_table, 10.0F, {{190.0F, 400.0F}, ui::Direction::ltr, 1.0F, ui::SnapPolicy::none},
               "golden a", asset::TextAlignment::center);
  // Worked out by hand: the column is 174 px wide (190 - 2 * 8). The 71 characters of 5 px wrap at
  // the spaces into "the quick brown fox jumps over the " (170 px, the space hangs), "lazy dog and
  // keeps running far " (150 px; the space hangs) and "away": three lines of 10 px; the label is 10
  // px high, the natural button "OK" 10 x 10 at the start side, the clamped "Cancel" (30 px) is 70
  // wide.
  if (check(run_a.results.size() == 5 && run_a.blocks.size() == 4, "golden a: the scene ran")) {
    ui_test::checkRect("golden a: label", run_a.results[kLabel].rect, ui_test::rect(8, 8, 182, 18));
    ui_test::checkRect("golden a: paragraph", run_a.results[kParagraph].rect,
                       ui_test::rect(8, 22, 182, 52));
    ui_test::checkRect("golden a: natural button", run_a.results[kNaturalButton].rect,
                       ui_test::rect(8, 56, 18, 66));
    ui_test::checkRect("golden a: clamped button", run_a.results[kClampedButton].rect,
                       ui_test::rect(8, 70, 78, 80));
    check(lineCount(run_a.blocks[1]) == 3 && run_a.blocks[1].width_px == 170.0F &&
              run_a.blocks[1].lines.lines[0].width_px == 170.0F &&
              run_a.blocks[1].lines.lines[1].width_px == 150.0F &&
              run_a.blocks[1].lines.lines[2].width_px == 20.0F,
          "golden a: the paragraph is three lines of 170, 150 and 20 px");
    // Centred in the width plus the fit slack: (174 + 1/64 - 40) / 2.
    check(run_a.blocks[0].lines.lines[0].x_offset_px ==
              (174.0F + bridge::kFitSlackPx - 40.0F) / 2.0F,
          "golden a: the centred label is offset inside its 174 px rectangle");
  }
  const auto a = hashRun(run_a);
  const auto b = hashRun(
      runScene(ltr_table, 15.0F,
               {{233.0F, 400.0F}, ui::Direction::ltr, 1.5F, ui::SnapPolicy::edges}, "golden b"));
  const auto c = hashRun(
      runScene(rtl_table, 20.0F,
               {{257.0F, 400.0F}, ui::Direction::rtl, 2.0F, ui::SnapPolicy::edges}, "golden c"));
  const auto d = hashRun(
      runScene(rtl_table, 15.0F, {{199.0F, 400.0F}, ui::Direction::rtl, 1.5F, ui::SnapPolicy::none},
               "golden d", asset::TextAlignment::left, asset::BidiAlignment::end));
  constexpr std::uint64_t golden_ltr_1 = 0xf35ccb69ebfec1eeULL;
  constexpr std::uint64_t golden_ltr_15_edges = 0x242de30fbae0f449ULL;
  constexpr std::uint64_t golden_rtl_2_edges = 0x1654ab19eb9496b5ULL;
  constexpr std::uint64_t golden_rtl_15_end = 0x0bf8d16aa4d7b659ULL;
  check(a == golden_ltr_1, "golden hash, ltr scale 1");
  check(b == golden_ltr_15_edges, "golden hash, ltr scale 1.5 snapped");
  check(c == golden_rtl_2_edges, "golden hash, rtl scale 2 snapped");
  check(d == golden_rtl_15_end, "golden hash, rtl scale 1.5, end alignment");
  // Run twice: deterministic.
  check(hashRun(runScene(ltr_table, 15.0F,
                         {{233.0F, 400.0F}, ui::Direction::ltr, 1.5F, ui::SnapPolicy::edges},
                         "golden again")) == b,
        "the same inputs give the same results");
}

// Exact equality of two layouts of the same text: every field of every line, bit for bit.
bool exactSame(const bridge::TextBlock &a, const bridge::TextBlock &b) {
  if (a.kind != b.kind || a.width_px != b.width_px || a.height_px != b.height_px)
    return false;
  if (a.kind == bridge::TextKind::bidi)
    return a.bidi == b.bidi;
  if (a.lines.lines.size() != b.lines.lines.size())
    return false;
  for (std::size_t i = 0; i < a.lines.lines.size(); ++i) {
    const asset::TextLine &x = a.lines.lines[i];
    const asset::TextLine &y = b.lines.lines[i];
    if (x.glyph_begin != y.glyph_begin || x.glyph_end != y.glyph_end ||
        x.text_begin != y.text_begin || x.text_end != y.text_end || x.width_px != y.width_px ||
        x.x_offset_px != y.x_offset_px || x.baseline_y_px != y.baseline_y_px)
      return false;
  }
  return true;
}

// The drawn layout is EXACTLY the measured one (heights, widths and line breaks), with and without
// snapping, at several scales, in ltr and rtl roots, for wrapped and natural nodes, over many
// random root widths. `layoutMeasured` breaks at the width of the last request; the NEGATIVE
// CONTROL is the older `layoutInRect(wrap)`, which re-wraps at the rectangle width and, under
// snapping, differs.
void testExactMeasured() {
  Env env;
  const Text title = env.ltr(kTitle);
  const Text body = env.ltr(kBody);
  const Text button = env.ltr(kButton);
  const Text wide = env.ltr(kWide);
  const std::vector<bridge::TextBinding> ltr_table{{kLabel, linesSource(env, title)},
                                                   {kParagraph, linesSource(env, body)},
                                                   {kNaturalButton, linesSource(env, button)},
                                                   {kClampedButton, linesSource(env, wide)}};
  const Text rtl_title = env.bidi({{S(u8"אבג דהו"), 1}}, ui::Direction::rtl);
  const Text rtl_body = env.bidi({{S(u8"אבג דהו זחט יכל מנס עפצ קרש תאב גדה "), 1},
                                  {"ok go", 2},
                                  {S(u8" וזח טיכ למנ סעפ צקר שתא בגד הוז חטי כלמ"), 1}},
                                 ui::Direction::rtl);
  const Text rtl_button = env.bidi({{S(u8"אב"), 1}}, ui::Direction::rtl);
  const Text rtl_wide = env.bidi({{S(u8"אבג דהו"), 1}}, ui::Direction::rtl);
  const std::vector<bridge::TextBinding> rtl_table{{kLabel, bidiSource(env, rtl_title)},
                                                   {kParagraph, bidiSource(env, rtl_body)},
                                                   {kNaturalButton, bidiSource(env, rtl_button)},
                                                   {kClampedButton, bidiSource(env, rtl_wide)}};
  struct Lcg {
    std::uint64_t state;
    std::uint32_t next() {
      state = (state * 6364136223846793005ULL) + 1442695040888963407ULL;
      return static_cast<std::uint32_t>(state >> 33U);
    }
  } rng{0x590ULL};
  std::size_t cases = 0;
  std::size_t old_mode_differs = 0;
  std::size_t old_mode_differs_snapped = 0;
  std::size_t old_mode_differs_unsnapped = 0;
  for (const float scale : {1.0F, 1.25F, 1.5F, 2.0F, 3.0F}) {
    for (const bool rtl : {false, true}) {
      for (const auto snap : {ui::SnapPolicy::none, ui::SnapPolicy::edges}) {
        const auto &table = rtl ? rtl_table : ltr_table;
        const auto measurer = bridge::TextMeasurer::create(
            table,
            textOptions(10.0F * scale, asset::TextAlignment::center, asset::BidiAlignment::start));
        if (!check(measurer.has_value(), "exact: the measurer is created"))
          return;
        for (int round = 0; round < 40; ++round) {
          // A random root width, whole or fractional pixels, 70 to 700.
          const float width = 70.0F + (static_cast<float>(rng.next() % 6300U) / 10.0F);
          const ui::LayoutOptions options{
              {width, 900.0F}, rtl ? ui::Direction::rtl : ui::Direction::ltr, scale, snap};
          std::vector<bridge::MeasureRecord> records(5);
          bridge::RecordingMeasurer recorder(*measurer, records);
          const auto nodes = sceneNodes();
          const auto laid = ui::layout(nodes, options, ui::MeasureView::bind(recorder));
          if (!check(laid.has_value(), "exact: the layout succeeds"))
            continue;
          for (std::uint32_t node = kLabel; node <= kClampedButton; ++node) {
            ++cases;
            const ui::NodeLayout &placed = (*laid)[node];
            const std::string tag =
                std::string(rtl ? "rtl" : "ltr") + " scale " + std::to_string(scale) +
                (snap == ui::SnapPolicy::edges ? " snapped" : " exact") + " width " +
                std::to_string(width) + " node " + std::to_string(node);
            const bridge::MeasureRecord &record = records[node];
            const auto measured = measurer->layout(
                node, record.width_constrained ? record.available_width_px : kNoWrap);
            const auto drawn = measurer->layoutMeasured(node, placed, record);
            if (!check(measured.has_value() && drawn.has_value(), tag + ": both layouts exist"))
              continue;
            check(exactSame(*measured, *drawn), tag + ": drawn layout == measured layout, exactly");
            check(drawn->height_px == placed.content_size.height &&
                      drawn->width_px == placed.content_size.width,
                  tag + ": the drawn size is exactly the last answer of the callback");
            // Ink stays in the rectangle for a constrained node (the measured width is floored).
            if (record.width_constrained)
              check(record.available_width_px <= placed.rect.max.x - placed.rect.min.x,
                    tag + ": the measured width never exceeds the rectangle");
            // The negative control: the old mode.
            const auto old_mode = measurer->layoutInRect(node, placed, modeOf(node));
            if (old_mode && !exactSame(*measured, *old_mode)) {
              ++old_mode_differs;
              if (snap == ui::SnapPolicy::edges)
                ++old_mode_differs_snapped;
              else
                ++old_mode_differs_unsnapped;
            }
          }
        }
      }
    }
  }
  check(cases >= 2000, "exact: hundreds of cases ran: " + std::to_string(cases));
  std::printf(
      "integration.asset_ui: info: layoutInRect(wrap/natural) differs from the measured layout "
      "in %zu of %zu cases (%zu snapped, %zu unsnapped); layoutMeasured in none\n",
      old_mode_differs, cases, old_mode_differs_snapped, old_mode_differs_unsnapped);
  check(old_mode_differs_snapped > 0,
        "exact: negative control: re-wrapping at the snapped rectangle width differs in some case");
  // Errors of the new API.
  const auto measurer = bridge::TextMeasurer::create(
      ltr_table, textOptions(10.0F, asset::TextAlignment::left, asset::BidiAlignment::start));
  ui::NodeLayout placed{};
  placed.rect = {{0, 0}, {10, 10}};
  check(hasCode(measurer->layoutMeasured(kLabel, placed, {false, false, 0.0F}),
                AssetUiError::missing_record),
        "exact: layoutMeasured of a node that was not measured");
  std::vector<bridge::MeasureRecord> small(1);
  bridge::RecordingMeasurer recorder(*measurer, small);
  check(hasCode(recorder({kParagraph, true, 50.0F}), AssetUiError::missing_record),
        "exact: a node outside the record table");
  check(recorder({0, true, 50.0F}).has_value() == false, "exact: node 0 has no text here");
  check(!small[0].measured, "exact: a failed measure is not recorded");
}

} // namespace

int main() {
  ui_test::test_name = "integration.asset_ui";
  testAgainstDirectLayout();
  testNaturalWidthContract();
  testLtrScene();
  testSnapping();
  testRtlScene();
  testErrors();
  testBinding();
  testGolden();
  testExactMeasured();
  return ui_test::finish("asset_ui");
}
