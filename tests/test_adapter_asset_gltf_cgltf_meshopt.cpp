// #476: the cgltf Adapter and the meshoptimizer Adapter composed. The glTF Adapter does not depend
// on the meshoptimizer Adapter: the application passes the meshopt decoder, and this test shows the
// wrapping that the architecture page documents. It links both Adapters (and so Asset) and
// meshoptimizer itself (for the encoder that makes the fixtures at test time): no Vulkan, no
// Graphics, no file system and no OS-, compiler- or linker-specific mechanism.
#include <terreate/adapter/asset_gltf_cgltf/decoder.hpp>
#include <terreate/adapter/asset_meshopt/decoder.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "meshopt_fixtures.hpp"

namespace {
namespace asset = terreate::asset;
namespace gltf = terreate::adapter::asset_gltf_cgltf;
namespace mo = terreate::adapter::asset_meshopt;
namespace fx = meshopt_fixtures;

const char *test_name = "adapter.asset_gltf_cgltf_meshopt";
int failures = 0;

bool check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message);
  }
  return condition;
}

using Bytes = fx::Bytes;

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

// The wrapping of the meshoptimizer Adapter as the meshopt decoder of the glTF Adapter, exactly as
// the architecture page shows it: the request and result are Asset types, so the callable only
// forwards.
struct MeshoptDecoder {
  auto operator()(const asset::MeshoptBufferRequest &request) const
      -> terreate::Result<asset::MeshoptBufferResult> {
    return mo::decodeMeshoptBuffer(request);
  }
};

// A callable that returns what the test says and records what it was asked, for the glTF side.
struct FakeDecoder {
  std::optional<terreate::Error> failure{};
  std::optional<std::size_t> wrong_size{};
  bool throws = false;
  mutable int calls = 0;
  mutable asset::MeshoptBufferRequest last{};
  auto operator()(const asset::MeshoptBufferRequest &request) const
      -> terreate::Result<asset::MeshoptBufferResult> {
    ++calls;
    last = request;
    last.input.bytes = {}; // the borrowed bytes are valid for the call only
    if (throws)
      throw std::runtime_error("boom");
    if (failure.has_value())
      return std::unexpected(*failure);
    asset::MeshoptBufferResult result;
    result.bytes.assign(
        wrong_size.value_or(static_cast<std::size_t>(request.count) * request.stride),
        std::byte{0});
    return result;
  }
};

// ---------------------------------------------------------------------------------------
// The fixture file: a 3 x 3 grid (16 vertices, 54 indices) with four meshopt streams: POSITION
// (float3), NORMAL (octahedral filter, 8 bit, accessed as normalized BYTE with stride 4, which
// needs KHR_mesh_quantization), TEXCOORD_0 (float2) and the triangle indices (16 bit). Two
// primitives share the same accessors, so each buffer view is read twice.
// ---------------------------------------------------------------------------------------

constexpr std::size_t vertex_count = 16;

struct Stream {
  Bytes raw{};        // what the buffer view holds uncompressed (the fallback copy)
  Bytes compressed{}; // the meshopt data
  std::size_t stride = 0;
  std::size_t count = 0;
  const char *mode = "ATTRIBUTES";
  const char *filter = "NONE";
};

