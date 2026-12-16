#include <terreate/integration/asset_rendering/world.hpp>

#include <expected>
#include <string>
#include <utility>

#include <terreate/core/error.hpp>
#include <terreate/integration/asset_rendering/transform.hpp>

namespace terreate::integration::asset_rendering {
namespace {

auto fail(asset::ModelDataError code, std::string detail) -> std::unexpected<Error> {
  return std::unexpected(
      Error{make_error_code(code), "asset_rendering::worldPlacements", std::move(detail)});
}

struct Pending {
  std::size_t node = 0;
  geometry::Mat4 parent_world = geometry::identity();
};

} // namespace

auto worldPlacements(const asset::ModelData &model) -> Result<WorldPlacements> {
  WorldPlacements result;
  const std::size_t node_count = model.nodes.size();

  // The roots of the selected scene, or every parentless node.
  std::vector<std::size_t> roots;
  if (model.default_scene) {
    if (*model.default_scene >= model.scenes.size())
      return fail(asset::ModelDataError::index_out_of_range, "default_scene is not a scene");
    result.scene = model.default_scene;
  } else if (!model.scenes.empty()) {
    result.scene = 0;
  }
  if (result.scene) {
    roots = model.scenes[*result.scene].roots;
  } else {
    std::vector<bool> is_child(node_count, false);
    for (std::size_t i = 0; i < node_count; ++i) {
      for (const std::size_t child : model.nodes[i].children) {
        if (child >= node_count)
          return fail(asset::ModelDataError::index_out_of_range,
                      "nodes[" + std::to_string(i) + "].children names a node that does not exist");
        is_child[child] = true;
      }
    }
    for (std::size_t i = 0; i < node_count; ++i) {
      if (!is_child[i])
        roots.push_back(i);
    }
  }

  std::vector<bool> visited(node_count, false);
  std::vector<Pending> stack;
  // The first root must be popped first: push in reverse.
  for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
    if (*it >= node_count)
      return fail(asset::ModelDataError::index_out_of_range, "a scene root is not a node");
    stack.push_back({*it, geometry::identity()});
  }

  while (!stack.empty()) {
    const Pending pending = stack.back();
    stack.pop_back();
    if (visited[pending.node])
      return fail(asset::ModelDataError::multiple_parents,
                  "nodes[" + std::to_string(pending.node) +
                      "] is reached twice (a second parent, a cycle or a repeated root)");
    visited[pending.node] = true;
    const asset::ModelNode &node = model.nodes[pending.node];
    const geometry::Mat4 world = geometry::multiply(pending.parent_world, toMat4(node.transform));

    if (node.mesh) {
      if (*node.mesh >= model.model_meshes.size())
        return fail(asset::ModelDataError::index_out_of_range,
                    "nodes[" + std::to_string(pending.node) + "].mesh is not a mesh");
      for (const std::size_t primitive_index : model.model_meshes[*node.mesh].primitives) {
        if (primitive_index >= model.primitives.size())
          return fail(asset::ModelDataError::index_out_of_range,
                      "meshes[" + std::to_string(*node.mesh) +
                          "] names a primitive that does not exist");
        const asset::ModelPrimitive &primitive = model.primitives[primitive_index];
        if (primitive.mesh >= model.meshes.size())
          return fail(asset::ModelDataError::index_out_of_range,
                      "primitives[" + std::to_string(primitive_index) + "].mesh is not a MeshData");
        if (primitive.material && *primitive.material >= model.materials.size())
          return fail(asset::ModelDataError::index_out_of_range,
                      "primitives[" + std::to_string(primitive_index) +
                          "].material is not a material");
        result.primitives.push_back(
            {pending.node, *node.mesh, primitive_index, primitive.mesh, primitive.material, world});
      }
    }
    if (node.light) {
      if (*node.light >= model.lights.size())
        return fail(asset::ModelDataError::index_out_of_range,
                    "nodes[" + std::to_string(pending.node) + "].light is not a light");
      result.lights.push_back({pending.node, *node.light, world});
    }

    for (auto it = node.children.rbegin(); it != node.children.rend(); ++it) {
      if (*it >= node_count)
        return fail(asset::ModelDataError::index_out_of_range,
                    "nodes[" + std::to_string(pending.node) +
                        "].children names a node that does not exist");
      stack.push_back({*it, world});
    }
  }
  return result;
}

} // namespace terreate::integration::asset_rendering
