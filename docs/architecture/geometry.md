# Geometry: value types, conventions and numerics (#326, #327, #328)

`Terreate::Geometry` (`terreate::geometry`) is a CPU-only Module for the math behind bounds, culling and
picking. Its first part, described here, fixes the contract that every later part builds on: the plain
data types, the small pure helpers, the conventions (handedness, clip space, matrix layout, winding), the
numerics policy and the error values. The algorithms that use them (bounds computation, frustum culling,
ray picking) arrive in later parts; "What is not covered" at the end lists what is still missing.

The conventions below are the contract of those later parts. A later part may add to this page; it does not
change a rule stated here without an explicit, reviewed change.

## Responsibility and non-goals

Geometry answers geometric questions about values the application hands it: how large is this box, is that
sphere outside this frustum, which triangle does this ray hit. It owns no object, no scene and no
update timing.

| Non-goal | Where it belongs instead |
| --- | --- |
| A scene graph, an ECS, a transform hierarchy, a global spatial index | The application. The application owns the object collection and when it is updated (#326 constraints). |
| Physics, collision response, rigid bodies | Not in Terreate. Geometry has no hard dependency on a physics library, and none on it. |
| Anything on the GPU: GPU-driven culling, compute shaders, ID-buffer picking | ID-buffer picking is a GPU technique and out of scope. #357 (GPU culling) treats the CPU functions of this Module as its oracle: the same inputs must give the same answers. |
| Threads, tasks, a job system | The application. Geometry starts no thread and keeps no global state. |
| A bounding volume hierarchy (BVH) or any acceleration structure | Not yet. The first parts are linear scans over what the application passes in. |
| A general math library (vectors, matrices, quaternions with operators) | Not provided. The contract types are plain data (`std::array`); only the helpers a later part needs exist, and no operator is overloaded. |
| Reading Asset data | Geometry never includes an Asset header. Asset data reaches it as spans of floats (positions, indices). A convenience bridge that takes an `asset::MeshData` belongs to a future Integration, not to this Module. |
| Animated bounds | #320 and #321 (animation, skinning) are not served: bounds here are STATIC bind-pose bounds of the data given. |
| Transform and light components | #286 keeps `Transform` and `Light`. This Module defines the `Bounds` and View/unproject conventions of #286, below. |
| Drawing a bounding volume | #331 (DebugDraw) is a CONSUMER of these types; Geometry does not draw. |

## Public dependencies

Geometry's only public dependency is `Terreate::Core` (`Result`, `Error`). It never links or includes Asset,
Graphics, Platform or an Integration, and it needs neither Vulkan nor GLFW: a consumer that requests only
`Geometry` is never asked for them, and an install with Geometry but without Asset has no Asset header.
`tests/cmake/include_boundary_rules.cmake` allows the component `geometry` to include `core` only and no
third-party header; `cmake.component_matrix` and `cmake.package_smoke` check the build and the installed
package.

Build: `TERREATE_BUILD_GEOMETRY` (default ON, like Asset; it requires `TERREATE_BUILD_CORE=ON` and never
enables Core implicitly), target `Terreate::Geometry`, `find_package(Terreate REQUIRED COMPONENTS Geometry)`.

## Conventions

These are the contract for every function of the Module.

### Value types

- `Vec3 = std::array<float, 3>`: a point, a direction or a vector.
- `Mat4 = std::array<float, 16>`: a 4x4 matrix, COLUMN-MAJOR (below).
- No quaternion type. A rotation reaches Geometry as part of a `Mat4` or as the axes of an `Obb`.
- Values are `float` (binary32). Whatever is accumulated inside a function is binary64 (see "Numerics").

### Handedness, axes and winding

- The coordinate system is RIGHT-handed with +Y up, as in glTF and in Asset's `MeshData`:
  `cross(x, y) = z`.
- A triangle is front-facing when its vertices wind COUNTER-CLOCKWISE seen from outside the surface (the
  geometric normal `cross(b - a, c - a)` points toward the viewer), as in Asset.
- Lengths have no unit of their own; the application picks one (usually metres) and uses it consistently.
  Finite `float` values are required. Validation checks finiteness and sign, NOT magnitude: a box from -3e38 to 3e38 is valid although its extent overflows `float`; keep coordinates well below 1e18. A negative zero is accepted wherever zero is.

### Matrices

- Layout: element `m[column * 4 + row]`, the layout of glTF, of Asset's `MatrixTransform`, of GLSL `mat4`
  and of Vulkan uniform and push-constant data. A matrix is handed to a shader without a transpose.
- Vectors are COLUMN vectors, a matrix acts from the left: `p' = M * p`.
- Composition: `clip = P * V * M * p`, with `M` model, `V` view and `P` projection. `multiply(a, b)` is
  `a * b`: `b` is applied first.
- An affine matrix has its translation in elements 12, 13 and 14 and `0, 0, 0, 1` in elements 3, 7, 11, 15.
- `transformPoint(M, p)` transforms a POINT by the AFFINE part: `w = 1` is assumed, the bottom row is
  IGNORED and there is no perspective divide. It is exact for model, view and glTF node matrices. It is NOT
  the clip-space position under a projection matrix: functions that need clip space read the matrix rows they
  need (a later part) and say so. This rule was chosen over a full projective divide so that the same
  function is correct and cheap for the dominant use (affine transforms) and no division by a possibly zero
  `w` can hide in it.

### Clip space (Vulkan)

Geometry assumes the clip space of Vulkan, not of OpenGL:

- `x` and `y` in `[-w, w]`; `y` points DOWN on the screen (the top of the image is `y = -w`).
- `z` in `[0, w]` (zero-to-one depth).
- The depth range direction and "reversed Z" are EXPLICIT options of the later APIs that depend on them
  (a `DepthRange` and a `reversed_z` field): there is no hidden default that a projection matrix would have
  to match by luck.

### Planes and inside

A `Plane { normal, d }` is the set `dot(normal, p) + d = 0`. A point is INSIDE (on the positive side) when
`dot(normal, p) + d >= 0`, so a point on the plane is inside. A valid plane has a unit normal, so that
`dot(normal, p) + d` is the signed distance.

### Conservative tests

A test of a volume against a region (a plane, a frustum) returns the tri-state
`Intersection { outside, intersecting, inside }` (declared in `intersection.hpp`):

- `outside` only when the volume is truly outside the region; `inside` only when it is strictly inside (a point ON a plane is inside that plane, but a volume touching it from the inside is not `inside`). A volume that touches the boundary is
  `intersecting`.
- The numerical error of the test is never allowed to produce `outside` for a volume that overlaps the
  region: a caller that skips drawing on `outside` never drops a visible object. The tests of the later
  parts are written, and tested, to this rule.

## Types

All are plain aggregates (public members). Their invariants are checked by `validate` and the `make*`
factories, never by the constructor (there is none).

| Type | Members | Invariant |
| --- | --- | --- |
| `Aabb` | `Vec3 min, max` | all finite; `min <= max` on every axis (zero size is valid). An empty or inverted box is not a valid value. |
| `Sphere` | `Vec3 center; float radius` | all finite; `radius >= 0`. |
| `Obb` | `Vec3 center; std::array<Vec3, 3> axes; Vec3 half_extent` | all finite; `half_extent >= 0`; `axes` orthonormal within `orthonormal_tolerance` (each axis of length `1 +- 1e-4`, each pair with `|dot| <= 1e-4`). Handedness is not checked: a mirrored axis set is valid. |
| `Plane` | `Vec3 normal; float d` | all finite; `normal` of length `1 +- 1e-4` (`unit_normal_tolerance`). |

- `validate(x) -> Result<void>` checks the invariant and returns the first violation.
- `makeAabb`, `makeSphere`, `makeObb` return `Result<T>` holding the value when it is valid.
- `makePlane` ACCEPTS a plane of any non-zero normal length and returns the equivalent unit-normal plane
  (normal and `d` divided by the normal length in binary64, rounded once): this is how the planes of a
  matrix's rows (a later part) become valid. A zero normal, a non-finite value, or an offset that does not fit
  in a `float` after the division is an error.
- Tolerance `1e-4` is far above the error of a `float` rotation matrix (about 1e-6) and far below a deviation
  that would change a culling result visibly.

### Helpers

All pure, `[[nodiscard]]`, `noexcept` (except `normalize`), and `constexpr` unless noted:

`isFinite` (float, `Vec3`, `Mat4`), `dot`, `cross`, `add`, `sub`, `scale(vector, factor)`, `length` (a
`sqrt`: not `constexpr`), `normalize -> Result<Vec3>`, `identity`, `multiply(lhs, rhs)`,
`transformPoint(matrix, point)`. No operator is overloaded.

## Numerics

The results of Geometry are specified to be bit-reproducible, so that tests can pin them (golden hashes), so
that two builds agree, and so that the CPU is a trustworthy oracle for #357.

- PUBLIC values are `float` (binary32).
- Internal sums of products, determinants and inverses are accumulated in binary64 in a FIXED order, then
  rounded to `float` ONCE.
- Only `+`, `-`, `*`, `/` and `sqrt` are used. No libm transcendental function (`sin`, `cos`, `pow`, ...)
  is needed, so no result depends on a libm implementation.
- No threads, no global state, no dependence on the floating-point environment other than the default
  round-to-nearest.
- The target is compiled with `-ffp-contract=off`, exactly as Asset's is, and `-ffast-math` is never used.
  The header-only functions are, in addition, immune to contraction by construction: each product is of two
  `float` values widened to binary64, which is exact, so fusing it into an add changes nothing. The test
  `geometry.types` pins a golden hash of a fixed sequence of results; it is captured under Nix GCC and was (once, by hand, not by a CTest variant)
  checked equal with `-ffp-contract=off`, `=on`, `=fast` and with `-march=native` (FMA).
- A length above the largest `float` is reported as infinity by `length` (the return type cannot hold it);
  `normalize` computes in binary64 and does not have that limit.

### Validation is not on the hot path

DESIGN RULE: the hot-path functions of the later parts (culling tests, ray tests, bounds merges) do NOT
validate their inputs. They are branch-light, run per object per frame, and say in their documentation what
they require. The caller validates a value once, when it builds it, with `validate` or a `make*` factory, or
by construction (for example a box computed from finite data). A NaN that reaches a hot-path function
propagates as IEEE 754 says; it is not turned into an error there. `normalize` is the one helper that
returns a `Result`, because a direction without a length has no value to propagate.

## Errors and diagnostics

`GeometryError : std::uint8_t`, category name `terreate.geometry`
(`geometry_error_category()`, `make_error_code(GeometryError)`; `GeometryError` converts to
`std::error_code`). Values start at 1 and are APPENDED only: never reordered, never reused.

| Value | Number | Reported when |
| --- | --- | --- |
| `non_finite_input` | 1 | A component of an input is NaN or infinite. |
| `invalid_extent` | 2 | A box has `min > max` on an axis, or an `Obb` has a negative half extent. |
| `invalid_radius` | 3 | A sphere radius is negative. |
| `invalid_axes` | 4 | The axes of an `Obb` are not orthonormal within the tolerance. |
| `invalid_plane` | 5 | A plane normal is zero or (in `validate`) not unit length, or a normalized offset overflows. |
| `zero_length_vector` | 6 | `normalize` was given the zero vector. |
| `singular_matrix` | 7 | `invert` / `invertAffine`: a pivot below the relative threshold, or an inverse that does not fit in a `float`. |
| `index_out_of_range` | 8 | `computeAabb`: an index not below the vertex count, or an index range outside the index span. |
| `invalid_matrix` | 9 | A projective bottom row where an affine matrix is required, or a non-similarity linear part (`transformObb`). |
| `invalid_option` | 10 | `computeAabb`: a stride below 3 floats, or a position span that is not a multiple of the stride. |
| `output_too_small` | 11 | An output span is smaller than the number of elements examined (`cullAabbs`, `classifyAabbs`, `cullSpheres`, `classifySpheres`). |
| `degenerate_frustum` | 12 | `extractFrustum`: a plane with a zero normal (including the all-zero matrix), an infinite far side that excludes everything, or a plane that does not fit in a `float`; `frustumCorners`: a corner with `w = 0`. |

| `degenerate_ray` | 13 | A ray with a zero direction, a negative `t_min` or `t_max < t_min` (`makeRay`, `normalizedRay`, `transformRay`, `rayMesh`); an unprojected point with `w = 0` or outside the `float` range, or coinciding near and far points (`screenToRay`). |
| `invalid_viewport` | 14 | `screenToRay`: a viewport that is not finite or has a width or height that is not positive. |

Later parts append the values they use; only values a part uses are declared. The ray part also reuses
`non_finite_input`, `invalid_option`, `invalid_matrix`, `index_out_of_range`, `output_too_small` and
`singular_matrix`.

A `Result` error carries the operation name as context and a short detail text. Failures are values; there is
no exception and no assertion in the validating functions.

## Ownership, borrowing and lifetime

Every type is an owning, copyable plain value with no pointer. Nothing borrows. Later functions that read many
vertices take a non-owning `std::span` that the caller keeps alive for the duration of the call (this is how
Asset data reaches Geometry without a dependency on Asset: the caller passes `std::span<const float>` of
positions and `std::span<const std::uint32_t>` of indices).

## Execution authority and threading

Every function is a pure function of its arguments with no global state and no thread of its own. Independent
calls may run concurrently on application threads; Geometry never starts, joins or waits for one. A value that
one thread modifies must not be read by another at the same time (the usual rule for a plain value). Not
tested concurrently: the functions have no shared state to race on, and no test claims otherwise.

## Requested, supported and effective configuration

Not applicable in this part: there is no device or backend to negotiate. The options that change a result
(`DepthRange`, `reversed_z`, tolerances) are explicit parameters of the later functions.

## Optional and required dependencies

Required: Core. Optional: none. A consumer of Geometry receives nothing else.

## Native or backend escape hatch

None: there is no backend. The types are plain data, so an application can build them from any source and read
every member.

## Minimal explicit example

```cpp
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/shapes.hpp>

namespace geometry = terreate::geometry;

auto box = terreate::unwrap(geometry::makeAabb({{-1.0F, 0.0F, -1.0F}, {1.0F, 2.0F, 1.0F}}));
geometry::Mat4 model = geometry::identity();
model[12] = 5.0F; // translation x, in elements 12..14 (column-major, as in glTF)
const geometry::Vec3 moved = geometry::transformPoint(model, box.max); // (6, 2, 1)
```

## Relations to other work

| Work | Relation |
| --- | --- |
| #286 (common data: Transform, Light, Bounds, View) | Geometry defines the `Bounds` shapes and the View/unproject conventions (matrix layout, clip space). #286 keeps `Transform` and `Light`. |
| #327, #328 (culling, picking) | Bounds (part 2), frustum extraction, classification and culling (part 3), rays, mesh ray queries and picking (part 4). CONSUMER: `examples/gltf` (the glTF viewer) culls its draws every frame with `extractFrustum` and `cullAabbs` over the world boxes of its primitives, and picks the draw under a pixel with `screenToRay`, `pickSortedAabbs` (coarse), then `transformRay` and `rayMesh` (exact), reading the depth options from the Rendering `View` (`frustumOptions`, `unprojectOptions`); the application owns the collection and the timing, there is no scene index. See `examples/gltf/README.md`. |
| #331 (DebugDraw) | A consumer of `Aabb`, `Sphere`, `Obb` and `Plane`. |
| #357 (GPU culling) | The CPU functions are its oracle; the conservative semantics above are what a GPU version must match. |
| #320, #321 (animation) | Not served: static bind-pose bounds only. |

## Bounds (part 2: `bounds.hpp`, `matrix_ops.hpp`)

Static bounds of mesh data and their transformation. Hot-path rule as above: the box and sphere operations
(`merge`, `contains`, `overlaps`, `expand`, `aabbCenter`, `aabbToSphere`, `sphereToAabb`, `obbToAabb`) do not
validate; the functions that return `Result` (`computeAabb`, the `transform*` functions, `invert*`) validate
what they read once.

### Bounds of positions

`computeAabb(positions, stride_floats)` and the indexed overload `computeAabb(positions, stride_floats,
IndexSpan, first, count)`. `positions` are consecutive vertices of `stride_floats >= 3` floats; `(x, y, z)` is
at the start of each (the rest of a stride is ignored, so an interleaved vertex buffer is passed as it is).
`IndexSpan` is a `std::variant` of `std::span<const std::uint16_t>` and `std::span<const std::uint32_t>`; the
range `[first, first + count)` selects the indices, every index must be below the vertex count, and an
unreferenced vertex is ignored (not even checked for finiteness). The result is exact (min and max of the
input floats). No empty box exists: no vertex, or `count == 0`, is `invalid_extent`. A stride below 3 or a
size that is not a multiple of the stride is `invalid_option`; an index out of range, or a range outside the
index span, is `index_out_of_range`; a NaN or infinity in a read position is `non_finite_input`. No
primitive-restart index is recognised.

CAVEAT: this is a STATIC, bind-pose bound of the positions given. A skinned or morphed mesh moves outside it;
animated bounds are #320/#321 and are not served here (the application may enlarge the box itself).

### Merge, contain, overlap

`merge(Aabb, Aabb)`, `expand(Aabb, Vec3)` are exact. `contains` is inclusive (a point on a face is inside; a
box contains itself); `overlaps` counts a shared face, edge or corner as overlap (conservative: a caller never
misses a contact). `aabbCenter` and `aabbHalfExtent` are computed in binary64 and rounded to nearest (no
overflow for a box from -3e38 to 3e38).

`merge(Sphere, Sphere)`: let `d` be the distance of the centres. If `d + r2 <= r1` (or the converse) the larger
sphere is returned unchanged (nested, internally tangent and equal spheres, a point inside a sphere). Otherwise
the smallest enclosing sphere has radius `(d + r1 + r2) / 2` and its centre lies on the segment between the
centres at `(R - r1) / d` of the way (all binary64). The centre is rounded to nearest; the radius is then
RECOMPUTED from the rounded centre as `max(|c - c1| + r1, |c - c2| + r2)` and rounded UP, so the result always
contains both inputs and is within a few ulps of the smallest sphere (measured: <= 4 ulps over 500 random
pairs). `aabbToSphere` uses the same idea (radius from the rounded centre to the farthest corner, rounded up).
`sphereToAabb` and `obbToAabb` round the minimum down and the maximum up.

### Transformation

All three accept an AFFINE matrix only: the bottom row must be `(0, 0, 0, 1)` within `affine_row_tolerance`
(1e-6 absolute; a deviation inside it is ignored). A projective matrix is `invalid_matrix`; a non-finite
element is `non_finite_input`.

- `transformAabb(M, box)`: the EXACT Arvo method, valid for any affine matrix (rotation, non-uniform and negative
  scale, shear): on each output axis `r`, `min'[r] = t[r] + sum_j min(L[r][j] * min[j], L[r][j] * max[j])` and
  `max'[r]` with the maxima. This is the box of the eight transformed corners, formed without the corners. The
  products are exact in binary64 and the sum is `((a0 + a1) + a2) + t`.
- CONSERVATIVE ROUNDING RULE: the binary64 minimum is rounded DOWN and the maximum UP to `float` (exact
  directed rounding: one `std::nextafter` step when the binary64 value is not a `float`, none when it is, so a
  box that is exactly representable, such as a quarter-turn rotation or a translation, is exact). The result
  contains the eight corners computed in binary64. Measured over 300 random rotations/shears: containment
  always, over-coverage below 1 ulp per face (the test allows 2). A result that does not fit in a `float` is
  `non_finite_input`.
- `transformSphere(M, sphere)`: the centre is transformed as a point and the radius is multiplied by an upper
  bound of the largest stretch of the linear part `L`: `sqrt(max_i sum_j |(L^T L)[i][j]|)` (Gershgorin bound of
  the largest eigenvalue of `L^T L`, in binary64), rounded up, plus the rounding error of the centre. It is
  exact (to 1e-6) for a uniform scale times a rotation or reflection and conservative for everything else.
  The maximum COLUMN norm was NOT used: it under-estimates a non-uniform scale applied after a rotation
  (`diag(2, 1, 1) * R(45 deg)` has column norms `sqrt(2.5)` but stretches by 2; the test pins this case).
  For a strongly non-uniform matrix the sphere is loose: use `transformAabb`.
- `transformObb(M, obb)`: only when the linear part is a UNIFORM scale times a rotation or reflection: the
  three columns have lengths within `similarity_tolerance` (1e-5, relative) of the longest and are pairwise
  perpendicular within the same relative tolerance. Any other matrix (non-uniform scale, shear, zero) is
  `invalid_matrix`: use `transformAabb(M, obbToAabb(obb))`, which is conservative. The new axes are the
  normalised images of the old ones, the half extents are multiplied by the longest column length (rounded
  up), the centre is rounded to nearest. The result is not re-validated.

### Matrix inverse

- `invert(M)`: general 4x4, Gauss-Jordan on `[M | I]` in binary64 with partial pivoting in fixed order (pivot
  row = first of the largest `|a[r][c]|`, `r >= c`; divide the pivot row; eliminate the other rows in
  increasing order), one rounding to `float` at the end. SINGULAR when the largest absolute element `scale` is 0
  or a pivot has `|pivot| <= 1e-12 * scale` (`singular_pivot_tolerance`, relative to the whole matrix), or when
  an element of the inverse does not fit in a `float`. A matrix that is near singular but above the threshold
  IS inverted and carries the error of its condition number (about `1e-7 + cond * 1e-16` relative). Measured on
  1000 well-conditioned matrices (condition <= about 4): `max |M * inverse(M) - I| = 6.4e-7` (affine, with
  translations to 10) and `7e-8` (general diagonally dominant); the test bounds are 2e-6 and 5e-7.
- `invertAffine(M)`: the 3x3 linear part by adjugate / determinant plus translation `-L^-1 t`, binary64, one
  rounding, exact bottom row `(0, 0, 0, 1)`. Singular when `|det| <= 1e-12 * scale^3` (`scale` = largest
  absolute element of the linear part). Errors as `invert`, plus `invalid_matrix` for a projective bottom row.
  On the 1000 test matrices it agrees with `invert` to the last float bit (a test bound of 2e-6 relative).
- The two thresholds differ: `invert` compares against the largest element of the WHOLE matrix (translation
  included), `invertAffine` against the linear part only. They agree away from the singular boundary, but a
  linear scale far below the translation (for example 1e-7 with a translation of 1e6) can be singular for
  `invert` and not for `invertAffine`. "Contains" claims for the transforms hold up to binary64 rounding
  (about 1e-16 relative) of the exact value, before the directed rounding to `float`.
- `transpose` is exact. `trsToMatrix` is not provided: composing translation, rotation and scale belongs to
  #286 and the caller; the inverse needs only a matrix.

### Determinism of the bounds results

`geometry.bounds` pins a golden FNV-1a hash of a fixed sequence of results (no libm transcendental in it).
Captured under Nix GCC (-O2 -ffp-contract=off) and equal under `-O2 -mfma -ffp-contract=off`,
`-O3 -mavx2 -mfma -ffp-contract=off` and `-O0` with ASan/UBSan. The CONTROL build `-O2 -mfma
-ffp-contract=fast` (the whole library and the test) gives a DIFFERENT hash (which operation changes the bits was not isolated; the
Gauss-Jordan elimination `a - f * b` is the likely one). So the hash does detect contraction, and
`-ffp-contract=off` on the target is necessary, not decorative. A test that is itself built with contraction
would fail for that reason, which is why the test target also sets `-ffp-contract=off`.

## Frustum, classification and batch culling (part 3: `frustum.hpp`, `cull.hpp`)

Frustum planes from a view-projection matrix, tri-state tests of boxes, spheres and oriented boxes against
them, and batch culling of boxes and spheres. Hot-path rule as above: `classify` and the batch functions do
not validate; `extractFrustum` and `frustumCorners` return a `Result` and validate once.

### Options: nothing is guessed

`FrustumOptions { DepthRange depth; bool reversed_z; bool normalize_planes; }` is REQUIRED by `extractFrustum`
and `frustumCorners`. `DepthRange` is `zero_to_one` (Vulkan; value 1) or `minus_one_to_one` (value 2); the
zero value is not a `DepthRange`, so `FrustumOptions{}` and a designated initialiser that forgets `depth` are
`invalid_option`. A `bool` cannot be made "required" in C++: a designated initialiser that omits
`reversed_z` or `normalize_planes` silently gets `false`, so name all three fields. The matrix is NOT
inspected to guess the depth range or the direction of depth.

### Plane order and naming (the contract, also for #357)

`Frustum { std::array<Plane, 6> planes; std::uint32_t plane_count; bool normalized; }`. The order of `planes` is
FIXED, named by `FrustumPlane` (`frustumPlane(frustum, FrustumPlane::left)` reads one):

| Index | `FrustumPlane` | Clip-space bound | On the image (Vulkan, clip `y` DOWN) |
| --- | --- | --- | --- |
| 0 | `left` | `x_clip >= -w` | left edge |
| 1 | `right` | `x_clip <= w` | right edge |
| 2 | `y_min` | `y_clip >= -w` | TOP edge (world `y <= -z` for a symmetric camera looking down -z with +y up) |
| 3 | `y_max` | `y_clip <= w` | BOTTOM edge |
| 4 | `near_plane` | the plane nearer to the camera | |
| 5 | `far_plane` | the plane farther from the camera | |

Naming decision: indices 2 and 3 are named after the CLIP-SPACE bound, `y_min` and `y_max`, NOT "bottom" and
"top", because with Vulkan's y-down clip space "bottom/top" would be swapped with respect to world up and
every reader would have to remember it. `left` and `right` are the `x` bounds (left and right edges of the
image). The test pins this: a point above the image top violates `y_min` and satisfies `y_max`. `near_plane` and
`far_plane` are geometric: with `reversed_z` the roles of the matrix rows are swapped (table below), so
`near_plane` is still the plane nearer to the camera.

GPU packing (#357): the contract layout for a GPU culling shader is six `vec4` `(normal.xyz, d)` in exactly
this order, `dot(normal, p) + d >= 0` meaning inside. The CPU functions are its oracle.

### Extraction (Gribb and Hartmann)

With `r0..r3` the ROWS of the matrix (`r_i = (m[i], m[4 + i], m[8 + i], m[12 + i])` for the column-major
`m[column * 4 + row]`) and `clip = M * p`, the six planes (before normalisation) are:

| Plane | `zero_to_one`, standard | `zero_to_one`, `reversed_z` | `minus_one_to_one`, standard | `minus_one_to_one`, `reversed_z` |
| --- | --- | --- | --- | --- |
| `left` | `r3 + r0` | same | same | same |
| `right` | `r3 - r0` | same | same | same |
| `y_min` | `r3 + r1` | same | same | same |
| `y_max` | `r3 - r1` | same | same | same |
| `near_plane` | `r2` (`z_clip >= 0`) | `r3 - r2` (`z_clip <= w`) | `r3 + r2` (`z_clip >= -w`) | `r3 - r2` (`z_clip <= w`) |
| `far_plane` | `r3 - r2` (`z_clip <= w`) | `r2` (`z_clip >= 0`) | `r3 - r2` (`z_clip <= w`) | `r3 + r2` (`z_clip >= -w`) |

`reversed_z` swaps the near and far rows: the projection maps near to the larger depth. The volume is the same
for all four rows of the table; only which plane is called near differs. The sums are formed in binary64 and
rounded once to `float`. With `normalize_planes` each plane (normal and `d`) is first divided by the length
of its normal (binary64 `sqrt`) and `Frustum::normalized` is `true`; without it the planes stay as the rows
produce them. `M` is whatever the caller multiplied: `P * V` gives world-space planes. The test builds real
perspective and orthographic matrices (finite and infinite far, standard and reversed, both depth ranges, with
a translated and a rotated view) and checks the planes analytically, the membership of random points against an
independent clip-space reference, and interior/exterior points interpolated in the NDC cube and unprojected
with `invert`.

Errors: `invalid_option` (`depth` not a named value), `non_finite_input` (a NaN or infinity in the matrix),
`degenerate_frustum` (a plane with a zero normal, which includes the all-zero matrix and a matrix such as
zero except its last row `(0, 0, 0, 1)`; a plane that does not fit in a `float`).

### Infinite far plane

For an infinite-far projection the far plane degenerates: its normal is the zero vector (the standard
construction gives `(0, 0, 0, near)` exactly). RULE: let `n_far` be the xyz part of the far-side row of the
table and `s` the larger of the lengths of the xyz parts of `r3` and `r2`; when `length(n_far) <= 1e-6 * s`
(`infinite_far_tolerance`) the far plane is at infinity: `plane_count` is 5 and `planes[5]` is zeroed (and
ignored). The tolerance is a relative size: a finite far plane whose far/near ratio exceeds about 1e6 cannot
be told from an infinite one in `float` matrices anyway, and dropping a far plane only makes culling more
conservative. A far side with an exactly zero normal and a NEGATIVE offset excludes every point and is
`degenerate_frustum`; a tiny but non-zero normal with a negative offset (a finite far plane of a huge far/near ratio
whose camera is far from the origin) is kept as an ordinary sixth plane. Orthographic projections never have an
infinite far plane. `classify` tests only the
first `plane_count` planes (a count above 6 is read as 6, 0 means "everything is inside").

### Classification

`classify(frustum, Aabb)`, `classify(frustum, Sphere)`, `classify(frustum, Obb)` return `Intersection`
(`outside`, `intersecting`, `inside`), inline in `frustum.hpp`, in binary64, with the same boundary rule: STRICT
comparisons, touching is `intersecting`.

- Box: per plane the p-vertex (farthest along the normal) and the n-vertex (farthest against it) are evaluated;
  `p < 0` for some plane is `outside`; `n > 0` for EVERY plane is `inside`; everything else, including `p == 0`
  or `n == 0` (a face, an edge or a vertex on a plane), is `intersecting`. A box whose face lies on a plane
  from the inside is `intersecting`, not `inside`.
- Sphere: with `s = dot(normal, center) + d`, `s < -radius` is `outside`, `s > radius` for every plane is
  `inside`, else `intersecting` (tangent included).
- Obb: `s` as for the sphere and the projected radius `r = sum_i |dot(normal, axes[i])| * half_extent[i]`
  (fixed order, binary64); `s < -r` is `outside`, `s > r` for every plane `inside`.
- Conservative: `outside` is reported only when a plane separates the volume from the frustum, up to the
  binary64 rounding of the plane value (about 1e-16 relative; the inputs are `float` and their products are
  exact in binary64). The tests check this on random boxes and spheres against sampled points.

NORMALISED PLANES. Boxes and oriented boxes give the same answer for any positive scale of the planes (the
tests compare `s` with `0` or with `r`, both scale together). The SPHERE test needs unit normals to read `s`
as a distance. Design: `Frustum::normalized` records whether the planes are unit; for an unnormalised frustum
`classify(Sphere)` multiplies the radius by the length of each plane normal (one `sqrt` per plane), so the
answer is correct either way and equals the normalised one (tested on 4000 random spheres), and the normalised
path costs nothing extra. A hand-built `Frustum` must set `normalized` truthfully (a value-initialised one has
`false`, the safe value); claiming `true` for non-unit planes gives wrong sphere results (the test shows it).
Distances `dot(normal, p) + d` are only meaningful when the planes are normalised.

Precision limits: the sphere test with `normalized == true` trusts unit normals, which hold to about 1e-7 relative
(the `float` rounding of the normalisation), so a sphere overlapping a plane by less than that can be reported
`outside`; the box and oriented-box tests are exact for the stored planes. The oriented-box `reach` multiplies a
binary64 value by a `float`, so a consumer that compiles the inline header with FMA contraction may differ in the
last bit at an exact boundary (the library and tests use `-ffp-contract=off`).

Not-a-number input: unspecified but safe. In practice a NaN component makes the comparisons false, so the
volume is `intersecting` (visible); there is no crash and no undefined behaviour. `plane_count` above 6 is
clamped. No validation of `min <= max` or of `radius >= 0`.

ACCURACY LIMITS (known conservative false positives). The test uses the six planes only, with no
separating-axis test against the frustum edges and corners, so a volume that straddles two planes without
touching the frustum can be `intersecting`. The test constructs one: a box beyond the far-left edge of a
45 degree frustum whose p-vertex is inside both the left and the far half-space while no point of the box is
inside both. The oriented box has the same limit and, in addition, its projected radius is exact for the axes
given but a rotated box near a corner is reported `intersecting` more often than its true overlap. A
spatial index (BVH) or a hierarchical test would reduce the false positives; neither is in this part.

### `frustumCorners`

`frustumCorners(inverse_view_proj, options) -> Result<std::array<Vec3, 8>>` unprojects the corners of the clip
cube with the inverse of the matrix given to `extractFrustum` (from `invert` or `invertAffine`; a w divide in
binary64, rounded once). Order, a contract for DebugDraw (#331): the four NEAR corners, then the four FAR ones,
each ring as `(x_min, y_min)`, `(x_max, y_min)`, `(x_max, y_max)`, `(x_min, y_max)` of clip space (on the image:
top-left, top-right, bottom-right, bottom-left); corner `i + 4` is the far end of the edge through corner `i`.
`options.depth` and `reversed_z` select which clip depth is near. An infinite-far projection has no finite far
corners: a corner with `w == 0` is `degenerate_frustum`, but a `float` matrix usually leaves a tiny non-zero `w`
and a huge corner, so do not use it for those. Errors: `invalid_option`, `non_finite_input` (also a corner that
does not fit in a `float`), `degenerate_frustum`.

### Batch culling

`cullAabbs(frustum, aabbs, out_visible)` and `cullSpheres(...)` write the INDICES of the elements whose
classification is not `outside` (so `intersecting` and `inside`) into `out_visible`, ascending (input order),
and return the count. `classifyAabbs` and `classifySpheres` write the tri-state of every element instead
(`out_results[i]` for element `i`), for callers that treat `inside` differently. Each has an overload with
`(first, count)` that processes `[first, first + count)`; the indices written are always positions in the
WHOLE span, so the results of consecutive ranges concatenate to the full result (tested), and the tri-state
output of a range starts at `out_results[0]`.

- Capacity rule: the output span must hold at least `count` elements (the whole input for the overloads without a
  range), checked up front in O(1): otherwise `output_too_small` and nothing is written. This was chosen over
  checking after counting so that the check is O(1) and the semantics do not depend on the data; a caller sizes the
  buffer once to the number of elements. An empty input needs no capacity.
- A range outside the span, or whose last index does not fit in 32 bits, is `index_out_of_range`.
- NaN elements are VISIBLE by design (the comparisons are false, the conservative answer).
- No threads inside, no hooks, no options struct: Geometry starts no thread and calls back into nothing. An
  application that wants parallelism splits the input with the range overloads and runs them on its own tasks,
  each with its own output span, then concatenates in order. Deterministic: the output depends on the inputs
  only.
- Measured (not a guarantee): 100000 boxes against a perspective frustum take about 2 ms (`-O2`, one core, Nix GCC;
  48 ms at `-O0` with ASan and UBSan); the test only asserts a loose bound (30 s for 10 rounds).

### Determinism of the frustum results

`geometry.cull` pins a golden FNV-1a hash of the plane bits (four depth combinations, perspective, infinite and
orthographic, normalised and not, a rotated and translated view), the tri-state of 10000 boxes, 2500 spheres and
1250 oriented boxes against each, and the cull outputs. Captured under Nix GCC; identical under `-O2 -mfma
-ffp-contract=off`, `-O3 -mavx2 -mfma -ffp-contract=off`, `-O2 -ffp-contract=off` and `-O0` with ASan/UBSan, and
also under the CONTROL `-O2 -mfma -ffp-contract=fast`: unlike the bounds hash this one did NOT change, because
the frustum code (apart from the oriented-box `reach` and the sphere radius scale) only adds exact products of two `float` widened to binary64 (a fused multiply-add
of an exact product is the same) and extraction only adds and subtracts. So this hash does not detect
contraction, and `-ffp-contract=off` on the target is kept for consistency with the other code, not because this
part needs it.

## Rays, mesh queries and picking (part 4: `ray.hpp`, `pick.hpp`)

### The ray and its parameter `t`

`Ray { Vec3 origin; Vec3 direction; float t_min; float t_max; }` is the set of points `origin + t * direction`
for `t` in `[t_min, t_max]`. The direction is NOT required to be a unit vector and is never normalised behind
the caller's back: every hit parameter is in units of the direction vector, so with a unit direction `t` is a
distance and with another direction it is a distance divided by `length(direction)`. `t_max` may be
`std::numeric_limits<float>::infinity()`: a ray without an end.

- `makeRay(candidate)` is the validating entry point: finite origin and direction, a non-zero direction
  (`degenerate_ray`), `t_min` finite and not negative, `t_max` not NaN and `>= t_min` (`+infinity` allowed).
  A negative `t_min` (a line extending behind the origin) is refused on purpose, move the origin instead; the
  hot-path queries accept one.
- `normalizedRay(ray)` is the explicit way to get distances: the direction is divided by its length and
  `t_min` and `t_max` are MULTIPLIED by it (binary64, rounded once), so the same points are covered.
- `transformRay(matrix, ray)` (affine only): the origin as a point, the direction by the linear part without the
  translation, `t_min` and `t_max` copied, the direction not renormalised. A point at parameter `t` of the new ray
  is the image of the point at `t` of the old one, so a hit parameter found in the new space is valid for the old
  ray also under a scale (tested against a non-uniform scale and a rotation).
- The hot-path queries (`rayAabb`, `raySphere`, `rayTriangle`, the pick helpers) do NOT validate (the design
  rule above): a NaN gives an unspecified result of the documented type, never a crash or undefined behaviour,
  and in practice a miss; a zero direction is a miss (for the slab test a hit only from inside).
  Misses are `std::nullopt`, not errors.

### Boundary rules (all inclusive)

| Query | Rule |
| --- | --- |
| `rayAabb(ray, box) -> optional<RayInterval{t_near, t_far}>` | Slab method in binary64: per axis `(bound - origin) / direction` (one rounded quotient). A direction component equal to `0` or `-0` is NOT divided (no `0 * inf`): the origin must satisfy `min <= origin <= max` on that axis or the ray misses, otherwise the axis puts no constraint. Hit iff `max(t_min, near...) <= min(t_max, far...)` with a NON-strict comparison: touching a face, an edge or a vertex, or a box of zero size, is a hit (`t_near == t_far` at a grazed vertex). Exact for exactly representable quotients; a line within one binary64 rounding of tangency may go either way. `t_near` is `t_min` when the origin is inside or on the surface. The interval is clipped to `[t_min, t_max]` and `t_far` may be infinite. |
| `raySphere(ray, sphere)` | With `oc = origin - center`, `a = d.d`, `tc = -oc.d / a`, `q = oc + tc * d`: inside for `tc +- sqrt((r*r - q.q) / a)`. The difference is taken after the component along the ray is removed, so it stays accurate for a far origin (the textbook `b*b - a*c` loses all digits: tested with a chord of 3e-4 seen from 64 units). `r*r - q.q == 0` (tangent) is a hit; an origin inside gives `t_near == t_min` and `t_far` = the exit. |
| `rayTriangle(ray, Triangle, TriangleOptions) -> optional<TriangleHit{t, u, v, front_face}>` | Moller-Trumbore in binary64. `u >= 0`, `v >= 0`, `u + v <= 1` as exact comparisons of the numerators with `|det|` (before any division, so an exactly representable point on an edge or a vertex is always a hit); `t` in `[t_min, t_max]` inclusive. `u` is the weight of `v1`, `v` of `v2`: point = `(1-u-v) v0 + u v1 + v v2`. |

### Triangle policy: face, culling and epsilon

- Front face = counter-clockwise as seen from the ray origin side, the winding of the Conventions (Vulkan
  `frontFace = COUNTER_CLOCKWISE`): the front normal is `cross(v1 - v0, v2 - v0)` and the ray hits the front
  when `dot(direction, normal) < 0`, that is `det > 0` with `det = dot(e1, cross(d, e2))`.
  `TriangleHit::front_face` reports it (tested against `dot(d, n)` on 20000 random triangles).
- `TriangleOptions { CullMode cull; double epsilon; }`, both REQUIRED, no defaults (a zero-initialised value is
  `invalid_option` in the mesh queries). `CullMode` is `none`, `back` (a back hit misses) or `front`.
- `epsilon` is an ABSOLUTE threshold on the determinant: `!(|det| > epsilon)` misses (parallel, a degenerate
  triangle, NaN). `det` is `|d| * |cross(e1, e2)|` times the cosine to the normal, so the value scales with the
  direction length and with the triangle size squared. `1e-12` suits geometry of unit scale (edges of 0.01 to
  1000) and a unit direction; a millimetre-scale mesh in metres needs a smaller value (the test shows a
  `1e-6` triangle with `det = 1e-12` missing at `1e-12` and hitting at `1e-30`).

### Mesh queries (brute force, local space)

`rayMesh(ray, positions, stride_floats, [IndexSpan,] MeshRayOptions) -> Result<optional<MeshHit>>` tests
every triangle in index order and returns the nearest hit (`triangle_index, t, u, v, front_face`).
`MeshRayOptions { TriangleOptions triangle; bool validate_input; }`, both required.

- Layout as `computeAabb`: `stride_floats >= 3`, the position at the start of each vertex. Triangle `i` uses
  `indices[3i .. 3i+2]` (`u16` or `u32` through `IndexSpan`) or the vertices `3i .. 3i+2` without an index
  span. No primitive-restart value is recognised.
- Ties: equal `t` after rounding to `float` (a ray through a shared edge) go to the SMALLER triangle index;
  deterministic.
- The ray is validated like `makeRay` (an invalid ray is an error, not a miss), the options are validated
  (`invalid_option`), and the layout (`invalid_option`: stride below 3, positions not a multiple of the
  stride, vertex or index count not a multiple of 3).
- `validate_input` is the explicit cost switch for O(n) work: `true` checks every position that a triangle
  references for NaN and infinity (`non_finite_input`); `false` skips it (a NaN position then makes its triangles
  miss) so a large static mesh checked once with `computeAabb` is not rechecked per query. The INDEX RANGE
  check is not optional: an index not below the vertex count is `index_out_of_range` either way, because it
  protects memory.
- `rayMeshAll` writes every hit into a caller span sorted by `(t, triangle_index)`; capacity rule as `cullAabbs`:
  `out_hits.size() >= the number of triangles`, checked up front, else `output_too_small` and nothing written.
- The mesh is in LOCAL space. To query it where `world_from_local` places it:

```cpp
const auto local_from_world = invertAffine(world_from_local);   // once per object per frame
const auto local_ray = transformRay(*local_from_world, world_ray);
const auto hit = rayMesh(*local_ray, positions, stride, indices, options);
// hit->t is the parameter of the WORLD ray as well: the direction was not renormalised.
```

### Screen to ray (`screenToRay`)

`screenToRay(Viewport, ScreenPoint, inverse_view_proj, UnprojectOptions) -> Result<Ray>`, where `inverse_view_proj` is
the inverse of `projection * view`; `screenToRayFromViewProj` takes `projection * view` and inverts it with
`invert` (`singular_matrix` on failure; invert once and use `screenToRay` when picking several points).

- `Viewport { x, y, width, height }` in pixels, origin TOP-LEFT, `y` DOWN (Vulkan, and window and mouse
  coordinates); `width` and `height` positive (`invalid_viewport`).
- `ndc_x = 2 (px - x) / width - 1`, `ndc_y = 2 (py - y) / height - 1`: NO flip, because Vulkan clip `y` points
  down like the screen.
- Depth: the near and far points are unprojected at NDC `z` = `0` and `1` for `zero_to_one`, `-1` and `1` for
  `minus_one_to_one`, swapped for `reversed_z`. Each is `inverse * (ndc_x, ndc_y, z, 1)` in binary64 divided by `w`
  (`w == 0`, or a point that does not fit in a `float`, is `degenerate_ray`).
- Result: `origin` = the near point, `direction` = far minus near, NOT normalised, `t_min = 0`, `t_max = 1`: `t = 0` is on
  the near plane and `t = 1` on the far plane. `normalizedRay` gives distances.
- INFINITE far plane: no far point exists (`z = 1` unprojects to `w = 0` up to rounding, noise). The caller states it
  with `UnprojectOptions::infinite_far = true`; the second point is then taken at HALF of the depth range
  (`z = 0.5` or `0`; the point at twice the near distance of a perspective projection), `t_max` is `+infinity` and
  `t = 1` is that half-depth point. This is explicit rather than detected, because detecting `w` close to zero
  would turn rounding noise into a decision. An infinite matrix described as finite is reported as
  `degenerate_ray` or gives a meaningless ray; a finite one described as infinite just has no end.
- Pixel centres: a pixel `(i, j)` has its centre at `(i + 0.5, j + 0.5)` (the point Vulkan samples). The function
  uses the point it is given and adds nothing: a window cursor is passed as it is; a caller who wants "the
  pixel `(i, j)`" passes `i + 0.5`. A point outside the viewport is not clamped.
- `UnprojectOptions { DepthRange depth; bool reversed_z; bool infinite_far; }` has no defaults.

### Picking helpers (coarse phase, no scene)

`PickTarget { uint64_t id; Aabb world_aabb; }` is application data (the `id` is never interpreted).
`pickNearestAabb(ray, targets) -> optional<PickHit{id, index, t_near}>` is the box entered first (ties: the smaller
index); `pickSortedAabbs(ray, targets, out) -> Result<size_t>` writes every box hit sorted by `(t_near, index)`
with the capacity rule `out.size() >= targets.size()` (else `output_too_small`). `t_near` is `t_min` when the ray
starts inside a box. A box hit is not a surface hit.

The PRECISE phase is the application's: take the candidates in order, run `transformRay` and `rayMesh` for
each, and keep the smallest `t` (all in the units of the one world ray, so they compare directly; the test
`geometry.pick` does this with a cube turned 45 degrees whose box is hit while the cube is not). A candidate
whose `t_near` already exceeds the best `t` found can be skipped, because `t_near` is a lower bound of its hits.

### Determinism of the ray results

`geometry.ray` pins a golden FNV-1a hash of 5000 fixed-seed random rays against boxes, a sphere, a triangle with
all three cull modes, a cube mesh, a 32-triangle sphere mesh and `transformRay`; `geometry.pick` pins the rays of
`screenToRay` for all 12 projection variants (perspective and orthographic, both depth ranges, standard and
reversed Z, finite and infinite far) and 2000 pick queries. Captured under Nix GCC (`-O0`, Debug). Measured with
the same sources: identical under `-O2 -mfma -ffp-contract=off`, `-O3 -mavx2 -mfma -ffp-contract=off` and `-O0`
with ASan and UBSan. Under the CONTROL `-O2 -mfma -ffp-contract=fast` the `geometry.pick` hash CHANGES (the
unprojection adds products of binary64 values, which a fused multiply-add rounds differently) and the
`geometry.ray` hash did not change; `-ffp-contract=off` on the target is therefore required, and
`geometry.pick` detects its absence.

### Performance (measured, not a guarantee)

`rayMesh` over 10000 triangles with `validate_input = true`: about 0.17 ms per ray at `-O0` Debug (17 ms for
100 rays; the test asserts 30 s). It is a linear scan: use the coarse phase to avoid it for most objects.

## What is not covered

No spatial index or BVH: culling, mesh ray queries and picking are linear scans (a later part may add one; the
results here are what it would call and test against). No ray against an `Obb`, a capsule, a plane or a
frustum, no ray-ray or sweep queries, no physics queries (#309: Geometry has no collision response or
contact data). No scene, transform hierarchy or ownership: the application keeps the target list and the
placement matrices. No MeshView or Asset bridge (positions and indices arrive as spans). No ID-buffer picking
(a GPU technique, out of scope, see the non-goals). No batch ray API over many rays, no
structure-of-arrays layout (`Aabb` and `Sphere` arrays of structs only), no animated or skinned meshes
(#320, #321). No pixel-centre adjustment, no field-of-view helper or camera type for `screenToRay`. No separating-axis test against frustum edges, so the
conservative false positives above remain. No frustum from a perspective described by field of view (the
application builds the matrix; the test file has examples). No animated bounds (#320, #321). No `trsToMatrix`,
no quaternion, no determinant function, no surface area.

## Tests

`geometry.types` (CPU-only, links `Terreate::Geometry` alone): every validator accepting and refusing
(NaN, infinity, negative radius, inverted box, non-orthonormal axes, zero normal), the helpers against
hand-computed values, the column-major layout against a glTF node matrix, `constexpr` evaluation, and the
golden hash of the determinism rule. A generated translation unit per public header checks that each header
compiles alone. `cmake.include_boundary` rejects a Geometry include of an Asset header (and its selftest
shows it can fail); `cmake.component_matrix` and `cmake.package_smoke` check an independent Geometry build and
install.

`geometry.bounds` (CPU-only, links `Terreate::Geometry` alone): `computeAabb` on literal vertex data (strides,
indexed u16 and u32 ranges, every error), the box and sphere operations at their boundaries (touching, nested,
disjoint, equal, zero radius), `transformAabb` against the eight corners in an independent binary64 reference
(containment and over-coverage of at most 2 ulps), `transformSphere` against sampled sphere points, `transformObb`
acceptance and rejection, `invert` and `invertAffine` on 1000 + 1000 pseudo-random matrices (fixed-seed LCG),
the singular and near-singular boundary, the golden hash and a loose performance bound (1e6 `transformAabb`
calls).

`geometry.frustum` (CPU-only, links `Terreate::Geometry` alone): `extractFrustum` on perspective and orthographic
projection matrices built in the test (Vulkan conventions: y down, finite and infinite far, standard and reversed Z,
both depth ranges, translated and rotated views) with the planes checked analytically, the infinite-far rule at its
tolerance boundary, point membership against an independent clip-space reference, NDC-interpolated interior and
exterior points unprojected with `invert`, `frustumCorners` (positions, order, reversed, errors, boxes around and
beyond each corner), the tri-state of boxes (inside, outside each of the six planes, straddling each, touching a face,
edge and vertex, the apex, the near boundary, a box containing the frustum, NaN), the documented false positive, spheres
(tangent and straddling, normalised and unnormalised), oriented boxes (45 degrees), the no-false-outside rule on random
volumes against sampled points, and every error.

`geometry.cull` (CPU-only): `cullAabbs`, `cullSpheres` and the `classify*` batch functions (order, empty input, all and
none visible, capacity, NaN boxes, ranges that concatenate to the full result, range errors, consistency with
`classify`), a performance measurement of 100000 boxes with a loose bound, and the golden hash of the frustum pipeline.

`geometry.ray` (CPU-only): `makeRay`, `normalizedRay` and `transformRay` (values, errors); `rayAabb` on all six faces,
from inside, grazing an edge and a vertex, one ulp outside, parallel axes (`0` and `-0`) inside and outside the slab,
clipping to `[t_min, t_max]`, behind, infinite `t_max`, origin on the surface, boxes of zero size, NaN; `raySphere`
(hit, miss, tangent, one ulp beyond, inside, behind, an oblique non-unit direction against the analytic chord, a
shallow chord from far away, radius 0); `rayTriangle` (interior, edges, vertices, tiny outsides, back faces under the
three cull modes, parallel, the epsilon boundary, `t` clipping, 1e6 and 1e-6 scales) and 20000 random triangles against
an independent plane-and-barycentric reference; `rayMesh`/`rayMeshAll` on a literal cube and a generated 32-triangle
sphere (nearest, culling, ties on a shared edge, sorted output, capacity, `u16`/`u32`/non-indexed/interleaved give
the same bits, every error with `validate_input` both ways); `transformRay` with a rotation, a translation and a
non-uniform scale against the world-space triangles; 100000 random rays where the slab equals the twelve-triangle
brute force; a 10000-triangle timing; the golden hash.

`geometry.pick` (CPU-only; the projections come from `tests/geometry_test_projections.hpp`): `screenToRay` for all 12
projection variants and two cameras, each pixel computed from a world point with an independent forward transform and
the ray required to pass through the point and to start and end at the near and far depth, corner pixels, a
viewport offset, the y direction, the pixel-centre rule, every error, `screenToRayFromViewProj`; the pick helpers
(nearest, ties, sorted, capacity, empty, NaN, inside several boxes); the recipe with a rotated cube; the golden hash.
