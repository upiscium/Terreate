#include <terreate/asset/image_cube.hpp>

#include "image_math.hpp"
#include "image_pixel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

// Determinism: see image_math.hpp and docs/architecture/asset.md, "Determinism of the CPU
// baseline". The cube map conventions and the neighbour addressing table are documented in
// docs/architecture/asset.md, "Cubemap conversion".

namespace terreate::asset {
namespace {

using namespace detail;

constexpr std::uint64_t kMaxDimension = 1ULL << 30; // keeps every index product below 2^63
constexpr std::size_t kFaces = 6;

bool isKnownLayout(CubeLayout layout) noexcept {
  switch (layout) {
  case CubeLayout::cross_horizontal:
  case CubeLayout::cross_vertical:
  case CubeLayout::strip_horizontal:
  case CubeLayout::strip_vertical:
    return true;
  }
  return false;
}

// ---- Face selection (Vulkan specification, "Cube Map Face Selection and Transformations") ----

struct FaceSelection {
  CubeFace face = CubeFace::positive_x;
  double s = 0.0; // sc / |ma|, in [-1, 1]
  double t = 0.0; // tc / |ma|, in [-1, 1]
};

// Preconditions: finite, not the zero vector.
FaceSelection selectFace(double x, double y, double z) noexcept {
  const double ax = std::fabs(x);
  const double ay = std::fabs(y);
  const double az = std::fabs(z);
  FaceSelection out;
  double sc = 0.0;
  double tc = 0.0;
  double ma = 0.0;
  if (ax >= ay && ax >= az) {
    ma = ax;
    if (x >= 0.0) {
      out.face = CubeFace::positive_x;
      sc = -z;
      tc = -y;
    } else {
      out.face = CubeFace::negative_x;
      sc = z;
      tc = -y;
    }
  } else if (ay >= az) {
    ma = ay;
    if (y >= 0.0) {
      out.face = CubeFace::positive_y;
      sc = x;
      tc = z;
    } else {
      out.face = CubeFace::negative_y;
      sc = x;
      tc = -z;
    }
  } else {
    ma = az;
    if (z >= 0.0) {
      out.face = CubeFace::positive_z;
      sc = x;
      tc = -y;
    } else {
      out.face = CubeFace::negative_z;
      sc = -x;
      tc = -y;
    }
  }
  out.s = sc / ma;
  out.t = tc / ma;
  return out;
}

// The direction of (sc, tc) on a face, the face axis being +-1.
std::array<double, 3> faceDirection(CubeFace face, double sc, double tc) noexcept {
  switch (face) {
  case CubeFace::positive_x:
    return {1.0, -tc, -sc};
  case CubeFace::negative_x:
    return {-1.0, -tc, sc};
  case CubeFace::positive_y:
    return {sc, 1.0, tc};
  case CubeFace::negative_y:
    return {sc, -1.0, -tc};
  case CubeFace::positive_z:
    return {sc, -tc, 1.0};
  case CubeFace::negative_z:
    return {-sc, -tc, -1.0};
  }
  return {0.0, 0.0, 0.0};
}

// ---- Neighbour addressing ----
//
// A tap that lies beyond a side of a face (at depth k = 0, 1, ... beyond the edge, at along-edge
// index a of the face's own side) reads the texel of the neighbouring face at the same depth from
// the shared edge and the same position along it. Each coordinate of that texel is one of:
// k, N-1-k (depth), a, N-1-a (along).
enum class Coord : std::uint8_t { depth, depth_rev, along, along_rev };
enum Side : std::uint8_t { left = 0, right = 1, top = 2, bottom = 3 };

// A tap beyond one side: its depth beyond the edge and its index along the edge.
struct EdgeTap {
  Side side;
  std::int64_t depth;
  std::int64_t along;
};

struct Link {
  CubeFace face;
  Coord x;
  Coord y;
};

constexpr Link kLinks[kFaces][4] = {
    // +X: left, right, top, bottom
    {{CubeFace::positive_z, Coord::depth_rev, Coord::along},
     {CubeFace::negative_z, Coord::depth, Coord::along},
     {CubeFace::positive_y, Coord::depth_rev, Coord::along_rev},
     {CubeFace::negative_y, Coord::depth_rev, Coord::along}},
    // -X
    {{CubeFace::negative_z, Coord::depth_rev, Coord::along},
     {CubeFace::positive_z, Coord::depth, Coord::along},
     {CubeFace::positive_y, Coord::depth, Coord::along},
     {CubeFace::negative_y, Coord::depth, Coord::along_rev}},
    // +Y
    {{CubeFace::negative_x, Coord::along, Coord::depth},
     {CubeFace::positive_x, Coord::along_rev, Coord::depth},
     {CubeFace::negative_z, Coord::along_rev, Coord::depth},
     {CubeFace::positive_z, Coord::along, Coord::depth}},
    // -Y
    {{CubeFace::negative_x, Coord::along_rev, Coord::depth_rev},
     {CubeFace::positive_x, Coord::along, Coord::depth_rev},
     {CubeFace::positive_z, Coord::along, Coord::depth_rev},
     {CubeFace::negative_z, Coord::along_rev, Coord::depth_rev}},
    // +Z
    {{CubeFace::negative_x, Coord::depth_rev, Coord::along},
     {CubeFace::positive_x, Coord::depth, Coord::along},
     {CubeFace::positive_y, Coord::along, Coord::depth_rev},
     {CubeFace::negative_y, Coord::along, Coord::depth}},
    // -Z
    {{CubeFace::positive_x, Coord::depth_rev, Coord::along},
     {CubeFace::negative_x, Coord::depth, Coord::along},
     {CubeFace::positive_y, Coord::along_rev, Coord::depth},
     {CubeFace::negative_y, Coord::along_rev, Coord::depth_rev}},
};

// The integer position of a tap on a face or panorama.
struct TapPos {
  std::int64_t x;
  std::int64_t y;
};

struct Texel {
  std::size_t face = 0;
  std::int64_t x = 0;
  std::int64_t y = 0;
};

std::int64_t coordinate(Coord kind, std::int64_t depth, std::int64_t along,
                        std::int64_t n) noexcept {
  switch (kind) {
  case Coord::depth:
    return depth;
  case Coord::depth_rev:
    return n - 1 - depth;
  case Coord::along:
    return along;
  case Coord::along_rev:
    return n - 1 - along;
  }
  return 0;
}

Texel crossEdge(std::size_t face, const EdgeTap &tap, std::int64_t n) noexcept {
  const Link &link = kLinks[face][tap.side];
  const std::int64_t k = std::min(tap.depth, n - 1); // a face smaller than the reach: its far edge
  const std::int64_t along = tap.along;
  return {static_cast<std::size_t>(link.face), coordinate(link.x, k, along, n),
          coordinate(link.y, k, along, n)};
}

// The texels that the tap (ix, iy) of `face` reads: one, or two (averaged) for a tap beyond two
// sides at a corner. Returns the number of texels.
std::size_t resolveTap(std::size_t face, const TapPos &tap, std::int64_t n,
                       std::array<Texel, 2> &out) noexcept {
  const std::int64_t ix = tap.x;
  const std::int64_t iy = tap.y;
  const bool inside_x = ix >= 0 && ix < n;
  const bool inside_y = iy >= 0 && iy < n;
  if (inside_x && inside_y) {
    out[0] = {face, ix, iy};
    return 1;
  }
  if (inside_x) {
    out[0] =
        iy < 0 ? crossEdge(face, {top, -iy - 1, ix}, n) : crossEdge(face, {bottom, iy - n, ix}, n);
    return 1;
  }
  if (inside_y) {
    out[0] =
        ix < 0 ? crossEdge(face, {left, -ix - 1, iy}, n) : crossEdge(face, {right, ix - n, iy}, n);
    return 1;
  }
  // A corner: the texel across the x side with the along index clamped, and the texel across the
  // y side with the along index clamped; both with weight 1/2.
  const std::int64_t clamped_y = std::clamp<std::int64_t>(iy, 0, n - 1);
  const std::int64_t clamped_x = std::clamp<std::int64_t>(ix, 0, n - 1);
  out[0] = ix < 0 ? crossEdge(face, {left, -ix - 1, clamped_y}, n)
                  : crossEdge(face, {right, ix - n, clamped_y}, n);
  out[1] = iy < 0 ? crossEdge(face, {top, -iy - 1, clamped_x}, n)
                  : crossEdge(face, {bottom, iy - n, clamped_x}, n);
  return 2;
}

// ---- Point-evaluated taps ----

struct Tap {
  std::int64_t index = 0;
  double weight = 0.0;
};

struct PointTaps {
  std::array<Tap, 8> taps{};
  std::size_t count = 0;
};

// The taps of the continuous position p (texel i has its centre at p = i): the texel containing
// p for `nearest` and `box`; otherwise the integers j with |j - p| < radius and weight
// kernel(j - p) (no widening: a point sample), weights of exactly 0 dropped, normalized to sum 1
// in increasing j.
void pointTaps(ResizeFilter filter, double p, PointTaps &out) noexcept {
  out.count = 0;
  const auto containing = static_cast<std::int64_t>(std::floor(p + 0.5));
  if (filter == ResizeFilter::nearest || filter == ResizeFilter::box) {
    out.taps[0] = {containing, 1.0};
    out.count = 1;
    return;
  }
  const double reach = radius(filter);
  const auto lo = static_cast<std::int64_t>(std::ceil(p - reach));
  const auto hi = static_cast<std::int64_t>(std::floor(p + reach));
  double sum = 0.0;
  for (std::int64_t j = lo; j <= hi && out.count < out.taps.size(); ++j) {
    const double w = kernel(filter, static_cast<double>(j) - p);
    if (w == 0.0)
      continue;
    out.taps[out.count++] = {j, w};
    sum += w;
  }
  if (!(sum > 0.0)) { // not expected for the defined kernels
    out.taps[0] = {containing, 1.0};
    out.count = 1;
    return;
  }
  for (std::size_t k = 0; k < out.count; ++k)
    out.taps[k].weight /= sum;
}

// A texel source: one face or one panorama.
struct Plane {
  const std::byte *data = nullptr;
  std::size_t row_pitch = 0;
};

const std::byte *texelAt(const Plane &plane, std::size_t texel, const TapPos &pos) noexcept {
  return plane.data + static_cast<std::size_t>(pos.y) * plane.row_pitch +
         static_cast<std::size_t>(pos.x) * texel;
}

// One separable evaluation: sum over y taps of wy * (sum over x taps of wx * texel), taps in
// increasing order. `fetch(pos, weight, row)` adds weight * texel(pos) to the row sums.
template <typename Fetch>
void evaluate(const Pixel &p, const PointTaps &tx, const PointTaps &ty, Channels &acc,
              const Fetch &fetch) noexcept {
  acc.fill(0.0);
  Channels row{};
  for (std::size_t j = 0; j < ty.count; ++j) {
    row.fill(0.0);
    for (std::size_t i = 0; i < tx.count; ++i)
      fetch(TapPos{tx.taps[i].index, ty.taps[j].index}, tx.taps[i].weight, row);
    const double wy = ty.taps[j].weight;
    for (std::size_t c = 0; c < p.channels; ++c)
      acc[c] += wy * row[c];
  }
}

// ---- Layout cells ----

struct Grid {
  std::uint32_t columns;
  std::uint32_t rows;
};

Grid gridOf(CubeLayout layout) noexcept {
  switch (layout) {
  case CubeLayout::cross_horizontal:
    return {4, 3};
  case CubeLayout::cross_vertical:
    return {3, 4};
  case CubeLayout::strip_horizontal:
    return {6, 1};
  case CubeLayout::strip_vertical:
    return {1, 6};
  }
  return {1, 1};
}

struct Cell {
  std::uint32_t column;
  std::uint32_t row;
  bool rotated;
};

Cell cellOf(CubeLayout layout, std::size_t face) noexcept {
  const auto f = static_cast<CubeFace>(face);
  switch (layout) {
  case CubeLayout::cross_horizontal:
    switch (f) {
    case CubeFace::positive_x:
      return {2, 1, false};
    case CubeFace::negative_x:
      return {0, 1, false};
    case CubeFace::positive_y:
      return {1, 0, false};
    case CubeFace::negative_y:
      return {1, 2, false};
    case CubeFace::positive_z:
      return {1, 1, false};
    case CubeFace::negative_z:
      return {3, 1, false};
    }
    break;
  case CubeLayout::cross_vertical:
    switch (f) {
    case CubeFace::positive_x:
      return {2, 1, false};
    case CubeFace::negative_x:
      return {0, 1, false};
    case CubeFace::positive_y:
      return {1, 0, false};
    case CubeFace::negative_y:
      return {1, 2, false};
    case CubeFace::positive_z:
      return {1, 1, false};
    case CubeFace::negative_z:
      return {1, 3, true};
    }
    break;
  case CubeLayout::strip_horizontal:
    return {static_cast<std::uint32_t>(face), 0, false};
  case CubeLayout::strip_vertical:
    return {0, static_cast<std::uint32_t>(face), false};
  }
  return {0, 0, false};
}

// Where the face of a cell sits in a layout image: the cell, its size N and the pixel size.
struct Placement {
  Cell cell;
  std::size_t size;
  std::size_t texel;
};

struct Pos {
  std::size_t x;
  std::size_t y;
};

// The bytes of one subresource, read-only or writable.
struct ConstBytes {
  const ImageSubresource *sub;
  const std::byte *data;
};
struct MutBytes {
  const ImageSubresource *sub;
  std::byte *data;
};

// Byte offset in the layout image of pixel `pos` of the face that sits in the cell (a rotated
// cell holds the face turned by 180 degrees: face pixel (x, y) is cell pixel (N-1-x, N-1-y)).
std::size_t cellOffset(const Placement &p, const ImageSubresource &layout,
                       const Pos &pos) noexcept {
  const std::size_t cx = p.cell.rotated ? p.size - 1 - pos.x : pos.x;
  const std::size_t cy = p.cell.rotated ? p.size - 1 - pos.y : pos.y;
  return layout.offset + (static_cast<std::size_t>(p.cell.row) * p.size + cy) * layout.row_pitch +
         (static_cast<std::size_t>(p.cell.column) * p.size + cx) * p.texel;
}

// Copies the N x N pixels of the face in a cell of a layout image to a face image.
void gatherFace(const Placement &p, const ConstBytes &layout, const MutBytes &face) noexcept {
  for (std::size_t y = 0; y < p.size; ++y) {
    std::byte *face_row = face.data + face.sub->offset + y * face.sub->row_pitch;
    if (!p.cell.rotated) {
      std::memcpy(face_row, layout.data + cellOffset(p, *layout.sub, {0, y}), p.size * p.texel);
      continue;
    }
    for (std::size_t x = 0; x < p.size; ++x)
      std::memcpy(face_row + x * p.texel, layout.data + cellOffset(p, *layout.sub, {x, y}),
                  p.texel);
  }
}

// Copies a face image into the cell of a layout image.
void scatterFace(const Placement &p, const MutBytes &layout, const ConstBytes &face) noexcept {
  for (std::size_t y = 0; y < p.size; ++y) {
    const std::byte *face_row = face.data + face.sub->offset + y * face.sub->row_pitch;
    if (!p.cell.rotated) {
      std::memcpy(layout.data + cellOffset(p, *layout.sub, {0, y}), face_row, p.size * p.texel);
      continue;
    }
    for (std::size_t x = 0; x < p.size; ++x)
      std::memcpy(layout.data + cellOffset(p, *layout.sub, {x, y}), face_row + x * p.texel,
                  p.texel);
  }
}

ImageData skeleton(const ImageData &like, const ImageExtent &extent, std::uint32_t layers) {
  ImageData out;
  out.format = like.format;
  out.interpretation = like.interpretation;
  out.alpha = like.alpha;
  out.extent = extent;
  out.array_layers = layers;
  out.mip_levels = 1;
  out.custom = like.custom;
  out.unsupported = like.unsupported;
  return out;
}

// Allocates the result of `like` with the given extent and layers (tight, zero filled).
terreate::Result<ImageData> allocate(const ImageData &like, const ImageExtent &extent,
                                     std::uint32_t layers) {
  auto layout = packedLayout(like.format, extent, 1, layers);
  if (!layout)
    return std::unexpected(std::move(layout.error()));
  ImageData out = skeleton(like, extent, layers);
  out.data.resize(layout->byte_size);
  out.subresources = std::move(layout->subresources);
  return out;
}

// The checks every cube input shares (after validate): 2D, a positive multiple of 6 layers,
// square faces.
terreate::Result<void> checkCube(const ImageData &cube, const char *op) {
  if (cube.extent.depth != 1)
    return std::unexpected(makeError(ImageProcessError::unsupported_volume, op,
                                     "depth " + std::to_string(cube.extent.depth)));
  if (cube.array_layers == 0 || cube.array_layers % kFaces != 0)
    return std::unexpected(makeError(ImageProcessError::invalid_cube_layers, op,
                                     std::to_string(cube.array_layers) + " layers"));
  if (cube.extent.width != cube.extent.height)
    return std::unexpected(
        makeError(ImageProcessError::cube_not_square, op,
                  std::to_string(cube.extent.width) + "x" + std::to_string(cube.extent.height)));
  return {};
}

// The size of a cell of `image` in `layout`, or 0 when the extent does not match.
std::uint32_t cellSize(const ImageExtent &extent, CubeLayout layout) noexcept {
  const Grid grid = gridOf(layout);
  if (extent.width % grid.columns != 0 || extent.height % grid.rows != 0)
    return 0;
  const std::uint32_t w = extent.width / grid.columns;
  const std::uint32_t h = extent.height / grid.rows;
  return w == h ? w : 0;
}

// ---- Equirectangular mapping ----
//
// Longitude lambda = atan2(x, z) (0 at +Z, +pi/2 at +X), latitude phi = atan2(y, sqrt(x^2 + z^2)).
// Panorama position u = lambda / (2 pi) + 1/2 from the left, v = 1/2 - phi / pi from the top.

constexpr double kTwoPi = 2.0 * kPi;

terreate::Result<ResizeFilter> checkFilter(const std::optional<ResizeFilter> &filter,
                                           const char *op) {
  if (!filter.has_value())
    return std::unexpected(
        makeError(ImageProcessError::filter_not_selected, op, "the filter is empty"));
  if (!isKnown(*filter))
    return std::unexpected(makeError(ImageProcessError::invalid_filter, op,
                                     std::to_string(static_cast<unsigned>(*filter))));
  return *filter;
}

terreate::Result<void> checkTarget(std::uint32_t width, std::uint32_t height,
                                   const DecodeLimits &limits, const char *op) {
  if (width == 0 || height == 0)
    return std::unexpected(makeError(ImageProcessError::invalid_extent, op,
                                     std::to_string(width) + "x" + std::to_string(height)));
  if (auto size = checkImageSize(width, height, 1, limits); !size)
    return std::unexpected(std::move(size.error()));
  if (std::max<std::uint64_t>(width, height) > kMaxDimension)
    return std::unexpected(
        makeError(ImageProcessError::size_overflow, op, "a dimension above 2^30"));
  return {};
}

} // namespace

// ---- Public conventions ----

auto cubeFaceCoordinate(double x, double y, double z) noexcept
    -> std::optional<CubeFaceCoordinate> {
  if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
    return std::nullopt;
  if (x == 0.0 && y == 0.0 && z == 0.0)
    return std::nullopt;
  const FaceSelection selection = selectFace(x, y, z);
  return CubeFaceCoordinate{selection.face, 0.5 * (selection.s + 1.0), 0.5 * (selection.t + 1.0)};
}

auto cubeDirection(CubeFace face, double u, double v) noexcept -> std::array<double, 3> {
  return faceDirection(face, 2.0 * u - 1.0, 2.0 * v - 1.0);
}

// ---- Rearrangement ----

auto facesToCube(const ImageData &image, CubeLayout layout) -> terreate::Result<ImageData> {
  constexpr const char *op = "asset::facesToCube";
  if (auto valid = validate(image); !valid)
    return std::unexpected(std::move(valid.error()));
  if (!isKnownLayout(layout))
    return std::unexpected(makeError(ImageProcessError::invalid_layout, op,
                                     "layout " + std::to_string(static_cast<unsigned>(layout))));
  if (image.extent.depth != 1)
    return std::unexpected(makeError(ImageProcessError::unsupported_volume, op,
                                     "depth " + std::to_string(image.extent.depth)));
  const std::uint32_t n = cellSize(image.extent, layout);
  if (n == 0)
    return std::unexpected(
        makeError(ImageProcessError::invalid_layout, op,
                  std::to_string(image.extent.width) + "x" + std::to_string(image.extent.height)));
  if (image.array_layers > std::numeric_limits<std::uint32_t>::max() / kFaces)
    return std::unexpected(makeError(ImageProcessError::size_overflow, op, "too many layers"));
  auto result = allocate(image, {n, n, 1}, image.array_layers * static_cast<std::uint32_t>(kFaces));
  if (!result)
    return result;
  const std::size_t texel = byteSize(image.format);
  for (std::uint32_t cube = 0; cube < image.array_layers; ++cube) {
    const ImageSubresource &from = *image.find(0, cube);
    for (std::size_t face = 0; face < kFaces; ++face) {
      const ImageSubresource &to = *result->find(0, cube * static_cast<std::uint32_t>(kFaces) +
                                                        static_cast<std::uint32_t>(face));
      gatherFace({cellOf(layout, face), n, texel}, {&from, image.data.data()},
                 {&to, result->data.data()});
    }
  }
  return result;
}

auto facesToCube(std::span<const ImageData> faces) -> terreate::Result<ImageData> {
  constexpr const char *op = "asset::facesToCube";
  for (const ImageData &face : faces)
    if (auto valid = validate(face); !valid)
      return std::unexpected(std::move(valid.error()));
  if (faces.empty() || faces.size() % kFaces != 0)
    return std::unexpected(makeError(ImageProcessError::invalid_cube_layers, op,
                                     std::to_string(faces.size()) + " images"));
  const ImageData &first = faces.front();
  if (first.extent.width != first.extent.height)
    return std::unexpected(
        makeError(ImageProcessError::cube_not_square, op,
                  std::to_string(first.extent.width) + "x" + std::to_string(first.extent.height)));
  for (const ImageData &face : faces) {
    if (face.extent.depth != 1)
      return std::unexpected(makeError(ImageProcessError::unsupported_volume, op,
                                       "depth " + std::to_string(face.extent.depth)));
    if (face.array_layers != 1 || face.format != first.format ||
        face.interpretation != first.interpretation || face.alpha != first.alpha ||
        face.extent != first.extent)
      return std::unexpected(makeError(ImageProcessError::face_mismatch, op,
                                       "the face images differ or have several layers"));
  }
  if (faces.size() > std::numeric_limits<std::uint32_t>::max())
    return std::unexpected(makeError(ImageProcessError::size_overflow, op, "too many images"));
  auto result = allocate(first, first.extent, static_cast<std::uint32_t>(faces.size()));
  if (!result)
    return result;
  const std::size_t texel = byteSize(first.format);
  const std::size_t row_bytes = static_cast<std::size_t>(first.extent.width) * texel;
  for (std::size_t i = 0; i < faces.size(); ++i) {
    const ImageSubresource &from = *faces[i].find(0, 0);
    const ImageSubresource &to = *result->find(0, static_cast<std::uint32_t>(i));
    for (std::size_t y = 0; y < first.extent.height; ++y)
      std::memcpy(result->data.data() + to.offset + y * to.row_pitch,
                  faces[i].data.data() + from.offset + y * from.row_pitch, row_bytes);
  }
  return result;
}

auto cubeToFaces(const ImageData &cube, CubeLayout layout) -> terreate::Result<ImageData> {
  constexpr const char *op = "asset::cubeToFaces";
  if (auto valid = validate(cube); !valid)
    return std::unexpected(std::move(valid.error()));
  if (!isKnownLayout(layout))
    return std::unexpected(makeError(ImageProcessError::invalid_layout, op,
                                     "layout " + std::to_string(static_cast<unsigned>(layout))));
  if (auto shape = checkCube(cube, op); !shape)
    return std::unexpected(std::move(shape.error()));
  const Grid grid = gridOf(layout);
  const std::uint64_t width = static_cast<std::uint64_t>(grid.columns) * cube.extent.width;
  const std::uint64_t height = static_cast<std::uint64_t>(grid.rows) * cube.extent.height;
  if (std::max(width, height) > kMaxDimension)
    return std::unexpected(
        makeError(ImageProcessError::size_overflow, op, "a dimension above 2^30"));
  const std::uint32_t cubes = cube.array_layers / static_cast<std::uint32_t>(kFaces);
  auto result = allocate(
      cube, {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 1}, cubes);
  if (!result)
    return result;
  const std::size_t texel = byteSize(cube.format);
  for (std::uint32_t c = 0; c < cubes; ++c) {
    const ImageSubresource &to = *result->find(0, c);
    for (std::size_t face = 0; face < kFaces; ++face) {
      const ImageSubresource &from =
          *cube.find(0, c * static_cast<std::uint32_t>(kFaces) + static_cast<std::uint32_t>(face));
      scatterFace({cellOf(layout, face), cube.extent.width, texel}, {&to, result->data.data()},
                  {&from, cube.data.data()});
    }
  }
  return result;
}

auto cubeToFaces(const ImageData &cube) -> terreate::Result<std::vector<ImageData>> {
  constexpr const char *op = "asset::cubeToFaces";
  if (auto valid = validate(cube); !valid)
    return std::unexpected(std::move(valid.error()));
  if (auto shape = checkCube(cube, op); !shape)
    return std::unexpected(std::move(shape.error()));
  std::vector<ImageData> faces;
  faces.reserve(cube.array_layers);
  const std::size_t row_bytes = static_cast<std::size_t>(cube.extent.width) * byteSize(cube.format);
  for (std::uint32_t layer = 0; layer < cube.array_layers; ++layer) {
    auto face = allocate(cube, cube.extent, 1);
    if (!face)
      return std::unexpected(std::move(face.error()));
    const ImageSubresource &from = *cube.find(0, layer);
    const ImageSubresource &to = *face->find(0, 0);
    for (std::size_t y = 0; y < cube.extent.height; ++y)
      std::memcpy(face->data.data() + to.offset + y * to.row_pitch,
                  cube.data.data() + from.offset + y * from.row_pitch, row_bytes);
    faces.push_back(std::move(*face));
  }
  return faces;
}

// ---- Resampling ----

auto equirectangularToCube(const ImageData &image, const EquirectToCubeOptions &options)
    -> terreate::Result<ImageData> {
  constexpr const char *op = "asset::equirectangularToCube";
  if (auto valid = validate(image); !valid)
    return std::unexpected(std::move(valid.error()));
  auto filter = checkFilter(options.filter, op);
  if (!filter)
    return std::unexpected(std::move(filter.error()));
  if (auto target = checkTarget(options.face_size, options.face_size, options.limits, op); !target)
    return std::unexpected(std::move(target.error()));
  if (image.extent.depth != 1)
    return std::unexpected(makeError(ImageProcessError::unsupported_volume, op,
                                     "depth " + std::to_string(image.extent.depth)));
  if (std::max<std::uint64_t>(image.extent.width, image.extent.height) > kMaxDimension ||
      image.array_layers > std::numeric_limits<std::uint32_t>::max() / kFaces)
    return std::unexpected(
        makeError(ImageProcessError::size_overflow, op, "a dimension above 2^30"));
  const std::uint32_t n = options.face_size;
  const ImageExtent extent{n, n, 1};
  auto layout = packedLayout(image.format, extent, 1,
                             image.array_layers * static_cast<std::uint32_t>(kFaces));
  if (!layout)
    return std::unexpected(std::move(layout.error()));
  if (static_cast<std::uint64_t>(layout->byte_size) > options.max_output_bytes)
    return std::unexpected(makeError(ImageProcessError::output_too_large, op,
                                     std::to_string(layout->byte_size) + " bytes, at most " +
                                         std::to_string(options.max_output_bytes)));
  ImageData result =
      skeleton(image, extent, image.array_layers * static_cast<std::uint32_t>(kFaces));
  result.data.resize(layout->byte_size);
  result.subresources = std::move(layout->subresources);

  const Pixel pixel = makePixel(image, options.filter_in_stored_space, options.renormalize_normals);
  const auto width = static_cast<std::int64_t>(image.extent.width);
  const auto height = static_cast<std::int64_t>(image.extent.height);
  const double fw = static_cast<double>(image.extent.width);
  const double fh = static_cast<double>(image.extent.height);
  const double fn = static_cast<double>(n);
  Channels acc{};
  Channels texel_values{};
  PointTaps tx;
  PointTaps ty;
  for (std::uint32_t layer = 0; layer < image.array_layers; ++layer) {
    const ImageSubresource &base = *image.find(0, layer);
    const Plane plane{image.data.data() + base.offset, base.row_pitch};
    for (std::size_t face = 0; face < kFaces; ++face) {
      const ImageSubresource &to = *result.find(0, layer * static_cast<std::uint32_t>(kFaces) +
                                                       static_cast<std::uint32_t>(face));
      std::byte *dst = result.data.data() + to.offset;
      for (std::uint32_t y = 0; y < n; ++y) {
        const double tc = (2.0 * static_cast<double>(y) + 1.0 - fn) / fn;
        for (std::uint32_t x = 0; x < n; ++x) {
          const double sc = (2.0 * static_cast<double>(x) + 1.0 - fn) / fn;
          const std::array<double, 3> d = faceDirection(static_cast<CubeFace>(face), sc, tc);
          const double lambda = detAtan2(d[0], d[2]);
          const double phi = detAtan2(d[1], std::sqrt(d[0] * d[0] + d[2] * d[2]));
          const double p = (lambda / kTwoPi + 0.5) * fw - 0.5;
          const double q = (0.5 - phi / kPi) * fh - 0.5;
          pointTaps(*filter, p, tx);
          pointTaps(*filter, q, ty);
          evaluate(pixel, tx, ty, acc, [&](const TapPos &tap, double weight, Channels &row) {
            const std::int64_t wrapped = ((tap.x % width) + width) % width; // longitude wraps
            const std::int64_t clamped = std::clamp<std::int64_t>(tap.y, 0, height - 1);
            load(pixel, texelAt(plane, pixel.texel, {wrapped, clamped}), texel_values);
            for (std::size_t c = 0; c < pixel.channels; ++c)
              row[c] += weight * texel_values[c];
          });
          store(pixel, acc,
                dst + static_cast<std::size_t>(y) * to.row_pitch +
                    static_cast<std::size_t>(x) * pixel.texel);
        }
      }
    }
  }
  if (auto valid = validate(result); !valid)
    return std::unexpected(std::move(valid.error()));
  return result;
}

auto cubeToEquirectangular(const ImageData &cube, const CubeToEquirectOptions &options)
    -> terreate::Result<ImageData> {
  constexpr const char *op = "asset::cubeToEquirectangular";
  if (auto valid = validate(cube); !valid)
    return std::unexpected(std::move(valid.error()));
  auto filter = checkFilter(options.filter, op);
  if (!filter)
    return std::unexpected(std::move(filter.error()));
  if (auto target = checkTarget(options.width, options.height, options.limits, op); !target)
    return std::unexpected(std::move(target.error()));
  if (auto shape = checkCube(cube, op); !shape)
    return std::unexpected(std::move(shape.error()));
  if (cube.extent.width > kMaxDimension)
    return std::unexpected(
        makeError(ImageProcessError::size_overflow, op, "a dimension above 2^30"));
  const std::uint32_t cubes = cube.array_layers / static_cast<std::uint32_t>(kFaces);
  const ImageExtent extent{options.width, options.height, 1};
  auto layout = packedLayout(cube.format, extent, 1, cubes);
  if (!layout)
    return std::unexpected(std::move(layout.error()));
  if (static_cast<std::uint64_t>(layout->byte_size) > options.max_output_bytes)
    return std::unexpected(makeError(ImageProcessError::output_too_large, op,
                                     std::to_string(layout->byte_size) + " bytes, at most " +
                                         std::to_string(options.max_output_bytes)));
  ImageData result = skeleton(cube, extent, cubes);
  result.data.resize(layout->byte_size);
  result.subresources = std::move(layout->subresources);

  const Pixel pixel = makePixel(cube, options.filter_in_stored_space, options.renormalize_normals);
  const auto n = static_cast<std::int64_t>(cube.extent.width);
  const double half_n = 0.5 * static_cast<double>(n);
  const double fw = static_cast<double>(options.width);
  const double fh = static_cast<double>(options.height);

  // sin(lambda), cos(lambda) per column and sin(phi), cos(phi) per row, with lambda = pi * a,
  // a = (2x + 1 - W) / W and phi = pi * b, b = (H - 2y - 1) / (2H).
  std::vector<double> sin_lambda(options.width);
  std::vector<double> cos_lambda(options.width);
  for (std::uint32_t x = 0; x < options.width; ++x) {
    const double a = (2.0 * static_cast<double>(x) + 1.0 - fw) / fw;
    sin_lambda[x] = sinPiSigned(a);
    cos_lambda[x] = cosPi(a);
  }
  Channels acc{};
  Channels texel_values{};
  PointTaps tx;
  PointTaps ty;
  std::array<Texel, 2> texels{};
  for (std::uint32_t c = 0; c < cubes; ++c) {
    std::array<Plane, kFaces> planes{};
    for (std::size_t face = 0; face < kFaces; ++face) {
      const ImageSubresource &from =
          *cube.find(0, c * static_cast<std::uint32_t>(kFaces) + static_cast<std::uint32_t>(face));
      planes[face] = {cube.data.data() + from.offset, from.row_pitch};
    }
    const ImageSubresource &to = *result.find(0, c);
    std::byte *dst = result.data.data() + to.offset;
    for (std::uint32_t y = 0; y < options.height; ++y) {
      const double b = (fh - 2.0 * static_cast<double>(y) - 1.0) / (2.0 * fh);
      const double sin_phi = sinPiSigned(b);
      const double cos_phi = cosPi(b);
      for (std::uint32_t x = 0; x < options.width; ++x) {
        const FaceSelection selection =
            selectFace(sin_lambda[x] * cos_phi, sin_phi, cos_lambda[x] * cos_phi);
        const auto face = static_cast<std::size_t>(selection.face);
        const double p = (selection.s + 1.0) * half_n - 0.5;
        const double q = (selection.t + 1.0) * half_n - 0.5;
        pointTaps(*filter, p, tx);
        pointTaps(*filter, q, ty);
        evaluate(pixel, tx, ty, acc, [&](const TapPos &tap, double weight, Channels &row) {
          const std::size_t count = resolveTap(face, tap, n, texels);
          const double share = count == 1 ? weight : 0.5 * weight;
          for (std::size_t k = 0; k < count; ++k) {
            const Texel &t = texels[k];
            load(pixel, texelAt(planes[t.face], pixel.texel, {t.x, t.y}), texel_values);
            for (std::size_t ch = 0; ch < pixel.channels; ++ch)
              row[ch] += share * texel_values[ch];
          }
        });
        store(pixel, acc,
              dst + static_cast<std::size_t>(y) * to.row_pitch +
                  static_cast<std::size_t>(x) * pixel.texel);
      }
    }
  }
  if (auto valid = validate(result); !valid)
    return std::unexpected(std::move(valid.error()));
  return result;
}

} // namespace terreate::asset
