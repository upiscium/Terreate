#include <terreate/adapter/asset_meshopt/decoder.hpp>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <new>
#include <string>
#include <utility>
#include <vector>

#include "meshopt_backend.hpp"

namespace terreate::adapter::asset_meshopt {
namespace {

namespace asset = terreate::asset;

// meshoptimizer's vertex decoder takes an element size that is a multiple of 4 and at most 256.
constexpr std::uint32_t max_attribute_stride = 256;

// ---------------------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------------------

class MeshoptDecodeErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.adapter.asset_meshopt"; }
  std::string message(int value) const override {
    switch (static_cast<MeshoptDecodeError>(value)) {
    case MeshoptDecodeError::malformed_meshopt:
      return "the meshopt input is empty, truncated, corrupt or its mode, filter, stride and "
             "count do not go together";
    case MeshoptDecodeError::unsupported_meshopt:
      return "the meshopt mode or filter is not one this adapter knows";
    case MeshoptDecodeError::limit_exceeded:
      return "the decoded meshopt size exceeds the output limit";
    case MeshoptDecodeError::out_of_memory:
      return "an allocation failed while decoding the meshopt buffer";
    }
    return "unknown meshopt decode error";
  }
};

constexpr const char *operation = "decodeMeshoptBuffer";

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
// Validation (before anything is allocated)
// ---------------------------------------------------------------------------------------

auto checkCombination(const asset::MeshoptBufferRequest &request) -> terreate::Result<void> {
  const std::uint32_t stride = request.stride;
  if (request.count == 0)
    return fail(MeshoptDecodeError::malformed_meshopt, "the element count is 0");
  if (stride == 0)
    return fail(MeshoptDecodeError::malformed_meshopt, "the stride is 0");
  switch (request.mode) {
  case asset::MeshoptMode::attributes:
    if (stride % 4U != 0 || stride > max_attribute_stride)
      return fail(MeshoptDecodeError::malformed_meshopt,
                  "mode ATTRIBUTES needs a stride that is a multiple of 4 and at most 256, got " +
                      std::to_string(stride));
    break;
  case asset::MeshoptMode::triangles:
    if (request.count % 3U != 0)
      return fail(MeshoptDecodeError::malformed_meshopt,
                  "mode TRIANGLES needs a count that is a multiple of 3, got " +
                      std::to_string(request.count));
    [[fallthrough]];
  case asset::MeshoptMode::indices:
    if (stride != 2 && stride != 4)
      return fail(MeshoptDecodeError::malformed_meshopt,
                  "an index mode needs a stride of 2 or 4, got " + std::to_string(stride));
    if (request.filter != asset::MeshoptFilter::none)
      return fail(MeshoptDecodeError::malformed_meshopt,
                  "a filter applies to mode ATTRIBUTES only");
    break;
  default:
    return fail(MeshoptDecodeError::unsupported_meshopt,
                "the mode " + std::to_string(static_cast<unsigned>(request.mode)) +
                    " is not ATTRIBUTES, TRIANGLES or INDICES");
  }
  switch (request.filter) {
  case asset::MeshoptFilter::none:
    break;
  case asset::MeshoptFilter::octahedral:
  case asset::MeshoptFilter::color:
    if (stride != 4 && stride != 8)
      return fail(MeshoptDecodeError::malformed_meshopt,
                  "the filter needs a stride of 4 or 8, got " + std::to_string(stride));
    break;
  case asset::MeshoptFilter::quaternion:
    if (stride != 8)
      return fail(MeshoptDecodeError::malformed_meshopt,
                  "the quaternion filter needs a stride of 8, got " + std::to_string(stride));
    break;
  case asset::MeshoptFilter::exponential:
    break; // the stride is a multiple of 4 already (mode ATTRIBUTES)
  default:
    return fail(MeshoptDecodeError::unsupported_meshopt,
                "the filter " + std::to_string(static_cast<unsigned>(request.filter)) +
                    " is not NONE, OCTAHEDRAL, QUATERNION, EXPONENTIAL or COLOR");
  }
  return {};
}

// count * stride without overflow, within the output limit and the address space.
auto outputSize(const asset::MeshoptBufferRequest &request) -> terreate::Result<std::size_t> {
  const std::uint64_t stride = request.stride;
  if (request.count > std::numeric_limits<std::uint64_t>::max() / stride)
    return fail(MeshoptDecodeError::limit_exceeded, "count " + std::to_string(request.count) +
                                                        " times stride " + std::to_string(stride) +
                                                        " does not fit 64 bits");
  const std::uint64_t bytes = request.count * stride;
  if (bytes > request.max_output_bytes)
    return fail(MeshoptDecodeError::limit_exceeded, "the decoded size " + std::to_string(bytes) +
                                                        " bytes is above the limit of " +
                                                        std::to_string(request.max_output_bytes));
  if (bytes > std::numeric_limits<std::size_t>::max())
    return fail(MeshoptDecodeError::limit_exceeded, "the decoded size " + std::to_string(bytes) +
                                                        " bytes does not fit the address space");
  return static_cast<std::size_t>(bytes);
}

auto decodeImpl(const asset::MeshoptBufferRequest &request)
    -> terreate::Result<asset::MeshoptBufferResult> {
  if (auto size = asset::checkInputSize(request.input.bytes, request.limits); !size)
    return std::unexpected(std::move(size.error()));
  if (auto combination = checkCombination(request); !combination)
    return std::unexpected(std::move(combination.error()));
  const auto output = outputSize(request);
  if (!output)
    return std::unexpected(output.error());
  if (request.input.bytes.empty())
    return fail(MeshoptDecodeError::malformed_meshopt, "the compressed input is empty");

  asset::MeshoptBufferResult result;
  result.bytes.resize(*output); // zero-initialized
  const auto *input = reinterpret_cast<const unsigned char *>(request.input.bytes.data());
  const std::size_t input_size = request.input.bytes.size();
  const auto count = static_cast<std::size_t>(request.count);
  const std::size_t stride = request.stride;
  void *destination = result.bytes.data();

  int code = 0;
  switch (request.mode) {
  case asset::MeshoptMode::attributes:
    code = meshopt_decodeVertexBuffer(destination, count, stride, input, input_size);
    break;
  case asset::MeshoptMode::triangles:
    code = meshopt_decodeIndexBuffer(destination, count, stride, input, input_size);
    break;
  case asset::MeshoptMode::indices:
    code = meshopt_decodeIndexSequence(destination, count, stride, input, input_size);
    break;
  }
  if (code != 0)
    return fail(MeshoptDecodeError::malformed_meshopt,
                "meshoptimizer rejected the compressed data (error code " + std::to_string(code) +
                    ")");

  switch (request.filter) {
  case asset::MeshoptFilter::none:
    break;
  case asset::MeshoptFilter::octahedral:
    meshopt_decodeFilterOct(destination, count, stride);
    break;
  case asset::MeshoptFilter::quaternion:
    meshopt_decodeFilterQuat(destination, count, stride);
    break;
  case asset::MeshoptFilter::exponential:
    meshopt_decodeFilterExp(destination, count, stride);
    break;
  case asset::MeshoptFilter::color:
    meshopt_decodeFilterColor(destination, count, stride);
    break;
  }
  return result;
}

} // namespace

auto meshopt_decode_error_category() noexcept -> const std::error_category & {
  static const MeshoptDecodeErrorCategory category;
  return category;
}

auto make_error_code(MeshoptDecodeError error) noexcept -> std::error_code {
  return {static_cast<int>(error), meshopt_decode_error_category()};
}

auto decodeMeshoptBuffer(const asset::MeshoptBufferRequest &request)
    -> terreate::Result<asset::MeshoptBufferResult> {
  try {
    return decodeImpl(request);
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{make_error_code(MeshoptDecodeError::out_of_memory)});
  } catch (const std::exception &) {
    return std::unexpected(terreate::Error{make_error_code(MeshoptDecodeError::out_of_memory)});
  }
}

} // namespace terreate::adapter::asset_meshopt
