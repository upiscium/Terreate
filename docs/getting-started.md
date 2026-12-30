# Getting started

This page tells you what to read and do first. It takes you from an empty directory to a program that
brings Vulkan up through Terreate, then points to the next step for each thing you might want to do.

## What Terreate is (and is not)

Terreate is a C++23 library over Vulkan (through Vulkan-Hpp). It is **not** an engine: your program
keeps `main()`, the frame loop, the frame scheduling and the lifetime of every resource. Three habits
run through the whole API, and knowing them makes every page easier to read:

- **Request, plan, effective.** You describe what you want (a *request*); the library checks it
  against what the machine offers and returns a *plan*; you create from the plan and can read back the
  *effective* state. Nothing is silently changed or chosen for you ([details](architecture/configuration-resolution.md)).
- **Owners are move-only values.** An `Instance`, `Device`, `Buffer` and so on is destroyed when its value
  goes out of scope. A borrowed handle is a separate, non-owning view.
- **You wait, explicitly.** Destroying a C++ object never waits for the GPU. You prove the GPU is done
  (a fence, a timeline value, a retirement queue) before something it uses is destroyed
  ([completion](architecture/gpu_completion.md), [retirement](architecture/gpu_retirement.md)).

Errors are values: functions return `terreate::Result<T>` instead of throwing ([errors](architecture/error-result.md)).

## What you need

| You need | Notes |
| --- | --- |
| Linux, GCC/g++ (C++23), CMake 3.28+, Ninja | Other platforms and compilers are not verified for 0.3 |
| The Vulkan loader and headers (Vulkan-Hpp from Vulkan-Headers 1.4.321 or newer), a Vulkan 1.3 driver | A software driver (Mesa lavapipe) is enough to run the headless example |
| GLFW 3.4+ | Only for the Platform component and the windowed examples |
| VulkanMemoryAllocator | For Graphics |

