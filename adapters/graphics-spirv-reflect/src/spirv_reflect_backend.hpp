#ifndef TERREATE_ADAPTER_GRAPHICS_SPIRV_REFLECT_BACKEND_HPP
#define TERREATE_ADAPTER_GRAPHICS_SPIRV_REFLECT_BACKEND_HPP

// The one place that includes the backends: SPIRV-Reflect (a C library, compiled into the Adapter)
// and the SPIRV-Tools validator (an installed library). No public header includes either.
// SPIRV_REFLECT_USE_SYSTEM_SPIRV_H is not defined: SPIRV-Reflect finds the SPIR-V definitions that
// ship in its own source tree.
#include <spirv-tools/libspirv.h>
#include <spirv_reflect.h>

#endif // TERREATE_ADAPTER_GRAPHICS_SPIRV_REFLECT_BACKEND_HPP
