# Naming conventions

The public API (the headers under `include/terreate/`) is named as below. The rules record what the
headers already do; new code follows them. Nothing checks them automatically yet (`.clang-tidy` has no
naming check), so a reviewer does.

| What | Convention | Examples |
| --- | --- | --- |
| Types: classes, structs, enums, aliases, concepts | `PascalCase` | `Device`, `MeshData`, `PrimitiveTopology`, `Mat4` |
| Functions, free and member | `camelCase` | `createImageView`, `uploadMeshBlocking`, `hitTest` |
| Data members (fields) | `snake_case` | `units_per_em`, `layout_transition`, `mip_levels` |
| Enumerators (all enums are `enum class`) | `snake_case` | `PrimitiveTopology::triangle_list`, `LayoutTransition::none` |
| Constants (`constexpr` variables) | `snake_case` | `default_instance_api_version`, `similarity_tolerance` |
| Namespaces | `snake_case` | `terreate::graphics`, `terreate::integration::asset_graphics` |
| Template parameters | `PascalCase` | `T`, `Resource`, `Vertex` |
| Header files | `snake_case.hpp` | `image_view.hpp`, `mesh_upload_convenience.hpp` |
| Macros | `TERREATE_` prefix, upper case; only include guards today | `TERREATE_CORE_RESULT_HPP` |

Names that follow another convention on purpose:

- What the standard library requires or mirrors: `make_error_code`, `*_error_category`, `std::is_error_code_enum`
  and `std::hash` specializations, and type traits named like the standard ones (`*_v`; none is public today).
- Vulkan, VMA and GLFW names used as they are (`vk::Format::eR8G8B8A8Unorm`, `VmaBudget`, `GLFWwindow`).
- Names inside `detail` namespaces and in `src/` are not public API. They should follow the same rules, but
  are not deviations of the API.

## Known deviations

These public names break the rules. They are kept in `0.3.x`, because renaming them breaks source
compatibility, and are to be renamed in `0.4` ([#626](https://github.com/upiscium/Terreate/issues/626)).
Do not add new names like them.

| Rule | Names |
| --- | --- |
| Fields are `snake_case` | `asset::PlaneDesc`: `segmentsX`, `segmentsZ`; `asset::CylinderDesc`: `radiusTop`, `radiusBottom`, `heightSegments`, `capTop`, `capBottom`; `asset::MeshLayout`: `indexType`, `vertexCount`, `indexCount` |
| Constants are `snake_case` | Asset: `kNoWrap`, `kMaxBidiLevel`, `kScriptLatn`, `kScriptZyyy`, `kScriptZinh`, `kScriptCyrl`, `kScriptGrek`, `kIdentityRotation`, `kRotationTolerance`, `kBrdfMinNdotV`, `kBrdfMinRoughness`; Asset-Ui: `kFitSlackPx` |
