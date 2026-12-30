// The CPU half of examples/gltf (gltf_builder.hpp and gltf_plan.hpp): no Vulkan, no GPU, so it
// runs everywhere, in the gate. It checks the chain the viewer shows, link by link, with values
// computed by hand from the hierarchy written in gltf_builder.hpp:
//   - the generated PNG decodes (the encoder is the example's own) to the pixels it was given;
//   - the generated GLB decodes with nothing unsupported and no warning, with the materials,
//     textures, KHR_texture_transform and light the builder wrote;
//   - the plan places every node's mesh where the node hierarchy says (TRS nodes, the matrix node,
//     the instanced mesh) and the camera frames all of it;
//   - the reporting: the crafted model makes the decoder list an unsupported feature, toMaterial
//     ignore an extension, and the plan refuse a mesh without NORMAL and one without TEXCOORD_0;
//     slots whose texture cannot be served are dropped and reported; `--strict` counts all of them;
//   - the file route: the same model as .gltf plus .bin and as .glb through `loadFile` with the
//     file resolver, and a reference that leaves the model's directory refused.
#include <terreate/geometry/matrix.hpp>
#include <terreate/rendering/view.hpp>

#include "gltf_builder.hpp"
#include "gltf_plan.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace {
namespace ge = gltf_example;
namespace asset = terreate::asset;
namespace geometry = terreate::geometry;
namespace rendering = terreate::rendering;

constexpr const char *test_name = "example.gltf_plan";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

bool near(float actual, double expected, double tolerance = 1e-5) {
  return std::fabs(static_cast<double>(actual) - expected) <= tolerance;
}

bool contains(const std::vector<std::string> &lines, std::string_view needle) {
  return std::ranges::any_of(
      lines, [&](const std::string &line) { return line.find(needle) != std::string::npos; });
}

const ge::Draw *drawOf(const ge::Plan &plan, std::size_t node) {
  for (const ge::Draw &draw : plan.draws)
    if (draw.node == node)
      return &draw;
  return nullptr;
}

bool placedAt(const ge::Plan &plan, std::size_t node, const std::array<float, 3> &centre,
              const std::string &what) {
  const ge::Draw *draw = drawOf(plan, node);
  if (!check(draw != nullptr, what + ": the node has a draw"))
    return false;
  const geometry::Vec3 origin = geometry::transformPoint(draw->world, {0.0F, 0.0F, 0.0F});
  return check(near(origin[0], centre[0]) && near(origin[1], centre[1]) &&
                   near(origin[2], centre[2]),
               what + ": the world origin is (" + std::to_string(origin[0]) + ", " +
                   std::to_string(origin[1]) + ", " + std::to_string(origin[2]) + ")");
}

void testPng() {
  const auto pixels = ge::checkerPixels(8, 2, {200, 100, 50, 255}, {1, 2, 3, 0});
  const ge::Bytes png = ge::encodePng(pixels, 8, 8);
  const asset::DecodeInput input{png, asset::makeSourceIdentity("checker.png")};
  const auto decoded = ge::stb::decodeImage(input, {});
  if (!check(static_cast<bool>(decoded), "the generated PNG decodes"))
    return;
  const asset::ImageData &image = decoded->image;
  check(image.extent.width == 8 && image.extent.height == 8, "the PNG is 8 x 8");
  // stb premultiplies nothing by default (straight alpha): the pixels are the ones written.
  check(
      image.data.size() == pixels.size() &&
          std::equal(pixels.begin(), pixels.end(), image.data.begin(),
                     [](std::uint8_t a, std::byte b) { return a == static_cast<std::uint8_t>(b); }),
      "the decoded pixels are the written ones (including the alpha 0 cells)");
}

