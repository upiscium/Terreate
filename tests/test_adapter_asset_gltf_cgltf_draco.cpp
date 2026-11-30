// #475: the cgltf Adapter and the Draco Adapter composed. The glTF Adapter does not depend on the
// Draco Adapter: the application passes the Draco decoder, and this test shows the wrapping that
// the architecture page documents. It links both Adapters (and so Asset) and nothing else: no
// Vulkan, no Graphics, no file system and no OS-, compiler- or linker-specific mechanism. The
// compressed data are real draco_encoder output (tests/draco_fixtures.hpp).
#include <terreate/adapter/asset_draco/decoder.hpp>
#include <terreate/adapter/asset_gltf_cgltf/decoder.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "draco_fixtures.hpp"

namespace {
namespace asset = terreate::asset;
namespace gltf = terreate::adapter::asset_gltf_cgltf;
namespace dr = terreate::adapter::asset_draco;

const char *test_name = "adapter.asset_gltf_cgltf_draco";
int failures = 0;

bool check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message);
  }
  return condition;
}

using Bytes = std::vector<std::byte>;

template <typename Array> Bytes bytesOf(const Array &array) {
  Bytes out(array.size());
  std::memcpy(out.data(), array.data(), array.size());
  return out;
}

void putLe32(Bytes &out, std::uint32_t value) {
  for (unsigned shift = 0; shift < 32; shift += 8)
    out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}

Bytes makeGlb(std::string json, Bytes bin) {
  while (json.size() % 4 != 0)
    json.push_back(' ');
  while (bin.size() % 4 != 0)
    bin.push_back(std::byte{0});
  Bytes out;
  putLe32(out, 0x46546C67U);
  putLe32(out, 2);
  putLe32(out, static_cast<std::uint32_t>(12 + 8 + json.size() + 8 + bin.size()));
  putLe32(out, static_cast<std::uint32_t>(json.size()));
  putLe32(out, 0x4E4F534AU);
  for (const char c : json)
    out.push_back(static_cast<std::byte>(c));
  putLe32(out, static_cast<std::uint32_t>(bin.size()));
  putLe32(out, 0x004E4942U);
  out.insert(out.end(), bin.begin(), bin.end());
  return out;
}

// The wrapping of the Draco Adapter as the Draco decoder of the glTF Adapter, exactly as the
// architecture page shows it: the request and result are Asset types, so the callable only
// forwards.
struct DracoDecoder {
  auto operator()(const asset::CompressedMeshRequest &request) const
      -> terreate::Result<asset::CompressedMeshResult> {
    return dr::decodeDracoMesh(request);
  }
};

// A callable that returns what the test says, for the checks of the glTF side.
struct FakeDecoder {
  asset::CompressedMeshResult result{};
  bool throws = false;
  mutable int calls = 0;
  auto operator()(const asset::CompressedMeshRequest &request) const
      -> terreate::Result<asset::CompressedMeshResult> {
    ++calls;
    if (throws)
      throw std::runtime_error("boom");
    (void)request;
    return result;
  }
};

// What a test changes in the GLB.
struct Variant {
  std::string mode = "4";
  bool required = true;
  bool used = true;
  int position_count = 4;
  int normal_count = 4;
  int index_count = 6;
  bool with_indices = true;
  bool with_buffer_view = true;
  std::string draco_attributes = R"("POSITION":0,"TEXCOORD_0":1,"NORMAL":2)";
  bool with_color = false; // COLOR_0 outside the Draco data, read from an accessor
  Bytes drc = bytesOf(draco_fixtures::quad_float);
};