With [Nix](https://nixos.org/), Terreate's flake brings all of this but the driver (way A below; the
repository's pinned development shell, `nix develop`, has it as well). Without Nix, see
[building without Nix](development/non-nix-build.md): every dependency
with its minimum version and where to get it (Debian 13 package names, and a helper script for the two
that Debian lacks), and what is promised there.

## 1. Get the library

There are three ways to use Terreate from your own CMake project:

| Way | Clone and install Terreate? | Use it for |
| --- | --- | --- |
| [A. A Nix flake input](#a-a-nix-flake-input) | No | a project built with Nix |
| [B. CMake FetchContent](#b-cmake-fetchcontent) | No | a project whose dependencies are installed (any distribution) |
| [C. Clone, build and install a release](#c-clone-build-and-install-a-release) | Yes | a released version (`v0.3.x`), and working on Terreate itself |

**A and B are not in a release yet.** The flake packages and the FetchContent support are on `main` and
come with the next release; `v0.3.0` and `v0.3.1` have neither. Until that release, A and B
follow `main`, which can be ahead of the documentation of a release: pin the commit you tested
(`flake.lock` does it for A, a commit hash in `GIT_TAG` for B). To build against a release, use C.

Each way builds the same program, `examples/getting_started/main.cpp`, which
[section 2](#2-your-first-program-bring-vulkan-up-headless) explains. For A and B, save it as `main.cpp` in
an empty project directory (from [the repository](https://github.com/upiscium/Terreate/blob/main/examples/getting_started/main.cpp));
C copies it from the clone.

`find_package(Terreate ...)` (A and C) takes the components you link. The list is `Core`, `Asset`, `Geometry`,
`Rendering`, `Ui`, `Graphics`, `Platform`, `IntegrationPlatformGraphics`, `IntegrationAssetGraphics`,
`IntegrationAssetRendering`, `IntegrationAssetUi`, `IntegrationPlatformUi`,
`IntegrationRenderingGraphics`, `AdapterAssetImageStb`, `AdapterAssetGltfCgltf`, `AdapterAssetDraco`,
`AdapterAssetMeshopt`, `AdapterAssetBasisu`, `AdapterAssetFreetype`, `AdapterAssetHarfbuzz`,
`AdapterAssetIcu`, `AdapterGraphicsShaderc` and `AdapterGraphicsSpirvReflect`, and each one is linked as
`Terreate::<Component>` (with B as well). An Adapter is in the package only if the library was built with it, and several
(Draco, meshoptimizer, SPIRV-Tools, shaderc, FreeType, HarfBuzz, ICU) look for their backend library again when your
project is configured, so it must be installed there too; Platform needs GLFW the same way
([building without Nix](development/non-nix-build.md) lists them). The package is compatible within the same `MAJOR.MINOR` version
(`0.3.x`). Pick only the components you use: a program that links
`Terreate::Core` does not receive the Vulkan dependency.

### A. A Nix flake input

Your project's flake takes Terreate as an input and puts its package in the development shell:
`find_package(Terreate)` finds the installed package in the Nix store, and the shell has what it needs again
(Vulkan, VulkanMemoryAllocator, GLFW, and the backends of the Adapters in the package). It needs Nix with the
`nix-command` and `flakes` features enabled and, for the `.envrc`, [direnv](https://direnv.net/) 2.30 or newer
(or nix-direnv) with its hook in your shell.

Save these files in the project directory, next to `main.cpp`:

```nix
# flake.nix
{
  description = "My application on Terreate";

  # main until the next release (see the note above); flake.lock pins the commit.
  inputs.terreate.url = "github:upiscium/Terreate";

  outputs = { terreate, ... }:
    let
      # The nixpkgs Terreate is built with, so the shell has the same compiler and libraries.
      nixpkgs = terreate.inputs.nixpkgs;
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forEachSystem = f: nixpkgs.lib.genAttrs systems
        (system: f nixpkgs.legacyPackages.${system} terreate.packages.${system});
    in {
      devShells = forEachSystem (pkgs: terreatePackages: {
        default = pkgs.mkShell {
          nativeBuildInputs = [ pkgs.cmake pkgs.ninja ];   # add your own tools here
          buildInputs = [ terreatePackages.default ];      # or terreatePackages.full
        };
      });
    };
}
```

```cmake
# CMakeLists.txt
cmake_minimum_required(VERSION 3.28)
project(app CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)   # no C++ modules; keeps compile_commands.json readable by clangd

find_package(Terreate 0.3 REQUIRED COMPONENTS Graphics)
add_executable(app main.cpp)
target_link_libraries(app PRIVATE Terreate::Graphics)
```

```sh
# .envrc
use flake
```

Then, in the project directory:

```sh
git init && git add flake.nix .envrc CMakeLists.txt main.cpp   # a flake sees only files known to git
direnv allow                                                    # or, without direnv: nix develop
git add flake.lock                                              # written by the first evaluation; commit it
cmake -S . -B build -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build
./build/app
```

The first time, Nix fetches Terreate and builds it (a few minutes). The program prints
`example.getting_started: bootstrap=PASS` and the name of the device it chose. The Vulkan driver is not part
of the package: on NixOS the system's driver (`hardware.graphics.enable`) is used. To use Mesa's software
driver (lavapipe) instead, point the loader at it in the shell (in `mkShell`):

```nix
          shellHook = ''
            export VK_DRIVER_FILES=${pkgs.mesa}/share/vulkan/icd.d/lvp_icd.${pkgs.stdenv.hostPlatform.uname.processor}.json
          '';
```

Terreate's flake has two packages. Both hold every Module and Integration; they differ in the Adapters:

| Package | Adapters | What it adds to your project |
| --- | --- | --- |
| `default` | stb_image, cgltf, Basis Universal: their backend is compiled into the Adapter | Vulkan (headers and loader), VulkanMemoryAllocator, GLFW |
| `full` | all of them: also Draco, meshoptimizer, SPIR-V reflection, shaderc, FreeType, HarfBuzz and ICU | also those backends, which your project's configure and link need again (shaderc, FreeType, HarfBuzz and ICU are shared libraries your program loads), and a Draco 1.5.9 that Nix builds from source (nixpkgs has an older one) |

Asking `find_package` for an Adapter that the package was built without fails with a message that names it;
use `full` then. A project uses one of the two: each is a complete Terreate package, and they cannot be
combined.

To update, run `nix flake update terreate` (with Nix older than 2.19: `nix flake lock --update-input terreate`),
build your project from scratch (`rm -rf build`), so that nothing compiled against the old headers is kept,
and commit `flake.lock`. For completion, set up `compile_commands.json` as described in
[C](#c-clone-build-and-install-a-release).

### B. CMake FetchContent

CMake fetches the Terreate source when your project is configured and builds the components you link as part
of your project. The [dependencies](#what-you-need) must be installed where your project is configured. The
Vulkan-Hpp headers come from your project's Vulkan package (`find_package(Vulkan)`), unless the environment
variable `VULKAN_HEADERS_INCLUDE` or the cache variable `TERREATE_VULKAN_HEADERS_INCLUDE_DIR` names a
directory.

```cmake
# CMakeLists.txt
cmake_minimum_required(VERSION 3.28)
project(app CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)   # no C++ modules; keeps compile_commands.json readable by clangd

include(FetchContent)
FetchContent_Declare(terreate
  GIT_REPOSITORY https://github.com/upiscium/Terreate.git
  GIT_TAG        <commit>     # a full commit hash of main until the next release (see the note above)
  EXCLUDE_FROM_ALL)           # build only the Terreate targets you link
FetchContent_MakeAvailable(terreate)

add_executable(app main.cpp)
target_link_libraries(app PRIVATE Terreate::Graphics)
```

```sh
cmake -S . -B build -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build
./build/app
```

As a subproject, Terreate builds no tests, no examples and no documentation, and it does not impose its own
compiler check (GCC is still the only verified compiler). The targets have the same `Terreate::<Component>`
names as in the installed package, and the `TERREATE_BUILD_*` options select the components: set them before
`FetchContent_MakeAvailable`, for example `set(TERREATE_BUILD_ADAPTER_ASSET_ICU OFF CACHE BOOL "")`. An
Adapter is on when its backend is found, and the configure output names the backend it found (for example
`-- ICU: ...`); with `EXCLUDE_FROM_ALL` an Adapter you do not link is not compiled.

Platform's Wayland IME support (`TERREATE_PLATFORM_WAYLAND_TEXT_INPUT`, `AUTO` by default) needs
`wayland-scanner`, the `wayland-client` headers and wayland-protocols (through `pkg-config`) when your project
is configured. Without them it is off, and the configure output says what was not found in one line
(`-- Terreate Platform: Wayland IME committed text is off; not found: ...`): text typed directly still
arrives, text committed by an IME does not. Set it to `ON` to make a missing piece a configure error.

To update, change `GIT_TAG` and build your project from scratch (`rm -rf build`).

### C. Clone, build and install a release

This is the way for a released version, and for working on Terreate itself. Clone a release, not the
development branch: `main` can be ahead of the documentation you read and of the installed package your
project expects. Use the same release as the [flake](#recommended-a-flake-and-direnv-for-your-project)
below:

```sh
git clone --branch v0.3.1 https://github.com/upiscium/Terreate.git
cd Terreate
nix develop                                   # or: have the dependencies installed
just project::configure
just project::build
```

To use it from your own project, install it to a prefix (still in the `Terreate` directory):

```sh
cmake --install .build/default --prefix "$HOME/terreate-install"
```

Then make a project next to it. This one builds the program of the next section, so you can copy it
as it is:

```sh
mkdir -p ../app && cd ../app
cp ../Terreate/examples/getting_started/main.cpp .
cat > CMakeLists.txt <<'EOF'
cmake_minimum_required(VERSION 3.28)
project(app CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)   # no C++ modules; keeps compile_commands.json readable by clangd

find_package(Terreate 0.3 REQUIRED COMPONENTS Graphics)
add_executable(app main.cpp)
target_link_libraries(app PRIVATE Terreate::Graphics)
EOF
```

Configure, build and run it, in the same shell as the library build (the `nix develop` shell, or the
one where you installed the dependencies), so that it finds the same compiler, Vulkan and
VulkanMemoryAllocator:

```sh
cmake -S . -B build -G Ninja \
  -DCMAKE_PREFIX_PATH="$HOME/terreate-install" \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build
./build/app
```

It prints `example.getting_started: bootstrap=PASS` and the name of the device it chose (the next
section explains the program and the other outcomes). `CMAKE_PREFIX_PATH` tells `find_package` where the
installed package is; `CMAKE_EXPORT_COMPILE_COMMANDS` writes `build/compile_commands.json`, which an
editor using clangd reads for completion (link or copy it to the project root, or point clangd at `build`).
The commands in it are GCC's; if clangd cannot find the standard library headers (common under Nix), start
it with `--query-driver` naming that compiler, for example `--query-driver="$(command -v g++)"`.

#### Recommended: a flake and direnv for your project

With Nix, give your project a `flake.nix` and an `.envrc` instead of entering Terreate's shell by hand.
The flake below reuses Terreate's own development shell at the release you pin, so your project gets the
same compiler, Vulkan, GLFW, VulkanMemoryAllocator and Adapter backends as the library, and
[direnv](https://direnv.net/) enters it whenever you `cd` into the project. A release up to `v0.3.1` has no
Nix package (that is [A](#a-a-nix-flake-input), from the next release), so you still build and install it as above,
from the release you pin here (the `--branch` of the clone), so that the library and the shell match.

It needs Nix with the `nix-command` and `flakes` features enabled (as `nix develop` above does), and
direnv 2.30 or newer (or nix-direnv) with its hook in your shell.

Save these two files in your project directory (`app`, next to `CMakeLists.txt` and `main.cpp`):

```nix
# flake.nix
{
  description = "My application on Terreate";

  # Pin Terreate to the release you build against.
  inputs.terreate.url = "github:upiscium/Terreate/v0.3.1";

  outputs = { terreate, ... }: {
    # Terreate's development shell, for every system it supports.
    devShells = builtins.mapAttrs (system: shells: {
      default = shells.default.overrideAttrs (old: {
        # Add your own tools here.
        nativeBuildInputs = old.nativeBuildInputs ++ [ ];
      });
    }) terreate.devShells;
  };
}
```

```sh
# .envrc
use flake
```

Then, in the project directory:

```sh
git init && git add flake.nix .envrc CMakeLists.txt main.cpp   # a flake sees only files known to git
direnv allow                                                    # or, without direnv: nix develop
git add flake.lock                                              # written by the first evaluation; commit it
```

The first time, Nix fetches Terreate and its dependencies. From then on, build in this shell with the
configure, build and run commands above (run them again if you built before).

For completion, set up `compile_commands.json` as described above. The shell does not contain clangd:
install it yourself, and start your editor from the project directory in the direnv environment (or use
your editor's direnv integration), so that clangd sees the same compiler and headers.

#### Updating to a newer release

Before a **minor** update (for example `0.3` to `0.4`), read the release's "Breaking changes" in the
[changelog](https://github.com/upiscium/Terreate/blob/main/CHANGELOG.md): before 1.0 a minor version may
change the public API, and the installed package is compatible only within one `MAJOR.MINOR`. A patch
update (`0.3.0` to `0.3.1`) only fixes bugs ([release policy](development/release.md)).

In the `Terreate` directory, check out the new release (`vX.Y.Z` below), then build it from a fresh build
directory and install it into an empty prefix (the one of step 1), so that no cached setting, header or
library of the old release is left. Build in the new checkout's own shell: leave the old `nix develop`
shell and enter it again after the checkout.

```sh
git fetch --tags origin
git checkout vX.Y.Z
nix develop                                   # the new release's shell
rm -rf .build/default
just project::configure
just project::build
rm -rf "$HOME/terreate-install"
cmake --install .build/default --prefix "$HOME/terreate-install"
```

In your project:

1. With the flake, change the tag in `inputs.terreate.url` to `vX.Y.Z` and run `nix flake update terreate`
   (with Nix older than 2.19: `nix flake lock --update-input terreate`)
   (direnv loads the new shell on the next prompt; without direnv, enter `nix develop` again), so that your
   project gets the same dependencies as the library you just built. Commit `flake.nix` and `flake.lock`.
2. For a minor update, change the version in `find_package(Terreate X.Y ...)` and adapt your code to the
   breaking changes. An installed `0.4` package refuses `find_package(Terreate 0.3 ...)`.
3. Build your project from scratch, so that nothing compiled against the old headers is kept:

   ```sh
   rm -rf build
   cmake -S . -B build -G Ninja \
     -DCMAKE_PREFIX_PATH="$HOME/terreate-install" \
     -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
   cmake --build build
   ```

## 2. Your first program: bring Vulkan up, headless

The program below is `examples/getting_started/main.cpp`, included unchanged. It is compiled and run by the
CTest `example.getting_started`, and the installed-package smoke test builds the same file as an external
consumer, so this page cannot drift from code that works. Read the numbered comments in order: ask the
loader what exists, resolve a request, create from the plan, repeat for the physical device and the Device.

```{literalinclude} ../examples/getting_started/main.cpp
:language: cpp
:linenos:
```

Run it from the build directory (`terreate_example_getting_started`). It prints `bootstrap=PASS` and the
name of the device it chose. Without a Vulkan device it prints `bootstrap=BLOCKED` and fails, like the
other headless tests (the [test matrix](development/graphics-test-matrix.md) explains PASS, SKIP and BLOCKED).

## 3. Draw something

This section adds two programs to the project of section 2: one draws a triangle in a window, the
other changes it into a quad. Both are complete files in the repository,
[`examples/draw`](https://github.com/upiscium/Terreate/tree/main/examples/draw), and are included
here unchanged: the CTests `example.draw_triangle` and `example.draw_quad` build and run them, so
this page cannot drift from code that works.

### Add the files to your project

Copy three files from `examples/draw` into your project directory, next to `main.cpp`:

| File | What it is |
| --- | --- |
| `triangle.cpp` | the triangle program |
| `quad.cpp` | the same program, changed to draw a quad |
| `draw_spirv.hpp` | the compiled shaders of both programs (SPIR-V words in a C++ array; [the shaders](#the-shaders) below) |

Download them from [the repository](https://github.com/upiscium/Terreate/tree/main/examples/draw), in the
project directory:

```sh
for file in triangle.cpp quad.cpp draw_spirv.hpp; do
  curl -fsSLO "https://raw.githubusercontent.com/upiscium/Terreate/main/examples/draw/$file"
done
```

They are on `main` and newer than the releases `v0.3.0` and `v0.3.1`, so a clone of a release (C) does not
contain them. With A or B, build against a Terreate commit that has them as well
(`nix flake update terreate`, or a newer `GIT_TAG`), so that the programs and the library match.

A window needs the Platform component (GLFW) and the Platform-Graphics Integration, which connects a window
to Vulkan. `Terreate::IntegrationPlatformGraphics` brings Platform and Graphics with it, so each program
links only that. Your `CMakeLists.txt` for A and C becomes:

```cmake
# CMakeLists.txt
cmake_minimum_required(VERSION 3.28)
project(app CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)   # no C++ modules; keeps compile_commands.json readable by clangd

find_package(Terreate 0.3 REQUIRED COMPONENTS Graphics IntegrationPlatformGraphics)
add_executable(app main.cpp)
target_link_libraries(app PRIVATE Terreate::Graphics)

add_executable(triangle triangle.cpp)
target_link_libraries(triangle PRIVATE Terreate::IntegrationPlatformGraphics)
add_executable(quad quad.cpp)
target_link_libraries(quad PRIVATE Terreate::IntegrationPlatformGraphics)
```

For B, add the last four lines after `FetchContent_MakeAvailable(terreate)`. Nothing else changes: the
flake of A already brings GLFW, and for B and C GLFW is one of the [dependencies](#what-you-need).
Build and run, in the same shell as before:

```sh
cmake --build build
./build/triangle
```

A 640 x 480 window opens with a triangle on a dark background: red at the top, green at the bottom right,
blue at the bottom left, the colors blended in between. The program prints the name of the device it
chose, and runs until you close the window. Resize the window and the triangle follows it.

If the Vulkan validation layer is installed, the program turns it on and prints its warnings and errors as
`validation:` lines; a correct run prints none. The last line of the run says whether it was on
(`validation=on`). The flake of A does not bring the layer: add `pkgs.vulkan-validation-layers` to
`nativeBuildInputs` to have it (Debian: `vulkan-validationlayers`). Warnings of the Vulkan loader itself
(about a driver or a layer it skips, for example) are printed as `diagnostic:` lines. Without a window
system (no `DISPLAY` or `WAYLAND_DISPLAY`) the program stops with `error: create the Platform Runtime`.
`--frames N` presents N frames and exits, which is how the CTests run it.

### The triangle, part by part

Here is `triangle.cpp`, in the order you read it. The numbered comments in `run()` match the headings
below. Every step follows the [habits](#what-terreate-is-and-is-not) of section 2:
a request, resolved against what the machine offers, then created; every wait is a call you can see.

**The top of the file**: the headers, a sink for the diagnostics, the `Vertex` the shader reads, a helper that
creates a Buffer and copies bytes into it, and `Target`, which keeps the Swapchain together with one
semaphore per Swapchain image.

```{literalinclude} ../examples/draw/triangle.cpp
:language: cpp
:end-before: "int run("
:lineno-match:
```

**1. Window, Instance and Surface.** Platform opens the window (`createRuntime`, `createWindow`). GLFW
names the Instance extensions it needs to present, and they become required in the Instance request. The
validation layer and `VK_EXT_debug_utils` are optional: used when installed, with their messages sent to
the sink. `createWindowSurface` (the Platform-Graphics Integration) makes the Vulkan Surface of the window.

```{literalinclude} ../examples/draw/triangle.cpp
:language: cpp
:start-at: "int run("
:end-before: "// ---- 2."
:lineno-match:
```

**2. Physical device and Device.** `evaluateSurfaceCandidates` asks every physical device whether it can
present to this Surface, and with what. The program takes the first one that can and that has
the two Vulkan 1.3 features its recording uses (dynamic rendering and synchronization2); you can choose
by any rule you like. `applyPresentation` adds what presenting needs to the Device request: the swapchain
extension and a Queue named `"present"` that can both draw and present.

```{literalinclude} ../examples/draw/triangle.cpp
:language: cpp
:start-at: "// ---- 2."
:end-before: "// ---- 3."
:lineno-match:
```

**3. The vertices.** Three `Vertex` values go into a Buffer. `createFilledBuffer` (at the top of the
file) asks for host-visible memory (`BufferMemoryIntent::host_sequential_write`), maps it, copies the
bytes, flushes and unmaps. The GPU reads the data from there directly; no upload step is needed.

```{literalinclude} ../examples/draw/triangle.cpp
:language: cpp
:start-at: "// ---- 3."
:end-before: "// ---- 4."
:lineno-match:
```

**4. The pipeline.** The shader modules are made from the SPIR-V in `draw_spirv.hpp`. `vertexLayout`
describes how the vertex shader reads a `Vertex`: you state the location and the format of each member,
and the offsets and the stride come from the struct. The pipeline is made for one image format (the
Swapchain's), so `make_pipeline` is a lambda that the loop can call again if that format changes.

```{literalinclude} ../examples/draw/triangle.cpp
:language: cpp
:start-at: "// ---- 4."
:end-before: "// ---- 5."
:lineno-match:
```

**5. The Swapchain.** It is resolved from what the Surface supports (step 2) and the size of the window,
then created. `make_target` adds one "rendering done" semaphore per Swapchain image: the present of an
image waits for the semaphore of that image.

```{literalinclude} ../examples/draw/triangle.cpp
:language: cpp
:start-at: "// ---- 5."
:end-before: "// ---- 6."
:lineno-match:
```

**6. What one frame needs.** A command buffer, a semaphore that the acquire of an image signals, and a fence
that tells when the frame is done. The fence starts signaled, so the first frame does not wait. Then comes
the one native Vulkan call of the program: destroying an object never waits for the GPU, so `IdleOnExit`
waits for the Queue to be idle on every way out of `run()`, before the objects above are destroyed.

```{literalinclude} ../examples/draw/triangle.cpp
:language: cpp
:start-at: "// ---- 6."
:end-before: "// ---- 7."
:lineno-match:
```

**7. The frame loop.** It is yours, and each turn does the same steps in order:

1. Read the window's events: close, or a new framebuffer size.
2. After a resize, replace the Swapchain (`recreateSwapchain`). A minimized window has no size; the
   program then waits for events and tries again. The old Swapchain and its semaphores may be destroyed
   only when the GPU is done with them, so the program waits for the Queue to be idle first.
3. Wait for the fence of the previous frame, so its command buffer and semaphore can be used again.
4. Acquire an image. `out_of_date` means the Swapchain no longer fits the window: replace it first.
5. Record: a barrier that makes the image a color attachment, rendering that clears it, the pipeline, the
   vertex Buffer and the draw of 3 vertices, then a barrier that makes it presentable.
   `GraphicsBindingState` checks the draw against what is bound before the native call.
6. Submit: wait for the acquire, signal the image's semaphore and the frame's fence.
7. Present the image after its semaphore.

```{literalinclude} ../examples/draw/triangle.cpp
:language: cpp
:start-at: "// ---- 7."
:end-before: "} // namespace"
:lineno-match:
```

`main` reads `--frames N` and reports SKIP for a test run without a window system:

```{literalinclude} ../examples/draw/triangle.cpp
:language: cpp
:start-at: "int main("
:lineno-match:
```

### The shaders

The vertex shader passes the position on and hands the color to the fragment shader, which writes it;
the color is interpolated between the corners. Locations 0 and 1 are the ones `vertexLayout` names in step 4.

```{literalinclude} ../examples/draw/shaders/draw.vert
:language: glsl
```

```{literalinclude} ../examples/draw/shaders/draw.frag
:language: glsl
```

Vulkan takes shaders as SPIR-V, not GLSL. `draw_spirv.hpp` holds the SPIR-V of these two files, compiled
once and stored as `std::array<std::uint32_t, N>` values. That is why building the programs needs no
shader compiler, in any of the three ways: you only copy the header. Terreate's own shaders (the
Rendering-Graphics presets) are shipped the same way. Compiling GLSL at run time is possible too, with the
optional [shaderc Adapter](architecture/graphics_shaderc.md), but it adds a dependency these programs do
not need.

To change a shader, you need `glslangValidator` (glslang) and `spirv-val` (SPIRV-Tools):

| Way | How to get them |
| --- | --- |
| A | in your `flake.nix`: `nativeBuildInputs = [ pkgs.cmake pkgs.ninja pkgs.glslang pkgs.spirv-tools ];` |
| B, C | your distribution's packages (Debian: `glslang-tools` and `spirv-tools`); Terreate's `nix develop` shell has both |

Then copy `examples/draw/shaders` (the GLSL and the script `make_draw_spirv.sh`) into your project, next to
`draw_spirv.hpp`, edit the GLSL and run `shaders/make_draw_spirv.sh`. It compiles both files, checks them
with `spirv-val` and writes `draw_spirv.hpp` again. Rebuild, and the programs use the new shaders.

### From a triangle to a quad

A quad is two triangles that share two corners. You could put six vertices in the vertex Buffer, but an
*index Buffer* lets each corner be stored once: the draw reads the indices 0, 1, 2 and 2, 3, 0, and each
index picks a vertex. `quad.cpp` is `triangle.cpp` with two changes (and its own comments and name); the
shaders, the pipeline and the rest of the frame loop stay as they are.

**Step 3 holds four vertices and six indices**, each in a Buffer. `createFilledBuffer` serves both; the
indices get the `eIndexBuffer` usage.

```{literalinclude} ../examples/draw/quad.cpp
:language: cpp
:start-at: "// ---- 3."
:end-before: "// ---- 4."
:lineno-match:
```

**The draw in step 7 uses them.** `recordBindIndexBuffer` binds the indices (16-bit:
`vk::IndexType::eUint16`), and `recordDrawIndexed` draws 6 indices where the triangle called `recordDraw`
with 3 vertices:

```{literalinclude} ../examples/draw/quad.cpp
:language: cpp
:start-at: "!graphics::recordBindVertexBuffers("
:end-at: "!graphics::recordDrawIndexed("
:lineno-match:
```

Run it with `./build/quad`: the window shows a rectangle with a red, a green, a blue and a white corner (a
rectangle, not a square: clip space runs from -1 to 1 across the window's width and its height alike, so
the shape stretches with the window). To see every changed line, compare the two files:
`diff triangle.cpp quad.cpp`.

### What the programs leave out

They are the shortest complete programs, not the most careful ones. The repository's other examples show
what is left out:

- **Waiting less.** When the window changes size, and at the end, the programs wait for the Queue to be
  idle (`vkQueueWaitIdle`) before the old Swapchain goes. `examples/triangle` instead proves with present
  fences that the presents are done and hands the old Swapchain to a retirement queue
  ([retirement](architecture/gpu_retirement.md)), and it counts which of these paths ran.
- **Faster memory.** The vertices stay in host-visible memory. `examples/textured_quad` copies them into
  device-local memory with an upload batch ([upload batch](architecture/upload_batch.md)).
- **More than vertices.** Textures, uniform buffers, descriptor sets and depth are in `examples/textured_quad`;
  meshes from the Asset module, and lighting, in `examples/mesh` and [section 4](#4-put-a-mesh-or-a-texture-on-the-gpu).

What could not be made shorter is the API at work: the request, plan and create steps for the Instance,
the Device and the Swapchain; the image barriers before and after rendering; the semaphores and the fence of
the frame loop. Terreate makes each of them a checked call, but does not hide them, because they are the
decisions of your program.

### What to read next

The [examples page](examples.md) lists every example with its CTest. In order:

1. **Triangle** (`examples/triangle`): the same triangle, with present fences, a retirement queue and a
   report of which paths ran.
2. **Textured quad** (`examples/textured_quad`): an upload to device-local memory, a uniform buffer, a
   texture with a sampler, a descriptor set and depth.
3. **Mesh** (`examples/mesh`): meshes uploaded with the Asset-Graphics Integration and drawn with the
   shader presets of the Rendering-Graphics Integration.
4. **Text** (`examples/text`): glyphs drawn from baked atlases (see [Glyph quads](architecture/asset_graphics_glyph.md),
   "Drawing text with a baked atlas").

`just project::build` builds them (they need the Platform-Graphics Integration, which is on by default).
Start one from the `Terreate` directory with `.build/default/examples/<name>/terreate_example_<name>`,
for example `.build/default/examples/triangle/terreate_example_triangle`. The windowed ones run until you
close the window.

## 4. Put a mesh or a texture on the GPU

The Asset module describes meshes and images on the CPU, and the optional Asset-Graphics Integration
(component `IntegrationAssetGraphics`, linked as `Terreate::IntegrationAssetGraphics`) puts them on the GPU.
The snippets below are fragments, not programs: `device`, `allocator` and `queue` are the objects of the
programs of section 3 (`*device`, `*allocator` and `queue` there), and `terreate::unwrap` ends the program
at an error instead of returning it. `examples/mesh` draws uploaded meshes in a complete program.

### Your first mesh on the GPU

One call puts a mesh on the GPU. It **blocks** until the copy is done, which is fine at start-up:

```cpp
#include <terreate/asset/primitives.hpp>
#include <terreate/integration/asset_graphics/mesh_upload_convenience.hpp>

namespace ag = terreate::integration::asset_graphics;

auto mesh = terreate::unwrap(terreate::asset::box({}));
// An empty description uses the default shader locations:
// position 0, normal 1, texcoord 2, color 3, tangent 4 (only what the mesh has).
auto uploaded = terreate::unwrap(ag::uploadMeshBlocking(device, allocator, queue, mesh, 10'000'000'000));
// uploaded.buffers.vertex and uploaded.buffers.index hold the mesh; uploaded.plan.applyTo(pipeline)
// fills the pipeline's vertex input.
```

When you cannot stall, `submitMeshUpload` does the same without waiting: you pass your own command buffer,
fence and queue, and it returns the buffers, the staging owner and the receipt for your
`RetirementQueue`. Both are written on the three explicit steps, which
[the page on the Integration](architecture/asset_graphics.md) lists one by one.

### Your first texture on the GPU

The same Integration puts an `asset::ImageData` (for example from the stb_image Adapter) on the GPU, ready to
be sampled. `uploadImageBlocking` **blocks** until the copy is done, and by default leaves the image in
`ShaderReadOnlyOptimal` (set `layout_transition = LayoutTransition::none` to keep it in the copy layout).
Creating the `ImageView` and the `Sampler` stays your job, with the existing Graphics calls:

```cpp
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/sampler.hpp>
#include <terreate/integration/asset_graphics/image_upload_convenience.hpp>

namespace ag = terreate::integration::asset_graphics;

auto uploaded = terreate::unwrap(ag::uploadImageBlocking(device, allocator, queue, image_data, 10'000'000'000));

graphics::ImageViewDescription view_description;
view_description.format = uploaded.plan.format;
view_description.subresource_range = vk::ImageSubresourceRange{
    vk::ImageAspectFlagBits::eColor, 0, uploaded.plan.image.mip_levels, 0, uploaded.plan.image.array_layers};
auto view = terreate::unwrap(graphics::createImageView(device, uploaded.image, view_description));
graphics::SamplerDescription sampler_description;
sampler_description.max_lod = static_cast<float>(uploaded.plan.image.mip_levels);   // the default 0 samples mip 0 only
auto sampler = terreate::unwrap(graphics::createSampler(device, sampler_description));
// Bind view + sampler in a descriptor set with the layout vk::ImageLayout::eShaderReadOnlyOptimal.
```

(Mind `view_type` for images with several layers.) `submitImageUpload` is the non-blocking version, with your
own command buffer, fence and queue, and a receipt for your `RetirementQueue`.

## 5. Where to look next

| I want to... | Read | API reference |
| --- | --- | --- |
| understand the request/plan/effective model | [Configuration](architecture/configuration-resolution.md) | [Graphics](api/graphics.md) |
| know what owning, borrowed and external mean, and which API layer to use (convenience, configurable, low-level, native) | [Ownership, borrowing and API layers](architecture/ownership.md) | [Graphics](api/graphics.md) |
| know the execution policy: who runs code, polling versus blocking, thread affinity, callbacks, no hidden threads | [Execution, threads and asynchronous work](architecture/execution.md) | [Platform](api/platform.md) |
| measure the GPU yourself (timestamps, pipeline statistics, VMA memory budget; no profiler) | [Queries](architecture/queries.md) | [Graphics](api/graphics.md) |
| reuse Buffers and Images across frames from an application-owned completion boundary (no frame scheduler) | [Transient resource pools](architecture/transient_allocator.md) | [Graphics](api/graphics.md) |
| shorten startup by persisting a pipeline cache (the application does the I/O) | [Pipeline cache](architecture/pipeline_cache.md) | [Graphics](api/graphics.md) |
| handle errors, get diagnostics and validation messages | [Errors](architecture/error-result.md), [Diagnostics](architecture/diagnostics.md), [Debug utils](architecture/debug_utils.md) | [Core](api/core.md) |
| describe geometry on the CPU (`MeshData`, primitive generators) | [Asset](architecture/asset.md) | [Asset](api/asset.md) |
| describe bounding volumes and matrices for culling and picking (`Aabb`, `Sphere`, `Obb`, `Plane`, column-major `Mat4`, validated factories; conventions: right-handed, Vulkan clip space, no hidden depth defaults; Core is the only dependency) | [Geometry](architecture/geometry.md) | [Geometry](api/geometry.md) |
| describe a model transform (TRS), a camera view and a projection matrix with explicit depth range / reversed Z / infinite far (shared with Geometry culling and picking; Core and Geometry are the only dependencies) | [Rendering](architecture/rendering.md) | [Rendering](api/rendering.md) |
| convert an Asset node transform (TRS or matrix) and a `LightData` placed by a world matrix into Rendering values (CPU only; you compute the world matrices) | [Asset-Rendering Integration](architecture/asset_rendering.md) | [Asset-Rendering](api/asset_rendering.md) |
| measure shaped text (`layoutLines`, `layoutBidiLines`) for the Ui layout and lay it out in the rectangle Ui assigned (CPU only; you keep the shaped text) | [Asset-Ui Integration](architecture/asset_ui.md) | [Asset-Ui](api/asset_ui.md) |
| turn raw Platform events (cursor, buttons, keys, text, window focus) into Ui input events with the window-to-pixel conversion (CPU only; you keep the metrics and the Ui state) | [Platform-Ui Integration](architecture/platform_ui.md) | [Platform-Ui](api/platform_ui.md) |
| draw a mesh that is on the GPU with a `Transform`, a `View` and one directional light: unlit, Lambert or PBR (glTF metallic-roughness with one light and IBL) shader presets, the pipeline and uniform descriptions, one validated draw recorder (no scene, no sorting; `examples/mesh`, `examples/pbr`) | [Rendering-Graphics Integration](architecture/rendering_graphics.md) | [Rendering-Graphics](api/rendering_graphics.md) |
| upload a `MeshData` to GPU buffers, explicitly | [Asset-Graphics Integration](architecture/asset_graphics.md) | [Asset-Graphics](api/asset_graphics.md) |
| upload a `MeshData` in one call (beginner path: `uploadMeshBlocking`, or non-blocking `submitMeshUpload`) | [Asset-Graphics Integration](architecture/asset_graphics.md) | [Asset-Graphics](api/asset_graphics.md) |
| upload an `ImageData` in one call, ready to sample (`uploadImageBlocking`, or non-blocking `submitImageUpload`; you create the view and sampler) | [Asset-Graphics Integration](architecture/asset_graphics.md) | [Asset-Graphics](api/asset_graphics.md) |
| generate a mip chain of an `ImageData` on the CPU (opt-in; `generateMipChain`, or `MipGeneration::cpu_box` in the upload) | [Asset](architecture/asset.md), [Asset-Graphics Integration](architecture/asset_graphics.md) | [Asset](api/asset.md) |
| resize an `ImageData` on the CPU with a filter you choose (`resizeImage`; no default filter; deterministic) | [Asset](architecture/asset.md) | [Asset](api/asset.md) |
| convert an `ImageData` to another pixel format, color space or alpha mode on the CPU (`convertImage`; explicit target, no default fill, exact sRGB, deterministic) | [Asset](architecture/asset.md) | [Asset](api/asset.md) |
| convert cube map layouts (cross, strip, list) and equirectangular panoramas on the CPU (`facesToCube`, `cubeToFaces`, `equirectangularToCube`, `cubeToEquirectangular`; Vulkan face order, explicit filter, seams read neighbour faces) | [Asset](architecture/asset.md) | [Asset](api/asset.md) |
| compute the diffuse irradiance of an environment cube on the CPU as nine spherical harmonics coefficients (`projectRadianceSh9`, `convolveCosineSh9`, `evaluateSh9`; explicit clamp, exact solid angles, deterministic) | [Asset](architecture/asset.md) | [Asset](api/asset.md) |
| describe a font face, glyph metrics and fallback choice on the CPU (`FontFace`, `FontSet`, `GlyphMetrics`, `FallbackSelector`; no font file parsing yet, no default fallback policy) | [Asset](architecture/asset.md#font-and-glyph-data-contracts-342) | [Asset](api/asset.md) |
| describe a rasterized glyph (`GlyphBitmap`, coverage / SDF / MSDF / color) and a glyph atlas (`GlyphAtlas`, integer `AtlasRect`, derived `uvFromRect`, `RasterKey`) on the CPU, and validate them with an explicit overlap option (packing: see below; no rasterizer yet) | [Asset](architecture/asset.md#glyph-bitmaps-and-atlas-contracts-342) | [Asset](api/asset.md) |
| describe the vector outline of a glyph on the CPU (`GlyphOutline`: contours of line / quadratic / cubic segments in font units, y down, with a documented direction convention; `validate` with explicit `OutlineLimits`, `outlineControlBox`; no font decoder yet) | [Asset](architecture/asset.md#glyph-outline-contract-527) | [Asset](api/asset.md) |
| generate a signed or unsigned single-channel distance-field glyph bitmap (`sdf`, `r8` or `r32f`) from a `GlyphOutline` on the CPU with `generateGlyphField` (explicit `FieldRequest` and `FieldLimits`, stateless; no FreeType, no msdfgen, no Graphics; `psdf`/`msdf`/`mtsdf` and the packer come later) | [Asset](architecture/asset.md#glyph-distance-fields-343) | [Asset](api/asset.md) |
| pack glyph bitmaps into a glyph atlas on the CPU (`planAtlas`, `blitAtlas`, `packAtlas`: deterministic shelf packing independent of input order, explicit padding and gutter fill, an injectable `AtlasPackerView` whose result is always validated; no GPU upload, no rasterizer) | [Asset](architecture/asset.md#glyph-atlas-packing-343) | [Asset](api/asset.md) |
| upload an `ImageData` to a GPU image, explicitly | [Asset-Graphics Integration](architecture/asset_graphics.md) | [Asset-Graphics](api/asset_graphics.md) |
| upload a block-compressed `CompressedImageData` (for example from the Basis Universal Adapter) to a GPU image, explicitly (`planCompressedImageUpload`, `checkCompressedFormatSupport`) | [Asset-Graphics Integration](architecture/asset_graphics.md) | [Asset-Graphics](api/asset_graphics.md) |
| move the uploaded image to `eShaderReadOnlyOptimal` (opt-in `LayoutTransition::shader_read_only` and `recordImageUploadTransition`) | [Asset-Graphics Integration](architecture/asset_graphics.md) | [Asset-Graphics](api/asset_graphics.md) |
| build glyph quad instance data from an atlas and shaped glyph placements on the CPU (`GlyphIndex`, `buildGlyphInstances`; no upload, no draw yet) | [Glyph quads](architecture/asset_graphics_glyph.md) | [Asset-Graphics](api/asset_graphics.md) |
| decode a PNG, JPEG, BMP, TGA or HDR from memory into an `ImageData` (no file or GPU involved) | [stb_image Adapter](architecture/asset_image_stb.md) | [stb_image Adapter](api/asset_image_stb.md) |
| decode a glTF or GLB from memory into a `ModelData` (no file or GPU involved; external files through a resolver, images through your decoder) | [cgltf Adapter](architecture/asset_gltf_cgltf.md) | [cgltf Adapter](api/asset_gltf_cgltf.md) |
| read the `KHR_texture_basisu` textures of a glTF (the KTX2 files are parsed into `ModelData::compressed_images`, not transcoded), then transcode and upload them explicitly | [cgltf Adapter](architecture/asset_gltf_cgltf.md#composing-with-the-basis-universal-adapter) | [cgltf Adapter](api/asset_gltf_cgltf.md) |
| decode a Draco-compressed mesh (or a glTF primitive with `KHR_draco_mesh_compression`) from memory into a `MeshData`, with limits checked before decoding | [Draco Adapter](architecture/asset_draco.md) | [Draco Adapter](api/asset_draco.md) |
| decode a meshopt-compressed buffer (the data of a glTF buffer view with `EXT_meshopt_compression`) from memory, with the output size checked before anything is allocated | [meshoptimizer Adapter](architecture/asset_meshopt.md) | [meshoptimizer Adapter](api/asset_meshopt.md) |
| transcode the Basis Universal data of a KTX2 file (`asset::parseKtx2`) into a GPU block format you choose (BC1/3/4/5/7, ETC2, ASTC 4x4, or uncompressed rgba8), with the output size checked before anything is allocated | [Basis Universal Adapter](architecture/asset_basisu.md) | [Basis Universal Adapter](api/asset_basisu.md) |
| read the entry points, descriptor bindings, push constants, specialization constants and vertex inputs of a SPIR-V binary on the CPU (opt-in; ambiguous and unsupported constructs are reported as findings), and, if you want, turn them into the inputs of the explicit descriptor-layout, pipeline-layout and specialization builders (`descriptorSetLayoutDescription`, `pushConstantRanges`, `specializationMapEntries`; nothing is created or inferred automatically) | [SPIR-V reflection Adapter](architecture/spirv_reflection.md), [Shader reflection values](architecture/shader_reflection.md) | [SPIR-V reflection Adapter](api/graphics_spirv_reflect.md), [Graphics](api/graphics.md) |
| compile GLSL or HLSL source text to SPIR-V at run time on the CPU (opt-in; the application binds the backend, every `#include` goes through your resolver, diagnostics are structured and a source error can be returned as a result or as an error); precompiled SPIR-V remains the first-class path | [Shader compiler contract](architecture/shader_compiler.md), [shaderc Adapter](architecture/graphics_shaderc.md) | [shaderc Adapter](api/graphics_shaderc.md) |
| open a window and poll events | [Platform runtime](architecture/platform_runtime.md) | [Platform](api/platform.md) |
| pick a GPU and create a Device | [Physical device](architecture/physical-device.md), [Logical device](architecture/logical-device.md) | [Graphics](api/graphics.md) |
| create buffers and images | [Allocator](architecture/allocator.md), [Buffer](architecture/buffer.md), [Image](architecture/image.md) | [Graphics](api/graphics.md) |
| upload and read back data | [Upload batch](architecture/upload_batch.md), [Readback batch](architecture/readback_batch.md) | [Graphics](api/graphics.md) |
| describe shaders, descriptors and pipelines | [Shader module](architecture/shader_module.md), [Shader compiler contract (optional, no backend bundled)](architecture/shader_compiler.md), [Descriptors](architecture/descriptor_api.md), [Graphics pipeline](architecture/graphics_pipeline.md) | [Graphics](api/graphics.md) |
| record and submit work, know when the GPU is done | [Command lifecycle](architecture/command_lifecycle.md), [Submission](architecture/gpu_submission.md), [Completion](architecture/gpu_completion.md), [Retirement](architecture/gpu_retirement.md) | [Graphics](api/graphics.md) |
| present to a window | [Surface](architecture/surface.md), [Presentation](architecture/presentation.md) | [Integration](api/integration.md) |

The [API reference](api/index.md) lists every public header by topic. Both the architecture pages
(the contract: what holds and why) and the reference (the signatures) are part of the specification.