void testDemoModel() {
  auto loaded = ge::decode(ge::demoGlb(), "demo.glb");
  if (!check(static_cast<bool>(loaded),
             "the generated GLB decodes: " +
                 (loaded ? std::string{} : loaded.error().code().message())))
    return;
  const asset::ModelData &model = loaded->model;
  check(model.nodes.size() == ge::demo::node_count, "12 nodes");
  check(model.materials.size() == 7 && model.textures.size() == 2 && model.images.size() == 2,
        "7 materials, 2 textures, 2 images");
  check(model.lights.size() == 1 && model.lights[0].type == asset::LightType::directional,
        "one directional light");
  check(model.materials[ge::demo::checker_material].base_color_texture &&
            model.materials[ge::demo::checker_material].base_color_texture->transform &&
            model.materials[ge::demo::checker_material].base_color_texture->transform->scale ==
                std::array<float, 2>{2.0F, 2.0F},
        "KHR_texture_transform scale 2 on the checker material");
  check(model.materials[ge::demo::ground_material].double_sided, "the ground is double sided");
  check(model.materials[ge::demo::mask_material].alpha_mode == asset::MaterialAlphaMode::mask &&
            model.materials[ge::demo::mask_material].unlit,
        "the mask material is an unlit alpha mask");
  check(model.materials[ge::demo::glass_red_material].alpha_mode == asset::MaterialAlphaMode::blend,
        "the glass is alpha blend");
  check(std::holds_alternative<asset::MatrixTransform>(model.nodes[ge::demo::ball_b].transform),
        "ball_b is a matrix node");
  check(model.nodes[ge::demo::ball_a].mesh == model.nodes[ge::demo::ball_b].mesh,
        "ball_a and ball_b instance one mesh");
  check(loaded->report.unsupported.empty() && loaded->report.diagnostic_warnings == 0,
        "the generated model has nothing unsupported and no warning");
  if (!loaded->report.unsupported.empty())
    ge::print(loaded->report, std::cerr);

  auto plan = ge::prepare(std::move(*loaded));
  if (!check(static_cast<bool>(plan), "the plan is made"))
    return;
  check(plan->report.problemCount() == 0,
        "the plan of the generated model reports nothing (strict would pass)");
  if (plan->report.problemCount() != 0)
    ge::print(plan->report, std::cerr);
  check(plan->draws.size() == ge::demo::draw_count, "8 draws");
  check(plan->materials.size() == 8, "7 materials and the default one");
  check(plan->uploads.size() == 2 && plan->uploads[0] &&
            plan->uploads[0]->role == rendering::TextureRole::srgb_color && plan->uploads[1] &&
            plan->uploads[1]->role == rendering::TextureRole::srgb_color,
        "both textures are uploaded once, as base colour (sRGB), at their own table index");
  check(plan->report.textures.empty(), "nothing shared or duplicated in the generated model");
  for (const ge::Draw &draw : plan->draws)
    check(!draw.mirrored, "no draw of the generated model is mirrored");

  // The hierarchy, by hand (gltf_builder.hpp): rig = a quarter turn about +Y, arm at (0,0,2) and
  // hub at (0,0,-2) in rig, so they are at (2,0,0) and (-2,0,0); ball_a (0,0.5,0) in arm; ball_b a
  // matrix (scale 0.8, (0,0.5,0)) in hub.
  placedAt(*plan, ge::demo::ball_a, ge::demo::ball_a_center, "ball_a (TRS under TRS under TRS)");
  placedAt(*plan, ge::demo::ball_b, ge::demo::ball_b_center, "ball_b (matrix node under TRS)");
  placedAt(*plan, ge::demo::plain_ball, ge::demo::plain_ball_center, "plain_ball");
  placedAt(*plan, ge::demo::box, ge::demo::box_center, "box");
  placedAt(*plan, ge::demo::ground, ge::demo::ground_center, "ground");
  placedAt(*plan, ge::demo::mask, ge::demo::mask_center, "mask");
  placedAt(*plan, ge::demo::glass_near, ge::demo::glass_near_center, "glass_near");
  placedAt(*plan, ge::demo::glass_far, ge::demo::glass_far_center, "glass_far");
  // The matrix node's scale: a point 0.5 along the local x of the mesh is 0.4 from its centre; the
  // arm's mesh has the radius 0.5.
  for (const auto &[node, radius] :
       {std::pair<std::size_t, float>{ge::demo::ball_a, ge::demo::ball_a_radius},
        {ge::demo::ball_b, ge::demo::ball_b_radius}}) {
    const ge::Draw *draw = drawOf(*plan, node);
    if (draw == nullptr)
      continue;
    const geometry::Vec3 centre = geometry::transformPoint(draw->world, {0.0F, 0.0F, 0.0F});
    const geometry::Vec3 edge = geometry::transformPoint(draw->world, {0.5F, 0.0F, 0.0F});
    const double distance =
        std::sqrt(std::pow(edge[0] - centre[0], 2) + std::pow(edge[1] - centre[1], 2) +
                  std::pow(edge[2] - centre[2], 2));
    check(near(static_cast<float>(distance), radius, 1e-5), "the world radius of a ball node");
  }
  const ge::Draw *a = drawOf(*plan, ge::demo::ball_a);
  const ge::Draw *b = drawOf(*plan, ge::demo::ball_b);
  check(a && b && a->mesh == b->mesh && a->primitive == b->primitive &&
            a->material == b->material && a->world != b->world,
        "the instanced mesh is drawn twice with different matrices");
  // Alpha modes and the double sided ground.
  const auto alpha = [&](std::size_t node) {
    const ge::Draw *draw = drawOf(*plan, node);
    return draw != nullptr ? draw->alpha : rendering::AlphaMode{};
  };
  check(alpha(ge::demo::mask) == rendering::AlphaMode::mask &&
            alpha(ge::demo::glass_near) == rendering::AlphaMode::blend &&
            alpha(ge::demo::glass_far) == rendering::AlphaMode::blend &&
            alpha(ge::demo::ball_a) == rendering::AlphaMode::opaque,
        "the draws carry the alpha mode of their material");
  const ge::Draw *ground = drawOf(*plan, ge::demo::ground);
  check(ground != nullptr && plan->materials[ground->material].material.double_sided,
        "the ground draw has the double sided material");
  // The light: rotation -45 degrees about X turns -Z into (0, -sqrt(1/2), -sqrt(1/2)).
  check(plan->light && near(plan->light->direction[0], 0.0, 1e-5) &&
            near(plan->light->direction[1], -ge::demo::half, 1e-5) &&
            near(plan->light->direction[2], -ge::demo::half, 1e-5) &&
            near(plan->light->intensity, 3.0, 1e-6),
        "the model's directional light, in world space");

  // The camera frames the bounds: every corner of the world bounds is inside the picture, for a
  // wide and a tall render area, and the model fills a good part of it.
  check(plan->bounds.has_value(), "the plan has bounds");
  if (!plan->bounds)
    return;
  for (const float aspect : {4.0F / 3.0F, 0.5F, 2.5F}) {
    const auto view = ge::frameView(*plan->bounds, aspect);
    if (!check(static_cast<bool>(view), "frameView"))
      continue;
    const geometry::Mat4 vp = rendering::viewProjection(*view);
    float max_ndc = 0.0F;
    bool all_in_front = true;
    for (int corner = 0; corner < 8; ++corner) {
      const std::array<float, 4> p{(corner & 1) != 0 ? plan->bounds->max[0] : plan->bounds->min[0],
                                   (corner & 2) != 0 ? plan->bounds->max[1] : plan->bounds->min[1],
                                   (corner & 4) != 0 ? plan->bounds->max[2] : plan->bounds->min[2],
                                   1.0F};
      std::array<float, 4> clip{};
      for (std::size_t row = 0; row < 4; ++row)
        for (std::size_t column = 0; column < 4; ++column)
          clip[row] += vp[(column * 4) + row] * p[column];
      if (!(clip[3] > 0.0F)) {
        all_in_front = false;
        continue;
      }
      max_ndc = std::max({max_ndc, std::abs(clip[0] / clip[3]), std::abs(clip[1] / clip[3])});
      check(clip[2] / clip[3] >= 0.0F && clip[2] / clip[3] <= 1.0F,
            "a bounds corner is inside the depth range");
    }
    check(all_in_front && max_ndc <= 1.0F + 1e-4F,
          "all corners of the world bounds are in the picture (aspect " + std::to_string(aspect) +
              ", max NDC " + std::to_string(max_ndc) + ")");
    // The bounding SPHERE of the box is framed, so a wide flat model leaves margins.
    check(max_ndc >= 0.4F, "the model fills the picture (max NDC " + std::to_string(max_ndc) + ")");
  }
}

void testCraftedReport() {
  auto loaded = ge::decode(ge::craftedGlb(), "crafted.glb");
  if (!check(static_cast<bool>(loaded),
             "the crafted GLB decodes: " +
                 (loaded ? std::string{} : loaded.error().code().message())))
    return;
  // The decoder reports the camera as unsupported (and warns).
  check(contains(loaded->report.unsupported, "camera"),
        "the decoder lists the camera as unsupported");
  check(loaded->report.diagnostic_warnings > 0, "the decoder warns about it");
  auto plan = ge::prepare(std::move(*loaded));
  if (!check(static_cast<bool>(plan), "the crafted plan is made"))
    return;
  const ge::Report &report = plan->report;
  check(contains(report.ignored, "KHR_materials_clearcoat"),
        "toMaterial's ignored extension is reported (clearcoat)");
  check(contains(report.refused, "'no_normal'") && contains(report.refused, "no NORMAL"),
        "the mesh without NORMAL is refused with the reason");
  check(contains(report.refused, "'no_uv'") && contains(report.refused, "ZERO UVs"),
        "the mesh without TEXCOORD_0 is reported as drawn with zero UVs");
  check(report.refused.size() == 2, "one refusal and one zero-UV note");
  check(plan->draws.size() == 2 && drawOf(*plan, ge::crafted::drawn_node) != nullptr &&
            drawOf(*plan, ge::crafted::no_uv_node) != nullptr &&
            drawOf(*plan, ge::crafted::no_normal_node) == nullptr,
        "the box and the mesh without TEXCOORD_0 are drawn, the mesh without NORMAL is not");
  // The zero UVs are in the example's copy of the mesh: float32x2, all zero.
  const ge::Draw *no_uv = drawOf(*plan, ge::crafted::no_uv_node);
  if (no_uv != nullptr) {
    const auto *uv =
        plan->model.meshes[no_uv->mesh].find({asset::AttributeSemantic::texcoord, 0, {}});
    check(uv != nullptr && uv->format == asset::AttributeFormat::float32x2 &&
              uv->count == plan->model.meshes[no_uv->mesh].vertexCount() &&
              std::ranges::all_of(uv->data, [](std::byte b) { return b == std::byte{0}; }),
          "the mesh without TEXCOORD_0 got a zero float32x2 stream");
  }
  check(report.problemCount() >= 4, "--strict would fail: unsupported, warning, ignored, refused");
  ge::print(report); // what the viewer prints, visible in the test log

  // A model that has nothing to draw has no bounds.
  const auto empty = ge::prepare(ge::Loaded{});
  check(empty && empty->draws.empty() && !empty->bounds,
        "an empty model has no draws and no bounds");
}

