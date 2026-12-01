#ifndef TERREATE_TESTS_MESHOPT_FIXTURES_HPP
#define TERREATE_TESTS_MESHOPT_FIXTURES_HPP

// Test-time fixtures for the meshoptimizer Adapter (#476): the compressed data are produced by
// meshoptimizer's own encoder when the test runs (the tests link meshoptimizer privately, like the
// Adapter does), so no binary fixture is embedded. Test code only; it is not installed.
#include <meshoptimizer.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace meshopt_fixtures {

using Bytes = std::vector<std::byte>;

// The shape of a stream: the number of elements and the size in bytes of one of them.
struct Layout {
  std::size_t count = 0;
  std::size_t stride = 0;
};

inline Bytes bytesFrom(const unsigned char *data, std::size_t size) {
  Bytes out(size);
  if (size > 0)
    std::memcpy(out.data(), data, size);
  return out;
}

inline Bytes bytesOfFloats(const std::vector<float> &values) {
  Bytes out(values.size() * sizeof(float));
  if (!values.empty())
    std::memcpy(out.data(), values.data(), out.size());
  return out;
}

// `count` floats that differ from each other and are not trivially compressible.
inline std::vector<float> floatRamp(std::size_t count) {
  const float scale = 2.0F;
  std::vector<float> out(count);
  for (std::size_t i = 0; i < count; ++i) {
    const auto x = static_cast<float>(i);
    out[i] = scale * (std::sin(x * 0.37F) + 0.01F * x);
  }
  return out;
}

// A grid of `cells` x `cells` quads: (cells + 1)^2 vertices and 6 * cells^2 indices.
inline std::vector<std::uint32_t> gridIndices(std::uint32_t cells) {
  std::vector<std::uint32_t> out;
  const std::uint32_t row = cells + 1;
  for (std::uint32_t y = 0; y < cells; ++y) {
    for (std::uint32_t x = 0; x < cells; ++x) {
      const std::uint32_t a = y * row + x;
      const std::uint32_t b = a + 1;
      const std::uint32_t c = a + row;
      const std::uint32_t d = c + 1;
      out.insert(out.end(), {a, b, c, b, d, c});
    }
  }
  return out;
}

// The indices as `stride` (2 or 4) byte little-endian values, as a glTF index buffer holds them.
inline Bytes packIndices(const std::vector<std::uint32_t> &indices, std::size_t stride) {
  Bytes out(indices.size() * stride);
  for (std::size_t i = 0; i < indices.size(); ++i) {
    for (std::size_t byte = 0; byte < stride; ++byte)
      out[i * stride + byte] = static_cast<std::byte>((indices[i] >> (8U * byte)) & 0xFFU);
  }
  return out;
}

// Vertex data (`layout.count` elements of `layout.stride` bytes) as a meshopt vertex stream.
inline Bytes encodeAttributes(const Bytes &raw, const Layout &layout) {
  std::vector<unsigned char> buffer(meshopt_encodeVertexBufferBound(layout.count, layout.stride));
  const std::size_t size = meshopt_encodeVertexBuffer(buffer.data(), buffer.size(), raw.data(),
                                                      layout.count, layout.stride);
  return bytesFrom(buffer.data(), size);
}

// A triangle list as a meshopt index buffer.
inline Bytes encodeTriangles(const std::vector<std::uint32_t> &indices, std::size_t vertex_count) {
  std::vector<unsigned char> buffer(meshopt_encodeIndexBufferBound(indices.size(), vertex_count));
  const std::size_t size =
      meshopt_encodeIndexBuffer(buffer.data(), buffer.size(), indices.data(), indices.size());
  return bytesFrom(buffer.data(), size);
}

// An index sequence as a meshopt index sequence.
inline Bytes encodeSequence(const std::vector<std::uint32_t> &indices, std::size_t vertex_count) {
  std::vector<unsigned char> buffer(meshopt_encodeIndexSequenceBound(indices.size(), vertex_count));
  const std::size_t size =
      meshopt_encodeIndexSequence(buffer.data(), buffer.size(), indices.data(), indices.size());
  return bytesFrom(buffer.data(), size);
}

