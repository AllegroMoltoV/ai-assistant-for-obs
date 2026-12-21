# OBSの操作とAIアクションの用語集

このリファレンスでは、OBSで使う名前と、AIアシスタントが提案する操作の意味を対応付ける。日本語と英語の列に画面の表示例を示す。識別子は文書内で概念を参照するために使う。`Proposal.` で始まる識別子だけが既存の翻訳キーに対応する。

[AIアクション](../how-to/actions.md)の保存と承認期間を1件ずつ選ぶ。

## 名前と用語の表記

- 利用者が付けた名前を日本語では「」、英語では “ ” で囲む。AIが作るアクション名にも同じ規則を使う。文中でアクション名全体を引用する場合、外側に『』または ‘ ’ を使う。
- シーン「休憩」とマイク「卓上」はこの例で使う名前。OBSが検出するのは配信画面のシーンの切り替えで、利用者の行動を名前から推測しない。シーン名が「待機」なら、条件、見出し、停止理由にも「待機」を使う。
- 名前がOBSの用語と同じ場合、種類を添える。表示先がプレビューで、シーン名も「プレビュー」の場合の例を `preview.sameName` に示す。
- 設定項目やボタンを引用するときも、項目名やボタンと分かる語を添える。名前に引用符が含まれていても元の文字を残す。区切りが曖昧になる場合、種類と名前を別々の欄に表示する。

## OBSの画面と操作対象

| 識別子 | 日本語 | English | 意味と表示の条件 |
| --- | --- | --- | --- |
| `scene` | シーン「休憩」 | Scene “Break” | 画面を構成するソースとその配置のまとまり。かぎ括弧の中にOBS上の名前を入れる。 |
| `preview` | プレビューに「休憩」を表示 | Show “Break” in Preview | スタジオモードで切り替え前の映像を確認する。配信画面を変えず、配信画面の切り替えを条件とするアクションも実行しない。 |
| `preview.sameName` | プレビューにシーン「プレビュー」を表示 | Show scene “Preview” in Preview | 引用符の中がシーン名。引用符の外のプレビューはOBSの表示先。 |
| `program` | 配信画面を「休憩」に切り替える | Switch the live stream to “Break” | 配信中に視聴者に届く映像。スタジオモードのプログラム画面に当たる。配信前の表示例は『プログラムをシーン「休憩」に切り替える』。配信を開始する操作を含まない。 |
| `transition` | フェードで切り替える | Switch with Fade | フェードはOBS標準のトランジションの種類。利用者が付けた名前を指定する場合の例はトランジション「暗転」。時間を指定できる場合に限り長さも示す。 |
| `profile` | プロファイル「録画用」に切り替える | Switch to profile “Recording” | 出力や映像などの設定のまとまり。複製すると使用中のプロファイルが複製先に変わる。承認画面に元の名前と複製先を示す。 |
| `collection` | シーンコレクション「ライブ」に切り替える | Switch to scene collection “Live” | シーンとソースなどのまとまり。切り替え前の提案をそのまま適用しない。 |
| `kind` | ソースの種類 | Source type | OBSで追加候補になる種類。種類の検出だけで追加や設定変更の可否を決めない。 |
| `source` | ソース「ロゴ」 | Source “Logo” | OBSに登録した映像や音声など。同じソースを複数のシーンで使うと設定変更が他のシーンにも及ぶ。 |
| `item` | シーン「休憩」のソース「ロゴ」を右上に移動 | Move source “Logo” to the top right in scene “Break” | そのシーン内の配置。位置や重なり順を変える。同じソースが複数ある場合、位置などで区別する。 |
| `scene.filter` | シーン「休憩」にフィルタを追加 | Add a filter to scene “Break” | シーン全体が対象。 |
| `source.filter` | ソース「カメラ」にフィルタを追加 | Add a filter to source “Camera” | 指定したソースが対象。フィルタの種類と適用順も示す。 |
| `audio file` | 音源 | Audio file | メディアソースが再生するローカルファイル。AIアクションの対象を確認するときに、ファイルの変更と読み取り失敗を区別する。 |
| `asset` | PNG画像、WAV音源 | PNG image, WAV audio | 利用者が端末で選んだ素材。追加するソースの名前とファイル名を区別する。 |
| `selection` | 選択番号 S1 | Selection S1 | ドックで選んだ素材や種類を現在の会話内で識別する番号。ソース名やファイルの場所を表さない。 |
| `inspect` | 設定を調べる | Inspect settings | AIが挙げた候補のうち、利用者が選んだ対象の設定情報を取得してAIに送る。変更の許可を含まない。 |
| `batch` | まとめて提案した変更 | Proposed changes | 追加と変更を組み合わせた1件の提案。対象と設定、配置、再生などの影響を読んでから承認する。 |
| `audio.input` | 音源「曲」に合わせて図形を動かす | Animate shapes to audio source “Song” | 図形が反応する音源。候補から消えた場合、別の音源や最終ミックスを使わずに停止する。 |

