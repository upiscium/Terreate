#!/bin/sh
# Runs INSIDE the verification container (see tools/verify-non-nix.sh): configure,
# build and run CTest on the Terreate source tree in /work/src, then print a summary.
# POSIX sh. Nothing here knows about Nix.
set -eu

src=${TERREATE_SRC:-/work/src}
build=${TERREATE_BUILD:-/work/build}
build_type=${TERREATE_BUILD_TYPE:-Debug}
use_xvfb=${TERREATE_VERIFY_XVFB:-1}
jobs=${TERREATE_VERIFY_JOBS:-$(nproc)}

# The directories fetched by tools/fetch-deps.sh when the image was built.
cgltf_dir=$(find /opt/deps -maxdepth 1 -type d -name 'cgltf-*' | head -n 1)
vulkan_headers_root=$(find /opt/deps -maxdepth 1 -type d -name 'Vulkan-Headers-*' | head -n 1)
vulkan_headers_dir=$vulkan_headers_root/include
draco_prefix=$(find /opt/deps -maxdepth 1 -type d -name 'draco-[0-9]*.[0-9]*.[0-9]*' | head -n 1)
draco_dir=$(dirname "$(find "$draco_prefix" -name draco-config.cmake | head -n 1)")
if [ -z "$draco_prefix" ] || [ "$draco_dir" = . ]; then
  echo "no installed Draco under /opt/deps"
  exit 1
fi
meshopt_prefix=$(find /opt/deps -maxdepth 1 -type d -name 'meshoptimizer-[0-9]*.[0-9]*' | head -n 1)
meshopt_dir=$(dirname "$(find "$meshopt_prefix" -name meshoptimizerConfig.cmake | head -n 1)")
if [ -z "$meshopt_prefix" ] || [ "$meshopt_dir" = . ]; then
  echo "no installed meshoptimizer under /opt/deps"
  exit 1
fi
basisu_dir=$(find /opt/deps -maxdepth 1 -type d -name 'basis_universal-*' | head -n 1)
if [ -z "$basisu_dir" ] || [ ! -f "$basisu_dir/transcoder/basisu_transcoder.cpp" ]; then
  echo "no Basis Universal source tree under /opt/deps"
  exit 1
fi

spirv_reflect_dir=$(find /opt/deps -maxdepth 1 -type d -name 'SPIRV-Reflect-*' | head -n 1)
if [ -z "$spirv_reflect_dir" ] || [ ! -f "$spirv_reflect_dir/spirv_reflect.c" ]; then
  echo "no SPIRV-Reflect source tree under /opt/deps"
  exit 1
fi

echo "== versions"
g++ --version | head -n 1
cmake --version | head -n 1
ninja --version | sed 's/^/ninja /'
echo "GLFW: $(dpkg-query -W -f='${Version}' libglfw3-dev)"
echo "libvulkan-dev (loader and distribution headers; the headers are too old for Terreate): $(dpkg-query -W -f='${Version}' libvulkan-dev)"
echo "Vulkan-Hpp headers used: $vulkan_headers_dir (VK_HEADER_VERSION $(sed -n 's/^#define VK_HEADER_VERSION \([0-9]*\)$/\1/p' "$vulkan_headers_dir/vulkan/vulkan_core.h"))"
echo "VulkanMemoryAllocator: $(dpkg-query -W -f='${Version}' libvulkan-memory-allocator-dev)"
echo "stb: $(dpkg-query -W -f='${Version}' libstb-dev)"
echo "shaderc: $(dpkg-query -W -f='${Version}' libshaderc-dev) (Debian package, found by the standard search; no CMake package)"
echo "FreeType: $(dpkg-query -W -f='${Version}' libfreetype-dev) (Debian package, found by the standard search; headers in /usr/include/freetype2, the shared libfreetype.so; its static libfreetype.a is not accepted)"
draco_version=$(sed -n 's/.*kDracoVersion\[\] = "\(.*\)";.*/\1/p' "$draco_prefix/include/draco/core/draco_version.h")
echo "Draco $draco_version (built by fetch-deps.sh; Debian's libdraco-dev 1.5.6 is too old): ${draco_dir:-NOT FOUND}"
echo "meshoptimizer $(basename "$meshopt_prefix") (built by fetch-deps.sh; Debian 13's 0.22 cannot decode vertex format version 1): ${meshopt_dir:-NOT FOUND}"
echo "Basis Universal $(sed -n 's/.*BASISD_VERSION_STRING "\(.*\)".*/\1/p' "$basisu_dir/transcoder/basisu_transcoder_internal.h") (source tree fetched by fetch-deps.sh, compiled into the Adapter; not packaged by Debian): $basisu_dir"
echo "SPIRV-Reflect (source tree fetched by fetch-deps.sh, vulkan-sdk-1.4.363.0, compiled into the Adapter; not packaged by Debian): $spirv_reflect_dir"
echo "mesa-vulkan-drivers (lavapipe): $(dpkg-query -W -f='${Version}' mesa-vulkan-drivers)"
echo "vulkan-validationlayers: $(dpkg-query -W -f='${Version}' vulkan-validationlayers)"
echo "cgltf: ${cgltf_dir:-NOT FOUND}"

# The package test builds an external consumer of the installed package. A consumer finds
# Vulkan through FindVulkan, which starts at $VULKAN_SDK/include, before the distribution's
# too old headers in /usr/include.
export VULKAN_SDK="$vulkan_headers_root"

