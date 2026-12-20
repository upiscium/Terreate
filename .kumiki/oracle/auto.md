# 自動で進めてよい操作

根拠の条項を引用できるときだけ行い、対象の Issue か PR に 1 行の記録（何を・根拠・oracle の版・戻し方）を残す（KUMIKI ADR-0016 D8）。

| 操作 | 条件 |
|---|---|
| child Issue の起票と本文の編集 | criteria.md#C7 |
| `kagari:approved` の付与 | owner か設計セッションが書いた Issue で、criteria.md#C7 |
| PR の merge | criteria.md#C1・C2・C3 |
| Issue の close | criteria.md#C4・C5・C6 |
| 置き換わった PR の close | criteria.md#C10 |
| リリースの時期の提案、release Issue の下書き | criteria.md#C9 |
| 設計セッションの commit・push | 今の扱いのまま（毎回、owner の許可を得る） |
