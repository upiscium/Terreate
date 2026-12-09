#ifndef TERREATE_GEOMETRY_INTERSECTION_HPP
#define TERREATE_GEOMETRY_INTERSECTION_HPP

#include <cstdint>

namespace terreate::geometry {

/// The result of testing a bounding volume against a region (a plane, a frustum). It is declared
/// here so that every later test of the component shares one meaning.
///
/// The test is CONSERVATIVE: `outside` is reported only when the volume is truly outside the
/// region, so a caller that skips drawing on `outside` never drops a visible object. A volume
/// that only touches the boundary is `intersecting`, never `outside` and never `inside` (so
/// `inside` means strictly inside, even though a single POINT on a plane counts as inside it:
/// `Plane`). The numerical error of a test is therefore never allowed to produce `outside` for a
/// volume that overlaps the region.
enum class Intersection : std::uint8_t {
  /// The volume is entirely on the outer side of the region.
  outside,
  /// The volume overlaps the boundary of the region, or touches it.
  intersecting,
  /// The volume is entirely inside the region.
  inside,
};

} // namespace terreate::geometry

#endif // TERREATE_GEOMETRY_INTERSECTION_HPP
