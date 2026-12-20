# Terreate の oracle（索引）

Terreate の判断の正本。KUMIKI ADR-0016 にもとづき、owner と設計セッションが対話で決めた内容だけを書く。
ここから判断できることは自動で進め、判断できないこと・ここに反すること・想定していないことは owner に聞く。

| ファイル | 中身 | いつ読むか |
|---|---|---|
| [never.md](never.md) | AI が決めてはならないこと | **判断のたびに必ず** |
| [asking.md](asking.md) | owner に聞く状態 | **判断のたびに必ず** |
| [purpose.md](purpose.md) | 目的と価値判断 | 新しい機能・Issue の起票・優先順位を決めるとき |
| [principles.md](principles.md) | 設計原則 | 設計・実装の方法を選ぶとき、Issue を書くとき |
| [criteria.md](criteria.md) | 判断基準 | merge・close・起票・リリースの判断のとき |
| [auto.md](auto.md) | 自動で進めてよい操作 | 操作を実行する前 |
| [history.md](history.md) | この oracle の更新の履歴 | oracle を直すとき |

- 詳しい根拠は `docs/architecture/index.md`（Invariants）、`docs/development/issue-lifecycle.md`、`docs/development/release.md`、Issue #224（正本のロードマップ）にある。oracle はそれらを要約して判断に使う形にしたもので、食い違えば文書側を正とし、oracle を直す（asking.md の 4）。
- 非公開の条項は `privates/` の下に、同じ分け方の Markdown で置く（commit しない）。公開の場には条項の番号だけを書く。
- 根拠は `.kumiki/oracle/criteria.md#C3` の形で引用する。版は `.kumiki/oracle/` を最後に変えた main の commit。読むのは main の版だけ。
