#pragma once

#include "core/change-request.h"
#include "core/proposals.h"
#include "obs-selection.h"

#include <string>
#include <functional>

namespace aia {

// OBS とつなぐ層。道具の実行と、提案の適用を行う。
// すべて Qt のメインスレッドから呼ぶ。返す文字列は秘密の値を伏せ、量の上限で切ったもので、そのまま AI に送る

// CPU 使用率は前回の問い合わせからの平均のため、プラグインの読み込み時に計測を始め、解放時に止める
void start_cpu_usage_monitor();
void stop_cpu_usage_monitor();

// 取得の道具。結果は JSON の文字列 (read_obs_log だけはログの本文)
std::string read_obs_status();
nlohmann::json scene_controls();
nlohmann::json obs_setups();
std::string read_obs_setups();
std::string read_scenes_and_sources(size_t offset = 0);
std::string read_source_types(size_t offset);
using InspectAllowed = std::function<bool(const std::string &)>;
std::string read_source_details(const std::string &source_name, const InspectAllowed &allowed = {});
// 現在のログファイルの、繰り返しの行をまとめた後の末尾 300 行
std::string read_obs_log();

// 出力の稼働状態。obs_frontend_*_active() と obs_video_active() から作る
OutputActivity current_output_activity();

// OBS の設定画面が開いているとき真。開いている間は出力の設定を書き込まない
bool settings_dialog_open();

// 提案を組み立てる。現在の値を読んで items の before と after を埋め、apply_data に適用のデータを入れる。
// 対象が見つからない、稼働中で変えられない、手順の案内に回す項目を含む、のいずれかなら ok を偽にし、
// error にモデルへ返す説明を入れる
Parsed<Proposal> prepare_change_proposal(const ChangeRequest &request);
Parsed<Proposal> prepare_add_proposal(const AddRequest &request, const Selection *selection = nullptr,
				      bool pending_audio = false, const std::string &future_parent_type = {});
// 削除の提案を組み立てる。AI が追加した目印の無いものは ok を偽にして拒む
Parsed<Proposal> prepare_remove_proposal(const RemoveRequest &request);

// 承認後のブラウザ起動中だけ真。APIが利用できない場合は適用処理で拒否する。
bool start_browser_if_needed(const Proposal &proposal);

// 承認された提案を適用する。失敗したら error に理由を入れて偽を返す。途中まで適用した分は元に戻す
struct CreatedItem {
	std::string uuid;
	std::string parent;
	int64_t item_id = 0;
};
bool apply_proposal(const Proposal &proposal, std::string &error, const Selection *selection = nullptr,
		    CreatedItem *created = nullptr);
bool revert_change(const nlohmann::json &entry);

} // namespace aia
