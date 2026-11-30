#include <terreate/adapter/asset_draco/decoder.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "draco_backend.hpp"

namespace terreate::adapter::asset_draco {
namespace {

namespace asset = terreate::asset;

// ---------------------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------------------

constexpr std::size_t header_size = 11; // "DRACO", major, minor, type, method, flags (16 bit)
constexpr std::uint8_t geometry_triangular_mesh = 1;
constexpr std::uint16_t metadata_flag = 0x8000;
// The most components one attribute may have (a glTF attribute has at most 16: MAT4).
constexpr std::uint32_t max_components = 16;
// A generous estimate of Draco's own working memory per face while it decodes connectivity
// (corner table, vertex and traversal arrays, the face list), used before decoding.
constexpr std::uint64_t connectivity_bytes_per_face = 128;

// ---------------------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------------------

class DracoDecodeErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.adapter.asset_draco"; }
  std::string message(int value) const override {
    switch (static_cast<DracoDecodeError>(value)) {
    case DracoDecodeError::malformed_draco:
      return "the Draco input is empty, truncated, not Draco or corrupt";
    case DracoDecodeError::unsupported_draco:
      return "the Draco input uses something this adapter does not decode";
    case DracoDecodeError::limit_exceeded:
      return "the Draco mesh exceeds a geometry limit";
    case DracoDecodeError::missing_attribute:
      return "a requested Draco attribute is not in the data";
    case DracoDecodeError::invalid_attribute:
      return "a Draco attribute does not have the shape its key needs";
    case DracoDecodeError::out_of_memory:
      return "an allocation failed while decoding the Draco mesh";
    }
    return "unknown Draco decode error";
  }
};

constexpr const char *operation = "decodeDracoMesh";

template <typename Code> auto makeError(Code code, const std::string &detail) -> terreate::Error {
  try {
    return terreate::Error{make_error_code(code), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(code)};
  }
}

template <typename Code>
auto fail(Code code, const std::string &detail) -> std::unexpected<terreate::Error> {
  return std::unexpected(makeError(code, detail));
}

// ---------------------------------------------------------------------------------------
// The header (read by hand, bounds-checked, so the counts are known before Draco allocates)
// ---------------------------------------------------------------------------------------

// Draco's DecodeVarint for 32 bits: little-endian groups of 7 bits, at most 5 bytes, the
// value wraps at 32 bits exactly as Draco's does.
auto readVarint(asset::ByteView bytes, std::size_t &position) -> std::optional<std::uint32_t> {
  std::array<std::uint8_t, 5> groups{};
  std::size_t count = 0;
  while (true) {
    if (position >= bytes.size() || count == groups.size())
      return std::nullopt;
    const auto byte = static_cast<std::uint8_t>(bytes[position++]);
    groups[count++] = byte;
    if ((byte & 0x80U) == 0)
      break;
  }
  std::uint32_t value = 0;
  for (std::size_t i = count; i > 0; --i)
    value = (value << 7U) | (groups[i - 1] & 0x7FU);
  return value;
}

// ---------------------------------------------------------------------------------------
// Guarding the decoder: checks between the connectivity and the attribute data
// ---------------------------------------------------------------------------------------

struct Guard {
  const asset::CompressedMeshLimits *limits = nullptr;
  std::uint64_t values = 0;      // the most values one attribute can hold
  std::uint64_t fixed_bytes = 0; // the estimate of everything else
  std::optional<terreate::Error> failure;
};

// Called by the decoder after the connectivity and the attribute descriptors are decoded and
// before any attribute data is allocated.
auto checkAttributes(Guard &guard, const draco::PointCloud &cloud) -> bool {
  const auto count = static_cast<std::uint64_t>(std::max(cloud.num_attributes(), 0));
  if (count > guard.limits->max_attributes) {
    guard.failure =
        makeError(DracoDecodeError::limit_exceeded,
                  "the data has " + std::to_string(count) + " attributes, the limit is " +
                      std::to_string(guard.limits->max_attributes));
    return false;
  }
  std::uint64_t total = guard.fixed_bytes;
  for (int i = 0; i < cloud.num_attributes(); ++i) {
    const draco::PointAttribute *attribute = cloud.attribute(i);
    const std::uint64_t components = attribute->num_components();
    if (components > max_components) {
      guard.failure =
          makeError(DracoDecodeError::invalid_attribute,
                    "attribute " + std::to_string(i) + " has " + std::to_string(components) +
                        " components, the most is " + std::to_string(max_components));
      return false;
    }
    if (attribute->data_type() == draco::DT_INVALID ||
        static_cast<int>(attribute->data_type()) >= static_cast<int>(draco::DT_TYPES_COUNT)) {
      guard.failure = makeError(DracoDecodeError::invalid_attribute,
                                "attribute " + std::to_string(i) + " has an invalid data type");
      return false;
    }
    const std::uint64_t length =
        static_cast<std::uint64_t>(draco::DataTypeLength(attribute->data_type()));
    // The attribute itself, its portable (integer) form and the float32 output.
    const std::uint64_t per_value = components * length + 8U * components;
    total += guard.values * per_value;
    if (total > guard.limits->max_decoded_bytes) {
      guard.failure =
          makeError(DracoDecodeError::limit_exceeded,
                    "decoding would need an estimated " + std::to_string(total) +
                        " bytes, the limit is " + std::to_string(guard.limits->max_decoded_bytes));
      return false;
    }
  }
  return true;
}

template <class Base> class GuardedDecoder final : public Base {
public:
  explicit GuardedDecoder(Guard &guard) : guard_(guard) {}

protected:
  bool DecodeAllAttributes() override {
    if (!checkAttributes(guard_, *this->point_cloud()))
      return false;
    return Base::DecodeAllAttributes();
  }

private:
  Guard &guard_;
};

// ---------------------------------------------------------------------------------------
// Attribute helpers
// ---------------------------------------------------------------------------------------

auto componentsAllowed(asset::AttributeSemantic semantic, std::uint32_t components) -> bool {
  switch (semantic) {
  case asset::AttributeSemantic::position:
  case asset::AttributeSemantic::normal:
    return components == 3;
  case asset::AttributeSemantic::tangent:
    return components == 4;
  case asset::AttributeSemantic::texcoord:
    return components == 2;
  case asset::AttributeSemantic::color:
    return components == 3 || components == 4;
  case asset::AttributeSemantic::custom:
    return components >= 1 && components <= 4;
  }
  return false;
}

auto formatOf(std::uint32_t components) -> asset::AttributeFormat {
  switch (components) {
  case 1:
    return asset::AttributeFormat::float32x1;
  case 2:
    return asset::AttributeFormat::float32x2;
  case 3:
    return asset::AttributeFormat::float32x3;
  default:
    return asset::AttributeFormat::float32x4;
  }
}

auto isFloatType(draco::DataType type) -> bool {
  return type == draco::DT_FLOAT32 || type == draco::DT_FLOAT64;
}

auto describe(const asset::CompressedMeshAttribute &attribute) -> std::string {
  return attribute.source_name.empty() ? "attribute id " + std::to_string(attribute.id)
                                       : attribute.source_name;
}

auto note(asset::DecodeSeverity severity, std::string code, std::string message,
          const asset::SourceIdentity &source) -> asset::DecodeDiagnostic {
  asset::DecodeDiagnostic diagnostic;
  diagnostic.severity = severity;
  diagnostic.code = std::move(code);
  diagnostic.message = std::move(message);
  diagnostic.location.source = source.name;
  return diagnostic;
}

auto decodeImpl(const asset::CompressedMeshRequest &request)
    -> terreate::Result<asset::CompressedMeshResult> {
  const asset::CompressedMeshLimits &limits = request.geometry_limits;
  if (request.topology != asset::PrimitiveTopology::triangle_list)
    return fail(DracoDecodeError::unsupported_draco,
                "a Draco mesh decodes to a triangle list, another topology was requested");
  if (auto size = asset::checkInputSize(request.input.bytes, request.limits); !size)
    return std::unexpected(std::move(size.error()));

  // 1. The header and the declared counts, before Draco allocates anything.
  const auto info = inspectDracoHeader(request.input.bytes);
  if (!info)
    return std::unexpected(info.error());
  if (static_cast<std::uint64_t>(info->faces) * 3U > limits.max_indices)
    return fail(DracoDecodeError::limit_exceeded, std::to_string(info->faces) +
                                                      " triangles declared, the index limit is " +
                                                      std::to_string(limits.max_indices));
  if (info->points > limits.max_vertices)
    return fail(DracoDecodeError::limit_exceeded, std::to_string(info->points) +
                                                      " vertices declared, the limit is " +
                                                      std::to_string(limits.max_vertices));
  // Indices out (4 bytes each at most) plus Draco's connectivity working memory.
  const std::uint64_t fixed_bytes =
      static_cast<std::uint64_t>(info->faces) * (connectivity_bytes_per_face + 12U);
  if (fixed_bytes > limits.max_decoded_bytes)
    return fail(DracoDecodeError::limit_exceeded,
                "decoding " + std::to_string(info->faces) + " triangles would need an estimated " +
                    std::to_string(fixed_bytes) + " bytes, the limit is " +
                    std::to_string(limits.max_decoded_bytes));

  // 2. The request itself.
  std::set<std::uint32_t> requested;
  for (const asset::CompressedMeshAttribute &attribute : request.attributes) {
    if (!requested.insert(attribute.id).second)
      return fail(DracoDecodeError::missing_attribute, describe(attribute) + ": the attribute id " +
                                                           std::to_string(attribute.id) +
                                                           " is requested twice");
  }

  // 3. The decode, with the attribute check between connectivity and attribute data. The
  // values one attribute can hold: all points for a sequential mesh, at most three per
  // triangle for an edgebreaker mesh (attribute seams duplicate vertices).
  Guard guard;
  guard.limits = &limits;
  guard.fixed_bytes = fixed_bytes;
  guard.values = info->method == DracoMethod::sequential
                     ? static_cast<std::uint64_t>(info->points)
                     : static_cast<std::uint64_t>(info->faces) * 3U;

  std::unique_ptr<draco::MeshDecoder> decoder;
  if (info->method == DracoMethod::sequential)
    decoder = std::make_unique<GuardedDecoder<draco::MeshSequentialDecoder>>(guard);
  else
    decoder = std::make_unique<GuardedDecoder<draco::MeshEdgebreakerDecoder>>(guard);

  draco::DecoderBuffer buffer;
  buffer.Init(reinterpret_cast<const char *>(request.input.bytes.data()),
              request.input.bytes.size());
  draco::Mesh mesh;
  const draco::DecoderOptions options;
  const draco::Status status = decoder->Decode(options, &buffer, &mesh);
  if (guard.failure)
    return std::unexpected(std::move(*guard.failure));
  if (!status.ok())
    return fail(DracoDecodeError::malformed_draco,
                "Draco rejected the data: " + status.error_msg_string());

  // 4. The decoded counts, checked again (an edgebreaker mesh may have more points than
  // encoded vertices).
  const std::uint64_t points = mesh.num_points();
  const std::uint64_t faces = mesh.num_faces();
  if (points > limits.max_vertices || faces * 3U > limits.max_indices)
    return fail(DracoDecodeError::limit_exceeded, "the decoded mesh has " + std::to_string(points) +
                                                      " points and " + std::to_string(faces) +
                                                      " triangles, above the limits");
  if (points == 0 || faces == 0)
    return fail(DracoDecodeError::malformed_draco,
                "the decoded mesh has no points or no triangles");

  asset::CompressedMeshResult result;
  const asset::SourceIdentity &source = request.input.source;
  result.mesh.topology = asset::PrimitiveTopology::triangle_list;

  // 5. The requested attributes as float32 streams.
  for (const asset::CompressedMeshAttribute &wanted : request.attributes) {
    const std::int32_t attribute_id = mesh.GetAttributeIdByUniqueId(wanted.id);
    if (attribute_id < 0)
      return fail(DracoDecodeError::missing_attribute, describe(wanted) +
                                                           ": the data has no attribute with id " +
                                                           std::to_string(wanted.id));
    const draco::PointAttribute *attribute = mesh.attribute(attribute_id);
    // A boolean attribute is refused: Draco's conversion reads its bytes as `bool`, which is
    // undefined behavior for a byte that is neither 0 nor 1 (found by running the sanitizers
    // over mutated inputs).
    if (attribute->data_type() == draco::DT_BOOL || attribute->data_type() == draco::DT_INVALID)
      return fail(DracoDecodeError::invalid_attribute,
                  describe(wanted) + " has a boolean or invalid data type, which is not decoded");
    const std::uint32_t components = attribute->num_components();
    if (!componentsAllowed(wanted.key.semantic, components))
      return fail(DracoDecodeError::invalid_attribute,
                  describe(wanted) + " has " + std::to_string(components) +
                      " components, which its semantic does not allow");
    asset::AttributeStream stream;
    stream.key = wanted.key;
    stream.format = formatOf(components);
    stream.count = static_cast<std::size_t>(points);
    stream.data.assign(static_cast<std::size_t>(points) * components * sizeof(float), std::byte{0});
    std::array<float, max_components> value{};
    for (std::uint32_t p = 0; p < points; ++p) {
      const draco::AttributeValueIndex index = attribute->mapped_index(draco::PointIndex(p));
      if (!attribute->ConvertValue<float>(index, static_cast<std::int8_t>(components),
                                          value.data()))
        return fail(DracoDecodeError::malformed_draco,
                    describe(wanted) + ": a value could not be read");
      std::memcpy(stream.data.data() + static_cast<std::size_t>(p) * components * sizeof(float),
                  value.data(), components * sizeof(float));
    }
    const draco::PointAttribute *portable =
        decoder->GetPortableAttribute(static_cast<std::int32_t>(attribute_id));
    if (portable != nullptr && isFloatType(attribute->data_type()))
      result.diagnostics.push_back(
          note(asset::DecodeSeverity::info, "draco.attribute.dequantized",
               describe(wanted) + " is quantized; it is returned dequantized as float32", source));
    else if (!isFloatType(attribute->data_type()))
      result.diagnostics.push_back(
          note(asset::DecodeSeverity::info, "draco.attribute.converted",
               describe(wanted) + " is an integer attribute; it is returned converted to float32",
               source));
    result.mesh.attributes.push_back(std::move(stream));
  }
  for (int i = 0; i < mesh.num_attributes(); ++i) {
    if (!requested.contains(mesh.attribute(i)->unique_id()))
      result.diagnostics.push_back(
          note(asset::DecodeSeverity::info, "draco.attribute.not_requested",
               "the data has attribute id " + std::to_string(mesh.attribute(i)->unique_id()) +
                   " that was not requested; it is not returned",
               source));
  }

  // 6. The indices, every one checked against the point count.
  const bool wide = points > 65536;
  std::vector<std::uint32_t> wide_indices;
  std::vector<std::uint16_t> narrow_indices;
  (wide ? wide_indices.reserve(static_cast<std::size_t>(faces) * 3U)
        : narrow_indices.reserve(static_cast<std::size_t>(faces) * 3U));
  for (std::uint32_t f = 0; f < faces; ++f) {
    for (const draco::PointIndex &corner : mesh.face(draco::FaceIndex(f))) {
      if (corner.value() >= points)
        return fail(DracoDecodeError::malformed_draco,
                    "a face refers to a point that is not there");
      if (wide)
        wide_indices.push_back(corner.value());
      else
        narrow_indices.push_back(static_cast<std::uint16_t>(corner.value()));
    }
  }
  if (wide)
    result.mesh.indices = std::move(wide_indices);
  else
    result.mesh.indices = std::move(narrow_indices);
  return result;
}

} // namespace