Bytes glbOf(const Variant &v) {
  Bytes bin = v.drc;
  while (bin.size() % 4 != 0)
    bin.push_back(std::byte{0});
  const std::size_t color_offset = bin.size();
  if (v.with_color) {
    for (int vertex = 0; vertex < 4; ++vertex) {
      const float rgba[4] = {static_cast<float>(vertex) / 4.0F, 0.5F, 0.25F, 1.0F};
      Bytes raw(sizeof rgba);
      std::memcpy(raw.data(), rgba, sizeof rgba);
      bin.insert(bin.end(), raw.begin(), raw.end());
    }
  }
  std::string json = R"({"asset":{"version":"2.0"},)";
  if (v.used)
    json += R"("extensionsUsed":["KHR_draco_mesh_compression"],)";
  if (v.required)
    json += R"("extensionsRequired":["KHR_draco_mesh_compression"],)";
  json += R"("scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"primitives":[{)";
  json += R"("attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2)";
  if (v.with_color)
    json += R"(,"COLOR_0":4)";
  json += "}";
  if (v.with_indices)
    json += R"(,"indices":3)";
  json += R"(,"mode":)" + v.mode;
  json += R"(,"extensions":{"KHR_draco_mesh_compression":{)";
  if (v.with_buffer_view)
    json += R"("bufferView":0,)";
  json += R"("attributes":{)" + v.draco_attributes + "}}}}]}],";
  json += R"("accessors":[{"componentType":5126,"count":)" + std::to_string(v.position_count) +
          R"(,"type":"VEC3"},{"componentType":5126,"count":)" + std::to_string(v.normal_count) +
          R"(,"type":"VEC3"},{"componentType":5126,"count":4,"type":"VEC2"},)" +
          R"({"componentType":5123,"count":)" + std::to_string(v.index_count) +
          R"(,"type":"SCALAR"})";
  if (v.with_color)
    json += R"(,{"bufferView":1,"componentType":5126,"count":4,"type":"VEC4"})";
  json += "],";
  json += R"("bufferViews":[{"buffer":0,"byteLength":)" + std::to_string(v.drc.size()) + "}";
  if (v.with_color)
    json += R"(,{"buffer":0,"byteOffset":)" + std::to_string(color_offset) + R"(,"byteLength":64})";
  json += R"(],"buffers":[{"byteLength":)" + std::to_string(bin.size()) + "}]}";
  return makeGlb(json, bin);
}

gltf::GltfDecodeResult mustDecode(const terreate::Result<gltf::GltfDecodeResult> &result,
                                  const char *message, bool &ok) {
  ok = check(result.has_value(), message);
  return ok ? *result : gltf::GltfDecodeResult{};
}

bool failedWith(const terreate::Result<gltf::GltfDecodeResult> &result, std::error_code code,
                const char *message) {
  if (!check(!result.has_value(), message))
    return false;
  const bool same = result.error().code() == code;
  if (!same)
    std::fprintf(stderr, "%s: expected %s, got %s: %s (%s)\n", test_name, code.message().c_str(),
                 result.error().code().message().c_str(), result.error().detail().c_str(), message);
  return check(same, message);
}

terreate::Result<gltf::GltfDecodeResult> decode(const Bytes &glb, gltf::DracoDecoderView draco,
                                                const gltf::GltfDecodeOptions &options = {}) {
  return gltf::decodeGltf(asset::DecodeInput{glb, asset::makeSourceIdentity("m.glb")}, {}, {},
                          options, draco);
}

bool hasUnsupported(const asset::ModelData &model, std::string_view kind, std::string_view name) {
  return std::ranges::any_of(model.unsupported, [&](const asset::UnsupportedFeature &feature) {
    return feature.kind == kind && feature.name == name;
  });
}

bool hasDiagnostic(const gltf::GltfDecodeResult &result, std::string_view code) {
  return std::ranges::any_of(result.diagnostics,
                             [&](const asset::DecodeDiagnostic &d) { return d.code == code; });
}

// ---------------------------------------------------------------------------------------

void decodesFixtureGlb() {
  DracoDecoder wrapper;
  const auto draco = gltf::DracoDecoderView::bind(wrapper);
  check(static_cast<bool>(draco), "a bound view is true");
  check(!static_cast<bool>(gltf::DracoDecoderView{}), "an unbound view is false");

  const Bytes glb = bytesOf(draco_fixtures::glb_quad_float);
  bool ok = false;
  const auto result = mustDecode(decode(glb, draco), "the Draco GLB decodes with a decoder", ok);
  if (!ok)
    return;
  check(asset::validate(result.model).has_value(), "the model validates");
  if (!check(result.model.meshes.size() == 1 && result.model.primitives.size() == 1,
             "one mesh with one primitive"))
    return;
  const asset::MeshData &mesh = result.model.meshes[0];
  check(mesh.vertexCount() == 4 && mesh.indexCount() == 6, "4 vertices and 6 indices");
  check(mesh.topology == asset::PrimitiveTopology::triangle_list, "a triangle list");
  check(mesh.attributes.size() == 3, "position, normal and texcoord");
  check(mesh.bounds.has_value(), "the bounds were computed from the decoded positions");
  check(!hasUnsupported(result.model, "extension", "KHR_draco_mesh_compression"),
        "the extension is not reported unsupported while a decoder is bound");
  check(!hasUnsupported(result.model, "compression", "KHR_draco_mesh_compression"),
        "the primitive is not reported skipped");
  check(hasDiagnostic(result, "gltf.draco.decoded"), "the decode is noted");
  check(std::ranges::find(result.native.extensions_used, "KHR_draco_mesh_compression") !=
            result.native.extensions_used.end(),
        "extensionsUsed is kept in the source info");

  // Deterministic.
  const auto again = decode(glb, draco);
  check(again.has_value() && again->model.meshes[0].attributes[0].data == mesh.attributes[0].data &&
            again->model.meshes[0].indices == mesh.indices,
        "decoding twice gives the same geometry");
}

