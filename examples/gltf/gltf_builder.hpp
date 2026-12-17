// A glTF model made in code: no model file is in the repository. Header-only, no Vulkan, no
// third-party include: it writes a GLB (the binary container of glTF 2.0) from the procedural
// meshes of Asset (asset::uvSphere, box, plane, quad), a small PNG encoder (stored deflate blocks,
// no compression) and hand-written JSON, following the makeGlb pattern of
// tests/test_adapter_asset_gltf_cgltf_stb.cpp. The result is what the viewer shows when no
// `--model` is given, and what the tests decode.
//
// The default model (`demoGlb`, node indices in `demo`):
//   - a node hierarchy with TRS and matrix nodes: `rig` (a quarter turn about Y) carries `arm`
//     and `hub`; `arm` carries `ball_a`, `hub` carries `ball_b`, a MATRIX node (scale 0.8 and a
//     translation), so the world matrices need the whole chain;
//   - instancing: `ball_a` and `ball_b` reference the SAME glTF mesh (a checker textured sphere);
//   - textured PBR materials: a checker base colour with KHR_texture_transform (scale 2), and an
//     alpha mask texture (a PNG with transparent cells);
//   - untextured materials: a metal sphere, a rough box and a double sided ground plane;
//   - alpha: one MASK material (unlit, textured) and two BLEND materials (unlit, 0.5 alpha) whose
//     nodes are listed near first, far second, so the draw order has to be sorted;
//   - one KHR_lights_punctual directional light on a node.
//   - nothing the viewer reports: no unsupported feature, no ignored extension, no refusal.
// `craftedGlb` is a smaller model that makes the viewer report: a camera node (unsupported), a
// KHR_materials_clearcoat material (ignored), a mesh without NORMAL (refused), a mesh without
// TEXCOORD_0 (drawn with zero UVs, reported) and one box that is drawn as it is. `ormDocument` and
// `mirroredDocument` and `mirroredNormalMapDocument` are for the texture-sharing and
// mirrored-matrix tests.
#ifndef TERREATE_EXAMPLES_GLTF_GLTF_BUILDER_HPP
#define TERREATE_EXAMPLES_GLTF_GLTF_BUILDER_HPP

#include <terreate/asset/mesh_data.hpp>
#include <terreate/asset/primitives.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace gltf_example {
namespace asset = terreate::asset;

using Bytes = std::vector<std::byte>;

/// The value of a procedural mesh that cannot fail for the constants used here; aborts otherwise.
template <typename T> [[nodiscard]] auto must(terreate::Result<T> result) -> T {
  if (!result) {
    std::fprintf(stderr, "gltf_builder: a procedural mesh failed: %s\n",
                 result.error().code().message().c_str());
    std::abort();
  }
  return std::move(*result);
}

// ---- PNG: an uncompressed (stored deflate) RGBA8 encoder ----------------------------------------

[[nodiscard]] inline auto crc32(const Bytes &data, std::size_t from) -> std::uint32_t {
  std::uint32_t crc = 0xFFFFFFFFU;
  for (std::size_t i = from; i < data.size(); ++i) {
    crc ^= static_cast<std::uint32_t>(data[i]);
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
  }
  return ~crc;
}

inline void putBe32(Bytes &out, std::uint32_t value) {
  for (int shift = 24; shift >= 0; shift -= 8)
    out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}

inline void putLe32(Bytes &out, std::uint32_t value) {
  for (unsigned shift = 0; shift < 32; shift += 8)
    out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}

inline void putChunk(Bytes &png, std::string_view type, const Bytes &payload) {
  putBe32(png, static_cast<std::uint32_t>(payload.size()));
  const std::size_t from = png.size();
  for (const char c : type)
    png.push_back(static_cast<std::byte>(c));
  png.insert(png.end(), payload.begin(), payload.end());
  putBe32(png, crc32(png, from));
}

