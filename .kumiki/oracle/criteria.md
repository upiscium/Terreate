# 判断基準

## merge
- **C1** main へは PR だけで入れる（main の ruleset）。merge の関門は `just project::check`（README・`docs/development/release.md`）で、PR の先頭の commit で CI（`.github/workflows/check.yml`、同じ関門）がすべて通ること。`check-fast` は関門ではない。
- **C2** 次をすべて満たす PR は、自動で merge してよい：CI が通る、Issue の受入条件を満たす、revert で戻せる、設計セッションとは別のセッションによる独立レビュー（KAGARI の PR はそのレビュー）がすべて PASS、never.md と asking.md に当たらない。KAGARI の PR は、これに加えて、runner の試験の再実行が PR の先頭の commit で通っていること（KUMIKI ADR-0016 D5）。
- **C3** RC の期間（rc.1 から GA まで）は、修正・文書・パッケージングの PR だけを merge する（`docs/development/release.md`）。

## close
- **C4** close するときは、何を確かめ、何を確かめていないかをコメントに書く。テストを実行できなかったものは skipped と書く（`docs/development/issue-lifecycle.md`）。
- **C5** child Issue は、受入条件を満たす PR が merge されたら、C4 の記録つきで close してよい。親 Issue は、子が閉じても自動では閉じず、自分の完了条件で閉じる。
- **C6** Proposal は、使い道が無い・基盤で足りる・責任の境界を破る、のどれかに当たるとき、理由を書いて not planned で close してよい（#224）。
- **C10** ほかの PR が merge されて不要になった PR は、置き換えた PR の番号と理由を書いて、merge せずに閉じてよい。ブランチも消してよい（2026-12-21 の対話）。

## Issue の起票
- **C7** owner が承認した親 Issue・Proposal の範囲の中での、part ごとの child Issue の起票は、自動でよい。
- **C8** 決まっていない機能は、Proposal（Feature Request）として起票し、graduation の条件を満たすまで実装扱いにしない（#224）。

## リリース
- **C9** `[Unreleased]` にまとまった機能群が溜まったら、リリースの時期を提案してよい（提案まで。実行は never.md#N1）。
