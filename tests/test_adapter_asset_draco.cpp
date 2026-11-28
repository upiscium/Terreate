// #475: the Draco Adapter decodes in-memory Draco meshes into a MeshData. CPU-only: it links the
// Adapter (and so Asset) alone, with no Vulkan, no Graphics, no file system and no OS-, compiler-
// or linker-specific mechanism. The fixtures are real draco_encoder output embedded as byte
// arrays (tests/draco_fixtures.hpp, made by tests/tools/make_draco_fixtures.py).
#include <terreate/adapter/asset_draco/decoder.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "draco_fixtures.hpp"

namespace {
namespace asset = terreate::asset;
namespace dr = terreate::adapter::asset_draco;

const char *test_name = "adapter.asset_draco";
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

asset::AttributeKey key(asset::AttributeSemantic semantic, std::uint32_t set = 0) {
  return asset::AttributeKey{semantic, set, {}};
}

// TEXCOORD 2 (their Draco unique ids).
std::vector<asset::CompressedMeshAttribute> allAttributes() {
  return {{key(asset::AttributeSemantic::position), 0, "POSITION"},
          {key(asset::AttributeSemantic::normal), 2, "NORMAL"},
          {key(asset::AttributeSemantic::texcoord), 1, "TEXCOORD_0"}};
}

asset::CompressedMeshRequest requestFor(const Bytes &bytes,
                                        std::vector<asset::CompressedMeshAttribute> attributes) {
  asset::CompressedMeshRequest request;
  request.input = asset::DecodeInput{bytes, asset::makeSourceIdentity("fixture.drc")};
  request.attributes = std::move(attributes);
  return request;
}

bool failedWith(const terreate::Result<asset::CompressedMeshResult> &result, std::error_code code,
                const char *message) {
  if (!check(!result.has_value(), message))
    return false;
  const bool same = result.error().code() == code;
  if (!same)
    std::fprintf(stderr, "%s: expected %s, got %s: %s (%s)\n", test_name, code.message().c_str(),
                 result.error().code().message().c_str(), result.error().detail().c_str(), message);
  return check(same, message);
}

std::vector<float> floatsOf(const asset::MeshData &mesh, const asset::AttributeKey &wanted) {
  const asset::AttributeStream *stream = mesh.find(wanted);
  if (stream == nullptr)
    return {};
  auto values = stream->toFloats();
  return values ? *values : std::vector<float>{};
}

// The vertex tuples of one stream as a set (a Draco decode may reorder the points).
std::set<std::vector<float>> tuplesOf(const asset::MeshData &mesh,
                                      const asset::AttributeKey &wanted) {
  std::set<std::vector<float>> out;
  const asset::AttributeStream *stream = mesh.find(wanted);
  if (stream == nullptr)
    return out;
  const std::vector<float> values = floatsOf(mesh, wanted);
  const std::size_t width = stream->components();
  for (std::size_t i = 0; i + width <= values.size(); i += width)
    out.insert(std::vector<float>(values.begin() + static_cast<std::ptrdiff_t>(i),
                                  values.begin() + static_cast<std::ptrdiff_t>(i + width)));
  return out;
}

bool nearly(float a, float b, float tolerance) { return std::fabs(a - b) <= tolerance; }

bool hasDiagnostic(const asset::CompressedMeshResult &result, const char *code) {
  return std::ranges::any_of(result.diagnostics,
                             [&](const asset::DecodeDiagnostic &d) { return d.code == code; });
}

// ---------------------------------------------------------------------------------------

void headers() {
  const Bytes triangle = bytesOf(draco_fixtures::triangle_sequential);
  const auto sequential = dr::inspectDracoHeader(triangle);
  if (check(sequential.has_value(), "the sequential triangle's header is read")) {
    check(sequential->method == dr::DracoMethod::sequential && sequential->faces == 1 &&
              sequential->points == 3 && sequential->version_major == 2,
          "sequential header: 1 triangle, 3 points, bitstream 2.x");
  }
  const Bytes quad = bytesOf(draco_fixtures::quad_float);
  const auto edgebreaker = dr::inspectDracoHeader(quad);
  if (check(edgebreaker.has_value(), "the edgebreaker quad's header is read")) {
    check(edgebreaker->method == dr::DracoMethod::edgebreaker && edgebreaker->faces == 2 &&
              edgebreaker->points == 4,
          "edgebreaker header: 2 triangles, 4 encoded vertices");
  }
  const Bytes cube = bytesOf(draco_fixtures::cube_quantized);
  const auto cube_header = dr::inspectDracoHeader(cube);
  if (check(cube_header.has_value(), "the cube's header is read")) {
    check(cube_header->faces == 12 && cube_header->points == 8,
          "the cube declares 12 triangles and 8 encoded vertices (24 points once decoded)");
  }

  const auto code = [](dr::DracoDecodeError e) { return dr::make_error_code(e); };
  const auto expect = [&](const Bytes &bytes, dr::DracoDecodeError error, const char *message) {
    const auto result = dr::inspectDracoHeader(bytes);
    if (check(!result.has_value(), message))
      check(result.error().code() == code(error), message);
  };
  expect({}, dr::DracoDecodeError::malformed_draco, "an empty input is malformed");
  Bytes wrong_magic = quad;
  wrong_magic[0] = std::byte{'X'};
  expect(wrong_magic, dr::DracoDecodeError::malformed_draco, "a wrong magic is malformed");
  Bytes point_cloud = quad;
  point_cloud[7] = std::byte{0};
  expect(point_cloud, dr::DracoDecodeError::unsupported_draco, "a point cloud is unsupported");
  Bytes old_version = quad;
  old_version[5] = std::byte{1};
  expect(old_version, dr::DracoDecodeError::unsupported_draco, "bitstream 1.x is unsupported");
  Bytes new_version = quad;
  new_version[6] = std::byte{9};
  expect(new_version, dr::DracoDecodeError::unsupported_draco,
         "a newer minor version is unsupported");
  Bytes metadata = quad;
  metadata[10] = std::byte{0x80};
  expect(metadata, dr::DracoDecodeError::unsupported_draco, "geometry metadata is unsupported");
  Bytes method = quad;
  method[8] = std::byte{7};
  expect(method, dr::DracoDecodeError::unsupported_draco, "an unknown method is unsupported");
  expect(Bytes(quad.begin(), quad.begin() + 12), dr::DracoDecodeError::malformed_draco,
         "counts cut off are malformed");
  expect(Bytes(quad.begin(), quad.begin() + 8), dr::DracoDecodeError::malformed_draco,
         "a cut header is malformed");
}

void decodesTriangle() {
  const Bytes bytes = bytesOf(draco_fixtures::triangle_sequential);
  const auto result = dr::decodeDracoMesh(
      requestFor(bytes, {{key(asset::AttributeSemantic::position), 0, "POSITION"}}));
  if (!check(result.has_value(), "the sequential triangle decodes"))
    return;
  const asset::MeshData &mesh = result->mesh;
  check(asset::validate(mesh).has_value(), "the decoded mesh validates");
  check(mesh.topology == asset::PrimitiveTopology::triangle_list, "it is a triangle list");
  check(mesh.vertexCount() == 3 && mesh.indexCount() == 3, "3 vertices, 3 indices");
  check(mesh.indexType() == asset::IndexType::uint16, "few points give 16-bit indices");
  const std::set<std::vector<float>> expected{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
  check(tuplesOf(mesh, key(asset::AttributeSemantic::position)) == expected,
        "the unquantized positions are exact");
  check(mesh.attributes.size() == 1, "only the requested attribute is returned");
  check(hasDiagnostic(*result, "draco.attribute.not_requested") == false,
        "nothing was left unrequested");
}

void decodesQuad() {
  const Bytes bytes = bytesOf(draco_fixtures::quad_float);
  const auto result = dr::decodeDracoMesh(requestFor(bytes, allAttributes()));
  if (!check(result.has_value(), "the float quad decodes"))
    return;
  const asset::MeshData &mesh = result->mesh;
  check(asset::validate(mesh).has_value(), "the decoded mesh validates");
  check(mesh.vertexCount() == 4 && mesh.indexCount() == 6, "4 vertices, 6 indices");
  check(mesh.attributes.size() == 3, "position, normal and texcoord");
  check(tuplesOf(mesh, key(asset::AttributeSemantic::position)) ==
            std::set<std::vector<float>>{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}},
        "the positions are exact");
  check(tuplesOf(mesh, key(asset::AttributeSemantic::texcoord)) ==
            std::set<std::vector<float>>{{0, 0}, {1, 0}, {1, 1}, {0, 1}},
        "the texture coordinates are exact");
  check(tuplesOf(mesh, key(asset::AttributeSemantic::normal)) ==
            std::set<std::vector<float>>{{0, 0, 1}},
        "every normal is +Z");
  // A position and its texture coordinate stay together after the decode.
  const auto positions = floatsOf(mesh, key(asset::AttributeSemantic::position));
  const auto uvs = floatsOf(mesh, key(asset::AttributeSemantic::texcoord));
  bool paired = positions.size() == 12 && uvs.size() == 8;
  for (std::size_t v = 0; paired && v < 4; ++v)
    paired = positions[v * 3] == uvs[v * 2] && positions[v * 3 + 1] == uvs[v * 2 + 1];
  check(paired, "each vertex keeps its own texture coordinate");

  // Only some attributes.
  const auto only = dr::decodeDracoMesh(
      requestFor(bytes, {{key(asset::AttributeSemantic::position), 0, "POSITION"},
                         {key(asset::AttributeSemantic::texcoord), 1, "TEXCOORD_0"}}));
  if (check(only.has_value(), "a subset of the attributes decodes")) {
    check(only->mesh.attributes.size() == 2, "two streams");
    check(hasDiagnostic(*only, "draco.attribute.not_requested"),
          "the attribute that was not requested is noted");
  }
  // A texture coordinate set number other than 0 is only a key.
  const auto set_one = dr::decodeDracoMesh(
      requestFor(bytes, {{key(asset::AttributeSemantic::position), 0, "POSITION"},
                         {key(asset::AttributeSemantic::texcoord, 1), 1, "TEXCOORD_1"}}));
  check(set_one.has_value() &&
            set_one->mesh.find(key(asset::AttributeSemantic::texcoord, 1)) != nullptr,
        "the key of a stream is the requested one");
}

void decodesQuantized() {
  const Bytes bytes = bytesOf(draco_fixtures::quad_quantized);
  const auto result = dr::decodeDracoMesh(requestFor(bytes, allAttributes()));
  if (!check(result.has_value(), "the quantized quad decodes"))
    return;
  const asset::MeshData &mesh = result->mesh;
  check(asset::validate(mesh).has_value(), "it validates");
  check(mesh.vertexCount() == 4, "4 vertices");
  const auto positions = floatsOf(mesh, key(asset::AttributeSemantic::position));
  bool close = positions.size() == 12;
  for (const float value : positions)
    close = close && (nearly(value, 0.0F, 0.01F) || nearly(value, 1.0F, 0.01F));
  check(close, "dequantized positions are within the quantization step of the originals");
  const auto normals = floatsOf(mesh, key(asset::AttributeSemantic::normal));
  bool normal_ok = normals.size() == 12;
  for (std::size_t v = 0; normal_ok && v < 4; ++v)
    normal_ok = nearly(normals[v * 3 + 2], 1.0F, 0.05F) && nearly(normals[v * 3], 0.0F, 0.05F);
  check(normal_ok, "dequantized normals are +Z within the quantization step");
  check(hasDiagnostic(*result, "draco.attribute.dequantized"),
        "the dequantization is reported in a diagnostic");
  check(result->unsupported.empty(), "nothing is reported unsupported");
}

void decodesCube() {
  const Bytes bytes = bytesOf(draco_fixtures::cube_quantized);
  const auto result = dr::decodeDracoMesh(requestFor(bytes, allAttributes()));
  if (!check(result.has_value(), "the cube decodes"))
    return;
  const asset::MeshData &mesh = result->mesh;
  check(asset::validate(mesh).has_value(), "the cube validates");
  check(mesh.vertexCount() == 24 && mesh.indexCount() == 36,
        "24 points (seams duplicate the 8 corners) and 36 indices");
  const auto normals = floatsOf(mesh, key(asset::AttributeSemantic::normal));
  bool unit = normals.size() == 72;
  for (std::size_t v = 0; unit && v < 24; ++v) {
    const float length =
        std::sqrt(normals[v * 3] * normals[v * 3] + normals[v * 3 + 1] * normals[v * 3 + 1] +
                  normals[v * 3 + 2] * normals[v * 3 + 2]);
    unit = nearly(length, 1.0F, 0.05F);
  }
  check(unit, "dequantized cube normals have unit length");
  const auto positions = floatsOf(mesh, key(asset::AttributeSemantic::position));
  check(std::ranges::all_of(positions, [](float v) { return std::fabs(v) <= 1.01F; }),
        "positions stay within the cube");
}

void determinism() {
  for (const Bytes &bytes :
       {bytesOf(draco_fixtures::cube_quantized), bytesOf(draco_fixtures::quad_float)}) {
    const auto a = dr::decodeDracoMesh(requestFor(bytes, allAttributes()));
    const auto b = dr::decodeDracoMesh(requestFor(bytes, allAttributes()));
    bool same =
        a.has_value() && b.has_value() && a->mesh.attributes.size() == b->mesh.attributes.size();
    if (same) {
      for (std::size_t i = 0; i < a->mesh.attributes.size(); ++i)
        same = same && a->mesh.attributes[i].data == b->mesh.attributes[i].data;
      same = same && a->mesh.indices == b->mesh.indices;
    }
    check(same, "decoding twice gives identical streams and indices");
  }
}

void requestErrors() {
  const Bytes bytes = bytesOf(draco_fixtures::quad_float);
  const auto code = [](dr::DracoDecodeError e) { return dr::make_error_code(e); };

  auto strip = requestFor(bytes, allAttributes());
  strip.topology = asset::PrimitiveTopology::triangle_strip;
  failedWith(dr::decodeDracoMesh(strip), code(dr::DracoDecodeError::unsupported_draco),
             "a topology other than a triangle list is refused");

  auto twice = requestFor(bytes, allAttributes());
  twice.attributes.push_back({key(asset::AttributeSemantic::texcoord, 1), 1, "TEXCOORD_1"});
  failedWith(dr::decodeDracoMesh(twice), code(dr::DracoDecodeError::missing_attribute),
             "the same id requested twice is refused");

  failedWith(dr::decodeDracoMesh(
                 requestFor(bytes, {{key(asset::AttributeSemantic::position), 0, "POSITION"},
                                    {key(asset::AttributeSemantic::color), 99, "COLOR_0"}})),
             code(dr::DracoDecodeError::missing_attribute), "an id that is not in the data");

  failedWith(dr::decodeDracoMesh(
                 requestFor(bytes, {{key(asset::AttributeSemantic::position), 0, "POSITION"},
                                    {key(asset::AttributeSemantic::texcoord), 2, "TEXCOORD_0"}})),
             code(dr::DracoDecodeError::invalid_attribute),
             "a 3-component attribute cannot be a texture coordinate");

  auto small_input = requestFor(bytes, allAttributes());
  small_input.limits.max_input_bytes = 10;
  failedWith(dr::decodeDracoMesh(small_input),
             asset::make_error_code(asset::DecodeError::input_too_large),
             "the input size limit is the shared Asset error");

  // Limits, each before decoding: the header declares 2 triangles, 4 vertices.
  auto few_indices = requestFor(bytes, allAttributes());
  few_indices.geometry_limits.max_indices = 5;
  failedWith(dr::decodeDracoMesh(few_indices), code(dr::DracoDecodeError::limit_exceeded),
             "too many indices declared");
  auto few_vertices = requestFor(bytes, allAttributes());
  few_vertices.geometry_limits.max_vertices = 3;
  failedWith(dr::decodeDracoMesh(few_vertices), code(dr::DracoDecodeError::limit_exceeded),
             "too many vertices declared");
  auto few_bytes = requestFor(bytes, allAttributes());
  few_bytes.geometry_limits.max_decoded_bytes = 100;
  failedWith(dr::decodeDracoMesh(few_bytes), code(dr::DracoDecodeError::limit_exceeded),
             "the connectivity estimate exceeds the byte limit before decoding");
  auto few_attribute_bytes = requestFor(bytes, allAttributes());
  few_attribute_bytes.geometry_limits.max_decoded_bytes = 500;
  failedWith(dr::decodeDracoMesh(few_attribute_bytes), code(dr::DracoDecodeError::limit_exceeded),
             "the attribute estimate exceeds the byte limit before attribute data is allocated");
  auto few_attributes = requestFor(bytes, allAttributes());
  few_attributes.geometry_limits.max_attributes = 2;
  failedWith(dr::decodeDracoMesh(few_attributes), code(dr::DracoDecodeError::limit_exceeded),
             "the data has 3 attributes, the limit is 2");
  auto exact = requestFor(bytes, allAttributes());
  exact.geometry_limits.max_attributes = 3;
  exact.geometry_limits.max_indices = 6;
  exact.geometry_limits.max_vertices = 4;
  check(dr::decodeDracoMesh(exact).has_value(), "limits equal to the counts are allowed");
}

// A header that declares counts, followed by nothing: the limits must stop it before Draco is
// asked to allocate anything for them.
Bytes lyingHeader(std::uint8_t method, std::uint8_t minor, const std::vector<std::uint8_t> &tail) {
  Bytes out;
  for (const char c : {'D', 'R', 'A', 'C', 'O'})
    out.push_back(static_cast<std::byte>(c));
  for (const std::uint8_t b :
       {std::uint8_t{2}, minor, std::uint8_t{1}, method, std::uint8_t{0}, std::uint8_t{0}})
    out.push_back(static_cast<std::byte>(b));
  for (const std::uint8_t b : tail)
    out.push_back(static_cast<std::byte>(b));
  return out;
}

void hostileCounts() {
  const auto code = [](dr::DracoDecodeError e) { return dr::make_error_code(e); };
  const std::vector<std::uint8_t> huge{0xFF, 0xFF, 0xFF, 0xFF, 0x0F}; // 2^32 - 1
  // Edgebreaker: traversal type, encoded vertices, faces.
  std::vector<std::uint8_t> tail{0};
  tail.insert(tail.end(), huge.begin(), huge.end());
  tail.insert(tail.end(), huge.begin(), huge.end());
  const Bytes huge_edgebreaker = lyingHeader(1, 2, tail);
  auto request = requestFor(huge_edgebreaker, allAttributes());
  failedWith(dr::decodeDracoMesh(request), code(dr::DracoDecodeError::limit_exceeded),
             "a huge edgebreaker count header is refused by the limits (default limits)");
  // The same with limits raised to the maximum: Draco's own sanity checks reject it, nothing
  // is allocated for the lie (the data is truncated).
  auto raised = requestFor(huge_edgebreaker, allAttributes());
  raised.geometry_limits.max_vertices = UINT64_MAX;
  raised.geometry_limits.max_indices = UINT64_MAX;
  raised.geometry_limits.max_decoded_bytes = 1024ULL * 1024;
  failedWith(dr::decodeDracoMesh(raised), code(dr::DracoDecodeError::limit_exceeded),
             "a huge count is refused by the byte estimate even with raised count limits");
  // Sequential: faces, points.
  std::vector<std::uint8_t> sequential(huge);
  sequential.insert(sequential.end(), huge.begin(), huge.end());
  const Bytes huge_sequential = lyingHeader(0, 2, sequential);
  failedWith(dr::decodeDracoMesh(requestFor(huge_sequential, allAttributes())),
             code(dr::DracoDecodeError::limit_exceeded), "a huge sequential count header");
  // Plausible counts that are not backed by data: Draco rejects the truncated stream.
  const std::vector<std::uint8_t> modest{0, 100, 100};
  const Bytes modest_lie = lyingHeader(1, 2, modest);
  const auto lie = dr::decodeDracoMesh(requestFor(modest_lie, allAttributes()));
  check(!lie.has_value(), "counts without data fail");
  // Tight limits stop a lie that is under the default limits.
  auto tight = requestFor(modest_lie, allAttributes());
  tight.geometry_limits.max_vertices = 50;
  failedWith(dr::decodeDracoMesh(tight), code(dr::DracoDecodeError::limit_exceeded),
             "100 vertices declared under a limit of 50");
  // Real data whose face count is edited to a lie under tight limits: the quad declares 2
  // triangles in byte 13.
  Bytes edited = bytesOf(draco_fixtures::quad_float);
  edited[13] = std::byte{120};
  auto lying = requestFor(edited, allAttributes());
  lying.geometry_limits.max_indices = 6;
  failedWith(dr::decodeDracoMesh(lying), code(dr::DracoDecodeError::limit_exceeded),
             "a lying face count under tight limits is refused before decoding");
}

// Every truncation and many byte flips of every fixture: never a crash, never a read outside
// the input (the sanitizers watch for that), and a named error or a valid mesh each time.
void hostileBytes() {
  asset::CompressedMeshLimits tight;
  tight.max_vertices = 1024;
  tight.max_indices = 3072;
  tight.max_attributes = 8;
  tight.max_decoded_bytes = 4ULL * 1024 * 1024;
  const std::array<std::pair<const char *, Bytes>, 4> fixtures{{
      {"triangle", bytesOf(draco_fixtures::triangle_sequential)},
      {"quad", bytesOf(draco_fixtures::quad_float)},
      {"quantized quad", bytesOf(draco_fixtures::quad_quantized)},
      {"cube", bytesOf(draco_fixtures::cube_quantized)},
  }};
  std::size_t decodes = 0;
  std::size_t successes = 0;
  const auto judge = [&](const Bytes &input, const char *what) {
    asset::CompressedMeshRequest request = requestFor(input, allAttributes());
    request.geometry_limits = tight;
    const auto result = dr::decodeDracoMesh(request);
    ++decodes;
    if (result) {
      ++successes;
      check(asset::validate(result->mesh).has_value(), what);
      return;
    }
    const std::error_category &category = result.error().code().category();
    check(category == dr::draco_decode_error_category() ||
              category == asset::decode_error_category(),
          what);
  };
  for (const auto &[name, fixture] : fixtures) {
    for (std::size_t length = 0; length < fixture.size(); ++length)
      judge(Bytes(fixture.begin(), fixture.begin() + static_cast<std::ptrdiff_t>(length)),
            "a truncated input fails with a named error or decodes to a valid mesh");
    for (std::size_t position = 0; position < fixture.size(); ++position) {
      for (const std::uint8_t mask :
           {std::uint8_t{0x01}, std::uint8_t{0x10}, std::uint8_t{0x80}, std::uint8_t{0xFF}}) {
        Bytes flipped = fixture;
        flipped[position] =
            static_cast<std::byte>(static_cast<std::uint8_t>(flipped[position]) ^ mask);
        judge(flipped, "a flipped byte fails with a named error or decodes to a valid mesh");
      }
    }
    (void)name;
  }
  check(decodes > 1000, "the hostile loops ran");
  check(successes < decodes, "most corrupt inputs are rejected");

  // The same flips with the default limits and a 16 MiB byte limit, on the real quad only:
  // bounded by the byte estimate instead of the counts.
  const Bytes quad = bytesOf(draco_fixtures::quad_float);
  for (std::size_t position = 0; position < quad.size(); ++position) {
    Bytes flipped = quad;
    flipped[position] = static_cast<std::byte>(~static_cast<std::uint8_t>(flipped[position]));
    asset::CompressedMeshRequest request = requestFor(flipped, allAttributes());
    request.geometry_limits.max_decoded_bytes = 16ULL * 1024 * 1024;
    const auto result = dr::decodeDracoMesh(request);
    check(!result.has_value() || asset::validate(result->mesh).has_value(),
          "an inverted byte never yields an invalid mesh");
  }
}

void errorCategory() {
  const auto code = dr::make_error_code(dr::DracoDecodeError::limit_exceeded);
  check(std::string{code.category().name()} == "terreate.adapter.asset_draco",
        "the category has its documented name");
  check(!code.message().empty(), "every code has a message");
  for (int value = 1; value <= 6; ++value)
    check(!std::error_code(value, dr::draco_decode_error_category()).message().empty() &&
              std::error_code(value, dr::draco_decode_error_category()).message() !=
                  "unknown Draco decode error",
          "every enumerator has its own message");
  check(std::error_code(7, dr::draco_decode_error_category()).message() ==
            "unknown Draco decode error",
        "an unknown value says so");
}

} // namespace

int main() {
  try {
    headers();
    decodesTriangle();
    decodesQuad();
    decodesQuantized();
    decodesCube();
    determinism();
    requestErrors();
    hostileCounts();
    hostileBytes();
    errorCategory();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s: assertion=FAIL: unexpected exception: %s\n", test_name, error.what());
    return EXIT_FAILURE;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: draco=PASS\n", test_name);
  return EXIT_SUCCESS;
}