/// A PNG of `width` x `height` RGBA8 pixels (`rgba` is row-major, 4 bytes a pixel, straight
/// alpha). The pixels are stored, not compressed (deflate "stored" blocks of at most 65535 bytes).
[[nodiscard]] inline auto encodePng(const std::vector<std::uint8_t> &rgba, std::uint32_t width,
                                    std::uint32_t height) -> Bytes {
  Bytes raw; // each row: filter type 0, then the pixels
  for (std::uint32_t y = 0; y < height; ++y) {
    raw.push_back(std::byte{0});
    for (std::size_t i = 0; i < std::size_t{width} * 4; ++i)
      raw.push_back(static_cast<std::byte>(rgba[(std::size_t{y} * width * 4) + i]));
  }
  Bytes zlib{std::byte{0x78}, std::byte{0x01}};
  std::size_t offset = 0;
  do {
    const std::size_t length = std::min<std::size_t>(raw.size() - offset, 65535);
    const bool last = offset + length == raw.size();
    zlib.push_back(last ? std::byte{1} : std::byte{0});
    zlib.push_back(static_cast<std::byte>(length & 0xFFU));
    zlib.push_back(static_cast<std::byte>(length >> 8));
    zlib.push_back(static_cast<std::byte>(~length & 0xFFU));
    zlib.push_back(static_cast<std::byte>((~length >> 8) & 0xFFU));
    zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset),
                raw.begin() + static_cast<std::ptrdiff_t>(offset + length));
    offset += length;
  } while (offset < raw.size());
  std::uint32_t a = 1;
  std::uint32_t b = 0;
  for (const std::byte byte : raw) {
    a = (a + static_cast<std::uint32_t>(byte)) % 65521U;
    b = (b + a) % 65521U;
  }
  putBe32(zlib, (b << 16) | a);

  Bytes png;
  for (const std::uint8_t c :
       std::array<std::uint8_t, 8>{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'})
    png.push_back(static_cast<std::byte>(c));
  Bytes header;
  putBe32(header, width);
  putBe32(header, height);
  for (const std::uint8_t c : std::array<std::uint8_t, 5>{
           8, 6, 0, 0, 0}) // 8 bit, RGBA, deflate, no filter method, no interlace
    header.push_back(static_cast<std::byte>(c));
  putChunk(png, "IHDR", header);
  putChunk(png, "IDAT", zlib);
  putChunk(png, "IEND", {});
  return png;
}

/// The checker as RGBA8 pixels: `cells` x `cells` cells of `light` and `dark`.
[[nodiscard]] inline auto checkerPixels(std::uint32_t size, std::uint32_t cells,
                                        std::array<std::uint8_t, 4> light,
                                        std::array<std::uint8_t, 4> dark)
    -> std::vector<std::uint8_t> {
  std::vector<std::uint8_t> pixels(std::size_t{size} * size * 4);
  const std::uint32_t cell = size / cells;
  for (std::uint32_t y = 0; y < size; ++y) {
    for (std::uint32_t x = 0; x < size; ++x) {
      const auto &texel = (((x / cell) + (y / cell)) % 2) == 0 ? light : dark;
      std::memcpy(pixels.data() + ((std::size_t{y} * size + x) * 4), texel.data(), 4);
    }
  }
  return pixels;
}

// ---- The JSON and the binary buffer ------------------------------------------------------------

[[nodiscard]] inline auto num(float value) -> std::string { return std::format("{}", value); }

/// The pieces of one glTF document, as JSON text, and its single binary buffer.
class Document {
public:
  /// A buffer view over `data` (padded to 4 bytes); returns its index.
  auto addView(const Bytes &data, int target = 0) -> std::size_t {
    while (bin_.size() % 4 != 0)
      bin_.push_back(std::byte{0});
    std::string view =
        std::format(R"({{"buffer":0,"byteOffset":{},"byteLength":{})", bin_.size(), data.size());
    if (target != 0)
      view += std::format(R"(,"target":{})", target);
    view += "}";
    bin_.insert(bin_.end(), data.begin(), data.end());
    views.push_back(std::move(view));
    return views.size() - 1;
  }

  auto addAccessor(std::size_t view, int component_type, std::size_t count, std::string_view type,
                   std::string_view extra = {}) -> std::size_t {
    std::string accessor =
        std::format(R"({{"bufferView":{},"componentType":{},"count":{},"type":"{}")", view,
                    component_type, count, type);
    if (!extra.empty()) {
      accessor += ",";
      accessor += extra;
    }
    accessor += "}";
    accessors.push_back(std::move(accessor));
    return accessors.size() - 1;
  }

  /// A PNG as an image, a sampler-referencing texture; returns the texture index.
  auto addTexture(const Bytes &png, std::size_t sampler) -> std::size_t {
    const std::size_t view = addView(png);
    images.push_back(std::format(R"({{"bufferView":{},"mimeType":"image/png"}})", view));
    textures.push_back(std::format(R"({{"sampler":{},"source":{}}})", sampler, images.size() - 1));
    return textures.size() - 1;
  }

  /// The accessors of one procedural mesh. `normals` and `uvs` choose which attributes are written
  /// (a mesh that has none of them is a mesh the viewer refuses); `tangents` also writes TANGENT
  /// (the mesh must have the stream).
  [[nodiscard]] auto addGeometry(const asset::MeshData &mesh, bool normals, bool uvs,
                                 bool tangents = false) -> std::string {
    const auto stream_view = [&](const asset::AttributeStream &stream, std::size_t components) {
      const std::size_t view = addView(stream.data, 34962);
      std::string extra;
      if (components == 3 && stream.key.semantic == asset::AttributeSemantic::position) {
        std::array<float, 3> low{1e30F, 1e30F, 1e30F};
        std::array<float, 3> high{-1e30F, -1e30F, -1e30F};
        for (std::size_t i = 0; i < stream.count; ++i) {
          const auto p = *stream.get(i);
          for (std::size_t k = 0; k < 3; ++k) {
            low[k] = std::min(low[k], p[k]);
            high[k] = std::max(high[k], p[k]);
          }
        }
        extra = std::format(R"("min":[{},{},{}],"max":[{},{},{}])", num(low[0]), num(low[1]),
                            num(low[2]), num(high[0]), num(high[1]), num(high[2]));
      }
      return addAccessor(view, 5126, stream.count,
                         components == 3 ? "VEC3" : (components == 4 ? "VEC4" : "VEC2"), extra);
    };
    const auto *position = mesh.find({asset::AttributeSemantic::position, 0, {}});
    std::string attributes = std::format(R"("POSITION":{})", stream_view(*position, 3));
    if (normals) {
      const auto *normal = mesh.find({asset::AttributeSemantic::normal, 0, {}});
      attributes += std::format(R"(,"NORMAL":{})", stream_view(*normal, 3));
    }
    if (uvs) {
      const auto *uv = mesh.find({asset::AttributeSemantic::texcoord, 0, {}});
      attributes += std::format(R"(,"TEXCOORD_0":{})", stream_view(*uv, 2));
    }
    if (tangents) {
      const auto *tangent = mesh.find({asset::AttributeSemantic::tangent, 0, {}});
      attributes += std::format(R"(,"TANGENT":{})", stream_view(*tangent, 4));
    }
    std::string primitive = "\"attributes\":{" + attributes + "}";
    Bytes index_bytes;
    int index_type = 0;
    std::size_t index_count = 0;
    if (const auto *u16 = std::get_if<std::vector<std::uint16_t>>(&mesh.indices)) {
      index_bytes.resize(u16->size() * 2);
      std::memcpy(index_bytes.data(), u16->data(), index_bytes.size());
      index_type = 5123;
      index_count = u16->size();
    } else if (const auto *u32 = std::get_if<std::vector<std::uint32_t>>(&mesh.indices)) {
      index_bytes.resize(u32->size() * 4);
      std::memcpy(index_bytes.data(), u32->data(), index_bytes.size());
      index_type = 5125;
      index_count = u32->size();
    }
    if (index_count != 0) {
      const std::size_t view = addView(index_bytes, 34963);
      primitive +=
          std::format(R"(,"indices":{})", addAccessor(view, index_type, index_count, "SCALAR"));
    }
    return primitive;
  }

  /// The glTF mesh with one primitive, `material` may be negative for none; returns its index.
  auto addMesh(std::string_view name, const std::string &geometry, int material) -> std::size_t {
    std::string primitive = "{" + geometry;
    if (material >= 0)
      primitive += std::format(R"(,"material":{})", material);
    primitive += "}";
    meshes.push_back(std::format(R"({{"name":"{}","primitives":[{}]}})", name, primitive));
    return meshes.size() - 1;
  }

  auto addNode(std::string json) -> std::size_t {
    nodes.push_back(std::move(json));
    return nodes.size() - 1;
  }

  /// The document as glTF JSON text. `uri` is the URI of the buffer: empty for a GLB (the buffer is
  /// the BIN chunk).
  [[nodiscard]] auto json(std::string_view uri = {}) const -> std::string {
    const auto array = [](std::string_view key, const std::vector<std::string> &items) {
      if (items.empty())
        return std::string{};
      std::string out = std::format(R"(,"{}":[)", key);
      for (std::size_t i = 0; i < items.size(); ++i)
        out += (i == 0 ? "" : ",") + items[i];
      return out + "]";
    };
    std::string buffer = std::format(R"({{"byteLength":{})", bin_.size());
    if (!uri.empty())
      buffer += std::format(R"(,"uri":"{}")", uri);
    buffer += "}";
    std::string out = R"({"asset":{"version":"2.0","generator":"terreate examples/gltf"})";
    if (!extensions_used.empty()) {
      out += R"(,"extensionsUsed":[)";
      for (std::size_t i = 0; i < extensions_used.size(); ++i)
        out += (i == 0 ? "\"" : ",\"") + extensions_used[i] + "\"";
      out += "]";
    }
    out += std::format(R"(,"scene":{},"scenes":[{{"name":"scene","nodes":[{}]}}])", 0, scene_nodes);
    out += array("nodes", nodes) + array("meshes", meshes) + array("materials", materials) +
           array("textures", textures) + array("images", images) + array("samplers", samplers) +
           array("cameras", cameras) + array("accessors", accessors) + array("bufferViews", views);
    out += ",\"buffers\":[" + buffer + "]";
    if (!lights.empty()) {
      out += R"(,"extensions":{"KHR_lights_punctual":{"lights":[)";
      for (std::size_t i = 0; i < lights.size(); ++i)
        out += (i == 0 ? "" : ",") + lights[i];
      out += "]}}";
    }
    return out + "}";
  }

  [[nodiscard]] auto bin() const -> const Bytes & { return bin_; }

  /// The GLB: the JSON chunk and the BIN chunk.
  [[nodiscard]] auto glb() const -> Bytes {
    std::string text = json();
    while (text.size() % 4 != 0)
      text.push_back(' ');
    Bytes padded = bin_;
    while (padded.size() % 4 != 0)
      padded.push_back(std::byte{0});
    Bytes out;
    putLe32(out, 0x46546C67U);
    putLe32(out, 2);
    putLe32(out, static_cast<std::uint32_t>(12 + 8 + text.size() + 8 + padded.size()));
    putLe32(out, static_cast<std::uint32_t>(text.size()));
    putLe32(out, 0x4E4F534AU);
    for (const char c : text)
      out.push_back(static_cast<std::byte>(c));
    putLe32(out, static_cast<std::uint32_t>(padded.size()));
    putLe32(out, 0x004E4942U);
    out.insert(out.end(), padded.begin(), padded.end());
    return out;
  }

  std::vector<std::string> views, accessors, images, textures, samplers, materials, meshes, nodes,
      cameras, lights, extensions_used;
  /// The root nodes of the one scene, as JSON list text ("0,5,6").
  std::string scene_nodes;

private:
  Bytes bin_;
};

// ---- The default model -------------------------------------------------------------------------

/// What `demoGlb` contains, as plain numbers the tests compute with (the hierarchy is in the
/// comments of `demoDocument`; the tests derive the world places from these by hand).
namespace demo {
inline constexpr float half = 0.70710678118654752F; // sin and cos of 45 degrees

// Node indices.
inline constexpr std::size_t rig = 0, arm = 1, hub = 2, ball_a = 3, ball_b = 4, plain_ball = 5,
                             box = 6, ground = 7, mask = 8, glass_near = 9, glass_far = 10,
                             sun = 11;
inline constexpr std::size_t node_count = 12;
// Material indices.
inline constexpr std::size_t checker_material = 0, metal_material = 1, stone_material = 2,
                             ground_material = 3, mask_material = 4, glass_green_material = 5,
                             glass_red_material = 6;
// The primitive draw count: ball_a, ball_b, plain_ball, box, ground, mask, glass_near, glass_far.
inline constexpr std::size_t draw_count = 8;
// World centres of the meshes' own origins (the node hierarchy says where they are):
//   rig: translation 0, a quarter turn about +Y.
//   arm: (0, 0, 2) in rig  -> world (2, 0, 0);       ball_a: (0, 0.5, 0) in arm  -> (2, 0.5, 0).
//   hub: (0, 0, -2) in rig -> world (-2, 0, 0);      ball_b: matrix, scale 0.8, (0, 0.5, 0) in hub
//        -> world (-2, 0.5, 0), radius 0.4.
inline constexpr std::array<float, 3> ball_a_center{2.0F, 0.5F, 0.0F};
inline constexpr std::array<float, 3> ball_b_center{-2.0F, 0.5F, 0.0F};
inline constexpr float ball_a_radius = 0.5F;
inline constexpr float ball_b_radius = 0.4F;
inline constexpr std::array<float, 3> plain_ball_center{0.0F, 0.5F, -2.0F};
inline constexpr std::array<float, 3> box_center{0.0F, 0.4F, 1.0F};
inline constexpr std::array<float, 3> ground_center{0.0F, 0.0F, 0.0F};
// The unit quads (+Z facing) and their sizes.
inline constexpr std::array<float, 3> mask_center{-2.6F, 2.0F, 0.0F};
inline constexpr std::array<float, 2> mask_size{1.4F, 1.4F};
inline constexpr std::array<float, 3> glass_far_center{-0.3F, 2.0F, 0.2F};
inline constexpr std::array<float, 3> glass_near_center{0.3F, 2.2F, 1.2F};
inline constexpr std::array<float, 2> glass_size{1.6F, 1.0F};
} // namespace demo

/// The default model as a Document (so a test can also write it as .gltf + .bin).
[[nodiscard]] inline auto demoDocument() -> Document {
  Document doc;
  doc.extensions_used = {"KHR_texture_transform", "KHR_materials_unlit", "KHR_lights_punctual"};

  // Samplers: 0 linear with mips, repeat; 1 nearest, clamped.
  doc.samplers.push_back(R"({"magFilter":9729,"minFilter":9987,"wrapS":10497,"wrapT":10497})");
  doc.samplers.push_back(R"({"magFilter":9728,"minFilter":9728,"wrapS":33071,"wrapT":33071})");

  // Textures: the checker (64 px, 8 cells, light and dark) and the alpha mask (16 px, 4 cells,
  // opaque green and fully transparent).
  const auto checker = checkerPixels(64, 8, {235, 220, 200, 255}, {40, 32, 28, 255});
  doc.addTexture(encodePng(checker, 64, 64), 0);
  const auto cells = checkerPixels(16, 4, {30, 200, 60, 255}, {0, 0, 0, 0});
  doc.addTexture(encodePng(cells, 16, 16), 1);

  // Materials (see demo:: for the indices).
  doc.materials = {
      // checker: textured base colour with KHR_texture_transform (scale 2).
      R"({"name":"checker","pbrMetallicRoughness":{"baseColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{"scale":[2,2]}}},"metallicFactor":0,"roughnessFactor":0.5}})",
      R"({"name":"metal","pbrMetallicRoughness":{"baseColorFactor":[0.9,0.55,0.25,1],"metallicFactor":1,"roughnessFactor":0.25}})",
      R"({"name":"stone","pbrMetallicRoughness":{"baseColorFactor":[0.55,0.5,0.45,1],"metallicFactor":0,"roughnessFactor":0.8}})",
      R"({"name":"ground","doubleSided":true,"pbrMetallicRoughness":{"baseColorFactor":[0.35,0.4,0.45,1],"metallicFactor":0,"roughnessFactor":0.9}})",
      R"({"name":"mask","alphaMode":"MASK","alphaCutoff":0.5,"doubleSided":true,"extensions":{"KHR_materials_unlit":{}},"pbrMetallicRoughness":{"baseColorTexture":{"index":1}}})",
      R"({"name":"glass_green","alphaMode":"BLEND","extensions":{"KHR_materials_unlit":{}},"pbrMetallicRoughness":{"baseColorFactor":[0,1,0,0.5]}})",
      R"({"name":"glass_red","alphaMode":"BLEND","extensions":{"KHR_materials_unlit":{}},"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,0.5]}})"};

  // Geometry: one sphere, box, plane, quad; the sphere and the quad are used by several meshes.
  const auto sphere = must(asset::uvSphere({.radius = 0.5F, .segments = 48, .rings = 24}));
  const auto cube = must(asset::box({1.0F, 1.0F, 1.0F}));
  const auto floor = must(asset::plane({6.0F, 6.0F, 1, 1}));
  const auto quad = must(asset::quad({1.0F, 1.0F}));
  const std::string sphere_geometry = doc.addGeometry(sphere, true, true);
  const std::string box_geometry = doc.addGeometry(cube, true, true);
  const std::string plane_geometry = doc.addGeometry(floor, true, true);
  const std::string quad_geometry = doc.addGeometry(quad, true, true);
  // glTF meshes: 0 checker ball (instanced by two nodes), 1 box, 2 ground, 3 metal ball, 4 mask,
  // 5 green glass, 6 red glass.
  doc.addMesh("ball", sphere_geometry, demo::checker_material);
  doc.addMesh("box", box_geometry, demo::stone_material);
  doc.addMesh("ground", plane_geometry, demo::ground_material);
  doc.addMesh("metal_ball", sphere_geometry, demo::metal_material);
  doc.addMesh("mask", quad_geometry, demo::mask_material);
  doc.addMesh("glass_green", quad_geometry, demo::glass_green_material);
  doc.addMesh("glass_red", quad_geometry, demo::glass_red_material);

  // Nodes, in the order of demo:: (node 0 is the first).
  const std::string quarter = num(demo::half);
  doc.nodes = {
      std::format(R"({{"name":"rig","rotation":[0,{},0,{}],"children":[1,2]}})", quarter, quarter),
      R"({"name":"arm","translation":[0,0,2],"children":[3]})",
      R"({"name":"hub","translation":[0,0,-2],"children":[4]})",
      R"({"name":"ball_a","translation":[0,0.5,0],"mesh":0})",
      R"({"name":"ball_b","matrix":[0.8,0,0,0,0,0.8,0,0,0,0,0.8,0,0,0.5,0,1],"mesh":0})",
      R"({"name":"plain_ball","translation":[0,0.5,-2],"mesh":3})",
      R"({"name":"box","translation":[0,0.4,1],"scale":[1.2,0.8,1.2],"mesh":1})",
      R"({"name":"ground","mesh":2})",
      R"({"name":"mask","translation":[-2.6,2,0],"scale":[1.4,1.4,1],"mesh":4})",
      // The near glass is listed BEFORE the far one: drawing in file order would be wrong.
      R"({"name":"glass_near","translation":[0.3,2.2,1.2],"scale":[1.6,1,1],"mesh":5})",
      R"({"name":"glass_far","translation":[-0.3,2,0.2],"scale":[1.6,1,1],"mesh":6})",
      // The sun: a quarter-eighth turn about X (-45 degrees): it shines down and away.
      R"({"name":"sun","rotation":[-0.3826834,0,0,0.9238795],"extensions":{"KHR_lights_punctual":{"light":0}}})"};
  doc.lights.push_back(R"({"type":"directional","name":"sun","color":[1,0.95,0.9],"intensity":3})");
  doc.scene_nodes = "0,5,6,7,8,9,10,11";
  return doc;
}

