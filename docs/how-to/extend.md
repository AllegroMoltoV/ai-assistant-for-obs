# 読み取り操作を追加する

例として、シーン名を送らずに現在のシーンコレクションのシーン数だけを返す操作を追加します。以下の識別子は改造例です。変更前のプラグインには含まれません。

## 変更範囲を決める

[用語集](../reference/terms.md)でシーンとソースを区別し、[許可の設計](../explanation/permissions.md)で読み取りの範囲を確認します。操作名を`get_scene_count`、引数を空のオブジェクト、返す値を`{"count":3}`の形式にします。数値は現在のシーン数です。シーン内のソースやグループを数えません。

## 実装する

1. [名前の定義](../../src/core/tool-definitions.h)に`kToolSceneCount`を追加します。[関数一覧](../../src/core/tool-definitions.cpp)の`function_tools()`で`kToolGetObsStatus`を参考に、`ToolKind::Read`、用途の説明、`object_schema(json::object())`を登録します。
2. [実行先](../../src/obs-tool-host.cpp)の`run_read_tool`にある空引数の検査を通った後に分岐します。`obs_frontend_source_list list{};`を用意し、`obs_frontend_get_scenes(&list)`を呼び、`list.sources.num`を変数にコピーします。`obs_frontend_source_list_free(&list)`で参照を解放し、`nlohmann::json{{"count", count}}.dump()`を返します。
3. [AIへの指示](../../src/core/instructions.cpp)に、件数だけを聞かれた場合にこの操作だけを使う指示を追加します。シーン操作で先に一覧を取得する指示から、件数だけの質問を除きます。
4. ドックに表示する名前を`Tool.get_scene_count`として[日本語](../../data/locale/ja-JP.ini)と[英語](../../data/locale/en-US.ini)の両方に追加します。表示例は「シーン数」と「Scene count」です。
5. [コア試験](../../tests/core-tests.cpp)で読み取り分類、引数なし、余分な引数の禁止を確認します。[操作の対応表](../reference/operations.md)に権限、取得範囲、実装を加えます。

## ビルドして検証する

[READMEのビルド手順](../../README.md)に沿ってテストを有効にし、ビルドとCTestを実行します。通常使うOBSに上書きせず、試験用のポータブル版を閉じた状態でビルドしたプラグインと翻訳を配置します。起動後にシーンを2つ用意し、片方にソースを複数置きます。

`missing in ja-JP.ini: Tool.get_scene_count`と表示された場合は、日本語の翻訳ファイルにあるキーを確認します。`en-US.ini`の場合は英語の翻訳ファイルを確認します。

ドックで新しい会話を始め、「シーンの数だけ教えて」と依頼します。「回答用のデータを見る」を開き、結果が件数だけであることを確認します。シーンを1つ増やして同じ質問を送り、件数が1増えることを確かめます。変更の承認画面は出ません。実モデルを使う場合、質問と取得結果がOpenAIに送られます。

件数だけを返す操作を追加しても、AIが一覧を取得する操作を選ぶ可能性があります。検証ではツールの選択と取得結果を両方確認してください。以前の会話や質問文に含まれる名前も送信対象です。

## 書き込みを伴う操作

OBSを変更する処理を読み取りの分岐に置くと、承認を経ずに実行されます。書き込みには`ToolKind::Operation`を使い、[セッション](../../src/core/session.cpp)で引数を検証 → 実行用の提案を作成 → [ドック](../../src/dock.cpp)で承認 → 実行直前に対象と出力状態を再照合 → 結果を取得の順に進めます。[提案の記録](../../src/core/proposals.cpp)から送る情報とローカルに残す情報を分けます。拒否、対象の差し替え、途中失敗時の実出力も試験します。
