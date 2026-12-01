// #476: the meshoptimizer Adapter decodes one meshopt-compressed buffer from memory. CPU-only: it
// links the Adapter (and so Asset) alone, with no Vulkan, no Graphics, no file system and no OS-,
// compiler- or linker-specific mechanism. The compressed fixtures are made at test time by
// meshoptimizer's own encoder (tests/meshopt_fixtures.hpp); the test links meshoptimizer for that
// and for the reference results, the Adapter's public header does not.
#include <terreate/adapter/asset_meshopt/decoder.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "meshopt_fixtures.hpp"

namespace {
namespace asset = terreate::asset;
namespace mo = terreate::adapter::asset_meshopt;
namespace fx = meshopt_fixtures;

const char *test_name = "adapter.asset_meshopt";
int failures = 0;

bool check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message);
  }
  return condition;
}

using Bytes = fx::Bytes;
using Result = terreate::Result<asset::MeshoptBufferResult>;

// What a request needs besides the bytes.
struct Shape {
  asset::MeshoptMode mode = asset::MeshoptMode::attributes;
  asset::MeshoptFilter filter = asset::MeshoptFilter::none;
  fx::Layout layout{};
};

asset::MeshoptBufferRequest requestFor(const Bytes &compressed, const Shape &shape) {
  asset::MeshoptBufferRequest request;
  request.input = asset::DecodeInput{compressed, asset::makeSourceIdentity("fixture.bin")};
  request.mode = shape.mode;
  request.filter = shape.filter;
  request.count = shape.layout.count;
  request.stride = static_cast<std::uint32_t>(shape.layout.stride);
  return request;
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

std::error_code code(mo::MeshoptDecodeError error) { return mo::make_error_code(error); }

// The index codec keeps the order of the triangles but may rotate the corners of each one, so
// triangles are compared after rotating the smallest index first.
std::vector<std::uint32_t> normalizedTriangles(const Bytes &packed, std::size_t stride) {
  std::vector<std::uint32_t> out;
  for (std::size_t i = 0; i + 3 <= packed.size() / stride; i += 3) {
    std::uint32_t corner[3] = {0, 0, 0};
    for (std::size_t c = 0; c < 3; ++c) {
      for (std::size_t byte = 0; byte < stride; ++byte)
        corner[c] |= static_cast<std::uint32_t>(packed[(i + c) * stride + byte]) << (8U * byte);
    }
    std::size_t first = 0;
    for (std::size_t c = 1; c < 3; ++c) {
      if (corner[c] < corner[first])
        first = c;
    }
    for (std::size_t c = 0; c < 3; ++c)
      out.push_back(corner[(first + c) % 3]);
  }
  return out;
}

// ---------------------------------------------------------------------------------------

void decodesAttributes() {
  for (const std::size_t stride : {4U, 12U, 16U, 32U, 256U}) {
    const fx::Layout layout{37, stride};
    const Bytes raw = fx::bytesOfFloats(fx::floatRamp(layout.count * stride / 4));
    const Bytes compressed = fx::encodeAttributes(raw, layout);
    const auto result = mo::decodeMeshoptBuffer(requestFor(
        compressed, {asset::MeshoptMode::attributes, asset::MeshoptFilter::none, layout}));
    if (check(result.has_value(), "a vertex stream decodes"))
      check(result->bytes == raw, "the decoded vertex bytes are the encoded ones, exactly");
  }
}

void decodesTriangles() {
  const std::vector<std::uint32_t> indices = fx::gridIndices(5);
  const std::size_t vertices = 36;
  const Bytes compressed = fx::encodeTriangles(indices, vertices);
  for (const std::size_t stride : {2U, 4U}) {
    const fx::Layout layout{indices.size(), stride};
    const auto result = mo::decodeMeshoptBuffer(requestFor(
        compressed, {asset::MeshoptMode::triangles, asset::MeshoptFilter::none, layout}));
    if (check(result.has_value(), "a triangle index buffer decodes"))
      check(result->bytes.size() == indices.size() * stride &&
                normalizedTriangles(result->bytes, stride) ==
                    normalizedTriangles(fx::packIndices(indices, stride), stride),
            "the decoded triangles are the encoded ones (as a 16 or 32 bit index list)");
  }
}

void decodesSequence() {
  std::vector<std::uint32_t> indices;
  indices.reserve(40);
  for (std::uint32_t i = 0; i < 40; ++i)
    indices.push_back(i / 2 + (i % 2 == 0 ? 0U : 3U));
  const Bytes compressed = fx::encodeSequence(indices, 64);
  for (const std::size_t stride : {2U, 4U}) {
    const fx::Layout layout{indices.size(), stride};
    const auto result = mo::decodeMeshoptBuffer(
        requestFor(compressed, {asset::MeshoptMode::indices, asset::MeshoptFilter::none, layout}));
    if (check(result.has_value(), "an index sequence decodes"))
      check(result->bytes == fx::packIndices(indices, stride),
            "the decoded sequence is the encoded one");
  }
}

// The decode of a filtered stream equals meshoptimizer's own decode and filter.
void decodesFilters() {
  struct Case {
    std::size_t stride;
    int bits;
    fx::Filter fixture;
    asset::MeshoptFilter filter;
  };
  const std::size_t count = 29;
  const Case cases[] = {
      {4, 8, fx::Filter::oct, asset::MeshoptFilter::octahedral},
      {8, 16, fx::Filter::oct, asset::MeshoptFilter::octahedral},
      {8, 12, fx::Filter::quat, asset::MeshoptFilter::quaternion},
      {16, 15, fx::Filter::exp, asset::MeshoptFilter::exponential},
      {4, 8, fx::Filter::color, asset::MeshoptFilter::color},
      {8, 12, fx::Filter::color, asset::MeshoptFilter::color},
  };
  for (const Case &c : cases) {
    const fx::Layout layout{count, c.stride};
    std::vector<float> values;
    switch (c.fixture) {
    case fx::Filter::oct:
      values = fx::unitVectors(count);
      break;
    case fx::Filter::quat:
      values = fx::unitQuaternions(count);
      break;
    case fx::Filter::exp:
      values = fx::floatRamp(count * c.stride / 4);
      break;
    case fx::Filter::color:
      values = fx::colors(count);
      break;
    case fx::Filter::none:
      break;
    }
    const Bytes filtered = fx::filterEncode(c.fixture, layout, c.bits, values);
    const Bytes compressed = fx::encodeAttributes(filtered, layout);
    Bytes expected = filtered;
    fx::applyFilter(expected, c.fixture, layout);
    const auto result = mo::decodeMeshoptBuffer(
        requestFor(compressed, {asset::MeshoptMode::attributes, c.filter, layout}));
    if (check(result.has_value(), "a filtered vertex stream decodes")) {
      check(result->bytes == expected, "the filtered result is meshoptimizer's decode and filter");
      check(result->bytes != filtered || c.fixture == fx::Filter::exp,
            "the filter changed the bytes");
    }
  }

  // The octahedral filter gives back the unit vectors (8-bit components: within 1/127 * 2).
  const fx::Layout layout{count, 4};
  const std::vector<float> vectors = fx::unitVectors(count);
  const Bytes compressed =
      fx::encodeAttributes(fx::filterEncode(fx::Filter::oct, layout, 8, vectors), layout);
  const auto result = mo::decodeMeshoptBuffer(requestFor(
      compressed, {asset::MeshoptMode::attributes, asset::MeshoptFilter::octahedral, layout}));
  if (check(result.has_value(), "the octahedral stream decodes")) {
    bool close = true;
    for (std::size_t i = 0; i < count; ++i) {
      for (std::size_t axis = 0; axis < 3; ++axis) {
        const auto value = static_cast<std::int8_t>(result->bytes[i * 4 + axis]);
        close =
            close && std::fabs(static_cast<float>(value) / 127.0F - vectors[i * 4 + axis]) < 0.04F;
      }
    }
    check(close, "the decoded octahedral normals are the input vectors");
  }
}

void determinism() {
  const fx::Layout layout{50, 12};
  const Bytes compressed = fx::encodeAttributes(fx::bytesOfFloats(fx::floatRamp(150)), layout);
  const auto request =
      requestFor(compressed, {asset::MeshoptMode::attributes, asset::MeshoptFilter::none, layout});
  const auto first = mo::decodeMeshoptBuffer(request);
  const auto second = mo::decodeMeshoptBuffer(request);
  check(first.has_value() && second.has_value() && first->bytes == second->bytes,
        "decoding twice gives the same bytes");
}

void combinations() {
  const fx::Layout layout{12, 12};
  const Bytes compressed = fx::encodeAttributes(fx::bytesOfFloats(fx::floatRamp(36)), layout);
  const auto malformed = code(mo::MeshoptDecodeError::malformed_meshopt);
  const auto attempt = [&](asset::MeshoptMode mode, asset::MeshoptFilter filter, std::size_t count,
                           std::size_t stride) {
    return mo::decodeMeshoptBuffer(requestFor(compressed, {mode, filter, {count, stride}}));
  };
  using M = asset::MeshoptMode;
  using F = asset::MeshoptFilter;
  failedWith(attempt(M::attributes, F::none, 12, 0), malformed, "stride 0");
  failedWith(attempt(M::attributes, F::none, 0, 12), malformed, "count 0");
  failedWith(attempt(M::attributes, F::none, 12, 6), malformed, "ATTRIBUTES stride 6");
  failedWith(attempt(M::attributes, F::none, 12, 260), malformed, "ATTRIBUTES stride 260");
  failedWith(attempt(M::attributes, F::none, 12, 2), malformed, "ATTRIBUTES stride 2");
  failedWith(attempt(M::triangles, F::none, 12, 3), malformed, "TRIANGLES stride 3");
  failedWith(attempt(M::triangles, F::none, 12, 8), malformed, "TRIANGLES stride 8");
  failedWith(attempt(M::triangles, F::none, 10, 2), malformed, "TRIANGLES count 10");
  failedWith(attempt(M::indices, F::none, 10, 1), malformed, "INDICES stride 1");
  failedWith(attempt(M::indices, F::none, 10, 12), malformed, "INDICES stride 12");
  failedWith(attempt(M::indices, F::octahedral, 10, 4), malformed, "a filter on INDICES");
  failedWith(attempt(M::triangles, F::exponential, 9, 4), malformed, "a filter on TRIANGLES");
  failedWith(attempt(M::attributes, F::octahedral, 12, 12), malformed, "OCTAHEDRAL stride 12");
  failedWith(attempt(M::attributes, F::octahedral, 12, 16), malformed, "OCTAHEDRAL stride 16");
  failedWith(attempt(M::attributes, F::quaternion, 12, 4), malformed, "QUATERNION stride 4");
  failedWith(attempt(M::attributes, F::quaternion, 12, 16), malformed, "QUATERNION stride 16");
  failedWith(attempt(M::attributes, F::color, 12, 12), malformed, "COLOR stride 12");

  const auto unsupported = code(mo::MeshoptDecodeError::unsupported_meshopt);
  failedWith(attempt(std::bit_cast<M>(std::uint8_t{9}), F::none, 12, 12), unsupported,
             "an unknown mode");
  failedWith(attempt(M::attributes, std::bit_cast<F>(std::uint8_t{9}), 12, 12), unsupported,
             "an unknown filter");
}

void hostileSizes() {
  const fx::Layout layout{12, 12};
  const Bytes compressed = fx::encodeAttributes(fx::bytesOfFloats(fx::floatRamp(36)), layout);
  const auto exceeded = code(mo::MeshoptDecodeError::limit_exceeded);
  struct Declared {
    std::uint64_t count;
    std::uint32_t stride;
    std::uint64_t limit;
  };
  const auto attempt = [&](const Declared &declared) {
    auto request = requestFor(compressed,
                              {asset::MeshoptMode::attributes, asset::MeshoptFilter::none, layout});
    request.count = declared.count;
    request.stride = declared.stride;
    request.max_output_bytes = declared.limit;
    return mo::decodeMeshoptBuffer(request);
  };
  constexpr std::uint64_t big = std::numeric_limits<std::uint64_t>::max();
  failedWith(attempt({big, 4, 1ULL << 40}), exceeded, "count * stride overflows 64 bits");
  failedWith(attempt({big / 2, 12, big}), exceeded, "an overflowing count against a huge limit");
  failedWith(attempt({1ULL << 40, 256, 512ULL * 1024 * 1024}), exceeded,
             "a huge declared count against the default limit (nothing is allocated)");
  failedWith(attempt({1ULL << 32, 4, 1024}), exceeded, "4 Gi elements against a 1 KiB limit");
  failedWith(attempt({12, 12, 143}), exceeded, "one byte over the limit");
  check(attempt({12, 12, 144}).has_value(), "exactly the limit is allowed");
  failedWith(attempt({12, 12, 0}), exceeded, "a limit of 0 allows nothing");

  auto request =
      requestFor(compressed, {asset::MeshoptMode::attributes, asset::MeshoptFilter::none, layout});
  request.limits.max_input_bytes = compressed.size() - 1;
  failedWith(mo::decodeMeshoptBuffer(request),
             asset::make_error_code(asset::DecodeError::input_too_large),
             "an input above max_input_bytes is the shared input_too_large error");
  request.limits.max_input_bytes = compressed.size();
  check(mo::decodeMeshoptBuffer(request).has_value(), "an input of exactly max_input_bytes");
}

void hostileBytes() {
  const auto malformed = code(mo::MeshoptDecodeError::malformed_meshopt);
  const fx::Layout layout{40, 12};
  const Bytes raw = fx::bytesOfFloats(fx::floatRamp(120));
  const Bytes compressed = fx::encodeAttributes(raw, layout);
  const Shape shape{asset::MeshoptMode::attributes, asset::MeshoptFilter::none, layout};

  failedWith(mo::decodeMeshoptBuffer(requestFor({}, shape)), malformed, "an empty input");
  Bytes garbage(200, std::byte{0xFF});
  failedWith(mo::decodeMeshoptBuffer(requestFor(garbage, shape)), malformed, "0xFF garbage");
  Bytes zeros(200, std::byte{0});
  failedWith(mo::decodeMeshoptBuffer(requestFor(zeros, shape)), malformed, "zero garbage");
  // Truncation at every length below the full size fails (the stream needs its tail).
  bool all_failed = true;
  for (std::size_t size = 0; size < compressed.size(); ++size) {
    const Bytes cut(compressed.begin(), compressed.begin() + static_cast<std::ptrdiff_t>(size));
    all_failed = all_failed && !mo::decodeMeshoptBuffer(requestFor(cut, shape)).has_value();
  }
  check(all_failed, "every truncation of a vertex stream is refused");

  const std::vector<std::uint32_t> indices = fx::gridIndices(4);
  const Bytes triangles = fx::encodeTriangles(indices, 25);
  const Shape triangle_shape{
      asset::MeshoptMode::triangles, asset::MeshoptFilter::none, {indices.size(), 2}};
  failedWith(mo::decodeMeshoptBuffer(requestFor(garbage, triangle_shape)), malformed,
             "garbage as a triangle index buffer");
  all_failed = true;
  for (std::size_t size = 0; size + 1 < triangles.size(); ++size) {
    const Bytes cut(triangles.begin(), triangles.begin() + static_cast<std::ptrdiff_t>(size));
    all_failed =
        all_failed && !mo::decodeMeshoptBuffer(requestFor(cut, triangle_shape)).has_value();
  }
  check(all_failed, "every truncation of a triangle index buffer is refused");

  // The count does not match the data: more elements than were encoded fail.
  const Shape too_many{asset::MeshoptMode::attributes, asset::MeshoptFilter::none, {400, 12}};
  failedWith(mo::decodeMeshoptBuffer(requestFor(compressed, too_many)), malformed,
             "a count larger than the encoded one");
}

// Every single-byte change of a valid stream either fails with one of the Adapter's named errors
// or decodes to exactly count * stride bytes: never anything else (and, under a sanitizer, never
// an out-of-bounds access).
void mutatedBytes() {
  const fx::Layout layout{24, 8};
  const Bytes filtered =
      fx::filterEncode(fx::Filter::quat, layout, 12, fx::unitQuaternions(layout.count));
  const Bytes compressed = fx::encodeAttributes(filtered, layout);
  const Shape shape{asset::MeshoptMode::attributes, asset::MeshoptFilter::quaternion, layout};
  const std::vector<std::uint32_t> indices = fx::gridIndices(3);
  const Bytes triangles = fx::encodeTriangles(indices, 16);
  const Shape triangle_shape{
      asset::MeshoptMode::triangles, asset::MeshoptFilter::none, {indices.size(), 4}};

  const auto sane = [](const Result &result, std::size_t expected) {
    if (result.has_value())
      return result->bytes.size() == expected;
    return std::string{result.error().code().category().name()} == "terreate.adapter.asset_meshopt";
  };
  bool every_sane = true;
  for (std::size_t position = 0; position < compressed.size(); ++position) {
    for (const std::byte flip : {std::byte{0x01}, std::byte{0x80}, std::byte{0xFF}}) {
      Bytes mutated = compressed;
      mutated[position] ^= flip;
      every_sane = every_sane && sane(mo::decodeMeshoptBuffer(requestFor(mutated, shape)),
                                      layout.count * layout.stride);
    }
  }
  for (std::size_t position = 0; position < triangles.size(); ++position) {
    for (const std::byte flip : {std::byte{0x01}, std::byte{0x80}, std::byte{0xFF}}) {
      Bytes mutated = triangles;
      mutated[position] ^= flip;
      every_sane = every_sane && sane(mo::decodeMeshoptBuffer(requestFor(mutated, triangle_shape)),
                                      indices.size() * 4);
    }
  }
  check(every_sane,
        "every single-byte mutation fails with a named error or decodes to the declared size");
}

void errorCategory() {
  const auto value = mo::make_error_code(mo::MeshoptDecodeError::limit_exceeded);
  check(std::string{value.category().name()} == "terreate.adapter.asset_meshopt",
        "the category has its documented name");
  check(!value.message().empty(), "every code has a message");
  for (int number = 1; number <= 4; ++number) {
    const std::error_code each(number, mo::meshopt_decode_error_category());
    check(!each.message().empty() && each.message() != "unknown meshopt decode error",
          "every enumerator has its own message");
  }
  check(std::error_code(5, mo::meshopt_decode_error_category()).message() ==
            "unknown meshopt decode error",
        "an unknown value says so");
}

} // namespace

int main() {
  try {
    decodesAttributes();
    decodesTriangles();
    decodesSequence();
    decodesFilters();
    determinism();
    combinations();
    hostileSizes();
    hostileBytes();
    mutatedBytes();
    errorCategory();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s: assertion=FAIL: unexpected exception: %s\n", test_name, error.what());
    return EXIT_FAILURE;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: meshopt=PASS\n", test_name);
  return EXIT_SUCCESS;
}
