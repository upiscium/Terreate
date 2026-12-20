# Terreate — Contributor instructions

Terreate is a C++23/Vulkan-Hpp **library**. The caller owns the application loop, frame scheduling, resource lifetimes and synchronization. Do not introduce a monolithic Engine or hidden execution control.

## Development

- Prefer GCC/g++ for the real build, CMake/Ninja/Just for build orchestration, and the Nix devShell for reproducibility. `just project::check` is the project-owned build/test/format/lint gate.
- Keep Vulkan lifetimes, borrowed handles, queue selection, configuration defaults and effective state explicit and inspectable. Favor move-only RAII values and avoid unnecessary shared ownership.
- **Decisions follow the oracle in [`.kumiki/oracle/`](.kumiki/oracle/oracle.md)** (KUMIKI ADR-0016). Read `never.md` and `asking.md` before every decision. A decision the oracle supports may be taken without asking the owner, with a one-line record (what, the clause, the oracle version, how to undo) on the Issue or PR. Anything the oracle does not cover, conflicts with, or reserves for the owner is asked. Commits and pushes by a design session still need the owner's approval each time.
- Implementation of approved Issues may run on KAGARI (Issue-driven: `kagari:approved` → implementation → re-run of the Issue's test command → independent review). See [KAGARI](docs/development/kagari.md).
- Changes to `AGENTS.md`, `Justfile`, `just/**`, `flake.nix`, `flake.lock`, `.github/workflows/**` and `.kumiki/**` are adopted only with the owner's approval (`.kumiki/oracle/never.md`).
- Terreate does not depend on embedded Agent Core v3, a repository-owned Task Orchestrator, or a GUI/game engine. Do not recreate them as an implicit part of routine development.

Application-owned execution control and native Vulkan escape hatches remain primary design requirements.
