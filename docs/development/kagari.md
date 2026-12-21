# KAGARI

Terreate is a target of KAGARI MVI, the Issue-driven worker described in KUMIKI
(`components/kagari-mvi/README.md` in upiscium/KUMIKI). The earlier KAGARI v0.1.0 isolated Work
Unit / TaskSpec / OpenCode workflow is no longer used (KUMIKI ADR-0015).

## How an Issue is implemented

1. An Issue with `### 受入条件` (acceptance criteria), the placement sections and `### テストコマンド`
   (the test command) is approved with the `kagari:approved` label.
2. KAGARI implements it in a throwaway worktree, re-runs the Issue's test command on a clean checkout
   of the commit and opens a Draft PR.
3. An independent review judges each acceptance criterion. The PR becomes Ready only when all pass.
4. The merge follows the oracle (`.kumiki/oracle/criteria.md`): with CI green, all criteria PASS, the
   change revertible and no `never.md` / `asking.md` clause hit, it may be merged automatically and a
   record is left on the PR. Otherwise the owner is asked.

## Writing Issues for KAGARI

- Write acceptance criteria that can be judged from the diff and the test result.
- The test command runs without a login shell, as the agent user, in a directory without `.git`.
  Enter the Nix devShell with `nix develop path:. -c <command>` (the KUMIKI README: the worktree's
  `.git` cannot be read there), e.g.
  `nix develop path:. -c sh -c 'just project::configure && just project::build && ctest --preset default -LE heavy --output-on-failure'`
  (configure, build and every test except the `heavy` ones), or a narrower CTest selection.
- Leave out the `heavy` tests (`-LE heavy`). `cmake.component_matrix` alone takes longer than
  KAGARI's time limit, so `just project::test` is stopped before it finishes (#609, #610). The PR CI
  runs the heavy tests in their own jobs.
- Do not use `just project::check-in-dev-shell` there: its `doctor` step requires `clang-format`
  and `clang-tidy`, which the devShell intentionally does not provide, so it fails on a host
  without them before anything is built (#606).
- Without `.git`, the format and lint checks (which list files with `git ls-files`) check no files
  in that re-run. The full gate, including format and lint, is the CI on the PR
  (`.github/workflows/check.yml`).
- Changes to protected files (`AGENTS.md`, `.github/workflows/**`, `.kumiki/**`, …) stop the run
  unless the Issue lists them under `### 変更する保護ファイル`.