[[nodiscard]] inline auto demoGlb() -> Bytes { return demoDocument().glb(); }

// ---- The crafted model, for the reporting
// --------------------------------------------------------

/// Indices in `craftedGlb`: three nodes with a mesh (0 drawn, 1 no NORMAL refused, 2 no TEXCOORD_0
/// zero UVs) and a camera node (3).
namespace crafted {
inline constexpr std::size_t drawn_node = 0, no_normal_node = 1, no_uv_node = 2, camera_node = 3;
inline constexpr std::size_t clearcoat_material = 0;
} // namespace crafted

[[nodiscard]] inline auto craftedDocument() -> Document {
  Document doc;
  doc.extensions_used = {"KHR_materials_clearcoat"};
  doc.materials = {
      R"({"name":"coated","pbrMetallicRoughness":{"baseColorFactor":[0.8,0.2,0.2,1],"metallicFactor":0,"roughnessFactor":0.6},"extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":0.5}}})"};
  const auto cube = must(asset::box({1.0F, 1.0F, 1.0F}));
  const auto sphere = must(asset::uvSphere({.radius = 0.5F, .segments = 16, .rings = 8}));
  doc.addMesh("drawn", doc.addGeometry(cube, true, true), 0);
  doc.addMesh("no_normal", doc.addGeometry(sphere, false, true), 0);
  doc.addMesh("no_uv", doc.addGeometry(cube, true, false), 0);
  doc.cameras.push_back(
      R"({"type":"perspective","perspective":{"yfov":0.7,"znear":0.1,"aspectRatio":1.5}})");
  doc.nodes = {R"({"name":"drawn","mesh":0})",
               R"({"name":"no_normal","translation":[2,0,0],"mesh":1})",
               R"({"name":"no_uv","translation":[-2,0,0],"mesh":2})",
               R"({"name":"camera","translation":[0,0,5],"camera":0})"};
  doc.scene_nodes = "0,1,2,3";
  return doc;
}

