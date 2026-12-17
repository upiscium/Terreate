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
#include <filesystem>
#include <fstream>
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
    ge::print(loaded->report, stderr);

  auto plan = ge::prepare(std::move(*loaded));
  if (!check(static_cast<bool>(plan), "the plan is made"))
    return;
  check(plan->report.problemCount() == 0,
        "the plan of the generated model reports nothing (strict would pass)");
  if (plan->report.problemCount() != 0)
    ge::print(plan->report, stderr);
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
