#include <terreate/ui/ui_error.hpp>

#include <string>

namespace terreate::ui {
namespace {

class UiErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.ui"; }
  std::string message(int value) const override {
    switch (static_cast<UiError>(value)) {
    case UiError::non_finite_input:
      return "a value is NaN or infinite";
    case UiError::invalid_size:
      return "a size, spacing, padding, weight or the root size is negative";
    case UiError::invalid_range:
      return "a minimum size is above its maximum size";
    case UiError::invalid_scale:
      return "content_scale is not above 0";
    case UiError::invalid_option:
      return "an enumeration value or a combination of options is invalid";
    case UiError::invalid_parent:
      return "a parent index is invalid or does not precede its child";
    case UiError::empty_tree:
      return "the node array is empty";
    case UiError::measure_not_bound:
      return "a content-sized node needs a bound measure callback";
    case UiError::invalid_measure_result:
      return "the measure callback returned an unusable size";
    case UiError::invalid_result:
      return "a layout result is inconsistent";
    case UiError::too_many_nodes:
      return "there are more nodes than a 32-bit index can name";
    case UiError::value_overflow:
      return "a computed coordinate does not fit in a float";
    case UiError::interaction_size_mismatch:
      return "the node array, the layout results and the interaction flags differ in length";
    case UiError::node_out_of_range:
      return "a node index is outside the node array";
    case UiError::invalid_event:
      return "an input event or an interaction option is not valid";
    case UiError::invalid_state:
      return "the interaction state is inconsistent";
    case UiError::non_finite_point:
      return "a point is NaN or infinite";
    case UiError::not_focusable:
      return "the node is not focusable and enabled";
    }
    return "unknown ui error";
  }
};

} // namespace

auto ui_error_category() noexcept -> const std::error_category & {
  static const UiErrorCategory category;
  return category;
}

auto make_error_code(UiError error) noexcept -> std::error_code {
  return {static_cast<int>(error), ui_error_category()};
}

} // namespace terreate::ui
