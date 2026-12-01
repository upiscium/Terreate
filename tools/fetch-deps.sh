#!/bin/sh
# Fetch the build inputs that a distribution does not package (or packages too old),
# for a build outside Nix. Network access happens only when you run this script, only
# for the pinned archives below, and an archive is used only after its SHA-256 matches.
# CMake never downloads anything.
#
# Usage: tools/fetch-deps.sh <destination-directory> [cgltf] [vulkan-headers] [draco] [meshoptimizer] [basisu] [spirv-reflect]
#
# With no dependency name, every dependency below is fetched.
#
#   cgltf           the single header behind AdapterAssetGltfCgltf (no Debian package).
#                   Pinned to the revision in flake.lock (github:jkuhlmann/cgltf).
#   vulkan-headers  Vulkan-Hpp (vulkan/vulkan.hpp, vulkan_raii.hpp) and the C headers.
#                   Terreate needs 1.4.321 or newer (vk::PhysicalDeviceSwapchainMaintenance1FeaturesKHR);
#                   Debian 13 ships 1.4.309. Pinned to v1.4.350, the version of the Nix shell.
#   draco           Draco 1.5.9, built and installed (static library, decoder only, Release) into
#                   <destination-directory>/draco-1.5.9 with CMake and a C++ compiler. The
#                   AdapterAssetDraco component requires Draco >= 1.5.8 (older versions have an
#                   unbounded orientation count in the texture-coordinate prediction decoder:
#                   about 190 hostile bytes make them allocate up to 256 MiB and loop for seconds)
#                   and Debian 13 ships libdraco-dev 1.5.6. Pinned to the 1.5.9 tag.
#   meshoptimizer   meshoptimizer 1.2, built and installed (static library, Release) into
#                   <destination-directory>/meshoptimizer-1.2 with CMake and a C++ compiler; the
#                   backend of AdapterAssetMeshopt (EXT_meshopt_compression). Its encoder is part of
#                   the same library, which the tests use to make their fixtures. Debian 13 ships
#                   0.22, which cannot decode the vertex format version 1 that current encoders
#                   emit (meshopt_encodeVertexVersion: "decodable by 0.23+"). Pinned to the v1.2
#                   tag (the version of the Nix shell).
#   basisu          the Basis Universal 2.50 source tree (BinomialLLC/basis_universal, Apache-2.0), unpacked
#                   to <destination-directory>/basis_universal-<commit>; nothing is built here: the
#                   AdapterAssetBasisu component compiles the transcoder (transcoder/basisu_transcoder.cpp
#                   and zstd/zstddeclib.c) into itself from this tree, and the tests build the `basisu`
#                   tool from it. It installs no CMake package and no distribution packages the
#                   transcoder. The adapter requires >= 2.50. Pinned to the v2_50 tag. The archive is
#                   about 190 MB (the repository carries test images and web assets).
#   spirv-reflect   the SPIRV-Reflect source tree (KhronosGroup/SPIRV-Reflect, Apache-2.0) of the Vulkan SDK
#                   1.4.363.0 release, unpacked to <destination-directory>/SPIRV-Reflect-<commit>; nothing
#                   is built here: the AdapterGraphicsSpirvReflect component compiles spirv_reflect.c into
#                   itself from this tree. It installs no CMake package and no distribution packages it as
#                   a source tree. The adapter requires the API of that release or newer (CMake checks the
#                   header). Pinned to the vulkan-sdk-1.4.363.0 tag.
#
# The script writes only below <destination-directory> and prints the lines to use
# afterwards. It needs curl or wget, tar, and sha256sum (or shasum); draco and meshoptimizer also need cmake and a C++
# compiler (ninja is used when present, make otherwise).
set -eu

CGLTF_REV=85cd62382dfea638278962690cf515023f33ed00
CGLTF_URL="https://github.com/jkuhlmann/cgltf/archive/${CGLTF_REV}.tar.gz"
CGLTF_SHA256=793aba47e4bbe7a1a4c5822313e0b187c07cdb0a610d1ff65dcbd0619e90a65b

# Vulkan-Headers v1.4.350 is this commit.
VULKAN_HEADERS_REV=8864cdc896bbc2a9b6eb36b3218fc9ef57908d77
VULKAN_HEADERS_URL="https://github.com/KhronosGroup/Vulkan-Headers/archive/${VULKAN_HEADERS_REV}.tar.gz"
VULKAN_HEADERS_SHA256=35824117f649befc664a12622bc801eddbba036ac03d906db400ee1c1e7903e9

