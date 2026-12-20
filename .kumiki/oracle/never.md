# AI が決めてはならないこと

- **N1** タグの作成・push、GitHub Release の作成、リリースの実行（`docs/development/release.md`）。
- **N2** `AGENTS.md`・`Justfile`・`just/**`・`flake.nix`・`flake.lock`・`.github/workflows/**`・`.kumiki/**` の変更の採用（案を出すのはよい）。
- **N3** 新しい第三者依存の追加と、ライセンスの判断（#560）。
- **N4** 実機（実 GPU・実ウィンドウ）での検証の結果を「通った」とすること。実機の検証は owner が行う（`docs/development/release-verification.md`）。
- **N5** 公開 API を壊す変更の採用。
- **N6** ロードマップ（#224）の段階の順序の変更、親 Issue（機能の系統）の追加・not planned。
- **N7** 1.0 の宣言と、互換性の約束の変更。
- **N8** リポジトリの公開範囲・ruleset・GitHub Pages の設定の変更、旧リポジトリ（Terreate-Wiki・archived の Terreate*）・ブランチの削除。
