#ifndef TERREATE_GRAPHICS_MEASUREMENT_HPP
#define TERREATE_GRAPHICS_MEASUREMENT_HPP

#include <string>

namespace terreate::graphics {

/// Optional, application-chosen labels that travel with a measurement result
/// (a QueryPool's results, a memory budget or a memory statistics snapshot).
/// Both strings are free text owned by the application; Terreate never
/// interprets them, never registers them anywhere and never sends them to the
/// driver (use `debug_utils.hpp` for native object names). An empty identity is
/// the default and costs nothing beyond two empty strings.
struct MeasurementIdentity {
  /// A human readable label, for example "shadow pass".
  std::string name{};
  /// An application-defined stable identifier, for example a pass or frame id.
  std::string caller_id{};
};

} // namespace terreate::graphics

#endif // TERREATE_GRAPHICS_MEASUREMENT_HPP
