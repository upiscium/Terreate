# Building without Nix

Terreate is a library: you can build and use it with any toolchain that provides its dependencies.
The pinned [Nix](https://nixos.org/) shell (`nix develop`) stays the **reference environment**: it is the
only place the full quality gate runs, and it is the source of every version this page calls "pinned". This
page lists what Terreate needs, how CMake finds each dependency, where to get it without Nix (Debian 13
package names, plus a helper script for the two things Debian does not provide), the exact commands, and the
result of a real run on Debian 13 inside a container with no Nix.

CMake never downloads anything and has no Nix-specific logic. Every dependency location reaches CMake through
an environment variable, a CMake cache variable, or `find_package` / `find_path`.

## What is promised outside Nix

| | Outside Nix |
| --- | --- |
| Configure, build, and CTest | **Promised**, on Debian 13 with the packages and pinned downloads below (this is what `tools/verify-non-nix.sh` runs). Other distributions need the same dependencies at the minimum versions below; they are not verified |
| Documentation build and the CTests `docs.doxygen` / `docs.sphinx` | Optional. Configure with `-DTERREATE_BUILD_DOCS=OFF` (these tests then do not exist) |
| Format (`clang-format`), lint (`clang-tidy`) | Optional; the configuration files are in the repository, nothing else is needed from the build |
| The gate, `just project::check` | **Nix only.** It enters the pinned shell itself and also runs format, lint, the documentation tests, and the whole CTest suite in one pinned environment |

A CTest run outside Nix is therefore a valid check of "does it build and do the tests pass here", and is not the
gate. Anything the gate would catch through a newer or older compiler, `clang-tidy` or the documentation tests is
not covered.

## Dependency inventory

"Found by" says how CMake locates it: an environment variable, a cache variable, or a search. Where two
spellings exist the cache variable wins, and a value that is set but wrong is an error, never a fall-through to
something else on the system.

| Dependency | Needed for | Minimum | Found by | Debian 13 (trixie) | Notes |
| --- | --- | --- | --- | --- | --- |
| GCC/g++ (C++23) | everything | GCC 14 verified; older not verified | `CMAKE_CXX_COMPILER` (the build refuses any other compiler id) | `g++` (14.2) via `build-essential` | The Nix shell has GCC 15.3. Some tests link with GNU ld `-Wl,--wrap`, so they need GNU ld |
| CMake | everything | 3.28 | n/a | `cmake` (3.31.6) | The Nix shell has 4.3.4 |
| Ninja | the preset and the verified commands | any recent | `-G Ninja` | `ninja-build` (1.12.1) | Other generators are not verified |
| GLFW | Platform, the windowed examples | 3.4 | `find_package(glfw3 3.4 CONFIG)`; `glfw3_DIR` or `CMAKE_PREFIX_PATH` for a private prefix | `libglfw3-dev` (3.4) | Pulls in the X11 and Wayland development packages itself. The Nix shell has 3.4 |
| wayland-scanner, the wayland-client headers, wayland-protocols | Platform (optional, build time only) | any with `unstable/text-input/text-input-unstable-v3.xml` | `pkg-config` (`wayland-client`, `wayland-protocols`) and `wayland-scanner` on `PATH`; `TERREATE_PLATFORM_WAYLAND_TEXT_INPUT=AUTO|ON|OFF` | `libwayland-dev`, `wayland-protocols` | Builds the Wayland IME committed-text path. AUTO (the default) turns it off with a status message when one is missing, `ON` makes that a configure error. Nothing is linked: libwayland-client is loaded with `dlopen` at run time, so an installed Terreate needs only the `dl` library. The Nix shell has all three |
| Vulkan loader and C headers | Graphics | Vulkan 1.3 | `find_package(Vulkan)` (provides `Vulkan::Vulkan`) | `libvulkan-dev` (1.4.309) | Debian's `libvulkan-dev` also ships `vulkan.hpp`, but see the next row |
| Vulkan-Hpp (`vulkan/vulkan.hpp`, `vulkan/vulkan_raii.hpp`) | Graphics | **Vulkan-Headers 1.4.321** (needs `vk::PhysicalDeviceSwapchainMaintenance1FeaturesKHR`) | **Explicit only**: cache variable `TERREATE_VULKAN_HEADERS_INCLUDE_DIR`, else environment variable `VULKAN_HEADERS_INCLUDE`; never searched | **Too old**: `libvulkan-dev` is 1.4.309 | Use `tools/fetch-deps.sh vulkan-headers` (pinned to v1.4.350, the version of the Nix shell). The directory that contains `vulkan/` and `vk_video/`, for example `<dir>/include`. The loader may be older than the headers |
| VulkanMemoryAllocator | Graphics | 3.2.1 verified (the Nix shell has 3.3.0); an older minimum is not determined | `find_package(VulkanMemoryAllocator CONFIG)` (provides `GPUOpen::VulkanMemoryAllocator`) | `libvulkan-memory-allocator-dev` (3.2.1) | |
| stb (`stb_image.h`) | `AdapterAssetImageStb` only | the header at any 2.x revision that builds (Debian: 2024-11-09) | cache variable `TERREATE_STB_INCLUDE_DIR`, else environment variable `STB_INCLUDE`, else a search for `stb_image.h` (also below an `stb` directory) | `libstb-dev` (installs `/usr/include/stb/stb_image.h`, found by the search) | A private build input of that one library, never a package dependency. Without it the Adapter is off by default |
| cgltf (`cgltf.h`) | `AdapterAssetGltfCgltf` only | the pinned revision `85cd623` (flake.lock) | cache variable `TERREATE_CGLTF_INCLUDE_DIR`, else environment variable `CGLTF_INCLUDE`, else a search for `cgltf.h` (also below a `cgltf` directory) | **Not packaged** | Use `tools/fetch-deps.sh cgltf`. A private build input, like stb. Without it the Adapter is off by default |
| Draco (libdraco) | `AdapterAssetDraco` only | **1.5.8** (1.5.9 verified, 1.5.9 in the Nix shell). Older versions have an unbounded orientation count in the texture-coordinate prediction decoder (about 190 hostile bytes make them allocate up to 256 MiB and loop for seconds), fixed in 1.5.8; CMake refuses them at configure time | cache variable `TERREATE_DRACO_DIR` (the directory that contains `draco-config.cmake`), else environment variable `DRACO_DIR`, else `find_package(draco CONFIG)` (`CMAKE_PREFIX_PATH`, system prefixes) | **Not packaged new enough**: Debian 13's `libdraco-dev` is 1.5.6, too old (the Adapter is off by default with it, and an explicit `ON` is a configure error). `tools/fetch-deps.sh draco` downloads the pinned 1.5.9 source archive (SHA-256 verified before unpacking) and builds a static decoder library into `<dir>/draco-1.5.9` (needs cmake and a C++ compiler) | Unlike stb and cgltf a **compiled** library: the Adapter links it privately, and an installed Terreate finds it again (`find_package(draco CONFIG)`) only for the `AdapterAssetDraco` component, and refuses a Draco older than 1.5.8 there too. Without a sufficient Draco the Adapter is off by default |
| meshoptimizer | `AdapterAssetMeshopt` only | **1.2** (the version tested and pinned; older ones are not supported; 1.2 in the Nix shell). CMake refuses an older one at configure time. Vertex streams written with the default format version 1 are decodable by 0.23 and newer only (`meshopt_encodeVertexVersion`) | cache variable `TERREATE_MESHOPT_DIR` (the directory that contains `meshoptimizerConfig.cmake`), else environment variable `MESHOPT_DIR`, else `find_package(meshoptimizer CONFIG)` (`CMAKE_PREFIX_PATH`, system prefixes) | **Not packaged new enough**: Debian 13's meshoptimizer is 0.22, below the minimum (the Adapter is off by default with it, and an explicit `ON` is a configure error). `tools/fetch-deps.sh meshoptimizer` downloads the pinned 1.2 source archive (SHA-256 verified before unpacking) and builds a static library into `<dir>/meshoptimizer-1.2` (needs cmake and a C++ compiler) | Like Draco a **compiled** library: the Adapter links it privately, and an installed Terreate finds it again (`find_package(meshoptimizer CONFIG)`) only for the `AdapterAssetMeshopt` component, and refuses a meshoptimizer older than 1.2 there too. The tests also use its encoder to make their fixtures |
| Basis Universal (source tree) | `AdapterAssetBasisu` only | **2.50** (the version tested and pinned; older ones are not supported; 2.50 in the Nix shell). CMake refuses an older tree at configure time (it reads `BASISD_VERSION_STRING` of `transcoder/basisu_transcoder_internal.h`). | cache variable `TERREATE_BASISU_DIR`, else environment variable `BASISU_DIR`; each names the **root of the source tree**. There is no search | **Not packaged** (no distribution and no CMake package). The Adapter compiles `transcoder/basisu_transcoder.cpp` and `zstd/zstddeclib.c` into itself, so it needs a **C compiler** as well as g++ and the installed package needs nothing from it. `tools/fetch-deps.sh <dir> basisu` downloads and unpacks the pinned tree (about 190 MB) |
| SPIRV-Reflect (source tree) | `AdapterGraphicsSpirvReflect` only | the API of the pinned release `vulkan-sdk-1.4.363.0` (commit `f3e261f`); CMake refuses a tree whose `spirv_reflect.h` lacks the names the Adapter uses (SPIRV-Reflect has no version number in its sources) | cache variable `TERREATE_SPIRV_REFLECT_DIR`, else environment variable `SPIRV_REFLECT_DIR`; each names the **root of the source tree**. There is no search | **Not packaged** as a source tree. The Adapter compiles `spirv_reflect.c` into itself, so it needs a **C compiler** as well as g++ and the installed package needs nothing from it. `tools/fetch-deps.sh <dir> spirv-reflect` downloads and unpacks the pinned tree |
| SPIRV-Tools (validator) | `AdapterGraphicsSpirvReflect` only | a `libspirv.h` that declares SPIR-V 1.6 validation (`SPV_ENV_UNIVERSAL_1_6`, `spvValidateWithOptions`, `spvValidatorOptionsSetScalarBlockLayout`); the Nix shell has 1.4.350.0. SPIRV-Tools has no version in its package or headers, so this is checked by name | cache variable `TERREATE_SPIRV_TOOLS_DIR` (the directory that contains `SPIRV-ToolsConfig.cmake`), else environment variable `SPIRV_TOOLS_DIR`, else `find_package(SPIRV-Tools CONFIG)` (`CMAKE_PREFIX_PATH`, system prefixes) | `spirv-tools` (**not verified here**: this was not run in the Debian image, see the note below the table) | Like Draco a **compiled** library: the Adapter links the static target privately, and an installed Terreate finds it again (`find_package(SPIRV-Tools CONFIG)`) only for the `AdapterGraphicsSpirvReflect` component. Every module is validated with it before SPIRV-Reflect (which assumes valid SPIR-V) sees it |
| shaderc (headers and shared library) | `AdapterGraphicsShaderc` only | **2025.2** (the oldest tested: Debian 13; 2026.1 in the Nix shell passes the same tests). shaderc has no version macro and no run-time version (Debian's `shaderc.pc` says 2023.8.1 for 2025.2), so CMake refuses headers that lack the names the Adapter uses (`shaderc_env_version_vulkan_1_4`, `shaderc_spirv_version_1_6`, ...) | cache variable `TERREATE_SHADERC_DIR`, else environment variable `SHADERC_DIR`; each names the **root of an installation** (`include/shaderc/shaderc.hpp`, the library below `lib`, `lib64` or `lib/<multiarch>`); else the standard search (`CMAKE_PREFIX_PATH`, system prefixes). shaderc publishes **no CMake package**, so there is no `find_package` | `libshaderc-dev` (2025.2-1: found by the standard search, nothing to set; **verified** in the Debian image with `tools/verify-non-nix.sh`) | A compiled **shared** library (`libshaderc_shared.so` or `libshaderc.so`; a static `libshaderc.a` is not accepted) linked privately; the installed package finds it again (same rules) only for the `AdapterGraphicsShaderc` component and records no build path. The Adapter is **on by default** only when Graphics is and shaderc is found |
| FreeType (headers and shared library) | `AdapterAssetFreetype` only | **2.13.3** (Debian 13; 2.14.3 in the Nix shell). The release is read from the `FREETYPE_MAJOR`/`FREETYPE_MINOR`/`FREETYPE_PATCH` macros of `freetype/freetype.h` (not from `freetype2.pc`: its `Version` is a libtool number, `26.2.20` for 2.13.3); CMake refuses an older one | cache variable `TERREATE_FREETYPE_DIR`, else environment variable `FREETYPE_DIR`; each names the **root of an installation** (`include/freetype2/freetype/freetype.h`, the library below `lib`, `lib64` or `lib/<multiarch>`); else the standard search (`CMAKE_PREFIX_PATH`, system prefixes). The first value that is set decides. FreeType's CMake package is not required, so there is no `find_package` | `libfreetype-dev` (2.13.3: found by the standard search, nothing to set) | A compiled **shared** library (`libfreetype.so`; a static `libfreetype.a` alone is not accepted, it needs its own dependencies) linked privately; the installed package finds it again (same rules) only for the `AdapterAssetFreetype` component and records no build path. FreeType is not bundled. The Adapter is **on by default** only when Asset is and FreeType is found |
| HarfBuzz (headers and shared library) | `AdapterAssetHarfbuzz` only | **13.2.1** (the Nix shell's release, the only one tested; Debian 13's 10.2.0 is too old). The release is read from the `HB_VERSION_MAJOR`/`MINOR`/`MICRO` macros of `harfbuzz/hb-version.h`; CMake refuses an older one | cache variable `TERREATE_HARFBUZZ_DIR`, else environment variable `HARFBUZZ_DIR`; each names the **root of an installation** (`include/harfbuzz/hb.h`, the library below `lib`, `lib64` or `lib/<multiarch>`); else the standard search (`CMAKE_PREFIX_PATH`, system prefixes). The first value that is set decides. HarfBuzz's CMake package is not required, so there is no `find_package` | none (Debian 13 has 10.2.0, too old: supply a newer HarfBuzz with `TERREATE_HARFBUZZ_DIR`) | A compiled **shared** library (`libharfbuzz.so`; a static `libharfbuzz.a` alone is not accepted) linked privately; the installed package finds it again (same rules) only for the `AdapterAssetHarfbuzz` component and records no build path. HarfBuzz is not bundled. The Adapter is **on by default** only when Asset is and HarfBuzz is found. See [HarfBuzz Adapter](../architecture/asset_harfbuzz.md). |
| ICU (headers and shared library `libicuuc`) | `AdapterAssetIcu` only | **78.3** (the Nix shell's release, the only one tested, Unicode 17.0; Debian 13's 76.1 is **below the minimum and was not run**). The release is read from the `U_ICU_VERSION_MAJOR_NUM`/`MINOR_NUM` macros of `unicode/uvernum.h`; CMake refuses an older one | cache variable `TERREATE_ICU_DIR`, else environment variable `ICU_DIR`; each names the **root of an installation** (`include/unicode/ubrk.h`, the library below `lib`, `lib64` or `lib/<multiarch>`); else the standard search (`CMAKE_PREFIX_PATH`, system prefixes). The first value that is set decides. ICU's CMake and pkg-config files are not used | none (Debian 13's `libicu-dev` is 76.1, too old: supply ICU 78.3 or newer with `TERREATE_ICU_DIR`) | A compiled **shared** library (`libicuuc.so`, with `libicudata` loaded through it; a static `libicuuc.a` alone is not accepted) linked privately; the installed package finds it again (same rules) only for the `AdapterAssetIcu` component and records no build path. ICU (Unicode License v3) is not bundled. The Adapter is **on by default** only when Asset is and a sufficient ICU is found. See [ICU Adapter](../architecture/asset_icu.md). |
| Vulkan ICD for the tests | GPU tests | Vulkan 1.3 device | the Vulkan loader | `mesa-vulkan-drivers` (Mesa lavapipe, a software device) | Any real driver works as well |
| Khronos validation layer | GPU tests | any recent | the Vulkan loader (`VK_LAYER_PATH` if you installed it privately) | `vulkan-validationlayers` | Some tests fail without it; see below |
| X server (optional) | window tests | any | `DISPLAY` | `xvfb`, `xauth` (run under `xvfb-run`) | Without a display the window tests report SKIP |
| `vulkaninfo` (optional) | diagnosis | any | `PATH` | `vulkan-tools` | |
| ccache (optional) | speed | any | `CMAKE_CXX_COMPILER_LAUNCHER=ccache` | `ccache` | |
| Doxygen, Sphinx with Furo, MyST-Parser, Breathe and sphinx-copybutton | documentation (`TERREATE_BUILD_DOCS=ON`) | Doxygen 1.9, Sphinx 8 | `find_program(doxygen)`, `find_program(sphinx-build)` | `doxygen`, `python3-sphinx`, `python3-myst-parser`, `python3-breathe`, `python3-sphinx-copybutton`; Furo is **not packaged**, install it with `pip install furo` | Optional. Not exercised in the verification below |
| `just`, `clang-format`, `clang-tidy` | the gate and its parts | the Nix shell's versions decide | `PATH` | `just`, `clang-format`, `clang-tidy` | Optional; only the gate needs them together |

Not needed by the build: the shader tools of the Nix shell (Slang, glslang, spirv-cross; shaderc only as the library of `AdapterGraphicsShaderc`, above), `glm` and
`spdlog` (the verified Debian build installs none of them).

An installed Terreate is checked by `cmake/TerreateConfig.cmake.in`: it runs `find_package(Vulkan)`,
`find_package(VulkanMemoryAllocator CONFIG)`, `find_package(glfw3 3.4 CONFIG)` and (only for
`AdapterAssetDraco`) `find_package(draco CONFIG)`, (only for `AdapterGraphicsSpirvReflect`) `find_package(SPIRV-Tools CONFIG)` and (only for `AdapterAssetMeshopt`)
`find_package(meshoptimizer CONFIG)` for the components requested, a file search for shaderc (only for `AdapterGraphicsShaderc`), a file search for FreeType (only for `AdapterAssetFreetype`), a file search for HarfBuzz (only for `AdapterAssetHarfbuzz`), a file search for ICU (only for `AdapterAssetIcu`), and nothing for `AdapterAssetBasisu` (its transcoder is compiled into the Adapter),
and compiles a small probe against the `Vulkan::Vulkan` include directories to check that they hold Vulkan-Hpp
complete and new enough for Terreate's public headers. It does not read `TERREATE_VULKAN_HEADERS_INCLUDE_DIR`
or `VULKAN_HEADERS_INCLUDE`: a consumer needs a Vulkan package that provides such headers (see the note about
`VULKAN_SDK` and `Vulkan_INCLUDE_DIR` below).

## Quick path on Debian 13

```sh
# Packages (root). Everything except cgltf, the Vulkan-Hpp headers, Draco, meshoptimizer and Basis Universal comes from
# Debian (Debian's libdraco-dev is 1.5.6; the Draco Adapter needs 1.5.8 or newer, so do not install it;
# Debian 13's meshoptimizer package is 0.22, which cannot decode vertex format version 1, so do not install it).
apt-get install --no-install-recommends \
  build-essential cmake ninja-build pkg-config git ca-certificates curl \
  libglfw3-dev libvulkan-dev libvulkan-memory-allocator-dev libstb-dev spirv-tools libwayland-dev wayland-protocols \
  mesa-vulkan-drivers vulkan-validationlayers vulkan-tools xvfb xauth

# cgltf, Vulkan-Headers 1.4.350, Draco 1.5.9, meshoptimizer 1.2, the Basis Universal 2.50 and SPIRV-Reflect source trees: explicit
# download, pinned commit, SHA-256 checked before use (Draco and meshoptimizer are built from the verified source
# into $HOME/terreate-deps/draco-1.5.9 and $HOME/terreate-deps/meshoptimizer-1.2; they need cmake and g++; Basis
# Universal is only unpacked, the Adapter compiles it).
tools/fetch-deps.sh "$HOME/terreate-deps"
# It prints the exact lines to use, for example:
#   export CGLTF_INCLUDE="$HOME/terreate-deps/cgltf-85cd62382dfea638278962690cf515023f33ed00"
#   export VULKAN_HEADERS_INCLUDE="$HOME/terreate-deps/Vulkan-Headers-8864cdc896bbc2a9b6eb36b3218fc9ef57908d77/include"
#   export DRACO_DIR="$HOME/terreate-deps/draco-1.5.9/share/cmake/draco"
#   export MESHOPT_DIR="$HOME/terreate-deps/meshoptimizer-1.2/lib64/cmake/meshoptimizer"   # lib or lib64
#   export BASISU_DIR="$HOME/terreate-deps/basis_universal-9bebe16726b3a61c8c213eeee3b7cffb462ef34e"
#   (or the -D spellings below)
```

## Configure, build, test

The `default` preset sets GCC/g++, Ninja, Debug, the build directory `.build/default`, and
`TERREATE_BUILD_DOCS=ON`. It contains nothing Nix-specific, so outside Nix it works with documentation turned
off on the command line (a `-D` on the command line overrides the preset). The explicit form below is the one
that was verified:

```sh
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ \
  -DTERREATE_BUILD_DOCS=OFF \
  -DTERREATE_VULKAN_HEADERS_INCLUDE_DIR="$HOME/terreate-deps/Vulkan-Headers-8864cdc896bbc2a9b6eb36b3218fc9ef57908d77/include" \
  -DTERREATE_CGLTF_INCLUDE_DIR="$HOME/terreate-deps/cgltf-85cd62382dfea638278962690cf515023f33ed00" \
  -DTERREATE_DRACO_DIR="$HOME/terreate-deps/draco-1.5.9/share/cmake/draco" \
  -DTERREATE_MESHOPT_DIR="$HOME/terreate-deps/meshoptimizer-1.2/lib64/cmake/meshoptimizer" \
  -DTERREATE_BASISU_DIR="$HOME/terreate-deps/basis_universal-9bebe16726b3a61c8c213eeee3b7cffb462ef34e"
cmake --build build -j "$(nproc)"
export VULKAN_SDK="$HOME/terreate-deps/Vulkan-Headers-8864cdc896bbc2a9b6eb36b3218fc9ef57908d77"   # for cmake.package_smoke, see the notes
ctest --test-dir build --output-on-failure -j "$(nproc)"      # with a display: xvfb-run -a ctest ...
```

The same with the preset: `cmake --preset default -DTERREATE_BUILD_DOCS=OFF -D...` then
`cmake --build --preset default` and `ctest --preset default`.

Notes:

- Graphics fails closed at configure time without an explicit Vulkan-Hpp directory (the cache variable above or
  `VULKAN_HEADERS_INCLUDE`), and again if the directory does not hold complete Vulkan-Hpp headers new enough for
  Terreate. A Core-only, Asset-only or Graphics-off configure needs neither.
- stb needs no variable when `libstb-dev` is installed. The cgltf, stb and Draco Adapters turn themselves off by
  default when their dependency is not found; asking for one explicitly without it is a configure error. Draco is
  different: Debian's `libdraco-dev` (1.5.6) is **too old** (the Adapter needs 1.5.8 or newer; older versions let
  about 190 hostile bytes make Draco allocate up to 256 MiB and loop for seconds), so it turns the Adapter off by
  default and an explicit `ON` fails with an error that names the found version, the minimum and the reason. Run
  `tools/fetch-deps.sh <dir> draco` and give the printed prefix: `-DTERREATE_DRACO_DIR=<dir>/draco-1.5.9/share/cmake/draco`
  (the exact line is printed; the directory is `lib/cmake/draco` or `share/cmake/draco` depending on the install),
  or `export DRACO_DIR=...`, or through `CMAKE_PREFIX_PATH`. The first source that is set decides, so a wrong
  `TERREATE_DRACO_DIR` is an error, never a fall-through to the system's old Draco.