# Draco 1.5.9 is this commit (tag 1.5.9). The archive is the GitHub source archive of that commit.
DRACO_VERSION=1.5.9
DRACO_REV=554628821c3448319d7d4ae48db170b8c63e1aaf
DRACO_URL="https://github.com/google/draco/archive/${DRACO_REV}.tar.gz"
DRACO_SHA256=a0805527f2c2f983e409a2b353d115606d30084177252f61241d4d5239213900

# meshoptimizer 1.2 is this commit (tag v1.2). The archive is the GitHub source archive of that commit.
MESHOPT_VERSION=1.2
MESHOPT_REV=9d9890c73011d75920af614485296d1e03e95448
MESHOPT_URL="https://github.com/zeux/meshoptimizer/archive/${MESHOPT_REV}.tar.gz"
MESHOPT_SHA256=f002af938e3ba99a6ae50c0036dbbb17f3e433ce8b071d8597590d2d5649bda2

# Basis Universal 2.50 is this commit (tag v2_50). The archive is the GitHub source archive of that commit.
BASISU_VERSION=2.50
BASISU_REV=9bebe16726b3a61c8c213eeee3b7cffb462ef34e
BASISU_URL="https://github.com/BinomialLLC/basis_universal/archive/${BASISU_REV}.tar.gz"
BASISU_SHA256=8f4397a8d547ab07736c34a8d835e783cd019c3a0bd83d343c1bc4ebe7c570df

# SPIRV-Reflect of the Vulkan SDK 1.4.363.0 is this commit (tag vulkan-sdk-1.4.363.0). The archive is
# the GitHub source archive of that commit.
SPIRV_REFLECT_RELEASE=vulkan-sdk-1.4.363.0
SPIRV_REFLECT_REV=f3e261fda74ca81b44d1941931c6b7b5fe236d0e
SPIRV_REFLECT_URL="https://github.com/KhronosGroup/SPIRV-Reflect/archive/${SPIRV_REFLECT_REV}.tar.gz"
SPIRV_REFLECT_SHA256=86162ff30baa482389f601e1c378fbc085b2a890e6f64f2ff58dc028b4250fca

usage() {
  echo "usage: $0 <destination-directory> [cgltf] [vulkan-headers] [draco] [meshoptimizer] [basisu] [spirv-reflect]" >&2
  echo "  downloads the pinned archives, verifies their SHA-256 and unpacks them below" >&2
  echo "  <destination-directory>; with no name, fetches all of them" >&2
}

die() {
  echo "fetch-deps: $*" >&2
  exit 1
}

if [ "$#" -lt 1 ]; then
  usage
  exit 2
fi
case "$1" in
  -h|--help) usage; exit 0 ;;
esac

dest=$1
shift
if [ "$#" -eq 0 ]; then
  set -- cgltf vulkan-headers draco meshoptimizer basisu spirv-reflect
fi
for name in "$@"; do
  case "$name" in
    cgltf|vulkan-headers|draco|meshoptimizer|basisu|spirv-reflect) ;;
    *) usage; die "unknown dependency: $name" ;;
  esac
done

mkdir -p "$dest"
dest=$(cd "$dest" && pwd)

if command -v sha256sum >/dev/null 2>&1; then
  sha256_of() { sha256sum "$1" | cut -d ' ' -f 1; }
elif command -v shasum >/dev/null 2>&1; then
  sha256_of() { shasum -a 256 "$1" | cut -d ' ' -f 1; }
else
  die "need sha256sum or shasum to verify the downloads"
fi

if command -v curl >/dev/null 2>&1; then
  download() { curl --fail --silent --show-error --location --output "$2" "$1"; }
elif command -v wget >/dev/null 2>&1; then
  download() { wget --quiet --output-document="$2" "$1"; }
else
  die "need curl or wget"
fi

