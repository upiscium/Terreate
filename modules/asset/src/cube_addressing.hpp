#ifndef TERREATE_ASSET_CUBE_ADDRESSING_HPP
#define TERREATE_ASSET_CUBE_ADDRESSING_HPP

// Private to the Asset library (not installed): the neighbour addressing of a cube map, shared by
// the cube conversion (image_cube.cpp) and the specular prefilter (ibl_specular.cpp). The table
// and its derivation are documented in docs/architecture/asset.md, "Cubemap conversion".

#include <terreate/asset/image_cube.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace terreate::asset::detail {

inline constexpr std::size_t kCubeFaceCount = 6;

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

inline constexpr Link kLinks[kCubeFaceCount][4] = {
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

inline std::int64_t coordinate(Coord kind, std::int64_t depth, std::int64_t along,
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

inline Texel crossEdge(std::size_t face, const EdgeTap &tap, std::int64_t n) noexcept {
  const Link &link = kLinks[face][tap.side];
  const std::int64_t k = std::min(tap.depth, n - 1); // a face smaller than the reach: its far edge
  const std::int64_t along = tap.along;
  return {static_cast<std::size_t>(link.face), coordinate(link.x, k, along, n),
          coordinate(link.y, k, along, n)};
}

// The texels that the tap (ix, iy) of `face` reads: one, or two (averaged) for a tap beyond two
// sides at a corner. Returns the number of texels.
inline std::size_t resolveTap(std::size_t face, const TapPos &tap, std::int64_t n,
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

} // namespace terreate::asset::detail

#endif // TERREATE_ASSET_CUBE_ADDRESSING_HPP