[[nodiscard]] inline auto craftedGlb() -> Bytes { return craftedDocument().glb(); }

// ---- Crafted: one image for two roles
// ------------------------------------------------------------

/// Two boxes (`A` at x = -1, `B` at x = +1) with the same ORM-style image (R occlusion = 0 so the
/// ambient light is fully occluded, G roughness = 1, B metallic = 0). `A`'s material uses it as
/// occlusion AND metallic-roughness (both linear: ONE upload, two slots); `B`'s only as
/// metallic-roughness, so `B` differs from `A` by the occlusion alone. With `mixed` the image is
/// also `A`'s and `B`'s base colour (sRGB), which needs a second upload (another format).
namespace orm {
inline constexpr std::size_t box_a = 0, box_b = 1;
inline constexpr std::array<float, 3> a_center{-1.0F, 0.0F, 0.0F};
inline constexpr std::array<float, 3> b_center{1.0F, 0.0F, 0.0F};
} // namespace orm

[[nodiscard]] inline auto ormDocument(bool mixed) -> Document {
  Document doc;
  doc.samplers.push_back(R"({"magFilter":9728,"minFilter":9728})");
  const std::vector<std::uint8_t> solid = checkerPixels(4, 1, {0, 255, 0, 255}, {0, 255, 0, 255});
  doc.addTexture(encodePng(solid, 4, 4), 0);
  const std::string base = mixed ? R"("baseColorTexture":{"index":0},)" : "";
  doc.materials = {
      R"({"name":"orm_a","occlusionTexture":{"index":0,"strength":1},"pbrMetallicRoughness":{)" +
          base +
          R"("baseColorFactor":[0.8,0.8,0.8,1],"metallicFactor":1,"roughnessFactor":1,"metallicRoughnessTexture":{"index":0}}})",
      R"({"name":"mr_b","pbrMetallicRoughness":{)" + base +
          R"("baseColorFactor":[0.8,0.8,0.8,1],"metallicFactor":1,"roughnessFactor":1,"metallicRoughnessTexture":{"index":0}}})"};
  const auto cube = must(asset::box({1.0F, 1.0F, 1.0F}));
  const std::string geometry = doc.addGeometry(cube, true, true);
  doc.addMesh("a", geometry, 0);
  doc.addMesh("b", geometry, 1);
  doc.nodes = {R"({"name":"a","translation":[-1,0,0],"mesh":0})",
               R"({"name":"b","translation":[1,0,0],"mesh":1})"};
  doc.scene_nodes = "0,1";
  return doc;
}