work=$(mktemp -d "$dest/.fetch.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# fetch_archive <label> <url> <sha256> <top-level directory in the archive> <marker file inside it>
# Leaves the verified tree at <destination-directory>/<top-level directory>.
fetch_archive() {
  label=$1 url=$2 want=$3 top=$4 marker=$5
  if [ -f "$dest/$top/$marker" ]; then
    echo "fetch-deps: $label already present at $dest/$top (not downloaded again)" >&2
    return 0
  fi
  echo "fetch-deps: downloading $url" >&2
  download "$url" "$work/$label.tar.gz" || die "download failed: $url"
  actual=$(sha256_of "$work/$label.tar.gz")
  if [ "$actual" != "$want" ]; then
    die "SHA-256 mismatch for $label: expected $want, got $actual; nothing was unpacked"
  fi
  mkdir "$work/$label.unpack"
  tar -xzf "$work/$label.tar.gz" -C "$work/$label.unpack"
  [ -f "$work/$label.unpack/$top/$marker" ] || die "the $label archive does not contain $marker"
  [ ! -e "$dest/$top" ] || die "$dest/$top exists but does not hold $marker; remove it and run again"
  mv "$work/$label.unpack/$top" "$dest/$top"
  echo "fetch-deps: $label verified and unpacked to $dest/$top" >&2
}

use_lines=
for name in "$@"; do
  case "$name" in
    cgltf)
      top=cgltf-${CGLTF_REV}
      fetch_archive cgltf "$CGLTF_URL" "$CGLTF_SHA256" "$top" cgltf.h
      use_lines="${use_lines}
# cgltf
export CGLTF_INCLUDE=\"$dest/$top\"
#   or: cmake ... -DTERREATE_CGLTF_INCLUDE_DIR=\"$dest/$top\"
"
      ;;
    vulkan-headers)
      top=Vulkan-Headers-${VULKAN_HEADERS_REV}
      fetch_archive vulkan-headers "$VULKAN_HEADERS_URL" "$VULKAN_HEADERS_SHA256" "$top" include/vulkan/vulkan_raii.hpp
      use_lines="${use_lines}
# Vulkan-Hpp / Vulkan headers
export VULKAN_HEADERS_INCLUDE=\"$dest/$top/include\"
#   or: cmake ... -DTERREATE_VULKAN_HEADERS_INCLUDE_DIR=\"$dest/$top/include\"
"
      ;;
    draco)
      top=draco-${DRACO_REV}
      prefix=$dest/draco-${DRACO_VERSION}
      draco_config=$(find "$prefix" -name draco-config.cmake 2>/dev/null | head -n 1)
      if [ -z "$draco_config" ]; then
        fetch_archive draco "$DRACO_URL" "$DRACO_SHA256" "$top" CMakeLists.txt
        command -v cmake >/dev/null 2>&1 || die "draco is built from source: need cmake"
        # The decoder library only: no transcoder, tests, JS glue or command line tools. The
        # static library is position independent so that position independent executables
        # (the default of Debian's GCC) can link it.
        draco_generator=
        if command -v ninja >/dev/null 2>&1; then draco_generator="-G Ninja"; fi
        echo "fetch-deps: building Draco ${DRACO_VERSION} into $prefix" >&2
        # shellcheck disable=SC2086
        cmake -S "$dest/$top" -B "$work/draco-build" $draco_generator \
          -DCMAKE_BUILD_TYPE=Release \
          -DCMAKE_INSTALL_PREFIX="$prefix" \
          -DBUILD_SHARED_LIBS=OFF \
          -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
          -DDRACO_TESTS=OFF -DDRACO_JS_GLUE=OFF -DDRACO_TRANSCODER_SUPPORTED=OFF \
          -DDRACO_BUILD_EXECUTABLES=OFF >&2 || die "configuring Draco failed"
        cmake --build "$work/draco-build" >&2 || die "building Draco failed"
        cmake --install "$work/draco-build" >&2 || die "installing Draco failed"
        draco_config=$(find "$prefix" -name draco-config.cmake | head -n 1)
        [ -n "$draco_config" ] || die "the Draco install has no draco-config.cmake"
        echo "fetch-deps: Draco ${DRACO_VERSION} installed in $prefix" >&2
      else
        echo "fetch-deps: Draco ${DRACO_VERSION} already present at $prefix (not built again)" >&2
      fi
      draco_dir=$(dirname "$draco_config")
      use_lines="${use_lines}