echo "== configure"
cd "$src"
cmake -S "$src" -B "$build" -G Ninja \
  -DCMAKE_BUILD_TYPE="$build_type" \
  -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ \
  -DTERREATE_BUILD_DOCS=OFF \
  -DTERREATE_VULKAN_HEADERS_INCLUDE_DIR="$vulkan_headers_dir" \
  -DTERREATE_CGLTF_INCLUDE_DIR="$cgltf_dir" \
  -DTERREATE_DRACO_DIR="$draco_dir" \
  -DTERREATE_MESHOPT_DIR="$meshopt_dir" \
  -DTERREATE_BASISU_DIR="$basisu_dir" \
  -DTERREATE_SPIRV_REFLECT_DIR="$spirv_reflect_dir"

# The shaderc Adapter (#521) must be built here: Debian's libshaderc-dev is found by the standard
# search and the Adapter is on by default when it is. Fail loudly instead of silently running
# without its tests.
if ! grep -q '^TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC:BOOL=ON$' "$build/CMakeCache.txt"; then
  echo "the shaderc Adapter (TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC) is not enabled although libshaderc-dev is installed"
  exit 1
fi
echo "AdapterGraphicsShaderc: enabled"

# The FreeType Adapter (#527) too: Debian's libfreetype-dev (2.13.3, the minimum) is found by the
# standard search and the Adapter is on by default when it is.
if ! grep -q '^TERREATE_BUILD_ADAPTER_ASSET_FREETYPE:BOOL=ON$' "$build/CMakeCache.txt"; then
  echo "the FreeType Adapter (TERREATE_BUILD_ADAPTER_ASSET_FREETYPE) is not enabled although libfreetype-dev is installed"
  exit 1
fi
echo "AdapterAssetFreetype: enabled"

# The HarfBuzz Adapter (#301) needs HarfBuzz 13.2.1 or newer; Debian 13 has 10.2.0 and the image installs none,
# so the Adapter is off here and its tests are not run (not an error: no HarfBuzz is supplied).
if grep -q '^TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ:BOOL=ON$' "$build/CMakeCache.txt"; then
  echo "AdapterAssetHarfbuzz: enabled"
else
  echo "AdapterAssetHarfbuzz: not built (no HarfBuzz >= 13.2.1; set TERREATE_HARFBUZZ_DIR to build it)"
fi

# The ICU Adapter (#561) needs ICU 78.3 or newer; Debian 13 has 76.1 (below the minimum, not run) and the image installs
# none, so the Adapter is off here and its tests are not run (not an error: no sufficient ICU is supplied).
if grep -q '^TERREATE_BUILD_ADAPTER_ASSET_ICU:BOOL=ON$' "$build/CMakeCache.txt"; then
  echo "AdapterAssetIcu: enabled"
else
  echo "AdapterAssetIcu: not built (no ICU >= 78.3; set TERREATE_ICU_DIR to build it)"
fi

echo "== build"
cmake --build "$build" -j "$jobs"

# run_ctest <ctest arguments>: under Xvfb (a window system in memory) unless disabled.
run_ctest() {
  if [ "$use_xvfb" = 1 ]; then
    xvfb-run -a -s "-screen 0 1280x1024x24" ctest "$@"
  else
    env -u DISPLAY -u WAYLAND_DISPLAY ctest "$@"
  fi
}

echo "== test"
cd "$build"
if [ "$use_xvfb" = 1 ]; then
  echo "(display: Xvfb through xvfb-run)"
else
  echo "(display: none; window tests are expected to SKIP)"
fi
status=0
log=$build/ctest-output.log
run_ctest -j "$jobs" >"$log" 2>&1 || status=$?

echo "== summary"
passed=$(grep -c ' Passed ' "$log" || true)
skipped=$(grep -c '\*\*\*Skipped' "$log" || true)
failed=$(grep -cE '\*\*\*(Failed|Exception|Timeout|Not Run)' "$log" || true)
# BLOCKED: tests that report a missing prerequisite (they fail in CTest); count the tests.
blocked=$(grep -E '^[0-9]+: .*BLOCKED' "$log" | sed -E 's/^([0-9]+):.*/\1/' | sort -u | wc -l | tr -d ' ')
echo "ctest exit status: $status"
echo "passed: $passed  skipped: $skipped  failed: $failed  blocked (tests printing BLOCKED): $blocked"
if [ "$skipped" -gt 0 ]; then
  echo "skipped tests and the reason they print:"
  grep '\*\*\*Skipped' "$log" | sed -E 's/^ *[0-9]+\/[0-9]+ Test +#[0-9]+: ([^ ]+) .*/\1/' |
  while read -r name; do
    echo "  $name"
    run_ctest -R "^${name}\$" -V </dev/null 2>&1 | grep -E '^[0-9]+: .*SKIP' | sed -E 's/^[0-9]+: +/      /' | sort -u | head -n 5 || true
  done
fi
if [ "$failed" -gt 0 ]; then
  echo "failed tests:"
  grep -E '\*\*\*(Failed|Exception|Timeout|Not Run)' "$log" | sed -E 's/^ *[0-9]+\/[0-9]+ Test +#[0-9]+: /  /'
  echo "== output of the failed tests (rerun)"
  run_ctest --rerun-failed --output-on-failure 2>&1 | head -n 400 || true
fi
exit "$status"