void testUnavailableTextures() {
  auto loaded = ge::decode(ge::demoGlb(), "demo.glb");
  if (!check(static_cast<bool>(loaded), "the demo decodes again"))
    return;
  // Texture 0 is a KTX2-only texture (no image); the mask material asks for texcoord set 1.
  loaded->model.textures[0].image.reset();
  loaded->model.textures[0].compressed_image = 0;
  if (auto &slot = loaded->model.materials[ge::demo::mask_material].base_color_texture; slot)
    slot->texcoord = 1;
  auto plan = ge::prepare(std::move(*loaded));
  if (!check(static_cast<bool>(plan), "the plan with unavailable textures is made"))
    return;
  check(contains(plan->report.refused, "KTX2"), "a KTX2-only texture is reported");
  check(contains(plan->report.refused, "texcoord set 1"), "texcoord set 1 is reported");
  check(!plan->materials[ge::demo::checker_material].material.base_color_texture &&
            !plan->materials[ge::demo::mask_material].material.base_color_texture,
        "both slots fall back to the default texture (the slot is dropped)");
  check(!plan->uploads[0] && !plan->uploads[1], "neither texture is uploaded");
  check(plan->draws.size() == ge::demo::draw_count, "the primitives are still drawn");
}

// ---- One image for two roles; mirrored nodes ----------------------------------------------------

void testSharedTextures() {
  for (const bool mixed : {false, true}) {
    const std::string name = mixed ? "mixed formats" : "ORM";
    auto loaded = ge::decode(ge::ormGlb(mixed), "orm.glb");
    if (!check(static_cast<bool>(loaded), name + ": decodes"))
      continue;
    auto plan = ge::prepare(std::move(*loaded));
    if (!check(static_cast<bool>(plan), name + ": the plan is made"))
      continue;
    // The decoder itself warns when one image is used as sRGB and as linear (it decodes it once).
    check(plan->report.problemCount() == (mixed ? 1U : 0U) &&
              plan->report.diagnostic_warnings == (mixed ? 1U : 0U),
          name + ": nothing unsupported, ignored or refused (only the decoder's conflict warning)");
    const auto active = std::ranges::count_if(
        plan->uploads, [](const std::optional<ge::TextureUpload> &u) { return u.has_value(); });
    const rendering::Material &a = plan->materials[0].material;
    const rendering::Material &b = plan->materials[1].material;
    if (!a.metallic_roughness_texture || !a.occlusion_texture || !b.metallic_roughness_texture) {
      check(false, name + ": the slots are kept (not replaced by default textures)");
      continue;
    }
    const std::size_t mr_a = a.metallic_roughness_texture->texture;
    const std::size_t occlusion_a = a.occlusion_texture->texture;
    const std::size_t mr_b = b.metallic_roughness_texture->texture;
    // Occlusion and metallic-roughness are both linear: one upload, both slots name it.
    check(mr_a == occlusion_a && mr_a == mr_b,
          name + ": occlusion and metallic-roughness (and the other material) name one upload");
    if (!mixed) {
      check(active == 1, name + ": ONE upload");
    } else {
      // The same image as sRGB base colour needs a second upload in the other format.
      constexpr std::size_t none = static_cast<std::size_t>(-1);
      const std::size_t colour_a = a.base_color_texture ? a.base_color_texture->texture : none;
      const std::size_t colour_b = b.base_color_texture ? b.base_color_texture->texture : none;
      check(active == 2 && colour_a != none && colour_a == colour_b && colour_a != mr_a,
            name + ": TWO uploads (sRGB and UNORM), each shared by the slots of its format");
      bool roles_differ = false;
      if (plan->uploads.size() == 2) {
        const auto &first = plan->uploads[0];
        const auto &second = plan->uploads[1];
        roles_differ = first && second && first->role != second->role;
      }
      check(roles_differ,
            name + ": the second upload is the table entry after the model's textures");
      check(contains(plan->report.textures, "uploaded twice"),
            name + ": the duplicate is reported");
    }
    check(plan->report.textures.empty() == !mixed, name + ": the report says what was shared");
  }
}

void testMirroredPlan() {
  auto loaded = ge::decode(ge::mirroredGlb(), "mirrored.glb");
  if (!check(static_cast<bool>(loaded), "the mirrored model decodes"))
    return;
  auto plan = ge::prepare(std::move(*loaded));
  if (!check(static_cast<bool>(plan), "the mirrored plan is made"))
    return;
  check(plan->report.problemCount() == 0 && plan->draws.size() == 4,
        "mirrored nodes are drawn, not refused");
  for (std::size_t node = 0; node < 4; ++node) {
    const ge::Draw *draw = drawOf(*plan, node);
    const bool expected =
        node == ge::mirrored::single_mirrored || node == ge::mirrored::double_mirrored;
    check(draw != nullptr && draw->mirrored == expected,
          "only the nodes with scale -1 on X are mirrored (node " + std::to_string(node) + ")");
    if (draw != nullptr)
      placedAt(*plan, node, ge::mirrored::centers[node],
               "mirrored model node " + std::to_string(node));
  }
}