// What decoding vertex data and then applying a filter must give, computed with meshoptimizer's
// own functions (the reference the Adapter's result is compared with). `compressed` is the
// meshopt vertex stream of `layout`; `filter` is one of "none", "oct", "quat", "exp", "color".
enum class Filter : std::uint8_t { none, oct, quat, exp, color };

inline void applyFilter(Bytes &bytes, Filter filter, const Layout &layout) {
  void *data = bytes.data();
  switch (filter) {
  case Filter::none:
    break;
  case Filter::oct:
    meshopt_decodeFilterOct(data, layout.count, layout.stride);
    break;
  case Filter::quat:
    meshopt_decodeFilterQuat(data, layout.count, layout.stride);
    break;
  case Filter::exp:
    meshopt_decodeFilterExp(data, layout.count, layout.stride);
    break;
  case Filter::color:
    meshopt_decodeFilterColor(data, layout.count, layout.stride);
    break;
  }
}

// Unit vectors (x, y, z, w = 1) for the octahedral filter: 4 floats per element.
inline std::vector<float> unitVectors(std::size_t count) {
  std::vector<float> out;
  out.reserve(count * 4);
  for (std::size_t i = 0; i < count; ++i) {
    const auto a = static_cast<float>(i) * 0.7F;
    const auto b = static_cast<float>(i) * 0.31F + 0.2F;
    const float x = std::cos(a) * std::cos(b);
    const float y = std::sin(b);
    const float z = std::sin(a) * std::cos(b);
    const float length = std::sqrt(x * x + y * y + z * z);
    out.insert(out.end(), {x / length, y / length, z / length, 1.0F});
  }
  return out;
}

// Unit quaternions, 4 floats per element.
inline std::vector<float> unitQuaternions(std::size_t count) {
  std::vector<float> out;
  out.reserve(count * 4);
  for (std::size_t i = 0; i < count; ++i) {
    const auto t = static_cast<float>(i);
    const float x = std::sin(t * 0.3F) + 0.1F;
    const float y = std::cos(t * 0.5F);
    const float z = std::sin(t * 0.11F) * 0.5F;
    const float w = std::cos(t * 0.23F) + 0.3F;
    const float length = std::sqrt(x * x + y * y + z * z + w * w);
    out.insert(out.end(), {x / length, y / length, z / length, w / length});
  }
  return out;
}

// RGBA colors in [0, 1], 4 floats per element.
inline std::vector<float> colors(std::size_t count) {
  std::vector<float> out;
  out.reserve(count * 4);
  for (std::size_t i = 0; i < count; ++i) {
    const auto t = static_cast<float>(i);
    out.insert(out.end(), {0.5F + 0.5F * std::sin(t * 0.4F), 0.5F + 0.5F * std::cos(t * 0.2F),
                           0.25F + 0.01F * std::fmod(t, 50.0F), 1.0F});
  }
  return out;
}

// The filter-encoded (not yet compressed) bytes of `values` for the given filter and bit count:
// the input of `encodeAttributes` for a filtered stream.
inline Bytes filterEncode(Filter filter, const Layout &layout, int bits,
                          const std::vector<float> &values) {
  Bytes out(layout.count * layout.stride);
  switch (filter) {
  case Filter::none:
    break;
  case Filter::oct:
    meshopt_encodeFilterOct(out.data(), layout.count, layout.stride, bits, values.data());
    break;
  case Filter::quat:
    meshopt_encodeFilterQuat(out.data(), layout.count, layout.stride, bits, values.data());
    break;
  case Filter::exp:
    meshopt_encodeFilterExp(out.data(), layout.count, layout.stride, bits, values.data(),
                            meshopt_EncodeExpSeparate);
    break;
  case Filter::color:
    meshopt_encodeFilterColor(out.data(), layout.count, layout.stride, bits, values.data());
    break;
  }
  return out;
}

} // namespace meshopt_fixtures

#endif // TERREATE_TESTS_MESHOPT_FIXTURES_HPP