std::vector<Stream> makeStreams() {
  std::vector<Stream> streams(4);
  const std::vector<std::uint32_t> indices = fx::gridIndices(3);

  Stream &position = streams[0];
  position.stride = 12;
  position.count = vertex_count;
  position.raw = fx::bytesOfFloats(fx::floatRamp(vertex_count * 3));
  position.compressed = fx::encodeAttributes(position.raw, {position.count, position.stride});

  Stream &normal = streams[1];
  normal.stride = 4;
  normal.count = vertex_count;
  normal.filter = "OCTAHEDRAL";
  const fx::Layout normal_layout{normal.count, normal.stride};
  const Bytes filtered =
      fx::filterEncode(fx::Filter::oct, normal_layout, 8, fx::unitVectors(vertex_count));
  normal.compressed = fx::encodeAttributes(filtered, normal_layout);
  normal.raw = filtered;
  fx::applyFilter(normal.raw, fx::Filter::oct, normal_layout);

  Stream &uv = streams[2];
  uv.stride = 8;
  uv.count = vertex_count;
  uv.raw = fx::bytesOfFloats(fx::floatRamp(vertex_count * 2));
  uv.compressed = fx::encodeAttributes(uv.raw, {uv.count, uv.stride});

  Stream &index = streams[3];
  index.stride = 2;
  index.count = indices.size();
  index.mode = "TRIANGLES";
  index.compressed = fx::encodeTriangles(indices, vertex_count);
  index.raw.assign(index.count * index.stride, std::byte{0});
  // The fallback is what the codec gives back (it may rotate the corners of a triangle).
  meshopt_decodeIndexBuffer(index.raw.data(), index.count, index.stride,
                            reinterpret_cast<const unsigned char *>(index.compressed.data()),
                            index.compressed.size());
  return streams;
}

// What a test changes in the file.
struct Variant {
  bool meshopt = true;                          // the views carry the extension
  std::string name = "EXT_meshopt_compression"; // its spelling
  bool used = true;                             // listed in extensionsUsed
  bool required = true;                         // listed in extensionsRequired
  bool zero_fallback = false;                   // the uncompressed copies are zeros
  bool absent_fallback = false;                 // the copies are in a buffer with no data
  std::size_t position_count_delta = 0;         // added to the position extension count
  std::size_t position_range_overrun = 0;       // added to the compressed byteLength
  std::size_t position_stride_override = 0;     // the extension byteStride (0: the real one)
  std::string position_mode = "ATTRIBUTES";
  bool corrupt_normals = false; // flips bytes of the compressed normals
};

std::size_t aligned(std::size_t value) { return (value + 3U) / 4U * 4U; }

