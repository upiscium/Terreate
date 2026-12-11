#ifndef TERREATE_GEOMETRY_RAY_HPP
#define TERREATE_GEOMETRY_RAY_HPP

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>

#include <terreate/core/result.hpp>
#include <terreate/geometry/bounds.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/geometry/vector.hpp>

namespace terreate::geometry {

// RAY PARAMETER (`t`) SEMANTICS (shared by every function of this header and of pick.hpp).
//
// A ray is the set of points `origin + t * direction` for `t` in `[t_min, t_max]`. The direction
// is NOT required to be a unit vector and is never normalised behind the caller's back, so `t` is
// measured in units of the direction vector: with a unit direction `t` is a distance; with
// another direction `t` is a distance divided by `length(direction)`. Every hit parameter
// returned by a query is in the units of the ray it was given. This is what makes a ray
// transformed into the local space of a mesh (`transformRay`) report the same `t` as the world
// ray, and what makes the ray of `screenToRay` span the near plane (`t = 0`) to the far plane
// (`t = 1`).
//
// Hot-path queries (`rayAabb`, `raySphere`, `rayTriangle`, `pickNearestAabb`, `pickSortedAabbs`)
// do not validate their input (design rule of Geometry). A NaN anywhere in the ray or the
// shape gives an unspecified result of the documented type: it never crashes and has no
// undefined behaviour, and in practice it is a miss. A zero direction is a miss (or, for the
// slab test, a hit only when the origin is inside the box). Validate a ray once with `makeRay`.

/// A ray, see the parameter semantics above. Invariant for a VALID ray (`makeRay`): finite
/// `origin` and `direction`, `direction` not zero, `0 <= t_min <= t_max`, `t_min` finite and
/// `t_max` finite or `+infinity`.
struct Ray {
  /// The start point.
  Vec3 origin;
  /// The direction; need not be a unit vector, must not be zero.
  Vec3 direction;
  /// The smallest accepted parameter, normally 0.
  float t_min;
  /// The largest accepted parameter. May be `std::numeric_limits<float>::infinity()`: a ray
  /// without an end.
  float t_max;
};

/// The part `[t_near, t_far]` of a ray that lies inside a volume, clipped to `[t_min, t_max]`.
/// With the origin inside the volume `t_near` is `t_min` (the ray starts inside). `t_far` is
/// `t_max` when the ray leaves the volume after `t_max`, and may then be infinite.
struct RayInterval {
  /// The first parameter inside the volume (at least `t_min`).
  float t_near;
  /// The last parameter inside the volume (at most `t_max`).
  float t_far;
};

/// The face of a triangle that a triangle test refuses (back-face culling is the usual choice for
/// picking solid meshes).
enum class CullMode : std::uint8_t {
  /// Both faces can be hit. Required for double-sided surfaces.
  none = 1,
  /// A hit from the BACK is a miss: only a triangle seen counter-clockwise from the ray origin
  /// side is hit.
  back,
  /// A hit from the FRONT is a miss.
  front,
};

/// A triangle by its three vertices. Front face: the vertices appear COUNTER-CLOCKWISE when seen
/// from the front, the winding convention of Geometry (Vulkan with `frontFace =
/// COUNTER_CLOCKWISE`); the front normal is `cross(v1 - v0, v2 - v0)`.
struct Triangle {
  /// The first vertex.
  Vec3 v0;
  /// The second vertex.
  Vec3 v1;
  /// The third vertex.
  Vec3 v2;
};

/// The options of the triangle tests. Every field is required: there are no defaults, and a
/// zero-initialised value is refused by `rayMesh` / `rayMeshAll` (`invalid_option`).
struct TriangleOptions {
  /// The face to refuse; 0 is invalid.
  CullMode cull;
  /// The determinant threshold of Moller-Trumbore: a ray with `|det| <= epsilon` is treated as
  /// parallel to the triangle and misses. `det = dot(cross(direction, e2), e1)` with
  /// `e1 = v1 - v0`, `e2 = v2 - v0` is `|direction| * |cross(e1, e2)|` times the cosine of the
  /// angle between the ray and the normal, so the threshold is ABSOLUTE and scales with the
  /// direction length and with the triangle size squared. A usable value for geometry of roughly
  /// unit scale (edges of 0.01 to 1000 units) and a unit direction is `1e-12`; scale it with the
  /// units when the geometry is much smaller (a millimetre mesh in metres) or larger. `0` accepts
  /// every non-zero determinant. Must be finite and not negative (`rayMesh` checks that).
  double epsilon;
};

/// The hit of a triangle test.
struct TriangleHit {
  /// The ray parameter of the hit, in the units of the ray (`t_min <= t <= t_max`).
  float t;
  /// The barycentric weight of `v1`.
  float u;
  /// The barycentric weight of `v2`. The point is `(1 - u - v) * v0 + u * v1 + v * v2`.
  float v;
  /// `true` when the ray hit the front face (counter-clockwise as seen from the ray origin side,
  /// that is `dot(direction, normal) < 0`).
  bool front_face;
};

/// Checks a ray and returns it: the origin and the direction finite, the direction not zero,
/// `t_min` finite and not negative, `t_max` not NaN, not `-infinity` and `>= t_min` (`+infinity` is
/// allowed). Rays with a negative `t_min` (a line that extends behind the origin) are refused here
/// on purpose: move the origin instead. The hot-path queries accept them.
///
/// Errors (`GeometryError`): `non_finite_input` for a NaN or infinite origin, direction or
/// `t_min`, or a NaN `t_max`; `degenerate_ray` for a zero direction, a negative `t_min`, or
/// `t_max < t_min`.
[[nodiscard]] auto makeRay(const Ray &candidate) -> Result<Ray>;

/// The same ray with a unit-length direction: the direction is divided by its length (binary64,
/// rounded once), and `t_min` and `t_max` are MULTIPLIED by the length (binary64, rounded once; an
/// infinite `t_max` stays infinite), so the new ray covers the same points and `t` is now a
/// distance. This is explicit and never done by a query. Needed by a caller that wants distances
/// rather than parameters.
///
/// Errors: those of `makeRay` (the ray must be valid).
[[nodiscard]] auto normalizedRay(const Ray &ray) -> Result<Ray>;

/// The ray in another space, by an AFFINE matrix: the origin is transformed as a point and the
/// direction by the linear part only (no translation), in binary64 rounded once. `t_min` and
/// `t_max` are copied unchanged and the direction is NOT renormalised, so a point at parameter `t`
/// of the new ray is the image of the point at parameter `t` of the old ray: hit parameters of a
/// query against geometry in the new space are valid for the old ray too, also under a scale.
///
/// To query a mesh stored in LOCAL space that is placed in the world by `world_from_local`, pass
/// `invertAffine(world_from_local)` here (see `rayMesh` and docs/architecture/geometry.md).
///
/// Errors: `non_finite_input` for a non-finite matrix element or a result that does not fit in a
/// `float`; `invalid_matrix` when the bottom row is not `(0, 0, 0, 1)` within
/// `affine_row_tolerance`; `degenerate_ray` when the transformed direction is zero (the linear
/// part collapses it).
[[nodiscard]] auto transformRay(const Mat4 &matrix, const Ray &ray) -> Result<Ray>;

/// The part of `ray` inside `box` (slab method). Not validated; documented behaviour:
///
/// - Each axis constrains the ray to an interval of parameters, computed in binary64 as
///   `(bound - origin) / direction` (one correctly rounded quotient). An axis whose direction
///   component is `0` (either sign of zero) is not divided: the origin must satisfy
///   `min <= origin <= max` on it (faces included) or the ray misses, otherwise the axis puts
///   no constraint.
/// - The ray hits iff `max(t_min, near of every axis) <= min(t_max, far of every axis)` with
///   NON-strict comparison: touching the surface (a face, an edge or a vertex, or a box of zero
///   thickness) is a hit and a ray that grazes a corner has `t_near == t_far`. The comparison is
///   exact on the binary64 quotients: for coordinates whose quotients are exactly representable
///   (axis-aligned rays, dyadic values) a ray that touches the surface in the exact sense is a
///   hit; for others a ray within one binary64 rounding (about 1e-16 relative) of tangency may
///   be decided either way.
/// - `t_near`/`t_far` are clipped to `[t_min, t_max]` and rounded to `float` to nearest
///   (monotonic, so the interval never leaves `[t_min, t_max]`). An origin inside the box gives
///   `t_near == t_min`; an origin on the surface counts as inside. `t_max` may be infinite, and
///   then `t_far` may be infinite (an unbounded axis).
/// - A box behind the origin (all parameters below `t_min`) is a miss. NaN gives a miss.
[[nodiscard]] auto rayAabb(const Ray &ray, const Aabb &box) noexcept -> std::optional<RayInterval>;

/// The part of `ray` inside `sphere`. Not validated. Formula (binary64), with `oc = origin -
/// center`, `a = dot(d, d)`, the parameter of the closest approach `tc = -dot(oc, d) / a` and the
/// perpendicular offset `q = oc + tc * d`: the line is inside the sphere for `tc +- sqrt((r*r -
/// dot(q, q)) / a)`. This form takes the difference `r*r - |q|^2` of two small numbers after
/// removing the large component along the ray, which is stable when the origin is far from the
/// sphere (the textbook `b*b - a*c` loses all digits there).
///
/// Touching (`r*r - dot(q, q) == 0`, a tangent ray) is a hit with `t_near == t_far`. The result is
/// clipped to `[t_min, t_max]`; with the origin INSIDE the sphere `t_near == t_min` (the ray
/// starts inside) and `t_far` is the exit. A sphere entirely behind the origin or beyond `t_max`
/// is a miss. A zero direction, a NaN or a negative radius is a miss.
[[nodiscard]] auto raySphere(const Ray &ray, const Sphere &sphere) noexcept
    -> std::optional<RayInterval>;

/// The hit of `ray` with `triangle` (Moller-Trumbore in binary64, the products and sums in a
/// fixed order). Not validated. Rules:
///
/// - `det = dot(e1, cross(direction, e2))`. A ray with `!(|det| > options.epsilon)` (parallel,
///   including a degenerate triangle, and NaN) misses.
/// - The front face is the one for which the ray runs against the counter-clockwise normal:
///   `det > 0`. `CullMode::back` accepts only `det > epsilon`, `CullMode::front` only
///   `det < -epsilon`, `CullMode::none` both. `TriangleHit::front_face` is `det > 0`. A
///   `CullMode` outside the enumeration behaves as `none`.
/// - INCLUSIVE edges and vertices: the hit needs `u >= 0`, `v >= 0` and `u + v <= 1`, tested as
///   exact comparisons of the binary64 numerators with the determinant (before the division, so
///   that an exactly representable point on an edge or vertex is always a hit and no division
///   rounds it out). A ray within one binary64 rounding of an edge may be decided either way.
/// - `t = dot(e2, cross(origin - v0, e1)) / det` must be in `[t_min, t_max]` (inclusive; a
///   triangle behind the origin is a miss); `t`, `u` and `v` are rounded to `float` once.
[[nodiscard]] auto rayTriangle(const Ray &ray, const Triangle &triangle,
                               const TriangleOptions &options) noexcept
    -> std::optional<TriangleHit>;

/// The hit of a mesh ray query: the NEAREST triangle.
struct MeshHit {
  /// The index of the triangle (`i` for the vertices `indices[3i..3i+2]`, or `3i..3i+2` when the
  /// mesh is not indexed).
  std::uint32_t triangle_index;
  /// The ray parameter, in the units of the ray.
  float t;
  /// The barycentric weight of the second vertex of the triangle.
  float u;
  /// The barycentric weight of the third vertex of the triangle.
  float v;
  /// `true` for a hit on the front face (counter-clockwise from the ray origin side).
  bool front_face;
};

/// The options of the mesh ray queries. Every field is required (no defaults).
struct MeshRayOptions {
  /// The triangle test options. Validated by the mesh queries: `cull` must be one of the
  /// enumerators and `epsilon` finite and not negative, else `invalid_option`.
  TriangleOptions triangle;
  /// `true`: every position of every triangle is checked for NaN and infinity (`non_finite_input`
  /// on the first non-finite one, nothing is returned). `false`: it is not, a NaN or infinite
  /// position makes the triangles that use it miss, and a large mesh that was validated once
  /// (`computeAabb` validates a mesh too) avoids the repeated check. INDEX RANGE is checked in both
  /// cases (it protects memory): an index not below the vertex count is `index_out_of_range`.
  bool validate_input;
};

// MESH RAY QUERIES (brute force over every triangle, no acceleration structure).
//
// - The mesh is in the space of its own positions (LOCAL space). To query a mesh placed in the
//   world by `world_from_local`, transform the ray into local space with
//   `transformRay(invertAffine(world_from_local), ray)` and call the query with the local ray:
//   the parameters are the same for the world ray (see `transformRay`).
// - Layout: `positions` holds vertices of `stride_floats` floats, the position at the start of
//   each (as `computeAabb`). Triangle `i` uses the vertices `indices[3i], indices[3i+1],
//   indices[3i+2]` (indexed) or `3i, 3i+1, 3i+2` (not indexed). The vertex count (not indexed) or
//   the index count (indexed) must be a multiple of 3. No primitive-restart value is recognised.
// - The ray is validated like `makeRay` (an invalid ray is an error, not a miss).
// - Errors (`GeometryError`): `invalid_option` for a stride below 3 floats, a position span
//   that is not a multiple of the stride, a vertex or index count that is not a multiple of 3, or
//   an invalid `MeshRayOptions::triangle`; `non_finite_input` / `degenerate_ray` for an invalid
//   ray, or a non-finite position with `validate_input`; `index_out_of_range` for an index not
//   below the vertex count, or a triangle count above 2^32; `output_too_small` for
//   `rayMeshAll`.
// - A miss is `std::nullopt` inside a successful `Result`, not an error.
// - Deterministic: triangles are tested in index order. Ties (equal `t` after rounding to
//   `float`, for example a ray through a shared edge) go to the smaller triangle index.

/// The nearest hit of `ray` against a non-indexed triangle list. See the contract above.
[[nodiscard]] auto rayMesh(const Ray &ray, std::span<const float> positions,
                           std::size_t stride_floats, const MeshRayOptions &options)
    -> Result<std::optional<MeshHit>>;

/// The nearest hit of `ray` against an indexed triangle list (`u16` or `u32` indices). See the
/// contract above.
[[nodiscard]] auto rayMesh(const Ray &ray, std::span<const float> positions,
                           std::size_t stride_floats, const IndexSpan &indices,
                           const MeshRayOptions &options) -> Result<std::optional<MeshHit>>;

/// EVERY hit of `ray` against a non-indexed triangle list, written sorted by `(t,
/// triangle_index)` ascending into `out_hits`; returns the number written. CAPACITY RULE (as
/// `cullAabbs`): `out_hits.size()` must be at least the number of triangles, checked up front
/// whatever the number of hits, else `output_too_small` and nothing is written (after another error
/// the content of `out_hits` is unspecified).
[[nodiscard]] auto rayMeshAll(const Ray &ray, std::span<const float> positions,
                              std::size_t stride_floats, const MeshRayOptions &options,
                              std::span<MeshHit> out_hits) -> Result<std::size_t>;

/// EVERY hit against an indexed triangle list, sorted and bounded like the non-indexed overload.
[[nodiscard]] auto rayMeshAll(const Ray &ray, std::span<const float> positions,
                              std::size_t stride_floats, const IndexSpan &indices,
                              const MeshRayOptions &options, std::span<MeshHit> out_hits)
    -> Result<std::size_t>;

} // namespace terreate::geometry

#endif // TERREATE_GEOMETRY_RAY_HPP
