# Geometry: value types, conventions and numerics (#326, #327, #328)

`Terreate::Geometry` (`terreate::geometry`) is a CPU-only Module for the math behind bounds, culling and
picking. Its first part, described here, fixes the contract that every later part builds on: the plain
data types, the small pure helpers, the conventions (handedness, clip space, matrix layout, winding), the
numerics policy and the error values. The algorithms that use them (bounds computation, frustum culling,
ray picking) arrive in later parts and are listed under "What this part does not contain".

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

Later parts append the values they use (for example `output_too_small`, `degenerate_ray`); only values a part
uses are declared.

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
| #327, #328 (culling, picking) | The next parts: bounds computation and transform, frustum extraction and culling tests, rays and picking. |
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

## What is not covered

No frustum extraction, no frustum/plane/sphere/box classification or culling, no ray, no triangle test, no
`DepthRange`: these are the later parts of #326/#327/#328 and add to this page when they land. No animated
bounds (#320, #321). No `trsToMatrix`, no quaternion, no determinant function, no surface area.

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