[[nodiscard]] inline auto ormGlb(bool mixed) -> Bytes { return ormDocument(mixed).glb(); }

// ---- Crafted: mirrored nodes
// -----------------------------------------------------------------------

/// Boxes turned 30 degrees about Y, each in an unmirrored node and in a node whose scale is (-1, 1,
/// 1): a box is symmetric under that mirror, so both put the SAME shape in the world, and glTF says
/// the winding of the mirrored one is reversed. Pairs (plain, mirrored): single sided at x = -3 and
/// -1, double sided at x = 1 and 3. Rough dielectric, so the lighting hardly depends on the place.
namespace mirrored {
inline constexpr std::size_t single_plain = 0, single_mirrored = 1, double_plain = 2,
                             double_mirrored = 3;
inline constexpr std::array<std::array<float, 3>, 4> centers{
    std::array<float, 3>{-3.0F, 0.0F, 0.0F}, std::array<float, 3>{-1.0F, 0.0F, 0.0F},
    std::array<float, 3>{1.0F, 0.0F, 0.0F}, std::array<float, 3>{3.0F, 0.0F, 0.0F}};
} // namespace mirrored

[[nodiscard]] inline auto mirroredDocument() -> Document {
  Document doc;
  doc.materials = {
      R"({"name":"single","pbrMetallicRoughness":{"baseColorFactor":[0.8,0.3,0.2,1],"metallicFactor":0,"roughnessFactor":1}})",
      R"({"name":"double","doubleSided":true,"pbrMetallicRoughness":{"baseColorFactor":[0.8,0.3,0.2,1],"metallicFactor":0,"roughnessFactor":1}})"};
  const auto cube = must(asset::box({1.0F, 1.0F, 1.0F}));
  const std::string geometry = doc.addGeometry(cube, true, true);
  doc.addMesh("single", geometry, 0);
  doc.addMesh("double", geometry, 1);
  const std::string turn = R"("rotation":[0,0.2588190,0,0.9659258])";
  doc.nodes = {R"({"name":"single_plain",)" + turn + R"(,"translation":[-3,0,0],"mesh":0})",
               R"({"name":"single_mirrored",)" + turn +
                   R"(,"translation":[-1,0,0],"scale":[-1,1,1],"mesh":0})",
               R"({"name":"double_plain",)" + turn + R"(,"translation":[1,0,0],"mesh":1})",
               R"({"name":"double_mirrored",)" + turn +
                   R"(,"translation":[3,0,0],"scale":[-1,1,1],"mesh":1})"};
  doc.scene_nodes = "0,1,2,3";
  return doc;
}