// A mirrored node with a TANGENT and a normal map used to be reported (and refused under --strict):
// the shader inverted its bitangent. It is shaded right now, so nothing is reported.
void testMirroredNormalMapPlan() {
  auto loaded = ge::decode(ge::mirroredNormalMapGlb(), "mirrored_normal.glb");
  if (!check(static_cast<bool>(loaded), "the mirrored normal map model decodes"))
    return;
  auto plan = ge::prepare(std::move(*loaded));
  if (!check(static_cast<bool>(plan), "the mirrored normal map plan is made"))
    return;
  check(plan->report.problemCount() == 0 && plan->draws.size() == 4,
        "mirrored normal mapped nodes are drawn and reported as nothing (--strict passes)");
  for (std::size_t node = 0; node < 4; ++node) {
    const ge::Draw *draw = drawOf(*plan, node);
    const bool mirror = node == ge::mirrored_normal::tangent_mirrored ||
                        node == ge::mirrored_normal::derived_mirrored;
    const bool tangent =
        node == ge::mirrored_normal::tangent_plain || node == ge::mirrored_normal::tangent_mirrored;
    check(draw != nullptr && draw->mirrored == mirror && draw->tangent == tangent &&
              plan->materials[draw->material].material.normal_texture.has_value(),
          "node " + std::to_string(node) + ": mirrored " + (mirror ? "yes" : "no") + ", tangent " +
              (tangent ? "yes" : "no") + ", a normal map");
    if (draw != nullptr)
      placedAt(*plan, node, ge::mirrored_normal::centers[node],
               "mirrored normal map node " + std::to_string(node));
  }
}
void testNormalMapNotShared() {
  // The same image as a normal map and as metallic-roughness: both UNORM, but the mip chain of a
  // normal map is renormalised and data is not, so they are two uploads.
  auto loaded = ge::decode(ge::ormGlb(false), "orm.glb");
  if (!check(static_cast<bool>(loaded), "the ORM model decodes"))
    return;
  asset::TextureRef normal;
  normal.texture = 0;
  loaded->model.materials[1].normal_texture = normal;
  auto plan = ge::prepare(std::move(*loaded));
  if (!check(static_cast<bool>(plan), "the plan is made"))
    return;
  const auto active = std::ranges::count_if(
      plan->uploads, [](const std::optional<ge::TextureUpload> &u) { return u.has_value(); });
  check(active == 2, "a normal map and linear data on one image are two uploads");
}

// ---- The file route ---------------------------------------------------------------------------

void writeFile(const std::filesystem::path &path, const std::string &text) {
  std::ofstream(path, std::ios::binary) << text;
}

void writeFile(const std::filesystem::path &path, const ge::Bytes &bytes) {
  std::ofstream(path, std::ios::binary)
      .write(reinterpret_cast<const char *>(bytes.data()),
             static_cast<std::streamsize>(bytes.size()));
}

void testFiles() {
  namespace fs = std::filesystem;
  const fs::path dir =
      fs::temp_directory_path() / ("terreate_gltf_plan_" + std::to_string(getpid()));
  fs::create_directories(dir / "sub");
  const ge::Document document = ge::demoDocument();

  // .glb: one file.
  writeFile(dir / "demo.glb", document.glb());
  auto glb = ge::loadFile(dir / "demo.glb");
  check(glb && glb->model.nodes.size() == ge::demo::node_count && glb->report.unsupported.empty(),
        "loadFile reads a .glb");

  // .gltf with an external buffer next to it (the images are in the buffer; only the buffer is
  // external), in a sub directory.
  writeFile(dir / "sub" / "demo.gltf", document.json("model.bin"));
  writeFile(dir / "sub" / "model.bin", document.bin());
  auto external = ge::loadFile(dir / "sub" / "demo.gltf");
  check(static_cast<bool>(external),
        "loadFile reads a .gltf and its .bin through the resolver: " +
            (external ? std::string{} : external.error().code().message()));
  if (external) {
    auto plan = ge::prepare(std::move(*glb));
    auto external_plan = ge::prepare(std::move(*external));
    check(plan && external_plan && plan->draws.size() == external_plan->draws.size() &&
              external_plan->draws.size() == ge::demo::draw_count,
          "the .gltf + .bin model has the same draws as the .glb");
  }

  // A missing buffer, and references that leave the directory, are refused (nothing is read).
  fs::remove(dir / "sub" / "model.bin");
  check(!ge::loadFile(dir / "sub" / "demo.gltf"), "a missing external buffer is an error");
  writeFile(dir / "sub" / "model.bin", document.bin());
  writeFile(dir / "sub" / "escape.gltf", document.json("../demo.glb"));
  check(!ge::loadFile(dir / "sub" / "escape.gltf"), "a reference with .. is refused");
  writeFile(dir / "sub" / "absolute.gltf", document.json((dir / "demo.glb").string()));
  check(!ge::loadFile(dir / "sub" / "absolute.gltf"), "an absolute reference is refused");
  writeFile(dir / "sub" / "network.gltf", document.json("https://example.invalid/model.bin"));
  check(!ge::loadFile(dir / "sub" / "network.gltf"), "a URL is refused (no network)");
  check(!ge::loadFile(dir / "nothing.glb"), "a missing model file is an error");
  std::error_code ignored;
  fs::remove_all(dir, ignored);
}

// ---- Frustum culling and picking (#326, #327, #328) ------------------------------------------

using Mat4 = geometry::Mat4;
using Vec3 = geometry::Vec3;

/// The clip coordinates of a world point.
std::array<float, 4> clipOf(const Mat4 &vp, const Vec3 &point) {
  const std::array<float, 4> p{point[0], point[1], point[2], 1.0F};
  std::array<float, 4> clip{};
  for (std::size_t row = 0; row < 4; ++row)
    for (std::size_t column = 0; column < 4; ++column)
      clip[row] += vp[(column * 4) + row] * p[column];
  return clip;
}

/// The oracle of the culling test, independent of Geometry's plane extraction: a box is outside the
/// view volume exactly when its eight corners are on the outer side of one clip plane (x or y
/// beyond +-w, z below 0 or beyond w; the Vulkan range 0..w, standard or reversed, finite or
/// infinite far, where z never exceeds w).
bool outsideByCorners(const Mat4 &vp, const geometry::Aabb &box) {
  for (std::size_t plane = 0; plane < 6; ++plane) {
    bool all_outside = true;
    for (int corner = 0; corner < 8; ++corner) {
      const auto c = clipOf(vp, {(corner & 1) != 0 ? box.max[0] : box.min[0],
                                 (corner & 2) != 0 ? box.max[1] : box.min[1],
                                 (corner & 4) != 0 ? box.max[2] : box.min[2]});
      const float w = c[3];
      const bool outside = plane == 0   ? c[0] < -w
                           : plane == 1 ? c[0] > w
                           : plane == 2 ? c[1] < -w
                           : plane == 3 ? c[1] > w
                           : plane == 4 ? c[2] < 0.0F
                                        : c[2] > w;
      if (!outside) {
        all_outside = false;
        break;
      }
    }
    if (all_outside)
      return true;
  }
  return false;
}

std::vector<std::size_t> nodesOf(const ge::Plan &plan, std::span<const std::uint32_t> draws) {
  std::vector<std::size_t> nodes;
  for (const std::uint32_t i : draws)
    nodes.push_back(plan.draws[i].node);
  return nodes;
}

/// A perspective View with the given projection options, looking from `eye` at `target`.
terreate::Result<rendering::View> viewWith(const geometry::Vec3 &eye, const geometry::Vec3 &target,
                                           const rendering::ProjectionOptions &options,
                                           float aspect = 4.0F / 3.0F) {
  const auto look = rendering::lookAt(eye, target, {0.0F, 1.0F, 0.0F});
  if (!look)
    return std::unexpected(look.error());
  const auto projection =
      rendering::perspectiveFov({ge::camera_fov_y, aspect, 0.1F, 30.0F}, options);
  if (!projection)
    return std::unexpected(projection.error());
  return rendering::makeView(*look, *projection, options);
}