- meshoptimizer works like Draco: the Adapter turns itself off by default when it is not found or older than **1.2**
  (the version tested and pinned; older ones are not supported), and an explicit `ON` fails with an error that names
  the variable, or the found version and the minimum. Debian 13's 0.22 is below the minimum (and cannot decode vertex
  streams of format version 1, the default of current encoders); run `tools/fetch-deps.sh <dir> meshoptimizer` and give the printed prefix
  (`-DTERREATE_MESHOPT_DIR=<dir>/meshoptimizer-1.2/lib64/cmake/meshoptimizer` or `lib/cmake/...`, the exact line is
  printed), or `export MESHOPT_DIR=...`. The tests also use meshoptimizer's encoder, so the library must be the one the
  tests link.
- Basis Universal is different: it is a **source tree**, compiled into the Adapter, so there is no package to find, no search, and
  the installed package needs nothing from it. The Adapter turns itself off by default when no tree is given or the tree is
  older than **2.50**, and an explicit `ON` fails with an error that names the variable, or the found version and the minimum.
  Debian packages no Basis Universal; run `tools/fetch-deps.sh <dir> basisu` and give the printed directory
  (`-DTERREATE_BASISU_DIR=<dir>/basis_universal-<commit>`, or `export BASISU_DIR=...`). The tests do not build the `basisu`
  command line tool; it was used once to make the fixtures (`tests/tools/make_basisu_fixtures.sh`).
