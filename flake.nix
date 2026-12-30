{
  description = "Reproducible Terreate C++23/GCC/Vulkan development environment";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
    flake-utils.url = "github:numtide/flake-utils";
    # cgltf (single-header glTF parser, MIT) is not in nixpkgs. It is pinned by
    # flake.lock as a non-flake source tree and is the backend of the optional
    # AdapterAssetGltfCgltf component (#278).
    cgltf = {
      url = "github:jkuhlmann/cgltf";
      flake = false;
    };
    # Basis Universal (Apache-2.0) is not in nixpkgs and installs no CMake package. Its source tree
    # is pinned by flake.lock (tag v2_50 = 2.50, the minimum the adapter requires) and is the
    # backend of the optional AdapterAssetBasisu component (#325): the transcoder is compiled into
    # the Adapter, so it is a build-time input only, never of the CMake package.
    basisu = {
      url = "github:BinomialLLC/basis_universal/v2_50";
      flake = false;
    };
    # SPIRV-Reflect (KhronosGroup, Apache-2.0) is not packaged by nixpkgs as a source tree. It is
    # pinned by flake.lock (tag vulkan-sdk-1.4.363.0, the release the adapter is tested with) and is
    # the backend of the optional AdapterGraphicsSpirvReflect component (#262): its one C file is
    # compiled into the Adapter, so it is a build-time input only, never of the CMake package.
    spirvReflect = {
      url = "github:KhronosGroup/SPIRV-Reflect/vulkan-sdk-1.4.363.0";
      flake = false;
    };
  };

  outputs = { self, nixpkgs, flake-utils, cgltf, basisu, spirvReflect }:
    flake-utils.lib.eachDefaultSystem (system:
      let
        pkgs = nixpkgs.legacyPackages.${system};
        vulkanHeaders = pkgs.vulkan-headers;
        vulkanLoader = pkgs.vulkan-loader;
        vulkanValidationLayers = pkgs.vulkan-validation-layers;
        vulkanTools = pkgs.vulkan-tools;
        vulkanRuntime = pkgs.mesa;
        # stb_image (single-header, public domain / MIT) is the backend of the
        # optional AdapterAssetImageStb component (#277). It is a build-time
        # input of that one static library only, never of the CMake package.
        stbHeaders = pkgs.stb;
        # Draco >= 1.5.8 is required by the optional AdapterAssetDraco component (#475):
        # 1.5.7 (the current nixpkgs version) has an unbounded orientation count in the
        # texture-coordinate prediction decoder (a ~190 byte input makes it allocate up to
        # 256 MiB), fixed in 1.5.8. The nixpkgs derivation is reused as is (build flags,
        # cmake config) and only its version and source change; drop this override when
        # nixpkgs ships Draco >= 1.5.8.
        dracoRelease = pkgs.draco.overrideAttrs (old: rec {
          version = "1.5.9";
          src = pkgs.fetchFromGitHub {
            owner = "google";
            repo = "draco";
            rev = version; # tag 1.5.9 = 554628821c3448319d7d4ae48db170b8c63e1aaf
            hash = "sha256-g0RnJ5kDj6YKpk2KqbUQKrwW6NDphcl4YMjT5xrXcE0=";
          };
        });
        # Roots of the shaderc, FreeType, HarfBuzz and ICU installations: nixpkgs splits each into
        # outputs, so the dev output (headers) and the output with the shared library are joined
        # into one tree. The Adapters find them by files (see the devShell variables below).
        shadercRoot = pkgs.symlinkJoin {
          name = "shaderc-root";
          paths = [ pkgs.shaderc.dev pkgs.shaderc.lib ];
        };
        freetypeRoot = pkgs.symlinkJoin {
          name = "freetype-root";
          paths = [ pkgs.freetype.dev pkgs.freetype ];
        };
        harfbuzzRoot = pkgs.symlinkJoin {
          name = "harfbuzz-root";
          paths = [ pkgs.harfbuzz.dev pkgs.harfbuzz ];
        };
        icuRoot = pkgs.symlinkJoin {
          name = "icu-root";
          paths = [ pkgs.icu.dev pkgs.icu ];
        };

        # The installed CMake package (`find_package(Terreate 0.3 COMPONENTS ...)`) for a consumer
        # flake that adds Terreate as an input: no clone and no install. The version is the CMake
        # project version. Tests, examples and docs are not built.
        #
        # Every Module and Integration is in both packages. The Adapters are split by what they
        # add to a consumer: `default` holds the ones whose backend is compiled into the Adapter
        # (stb_image, cgltf, Basis Universal), which need nothing more at the consumer's configure,
        # link or run time; `full` adds the ones whose backend the consumer needs again (Draco,
        # meshoptimizer, SPIRV-Tools, shaderc, FreeType, HarfBuzz, ICU), propagated so that the
        # installed TerreateConfig.cmake finds them. The packages are supersets, not pieces: one
        # consumer finds one Terreate package, so two packages cannot be combined.
        terreateVersion = builtins.head (pkgs.lib.findFirst (match: match != null) null
          (map (builtins.match "project\\(Terreate VERSION ([0-9.]+) .*")
            (pkgs.lib.splitString "\n" (builtins.readFile ./CMakeLists.txt))));
        terreateSource = pkgs.lib.fileset.toSource {
          root = ./.;
          fileset = pkgs.lib.fileset.unions [
            ./CMakeLists.txt
            ./LICENSE
            ./cmake
            ./core
            ./modules
            ./integrations
            ./adapters
          ];
        };
        onOff = value: if value then "ON" else "OFF";
        mkTerreate = { pname, withLinkedAdapters }: pkgs.stdenv.mkDerivation {
          inherit pname;
          version = terreateVersion;
          src = terreateSource;

          # wayland-scanner, the wayland-client headers and the wayland-protocols XML build the
          # Platform Wayland text-input glue; libwayland-client is loaded at run time (dlopen),
          # never linked, so none of them is a dependency of the package.
          nativeBuildInputs = with pkgs; [ cmake ninja pkg-config wayland-scanner ];
          buildInputs = with pkgs; [ wayland wayland-protocols ];
          # What the installed TerreateConfig.cmake finds again (find_dependency or by files)
          # for the components a consumer requests: Graphics needs Vulkan (headers and loader)
          # and VMA, Platform GLFW 3.4, and each linked Adapter its backend.
          propagatedBuildInputs = [
            vulkanHeaders
            vulkanLoader
            pkgs.vulkan-memory-allocator
            pkgs.glfw
          ] ++ pkgs.lib.optionals withLinkedAdapters [
            dracoRelease
            pkgs.meshoptimizer
            pkgs.meshoptimizer.dev
            pkgs.spirv-tools
            pkgs.spirv-tools.dev
            shadercRoot
            freetypeRoot
            harfbuzzRoot
            icuRoot
          ];

          # Every switch is explicit: an Adapter that cannot be built is a configure error, never
          # silently left out.
          cmakeFlags = [
            "-DTERREATE_BUILD_TESTS=OFF"
            "-DTERREATE_BUILD_EXAMPLES=OFF"
            "-DTERREATE_BUILD_DOCS=OFF"
            "-DTERREATE_VULKAN_HEADERS_INCLUDE_DIR=${vulkanHeaders}/include"
            "-DTERREATE_PLATFORM_WAYLAND_TEXT_INPUT=ON"
            "-DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=ON"
            "-DTERREATE_STB_INCLUDE_DIR=${stbHeaders}/include/stb"
            "-DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=ON"
            "-DTERREATE_CGLTF_INCLUDE_DIR=${cgltf}"
            "-DTERREATE_BUILD_ADAPTER_ASSET_BASISU=ON"
            "-DTERREATE_BASISU_DIR=${basisu}"
            "-DTERREATE_BUILD_ADAPTER_ASSET_DRACO=${onOff withLinkedAdapters}"
            "-DTERREATE_BUILD_ADAPTER_ASSET_MESHOPT=${onOff withLinkedAdapters}"
            "-DTERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=${onOff withLinkedAdapters}"
            "-DTERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=${onOff withLinkedAdapters}"
            "-DTERREATE_BUILD_ADAPTER_ASSET_FREETYPE=${onOff withLinkedAdapters}"
            "-DTERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=${onOff withLinkedAdapters}"
            "-DTERREATE_BUILD_ADAPTER_ASSET_ICU=${onOff withLinkedAdapters}"
          ] ++ pkgs.lib.optionals withLinkedAdapters [
            "-DTERREATE_DRACO_DIR=${dracoRelease}/share/cmake/draco"
            "-DTERREATE_MESHOPT_DIR=${pkgs.meshoptimizer.dev}/lib/cmake/meshoptimizer"
            "-DTERREATE_SPIRV_REFLECT_DIR=${spirvReflect}"
            "-DTERREATE_SPIRV_TOOLS_DIR=${pkgs.spirv-tools.dev}/lib/cmake/SPIRV-Tools"
            "-DTERREATE_SHADERC_DIR=${shadercRoot}"
            "-DTERREATE_FREETYPE_DIR=${freetypeRoot}"
            "-DTERREATE_HARFBUZZ_DIR=${harfbuzzRoot}"
            "-DTERREATE_ICU_DIR=${icuRoot}"
          ];

          meta = {
            description = "Terreate C++23/Vulkan-Hpp library (installed CMake package)";
            license = pkgs.lib.licenses.bsd3;
            platforms = pkgs.lib.platforms.linux;
          };
        };
      in {
        packages = {
          default = mkTerreate {
            pname = "terreate";
            withLinkedAdapters = false;
          };
          full = mkTerreate {
            pname = "terreate-full";
            withLinkedAdapters = true;
          };
        };

        devShells.default = pkgs.mkShell {
          # GCC/g++ is the project compiler.  The generic compiler and
          # clangd/clang-tidy/clang-format remain externally managed and are
          # intentionally not duplicated by this project shell.
          CC = "gcc";
          CXX = "g++";
          VULKAN_HEADERS_INCLUDE = "${vulkanHeaders}/include";
          # The directory that contains stb_image.h (nixpkgs installs it in
          # include/stb); read by the AdapterAssetImageStb configure step.
          STB_INCLUDE = "${stbHeaders}/include/stb";
          # The directory that contains cgltf.h (the root of the pinned flake
          # input); read by the AdapterAssetGltfCgltf configure step.
          CGLTF_INCLUDE = "${cgltf}";
          # The root of the pinned Basis Universal source tree (it contains
          # transcoder/basisu_transcoder.cpp); read by the AdapterAssetBasisu configure step, which
          # compiles the transcoder into the Adapter.
          BASISU_DIR = "${basisu}";
          # The root of the pinned SPIRV-Reflect source tree (it contains spirv_reflect.c); read by
          # the AdapterGraphicsSpirvReflect configure step, which compiles it into the Adapter.
          SPIRV_REFLECT_DIR = "${spirvReflect}";
          # The directory that contains SPIRV-ToolsConfig.cmake (the dev output of nixpkgs'
          # spirv-tools); read by the AdapterGraphicsSpirvReflect configure step. The Adapter
          # validates every module with it before SPIRV-Reflect sees it, and, being a compiled
          # library, the installed package needs it again.
          SPIRV_TOOLS_DIR = "${pkgs.spirv-tools.dev}/lib/cmake/SPIRV-Tools";
          # The directory that contains draco-config.cmake (nixpkgs installs it in
          # share/cmake/draco); read by the AdapterAssetDraco configure step. Draco is a
          # compiled library, so unlike stb and cgltf the installed package needs it again.
          DRACO_DIR = "${dracoRelease}/share/cmake/draco";
          # The directory that contains meshoptimizerConfig.cmake (the dev output of nixpkgs'
          # meshoptimizer); read by the AdapterAssetMeshopt configure step. Like Draco it is a
          # compiled library, so the installed package needs it again.
          MESHOPT_DIR = "${pkgs.meshoptimizer.dev}/lib/cmake/meshoptimizer";
          # The root of a shaderc installation (nixpkgs splits shaderc into outputs, so the dev
          # output with the headers and the lib output with libshaderc_shared.so are joined into one
          # tree: include/shaderc/shaderc.hpp and lib/libshaderc_shared.so); read by the
          # AdapterGraphicsShaderc configure step. shaderc publishes no CMake package, so it is found
          # by files. It is a compiled shared library, so the installed package needs it again.
          SHADERC_DIR = "${shadercRoot}";
          # The root of a FreeType installation (the dev output with the headers, include/freetype2,
          # and the lib output with libfreetype.so are joined into one tree); read by the
          # AdapterAssetFreetype configure step. FreeType (FTL) is a compiled shared library that is
          # not bundled, so the installed package needs it again.
          FREETYPE_DIR = "${freetypeRoot}";
          # The root of a HarfBuzz installation (the dev output with the headers, include/harfbuzz,
          # and the lib output with libharfbuzz.so are joined into one tree); read by the
          # AdapterAssetHarfbuzz configure step. HarfBuzz (MIT) is a compiled shared library that
          # is not bundled, so the installed package needs it again.
          HARFBUZZ_DIR = "${harfbuzzRoot}";
          # The root of an ICU installation (the dev output with the headers, include/unicode, and
          # the lib output with libicuuc.so and its data library are joined into one tree); read by
          # the AdapterAssetIcu configure step. ICU (Unicode License v3) is a compiled shared
          # library that is not bundled, so the installed package needs it again.
          ICU_DIR = "${icuRoot}";
          # The official UAX #14 test data (Unicode Character Database, the version of the pinned
          # nixpkgs: the same Unicode release as ICU's); read by adapter.asset_icu.conformance, which
          # is skipped when the variable is unset (outside Nix). The file is not vendored.
          TERREATE_LINE_BREAK_TEST = "${pkgs.unicode-character-database}/share/unicode/auxiliary/LineBreakTest.txt";

          packages = with pkgs; [
            # Build and repository tooling.
            cmake
            ninja
            just
            pkg-config
            python3
            git
            gh
            jq
            gdb
            gnused

            # Documentation generation (TERREATE_BUILD_DOCS): Doxygen for the API
            # reference, Sphinx (Furo, MyST, breathe, sphinx-copybutton) for the pages; shell tools only,
            # never a dependency of the CMake package.
            # Compiler cache: the CMake-driven tests compile the same sources several
            # times, so a cache makes the gate and ordinary rebuilds much faster.
            ccache

            doxygen
            (python3.withPackages (ps: [ ps.sphinx ps.furo ps.myst-parser ps.breathe ps.sphinx-copybutton ]))

            # Vulkan headers, loader, validation, tools, and a software ICD
            # make the API/runtime surface observable in a clean shell.
            vulkanHeaders
            vulkanLoader
            vulkanValidationLayers
            vulkanTools
            vulkanRuntime

            # Project-owned C++ development dependencies.  These are shell
            # inputs only; CMake consumers choose their runtime link targets.
            glfw
            vulkan-memory-allocator
            glm
            spdlog
            stbHeaders

            # Draco (Apache-2.0): the backend of the optional AdapterAssetDraco component
            # (#475); its draco_encoder tool makes the test fixtures (tests/tools).
            dracoRelease

            # meshoptimizer (MIT): the backend of the optional AdapterAssetMeshopt component
            # (#476); the tests also use its encoder to build the compressed fixtures.
            meshoptimizer
            meshoptimizer.dev

            # Shader and SPIR-V authoring/inspection tools.
            shader-slang
            shaderc
            glslang
            spirv-tools
            spirv-tools.dev
            spirv-cross

            # FreeType (FTL): the backend of the optional AdapterAssetFreetype component (#527).
            freetype
            freetype.dev

            # HarfBuzz (MIT): the backend of the optional AdapterAssetHarfbuzz component (#301).
            harfbuzz
            harfbuzz.dev

            # ICU (Unicode License v3): the backend of the optional AdapterAssetIcu component (#561).
            icu
            icu.dev

            # Unicode Character Database: LineBreakTest.txt for the ICU Adapter's conformance test (#561).
            unicode-character-database

            # GLFW/Vulkan window-system development headers and libraries.
            wayland
            wayland-protocols
            # Build-time generator of the Platform Wayland text-input glue.
            wayland-scanner
            libxkbcommon
            libX11
            libXcursor
            libXi
            libXinerama
            libXrandr
            libXext
            libXfixes
            libXxf86vm
            libxcb
            xorgproto
          ];

          shellHook = ''
            # Prepend the pinned validation layers while retaining any
            # validation layers supplied by the invoking environment.
            export VK_LAYER_PATH="${vulkanValidationLayers}/share/vulkan/explicit_layer.d''${VK_LAYER_PATH:+:$VK_LAYER_PATH}"
            export TERREATE_VULKAN_LOADER="${vulkanLoader}"
            export TERREATE_VULKAN_VALIDATION_LAYERS="${vulkanValidationLayers}"
            export TERREATE_VULKAN_TOOLS="${vulkanTools}"
            export TERREATE_VULKAN_RUNTIME="${vulkanRuntime}"

            # CMake reads CMAKE_CXX_COMPILER_LAUNCHER from the environment, so the
            # preset and every configure started by a test use the cache. The
            # invoking environment may override each value, and an empty
            # CMAKE_CXX_COMPILER_LAUNCHER turns the cache off.
            export CMAKE_CXX_COMPILER_LAUNCHER="''${CMAKE_CXX_COMPILER_LAUNCHER-ccache}"
            export CCACHE_MAXSIZE="''${CCACHE_MAXSIZE-5G}"
            # Hash the compiler wrapper by content, not by size and time (every file in the
            # Nix store has the same time), so a new compiler never reuses old objects.
            export CCACHE_COMPILERCHECK="''${CCACHE_COMPILERCHECK-content}"
          '';
        };
      });
}