## 提案と承認

アクション名の例は『「休憩」に切り替えたらミュート』。配信画面がシーン「休憩」に切り替わることを条件に、マイク「卓上」をミュートする。

| 識別子 | 日本語 | English | 意味と表示の条件 |
| --- | --- | --- | --- |
| `Proposal.Approve` | 承認して適用 | Approve and apply | 表示された変更を一度適用する。反映が次の配信開始時になる設定では時期を併記する。 |
| `Proposal.Reject` | 拒否 | Reject | 提案を実行しない。実行中のアクションや配信を停止する操作を含まない。 |
| `restore` | 元に戻す | Undo | 同じ会話で適用した設定変更を提案単位で戻す依頼。変更前の値を端末内で参照し、改めて承認を求める。削除した項目の復元には使えない。 |
| `actions` | AIアクション | AI Actions | 機能名。個々の条件と動作の組み合わせを「アクション」と呼ぶ。 |
| `intro` | やってほしいことを伝えると、AIが実行条件と動作を提案します。承認後は、条件を満たすたびにこのPCで自動実行します。 | Describe what you want to do. AI suggests when to act and what to do. Once you approve, the action runs on this PC whenever the condition is met. | 初回の説明。承認後の実行にAIとの通信は不要。 |
| `create` | アクションを作成 | Create action | 依頼から条件と動作を組み立てる。作成だけで実行を許可しない。 |
| `saved` | 保存したアクション | Saved actions | 保存済みの各項目に付くメニュー。実行の許可と保存の有無を分けて示す。 |
| `save` | アクションを保存 | Save action | 条件と操作を後の配信でも使えるように残す。保存だけで実行を許可しない。 |
| `arm` | アクションを承認 | Approve action | 選んだ期間中、条件を満たすたびに操作を許可する。承認ボタンと、すぐに設定を変えるボタンを区別する。 |
| `stop` | アクションを停止 | Stop action | 配信中に押すとその配信分を止める。配信前に押すと待機を取り消し、保存済みのアクションを無効にする。配信を続け、すでに適用したミュートなどを維持する。 |
| `disable` | 無効にする | Disable | 保存内容を残して実行と継続承認を止める。再起動後も無効。 |
| `revoke` | 次の配信以降は毎回承認を求める | Require approval for every stream starting with the next one | 保存した設定を残し、次の配信以降のすべての配信で改めて承認を求める。現在の実行を止める操作と区別する。 |
| `history` | 実行履歴 | Run history | このアクションの実行時刻を新しい順に表示する。 |
| `delete` | 保存したアクションを削除 | Delete saved action | 保存した条件と操作、許可を削除する。OBSのシーンやソースを残す。 |

## 承認前の表示例

日本語の例ではシーン「休憩」とマイク「卓上」を使う。英語の例では別の環境でシーン “Break” とマイク “Desk” を使う。マイク名はOBSのソース名を指す。接続先の機器を変更してもソース名が同じ場合がある。実際の表示では言語を切り替えても利用者が付けた名前を翻訳しない。

| 識別子 | 日本語 | English | 意味と表示の条件 |
| --- | --- | --- | --- |
| `before` | 配信前・「休憩」に切り替えたらミュート | Before streaming · Mute on switch to “Break” | 配信開始前に承認する場合の見出し。 |
| `live` | 配信中・「休憩」に切り替えたらミュート | Streaming · Mute on switch to “Break” | 配信中に承認する場合の見出し。 |
| `trigger` | 配信画面がシーン「休憩」に切り替わるたびに、マイク「卓上」をミュートします。 | Each time the live stream switches to scene “Break”, mute the “Desk” mic. | 切り替えの完了が条件。承認時にすでに「休憩」なら、次に「休憩」へ切り替わるまで待つ。 |
| `impact` | このマイクの音が配信に入らなくなります。 | Viewers will no longer hear this mic. | 配信音声への影響。録画にも届く音声なら録画への影響も示す。 |
| `limit` | 「休憩」から別のシーンに切り替えても、自動でミュートを解除しません。 | This action won’t unmute the mic when you switch from “Break” to another scene. | ミュート解除を許可に含めない。 |
| `duration` | アクションの保存と承認期間 | Saving and approval duration | アクションごとに次の3方式から選ぶ。既定で保存し、配信ごとに承認を求める。 |

