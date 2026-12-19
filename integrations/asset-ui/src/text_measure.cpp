#include <terreate/integration/asset_ui/text_measure.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>

namespace terreate::integration::asset_ui {
namespace {

[[nodiscard]] auto fail(AssetUiError code, const char *operation, std::string detail)
    -> std::unexpected<Error> {
  return std::unexpected(Error{make_error_code(code), operation, std::move(detail)});
}

[[nodiscard]] auto checkSource(const TextSource &source) -> terreate::Result<void> {
  if (source.kind != TextKind::lines && source.kind != TextKind::bidi)
    return fail(AssetUiError::invalid_source, "asset_ui::TextSource",
                "the kind is not a named TextKind");
  if (source.shaped == nullptr || source.fonts == nullptr)
    return fail(AssetUiError::invalid_source, "asset_ui::TextSource",
                "the shaped result and the font set are required");
  return {};
}

} // namespace

auto fitWidth(float width_px) -> terreate::Result<float> {
  if (std::isnan(width_px) || width_px < 0.0F)
    return fail(AssetUiError::invalid_width, "asset_ui::fitWidth", "the width is NaN or negative");
  if (std::isinf(width_px))
    return asset::kNoWrap;
  const float inf = std::numeric_limits<float>::infinity();
  return std::max(width_px + kFitSlackPx, std::nextafter(width_px, inf));
}

auto layoutText(const TextSource &source, const TextOptions &options, float max_width_px)
    -> terreate::Result<TextBlock> {
  if (auto checked = checkSource(source); !checked)
    return std::unexpected(std::move(checked.error()));
  const auto width = fitWidth(max_width_px);
  if (!width)
    return std::unexpected(width.error());

  TextBlock block{};
  block.kind = source.kind;
  block.origin = {0.0F, 0.0F};
  block.shaped = source.shaped;
  block.fonts = source.fonts;
  if (source.kind == TextKind::lines) {
    const asset::LayoutOptions asset_options(*width, options.alignment, options.em_pixels,
                                             options.line_height, options.overflow,
                                             options.max_lines);
    auto laid = asset::layoutLines(*source.shaped, source.breaks, *source.fonts, asset_options,
                                   options.limits);
    if (!laid)
      return std::unexpected(std::move(laid.error()));
    block.lines = std::move(*laid);
    block.width_px = block.lines.width_px;
    block.height_px = block.lines.height_px;
  } else {
    const asset::BidiLayoutOptions asset_options(*width, options.bidi_alignment, options.em_pixels,
                                                 options.line_height, options.overflow,
                                                 options.max_lines);
    auto laid = asset::layoutBidiLines(*source.shaped, source.text, source.utf8, source.paragraphs,
                                       source.breaks, *source.fonts, asset_options, options.limits);
    if (!laid)
      return std::unexpected(std::move(laid.error()));
    block.bidi = std::move(*laid);
    block.width_px = block.bidi.width_px;
    block.height_px = block.bidi.height_px;
  }
  return block;
}

auto TextMeasurer::create(std::span<const TextBinding> table, const TextOptions &options)
    -> terreate::Result<TextMeasurer> {
  for (std::size_t i = 0; i < table.size(); ++i) {
    if (i > 0 && table[i - 1].node >= table[i].node)
      return fail(AssetUiError::unsorted_table, "asset_ui::TextMeasurer::create",
                  "entry " + std::to_string(i) + " is not above the node of the entry before it");
    if (auto checked = checkSource(table[i].source); !checked)
      return fail(AssetUiError::invalid_source, "asset_ui::TextMeasurer::create",
                  "node " + std::to_string(table[i].node) + ": " + checked.error().detail());
  }
  return TextMeasurer(table, options);
}

auto TextMeasurer::find(std::uint32_t node) const noexcept -> const TextSource * {
  const auto found = std::lower_bound(
      table_.begin(), table_.end(), node,
      [](const TextBinding &binding, std::uint32_t value) { return binding.node < value; });
  if (found == table_.end() || found->node != node)
    return nullptr;
  return &found->source;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
auto TextMeasurer::layout(std::uint32_t node, float max_width_px) const
    -> terreate::Result<TextBlock> {
  const TextSource *source = find(node);
  if (source == nullptr)
    return fail(AssetUiError::missing_text, "asset_ui::TextMeasurer::layout",
                "no text for node " + std::to_string(node));
  return layoutText(*source, options_, max_width_px);
}

auto TextMeasurer::operator()(const ui::MeasureRequest &request) const
    -> terreate::Result<ui::Size2> {
  const float width = request.width_constrained ? request.available_width_px : asset::kNoWrap;
  const auto block = layout(request.node, width);
  if (!block)
    return std::unexpected(block.error());
  return ui::Size2{block->width_px, block->height_px};
}

auto TextMeasurer::layoutInRect(std::uint32_t node, const ui::NodeLayout &placed,
                                RectWidth mode) const -> terreate::Result<TextBlock> {
  if (mode != RectWidth::wrap && mode != RectWidth::natural)
    return fail(AssetUiError::invalid_option, "asset_ui::TextMeasurer::layoutInRect",
                "the RectWidth is not a named value");
  const ui::Rect &rect = placed.rect;
  if (!std::isfinite(rect.min.x) || !std::isfinite(rect.min.y) || !std::isfinite(rect.max.x) ||
      !std::isfinite(rect.max.y) || rect.max.x < rect.min.x)
    return fail(AssetUiError::invalid_width, "asset_ui::TextMeasurer::layoutInRect",
                "the rectangle is not finite or has max.x below min.x");
  const float width = mode == RectWidth::wrap ? rect.max.x - rect.min.x : asset::kNoWrap;
  auto block = layout(node, width);
  if (!block)
    return block;
  block->origin = rect.min;
  return block;
}

} // namespace terreate::integration::asset_ui

namespace terreate::integration::asset_ui {

auto TextMeasurer::layoutMeasured(std::uint32_t node, const ui::NodeLayout &placed,
                                  const MeasureRecord &record) const
    -> terreate::Result<TextBlock> {
  if (!record.measured)
    return fail(AssetUiError::missing_record, "asset_ui::TextMeasurer::layoutMeasured",
                "node " + std::to_string(node) + " was not measured");
  const ui::Rect &rect = placed.rect;
  if (!std::isfinite(rect.min.x) || !std::isfinite(rect.min.y))
    return fail(AssetUiError::invalid_width, "asset_ui::TextMeasurer::layoutMeasured",
                "the rectangle corner is not finite");
  auto block = layout(node, record.width_constrained ? record.available_width_px : asset::kNoWrap);
  if (!block)
    return block;
  block->origin = rect.min;
  return block;
}

auto RecordingMeasurer::operator()(const ui::MeasureRequest &request) const
    -> terreate::Result<ui::Size2> {
  if (request.node >= records_.size())
    return fail(AssetUiError::missing_record, "asset_ui::RecordingMeasurer",
                "node " + std::to_string(request.node) + " is outside the record table");
  auto size = (*measurer_)(request);
  if (!size)
    return size;
  records_[request.node] = {true, request.width_constrained,
                            request.width_constrained ? request.available_width_px : 0.0F};
  return size;
}

} // namespace terreate::integration::asset_ui
