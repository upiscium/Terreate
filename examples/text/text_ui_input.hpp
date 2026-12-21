// `--ui` input (#618): the live half of `terreate_example_text --ui`, for the 0.3.0 check on real
// hardware. No window and no Vulkan in this file, so a CTest can feed it hand-made Platform events
// (tests/test_example_text_ui_input.cpp):
//
//   Platform events --(Platform-Ui Integration: toUiInput)--> Ui input --(processEvent)-->
//   interaction events --> one line of standard output each
//
// The scene is three focusable buttons (Tab moves between them) and a scroll container with ten
// items (the wheel scrolls it; a bar to its right shows the position). Colours show the state: a
// focused button is yellow, a hovered one blue, a pressed one red; an item is drawn only when it is
// whole inside the container (there is no per-row clip in the glyph renderer). Library code is
// untouched: everything here is the application's side of the contract.
#ifndef TERREATE_EXAMPLES_TEXT_TEXT_UI_INPUT_HPP
#define TERREATE_EXAMPLES_TEXT_TEXT_UI_INPUT_HPP

#include <terreate/asset/text_layout.hpp>
#include <terreate/core/result.hpp>
#include <terreate/integration/asset_graphics/shaped_placement.hpp>
#include <terreate/integration/platform_ui/convert.hpp>
#include <terreate/platform/events.hpp>
#include <terreate/platform/runtime.hpp>
#include <terreate/ui/interaction.hpp>
#include <terreate/ui/layout.hpp>
#include <terreate/ui/node.hpp>

#include "text_content.hpp"
#include "text_ui.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace text_example {
namespace pu = terreate::integration::platform_ui;
namespace plat = terreate::platform;

// Node indices of the interactive UI.
inline constexpr std::uint32_t input_root = 0;
inline constexpr std::uint32_t input_button_first = 1;
inline constexpr std::uint32_t input_button_count = 3;
inline constexpr std::uint32_t input_scroll = 4;
inline constexpr std::uint32_t input_item_first = 5;
inline constexpr std::uint32_t input_item_count = 10;
inline constexpr std::uint32_t input_node_count = input_item_first + input_item_count;

/// The size of an item and of the viewport, in pixels (scale 1): the content is 10 * 40 = 400 high,
/// the viewport 200, so the largest offset is 200.
inline constexpr float input_item_height = 40.0F;
inline constexpr float input_viewport_height = 200.0F;
/// What one line of the wheel is worth: one item.
inline constexpr float input_lines_to_pixels = 40.0F;

[[nodiscard]] inline auto interactionKindName(ui::InteractionEventKind kind) -> const char * {
  using Kind = ui::InteractionEventKind;
  switch (kind) {
  case Kind::hover_enter:
    return "hover_enter";
  case Kind::hover_leave:
    return "hover_leave";
  case Kind::pointer_down:
    return "pointer_down";
  case Kind::pointer_up:
    return "pointer_up";
  case Kind::click:
    return "click";
  case Kind::pointer_moved:
    return "pointer_moved";
  case Kind::capture_began:
    return "capture_began";
  case Kind::capture_ended:
    return "capture_ended";
  case Kind::focus_gained:
    return "focus_gained";
  case Kind::focus_lost:
    return "focus_lost";
  case Kind::key_forwarded:
    return "key_forwarded";
  case Kind::text_forwarded:
    return "text_forwarded";
  case Kind::cancelled:
    return "cancelled";
  case Kind::scroll_changed:
    return "scroll_changed";
  case Kind::drag_started:
    return "drag_started";
  case Kind::drag_ended:
    return "drag_ended";
  }
  return "unknown";
}

[[nodiscard]] inline auto focusReasonName(ui::FocusReason reason) -> const char * {
  switch (reason) {
  case ui::FocusReason::pointer:
    return "pointer";
  case ui::FocusReason::navigation_next:
    return "next";
  case ui::FocusReason::navigation_previous:
    return "previous";
  case ui::FocusReason::programmatic:
    return "programmatic";
  case ui::FocusReason::invalidated:
    return "invalidated";
  }
  return "unknown";
}

[[nodiscard]] inline auto buttonName(const ui::Button &button) -> std::string {
  switch (button.kind) {
  case ui::PointerButton::primary:
    return "primary";
  case ui::PointerButton::secondary:
    return "secondary";
  case ui::PointerButton::tertiary:
    return "tertiary";
  case ui::PointerButton::other:
    return std::format("other{}", static_cast<unsigned>(button.index));
  }
  return "unknown";
}