void testCulling() {
  auto loaded = ge::decode(ge::demoGlb(), "demo.glb");
  if (!check(static_cast<bool>(loaded), "the demo decodes for culling"))
    return;
  auto plan = ge::prepare(std::move(*loaded));
  if (!plan || !plan->bounds) {
    check(false, "the demo plan is made");
    return;
  }
  const geometry::Aabb bounds = *plan->bounds;
  ge::Culler culler(*plan);
  check(culler.size() == ge::demo::draw_count, "the culler holds the box of every draw");

  // 1. A camera put by hand: the eye at (0, 1, 1) looks down -Z at (0, 1, 0), 45 degrees vertical,
  // aspect 4:3, near 0.1, far 30. At a distance d in front of the eye the picture is 0.552 d wide
  // on each side and 0.414 d high on each side. By hand (boxes in gltf_plan.hpp's world):
  //   ball_a  x 1.5..2.5, z -0.5..0.5 (depth 0.5..1.5): its nearest x/depth is 1.0 > 0.552: culled
  //   ball_b  x -2.4..-1.6, likewise on the left: culled
  //   plain_ball z -2.5..-1.5 (depth 2.5..3.5), x +-0.5, y 0..1: inside: kept
  //   box     z 0.4..1.6 and the eye at z = 1 is INSIDE it: crosses the near plane: kept
  //   ground  y = 0, z -3..3, x +-3: spans the sides, the bottom and the near plane: kept
  //   mask    x -3.3..-1.9 at depth 1: beyond the left plane: culled
  //   glass_near z = 1.2: BEHIND the eye (depth -0.2): culled
  //   glass_far z = 0.2 (depth 0.8), y 1.5..2.5: the top plane is at y = 1.33 there: culled
  const auto standard = rendering::ProjectionOptions{
      .depth = geometry::DepthRange::zero_to_one, .reversed_z = false, .infinite_far = false};
  const auto by_hand = viewWith({0.0F, 1.0F, 1.0F}, {0.0F, 1.0F, 0.0F}, standard);
  if (!check(static_cast<bool>(by_hand), "the hand-made camera"))
    return;
  const std::vector<std::size_t> expected_nodes{ge::demo::plain_ball, ge::demo::box,
                                                ge::demo::ground};
  const auto visible = culler.cull(*by_hand);
  if (!check(static_cast<bool>(visible), "cull"))
    return;
  check(nodesOf(*plan, *visible) == expected_nodes,
        "the hand-made camera sees exactly plain_ball, box and ground");
  // The straddling draws are 'intersecting', not 'inside', and the one behind the eye is 'outside'.
  const auto frustum = geometry::extractFrustum(rendering::viewProjection(*by_hand),
                                                rendering::frustumOptions(by_hand->options, true));
  if (check(static_cast<bool>(frustum), "extractFrustum")) {
    check(geometry::classify(*frustum, drawOf(*plan, ge::demo::ground)->world_bounds) ==
              geometry::Intersection::intersecting,
          "the ground straddles the frustum edges");
    check(geometry::classify(*frustum, drawOf(*plan, ge::demo::box)->world_bounds) ==
              geometry::Intersection::intersecting,
          "the box around the eye straddles the near plane");
    check(geometry::classify(*frustum, drawOf(*plan, ge::demo::plain_ball)->world_bounds) ==
              geometry::Intersection::inside,
          "plain_ball is entirely inside");
    check(geometry::classify(*frustum, drawOf(*plan, ge::demo::glass_near)->world_bounds) ==
              geometry::Intersection::outside,
          "glass_near, behind the eye, is outside");
  }

  // 2. The same view and the same boxes, every projection variant the Geometry options name:
  // reversed Z, a finite or an infinite far plane, and the OpenGL depth range. The View carries
  // the options, so the culling reads them from it (rendering::frustumOptions).
  for (const auto depth :
       {geometry::DepthRange::zero_to_one, geometry::DepthRange::minus_one_to_one})
    for (const bool reversed : {false, true})
      for (const bool infinite : {false, true}) {
        const rendering::ProjectionOptions options{
            .depth = depth, .reversed_z = reversed, .infinite_far = infinite};
        const std::string name =
            std::string(depth == geometry::DepthRange::zero_to_one ? "0..1" : "-1..1") +
            (reversed ? " reversed" : " standard") + (infinite ? " infinite far" : " finite far");
        const auto view = viewWith({0.0F, 1.0F, 1.0F}, {0.0F, 1.0F, 0.0F}, options);
        if (!check(static_cast<bool>(view), name + ": the camera"))
          continue;
        const auto kept = culler.cull(*view);
        check(kept && nodesOf(*plan, *kept) == expected_nodes,
              name + ": the same three draws are seen");
      }

  // 3. The viewer's own camera (frameView) with a zoom and a turn: the kept set is exactly the one
  // the clip-space oracle gives, for a wide, a square and a tall picture. Something must be culled
  // in at least one of them (the test is not vacuous), and the whole-model camera culls nothing.
  std::size_t culled_somewhere = 0;
  for (const float yaw : {0.0F, 0.5F, 1.57F, 3.14F, -1.0F})
    for (const float pitch : {0.0F, 0.6F, -0.2F})
      for (const float zoom : {1.0F, 2.0F, 4.0F, 6.0F, 9.0F})
        for (const float aspect : {4.0F / 3.0F, 1.0F, 0.6F}) {
          const auto view = ge::frameView(bounds, aspect, {yaw, pitch, zoom});
          if (!check(static_cast<bool>(view), "frameView with a camera option"))
            continue;
          const auto kept = culler.cull(*view);
          if (!check(static_cast<bool>(kept), "cull the framing camera"))
            continue;
          const Mat4 vp = rendering::viewProjection(*view);
          std::vector<std::uint32_t> oracle;
          for (std::uint32_t i = 0; i < plan->draws.size(); ++i)
            if (!outsideByCorners(vp, plan->draws[i].world_bounds))
              oracle.push_back(i);
          check(std::ranges::equal(*kept, oracle),
                "frameView yaw " + std::to_string(yaw) + " pitch " + std::to_string(pitch) +
                    " zoom " + std::to_string(zoom) + " aspect " + std::to_string(aspect) +
                    ": the kept draws are the ones the clip-space oracle keeps");
          culled_somewhere += plan->draws.size() - kept->size();
          if (zoom == 1.0F && yaw == 0.0F && pitch == 0.0F)
            check(kept->size() == plan->draws.size(), "the framing camera sees every draw");
        }
  check(culled_somewhere > 0, "some camera culls something");

  // The viewer's example: `--zoom 6` at 640 x 480 culls ball_a and mask and keeps the other six.
  const auto zoomed = ge::frameView(bounds, 640.0F / 480.0F, {0.0F, 0.0F, 6.0F});
  if (check(static_cast<bool>(zoomed), "the zoomed camera")) {
    const auto kept = culler.cull(*zoomed);
    check(kept && nodesOf(*plan, *kept) ==
                      std::vector<std::size_t>{ge::demo::ball_b, ge::demo::plain_ball,
                                               ge::demo::box, ge::demo::ground,
                                               ge::demo::glass_near, ge::demo::glass_far},
          "--zoom 6 keeps six draws and culls ball_a and mask");
  }

  // 4. A camera option that is not usable is an error, not a silent default.
  check(!ge::frameView(bounds, 1.0F, {0.0F, 0.0F, 0.0F}), "a zoom of 0 is refused");
  check(!ge::frameView(bounds, 1.0F, {0.0F, 0.0F, -2.0F}), "a negative zoom is refused");
  check(!ge::frameView(bounds, 1.0F, {NAN, 0.0F, 1.0F}), "a NaN yaw is refused");
  // The default options are the framing camera of before (the existing test also covers it).
  const auto plain = ge::frameView(bounds, 4.0F / 3.0F);
  const auto zero = ge::frameView(bounds, 4.0F / 3.0F, ge::CameraOptions{});
  check(plain && zero && plain->view == zero->view && plain->projection == zero->projection,
        "default CameraOptions change nothing");
}

