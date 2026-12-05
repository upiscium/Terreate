#include <terreate/asset/glyph_outline.hpp>

#include <algorithm>
#include <cstddef>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <unordered_set>

namespace terreate::asset {
namespace {

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
Error makeError(FontError error, const char *operation, const std::string &detail) {
  try {
    return Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

std::unexpected<Error> fail(FontError error, const char *operation, const std::string &detail) {
  return std::unexpected(makeError(error, operation, detail));
}

std::string str(std::uint64_t value) { return std::to_string(value); }

bool inRange(std::int32_t value) {
  return value >= -outline_coordinate_limit && value <= outline_coordinate_limit;
}

bool inRange(const OutlinePoint &point) { return inRange(point.x) && inRange(point.y); }

constexpr bool isZero(const OutlinePoint &point) { return point.x == 0 && point.y == 0; }

// How many points the kind adds (control points and the end point), or 0 for a value that is
// not an enumerator.
std::uint32_t pointsOf(OutlineSegmentKind kind) {
  switch (kind) {
  case OutlineSegmentKind::line:
    return 1;
  case OutlineSegmentKind::quadratic:
    return 2;
  case OutlineSegmentKind::cubic:
    return 3;
  }
  return 0;
}

std::string pointPath(std::size_t contour, const char *what) {
  return "contours[" + str(contour) + "]." + what;
}

struct SegmentIndex {
  std::size_t contour;
  std::size_t segment;
};

std::string segmentPath(SegmentIndex at, const char *what) {
  return "contours[" + str(at.contour) + "].segments[" + str(at.segment) + "]." + what;
}

} // namespace

auto defaultOutlineLimits() noexcept -> OutlineLimits {
  return OutlineLimits{.max_contours = 1'024, .max_points = 65'536};
}

auto validate(const GlyphOutline &outline, const OutlineLimits &limits, const FontFace &face)
    -> terreate::Result<void> {
  constexpr const char *op = "validate(GlyphOutline)";
  const std::string prefix =
      "font " + str(face.id.value) + " glyph " + str(outline.glyph.value) + ": ";
  if (outline.glyph.value >= face.glyph_count)
    return fail(FontError::glyph_out_of_range, op,
                prefix + "glyph is not below glyph_count " + str(face.glyph_count));
  if (outline.fill_rule != OutlineFillRule::non_zero &&
      outline.fill_rule != OutlineFillRule::even_odd)
    return fail(FontError::invalid_outline, op, prefix + "fill_rule is not an enumerator");
  if (outline.contours.size() > limits.max_contours)
    return fail(FontError::outline_limit_exceeded, op,
                prefix + "contours (" + str(outline.contours.size()) + ") are above max_contours " +
                    str(limits.max_contours));

  std::uint64_t points = 0;
  const auto countPoints = [&](std::uint32_t add,
                               const std::string &where) -> terreate::Result<void> {
    points += add;
    if (points > limits.max_points)
      return fail(FontError::outline_limit_exceeded, op,
                  prefix + where + " makes the point count above max_points " +
                      str(limits.max_points));
    return {};
  };

  for (std::size_t c = 0; c < outline.contours.size(); ++c) {
    const OutlineContour &contour = outline.contours[c];
    if (contour.segments.empty())
      return fail(FontError::invalid_outline, op, prefix + pointPath(c, "segments") + " is empty");
    if (!inRange(contour.start))
      return fail(FontError::invalid_outline, op,
                  prefix + pointPath(c, "start") + " is beyond the coordinate limit");
    if (auto counted = countPoints(1, pointPath(c, "start")); !counted)
      return counted;
    for (std::size_t s = 0; s < contour.segments.size(); ++s) {
      const OutlineSegment &segment = contour.segments[s];
      const std::uint32_t used = pointsOf(segment.kind);
      if (used == 0)
        return fail(FontError::invalid_outline, op,
                    prefix + segmentPath({c, s}, "kind") + " is not an enumerator");
      if (used < 3 && !isZero(segment.c2))
        return fail(FontError::invalid_outline, op,
                    prefix + segmentPath({c, s}, "c2") + " is unused by its kind and not {0, 0}");
      if (used < 2 && !isZero(segment.c1))
        return fail(FontError::invalid_outline, op,
                    prefix + segmentPath({c, s}, "c1") + " is unused by its kind and not {0, 0}");
      if ((used >= 2 && !inRange(segment.c1)) || (used >= 3 && !inRange(segment.c2)))
        return fail(FontError::invalid_outline, op,
                    prefix + segmentPath({c, s}, "c1/c2") + " is beyond the coordinate limit");
      if (!inRange(segment.end))
        return fail(FontError::invalid_outline, op,
                    prefix + segmentPath({c, s}, "end") + " is beyond the coordinate limit");
      if (auto counted = countPoints(used, segmentPath({c, s}, "kind")); !counted)
        return counted;
    }
  }

  std::unordered_set<std::string_view> seen;
  seen.reserve(outline.custom.size());
  for (std::size_t i = 0; i < outline.custom.size(); ++i) {
    if (outline.custom[i].key.empty())
      return fail(FontError::invalid_custom_entry, op,
                  prefix + "custom[" + str(i) + "].key is empty");
    if (!seen.insert(outline.custom[i].key).second)
      return fail(FontError::invalid_custom_entry, op,
                  prefix + "custom key '" + outline.custom[i].key + "' is repeated");
  }
  return {};
}

auto outlineControlBox(const GlyphOutline &outline) -> terreate::Result<OutlineBox> {
  constexpr const char *op = "outlineControlBox";
  bool any = false;
  std::int64_t min_x = 0;
  std::int64_t min_y = 0;
  std::int64_t max_x = 0;
  std::int64_t max_y = 0;
  const auto add = [&](const OutlinePoint &point) {
    if (!any) {
      min_x = max_x = point.x;
      min_y = max_y = point.y;
      any = true;
      return;
    }
    min_x = std::min<std::int64_t>(min_x, point.x);
    max_x = std::max<std::int64_t>(max_x, point.x);
    min_y = std::min<std::int64_t>(min_y, point.y);
    max_y = std::max<std::int64_t>(max_y, point.y);
  };
  for (const OutlineContour &contour : outline.contours) {
    add(contour.start);
    for (const OutlineSegment &segment : contour.segments) {
      const std::uint32_t used = pointsOf(segment.kind);
      if (used >= 2)
        add(segment.c1);
      if (used >= 3)
        add(segment.c2);
      add(segment.end);
    }
  }
  if (!any)
    return fail(FontError::invalid_outline, op, "the outline has no point");
  constexpr std::int64_t kMax = std::numeric_limits<std::int32_t>::max();
  if (max_x - min_x > kMax || max_y - min_y > kMax)
    return fail(FontError::size_overflow, op, "the box width or height does not fit 32 bits");
  return OutlineBox{static_cast<std::int32_t>(min_x), static_cast<std::int32_t>(min_y),
                    static_cast<std::int32_t>(max_x - min_x),
                    static_cast<std::int32_t>(max_y - min_y)};
}

} // namespace terreate::asset