void withoutDecoder() {
  const auto code = [](gltf::GltfDecodeError e) { return gltf::make_error_code(e); };
  // Required and no decoder: refused, naming the extension.
  const Bytes glb = bytesOf(draco_fixtures::glb_quad_float);
  const auto refused = decode(glb, {});
  if (failedWith(refused, code(gltf::GltfDecodeError::unsupported_required_extension),
                 "a required Draco extension without a decoder is refused"))
    check(refused.error().detail().find("KHR_draco_mesh_compression") != std::string::npos,
          "the detail names the extension");

  // Used but not required, and no decoder: the primitive is skipped and reported, as before.
  Variant optional;
  optional.required = false;
  bool ok = false;
  const auto result = mustDecode(decode(glbOf(optional), {}), "an optional Draco file loads", ok);
  if (ok) {
    check(asset::validate(result.model).has_value(), "the model validates");
    check(result.model.primitives.empty(), "the compressed primitive is skipped");
    check(hasUnsupported(result.model, "compression", "KHR_draco_mesh_compression"),
          "the skipped primitive is reported");
    check(hasUnsupported(result.model, "extension", "KHR_draco_mesh_compression"),
          "the extension is reported unsupported");
  }
}

void mismatches() {
  DracoDecoder wrapper;
  const auto draco = gltf::DracoDecoderView::bind(wrapper);
  const auto code = [](gltf::GltfDecodeError e) { return gltf::make_error_code(e); };
  const auto mismatch = code(gltf::GltfDecodeError::draco_mismatch);

  Variant positions;
  positions.position_count = 5;
  failedWith(decode(glbOf(positions), draco), mismatch, "a position accessor count that differs");
  Variant normals;
  normals.normal_count = 3;
  failedWith(decode(glbOf(normals), draco), mismatch, "a normal accessor count that differs");
  Variant indices;
  indices.index_count = 7;
  failedWith(decode(glbOf(indices), draco), mismatch, "an index accessor count that differs");
  Variant no_indices;
  no_indices.with_indices = false;
  failedWith(decode(glbOf(no_indices), draco), mismatch, "a Draco primitive without indices");
  Variant no_view;
  no_view.with_buffer_view = false;
  failedWith(decode(glbOf(no_view), draco), code(gltf::GltfDecodeError::malformed_gltf),
             "no compressed buffer view (the parser rejects the extension without one)");
  Variant no_position;
  no_position.draco_attributes = R"("TEXCOORD_0":1,"NORMAL":2)";
  failedWith(decode(glbOf(no_position), draco), mismatch, "no POSITION in the Draco attributes");
  Variant stranger;
  stranger.draco_attributes = R"("POSITION":0,"COLOR_3":1)";
  failedWith(decode(glbOf(stranger), draco), mismatch,
             "a Draco attribute name that the primitive does not have");
  Variant missing_id;
  missing_id.draco_attributes = R"("POSITION":0,"TEXCOORD_0":1,"NORMAL":3)";
  failedWith(decode(glbOf(missing_id), draco),
             dr::make_error_code(dr::DracoDecodeError::missing_attribute),
             "a Draco id that is not in the data is the Draco Adapter's error, unchanged");
  Variant swapped;
  swapped.draco_attributes = R"("POSITION":0,"NORMAL":1,"TEXCOORD_0":2)";
  failedWith(decode(glbOf(swapped), draco),
             dr::make_error_code(dr::DracoDecodeError::invalid_attribute),
             "ids that give an attribute the wrong shape");
}