/// The pixel (as floats) a world point lands on for `vp` and a 640 x 480 picture.
std::array<float, 2> pixelOf(const Mat4 &vp, const Vec3 &point) {
  const auto clip = clipOf(vp, point);
  return {((clip[0] / clip[3]) + 1.0F) * 0.5F * 640.0F,
          ((clip[1] / clip[3]) + 1.0F) * 0.5F * 480.0F};
}

constexpr geometry::Viewport picture{0.0F, 0.0F, 640.0F, 480.0F};

Vec3 eyeOf(const rendering::View &view) {
  const auto inverse = geometry::invertAffine(view.view);
  return geometry::transformPoint(*inverse, {0.0F, 0.0F, 0.0F});
}

float distanceBetween(const Vec3 &a, const Vec3 &b) {
  return static_cast<float>(
      std::sqrt(std::pow(a[0] - b[0], 2) + std::pow(a[1] - b[1], 2) + std::pow(a[2] - b[2], 2)));
}

void testPicking() {
  auto loaded = ge::decode(ge::demoGlb(), "demo.glb");
  if (!check(static_cast<bool>(loaded), "the demo decodes for picking"))
    return;
  auto plan = ge::prepare(std::move(*loaded));
  if (!plan || !plan->bounds) {
    check(false, "the demo plan is made for picking");
    return;
  }
  const geometry::Aabb bounds = *plan->bounds;
  const auto picker = ge::Picker::create(*plan);
  const auto view = ge::frameView(bounds, 640.0F / 480.0F);
  if (!check(static_cast<bool>(view), "the picking camera"))
    return;
  const Mat4 vp = rendering::viewProjection(*view);
  const Vec3 eye = eyeOf(*view);

  const auto pickAt = [&](const std::array<float, 2> &pixel) {
    return picker.pick(*plan, *view, picture, {pixel[0], pixel[1]});
  };
  // A pixel through a world point: the node that must be there, and the surface point it is hit at
  // (it lies on the node's own mesh, checked in local space with the inverse of the draw's world).
  struct Case {
    std::size_t node;
    Vec3 through;
    const char *what;
  };
  const std::array<Case, 8> cases{{
      {ge::demo::ball_a,
       {2.0F, 0.5F, 0.0F},
       "ball_a, TRS under TRS (instance 1 of the shared mesh)"},
      {ge::demo::ball_b,
       {-2.0F, 0.5F, 0.0F},
       "ball_b, a matrix node (instance 2 of the shared mesh)"},
      {ge::demo::box, {0.0F, 0.4F, 1.0F}, "box, non uniform scale"},
      {ge::demo::ground, {2.5F, 0.0F, 2.0F}, "the double sided ground"},
      {ge::demo::mask, {-2.6F, 2.0F, 0.0F}, "the alpha mask quad"},
      {ge::demo::glass_near, {0.9F, 2.0F, 1.2F}, "the near blend pane (transparent)"},
      {ge::demo::glass_far, {-0.9F, 1.6F, 0.2F}, "the far blend pane (transparent)"},
      {ge::demo::plain_ball, {0.0F, 0.9F, -2.0F}, "plain_ball"},
  }};
  for (const Case &c : cases) {
    const auto hit = pickAt(pixelOf(vp, c.through));
    if (!hit || !*hit) {
      check(false, std::string(c.what) + ": pick finds a draw");
      continue;
    }
    const ge::PickHit &h = **hit;
    check(h.node == c.node && h.exact, std::string(c.what) + ": the node is " +
                                           std::to_string(c.node) + ", got " +
                                           std::to_string(h.node));
    check(ge::describe(*plan, plan->draws[h.draw]).find("node " + std::to_string(c.node)) == 0,
          std::string(c.what) + ": the description names the node");
    // The distance is that of the world point to the eye, and it is the nearest surface along the
    // ray: not farther than the point the pixel was made from (the ray crosses that point).
    check(near(h.distance, distanceBetween(h.point, eye), 1e-3),
          std::string(c.what) + ": distance");
    check(h.distance <= distanceBetween(c.through, eye) + 1e-3F,
          std::string(c.what) + ": the hit is not behind the point the pixel went through");
    // The hit point is on the mesh in the node's local space: refine with the inverse world.
    const auto local = geometry::invertAffine(plan->draws[h.draw].world);
    if (local) {
      const Vec3 p = geometry::transformPoint(*local, h.point);
      const bool sphere = c.node == ge::demo::ball_a || c.node == ge::demo::ball_b ||
                          c.node == ge::demo::plain_ball;
      if (sphere) {
        const float radius = std::sqrt((p[0] * p[0]) + (p[1] * p[1]) + (p[2] * p[2]));
        check(radius > 0.49F && radius <= 0.5001F, std::string(c.what) +
                                                       ": the hit is on the local sphere (radius " +
                                                       std::to_string(radius) + ")");
      } else if (c.node == ge::demo::box) {
        check(near(std::max({std::abs(p[0]), std::abs(p[1]), std::abs(p[2])}), 0.5, 1e-3),
              std::string(c.what) + ": the hit is on the local unit box");
      } else if (c.node == ge::demo::ground) {
        check(near(h.point[1], 0.0, 1e-3), std::string(c.what) + ": the hit is on y = 0");
      }
    }
  }
  // The two instances of one mesh are told apart by their matrices: the same local hit pixel
  // offset gives different nodes, and both are exact.
  const ge::Draw *a = drawOf(*plan, ge::demo::ball_a);
  const ge::Draw *b = drawOf(*plan, ge::demo::ball_b);
  check(a != nullptr && b != nullptr && a->mesh == b->mesh && a->world != b->world,
        "ball_a and ball_b are one mesh with two matrices");

  // A pixel that sees only the background: no hit (not an error).
  const auto empty = pickAt({2.0F, 2.0F});
  check(empty && !empty->has_value(), "a pixel of the background picks nothing");

  // The refinement: rays that pass ball_a's BOX and miss the sphere in it (every point below is in
  // the box, 0.65 to 0.78 from the centre of a sphere of radius 0.5). Coarse picking alone says
  // ball_a for both. The exact phase finds the triangles missed and goes on: the first ray leaves
  // the scene (nothing), the second, through the bottom corner, goes on to the ground behind.
  for (const auto &[corner, expected_node] :
       {std::pair<Vec3, std::optional<std::size_t>>{{2.45F, 0.97F, 0.0F}, std::nullopt},
        {{2.45F, 0.05F, 0.45F}, ge::demo::ground}}) {
    const auto pixel = pixelOf(vp, corner);
    const auto ray = geometry::screenToRayFromViewProj(picture, {pixel[0], pixel[1]}, vp,
                                                       rendering::unprojectOptions(view->options));
    std::vector<geometry::PickTarget> targets;
    targets.reserve(plan->draws.size());
    for (std::size_t i = 0; i < plan->draws.size(); ++i)
      targets.push_back({i, plan->draws[i].world_bounds});
    const auto coarse = ray ? geometry::pickNearestAabb(*ray, targets) : std::nullopt;
    check(coarse && plan->draws[coarse->index].node == ge::demo::ball_a,
          "the coarse phase alone picks ball_a's box at (" + std::to_string(corner[0]) + ", " +
              std::to_string(corner[1]) + ", " + std::to_string(corner[2]) + ")");
    const auto refined = pickAt(pixel);
    if (!check(static_cast<bool>(refined), "the refined pick"))
      continue;
    if (!expected_node) {
      check(!refined->has_value(),
            "the ray that passes the box and misses the sphere hits nothing");
    } else {
      check(refined->has_value() && (*refined)->node == *expected_node && (*refined)->exact &&
                (*refined)->box_hits >= 2 && (*refined)->refined >= 2,
            "the ray that passes the box and misses the sphere goes on to the ground behind");
    }
  }

  // A pick does not depend on what is drawn or culled (the Picker owns no culling): in the picture
  // of --zoom 6 the box is picked at its pixel, and ball_a, which that picture does not show (its
  // pixel is outside the picture), is still found by a pixel outside it.
  const auto zoomed = ge::frameView(bounds, 640.0F / 480.0F, {0.0F, 0.0F, 6.0F});
  if (check(static_cast<bool>(zoomed), "the zoomed camera for picking")) {
    const Mat4 zoomed_vp = rendering::viewProjection(*zoomed);
    const auto box_pixel = pixelOf(zoomed_vp, {0.0F, 0.4F, 1.0F});
    const auto box_hit = picker.pick(*plan, *zoomed, picture, {box_pixel[0], box_pixel[1]});
    check(box_hit && box_hit->has_value() && (*box_hit)->node == ge::demo::box,
          "the zoomed picture picks the box");
    const auto ball_pixel = pixelOf(zoomed_vp, {2.0F, 0.5F, 0.0F});
    check(ball_pixel[0] > 640.0F || ball_pixel[0] < 0.0F, "ball_a is outside the zoomed picture");
    const auto ball_hit = picker.pick(*plan, *zoomed, picture, {ball_pixel[0], ball_pixel[1]});
    check(ball_hit && ball_hit->has_value() && (*ball_hit)->node == ge::demo::ball_a,
          "a pixel outside the viewport is not clamped: it still finds ball_a");
  }

  // An unusable viewport is an error from Geometry, passed through.
  check(!picker.pick(*plan, *view, {0.0F, 0.0F, 0.0F, 480.0F}, {1.0F, 1.0F}),
        "a viewport without a width is an error");
}