Bytes glbOf(const Variant &v) {
  std::vector<Stream> streams = makeStreams();
  if (v.zero_fallback) {
    for (Stream &stream : streams)
      std::ranges::fill(stream.raw, std::byte{0});
  }
  if (v.corrupt_normals) {
    for (std::byte &b : streams[1].compressed)
      b ^= std::byte{0x5A};
  }
  Bytes bin;
  std::vector<std::size_t> raw_offset;
  std::vector<std::size_t> compressed_offset;
  if (!v.absent_fallback) {
    for (const Stream &stream : streams) {
      raw_offset.push_back(bin.size());
      bin.insert(bin.end(), stream.raw.begin(), stream.raw.end());
      bin.resize(aligned(bin.size()), std::byte{0});
    }
  } else {
    std::size_t offset = 0;
    for (const Stream &stream : streams) {
      raw_offset.push_back(offset);
      offset = aligned(offset + stream.raw.size());
    }
  }
  const std::size_t raw_total = [&] {
    std::size_t total = 0;
    for (const Stream &stream : streams)
      total = aligned(total + stream.raw.size());
    return total;
  }();
  for (const Stream &stream : streams) {
    compressed_offset.push_back(bin.size());
    bin.insert(bin.end(), stream.compressed.begin(), stream.compressed.end());
    bin.resize(aligned(bin.size()), std::byte{0});
  }

  std::string json = R"({"asset":{"version":"2.0"},"extensionsUsed":["KHR_mesh_quantization")";
  if (v.used && v.meshopt)
    json += ",\"" + v.name + "\"";
  json += "]";
  if (v.required && v.meshopt)
    json += ",\"extensionsRequired\":[\"" + v.name + "\"]";
  json += R"(,"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"primitives":[)";
  const std::string primitive =
      R"({"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3})";
  json += primitive + "," + primitive + "]}],";
  json += R"("accessors":[)"
          R"({"bufferView":0,"componentType":5126,"count":16,"type":"VEC3"},)"
          R"({"bufferView":1,"componentType":5120,"normalized":true,"count":16,"type":"VEC3"},)"
          R"({"bufferView":2,"componentType":5126,"count":16,"type":"VEC2"},)"
          R"({"bufferView":3,"componentType":5123,"count":54,"type":"SCALAR"}],)";
  json += R"("bufferViews":[)";
  for (std::size_t i = 0; i < streams.size(); ++i) {
    const Stream &s = streams[i];
    if (i != 0)
      json += ",";
    json += R"({"buffer":)" + std::string{v.absent_fallback ? "1" : "0"} + R"(,"byteOffset":)" +
            std::to_string(raw_offset[i]) + R"(,"byteLength":)" +
            std::to_string(s.count * s.stride);
    if (s.mode == std::string{"ATTRIBUTES"})
      json += R"(,"byteStride":)" + std::to_string(s.stride);
    if (v.meshopt) {
      const bool first = i == 0;
      const std::size_t ext_count = s.count + (first ? v.position_count_delta : 0);
      const std::size_t ext_stride =
          first && v.position_stride_override != 0 ? v.position_stride_override : s.stride;
      const std::string mode = first ? v.position_mode : std::string{s.mode};
      json += R"(,"extensions":{")" + v.name + R"(":{"buffer":0,"byteOffset":)" +
              std::to_string(compressed_offset[i]) + R"(,"byteLength":)" +
              std::to_string(s.compressed.size() + (first ? v.position_range_overrun : 0)) +
              R"(,"byteStride":)" + std::to_string(ext_stride) + R"(,"mode":")" + mode +
              R"(","count":)" + std::to_string(ext_count) + R"(,"filter":")" + s.filter + R"("}})";
    }
    json += "}";
  }
  json += R"(],"buffers":[{"byteLength":)" + std::to_string(bin.size()) + "}";
  if (v.absent_fallback)
    json += R"(,{"byteLength":)" + std::to_string(raw_total) + R"(,"extensions":{")" + v.name +
            R"(":{"fallback":true}}})";
  json += "]}";
  return makeGlb(json, bin);
}

// ---------------------------------------------------------------------------------------

using Result = terreate::Result<gltf::GltfDecodeResult>;

Result decode(const Bytes &glb, gltf::MeshoptDecoderView meshopt,
              const gltf::GltfDecodeOptions &options = {}) {
  return gltf::decodeGltf(asset::DecodeInput{glb, asset::makeSourceIdentity("m.glb")}, {}, {},
                          options, {}, meshopt);
}

bool failedWith(const Result &result, std::error_code code, const char *message) {
  if (!check(!result.has_value(), message))
    return false;
  const bool same = result.error().code() == code;
  if (!same)
    std::fprintf(stderr, "%s: expected %s, got %s: %s (%s)\n", test_name, code.message().c_str(),
                 result.error().code().message().c_str(), result.error().detail().c_str(), message);
  return check(same, message);
}

std::error_code code(gltf::GltfDecodeError error) { return gltf::make_error_code(error); }

bool hasUnsupported(const asset::ModelData &model, std::string_view kind, std::string_view name) {
  return std::ranges::any_of(model.unsupported, [&](const asset::UnsupportedFeature &feature) {
    return feature.kind == kind && feature.name == name;
  });
}

bool hasDiagnostic(const gltf::GltfDecodeResult &result, std::string_view diagnostic) {
  return std::ranges::any_of(
      result.diagnostics, [&](const asset::DecodeDiagnostic &d) { return d.code == diagnostic; });
}

// The geometry of the first mesh of two results is identical.
bool sameGeometry(const gltf::GltfDecodeResult &a, const gltf::GltfDecodeResult &b) {
  if (a.model.meshes.size() != b.model.meshes.size() || a.model.meshes.empty())
    return false;
  const asset::MeshData &x = a.model.meshes[0];
  const asset::MeshData &y = b.model.meshes[0];
  if (x.attributes.size() != y.attributes.size() || x.indices != y.indices ||
      x.vertexCount() != y.vertexCount())
    return false;
  for (std::size_t i = 0; i < x.attributes.size(); ++i) {
    if (x.attributes[i].data != y.attributes[i].data)
      return false;
  }
  return true;
}

