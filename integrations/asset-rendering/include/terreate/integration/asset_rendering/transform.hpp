#ifndef TERREATE_INTEGRATION_ASSET_RENDERING_TRANSFORM_HPP
#define TERREATE_INTEGRATION_ASSET_RENDERING_TRANSFORM_HPP

#include <optional>

#include <terreate/asset/model_data.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/rendering/transform.hpp>

namespace terreate::integration::asset_rendering {

/// Conversions from Asset's node transforms to Rendering's values (#286 part 3). CPU only, no
/// Vulkan include. Asset and Rendering use the same conventions (glTF's: a column-major matrix
/// with the translation in elements 12 to 14, a quaternion `(x, y, z, w)`, the matrix `T * R * S`),
/// so every conversion here is a member-by-member copy or Rendering's `toMatrix`; nothing is
/// reordered, rounded or normalised. None of them validates (they are for the per-frame path):
/// `asset::validate(ModelData)` checks a model once, and `rendering::validate(Transform)` checks a
/// converted transform. These conversions do not walk a node hierarchy (`worldPlacements` in
/// world.hpp does): a node's transform is relative to its parent, and the application owns when the
/// world matrices are computed.

/// The TRS as a `rendering::Transform`, member by member (the bits are identical). Exact.
[[nodiscard]] auto toTransform(const asset::TrsTransform &trs) noexcept -> rendering::Transform;

/// The matrix `T * R * S` of a TRS: `rendering::toMatrix(toTransform(trs))`, so it is the result
/// of Rendering's documented, bit-reproducible formula.
[[nodiscard]] auto toMat4(const asset::TrsTransform &trs) noexcept -> geometry::Mat4;

/// The matrix of a `MatrixTransform` as a `geometry::Mat4`: the same 16 floats in the same
/// (column-major) order. Exact.
[[nodiscard]] auto toMat4(const asset::MatrixTransform &transform) noexcept -> geometry::Mat4;

/// The local matrix of a node transform: the TRS case as `toMat4(TrsTransform)`, the matrix case
/// as `toMat4(MatrixTransform)`.
[[nodiscard]] auto toMat4(const asset::NodeTransform &transform) noexcept -> geometry::Mat4;

/// The node transform as a `rendering::Transform` only where that is exact: the TRS case gives
/// `toTransform`, the matrix case gives no value (a matrix may hold a shear or a non-trivial
/// decomposition, and the bridge does not decompose it). Use `toMat4` for a matrix.
[[nodiscard]] auto exactTransform(const asset::NodeTransform &transform) noexcept
    -> std::optional<rendering::Transform>;

} // namespace terreate::integration::asset_rendering

#endif // TERREATE_INTEGRATION_ASSET_RENDERING_TRANSFORM_HPP