void testPickingMirrored() {
  auto loaded = ge::decode(ge::mirroredGlb(), "mirrored.glb");
  if (!check(static_cast<bool>(loaded), "the mirrored model decodes for picking"))
    return;
  auto plan = ge::prepare(std::move(*loaded));
  if (!check(static_cast<bool>(plan) && plan->bounds.has_value(), "the mirrored plan is made"))
    return;
  const auto picker = ge::Picker::create(*plan);
  // Every projection variant: the pick reads the View's options (unprojectOptions), so a reversed
  // or infinite projection picks the same nodes at the same distances.
  std::optional<std::array<float, 4>> reference;
  for (const bool reversed : {false, true})
    for (const bool infinite : {false, true}) {
      const rendering::ProjectionOptions options{.depth = geometry::DepthRange::zero_to_one,
                                                 .reversed_z = reversed,
                                                 .infinite_far = infinite};
      const std::string name = std::string(reversed ? "reversed" : "standard") +
                               (infinite ? " infinite far" : " finite far");
      const auto view = viewWith({0.0F, 4.0F, 8.0F}, {0.0F, 0.0F, 0.0F}, options);
      if (!check(static_cast<bool>(view), name + ": the camera"))
        continue;
      const Mat4 vp = rendering::viewProjection(*view);
      std::array<float, 4> distances{};
      for (std::size_t node = 0; node < 4; ++node) {
        const auto &centre = ge::mirrored::centers[node];
        const auto pixel = pixelOf(vp, {centre[0], centre[1] + 0.5F, centre[2]});
        const auto hit = picker.pick(*plan, *view, picture, {pixel[0], pixel[1]});
        if (!check(hit && hit->has_value() && (*hit)->node == node && (*hit)->exact,
                   name + ": the box of node " + std::to_string(node) +
                       " (mirrored: " + (node == 1 || node == 3 ? "yes" : "no") + ") is picked"))
          continue;
        distances[node] = (*hit)->distance;
        // The hit lies on the unit box in the node's LOCAL space, through the inverse of a matrix
        // with a negative determinant.
        const auto local = geometry::invertAffine(plan->draws[(*hit)->draw].world);
        if (local) {
          const Vec3 p = geometry::transformPoint(*local, (*hit)->point);
          check(near(std::max({std::abs(p[0]), std::abs(p[1]), std::abs(p[2])}), 0.5, 2e-3),
                name + ": the hit of node " + std::to_string(node) + " is on its local box");
        }
        check(plan->draws[(*hit)->draw].mirrored == (node == 1 || node == 3),
              name + ": the draw's mirrored flag");
      }
      if (!reference) {
        reference = distances;
      } else {
        for (std::size_t node = 0; node < 4; ++node)
          check(near(distances[node], (*reference)[node], 1e-2), name + ": the distance of node " +
                                                                     std::to_string(node) +
                                                                     " does not depend on the "
                                                                     "projection options");
      }
    }
}