# Draco ${DRACO_VERSION} (the Draco Adapter needs >= 1.5.8; Debian 13's libdraco-dev is older)
export DRACO_DIR=\"$draco_dir\"
#   or: cmake ... -DTERREATE_DRACO_DIR=\"$draco_dir\"
#   or: cmake ... -DCMAKE_PREFIX_PATH=\"$prefix\"
"
      ;;
    meshoptimizer)
      top=meshoptimizer-${MESHOPT_REV}
      prefix=$dest/meshoptimizer-${MESHOPT_VERSION}
      meshopt_config=$(find "$prefix" -name meshoptimizerConfig.cmake 2>/dev/null | head -n 1)
      if [ -z "$meshopt_config" ]; then
        fetch_archive meshoptimizer "$MESHOPT_URL" "$MESHOPT_SHA256" "$top" CMakeLists.txt
        command -v cmake >/dev/null 2>&1 || die "meshoptimizer is built from source: need cmake"
        # The library only: no demo, no gltfpack. The static library is position independent so
        # that position independent executables (the default of Debian's GCC) can link it.
        meshopt_generator=
        if command -v ninja >/dev/null 2>&1; then meshopt_generator="-G Ninja"; fi
        echo "fetch-deps: building meshoptimizer ${MESHOPT_VERSION} into $prefix" >&2
        # shellcheck disable=SC2086
        cmake -S "$dest/$top" -B "$work/meshopt-build" $meshopt_generator \
          -DCMAKE_BUILD_TYPE=Release \
          -DCMAKE_INSTALL_PREFIX="$prefix" \
          -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
          -DMESHOPT_BUILD_SHARED_LIBS=OFF -DMESHOPT_BUILD_DEMO=OFF \
          -DMESHOPT_BUILD_GLTFPACK=OFF -DMESHOPT_INSTALL=ON >&2 ||
          die "configuring meshoptimizer failed"
        cmake --build "$work/meshopt-build" >&2 || die "building meshoptimizer failed"
        cmake --install "$work/meshopt-build" >&2 || die "installing meshoptimizer failed"
        meshopt_config=$(find "$prefix" -name meshoptimizerConfig.cmake | head -n 1)
        [ -n "$meshopt_config" ] || die "the meshoptimizer install has no meshoptimizerConfig.cmake"
        echo "fetch-deps: meshoptimizer ${MESHOPT_VERSION} installed in $prefix" >&2
      else
        echo "fetch-deps: meshoptimizer ${MESHOPT_VERSION} already present at $prefix (not built again)" >&2
      fi
      meshopt_dir=$(dirname "$meshopt_config")
      use_lines="${use_lines}
# meshoptimizer ${MESHOPT_VERSION} (the backend of the meshoptimizer Adapter; Debian 13 ships 0.22, which cannot decode the vertex format version 1 that current encoders emit)
export MESHOPT_DIR=\"$meshopt_dir\"
#   or: cmake ... -DTERREATE_MESHOPT_DIR=\"$meshopt_dir\"
#   or: cmake ... -DCMAKE_PREFIX_PATH=\"$prefix\"
"
      ;;
    basisu)
      top=basis_universal-${BASISU_REV}
      # The source tree only: the transcoder is compiled into the Adapter by its CMake file.
      fetch_archive basisu "$BASISU_URL" "$BASISU_SHA256" "$top" transcoder/basisu_transcoder.cpp
      use_lines="${use_lines}
# Basis Universal ${BASISU_VERSION} (the source tree of the Basis Universal Adapter's transcoder; the Adapter needs >= 2.50)
export BASISU_DIR=\"$dest/$top\"
#   or: cmake ... -DTERREATE_BASISU_DIR=\"$dest/$top\"
"
      ;;
    spirv-reflect)
      top=SPIRV-Reflect-${SPIRV_REFLECT_REV}
      # The source tree only: spirv_reflect.c is compiled into the Adapter by its CMake file.
      fetch_archive spirv-reflect "$SPIRV_REFLECT_URL" "$SPIRV_REFLECT_SHA256" "$top" spirv_reflect.c
      use_lines="${use_lines}
# SPIRV-Reflect ${SPIRV_REFLECT_RELEASE} (the source tree of the SPIR-V reflection Adapter's backend; the Adapter needs the API of this release or newer)
export SPIRV_REFLECT_DIR=\"$dest/$top\"
#   or: cmake ... -DTERREATE_SPIRV_REFLECT_DIR=\"$dest/$top\"
"
      ;;
  esac
done

printf '\n# Use these (CMake reads the environment variable or the cache variable; the cache variable wins):\n%s' "$use_lines"
