# 設計原則

設計の正本は `docs/architecture/index.md`（D1〜D4 は Invariants、D5・D9 はコンポーネントと依存の節）。D6〜D8 の出典は各行に書く。要点：
- **D1** アプリが `main()`・ループ・フレームのスケジュール・更新のタイミングを持つ。Terreate は機構と明示的な便利機能を出すが、アプリの意味論を持たない。隠れた実行制御・singleton・service locator・アプリの scheduler を作らない。
- **D2** 自動化は、利用者が宣言した意図を、バックエンドのオブジェクトへ機械的に解決する範囲に留める。既定値は文書化され、観察でき、上書きでき、予測できる。requested / supported / effective を観察できる。
- **D3** 所有は move-only の RAII、借用は所有しない View・handle。C++ の寿命と GPU の実行の寿命を分ける。
- **D4** native・バックエンドの API への逃げ道を残す。任意の機能を使わない利用者に、依存を伝播させない。
- **D5** カテゴリ（Core / Module / Adapter / Integration / Extension）と依存の向きを守る。ほかのコンポーネントの private ヘッダを読まない（`cmake.include_boundary` で強制）。
- **D6** 未対応のときに黙って代わりの動きをしない（silent fallback をしない）（#190、`docs/architecture/index.md` の「never a silent correction」）。
- **D7** 既存の契約は、足すことで変える。既存の値と振る舞いは、黙って変えない（#560 の制約。繰り返し使われている型）。
- **D8** configure の時に、隠れたネットワークアクセスをしない。取得は明示・固定・ハッシュの検証つき（#473、`docs/development/non-nix-build.md`）。
- **D9** 1 つのリポジトリ・1 つのバージョン・独立に選べる多数のコンポーネント（monorepo であって monolith ではない）。