void modes() {
  DracoDecoder wrapper;
  const auto draco = gltf::DracoDecoderView::bind(wrapper);
  for (const char *mode : {"5", "6", "1", "0"}) {
    Variant variant;
    variant.mode = mode;
    bool ok = false;
    const auto result =
        mustDecode(decode(glbOf(variant), draco), "a Draco primitive in another mode loads", ok);
    if (ok) {
      check(result.model.primitives.empty(), "the primitive is skipped, nothing is guessed");
      check(hasUnsupported(result.model, "compression", "KHR_draco_mesh_compression"),
            "and reported unsupported");
      check(asset::validate(result.model).has_value(), "the model still validates");
    }
  }
}

void uncompressedAttributeAlongside() {
  DracoDecoder wrapper;
  const auto draco = gltf::DracoDecoderView::bind(wrapper);
  Variant variant;
  variant.with_color = true;
  bool ok = false;
  const auto result = mustDecode(decode(glbOf(variant), draco),
                                 "an attribute outside the Draco data is read as usual", ok);
  if (!ok)
    return;
  check(asset::validate(result.model).has_value(), "the model validates");
  const asset::MeshData &mesh = result.model.meshes[0];
  const asset::AttributeStream *color =
      mesh.find(asset::AttributeKey{asset::AttributeSemantic::color, 0, {}});
  check(color != nullptr && color->count == 4 && color->components() == 4,
        "COLOR_0 comes from its accessor");
  check(mesh.attributes.size() == 4, "all four streams");

  // The accessor of that attribute must still agree with the decoded vertex count.
  variant.drc = bytesOf(draco_fixtures::cube_quantized);
  failedWith(decode(glbOf(variant), draco),
             gltf::make_error_code(gltf::GltfDecodeError::draco_mismatch),
             "the cube has 24 points, the accessors say 4");
}

void decoderMisbehaves() {
  const Bytes glb = bytesOf(draco_fixtures::glb_quad_float);
  asset::CompressedMeshResult good;
  {
    DracoDecoder wrapper;
    Variant variant;
    asset::CompressedMeshRequest request;
    const Bytes drc = variant.drc;
    request.input = asset::DecodeInput{drc, asset::makeSourceIdentity("x")};
    request.attributes = {
        {asset::AttributeKey{asset::AttributeSemantic::position, 0, {}}, 0, "POSITION"},
        {asset::AttributeKey{asset::AttributeSemantic::normal, 0, {}}, 2, "NORMAL"},
        {asset::AttributeKey{asset::AttributeSemantic::texcoord, 0, {}}, 1, "TEXCOORD_0"}};
    auto decoded = wrapper(request);
    if (!check(decoded.has_value(), "the helper decode works"))
      return;
    good = std::move(*decoded);
  }
  const auto mismatch = gltf::make_error_code(gltf::GltfDecodeError::draco_mismatch);

  {
    FakeDecoder fake;
    fake.result = good;
    const auto view = gltf::DracoDecoderView::bind(fake);
    check(decode(glb, view).has_value() && fake.calls == 1, "a well-behaved fake decodes");
  }
  {
    FakeDecoder fake;
    fake.result = good;
    fake.result.mesh.indices = std::vector<std::uint16_t>{0, 1, 9, 0, 2, 3};
    failedWith(decode(glb, gltf::DracoDecoderView::bind(fake)), mismatch,
               "a decoded index that is not a vertex");
  }
  {
    FakeDecoder fake;
    fake.result = good;
    fake.result.mesh.topology = asset::PrimitiveTopology::triangle_strip;
    failedWith(decode(glb, gltf::DracoDecoderView::bind(fake)), mismatch,
               "a decoded mesh that is not a triangle list");
  }
  {
    FakeDecoder fake;
    fake.result = good;
    fake.result.mesh.attributes.erase(fake.result.mesh.attributes.begin() + 1);
    failedWith(decode(glb, gltf::DracoDecoderView::bind(fake)), mismatch,
               "a decoded mesh that lacks a requested stream");
  }
  {
    FakeDecoder fake;
    fake.result = good;
    fake.result.mesh.attributes[2].data.pop_back();
    failedWith(decode(glb, gltf::DracoDecoderView::bind(fake)), mismatch,
               "a stream whose data size is not its count");
  }
  {
    FakeDecoder fake;
    fake.result = good;
    fake.result.mesh.indices = std::vector<std::uint16_t>{0, 1, 2, 0, 2};
    failedWith(decode(glb, gltf::DracoDecoderView::bind(fake)), mismatch,
               "an index count that is not a whole number of triangles");
  }
  {
    FakeDecoder fake;
    fake.throws = true;
    failedWith(decode(glb, gltf::DracoDecoderView::bind(fake)),
               gltf::make_error_code(gltf::GltfDecodeError::draco_decoder_failed),
               "an exception from the decoder");
  }
  {
    FakeDecoder fake;
    fake.result = good;
    fake.result.diagnostics.push_back(asset::DecodeDiagnostic{
        asset::DecodeSeverity::warning, "fake.note", "from the decoder", {}});
    fake.result.unsupported.push_back(asset::UnsupportedFeature{"fake-kind", "fake", "detail"});
    bool ok = false;
    const auto result = mustDecode(decode(glb, gltf::DracoDecoderView::bind(fake)),
                                   "a decoder's notes are accepted", ok);
    if (ok) {
      check(hasDiagnostic(result, "fake.note"), "the decoder's diagnostic is forwarded");
      check(hasUnsupported(result.model, "fake-kind", "fake"),
            "the decoder's unsupported entry is forwarded");
    }
  }
}

