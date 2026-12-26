# AI Assistant for OBS Studio / OBS Studio 向け AI アシスタント

[![a11v lab](https://a11v.dev/badge.svg)](https://a11v.dev/ai-assistant-for-obs)

[English](#english) | [日本語](#日本語)

![The AI assistant is asked to add a background, and the source is added after the proposal is approved / AI アシスタントに背景の追加を頼み、提案を承認して追加される様子](.soko-kun/image.gif)

## English

> [Download the latest release for Windows x64](https://github.com/AllegroMoltoV/ai-assistant-for-obs/releases/latest). Choose the file ending in `-windows-x64.zip`.

Also listed on [Plugin Soko-kun](https://soko-kun.a11v.dev/plugins/allegromoltov/ai-assistant-for-obs?lang=en).

An OBS Studio dock plugin where you can talk to an AI assistant about streaming problems. The assistant reads the OBS state and log, searches the web, and explains the cause. Problems that can be fixed inside OBS are fixed on the spot after you approve the change.

> This plugin is free. However, OpenAI API usage is billed separately to your own OpenAI account, and you need an OpenAI API key that you issue yourself. OpenAI API usage is made with your own account and at your own responsibility. See [Responsibility and no warranty](#responsibility-and-no-warranty).

### Background

When streamers run into problems in OBS Studio such as "nothing shows up", "no sound", or "the video stutters", they often cannot put the cause into words. This plugin is a partner that helps you reach the cause through a conversation, even if you cannot describe the problem well. The conversation screen and flow follow the screens and flows published by AI chat products for developers.

### Features

- Start a consultation just by picking one of seven common problems shown in an empty conversation: nothing shows up, no game or PC audio, no microphone audio, doubled audio or echo, stuttering video, dropped streams or frames, and microphone noise
- The assistant reads the OBS state and statistics, scenes and sources, source details, and the last 300 lines of the OBS log, and asks follow-up questions to narrow down the cause
- When it searches the web for known issues, the answer includes links to the sources
- Answers are displayed as they arrive
- The assistant proposes changes to OBS settings and adds the filters and sources listed below. Each proposal shows the values before and after the change, and is applied only when you approve it
- To revert a settings change, ask the assistant in the same conversation. Switching profiles or scene collections or editing their lists invalidates earlier restore data.
- A help window lists what the assistant can and cannot do
- A gauge next to the input box shows the conversation length. From about 50%, a button to summarize the conversation and start a new one appears
- Expand a tool result in the conversation to see the content prepared for the answer. This view is not a log of moderation requests
- The dock is available in English and Japanese. The assistant answers in the OBS display language, or in the language you write in

| | |
| --- | --- |
| What it can do | Investigate and explain the cause, search the web, change settings inside OBS, add noise suppression, gain, compressor, and crop/pad filters and application audio capture, browser, and color sources, delete the filters and sources it added, guide you through fixes outside OBS |
| What it cannot do | Delete scenes or sources and filters you created, start or stop streaming, recording, the replay buffer, or the virtual camera, operate anything outside OBS, save conversations, answer topics unrelated to OBS and streaming |

Ask for an AI Action such as “Mute ‘Desk’ whenever Program switches to ‘Break’.” Review the condition and choose Approve action. Each new entry can mute an audio source, start a dock notification timer or switch Program to a specific scene. Leaving cancels the timer. By default the plugin saves the action and asks for approval each stream. You can also choose one stream without saving or explicitly approve every later stream while the targets match. Unsaved approval expires on OBS exit. Use Saved actions to approve, disable, revoke future approval or delete. Actions run locally even after clearing the conversation. Use Stop action in the dock. Stopping does not unmute audio.

With outputs stopped, you can duplicate the current profile and switch to its copy, or switch to an existing profile or scene collection. A copy may include credentials. Switching invalidates earlier proposals and selections.

With all outputs stopped, you can create an empty scene, switch Program, change Preview in Studio Mode, or select an existing scene transition and adjust its duration when supported. The assistant asks before applying a proposal. Transition settings persist across switches.

Describe the layout or audio changes you want in an existing scene. Review the suggested [sources and filters](docs/how-to/select-inputs.md) together. Selecting “Inspect settings” lets the assistant read settings for those items. Stop active outputs and review the proposed additions, settings and positions before approving them together. Local files require your selection. Playback may start. Recording and streaming stay off.

You can ask which source and filter types OBS has registered. The seven types above are available directly. To try another installed type or add a local PNG or WAV file, stop active outputs and use `+` next to Send. Select a type or file, describe the destination scene or source in the same message, and review the proposal. Selections expire when you start a new conversation or change profiles, scene collections or their lists. Inspecting properties runs code from the selected plugin. Some types require manual setup, including device selection. A browser source can use an HTTP or HTTPS URL with your approval. The assistant waits for the OBS browser to start before adding the source. Select Reject to cancel while waiting. If the browser panel API is unavailable or incompatible, add or remove the source in OBS.

The assistant checks the target and its previous value again before applying a change. If OBS has changed, review a fresh proposal. Deletion requires a matching identity saved in the item's private settings. Remove older items without that identity manually in OBS. When you ask it to delete something you created, it suggests hiding, disabling, or muting instead. Output and video settings are not changed while streaming, recording, the replay buffer, or the virtual camera is active.

### Requirements

- A Windows x64 PC and OBS Studio 33 or later
- An OpenAI API key. Issue one on [the OpenAI API keys page](https://platform.openai.com/api-keys). You also need to set up billing for API usage

### Cost

OpenAI API usage is billed to your OpenAI account. The author of the plugin receives no fees. The plugin uses `gpt-6.1-terra` (reasoning effort low) for conversations and web searches. Check the latest prices on [the OpenAI pricing page](https://developers.openai.com/api/docs/pricing). In the author's tests of the seven common problems, one consultation cost about 0.012 USD on average and about 0.055 USD at most. Most of the cost comes from web searches.

### Data sent and data not stored

- The assistant contacts `api.openai.com` when you send a message, select a suggested question or request a summary. It can continue the conversation after you select items to inspect, approve a proposal or reject it
- To answer, your messages and the OBS state, settings, and log that the assistant reads are sent to OpenAI. The settings include profile, scene collection, scene, transition, and source names, text source contents, registered type IDs, and browser source URLs. Recognized local paths are masked. Free text can still contain sensitive information
- Images and video are not sent
- The assistant sends your messages and tool results to OpenAI for moderation. It replaces flagged content before requesting an answer. If the check fails, it stops before the next request for an answer or summary
- Secrets such as stream keys, keys in stream URLs, query string values, passwords, and tokens are masked before sending
- Requests to the Responses API include `store: false`
- Conversations are not saved to files. Conversation text and the API key are not written to the OBS log or the plugin log
- AI Actions that mute local media require a fixed NTFS drive. If the file changes or cannot be verified, the action stops. Create a new action for a replacement file.
- Saved AI Actions use Windows DPAPI in the plugin’s `actions` folder. Records include the rule, target identifiers and approval state. They exclude chat messages, execution history and the API key.
- The API key is encrypted with Windows DPAPI and stored in `%APPDATA%\obs-studio\plugin_config\ai-assistant-for-obs\`

### Responsibility and no warranty

- This plugin calls the OpenAI API with an API key you issued yourself. OpenAI API usage is made with your own account, and complying with the OpenAI terms and usage policies is your responsibility
- If scene or source names, text source contents, or file names contain content that violates the OpenAI usage policies, that content is sent to OpenAI
- This plugin is provided under GPL-2.0 without warranty. The author is not liable for any damage caused by using it. Answers and proposals may contain mistakes. Check the values before and after a change before you approve it

### Platforms

| OS | Distribution | Verified |
| --- | --- | --- |
| Windows x64 | Release ZIP or local build | Tested the v1.1.0 ZIP with portable OBS Studio 33.0.3, including an upgrade from v1.0.5 and a rollback to v1.0.5 |
| macOS, Linux | Not distributed | Only the GitHub Actions builds are checked. The plugin cannot be used on macOS and Linux because saving the API key is supported only on Windows |

### Verify the download

Before extracting the download, calculate its SHA-256 hash. In PowerShell, run `Get-FileHash -Algorithm SHA256 -LiteralPath "path to the file"` with the actual file path. Use the file only if the hash matches the value after `sha256:` for the same filename and version on GitHub Releases.

### Installation

1. Open the [latest release](https://github.com/AllegroMoltoV/ai-assistant-for-obs/releases/latest). Under Assets, download the file ending in `-windows-x64.zip`.
2. Quit OBS Studio and extract the ZIP.
3. Type `%PROGRAMDATA%` in the File Explorer address bar, then open `obs-studio` and `plugins`. Create the folders if they do not exist.
4. Copy the `ai-assistant-for-obs` folder from the ZIP into that `plugins` folder. If Windows asks for administrator permission, allow it.

### Usage

1. Start OBS Studio and show "AI Assistant" from the Docks menu.
2. Open "Settings" in the dock, enter your OpenAI API key, and press "Save". When "Status: saved" appears, you are ready.
3. Describe your problem in the input box and press "Send", or press one of the problems shown in an empty conversation. Enter sends, and Shift+Enter inserts a new line.
4. The assistant reads the OBS state and explains the cause and how to fix it.
5. Setting changes and filter and source additions and deletions are shown as proposals. Check the values before and after, then press "Approve and apply" or "Reject".
6. Press "New chat" to start another consultation. The "?" button opens the help window.

See the [documentation index](docs/INDEX.md) for the first exercise, permission model and developer guide in Japanese. Build instructions follow in the Japanese section.

## 日本語

> [最新版をダウンロード（Windows x64）](https://github.com/AllegroMoltoV/ai-assistant-for-obs/releases/latest)。ファイル名が`-windows-x64.zip`で終わるものを選んでください。

[配信プラグイン倉庫くん](https://soko-kun.a11v.dev/plugins/allegromoltov/ai-assistant-for-obs) にも掲載しています。

配信のトラブルを、OBS Studio のドックのチャットで相談できるプラグインです。AI アシスタントが OBS の状態とログを読み、Web を調べて原因を説明します。OBS の中で直せるものは、利用者の承認を得てその場で直します。

> このプラグインは無料です。ただし、OpenAI API の利用料金は、利用者ご自身の OpenAI アカウントに別途請求されます。利用には、ご自身で発行した OpenAI の API キーが必要です。OpenAI API の利用は、利用者ご自身のアカウントと責任で行います。詳しくは「[利用者の責任と無保証](#利用者の責任と無保証)」を参照してください。

### 背景

配信者は、OBS Studio で「映らない」「音が入らない」「カクつく」といったトラブルに出会っても、原因を自分で言葉にできないことが多くあります。このプラグインは、うまく言葉にできなくても、会話を通じて原因にたどり着けるようにするための相談相手です。会話の画面と操作の流れは、開発者向けの AI のチャットの製品で公開されている画面と操作の流れを手本にしています。

### 主な機能

- 空の会話に置いた候補から選ぶだけで相談を始められます。候補は次の 7 つです。
  - 画面が映らない
  - ゲームや PC の音が入らない
  - マイクの声が入らない
  - 音が二重になる・エコーがかかる
  - 映像がカクつく
  - 配信が切れる・フレームがドロップする
  - マイクのノイズが気になる
- AI アシスタントは、OBS の状態と統計、シーンとソース、ソースの詳細、OBS のログの末尾 300 行を読み、足りない点を聞き返しながら原因を絞り込みます
- 既知の問題を Web で調べたときは、回答に出典のリンクを付けます
- 回答は、届いた分から順に表示します。最初の文が届くまでと、AI アシスタントが OBS の状態を読んでいる間は、考えています… と表示します
- OBS の中の設定の変更と、下の表に挙げた種類のフィルタとソースの追加を提案します。提案では変更の前と後の値を示し、利用者が承認したときだけ適用します。出力の設定の提案では、変更が反映される時期も示します
- 設定を元に戻すときは、同じ会話で復元を依頼します。プロファイルやシーンコレクションの切り替えと一覧の変更で、それ以前の復元情報が無効になります。復元情報をファイルに保存しません
- 空の会話の画面に、できることとできないことを整理したヘルプを表示します。会話の途中でも「?」のボタンで、同じヘルプを別の窓に出せます
- 入力欄の横のゲージで、会話の長さを確かめられます。10% ずつのブロックが溜まり、50%・70%・90% で色が変わります。ゲージにマウスを重ねると、説明と残りの割合が出ます。長くなると段階ごとに知らせ、約 50% からは「会話を要約し新規会話を開始」のボタンを出します。上限の手前では送信を止めます
- 会話の中でツールの結果を開くと、回答用に用意した内容を確認できます。検査用の送信履歴は表示しません
- 日本語と英語の表示に対応しています。AI アシスタントは OBS の表示言語で答え、利用者が別の言語で書いたときはその言語で答えます
- このプラグイン自体の使い方や料金、送るデータについての質問にも答えます

#### できることとできないこと

| 区分 | 内容 |
| --- | --- |
| できること | 原因の調査と説明、Web の調査、OBS の中の設定の変更、ノイズ抑制・ゲイン・コンプレッサー・クロップ/パッドのフィルタとアプリケーション音声キャプチャ・ブラウザソース・色ソースの追加、AI アシスタントが追加したフィルタとソースの削除、OBS の外の直し方の案内 |
| できないこと | シーンと、利用者が作ったソース・フィルタの削除、配信・録画・リプレイバッファ・仮想カメラの開始と停止、OBS の外の操作、会話の保存、OBS と配信に関係ない話題への回答 |

[AIアクション](docs/how-to/actions.md)で『配信画面がシーン「休憩」に切り替わったらマイク「卓上」をミュートして』のように依頼できます。時間を指定した通知やシーン切り替えにも対応します。既定でアクションを保存し、配信ごとに承認を求めます。保存しない設定や、対象が同じ間だけ次の配信以降も毎回再承認を省く設定も選べます。承認後にこのPCで実行します。会話を消しても動作が続きます。配信中に「アクションを停止」を押すと、その配信分を止められます。

出力停止中に[プロファイルの複製やシーンコレクションの切り替え](docs/how-to/switch-setups.md)を依頼できます。複製すると使用中のプロファイルが複製先に変わります。認証情報も複製される場合があります。

出力を停止すると、[シーンの作成と切り替え](docs/how-to/prepare-scenes.md)、シーントランジションの選択と時間変更を依頼できます。スタジオモードでプレビューだけを変更することもできます。

作りたい画面や音の調整内容を伝えてください。[候補の一覧](docs/how-to/select-inputs.md)で「設定を調べる」を押すと、選んだ対象の設定情報をAIに送ります。配信や録画などを停止すると、既存シーンへの追加や設定変更、配置をまとめて承認できます。音源の再生が始まる場合があります。配信や録画は開始しません。

OBSに登録されたソースとフィルタの種類をAIアシスタントに尋ねられます。上記の7種類に加えて、ドックの「＋」で選んだ種類やPNG画像、WAV音源の追加を提案できます。[素材とプラグインを選ぶ手順](docs/how-to/select-inputs.md)を参照してください。機器を選ぶときはOBSの設定画面を使ってください。ブラウザソースのURLには承認後にHTTPまたはHTTPSのアドレスを設定できます。ブラウザの起動が完了するとソースを追加します。起動中に「拒否」を押すと追加を中止できます。対応するブラウザパネルAPIが使えない場合はOBSで追加・削除してください。

AIアシスタントは適用直前に対象と変更前の値を照合します。対象や値が変わった場合は、改めて提案を依頼してください。削除には追加時に記録した識別情報が必要です。識別情報のない旧版の項目を削除するときはOBSで操作してください。

利用者が作ったものの削除を頼まれたときは、代わりに非表示・無効・ミュートを提案します。削除は取り消せません。出力と映像の設定は、配信・録画・リプレイバッファ・仮想カメラのいずれかが動作している間は変えません。映像エンコーダのように、プラグインから反映できない出力の設定は、OBS の設定画面での手順を案内します。

### 必要なもの

- Windows x64 の PC と OBS Studio 33 以降
- OpenAI の API キー。[OpenAI の API キーのページ](https://platform.openai.com/api-keys) で発行してください。API の利用料金の支払いの設定も必要です

### 費用

OpenAI API の利用料金は、利用者の OpenAI アカウントに請求されます。プラグインの作者は料金を受け取りません。

使うモデルと、2026-11-12 時点の公式の単価は次のとおりです。最新の単価は [OpenAI の料金のページ](https://developers.openai.com/api/docs/pricing) で確認してください。

| 用途 | モデル | 単価 |
| --- | --- | --- |
| 相談の会話 | gpt-6.1-terra (推論の強さ low) | 100 万トークンあたり入力 1 米ドル、キャッシュの入力 0.05 米ドル、出力 5 米ドル |
| Web 検索 | 同上 | 1 回あたり 0.01 米ドルと、取り込んだ内容のトークンの料金 |

作者の試験では、7 つの症状の相談の 1 回あたりの料金は、平均で約 0.012 米ドル、最大で約 0.055 米ドルでした。最大の相談は Web 検索を 3 回使ったものです。料金の大半は Web 検索の料金です。試験の詳細は `docs/reports/2026-11-12-model-comparison.md` にあります。

### 送信するデータと保存しないもの

- メッセージの送信、質問例の選択、会話の要約で`api.openai.com`と通信します。設定を調べる対象の選択や提案の承認・拒否の後にも、回答を続けるために通信します
- 相談に答えるため、利用者の発言と、AI アシスタントが読んだ OBS の状態・設定・ログを OpenAI に送ります。設定には、プロファイル、シーンコレクション、シーン、トランジション、ソースの名前、テキストソースの本文、登録された種類のID、ブラウザソースのURLが含まれます。検出したローカルパスを伏せます。自由に入力した文章に個人情報が残る場合があります
- 画像や映像は送りません
- 利用者の発言とツールの結果を検査のためにOpenAIに送ります。検査で問題を指摘された内容を代替文に置き換えてから回答を求めます。検査結果を取得できない場合は、次の回答や要約を求めずに処理を止めます
- ストリームキー、配信の URL に含まれるキー、URL のクエリ文字列の値、パスワードやトークンのような秘匿情報は、送る前に伏せます
- Responses APIへの要求には、応答の保存を無効にする `store: false` を付けています
- 会話の履歴をファイルに保存しません。OBS のログとプラグインのログにも、会話の本文と API キーを書きません
- ローカル音源をミュートするAIアクションには、NTFS形式の固定ドライブが必要です。音源が変わったときや照合できないときに、そのアクションが止まります。差し替え後の音源には新しいアクションを依頼してください。
- 保存したAIアクションをWindowsのDPAPIで保護し、プラグイン設定フォルダーの`actions`に保存します。保存内容は条件、操作、対象の識別情報、承認状態です。会話、実行履歴、APIキーを含めません
- API キーは、Windows の DPAPI で暗号化して `%APPDATA%\obs-studio\plugin_config\ai-assistant-for-obs\` に保存します

### 利用者の責任と無保証

- このプラグインは、利用者が自分で発行した OpenAI の API キーで、OpenAI API を呼び出します。OpenAI API の利用は利用者ご自身のアカウントで行われ、OpenAI の利用規約と利用ポリシーの順守は利用者の責任です
- OBS のシーンやソースの名前、テキストソースの本文、ファイルの名前に、OpenAI の利用ポリシーに反する内容が含まれていると、その内容が OpenAI に送られます
- このプラグインは GPL-2.0 のもとで無保証で提供されます。プラグインの利用によって生じた損害について、作者は責任を負いません。AI アシスタントの回答と提案には誤りが含まれることがあります。提案を承認する前に、変更の前と後の値を確かめてください

### 対応環境と配布

| OS | 配布の方法 | 確認の範囲 |
| --- | --- | --- |
| Windows x64 | 公開版のZIP、ローカルビルド | ポータブル版のOBS Studio 33.0.3でv1.1.0のZIPを検証。v1.0.5からの更新とv1.0.5への復旧も確認 |
| macOS、Linux | 配布しない | GitHub Actions でビルドが通ることだけを確かめます。API キーの保存が Windows だけに対応しているため、macOS と Linux の OBS ではこのプラグインを使えません |

### 配布ファイルの確認

展開前に、ダウンロードしたファイルのSHA-256を計算します。WindowsのPowerShellでは、`Get-FileHash -Algorithm SHA256 -LiteralPath "ファイルのパス"`の引数に実際のパスを指定します。GitHub Releasesで同じバージョン、同じファイル名の`sha256:`に続く値と照合し、一致したファイルだけを使ってください。

### インストール

1. [最新版の公開ページ](https://github.com/AllegroMoltoV/ai-assistant-for-obs/releases/latest)を開き、「Assets」からファイル名が`-windows-x64.zip`で終わるものをダウンロードしてください。
2. OBS Studio を終了し、ZIP を展開してください。
3. エクスプローラーのアドレス欄に `%PROGRAMDATA%` と入力して開き、`obs-studio`、`plugins` の順にフォルダーを開いてください。フォルダーが無い場合は、同じ名前で作ってください。
4. ZIP の中の `ai-assistant-for-obs` フォルダーを、その `plugins` フォルダーへコピーしてください。Windows から管理者の許可を求められた場合は、許可して続けてください。

```text
C:\ProgramData\obs-studio\plugins\
└─ ai-assistant-for-obs\
   ├─ ai-assistant-for-obs.dll
   ├─ ai-assistant-for-obs.pdb
   └─ data\
      ├─ licenses\
      └─ locale\
```

`ProgramData` は隠しフォルダーです。アドレス欄にパスを入力すると、隠しフォルダーの表示の設定を変えずに開けます。`ai-assistant-for-obs` フォルダーを二重に作らないでください。

### 使い方

1. OBS Studio を起動し、メニューの「ドック」から「AIアシスタント」を表示してください。
2. ドックの「設定」を開き、OpenAI の API キーを入力して「保存」を押してください。「状態: 保存済み」と表示されれば準備は完了です。
3. 困っていることを入力欄に書いて「送信」を押すか、空の会話に出ている候補のボタンを押してください。Enter で送信し、Shift+Enter で改行します。
4. AI アシスタントが OBS の状態を読み、原因と直し方を説明します。回答は届いた分から順に表示します。
5. 設定の変更や、フィルタとソースの追加と削除は、提案として表示されます。変更の前と後の値を確かめ、「承認して適用」か「拒否」を押してください。
6. 別の相談を始めるときは「新しい会話」を押してください。「?」のボタンで、できることとできないことを別の窓に出せます。

入力欄の横のゲージは、会話の長さです。マウスを重ねると、残りの割合が出ます。約 50% を超えると「会話を要約し新規会話を開始」のボタンが出ます。

### 内容物

| パス | 内容 |
| --- | --- |
| `src/` | プラグイン本体。OBS とつなぐ層、通信、ドックの画面 |
| `src/core/` | libobs に依存しない層。ツールの定義、秘匿情報を伏せる処理、提案と承認と実行の記録、会話の制御。単体テストの対象 |
| `tests/` | 単体テスト |
| `tools/` | 開発用の道具。モデルの比較と会話の試験 (`model-eval`)、ドックの画面の検査 (`dock-preview`)、ポータブル版の OBS での動作の確認 (`obs-e2e`) |
| `data/locale/` | 画面の文言 |
| `docs/` | 調査レポートと記録。索引は `docs/INDEX.md` |

[文書索引](docs/INDEX.md)から、色ソースの入門、操作の追加方法、権限の設計と試験を参照できます。

### ソースからのビルド

依存ライブラリは [obs-plugintemplate](https://github.com/obsproject/obs-plugintemplate) の仕組みで自動的に取得します。Windows では Visual Studio 2026 と CMake 3.28 以降が必要です。

```powershell
cmake --preset windows-x64 -DAIA_BUILD_TESTS=ON
cmake --build --preset windows-x64 --config RelWithDebInfo
ctest --test-dir build_x64 -C RelWithDebInfo --output-on-failure
```

ビルドの直後に OBS のプラグインのフォルダーへ配置する `ENABLE_POST_BUILD_INSTALL` は、既定で OFF です。導入先の `%PROGRAMDATA%\obs-studio\plugins\` はほかのプラグインと共有のため、実機で確かめるときだけ ON にします。

#### 依存ライブラリ

- [nlohmann/json](https://github.com/nlohmann/json) v3.12.0 (MIT License)。ライセンス文は `data/licenses/` にあります
- libcurl。OBS Studio に同梱されたものを使います

## AI 利用開示 / AI Disclosure

### 日本語

このプラグインの制作では、Anthropic Claude Code を、要件の調査、ソースコードとビルドの設定の作成、テスト、文書の作成を含むほぼすべての工程で使用しています。ロゴは、Claude Code が SVG で作った 3 つの案から作者が選んだものです。原本は [logo.svg](docs/images/logo.svg) です。

### English

Anthropic Claude Code is used for almost the entire development process, including requirements research, source code, build configuration, tests, and documentation. The logo was chosen by the author from three SVG proposals created by Claude Code. The [SVG source](docs/images/logo.svg) is included in the repository.

## 更新情報

### v1.1.1

- [プロファイルの切り替え](docs/how-to/switch-setups.md)でOBSの再起動を見送ったとき、音声設定の反映に再起動が必要なことをドックに表示します。
- [改造手順](docs/how-to/extend.md)に、シーン数だけを返す操作の結果と、会話履歴を含む送信内容を区別して確認するテスト例を追加しました。

When you postpone a restart after switching profiles, the dock now tells you if the new audio settings still require a restart. The [extension guide](docs/how-to/extend.md) includes a test that distinguishes a scene count from the full request sent to the model.

### [v1.1.0](https://github.com/AllegroMoltoV/ai-assistant-for-obs/releases/tag/v1.1.0)

- OBSに登録された種類から候補を選び、設定の取得と変更を別々に確認できます。複数のソース、フィルタ、配置をまとめて提案できます。
- 出力停止中にシーン、トランジション、プロファイル、シーンコレクションを操作できます。
- 配信中に実行するAIアクションを承認し、保存方法と承認期間を選べます。

### v1.0.5

- 配信プラグイン倉庫くんの宣言ファイル (.soko-kun/config.json) に、料金と利用の条件の申告を足しました。有料の機能は無く、利用には OpenAI API の契約が別に要ること、同梱の素材に利用の制限が無いこと、支援のページ (GitHub Sponsors) を申告します。プラグインの動作は v1.0.4 と同じです。

### v1.0.4

- 配信プラグイン倉庫くんに表示名と載せる OS を伝える宣言ファイル (.soko-kun/config.json) を足しました。macOS と Linux の配布物は動作を確かめていないため、倉庫くんには Windows の配布物だけを載せます。プラグインの動作は v1.0.3 と同じです。

### v1.0.3

- macOS と Linux 向けの配布物を出さないようにしました。このプラグインは API キーの保存が Windows だけに対応しており、macOS と Linux では使えません。v1.0.2 のリリースには CI が作った macOS と Linux の配布物が含まれますが、使えません。プラグインの動作は v1.0.2 と同じです。

### v1.0.2

- リリースの配布物にビルドの来歴の証明 (GitHub Artifact Attestation) を付けるようにしました。プラグインの動作は v1.0.1 と同じです。

### v1.0.1

- 配信プラグイン倉庫くんの説明の画像を、OBS の画面全体が映るものに差し替えました。プラグインの動作は v1.0.0 と同じです

### v1.0.0

- 最初の公開です

---

## License

GPL-2.0 (same as OBS Studio)

## Author

AllegroMoltoV

---

<img src="https://raw.githubusercontent.com/AllegroMoltoV/a11v-dev/main/site/assets/logo-on-light.svg#gh-light-mode-only" alt="a11v lab" width="120"><img src="https://raw.githubusercontent.com/AllegroMoltoV/a11v-dev/main/site/assets/logo-on-dark.svg#gh-dark-mode-only" alt="a11v lab" width="120">

by [a11v lab](https://a11v.dev/ai-assistant-for-obs).

a11v lab のロゴは、このリポジトリのライセンスの対象外です。 / The a11v lab logo is not covered by this repository's license.