/// One interaction event as a line: `example.text: ui <kind> node=<index> ...`.
[[nodiscard]] inline auto interactionLine(const ui::InteractionEvent &event) -> std::string {
  using Kind = ui::InteractionEventKind;
  std::string line =
      std::format("example.text: ui {} node={}", interactionKindName(event.kind), event.node);
  switch (event.kind) {
  case Kind::pointer_down:
  case Kind::pointer_up:
  case Kind::click:
    line += std::format(" button={} at=[{},{}]", buttonName(event.button), event.position.x,
                        event.position.y);
    break;
  case Kind::focus_gained:
  case Kind::focus_lost:
    line += std::format(" reason={}", focusReasonName(event.focus_reason));
    break;
  case Kind::scroll_changed:
    line += std::format(" offset=[{},{}] delta=[{},{}]", event.scroll_offset.x,
                        event.scroll_offset.y, event.scroll_delta.x, event.scroll_delta.y);
    break;
  case Kind::text_forwarded:
    line += std::format(" code_point=U+{:04X}", static_cast<std::uint32_t>(event.code_point));
    break;
  default:
    break;
  }
  return line;
}

/// A code point as UTF-8; empty for a surrogate or a value above U+10FFFF.
[[nodiscard]] inline auto utf8(char32_t code_point) -> std::string {
  const auto value = static_cast<std::uint32_t>(code_point);
  std::string out;
  if (value >= 0xD800U && value <= 0xDFFFU)
    return out;
  const auto put = [&out](std::uint32_t byte) { out.push_back(static_cast<char>(byte)); };
  if (value < 0x80U) {
    put(value);
  } else if (value < 0x800U) {
    put(0xC0U | (value >> 6U));
    put(0x80U | (value & 0x3FU));
  } else if (value < 0x10000U) {
    put(0xE0U | (value >> 12U));
    put(0x80U | ((value >> 6U) & 0x3FU));
    put(0x80U | (value & 0x3FU));
  } else if (value <= 0x10FFFFU) {
    put(0xF0U | (value >> 18U));
    put(0x80U | ((value >> 12U) & 0x3FU));
    put(0x80U | ((value >> 6U) & 0x3FU));
    put(0x80U | (value & 0x3FU));
  }
  return out;
}

/// The line of a committed character: `example.text: ui text "あ"`.
[[nodiscard]] inline auto textLine(char32_t code_point) -> std::string {
  const std::string text = utf8(code_point);
  if (text.empty())
    return std::format("example.text: ui text invalid U+{:04X}",
                       static_cast<std::uint32_t>(code_point));
  return std::format("example.text: ui text \"{}\"", text);
}

/// The startup line: `example.text: ui text_input committed=yes preedit=no ...`.
[[nodiscard]] inline auto textInputLine(const plat::TextInputCapabilities &capabilities)
    -> std::string {
  const auto yes_no = [](bool value) { return value ? "yes" : "no"; };
  return std::format("example.text: ui text_input committed={} preedit={} "
                     "candidate_window_position={}",
                     yes_no(capabilities.committed_text), yes_no(capabilities.preedit),
                     yes_no(capabilities.candidate_window_position));
}

/// The interactive UI: the tree, the application-owned interaction state and scroll offsets, and
/// the conversion of Platform events to lines.
class UiInput {
public:
  /// `metrics` relates window and framebuffer sizes (see `SurfaceMetrics`); the UI is laid out for
  /// `ui_width_px` x `ui_height_px` pixels.
  [[nodiscard]] static auto create(const pu::SurfaceMetrics &metrics) -> terreate::Result<UiInput> {
    UiInput input;
    input.metrics_ = metrics;
    if (auto valid = pu::validate(metrics); !valid)
      return std::unexpected(valid.error());
    input.buildTree();
    input.offsets_.assign(input_node_count, ui::ScrollOffset{0.0F, 0.0F});
    for (std::uint32_t node = 0; node < input_node_count; ++node) {
      std::string label;
      if (node >= input_button_first && node < input_button_first + input_button_count)
        label = std::string("button ") + static_cast<char>('a' + (node - input_button_first));
      else if (node >= input_item_first)
        label = std::string(node - input_item_first + 1U, 'a'); // item k has k + 1 shapes
      auto shaped = uiShape(label);
      if (!shaped)
        return std::unexpected(shaped.error());
      input.texts_.push_back(std::move(*shaped));
    }
    if (auto laid = input.relayout(); !laid)
      return std::unexpected(laid.error());
    return input;
  }

