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
  Use the Nix devShell explicitly, e.g. `nix develop --command just project::check-in-dev-shell`,
  or a narrower CTest selection when the full gate is not needed.
- Changes to protected files (`AGENTS.md`, `.github/workflows/**`, `.kumiki/**`, …) stop the run
  unless the Issue lists them under `### 変更する保護ファイル`.
