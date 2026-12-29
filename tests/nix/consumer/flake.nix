# The consumer flake of docs/getting-started.md, way A, checked by the `flake-consumer` job of
# .github/workflows/check.yml. The job copies this file, CMakeLists.txt and
# examples/getting_started/main.cpp into an empty directory and points the `terreate` input at the
# checkout (`--override-input terreate path:...`), so it tests the source being changed. Keep it the
# same as the documentation; the one addition is the lavapipe shellHook, which the page shows as a
# separate snippet. No flake.lock is kept: the only input is overridden, and Terreate's nixpkgs and
# other inputs come from Terreate's own flake.lock.
{
  description = "My application on Terreate";

  # main until the next release (see the note above); flake.lock pins the commit.
  # (Here the job overrides it with the checkout.)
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
          shellHook = ''
            export VK_DRIVER_FILES=${pkgs.mesa}/share/vulkan/icd.d/lvp_icd.${pkgs.stdenv.hostPlatform.uname.processor}.json
          '';
        };
      });
    };
}
