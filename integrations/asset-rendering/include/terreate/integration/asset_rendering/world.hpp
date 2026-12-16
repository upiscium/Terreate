#ifndef TERREATE_INTEGRATION_ASSET_RENDERING_WORLD_HPP
#define TERREATE_INTEGRATION_ASSET_RENDERING_WORLD_HPP

#include <cstddef>
#include <optional>
#include <vector>

#include <terreate/asset/model_data.hpp>
#include <terreate/core/result.hpp>
#include <terreate/geometry/matrix.hpp>

namespace terreate::integration::asset_rendering {

/// The world placement of the drawable content of a `ModelData` scene (#286, the helper that
/// `asset_rendering.md` called "possible later": a depth-first pass with `geometry::multiply`).
/// CPU only, no Vulkan include. The application owns WHEN it runs (once after a decode, or after it
/// changed a node transform): the function reads the model, keeps no state and has no update
/// schedule.
///
/// One entry per primitive of every mesh that a visited node carries.
struct WorldPrimitive {
  /// The node that carries the mesh (index into `ModelData::nodes`). Two nodes that share a mesh
  /// (instancing) give two entries with the same `model_mesh` and `primitive`.
  std::size_t node = 0;
  /// `ModelNode::mesh`: the glTF mesh (index into `ModelData::model_meshes`).
  std::size_t model_mesh = 0;
  /// The entry of `ModelMesh::primitives` (index into `ModelData::primitives`).
  std::size_t primitive = 0;
  /// `ModelPrimitive::mesh`: the geometry (index into `ModelData::meshes`).
  std::size_t mesh = 0;
  /// `ModelPrimitive::material` (index into `ModelData::materials`), or none for the default one.
  std::optional<std::size_t> material{};
  /// The world matrix of the node (column-major, `geometry::Mat4`): the product of the local
  /// matrices from the scene root to the node, `world = parent_world * local`.
  geometry::Mat4 world = geometry::identity();

  [[nodiscard]] friend bool operator==(const WorldPrimitive &, const WorldPrimitive &) = default;
};

/// A punctual light of a visited node with its world matrix, ready for `toLight(light, world)`
/// (this function does not convert or validate the light).
struct WorldLight {
  /// The node that carries the light (index into `ModelData::nodes`).
  std::size_t node = 0;
  /// `ModelNode::light` (index into `ModelData::lights`).
  std::size_t light = 0;
  /// The world matrix of the node.
  geometry::Mat4 world = geometry::identity();

  [[nodiscard]] friend bool operator==(const WorldLight &, const WorldLight &) = default;
};

/// What `worldPlacements` found, in depth-first pre-order (a node before its children, children in
/// the order of `ModelNode::children`, roots in the order of the scene's `roots`).
struct WorldPlacements {
  /// The scene that was walked: its index in `ModelData::scenes`, or none when the model has no
  /// scene and every parentless node was a root.
  std::optional<std::size_t> scene{};
  /// One entry per primitive of every visited mesh node, nodes in visiting order, primitives in
  /// the order of `ModelMesh::primitives`.
  std::vector<WorldPrimitive> primitives{};
  /// One entry per visited node that has a light, in visiting order.
  std::vector<WorldLight> lights{};
};

/// Walks one scene of `model` depth-first and returns the world matrix of every mesh and light.
///
/// Scene selection: `ModelData::default_scene` when set, else `scenes[0]`, else (a model with no
/// scene) every node that is nobody's child, as roots, in index order. A model with no nodes gives
/// an empty result. Nodes outside the selected scene are not visited. Only the selected scene is
/// walked; the application calls it again for another one (it can set `default_scene` on a copy).
///
/// The local matrix of a node is `toMat4(node.transform)`: TRS nodes by Rendering's `T * R * S`, a
/// matrix node as it is (a matrix may hold a shear, which a TRS decomposition cannot, so the
/// accumulation is always a `geometry::Mat4` product `multiply(parent_world, local)`, never a
/// `Transform` composition). The result is the plain product: it is neither checked for
/// finiteness nor for being affine (the per-frame path; `asset::validate` and `toLight` check what
/// they need).
///
/// The walk uses an explicit stack, so a deep hierarchy cannot overflow the call stack. It relies
/// on a `ModelData` that `asset::validate` accepts (one parent per node, no cycle, within the
/// decoder's depth limit) but never reads out of range on one that is not: an index that is out of
/// range gives `asset::ModelDataError::index_out_of_range` (a scene root, a child, a node's mesh,
/// light, a model mesh's primitive, a primitive's mesh or material, the default scene), and a node
/// that would be visited twice (a second parent, a cycle, a repeated root) gives
/// `asset::ModelDataError::multiple_parents`, so the walk always ends and `primitives` stays
/// bounded by the model.
[[nodiscard]] auto worldPlacements(const asset::ModelData &model) -> Result<WorldPlacements>;

} // namespace terreate::integration::asset_rendering

#endif // TERREATE_INTEGRATION_ASSET_RENDERING_WORLD_HPP