// The reference: the same mesh with no meshopt data at all (plain buffer views).
gltf::GltfDecodeResult reference() {
  Variant plain;
  plain.meshopt = false;
  const Bytes glb = glbOf(plain);
  const auto result = decode(glb, {});
  if (!check(result.has_value(), "the uncompressed reference decodes"))
    return {};
  return *result;
}

// ---------------------------------------------------------------------------------------

void decodesLikeTheUncompressedFile() {
  const gltf::GltfDecodeResult plain = reference();
  check(!plain.model.meshes.empty() && plain.model.meshes[0].vertexCount() == vertex_count &&
            plain.model.meshes[0].indexCount() == 54,
        "the reference has 16 vertices and 54 indices");
  check(plain.model.primitives.size() == 2, "the reference has two primitives");

  MeshoptDecoder wrapper;
  const auto meshopt = gltf::MeshoptDecoderView::bind(wrapper);
  check(static_cast<bool>(meshopt), "a bound view is true");
  check(!static_cast<bool>(gltf::MeshoptDecoderView{}), "an unbound view is false");

  // The uncompressed copies are zeros: only the decoded bytes can give the right geometry.
  Variant zeros;
  zeros.zero_fallback = true;
  const auto result = decode(glbOf(zeros), meshopt);
  if (check(result.has_value(), "the meshopt file decodes with a decoder")) {
    check(asset::validate(result->model).has_value(), "the model validates");
    check(sameGeometry(*result, plain),
          "the decoded geometry is the uncompressed geometry, not the fallback copy");
    check(result->model.primitives.size() == 2, "both primitives are kept");
    check(!hasUnsupported(result->model, "extension", "EXT_meshopt_compression"),
          "the extension is not reported unsupported while a decoder is bound");
    check(!hasUnsupported(result->model, "compression", "EXT_meshopt_compression"),
          "the views are not reported as compressed fallbacks");
    check(hasDiagnostic(*result, "gltf.meshopt.decoded"), "the decode is noted");
    check(std::ranges::find(result->native.extensions_used, "EXT_meshopt_compression") !=
              result->native.extensions_used.end(),
          "extensionsUsed is kept in the source info");
  }

  // The fallback is not needed at all: a buffer without data is never read.
  Variant absent;
  absent.absent_fallback = true;
  const auto without = decode(glbOf(absent), meshopt);
  if (check(without.has_value(), "a file whose fallback buffer has no data decodes"))
    check(sameGeometry(*without, plain), "and gives the same geometry");

  // The KHR spelling is the same extension.
  Variant khr;
  khr.name = "KHR_meshopt_compression";
  khr.zero_fallback = true;
  const auto khr_result = decode(glbOf(khr), meshopt);
  if (check(khr_result.has_value(), "the KHR_meshopt_compression spelling decodes"))
    check(sameGeometry(*khr_result, plain) &&
              !hasUnsupported(khr_result->model, "extension", "KHR_meshopt_compression"),
          "with the same geometry and no unsupported extension");

  // Used but not required, with a decoder: also decoded.
  Variant optional;
  optional.required = false;
  optional.zero_fallback = true;
  const auto optional_result = decode(glbOf(optional), meshopt);
  if (check(optional_result.has_value(), "an optional meshopt file decodes with a decoder"))
    check(sameGeometry(*optional_result, plain), "with the same geometry");

  // Deterministic.
  const auto again = decode(glbOf(zeros), meshopt);
  check(again.has_value() && result.has_value() && sameGeometry(*again, *result),
        "decoding twice gives the same geometry");
}