  /// Feeds Platform events in order and returns the lines they produce. A character gives its
  /// `text` line first, then the lines of the interaction events its conversion caused. An event
  /// that cannot be converted or processed gives an `ui error` line and is skipped.
  [[nodiscard]] auto handle(std::span<const plat::WindowEvent> events) -> std::vector<std::string> {
    std::vector<std::string> lines;
    for (const plat::WindowEvent &event : events) {
      static_cast<void>(pu::updateMetrics(metrics_, event.data));
      if (const auto *character = std::get_if<plat::CharacterInput>(&event.data))
        lines.push_back(textLine(character->codepoint));
      const auto input = pu::toUiInput(metrics_, event.data);
      if (!input) {
        lines.push_back("example.text: ui error convert: " + input.error().code().message());
        continue;
      }
      if (!input->has_value())
        continue;
      std::vector<ui::InteractionEvent> out;
      const ui::InteractionView view{nodes_, layout_, flags_, offsets_};
      if (auto done = ui::processEvent(state_, view, options(), **input, out); !done) {
        lines.push_back("example.text: ui error process: " + done.error().code().message());
        continue;
      }
      applyScroll(out);
      for (const ui::InteractionEvent &made : out)
        lines.push_back(interactionLine(made));
      if (!out.empty())
        changed_ = true;
    }
    return lines;
  }

  /// Whether the picture changed since the last `takeChanged` (the caller then rebuilds the scene).
  [[nodiscard]] auto takeChanged() noexcept -> bool { return std::exchange(changed_, false); }

  [[nodiscard]] auto state() const noexcept -> const ui::InteractionState & { return state_; }
  [[nodiscard]] auto layout() const noexcept -> std::span<const ui::NodeLayout> { return layout_; }
  [[nodiscard]] auto scrollOffset() const noexcept -> ui::ScrollOffset {
    return offsets_[input_scroll];
  }

  /// The scene of the current state: the labels of the buttons, the items that lie whole inside the
  /// container, and the position bar.
  [[nodiscard]] auto content() const -> terreate::Result<SceneContent> {
    auto base = handBuiltContent();
    if (!base)
      return std::unexpected(base.error());
    SceneContent scene = std::move(*base);
    scene.source = "hand-built shapes; live input through the Platform-Ui Integration";
    scene.rows.clear();
    scene.blank.push_back(uiSpaceKey());
    constexpr std::array<std::uint8_t, 4> normal{225, 225, 225, 255};
    constexpr std::array<std::uint8_t, 4> hovered{190, 235, 255, 255};
    constexpr std::array<std::uint8_t, 4> pressed{255, 140, 140, 255};
    constexpr std::array<std::uint8_t, 4> focused{255, 235, 80, 255};
    constexpr std::array<std::uint8_t, 4> item_color{150, 220, 150, 255};
    for (std::uint32_t node = input_button_first; node < input_button_first + input_button_count;
         ++node) {
      auto color = normal;
      if (node == state_.hovered)
        color = hovered;
      if (node == state_.focused)
        color = focused;
      if (node == state_.pressed)
        color = pressed;
      if (auto added = addRow(scene, node, color, 8.0F, 8.0F); !added)
        return std::unexpected(added.error());
    }
    const ui::Rect viewport = layout_[input_scroll].rect;
    for (std::uint32_t node = input_item_first; node < input_node_count; ++node) {
      const ui::Rect &rect = layout_[node].rect;
      if (rect.min.y < viewport.min.y || rect.max.y > viewport.max.y)
        continue;
      if (auto added = addRow(scene, node, item_color, 8.0F, 8.0F); !added)
        return std::unexpected(added.error());
    }
    // The position bar: one shape to the right of the container, from its top (offset 0) to its
    // bottom (the largest offset).
    const ui::ScrollInfo &info = layout_[input_scroll].scroll;
    const float fraction = info.max_offset.y > 0.0F ? info.offset_px.y / info.max_offset.y : 0.0F;
    auto bar = uiShape("b");
    if (!bar)
      return std::unexpected(bar.error());
    const float bar_y = viewport.min.y + fraction * (viewport.max.y - viewport.min.y - ui_em_px);
    if (auto added = addText(scene, *bar, viewport.max.x + 12.0F, bar_y, {255, 170, 255, 255});
        !added)
      return std::unexpected(added.error());
    return scene;
  }

private:
  UiInput() = default;

  static constexpr ui::InteractionOptions options() noexcept {
    return {ui::CapturePolicy::automatic_while_pressed, ui::FocusOnPress::primary_press,
            ui::TabWrap::wrap, input_lines_to_pixels, 4.0F};
  }