[[nodiscard]] inline auto mirroredGlb() -> Bytes { return mirroredDocument().glb(); }

// ---- Crafted: mirrored nodes with a normal map
// ------------------------------------------------------------

/// Quads facing +Z with a normal map whose tangent-space normal tilts along Y only (x = 0, so the
/// picture does not change when the quad is mirrored along its own X): a quad in a plain node and
/// the same quad in a node with scale (-1, 1, 1) put the same shape in the world, and the normal
/// map must shade them alike. Pairs (plain, mirrored): WITH a TANGENT attribute at x = -3 and -1,
/// WITHOUT one (the shader derives the frame from screen-space derivatives) at x = 1 and 3.
namespace mirrored_normal {
inline constexpr std::size_t tangent_plain = 0, tangent_mirrored = 1, derived_plain = 2,
                             derived_mirrored = 3;
inline constexpr std::array<std::array<float, 3>, 4> centers{
    std::array<float, 3>{-3.0F, 0.0F, 0.0F}, std::array<float, 3>{-1.0F, 0.0F, 0.0F},
    std::array<float, 3>{1.0F, 0.0F, 0.0F}, std::array<float, 3>{3.0F, 0.0F, 0.0F}};
} // namespace mirrored_normal

[[nodiscard]] inline auto mirroredNormalMapDocument() -> Document {
  Document doc;
  doc.samplers.push_back(R"({"magFilter":9728,"minFilter":9728})");
  // (0.0, 0.57, 0.82) after `2 t - 1` (the texel is 128, 200, 232): tilted towards +Y (decreasing
  // v is up in the image), a strong tilt for a light that travels down.
  const std::vector<std::uint8_t> normal =
      checkerPixels(4, 1, {128, 200, 232, 255}, {128, 200, 232, 255});
  doc.addTexture(encodePng(normal, 4, 4), 0);
  doc.materials = {
      R"({"name":"normal_mapped","normalTexture":{"index":0},"pbrMetallicRoughness":{"baseColorFactor":[0.7,0.7,0.7,1],"metallicFactor":0,"roughnessFactor":0.8}})"};
  asset::QuadDesc with_tangents;
  with_tangents.width = 1.6F;
  with_tangents.height = 1.6F;
  with_tangents.tangents = true;
  asset::QuadDesc without_tangents = with_tangents;
  without_tangents.tangents = false;
  const auto tangent_quad = must(asset::quad(with_tangents));
  const auto derived_quad = must(asset::quad(without_tangents));
  doc.addMesh("tangent", doc.addGeometry(tangent_quad, true, true, true), 0);
  doc.addMesh("derived", doc.addGeometry(derived_quad, true, true), 0);
  doc.nodes = {R"({"name":"tangent_plain","translation":[-3,0,0],"mesh":0})",
               R"({"name":"tangent_mirrored","translation":[-1,0,0],"scale":[-1,1,1],"mesh":0})",
               R"({"name":"derived_plain","translation":[1,0,0],"mesh":1})",
               R"({"name":"derived_mirrored","translation":[3,0,0],"scale":[-1,1,1],"mesh":1})"};
  doc.scene_nodes = "0,1,2,3";
  return doc;
}

[[nodiscard]] inline auto mirroredNormalMapGlb() -> Bytes {
  return mirroredNormalMapDocument().glb();
}

} // namespace gltf_example

#endif // TERREATE_EXAMPLES_GLTF_GLTF_BUILDER_HPP