void withoutDecoder() {
  const gltf::GltfDecodeResult plain = reference();

  // Required and no decoder: refused, naming the extension.
  const auto refused = decode(glbOf({}), {});
  if (failedWith(refused, code(gltf::GltfDecodeError::unsupported_required_extension),
                 "a required meshopt extension without a decoder is refused"))
    check(refused.error().detail().find("EXT_meshopt_compression") != std::string::npos,
          "the detail names the extension");
  Variant khr_required;
  khr_required.name = "KHR_meshopt_compression";
  const auto khr_refused = decode(glbOf(khr_required), {});
  if (failedWith(khr_refused, code(gltf::GltfDecodeError::unsupported_required_extension),
                 "a required KHR_meshopt_compression without a decoder is refused"))
    check(khr_refused.error().detail().find("KHR_meshopt_compression") != std::string::npos,
          "the detail names the KHR spelling");

  // Used but not required, and no decoder: the fallback data is read, as before, and the
  // compression is reported.
  Variant optional;
  optional.required = false;
  const auto result = decode(glbOf(optional), {});
  if (check(result.has_value(), "an optional meshopt file loads without a decoder")) {
    check(asset::validate(result->model).has_value(), "the model validates");
    check(sameGeometry(*result, plain), "the fallback copies give the geometry");
    check(hasUnsupported(result->model, "compression", "EXT_meshopt_compression"),
          "the compressed views are reported");
    check(hasUnsupported(result->model, "extension", "EXT_meshopt_compression"),
          "the extension is reported unsupported");
    check(!hasDiagnostic(*result, "gltf.meshopt.decoded"), "nothing was decoded");
  }

  // Without a decoder and without a fallback buffer there is nothing to read.
  Variant absent;
  absent.required = false;
  absent.absent_fallback = true;
  failedWith(decode(glbOf(absent), {}), code(gltf::GltfDecodeError::invalid_buffer),
             "no decoder and a fallback buffer without data is an invalid buffer");
}

void decoderRequests() {
  // A decoder that records the request: what the glTF Adapter asks for.
  FakeDecoder fake;
  const auto meshopt = gltf::MeshoptDecoderView::bind(fake);
  gltf::GltfDecodeOptions options;
  options.limits.max_input_bytes = 1ULL << 20;
  options.max_decoded_bytes = 1ULL << 20;
  Variant variant;
  variant.zero_fallback = true;
  const auto result = decode(glbOf(variant), meshopt, options);
  check(result.has_value(), "a decoder that returns zeros of the right size is accepted");
  check(fake.calls == 4, "each of the four buffer views is decoded once, though used twice");
  check(fake.last.mode == asset::MeshoptMode::triangles &&
            fake.last.filter == asset::MeshoptFilter::none && fake.last.count == 54 &&
            fake.last.stride == 2,
        "the last request is the index view: TRIANGLES, 54 indices of 2 bytes");
  check(fake.last.limits.max_input_bytes == 1ULL << 20, "the decode limits are handed on");
  check(fake.last.input.source.name == "m.glb#bufferViews[3]", "the input identity names the view");
  // The output limit is what is left of the budget: the earlier views were charged.
  check(fake.last.max_output_bytes >= 108 &&
            fake.last.max_output_bytes <= (1ULL << 20) - 16ULL * 24,
        "the output limit is the decoded size budget that is left");

  FakeDecoder normals_only; // the filter is passed on as the file declares it
  const auto bound = gltf::MeshoptDecoderView::bind(normals_only);
  check(decode(glbOf(variant), bound).has_value(), "the second decoder is accepted too");
  check(normals_only.calls == 4, "the second decoder is called four times too");
}