void limits() {
  DracoDecoder wrapper;
  const auto draco = gltf::DracoDecoderView::bind(wrapper);
  const Bytes glb = bytesOf(draco_fixtures::glb_quad_float);
  const auto limit = dr::make_error_code(dr::DracoDecodeError::limit_exceeded);

  gltf::GltfDecodeOptions few_indices;
  few_indices.compressed_mesh_limits.max_indices = 3;
  failedWith(decode(glb, draco, few_indices), limit,
             "the glTF option reaches the Draco decoder's limits");
  gltf::GltfDecodeOptions few_bytes;
  few_bytes.max_decoded_bytes = 64;
  const auto result = decode(glb, draco, few_bytes);
  check(!result.has_value(), "max_decoded_bytes also bounds the Draco decode");
  gltf::GltfDecodeOptions small_input;
  small_input.limits.max_input_bytes = 100;
  check(!decode(glb, draco, small_input).has_value(), "the input size limit applies");
}

// Every truncation and a byte flip at every position of the whole GLB, with the Draco decoder
// bound: never a crash, and a valid model or an error each time.
void hostileGlb() {
  DracoDecoder wrapper;
  const auto draco = gltf::DracoDecoderView::bind(wrapper);
  gltf::GltfDecodeOptions options;
  options.compressed_mesh_limits.max_vertices = 1024;
  options.compressed_mesh_limits.max_indices = 3072;
  options.compressed_mesh_limits.max_decoded_bytes = 4ULL * 1024 * 1024;
  options.max_decoded_bytes = 8ULL * 1024 * 1024;
  const Bytes glb = bytesOf(draco_fixtures::glb_quad_float);
  std::size_t runs = 0;
  const auto judge = [&](const Bytes &input) {
    const auto result = decode(input, draco, options);
    ++runs;
    check(!result.has_value() || asset::validate(result->model).has_value(),
          "a corrupt GLB fails with an error or decodes to a valid model");
  };
  for (std::size_t length = 0; length < glb.size(); ++length)
    judge(Bytes(glb.begin(), glb.begin() + static_cast<std::ptrdiff_t>(length)));
  for (std::size_t position = 0; position < glb.size(); ++position) {
    for (const std::uint8_t mask : {std::uint8_t{0x01}, std::uint8_t{0x80}, std::uint8_t{0xFF}}) {
      Bytes flipped = glb;
      flipped[position] =
          static_cast<std::byte>(static_cast<std::uint8_t>(flipped[position]) ^ mask);
      judge(flipped);
    }
  }
  check(runs > 1000, "the hostile loops ran");
}

} // namespace

int main() {
  try {
    decodesFixtureGlb();
    withoutDecoder();
    mismatches();
    modes();
    uncompressedAttributeAlongside();
    decoderMisbehaves();
    limits();
    hostileGlb();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s: assertion=FAIL: unexpected exception: %s\n", test_name, error.what());
    return EXIT_FAILURE;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: gltf-draco=PASS\n", test_name);
  return EXIT_SUCCESS;
}