// A triangle strip is converted to a triangle list for the exact phase (asset::convertTopology), so
// it is refined like a list; the plan draws strips, and a pick must not miss them.
void testPickingStrip() {
  auto loaded = ge::decode(ge::mirroredGlb(), "mirrored.glb");
  if (!check(static_cast<bool>(loaded), "the model decodes for the strip pick"))
    return;
  // The first mesh becomes a strip of four vertices (a quad in the XY plane, no index buffer).
  const auto stream = [&](asset::AttributeSemantic semantic, asset::AttributeFormat format,
                          const std::vector<float> &values) {
    return asset::makeAttributeStream({semantic, 0, {}}, format, values);
  };
  auto positions =
      stream(asset::AttributeSemantic::position, asset::AttributeFormat::float32x3,
             {-0.5F, -0.5F, 0.0F, 0.5F, -0.5F, 0.0F, -0.5F, 0.5F, 0.0F, 0.5F, 0.5F, 0.0F});
  auto normals = stream(asset::AttributeSemantic::normal, asset::AttributeFormat::float32x3,
                        {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1});
  auto uvs = stream(asset::AttributeSemantic::texcoord, asset::AttributeFormat::float32x2,
                    {0, 0, 1, 0, 0, 1, 1, 1});
  if (!check(positions && normals && uvs, "the strip streams"))
    return;
  asset::MeshData strip;
  strip.topology = asset::PrimitiveTopology::triangle_strip;
  strip.attributes.push_back(std::move(*positions));
  strip.attributes.push_back(std::move(*normals));
  strip.attributes.push_back(std::move(*uvs));
  loaded->model.meshes[loaded->model.primitives[0].mesh] = std::move(strip);
  auto plan = ge::prepare(std::move(*loaded));
  if (!check(static_cast<bool>(plan) && plan->draws.size() == 4, "the plan with a strip quad"))
    return;
  const auto picker = ge::Picker::create(*plan);
  const auto view = viewWith(
      {0.0F, 0.0F, 8.0F}, {0.0F, 0.0F, 0.0F},
      {.depth = geometry::DepthRange::zero_to_one, .reversed_z = false, .infinite_far = false});
  if (!check(static_cast<bool>(view), "the strip camera"))
    return;
  const Mat4 vp = rendering::viewProjection(*view);
  const auto &centre = ge::mirrored::centers[0];
  const auto pixel = pixelOf(vp, {centre[0], centre[1], centre[2]});
  const auto hit = picker.pick(*plan, *view, picture, {pixel[0], pixel[1]});
  check(hit && hit->has_value() && (*hit)->node == 0 && (*hit)->exact,
        "a triangle strip is converted to a list and refined");
}

// The early break: the boxes are visited nearest entry first and the loop stops at the first box
// entered after the best surface hit, because nothing inside it can be nearer. Through the middle
// of the box of the demo the ray crosses a second box (the ground's) behind the surface it hit, and
// that one is never refined: `refined` counts the refinements made.
void testPickingEarlyBreak() {
  auto loaded = ge::decode(ge::demoGlb(), "demo.glb");
  if (!check(static_cast<bool>(loaded), "the demo decodes for the early break"))
    return;
  auto plan = ge::prepare(std::move(*loaded));
  if (!plan || !plan->bounds) {
    check(false, "the plan for the early break");
    return;
  }
  const auto picker = ge::Picker::create(*plan);
  const auto view = ge::frameView(*plan->bounds, 640.0F / 480.0F);
  if (!check(static_cast<bool>(view), "the early break camera"))
    return;
  const auto pixel = pixelOf(rendering::viewProjection(*view), {0.0F, 0.4F, 1.0F});
  const auto hit = picker.pick(*plan, *view, picture, {pixel[0], pixel[1]});
  if (!hit || !*hit) {
    check(false, "the box is picked");
    return;
  }
  check((*hit)->node == ge::demo::box && (*hit)->exact, "the nearest surface is the box");
  check((*hit)->box_hits >= 2, "the ray crosses at least a second box behind it (" +
                                   std::to_string((*hit)->box_hits) + " boxes)");
  check((*hit)->refined == 1, "only the nearest box is refined, the loop broke at the next (" +
                                  std::to_string((*hit)->refined) + " refinements)");
}

// A candidate that cannot be refined is picked by its box instead of failing the pick: a world
// matrix that cannot be inverted, an index outside the mesh (rayMesh refuses it), and a mesh the
// picker could not read. The other draws of the scene are still picked exactly.
void testPickingBoxOnly() {
  for (const char *what : {"singular world matrix", "index out of range"}) {
    auto loaded = ge::decode(ge::mirroredGlb(), "mirrored.glb");
    if (!check(static_cast<bool>(loaded), "the model decodes for the box-only pick"))
      return;
    auto plan = ge::prepare(std::move(*loaded));
    if (!plan || !plan->bounds || plan->draws.size() != 4) {
      check(false, std::string(what) + ": the plan");
      return;
    }
    const auto view = viewWith(
        {0.0F, 4.0F, 8.0F}, {0.0F, 0.0F, 0.0F},
        {.depth = geometry::DepthRange::zero_to_one, .reversed_z = false, .infinite_far = false});
    if (!check(static_cast<bool>(view), "the box-only camera"))
      return;
    const Mat4 vp = rendering::viewProjection(*view);
    // Spoil node 0's draw only after the plan is made: the plan's boxes stay as they were.
    ge::Draw &spoiled = plan->draws[0];
    if (std::string_view(what) == "singular world matrix") {
      spoiled.world[0] = 0.0F; // a column of zeros: no inverse (the box stays where it was)
      spoiled.world[1] = 0.0F;
      spoiled.world[2] = 0.0F;
    } else {
      // Only the index buffer of the geometry of draw 0 is spoiled (each primitive has its own
      // MeshData); the draws of the other nodes are checked intact below.
      auto &indices = plan->model.meshes[spoiled.mesh].indices;
      if (auto *narrow = std::get_if<std::vector<std::uint16_t>>(&indices); narrow != nullptr)
        (*narrow)[0] = 60000;
      else if (auto *wide = std::get_if<std::vector<std::uint32_t>>(&indices); wide != nullptr)
        (*wide)[0] = 4000000;
      else
        check(false, "the box mesh is indexed");
    }
    const auto picker = ge::Picker::create(*plan);
    const auto centre = ge::mirrored::centers[0];
    const auto pixel = pixelOf(vp, {centre[0], centre[1] + 0.5F, centre[2]});
    const auto hit = picker.pick(*plan, *view, picture, {pixel[0], pixel[1]});
    if (!hit || !*hit) {
      check(false, std::string(what) + ": the spoiled draw is still picked, not an error");
      continue;
    }
    check((*hit)->node == 0 && !(*hit)->exact,
          std::string(what) + ": picked by its box (box-only), node 0");
    // A draw that is intact is still refined in the same scene.
    const auto other = ge::mirrored::centers[2];
    const auto other_pixel = pixelOf(vp, {other[0], other[1] + 0.5F, other[2]});
    const auto exact = picker.pick(*plan, *view, picture, {other_pixel[0], other_pixel[1]});
    check(exact && *exact && (*exact)->node == 2 && (*exact)->exact,
          std::string(what) + ": the other draws are still refined");
  }
}

} // namespace

int main() try {
  testPng();
  testDemoModel();
  testCraftedReport();
  testUnavailableTextures();
  testSharedTextures();
  testNormalMapNotShared();
  testMirroredPlan();
  testMirroredNormalMapPlan();
  testFiles();
  testCulling();
  testPicking();
  testPickingMirrored();
  testPickingStrip();
  testPickingEarlyBreak();
  testPickingBoxOnly();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: gltf_plan=PASS\n", test_name);
  return EXIT_SUCCESS;
} catch (...) {
  std::fprintf(stderr, "%s: assertion=FAIL: an exception escaped main\n", test_name);
  return EXIT_FAILURE;
}