void decoderFailures() {
  const auto meshopt_code = [](mo::MeshoptDecodeError e) { return mo::make_error_code(e); };

  // A failure of the decoder is returned unchanged.
  FakeDecoder failing;
  failing.failure = terreate::Error{meshopt_code(mo::MeshoptDecodeError::limit_exceeded),
                                    "decodeMeshoptBuffer", "fake"};
  const auto failing_view = gltf::MeshoptDecoderView::bind(failing);
  failedWith(decode(glbOf({}), failing_view), meshopt_code(mo::MeshoptDecodeError::limit_exceeded),
             "the decoder's error is returned unchanged");

  // An exception is a named error.
  FakeDecoder throwing;
  throwing.throws = true;
  const auto throwing_view = gltf::MeshoptDecoderView::bind(throwing);
  failedWith(decode(glbOf({}), throwing_view), code(gltf::GltfDecodeError::meshopt_decoder_failed),
             "an exception of the decoder is meshopt_decoder_failed");

  // A decoder that returns the wrong number of bytes.
  FakeDecoder short_result;
  short_result.wrong_size = 5;
  const auto short_view = gltf::MeshoptDecoderView::bind(short_result);
  failedWith(decode(glbOf({}), short_view), code(gltf::GltfDecodeError::meshopt_mismatch),
             "a result of the wrong size is a meshopt_mismatch");

  // The real decoder on corrupt data: its error reaches the caller.
  MeshoptDecoder wrapper;
  const auto real = gltf::MeshoptDecoderView::bind(wrapper);
  Variant corrupt;
  corrupt.corrupt_normals = true;
  failedWith(decode(glbOf(corrupt), real), meshopt_code(mo::MeshoptDecodeError::malformed_meshopt),
             "corrupt compressed bytes fail with the meshoptimizer Adapter's error");

  // Descriptions of the file that do not agree with themselves.
  Variant count;
  count.position_count_delta = 1;
  failedWith(decode(glbOf(count), real), code(gltf::GltfDecodeError::meshopt_mismatch),
             "count * byteStride that is not the byteLength of the view");
  Variant overrun;
  overrun.position_range_overrun = 100000;
  failedWith(decode(glbOf(overrun), real), code(gltf::GltfDecodeError::meshopt_mismatch),
             "a compressed range outside its buffer");
  Variant stride;
  stride.position_stride_override = 16;
  failedWith(decode(glbOf(stride), real), code(gltf::GltfDecodeError::meshopt_mismatch),
             "an extension byteStride that is not the buffer view's");
  Variant mode;
  mode.position_mode = "INDICES";
  failedWith(decode(glbOf(mode), real), meshopt_code(mo::MeshoptDecodeError::malformed_meshopt),
             "a mode that does not go with the stride is the meshoptimizer Adapter's error");

  // The decoded size is charged to the budget.
  gltf::GltfDecodeOptions small;
  small.max_decoded_bytes = 200;
  failedWith(decode(glbOf({}), real, small), code(gltf::GltfDecodeError::decoded_size_exceeded),
             "the decoded bytes of a view count against max_decoded_bytes");
  FakeDecoder not_called;
  const auto not_called_view = gltf::MeshoptDecoderView::bind(not_called);
  check(!decode(glbOf({}), not_called_view, small).has_value(), "the decode fails on the budget");
  check(not_called.calls == 0, "the decoder is not called when the budget cannot hold the output");
}

void errorCategory() {
  for (const gltf::GltfDecodeError error :
       {gltf::GltfDecodeError::meshopt_decoder_failed, gltf::GltfDecodeError::meshopt_mismatch}) {
    const auto value = gltf::make_error_code(error);
    check(!value.message().empty() && value.message() != "unknown glTF decode error" &&
              std::string{value.category().name()} == "terreate.adapter.asset_gltf_cgltf",
          "the new glTF errors have their own messages");
  }
}

} // namespace

int main() {
  try {
    decodesLikeTheUncompressedFile();
    withoutDecoder();
    decoderRequests();
    decoderFailures();
    errorCategory();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s: assertion=FAIL: unexpected exception: %s\n", test_name, error.what());
    return EXIT_FAILURE;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: gltf-meshopt=PASS\n", test_name);
  return EXIT_SUCCESS;
}
