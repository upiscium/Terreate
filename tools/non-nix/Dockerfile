# Debian 13 (trixie) build environment for Terreate WITHOUT Nix.
#
# Built and used by tools/verify-non-nix.sh (build context: the tools/ directory).
# Everything comes from Debian packages except cgltf (which Debian does not package), the
# Vulkan headers, Draco (Debian's libdraco-dev is 1.5.6, the Adapter needs >= 1.5.8),
# meshoptimizer (the backend of the meshoptimizer Adapter), Basis Universal (the source tree of
# the Basis Universal Adapter's transcoder, which no distribution packages) and SPIRV-Reflect (the
# source tree of the SPIR-V reflection Adapter's backend, likewise): tools/fetch-deps.sh
# downloads the pinned archives, checks their SHA-256 and unpacks them (Draco and meshoptimizer are
# built and installed from source; Basis Universal and SPIRV-Reflect are only unpacked, the
# Adapters compile them). There is no Nix in this image.
FROM debian:trixie

ENV DEBIAN_FRONTEND=noninteractive

# Toolchain: GCC/g++, CMake, Ninja, ccache (optional), pkg-config.
# Libraries: GLFW (+ its X11/Wayland development packages as dependencies),
# libwayland-dev (wayland-scanner and the wayland-client headers) and wayland-protocols: build-time only, for
# Platform's Wayland IME committed text (zwp_text_input_v3); libwayland-client itself is loaded with dlopen.
# Vulkan headers incl. Vulkan-Hpp and the loader (libvulkan-dev), VulkanMemoryAllocator, stb,
# Draco is NOT installed from Debian (libdraco-dev is 1.5.6, too old) but built by fetch-deps.sh.
# meshoptimizer is not installed from Debian either (Debian 13 ships 0.22, which cannot decode
# the vertex format version 1 that current encoders emit); fetch-deps.sh builds 1.2.
# spirv-tools (SPIRV-Tools, the validator of the SPIR-V reflection Adapter) is installed from Debian.
# libshaderc-dev (shaderc 2025.2, the backend of the shaderc shader compiler Adapter) too: Debian 13
# ships the headers, libshaderc.so and the static libraries, and no CMake package (the build finds it
# by files).
# libfreetype-dev (FreeType 2.13.3, the backend of the FreeType font Adapter) too: Debian 13 ships the
# headers in /usr/include/freetype2 and libfreetype.so, which the standard search finds (nothing to set).
# The static libfreetype.a in the same package is NOT accepted by the build (a shared library only).
# HarfBuzz is NOT installed: the HarfBuzz shaping Adapter needs 13.2.1 or newer and Debian 13 ships 10.2.0, so
# the Adapter is off by default in this image (supply a newer HarfBuzz with TERREATE_HARFBUZZ_DIR to build it).
# ICU is NOT installed: the ICU line break Adapter needs 78.3 or newer (the release it was built and tested with)
# and Debian 13's libicu-dev is 76.1 (below the minimum, not run), so the Adapter is off by default in this image
# (supply an ICU >= 78.3 with TERREATE_ICU_DIR to build it).
# Vulkan runtime for tests without a GPU: Mesa lavapipe (mesa-vulkan-drivers) and the
# Khronos validation layer (vulkan-validationlayers); vulkan-tools gives vulkaninfo.
# Window tests: xvfb + xauth (an X server in memory) and its Vulkan presentation path.
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config ccache git ca-certificates curl \
      libglfw3-dev libvulkan-dev libvulkan-memory-allocator-dev libstb-dev spirv-tools libshaderc-dev libfreetype-dev libwayland-dev wayland-protocols \
      mesa-vulkan-drivers vulkan-validationlayers vulkan-tools \
      xvfb xauth \
 && rm -rf /var/lib/apt/lists/*

# A non-root build user (uid 1000) owns the build.
RUN useradd --create-home --uid 1000 --shell /bin/sh builder \
 && mkdir -p /work /opt/deps \
 && chown builder:builder /work /opt/deps

COPY fetch-deps.sh /usr/local/bin/terreate-fetch-deps
USER builder
WORKDIR /work

# cgltf, Vulkan-Headers (Debian 13 ships 1.4.309, Terreate needs >= 1.4.321), Draco 1.5.9
# (Debian 13 ships 1.5.6, the Adapter needs >= 1.5.8), meshoptimizer 1.2, the Basis Universal
# 2.50 source tree and the SPIRV-Reflect vulkan-sdk-1.4.363.0 source tree: pinned and hash-verified by the helper script (explicit network use, at image
# build time; Draco and meshoptimizer are built from the verified source).
RUN terreate-fetch-deps /opt/deps