  void buildTree() {
    const auto absolute = [](std::uint32_t parent, float x, float y, float w, float h) {
      return ui::makeAbsolute(parent, ui::HorizontalMode::physical, {x, y}, {w, h});
    };
    nodes_.push_back(ui::makeAnchored(ui::no_parent, ui::HorizontalMode::physical, {{0, 0}, {1, 1}},
                                      {0, 0, 0, 0}));
    for (std::uint32_t i = 0; i < input_button_count; ++i)
      nodes_.push_back(
          absolute(input_root, 20.0F + 160.0F * static_cast<float>(i), 20.0F, 140.0F, 40.0F));
    nodes_.push_back(
        ui::makeScrollContainer(absolute(input_root, 20.0F, 100.0F, 400.0F, input_viewport_height),
                                ui::ScrollAxes::vertical));
    for (std::uint32_t i = 0; i < input_item_count; ++i)
      nodes_.push_back(
          absolute(input_scroll, 0.0F, input_item_height * static_cast<float>(i), 400.0F, 36.0F));
    flags_.assign(input_node_count, ui::inert_node);
    for (std::uint32_t i = 0; i < input_button_count; ++i)
      flags_[input_button_first + i] = ui::focusable_node;
    flags_[input_scroll] = ui::pointer_node;
  }

  [[nodiscard]] auto relayout() -> terreate::Result<void> {
    const ui::LayoutOptions layout_options{
        {ui_width_px, ui_height_px}, ui::Direction::ltr, 1.0F, ui::SnapPolicy::edges};
    auto laid = ui::layout(nodes_, layout_options, offsets_, ui::MeasureView{});
    if (!laid)
      return std::unexpected(laid.error());
    layout_ = std::move(*laid);
    return {};
  }

  /// Stores the offsets that `scroll_changed` events report, lays out again and lets Ui bring the
  /// state in line (a node may have moved under the pointer); the events that causes are appended.
  void applyScroll(std::vector<ui::InteractionEvent> &out) {
    bool scrolled = false;
    for (const ui::InteractionEvent &made : out) {
      if (made.kind != ui::InteractionEventKind::scroll_changed)
        continue;
      offsets_[made.node] = ui::ScrollOffset{made.scroll_offset.x, made.scroll_offset.y};
      scrolled = true;
    }
    if (!scrolled || !relayout())
      return;
    const ui::InteractionView view{nodes_, layout_, flags_, offsets_};
    static_cast<void>(ui::revalidate(state_, view, out));
  }

  [[nodiscard]] static auto addText(SceneContent &scene, const UiText &text, float x, float y,
                                    std::array<std::uint8_t, 4> color) -> terreate::Result<void> {
    const asset::FontSet fonts = uiFontSet();
    const asset::LayoutOptions layout_options(ui_width_px, asset::TextAlignment::left, ui_em_px,
                                              asset::LineHeight::fromFonts(),
                                              asset::OverflowPolicy::allow, 64);
    const auto lines = asset::layoutLines(text.shaped, text.breaks, fonts, layout_options,
                                          asset::defaultShapeLimits());
    if (!lines)
      return std::unexpected(lines.error());
    std::vector<ag::GlyphPlacement> placements;
    const ag::PlaceLayoutOptions place(ag::LayoutOrigin{x, y}, color, ag::PenRounding::none);
    if (auto done = ag::placeLayout(text.shaped, *lines, fonts, place, placements); !done)
      return std::unexpected(done.error());
    TextRow row;
    row.atlas = AtlasSlot::field;
    row.em_pixels = ui_em_px;
    row.x = x;
    row.y = y;
    row.color = color;
    row.placed = std::move(placements);
    scene.rows.push_back(std::move(row));
    return {};
  }

  [[nodiscard]] auto addRow(SceneContent &scene, std::uint32_t node,
                            std::array<std::uint8_t, 4> color, float pad_x, float pad_y) const
      -> terreate::Result<void> {
    const ui::Rect &rect = layout_[node].rect;
    return addText(scene, texts_[node], rect.min.x + pad_x, rect.min.y + pad_y, color);
  }

  pu::SurfaceMetrics metrics_{};
  std::vector<ui::Node> nodes_{};
  std::vector<ui::NodeInteraction> flags_{};
  std::vector<ui::ScrollOffset> offsets_{};
  std::vector<ui::NodeLayout> layout_{};
  std::vector<UiText> texts_{};
  ui::InteractionState state_{};
  bool changed_ = true;
};

} // namespace text_example

#endif // TERREATE_EXAMPLES_TEXT_TEXT_UI_INPUT_HPP