- SPIRV-Reflect (the backend of `AdapterGraphicsSpirvReflect`) is a **source tree** like Basis Universal: compiled into the Adapter,
  no package, no search, nothing needed by the installed package. Run `tools/fetch-deps.sh <dir> spirv-reflect` and give the
  printed directory (`-DTERREATE_SPIRV_REFLECT_DIR=<dir>/SPIRV-Reflect-<commit>`, or `export SPIRV_REFLECT_DIR=...`). The
  same Adapter also links the **SPIRV-Tools validator** (every module is validated before SPIRV-Reflect, which assumes
  valid input, sees it): Debian's `spirv-tools` (2025.1~rc1 in trixie; the headers, the static libraries and
  `SPIRV-ToolsConfig.cmake` are in that one package, there is no `libspirv-tools-dev`) is what the Debian image installs, and
  the Adapter is off by default without a usable one. Verified with `tools/verify-non-nix.sh` on Debian 13: the Adapter and its
  tests are built and pass. If your distribution does not provide it, build SPIRV-Tools yourself and give
  `-DTERREATE_SPIRV_TOOLS_DIR=<prefix>/lib/cmake/SPIRV-Tools`.
- shaderc (the backend of `AdapterGraphicsShaderc`, #521) is a **compiled shared library found by files**, not by a package: it
  publishes no CMake config. On Debian 13 `apt install libshaderc-dev` is all there is (the Dockerfile installs it); the build finds
  `/usr/include/shaderc/shaderc.hpp` and `/usr/lib/x86_64-linux-gnu/libshaderc.so` by itself and the Adapter is on by default. Elsewhere
  give the root of an installation: `-DTERREATE_SHADERC_DIR=<prefix>` or `export SHADERC_DIR=<prefix>` (the Nix shell sets it to a tree that
  joins the `dev` and `lib` outputs of `shaderc`). The version check is an API proxy (shaderc has no usable version number): the
  headers must declare the Vulkan 1.4 environment and the other names the Adapter uses; 2025.2 and 2026.1 are the tested releases.
  `tools/verify-non-nix.sh` fails when the Adapter is not enabled in the image, instead of silently running without its tests.
- FreeType (the backend of `AdapterAssetFreetype`, #527) is a **compiled shared library found by files**, like shaderc: the build does not
  need its CMake package. On Debian 13 `apt install libfreetype-dev` is all there is (the Dockerfile installs it); the build finds
  `/usr/include/freetype2/freetype/freetype.h` and `/usr/lib/x86_64-linux-gnu/libfreetype.so` by itself and the Adapter is on by default.
  The static `libfreetype.a` in the same package is not accepted. Elsewhere give the root of an installation:
  `-DTERREATE_FREETYPE_DIR=<prefix>` or `export FREETYPE_DIR=<prefix>` (the Nix shell sets it to a tree that joins the `dev` and `lib`
  outputs of `freetype`). The version check reads the release from the header macros and needs 2.13.3 or newer; 2.13.3 and 2.14.3 are
  the tested releases. `tools/verify-non-nix.sh` fails when the Adapter is not enabled in the image, instead of silently running
  without its tests.
- HarfBuzz (the backend of `AdapterAssetHarfbuzz`, #301 part 5) is a **compiled shared library found by files**, like FreeType. It needs **13.2.1 or
  newer**, the only release tested; Debian 13's `libharfbuzz-dev` is 10.2.0, so the Dockerfile does not install it and the Adapter is **not built**
  in the image (its option is off by default when no sufficient HarfBuzz is found, and `tools/non-nix/build-and-test.sh` reports that instead of
  failing). To build it, give the root of a newer installation: `-DTERREATE_HARFBUZZ_DIR=<prefix>` or `export HARFBUZZ_DIR=<prefix>` (the Nix
  shell sets it to a tree that joins the `dev` and `lib` outputs of `harfbuzz`). The static `libharfbuzz.a` is not accepted.
- ICU (the backend of `AdapterAssetIcu`, #561) is found exactly like HarfBuzz: a **compiled shared library found by files** (`libicuuc` and the headers
  below `include/unicode`). It needs **78.3 or newer**, the only release tested (Unicode 17.0); Debian 13's `libicu-dev` is 76.1, **below the minimum and
  not run**, so the Dockerfile does not install it and the Adapter is **not built** in the image (its option is off by default when no sufficient ICU
  is found, and `tools/non-nix/build-and-test.sh` reports that instead of failing). To build it, give the root of a newer installation:
  `-DTERREATE_ICU_DIR=<prefix>` or `export ICU_DIR=<prefix>` (the Nix shell sets it to a tree that joins the `dev` and `lib` outputs of `icu`). The
  static `libicuuc.a` is not accepted. The program also needs `libicudata` at run time (32 MB in nixpkgs).
- If a directory is also the compiler's own system include directory (`/usr/include` for Vulkan-Hpp on a
  distribution whose headers are new enough), pass it the same way: `-DTERREATE_VULKAN_HEADERS_INCLUDE_DIR=/usr/include`.
- Package and matrix tests (`cmake.package_smoke`, `cmake.component_matrix`) start their own configures; they
  receive the Vulkan-Hpp, stb, cgltf, Draco, meshoptimizer and Basis Universal directories from the parent configure, so the cache
  variables are enough for those six; the package test hands the Draco and meshoptimizer directories to its
  consumers as `draco_DIR` and `meshoptimizer_DIR`. (Your own
  consumer of the installed package finds Draco through `CMAKE_PREFIX_PATH`, `draco_DIR` or the system, like GLFW.)
- **Without HarfBuzz and ICU** (Debian 13: the Adapters are not built, see above) the two tests still run and check everything else.
  The parent configure passes the values of `TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ` and `TERREATE_BUILD_ADAPTER_ASSET_ICU` to both
  tests, and the two Adapters are handled independently. For an Adapter that is OFF, `cmake.component_matrix` skips only the cases
  that configure and build it against the real library (the cases with fake libraries and missing directories still run), and
  `cmake.package_smoke` installs its packages without the Adapter and skips only the checks that need it (its headers, the
  package files, the consumers and the target list, and the diagnostics with fake old or static libraries); it also checks that
  requesting the missing Adapter from the install gives the "disabled in this installation" error. Each skipped Adapter prints a line
  such as `component_matrix: AdapterAssetHarfbuzz=SKIP (no HarfBuzz >= 13.2.1: TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ is OFF)`
  (visible with `ctest -V`). Nothing is skipped silently: if `HARFBUZZ_DIR` or `TERREATE_HARFBUZZ_DIR` (`ICU_DIR` or
  `TERREATE_ICU_DIR` for ICU) names a library but the Adapter is OFF, the test **fails**. In the Nix shell, which sets both
  variables, and in CI the Adapters are therefore always checked.
- An **installed** Terreate, and the external consumer that `cmake.package_smoke` builds, find Vulkan through
  `find_package(Vulkan)`, not through the Terreate variable. If the Vulkan headers that `FindVulkan` sees first
  (usually `/usr/include`) are older than 1.4.321, as on Debian 13, point it at the newer ones: for the test run
  `export VULKAN_SDK=<fetch dir>/Vulkan-Headers-<rev>` (FindVulkan looks in `$VULKAN_SDK/include` before the
  system directories), and for your own consumer project `-DVulkan_INCLUDE_DIR=<dir>/include`. The verification
  script exports `VULKAN_SDK` for this reason; without it `cmake.package_smoke` fails on Debian 13.

## Tests without a GPU, a driver, or a display

Install Mesa's lavapipe (`mesa-vulkan-drivers`): it is a conformant Vulkan device that runs on the CPU, and it
is what the Nix shell uses too. Install the Khronos validation layer (`vulkan-validationlayers`): the tests that
count validation messages need it. `vulkaninfo --summary` shows the device the loader will use.

Each test reports one of these words; the full rules are in the [test matrix](graphics-test-matrix.md).

| Word | Meaning here | CTest shows it as |
| --- | --- | --- |
| PASS | the test ran and its checks held | Passed |
| SKIP | the environment lacks something optional, for example a display or a device capability (the test prints which) | Skipped, never counted as passed |
| BLOCKED | a prerequisite the test needs is missing, for example no usable device, or no validation layer where the test requires one | Failed |
| FAIL | a check did not hold | Failed |

Without a display the window tests (`platform.native_*`, `integration.native_platform_graphics`,
`integration.two_window_swapchain`, `example.triangle`) report SKIP. To run them, start a virtual X server:
`xvfb-run -a ctest ...`. The verification script does this by default (`--no-xvfb` turns it off).

## Helper scripts

| Script | What it does |
| --- | --- |
| `tools/fetch-deps.sh <dir> [cgltf] [vulkan-headers] [draco] [meshoptimizer] [basisu]` | POSIX sh. The only place that uses the network, and only when you run it. Downloads the pinned archives (cgltf at the flake.lock revision; Vulkan-Headers v1.4.350; Draco 1.5.9, which it also builds and installs as a static decoder library into `<dir>/draco-1.5.9` with CMake; meshoptimizer 1.2, built and installed as a static library into `<dir>/meshoptimizer-1.2`) from GitHub, checks their SHA-256 against the value in the script, and only then unpacks them below `<dir>`. A mismatch unpacks nothing and exits non-zero. It prints the `export` and `-D` lines to use. It writes nothing outside `<dir>` and runs again without downloading what is already there. To move a pin, change the revision and the SHA-256 in the script |
| `tools/verify-non-nix.sh [--no-xvfb] [--build-type T] [--ccache-dir D] [--tmpfs-size S] [--log F]` | Builds the Debian 13 image, copies the working tree into a container, configures, builds, runs CTest as a non-root user and prints a summary: passed, skipped, failed and BLOCKED counts, and each skipped test with the reason it prints. Uses `docker` (or `podman`) and honours an already set `DOCKER_HOST`; if no container tool is usable it says so and exits with status 2 without building. `--tmpfs-size 12g` keeps the build tree in memory on a host with little disk |
| `tools/non-nix/Dockerfile` | The image: Debian 13, the apt packages above, a non-root `builder` user, and `tools/fetch-deps.sh` for the rest. No Nix |
| `tools/non-nix/build-and-test.sh` | Runs inside the container: prints versions, configures, builds, runs CTest and prints the summary. It is what the verification section below records |

## Verified on

Debian 13 (trixie) container, no Nix, rootless Docker, build user uid 1000. Run with
`DOCKER_HOST=unix:///run/user/1000/docker.sock tools/verify-non-nix.sh --tmpfs-size 12g`.

Date: 2026-11-28 (first run, `origin/main` at `8ca8a99` plus the change set that introduced this page) and
2026-11-29 (rerun with the Draco Adapter of #475, branch `feat/draco-adapter`, same command; the last rerun, with Draco 1.5.9 built by `tools/fetch-deps.sh` instead of Debian's 1.5.6, is the one recorded below).

| Component | Version found |
| --- | --- |
| GCC/g++ | 14.2.0 (Debian 14.2.0-19) |
| CMake / Ninja | 3.31.6 / 1.12.1 |
| GLFW | 3.4 (`libglfw3-dev` 3.4-3) |
| Vulkan loader and distribution headers | `libvulkan-dev` 1.4.309.0-1 (headers too old for Terreate, not used for Vulkan-Hpp) |
| Vulkan-Hpp headers used | Vulkan-Headers v1.4.350, `VK_HEADER_VERSION 350`, from `tools/fetch-deps.sh` |
| VulkanMemoryAllocator | 3.2.1 (`libvulkan-memory-allocator-dev` 3.2.1+dfsg-1) |
| stb | `libstb-dev` 0.0~git20241109.5c20573+ds-1, found by the search |
| cgltf | revision `85cd623`, from `tools/fetch-deps.sh` |
| Draco | 1.5.9 built from the pinned source archive by `tools/fetch-deps.sh` (static library `draco::draco`, `/opt/deps/draco-1.5.9/share/cmake/draco`, given as `-DTERREATE_DRACO_DIR`); Debian's `libdraco-dev` 1.5.6 is not installed in the image because the Adapter requires 1.5.8 or newer |
| Vulkan device and layer | Mesa lavapipe 25.0.7 (LLVM 19.1.7, Vulkan 1.4.305), `vulkan-validationlayers` 1.4.309.0-1 |
| Display | Xvfb through `xvfb-run` (1280x1024x24) |

Configuration: Debug, `-DTERREATE_BUILD_DOCS=OFF`, `-DTERREATE_VULKAN_HEADERS_INCLUDE_DIR` and
`-DTERREATE_CGLTF_INCLUDE_DIR` and `-DTERREATE_DRACO_DIR` as in the commands above, `VULKAN_SDK` exported for the package test. Result of
the rerun with Draco 1.5.9: configure and build succeeded (216 build steps); CTest ran 100 tests: **98 passed, 2
skipped, 0 failed, 0 BLOCKED**, including `adapter.asset_draco`, `adapter.asset_gltf_cgltf_draco`,
`cmake.component_matrix` and `cmake.package_smoke` (with the cases that refuse a Draco older than 1.5.8). A first
rerun with this change failed `cmake.package_smoke` only because its fake old-Draco package defined just
`draco::draco_static` while the container's Draco provides `draco::draco`; the fake now defines both. The first run (before the Draco
Adapter) had 203 build steps and 95 tests, 93 passed, 2 skipped. The run includes the window
tests (`platform.native_*`, `integration.native_platform_graphics`, `integration.two_window_swapchain`,
`example.triangle`), which passed under Xvfb, and `cmake.component_matrix` and `cmake.package_smoke`. The two
skips, with the reason each test prints:

- `graphics.retirement.multiqueue`: `true-multi-queue=SKIP (no valid distinct native queues)`. Lavapipe has one queue.
- `graphics.swapchain_retirement`: `retirement=SKIP reason=VK_KHR_surface_maintenance1 unavailable`. Lavapipe 25.0 lacks it.

What this does not show: behaviour with a real GPU or compositor, other distributions, other compiler versions,
the documentation build, format and lint. Because the validation layer (1.4.309) is older than the headers
(1.4.350) it may not know the newest structures; the tests did not report any validation message.

Problems that this run found and that are fixed in the same change: Debian's Vulkan headers are too old
(hence the Vulkan-Headers download); the header probe broke for a Vulkan-Hpp directory that is a system include
directory; two CMake-driven tests needed the Nix environment variables; one test script mistook the source
path `/work/src` for a private `src` directory; and one test compared uninitialised padding bytes of a
readback buffer.
