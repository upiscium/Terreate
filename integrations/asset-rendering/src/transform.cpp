#include <terreate/integration/asset_rendering/transform.hpp>

#include <variant>

namespace terreate::integration::asset_rendering {

auto toTransform(const asset::TrsTransform &trs) noexcept -> rendering::Transform {
  return rendering::Transform{
      .translation = {trs.translation[0], trs.translation[1], trs.translation[2]},
      .rotation = {trs.rotation[0], trs.rotation[1], trs.rotation[2], trs.rotation[3]},
      .scale = {trs.scale[0], trs.scale[1], trs.scale[2]}};
}

auto toMat4(const asset::TrsTransform &trs) noexcept -> geometry::Mat4 {
  return rendering::toMatrix(toTransform(trs));
}

auto toMat4(const asset::MatrixTransform &transform) noexcept -> geometry::Mat4 {
  return transform.matrix;
}

auto toMat4(const asset::NodeTransform &transform) noexcept -> geometry::Mat4 {
  if (const auto *trs = std::get_if<asset::TrsTransform>(&transform))
    return toMat4(*trs);
  return toMat4(std::get<asset::MatrixTransform>(transform));
}

auto exactTransform(const asset::NodeTransform &transform) noexcept
    -> std::optional<rendering::Transform> {
  if (const auto *trs = std::get_if<asset::TrsTransform>(&transform))
    return toTransform(*trs);
  return std::nullopt;
}

} // namespace terreate::integration::asset_rendering
