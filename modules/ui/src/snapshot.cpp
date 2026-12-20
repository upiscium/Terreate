// The inspection side of Ui: MeasureView, the validation of the options and of a result array,
// and the text dump.
#include <terreate/ui/layout.hpp>

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <string>

#include "internal.hpp"
#include "make_error.hpp"

namespace terreate::ui {
namespace {

using detail::makeError;

bool finiteRect(const Rect &r) {
  return std::isfinite(r.min.x) && std::isfinite(r.min.y) && std::isfinite(r.max.x) &&
         std::isfinite(r.max.y);
}

bool orderedRect(const Rect &r) { return r.min.x <= r.max.x && r.min.y <= r.max.y; }

bool positiveArea(const Rect &r) { return r.max.x > r.min.x && r.max.y > r.min.y; }

bool zeroRect(const Rect &r) {
  return r.min.x == 0.0F && r.min.y == 0.0F && r.max.x == 0.0F && r.max.y == 0.0F;
}

void appendFloat(std::string &out, float value) {
  std::array<char, 32> buffer{};
  const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
  out.append(buffer.data(), result.ptr);
}

/// The consistency of one result's scroll state (#300 part 2).
auto checkScroll(const ScrollInfo &s, const std::string &where) -> terreate::Result<void> {
  constexpr const char *op = "ui::validate(results)";
  const float values[] = {s.content_scale, s.content_size.width, s.content_size.height,
                          s.max_offset.x,  s.max_offset.y,       s.offset_px.x,
                          s.offset_px.y,   s.offset.x,           s.offset.y};
  for (const float v : values) {
    if (!std::isfinite(v)) {
      return std::unexpected(
          makeError(UiError::non_finite_input, op, where + "a scroll value is NaN or infinite"));
    }
  }
  if (!s.container) {
    bool zero = !s.reversed_x;
    for (const float v : values) {
      zero = zero && v == 0.0F;
    }
    if (!zero) {
      return std::unexpected(makeError(UiError::invalid_result, op,
                                       where + "scroll state on a node that is not a container"));
    }
    return {};
  }
  if (!(s.content_scale > 0.0F) || s.content_size.width < 0.0F || s.content_size.height < 0.0F ||
      s.max_offset.x < 0.0F || s.max_offset.y < 0.0F || s.offset_px.x < 0.0F ||
      s.offset_px.y < 0.0F || s.offset.x < 0.0F || s.offset.y < 0.0F ||
      s.offset_px.x > s.max_offset.x || s.offset_px.y > s.max_offset.y) {
    return std::unexpected(makeError(UiError::invalid_result, op,
                                     where + "the scroll state is negative or above its maximum"));
  }
  return {};
}

void appendRect(std::string &out, const Rect &r) {
  out += '[';
  appendFloat(out, r.min.x);
  out += ',';
  appendFloat(out, r.min.y);
  out += ',';
  appendFloat(out, r.max.x);
  out += ',';
  appendFloat(out, r.max.y);
  out += ']';
}

} // namespace

auto MeasureView::measure(const MeasureRequest &request) const -> terreate::Result<Size2> {
  if (callback_ == nullptr) {
    return std::unexpected(
        makeError(UiError::measure_not_bound, "ui::MeasureView::measure", "no callable is bound"));
  }
  return callback_(request, state_);
}

auto validate(const LayoutOptions &options) -> terreate::Result<void> {
  constexpr const char *op = "ui::validate(options)";
  if (!std::isfinite(options.root_size_px.width) || !std::isfinite(options.root_size_px.height) ||
      !std::isfinite(options.content_scale)) {
    return std::unexpected(makeError(UiError::non_finite_input, op,
                                     "root_size_px or content_scale is NaN or infinite"));
  }
  if (options.root_size_px.width < 0.0F || options.root_size_px.height < 0.0F) {
    return std::unexpected(makeError(UiError::invalid_size, op, "root_size_px is negative"));
  }
  if (!(options.content_scale > 0.0F)) {
    return std::unexpected(makeError(UiError::invalid_scale, op, "content_scale is not above 0"));
  }
  if (options.direction != Direction::ltr && options.direction != Direction::rtl) {
    return std::unexpected(
        makeError(UiError::invalid_option, op, "direction is 0 or not a named value"));
  }
  if (options.snap != SnapPolicy::none && options.snap != SnapPolicy::edges) {
    return std::unexpected(
        makeError(UiError::invalid_option, op, "snap is 0 or not a named value"));
  }
  return {};
}

auto validate(std::span<const NodeLayout> results) -> terreate::Result<void> {
  constexpr const char *op = "ui::validate(results)";
  for (std::size_t i = 0; i < results.size(); ++i) {
    const NodeLayout &r = results[i];
    const std::string where = "node " + std::to_string(i) + ": ";
    if (!finiteRect(r.rect) || !finiteRect(r.local_rect) || !finiteRect(r.clip) ||
        !std::isfinite(r.content_size.width) || !std::isfinite(r.content_size.height)) {
      return std::unexpected(
          makeError(UiError::non_finite_input, op, where + "a coordinate is NaN or infinite"));
    }
    if (!orderedRect(r.rect) || !orderedRect(r.local_rect)) {
      return std::unexpected(makeError(UiError::invalid_result, op, where + "min is above max"));
    }
    if (r.clip_state != ClipState::unclipped && r.clip_state != ClipState::clipped &&
        r.clip_state != ClipState::empty) {
      return std::unexpected(
          makeError(UiError::invalid_result, op, where + "clip_state is not a named value"));
    }
    if (r.clip_state == ClipState::clipped) {
      if (!positiveArea(r.clip)) {
        return std::unexpected(makeError(UiError::invalid_result, op,
                                         where + "a clipped node has a clip without area"));
      }
    } else if (!zeroRect(r.clip)) {
      return std::unexpected(makeError(UiError::invalid_result, op,
                                       where + "an unclipped or empty-clip node has a clip"));
    }
    if (r.visible && (!positiveArea(r.rect) || r.clip_state == ClipState::empty)) {
      return std::unexpected(
          makeError(UiError::invalid_result, op, where + "visible but empty or clipped away"));
    }
    if (!r.measured && (r.content_size.width != 0.0F || r.content_size.height != 0.0F)) {
      return std::unexpected(
          makeError(UiError::invalid_result, op, where + "content_size without measured"));
    }
    if (auto status = checkScroll(r.scroll, where); !status) {
      return status;
    }
  }
  return {};
}

auto dump(std::span<const NodeLayout> results) -> std::string {
  std::string out = "ui layout: " + std::to_string(results.size()) + " nodes\n";
  for (std::size_t i = 0; i < results.size(); ++i) {
    const NodeLayout &r = results[i];
    out += '#';
    out += std::to_string(i);
    out += " rect=";
    appendRect(out, r.rect);
    out += " local=";
    appendRect(out, r.local_rect);
    out += " clip=";
    switch (r.clip_state) {
    case ClipState::unclipped:
      out += "none";
      break;
    case ClipState::clipped:
      appendRect(out, r.clip);
      break;
    case ClipState::empty:
      out += "empty";
      break;
    }
    out += r.visible ? " visible" : " hidden";
    if (r.scroll.container) {
      out += " scroll[content=";
      appendFloat(out, r.scroll.content_size.width);
      out += 'x';
      appendFloat(out, r.scroll.content_size.height);
      out += " max=(";
      appendFloat(out, r.scroll.max_offset.x);
      out += ',';
      appendFloat(out, r.scroll.max_offset.y);
      out += ") offset=(";
      appendFloat(out, r.scroll.offset.x);
      out += ',';
      appendFloat(out, r.scroll.offset.y);
      out += ")]";
    }
    if (r.measured) {
      out += " content=";
      appendFloat(out, r.content_size.width);
      out += 'x';
      appendFloat(out, r.content_size.height);
    }
    out += '\n';
  }
  return out;
}

} // namespace terreate::ui