### アクションの承認期間

「次の配信だけ」は直後の1配信に限る。英語の “every later stream” は、その基準となる配信を終えた後のすべての配信を指す。配信開始の完了から停止までを1配信と数える。開始の失敗で許可を消費しない。配信前の未保存の承認もOBS終了で失効する。シーンを何度切り替えても同じ配信に含める。

| 識別子 | 日本語 | English | 意味と表示の条件 |
| --- | --- | --- | --- |
| `before.1` | 次の配信だけ使う。保存しない。 | Use for the next stream only. Don’t save. | 配信前。次の配信が終わると許可も終了。 |
| `live.1` | 今の配信だけ使う。保存しない。 | Use for this stream only. Don’t save. | 配信中。今の配信が終わると許可も終了。 |
| `before.2` | 保存して、次の配信で使う。その後は配信のたびに承認を求める。 | Save and use for the next stream. Ask for approval on every stream after that. | 配信前。次の配信分をここで承認する。 |
| `live.2` | 保存して、今の配信で使う。次の配信以降は毎回承認を求める。 | Save and use for this stream. Ask for approval on every stream after this one. | 配信中。次の配信分の承認を含まない。 |
| `before.3` | 保存して、次の配信で使う。シーン「休憩」と音声ソース「卓上」の接続先が同じなら、その後のすべての配信で再承認を省く。 | Save and use for the next stream. Use on every later stream without asking again while the “Break” scene and the mic connected to “Desk” stay the same. | 配信前。利用者が明示的に選ぶ。 |
| `live.3` | 保存して、今の配信で使う。シーン「休憩」と音声ソース「卓上」の接続先が同じなら、次の配信以降も毎回、再承認を省く。 | Save and use for this stream. Use on every later stream without asking again while the “Break” scene and the mic connected to “Desk” stay the same. | 配信中。利用者が明示的に選ぶ。 |

「同じ」の判定には承認したシーンと実際に接続したマイクを使う。同じ名前で作り直したシーンや、同じ名前の別の機器を含めない。操作の編集やシーンコレクションの切り替え後にも照合する。無関係なソース「ロゴ」の移動やミュートのオン・オフだけで再承認を求めない。

## 停止理由と再開

| 識別子 | 日本語 | English | 意味と表示の条件 |
| --- | --- | --- | --- |
| `paused` | 停止したアクション | Stopped action | 影響を受けたアクションだけが停止。配信や他のアクションを止めない。 |
| `action.name` | 「休憩」に切り替えたらミュート | Mute on switch to “Break” | 停止したアクションの名前を見出しの下に表示する。 |
| `changed` | 「卓上」の接続先が別のマイクに変わりました。 | The “Desk” audio source now uses a different mic. | 別の機器と判明した場合。別の機器を使う場合は新しいアクションの依頼を案内する。元の機器に戻すと再承認できる。 |
| `unknown` | 「卓上」の接続先が以前と同じマイクだと確認できません。 | We can’t verify that the “Desk” audio source still uses the same mic. | 同一性を判定できない場合。機器の変更を断定しない。 |
| `missing` | 音声ソース「卓上」が見つかりません。 | Audio source “Desk” wasn’t found. | 指定したソースが存在しない場合。別のマイクを自動で選ばない。 |
| `needs` | 承認待ち | Awaiting approval | 「保存したアクション」→「アクションを承認」で1配信分の実行を許可する。 |

## 表示の参照先

- OBS固有の名称はOBSの表示言語に合わせる。利用者が付けた名前をそのまま文字列として表示する。内部の識別子を停止理由に使わない。
- 既存の表示文は[日本語](../../data/locale/ja-JP.ini)と[英語](../../data/locale/en-US.ini)を参照する。提案の状態は[提案の定義](../../src/core/proposals.h)を参照する。画面、ヘルプ、AIの説明で同じ操作に同じ意味を使う。