// ---------------------------------------------------------------------------------------
// Public functions
// ---------------------------------------------------------------------------------------

auto draco_decode_error_category() noexcept -> const std::error_category & {
  static const DracoDecodeErrorCategory category;
  return category;
}

auto make_error_code(DracoDecodeError error) noexcept -> std::error_code {
  return {static_cast<int>(error), draco_decode_error_category()};
}

auto inspectDracoHeader(asset::ByteView bytes) -> terreate::Result<DracoHeaderInfo> {
  if (bytes.size() < header_size)
    return fail(DracoDecodeError::malformed_draco, "the input is shorter than a Draco header");
  static constexpr std::array<char, 5> magic{'D', 'R', 'A', 'C', 'O'};
  for (std::size_t i = 0; i < magic.size(); ++i) {
    if (static_cast<char>(bytes[i]) != magic[i])
      return fail(DracoDecodeError::malformed_draco, "the input does not start with `DRACO`");
  }
  DracoHeaderInfo info;
  info.version_major = static_cast<std::uint8_t>(bytes[5]);
  info.version_minor = static_cast<std::uint8_t>(bytes[6]);
  const auto type = static_cast<std::uint8_t>(bytes[7]);
  const auto method = static_cast<std::uint8_t>(bytes[8]);
  const auto flags = static_cast<std::uint16_t>(
      static_cast<std::uint8_t>(bytes[9]) |
      (static_cast<std::uint16_t>(static_cast<std::uint8_t>(bytes[10])) << 8U));
  if (type != geometry_triangular_mesh)
    return fail(DracoDecodeError::unsupported_draco,
                type == 0 ? "the data is a Draco point cloud, not a triangle mesh"
                          : "the data has an unknown Draco geometry type");
  if (info.version_major != 2 || info.version_minor > 2)
    return fail(DracoDecodeError::unsupported_draco,
                "the Draco bitstream version " + std::to_string(info.version_major) + "." +
                    std::to_string(info.version_minor) + " is not 2.0 to 2.2");
  if ((flags & metadata_flag) != 0)
    return fail(DracoDecodeError::unsupported_draco, "Draco geometry metadata is not supported");
  if (method > 1)
    return fail(DracoDecodeError::unsupported_draco, "the Draco encoding method is unknown");
  info.method = method == 0 ? DracoMethod::sequential : DracoMethod::edgebreaker;

  std::size_t position = header_size;
  const auto truncated = [] {
    return fail(DracoDecodeError::malformed_draco, "the Draco counts are truncated");
  };
  if (info.method == DracoMethod::edgebreaker) {
    if (position >= bytes.size())
      return truncated();
    ++position; // the traversal decoder type
    if (info.version_minor < 2 && !readVarint(bytes, position))
      return truncated(); // the number of new vertices (before bitstream 2.2)
    const auto vertices = readVarint(bytes, position);
    const auto faces = vertices ? readVarint(bytes, position) : std::nullopt;
    if (!vertices || !faces)
      return truncated();
    info.points = *vertices;
    info.faces = *faces;
  } else {
    const auto faces = readVarint(bytes, position);
    const auto points = faces ? readVarint(bytes, position) : std::nullopt;
    if (!faces || !points)
      return truncated();
    info.faces = *faces;
    info.points = *points;
  }
  return info;
}

auto decodeDracoMesh(const asset::CompressedMeshRequest &request)
    -> terreate::Result<asset::CompressedMeshResult> {
  try {
    return decodeImpl(request);
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{make_error_code(DracoDecodeError::out_of_memory)});
  } catch (const std::exception &) {
    return std::unexpected(terreate::Error{make_error_code(DracoDecodeError::out_of_memory)});
  }
}

} // namespace terreate::adapter::asset_draco
