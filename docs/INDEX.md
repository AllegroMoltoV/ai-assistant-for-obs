# 文書索引

初めて使うときは入門から始めます。改造する場合、操作の追加手順から実装と試験をたどれます。

| 知りたいこと | 参照先 |
|---|---|
| プロジェクトの目的と使い方 | [README](../README.md) |
| シーンの切り替えに合わせてミュート、通知、配信画面の切り替えを実行する | [AIアクションの承認、停止、音源の再確認](how-to/actions.md) |
| 初めての操作で色と表示順を確かめる | [色付きの背景を作る](tutorials/background.md) |
| 読み取り操作を追加してOBSで試す | [操作の追加と試験](how-to/extend.md) |
| 設定の取得、変更、継続承認を分ける理由 | [許可の設計](explanation/permissions.md) |
| OBSの用語、AIアクションの保存、承認期間と停止理由 | [日英の用語集と画面の表示案](reference/terms.md) |
| 候補を選び、既存シーンへの追加と設定変更をまとめて承認する | [素材とプラグインを選ぶ手順](how-to/select-inputs.md) |
| 配信前に設定やシーンをまとめて入れ替える | [プロファイルとシーンコレクションの切り替え](how-to/switch-setups.md) |
| 配信前にシーンを作成し、表示先と切り替え方法を選ぶ | [シーンを準備する手順](how-to/prepare-scenes.md) |
| OBSの操作、権限、対象の照合と検証方法 | [操作の対応表](reference/operations.md) |
| 通常DLLでファイルの選択、拒否、承認、再起動を試す | [空のOBSで素材の追加を試す](how-to/test-obs.md) |
| 調査レポート | `docs/reports/` |
| 流用元 obs-realtime-translate-summary の構成 | `docs/reports/2026-11-11-reference-repo-survey.md` |
| OpenAI の Responses API の仕様と料金、OBS の出力・ログ・統計・ID | `docs/reports/2026-11-11-openai-api-and-obs-behavior.md` |
| 出力の設定の項目ごとの書き込み先と反映のタイミング、書き換えてよい項目と手順を案内する項目 | `docs/reports/2026-11-11-output-settings-apply.md` |
| Web 検索と独自の関数を 1 つの要求で併用した結果 | `docs/logs/2026-11-12-web-search-function-combo.md` |
| モデルと推論の強さの比較の結果と考察 (試験の道具は `tools/model-eval/`) | `docs/reports/2026-11-12-model-comparison.md` |
| モデルの比較の会話の全文と自動の集計 | `docs/logs/2026-11-12-model-eval/` |
| 会話の試験: 確定したモデルでの症状ごとの会話の流れ (依頼者の確認用) | `docs/logs/2026-11-12-conversation-review.md` |
| 会話の試験 2: あいまいな言い方と関係ない話題の会話の流れと、用語の点検 (依頼者の確認用) | `docs/logs/2026-11-12-conversation-review-2.md` |
| 会話の試験 3: 試験 2 で守られなかった決まりへの修正の確認 | `docs/logs/2026-11-12-conversation-review-3.md` |
| 古い状態で答えない決まりの確認 (利用者が途中で設定を変える場面) | `docs/logs/2026-11-12-state-change-check.md` |
| 回答と要約の言語の確認 (OBS の表示言語と利用者の言語の 4 通り) | `docs/logs/2026-11-12-language-check.md` |
| プラグイン自体への質問の確認と、指示文の変更後の場面 01-11 の再実行 | `docs/logs/2026-11-12-about-plugin-check.md` |
| 色ソースの追加と色の変更の確認 (場面 12 と 13) | `docs/logs/2026-11-12-color-source-check.md` |
| 応答の途中の TLS の再交渉で 10 秒を超える応答が失敗した件の切り分けと対策 | `docs/logs/2026-11-12-tls-renegotiation-timeout.md` |
| ストリーミングと長い一覧、色ソースの追加と削除の、ポータブル版の OBS での確認 (手順は `tools/obs-e2e/`) | `docs/logs/2026-11-12-streaming-e2e.md` |
| 日本語の文言の問題点 (OBS の訳との用語のずれ、文章の規約、yomiyasu の lint) | `docs/reports/2026-11-12-japanese-wording-review.md` |
