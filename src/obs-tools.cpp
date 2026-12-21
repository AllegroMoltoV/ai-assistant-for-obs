#include "obs-tools.h"
#include "browser-panel-api.h"

#include "core/display-names.h"
#include "core/obs-values.h"
#include "core/secrets.h"
#include "core/tool-definitions.h"
#include "core/tool-output.h"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.hpp>
#include <plugin-support.h>
#include <util/config-file.h>
#include <util/platform.h>
#include <util/util.hpp>

#include <QApplication>
#include <QSysInfo>
#include <QWidget>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

namespace aia {

namespace {

using nlohmann::json;

constexpr size_t kLogLines = 300;

os_cpu_usage_info_t *g_cpu_info = nullptr;
uint64_t g_cpu_last_query_ns = 0;

struct PropertiesDeleter {
	void operator()(obs_properties_t *props) const { obs_properties_destroy(props); }
};
using PropertiesPtr = std::unique_ptr<obs_properties_t, PropertiesDeleter>;

std::string text_or_empty(const char *text)
{
	return text ? std::string(text) : std::string();
}

// OBS の文字列が UTF-8 として壊れていても例外にしない
std::string dump_json(const json &value)
{
	return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

json parse_or_object(const char *text)
{
	if (!text)
		return json::object();
	json value = json::parse(text, nullptr, false);
	return value.is_discarded() ? json::object() : value;
}

json data_to_json(obs_data_t *data, bool with_defaults)
{
	if (!data)
		return json::object();
	return parse_or_object(with_defaults ? obs_data_get_json_with_defaults(data) : obs_data_get_json(data));
}

// 1 つのキーだけを持つ obs_data を作る。JSON を経由して、数の整数と小数の区別を保つ
obs_data_t *single_value_data(const std::string &key, const json &value)
{
	return obs_data_create_from_json(dump_json(json{{key, value}}).c_str());
}

std::string finish_json(const json &value)
{
	const auto result = dump_json(mask_secrets_in_json(value));
	if (result.size() > kToolOutputMaxBytes)
		return R"({"error":"Result exceeds the limit. Request a narrower scope."})";
	return result;
}

// 利用者が付けた名前に含まれる %2 などを再置換しない。
std::string localized(const char *key, const std::vector<std::string> &args)
{
	const std::string pattern = obs_module_text(key);
	std::string out;
	for (size_t i = 0; i < pattern.size(); ++i) {
		if (pattern[i] == '%' && i + 1 < pattern.size() && pattern[i + 1] >= '1' && pattern[i + 1] <= '9') {
			const size_t n = static_cast<size_t>(pattern[i + 1] - '1');
			if (n < args.size()) {
				out += args[n];
				++i;
				continue;
			}
		}
		out += pattern[i];
	}
	return out;
}

std::string obs_ui_text(const char *key)
{
	const char *text = obs_frontend_get_locale_string(key);
	if (text && *text && std::strcmp(text, key) != 0)
		return text;
	const std::string fallback = std::string("OBS.") + key;
	return obs_module_text(fallback.c_str());
}

std::string plugin_ui_text(const char *key)
{
	return obs_module_text(key);
}

const UiText &ui_text()
{
	static const UiText ui = {obs_ui_text, plugin_ui_text};
	return ui;
}

// 一覧のプロパティで、値に当たる選択肢の名前。見つからなければ空
std::string list_item_name(obs_property_t *p, const json &value)
{
	const obs_combo_format format = obs_property_list_format(p);
	const size_t count = obs_property_list_item_count(p);
	for (size_t i = 0; i < count; ++i) {
		bool match = false;
		switch (format) {
		case OBS_COMBO_FORMAT_INT:
			match = value.is_number_integer() && obs_property_list_item_int(p, i) == value.get<long long>();
			break;
		case OBS_COMBO_FORMAT_FLOAT:
			match = value.is_number() &&
				std::fabs(obs_property_list_item_float(p, i) - value.get<double>()) < 1e-9;
			break;
		case OBS_COMBO_FORMAT_STRING:
			match = value.is_string() &&
				text_or_empty(obs_property_list_item_string(p, i)) == value.get<std::string>();
			break;
		case OBS_COMBO_FORMAT_BOOL:
			match = value.is_boolean() && obs_property_list_item_bool(p, i) == value.get<bool>();
			break;
		case OBS_COMBO_FORMAT_INVALID:
			break;
		}
		if (match && !obs_property_list_item_disabled(p, i))
			return text_or_empty(obs_property_list_item_name(p, i));
	}
	return std::string();
}

// プロパティの項目名。プロパティが見つからないときだけキーをそのまま使う
std::string property_label(obs_property_t *p, const std::string &key)
{
	const std::string description = p ? text_or_empty(obs_property_description(p)) : std::string();
	return description.empty() ? key : description;
}

// プロパティの値を、プロパティの画面と同じ表し方にする。一覧は選択肢の名前、数は OBS の単位を添える
std::string property_value_text(obs_property_t *p, const json &value)
{
	const UiText &ui = ui_text();
	if (!p || value.is_null())
		return plain_value_text(value, ui);
	switch (obs_property_get_type(p)) {
	case OBS_PROPERTY_LIST: {
		const std::string name = list_item_name(p, value);
		if (!name.empty())
			return name;
		break;
	}
	case OBS_PROPERTY_INT:
		if (value.is_number())
			return number_text(value, text_or_empty(obs_property_int_suffix(p)));
		break;
	case OBS_PROPERTY_FLOAT:
		if (value.is_number())
			return number_text(value, text_or_empty(obs_property_float_suffix(p)));
		break;
	case OBS_PROPERTY_COLOR:
	case OBS_PROPERTY_COLOR_ALPHA: {
		// 色は整数のままでは読めないため "#RRGGBB" で見せ、透けるときは不透明度を添える
		long long color = 0;
		if (value.is_number_integer())
			color = value.get<long long>();
		else if (!value.is_string() || !parse_color_hex(value.get<std::string>(), color))
			break;
		std::string out = obs_color_hex(color);
		const int alpha = obs_color_alpha(color);
		if (obs_property_get_type(p) == OBS_PROPERTY_COLOR_ALPHA && alpha != 255)
			out += localized("Value.Opacity", {std::to_string((alpha * 100 + 127) / 255)});
		return out;
	}
	default:
		break;
	}
	return plain_value_text(value, ui);
}

bool is_color_property(obs_property_t *p)
{
	const obs_property_type type = p ? obs_property_get_type(p) : OBS_PROPERTY_INVALID;
	return type == OBS_PROPERTY_COLOR || type == OBS_PROPERTY_COLOR_ALPHA;
}

// 色のプロパティに "#RRGGBB" の文字列が来たら、OBS の色の整数に直す。直せない文字列は誤りにする
bool normalize_color_value(obs_property_t *p, const std::string &key, json &value, std::string &error)
{
	if (!is_color_property(p) || !value.is_string())
		return true;
	long long color = 0;
	if (!parse_color_hex(value.get<std::string>(), color)) {
		error = "the color " + key + " must be \"#RRGGBB\" or \"#RRGGBBAA\"";
		return false;
	}
	value = color;
	return true;
}

bool check_setting(const std::string &type_id, obs_property_t *property, const std::string &key, const json &value,
		   std::string &error)
{
	error = "This setting needs to be changed manually in OBS.";
	if (!property || !obs_property_visible(property) || !obs_property_enabled(property) ||
	    !allows_setting(type_id, key, value))
		return false;
	switch (obs_property_get_type(property)) {
	case OBS_PROPERTY_BOOL:
		if (!value.is_boolean())
			return false;
		break;
	case OBS_PROPERTY_INT:
		if (!value.is_number_integer() || value.get<double>() < obs_property_int_min(property) ||
		    value.get<double>() > obs_property_int_max(property))
			return false;
		break;
	case OBS_PROPERTY_FLOAT:
		if (!value.is_number() || value.get<double>() < obs_property_float_min(property) ||
		    value.get<double>() > obs_property_float_max(property))
			return false;
		break;
	case OBS_PROPERTY_COLOR:
	case OBS_PROPERTY_COLOR_ALPHA:
		if (!value.is_number_integer())
			return false;
		break;
	case OBS_PROPERTY_TEXT:
		if (!value.is_string() || obs_property_text_type(property) == OBS_TEXT_PASSWORD ||
		    obs_property_text_type(property) == OBS_TEXT_INFO)
			return false;
		if (type_id == "browser_source" && key == "url") {
			const QUrl url(QString::fromStdString(value.get<std::string>()), QUrl::StrictMode);
			if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty())
				return false;
		}
		break;
	case OBS_PROPERTY_LIST:
		if (obs_property_list_type(property) == OBS_COMBO_TYPE_EDITABLE ||
		    list_item_name(property, value).empty())
			return false;
		break;
	default:
		return false;
	}
	error.clear();
	return true;
}

// 追加する項目の設定を「項目名: 値」の並びにする。設定が無ければ既定の設定と示す
std::string add_settings_text(obs_properties_t *props, const json &settings)
{
	if (!settings.is_object() || settings.empty())
		return obs_module_text("Proposal.DefaultSettings");

	std::string out;
	for (auto it = settings.begin(); it != settings.end(); ++it) {
		obs_property_t *p = obs_properties_get(props, it.key().c_str());
		if (!out.empty())
			out += obs_module_text("Value.ListSeparator");
		out += property_label(p, it.key()) + ": " + property_value_text(p, it.value());
	}
	return out;
}

json nullable_text(const std::string &text)
{
	return text.empty() ? json() : json(text);
}

// AI が追加したことを示す目印を、ソースかフィルタの private settings に書く
json item_identity(obs_source_t *parent, obs_source_t *source, obs_sceneitem_t *item)
{
	return {text_or_empty(obs_source_get_uuid(parent)), text_or_empty(obs_source_get_uuid(source)),
		item ? obs_sceneitem_get_id(item) : -1};
}

bool mark_matches(obs_source_t *parent, obs_source_t *source, obs_sceneitem_t *item, bool create = false)
{
	OBSDataAutoRelease priv = obs_source_get_private_settings(source);
	const auto id = item_identity(parent, source, item);
	if (id[0] == "" || id[1] == "")
		return false;
	const auto name = text_or_empty(obs_source_get_name(source));
	const auto owner = item ? "" : text_or_empty(obs_source_get_name(parent));
	constexpr auto key = "ai_assistant_for_obs_identity";
	if (create) {
		auto mark = added_mark(name, owner);
		mark[key] = dump_json(id);
		OBSDataAutoRelease data = obs_data_create_from_json(dump_json(mark).c_str());
		obs_data_apply(priv, data);
	}
	const auto actual = data_to_json(priv, false);
	return has_added_mark(actual, name, owner) && actual.contains(key) && actual.at(key) == dump_json(id);
}

double round_to(double value, double unit)
{
	return std::round(value / unit) * unit;
}

double volume_db(float mul)
{
	const double db = static_cast<double>(obs_mul_to_db(mul));
	if (!std::isfinite(db) || db < kMinVolumeDb)
		return kMinVolumeDb;
	return round_to(db, 0.1);
}

bool has_audio(obs_source_t *source)
{
	return (obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO) != 0;
}

const char *target_name(ChangeTarget target)
{
	for (const auto &info : change_targets()) {
		if (info.target == target)
			return info.name;
	}
	return "";
}

const ChangeTargetInfo *target_info_by_name(const std::string &name)
{
	return find_change_target(name);
}

// ---------------------------------------------------------------------------
// プロファイルの出力の設定

OutputMode output_mode(config_t *config)
{
	const char *mode = config ? config_get_string(config, "Output", "Mode") : nullptr;
	return mode && std::strcmp(mode, "Advanced") == 0 ? OutputMode::Advanced : OutputMode::Simple;
}

std::string profile_file_path(const std::string &file)
{
	BPtr<char> dir = obs_frontend_get_current_profile_path();
	if (!dir)
		return std::string();
	return std::string(dir.Get()) + "/" + file;
}

// 詳細出力のエンコーダーの設定の JSON が対象とするエンコーダーの ID。録画が配信のエンコーダーを使う設定なら空
std::string encoder_id_for(config_t *config, OutputKey::Kind kind)
{
	const char *id = config_get_string(config, "AdvOut",
					   kind == OutputKey::Kind::StreamEncoderJson ? "Encoder" : "RecEncoder");
	const std::string value = text_or_empty(id);
	return value == "none" ? std::string() : value;
}

json read_profile_json(const std::string &file)
{
	const std::string path = profile_file_path(file);
	if (path.empty())
		return json::object();
	OBSDataAutoRelease data = obs_data_create_from_json_file(path.c_str());
	return data_to_json(data, false);
}

json config_values(config_t *config, const char *section, const std::vector<const char *> &names)
{
	json values = json::object();
	for (const char *name : names) {
		const char *value = config_get_string(config, section, name);
		if (value)
			values[std::string(section) + "/" + name] = value;
	}
	return values;
}

OutputActivity activity_now()
{
	OutputActivity activity;
	activity.streaming = obs_frontend_streaming_active();
	activity.recording = obs_frontend_recording_active();
	activity.replay_buffer = obs_frontend_replay_buffer_active();
	activity.virtual_camera = obs_frontend_virtualcam_active();
	activity.video_active = obs_video_active();
	return activity;
}

json output_snapshot(const OutputActivity &activity)
{
	return json::array({activity.streaming, activity.recording, activity.replay_buffer, activity.virtual_camera,
			    activity.video_active});
}

// 出力と映像の設定を書き込める状態か。書き込みと取り消しの直前に確かめる
bool output_settings_writable(std::string &error)
{
	if (activity_now().any()) {
		error = "Output and video settings cannot be changed while streaming, recording, the replay buffer or "
			"the virtual camera is active. Ask the user to stop them first.";
		return false;
	}
	if (settings_dialog_open()) {
		error = "The OBS settings window is open. Ask the user to close it first, because it may overwrite "
			"output settings when it is closed with OK.";
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// 映像の設定の反映

VideoConfig read_video_config(config_t *config)
{
	VideoConfig v;
	v.base_cx = config_get_uint(config, "Video", "BaseCX");
	v.base_cy = config_get_uint(config, "Video", "BaseCY");
	v.output_cx = config_get_uint(config, "Video", "OutputCX");
	v.output_cy = config_get_uint(config, "Video", "OutputCY");
	v.fps_type = config_get_uint(config, "Video", "FPSType");
	v.fps_common = text_or_empty(config_get_string(config, "Video", "FPSCommon"));
	v.fps_int = config_get_uint(config, "Video", "FPSInt");
	v.fps_num = config_get_uint(config, "Video", "FPSNum");
	v.fps_den = config_get_uint(config, "Video", "FPSDen");
	return v;
}

// obs_frontend_reset_video() は戻り値が無いため、呼んだ後の映像の情報と config から求めた値を比べて成否を決める
bool reset_video_and_verify(std::string &error)
{
	config_t *config = obs_frontend_get_profile_config();
	if (!config) {
		error = "The OBS profile settings are not available.";
		return false;
	}
	obs_frontend_reset_video();
	const VideoExpectation expected = expected_video(read_video_config(config));
	obs_video_info ovi = {};
	if (!obs_get_video_info(&ovi)) {
		error = "OBS did not report the video settings after the reset.";
		return false;
	}
	if (ovi.base_width != expected.base_width || ovi.base_height != expected.base_height ||
	    ovi.output_width != expected.output_width || ovi.output_height != expected.output_height ||
	    ovi.fps_num != expected.fps_num || ovi.fps_den != expected.fps_den) {
		error = "OBS did not apply the new video settings. The values may be invalid or an output may have "
			"started.";
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// 変更の 1 件の準備と書き込み

struct Located {
	OBSSourceAutoRelease source;
	OBSSourceAutoRelease filter;
};

bool locate_source(const Change &change, bool need_filter, Located &out, std::string &error)
{
	out.source = obs_get_source_by_name(change.source.c_str());
	if (!out.source) {
		error = "source not found: " + change.source;
		return false;
	}
	if (need_filter) {
		out.filter = obs_source_get_filter_by_name(out.source, change.filter.c_str());
		if (!out.filter) {
			error = "filter not found on " + change.source + ": " + change.filter;
			return false;
		}
	}
	return true;
}

struct ItemSearch {
	const std::string &name;
	bool recursive;
	obs_sceneitem_t *found = nullptr;
	bool ambiguous = false;
};

bool match_item(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	auto &search = *static_cast<ItemSearch *>(data);
	if (search.name == text_or_empty(obs_source_get_name(obs_sceneitem_get_source(item)))) {
		if (search.found) {
			search.ambiguous = true;
			return false;
		}
		search.found = item;
	}
	if (search.recursive && obs_sceneitem_is_group(item))
		obs_sceneitem_group_enum_items(item, match_item, data);
	return !search.ambiguous;
}

obs_sceneitem_t *find_scene_item(obs_source_t *parent, const std::string &name, std::string &error,
				 bool recursive = true)
{
	auto *scene = parent ? obs_scene_from_source(parent) : nullptr;
	if (parent && !scene && recursive)
		scene = obs_group_from_source(parent);
	ItemSearch search{name, recursive};
	if (scene)
		obs_scene_enum_items(scene, match_item, &search);
	if (search.ambiguous) {
		error = "Cannot identify a unique placement: " + name;
		return nullptr;
	}
	if (!search.found)
		error = "scene item not found: " + name;
	return search.found;
}

Change change_from_entry(const json &entry)
{
	Change change;
	const ChangeTargetInfo *info = target_info_by_name(entry.value("target", ""));
	if (info)
		change.target = info->target;
	change.scene = entry.value("scene", "");
	change.source = entry.value("source", "");
	change.filter = entry.value("filter", "");
	change.key = entry.value("key", "");
	return change;
}

// 名前の一致だけでは通常の選択肢とソース参照を区別できない。
static bool audio_selector(const std::string &key)
{
	auto k = QString::fromStdString(key).toLower();
	return k.contains("audio") && k.contains("source");
}
bool prepare_source_setting(const Change &change, json &entry, json &before, ProposalItem &item, std::string &error)
{
	const bool is_filter = change.target == ChangeTarget::FilterSetting;
	Located located;
	if (!locate_source(change, is_filter, located, error))
		return false;
	obs_source_t *target = is_filter ? located.filter.Get() : located.source.Get();
	entry["identity"] = {text_or_empty(obs_source_get_uuid(located.source)),
			     text_or_empty(obs_source_get_uuid(target))};
	OBSDataAutoRelease settings = obs_source_get_settings(target);
	const json current = data_to_json(settings, true);
	const bool in_settings = current.contains(change.key);
	PropertiesPtr props(obs_source_properties(target));
	obs_property_t *property = props ? obs_properties_get(props.get(), change.key.c_str()) : nullptr;
	if (!property) {
		error = "unknown setting key " + change.key + ". Call " + kToolGetSourceDetails +
			" to see the available keys";
		return false;
	}
	before = in_settings ? current[change.key] : json();
	json after = change.value;
	if (!normalize_color_value(property, change.key, after, error) ||
	    !check_setting(text_or_empty(obs_source_get_id(target)), property, change.key, after, error))
		return false;
	if (audio_selector(change.key) && obs_property_get_type(property) == OBS_PROPERTY_LIST &&
	    obs_property_list_format(property) == OBS_COMBO_FORMAT_STRING && after.is_string() &&
	    !after.get_ref<const std::string &>().empty()) {
		OBSSourceAutoRelease input = obs_get_source_by_name(after.get_ref<const std::string &>().c_str());
		if (!input || !has_audio(input)) {
			error = "Choose an existing audio source.";
			return false;
		}
		entry["input_uuid"] = text_or_empty(obs_source_get_uuid(input));
	}
	entry["after"] = after;
	entry["before_user_set"] = settings && obs_data_has_user_value(settings, change.key.c_str());
	const std::string name = property_label(property, change.key);
	item.label = is_filter ? localized("Proposal.FilterSetting", {change.source, change.filter, name})
			       : localized("Proposal.SourceSetting", {change.source, name});
	item.label += "\n" + localized("Proposal.Shared", {});
	item.before = property_value_text(property, before);
	item.after = property_value_text(property, change.value);
	return true;
}

bool prepare_audio(const Change &change, json &entry, json &before, ProposalItem &item, std::string &error)
{
	Located located;
	if (!locate_source(change, false, located, error))
		return false;
	obs_source_t *source = located.source;
	entry["identity"] = text_or_empty(obs_source_get_uuid(source));
	if (!has_audio(source)) {
		error = "source has no audio: " + change.source;
		return false;
	}
	switch (change.target) {
	case ChangeTarget::AudioMute:
		before = obs_source_muted(source);
		break;
	case ChangeTarget::AudioVolumeDb: {
		const float mul = obs_source_get_volume(source);
		before = volume_db(mul);
		entry["before_mul"] = mul;
		break;
	}
	case ChangeTarget::AudioMonitoring: {
		bool enabled = false;
		if (!monitoring_enabled_from_name(change.value.get<std::string>(), enabled)) {
			error = "monitoring must be \"off\" or \"monitor_and_output\"";
			return false;
		}
		before = monitoring_name(obs_source_get_monitoring_enabled(source));
		break;
	}
	case ChangeTarget::AudioSyncOffsetMs: {
		const int64_t ns = obs_source_get_sync_offset(source);
		before = ns / 1000000;
		entry["before_ns"] = ns;
		break;
	}
	case ChangeTarget::AudioTracks: {
		const uint32_t mixers = obs_source_get_audio_mixers(source);
		before = mixers_to_tracks(mixers);
		entry["before_mixers"] = mixers;
		break;
	}
	default:
		error = "unsupported audio target";
		return false;
	}
	const UiText &ui = ui_text();
	item.label = localized("Proposal.AudioProperty", {change.source, ui.obs(audio_property_key(change.target))});
	item.before = audio_value_text(change.target, before, ui);
	item.after = audio_value_text(change.target, change.value, ui);
	return true;
}

bool prepare_output(const Change &change, const OutputActivity &activity, json &entry, json &before, ProposalItem &item,
		    std::string &error)
{
	if (settings_dialog_open()) {
		error = "The OBS settings window is open. Ask the user to close it first, because it may overwrite "
			"output settings when it is closed with OK.";
		return false;
	}
	config_t *config = obs_frontend_get_profile_config();
	if (!config) {
		error = "The OBS profile settings are not available.";
		return false;
	}
	OutputKey key;
	if (!parse_output_key(change.key, key)) {
		error = "key must be Section/Key, streamEncoder.json/key or recordEncoder.json/key";
		return false;
	}
	const OutputMode mode = output_mode(config);

	const UiText &ui = ui_text();
	const auto profile = profile_file_path("basic.ini");
	if (profile.empty()) {
		error = "The OBS profile path is unavailable.";
		return false;
	}
	entry["identity"] = {profile, static_cast<int>(mode)};
	std::string path;
	std::string old_text;
	std::string new_text;
	if (key.kind == OutputKey::Kind::Config) {
		if (!to_config_text(change.value, new_text)) {
			error = "value_json must be a string, number or boolean for this key";
			return false;
		}
		const char *current = config_get_string(config, key.container.c_str(), key.name.c_str());
		old_text = text_or_empty(current);
		before = current ? json(old_text) : json();
		path = output_setting_label(change.key, ui);
		item.before = output_setting_value(change.key, before, ui);
		item.after = output_setting_value(change.key, json(new_text), ui);
		entry["after"] = new_text;
		entry["before_user_set"] = config_has_user_value(config, key.container.c_str(), key.name.c_str());
	}

	switch (decide_change(change, activity, mode, old_text, new_text)) {
	case ChangeDecision::Allowed:
		break;
	case ChangeDecision::BlockedWhileActive:
		error = "Output and video settings cannot be changed while streaming, recording, the replay buffer or "
			"the virtual camera is active. Ask the user to stop them first.";
		return false;
	case ChangeDecision::GuideOnly:
		error = "This setting cannot be applied by the plugin. Do not retry; guide the user through the steps "
			"in OBS Settings > Output (change it there and press OK while all outputs are stopped).";
		return false;
	}

	if (key.kind != OutputKey::Kind::Config) {
		const std::string encoder_id = encoder_id_for(config, key.kind);
		entry["identity"].push_back(encoder_id);
		if (encoder_id.empty()) {
			error = "recordEncoder.json is not used because recording uses the stream encoder";
			return false;
		}
		PropertiesPtr props(obs_get_encoder_properties(encoder_id.c_str()));
		obs_property_t *property = obs_properties_get(props.get(), key.name.c_str());
		if (!property) {
			error = "the current encoder " + encoder_id + " has no setting " + key.name;
			return false;
		}
		const json current = read_profile_json(key.container);
		const bool present = current.is_object() && current.contains(key.name);
		if (present) {
			before = current[key.name];
		} else {
			OBSDataAutoRelease defaults = obs_encoder_defaults(encoder_id.c_str());
			const json values = data_to_json(defaults, true);
			before = values.contains(key.name) ? values[key.name] : json();
		}
		entry["before_present"] = present;
		path = encoder_setting_label(key.kind == OutputKey::Kind::RecordEncoderJson,
					     property_label(property, key.name), ui);
		item.before = property_value_text(property, before);
		item.after = property_value_text(property, change.value);
	}
	entry["file_or_section"] = key.container;
	entry["name"] = key.name;
	entry["json_file"] = key.kind != OutputKey::Kind::Config;
	entry["video"] = is_video_setting_key(change.key);
	item.timing = output_apply_timing(mode, change.key, old_text, new_text);
	item.label = localized(change.target == ChangeTarget::VideoSetting ? "Proposal.VideoSetting"
									   : "Proposal.OutputSetting",
			       {path.empty() ? change.key : path});
	return true;
}

static json placement(obs_sceneitem_t *item)
{
	obs_transform_info transform{};
	obs_sceneitem_get_info2(item, &transform);
	auto *source = obs_sceneitem_get_source(item);
	return {{"x", transform.pos.x},
		{"y", transform.pos.y},
		{"width", std::llround(obs_source_get_width(source) * transform.scale.x)},
		{"height", std::llround(obs_source_get_height(source) * transform.scale.y)},
		{"order", obs_sceneitem_get_order_position(item)}};
}
static bool collect_layer(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	static_cast<json *>(data)->push_back(
		{obs_sceneitem_get_id(item), text_or_empty(obs_source_get_uuid(obs_sceneitem_get_source(item)))});
	return true;
}
static void collect_filter_id(obs_source_t *, obs_source_t *filter, void *data)
{
	static_cast<json *>(data)->push_back(text_or_empty(obs_source_get_uuid(filter)));
}
static bool prepare_layout(const Change &change, json &entry, json &before, ProposalItem &item, std::string &error)
{
	const auto &value = change.value;
	if (change.target == ChangeTarget::FilterOrder) {
		Located located;
		if (!locate_source(change, true, located, error))
			return false;
		if (!value.is_number_integer() || value < 0 || value >= obs_source_filter_count(located.source)) {
			error = "Invalid filter index.";
			return false;
		}
		entry["identity"] = {text_or_empty(obs_source_get_uuid(located.source)),
				     text_or_empty(obs_source_get_uuid(located.filter))};
		before = obs_source_filter_get_index(located.source, located.filter);
		json order = json::array();
		obs_source_enum_filters(located.source, collect_filter_id, &order);
		std::reverse(order.begin(), order.end());
		entry["order"] = order;
		item.label = localized("Proposal.FilterOrder", {change.source, change.filter});
	} else {
		OBSSourceAutoRelease parent = obs_get_source_by_name(change.scene.c_str());
		auto *sceneItem = find_scene_item(parent, change.source, error, false);
		if (!sceneItem)
			return false;
		auto *source = obs_sceneitem_get_source(sceneItem);
		obs_transform_info info{};
		obs_sceneitem_get_info2(sceneItem, &info);
		obs_sceneitem_crop crop{};
		obs_sceneitem_get_crop(sceneItem, &crop);
		obs_video_info video{};
		if (!obs_get_video_info(&video) || obs_sceneitem_locked(sceneItem) ||
		    obs_sceneitem_is_group(sceneItem) || info.rot != 0 || info.bounds_type != OBS_BOUNDS_NONE ||
		    info.alignment != (OBS_ALIGN_LEFT | OBS_ALIGN_TOP) || crop.left || crop.right || crop.top ||
		    crop.bottom || info.scale.x <= 0 || info.scale.y <= 0 || !obs_source_get_width(source) ||
		    !obs_source_get_height(source)) {
			error = "Use OBS for locked, grouped, cropped, mirrored, rotated or bounded items and items without video.";
			return false;
		}
		json order = json::array();
		obs_scene_enum_items(obs_scene_from_source(parent), collect_layer, &order);
		if (!value.is_object() || value.size() != 5) {
			error = "Expected x, y, width, height and order.";
			return false;
		}
		for (auto key : {"x", "y", "width", "height", "order"})
			if (!value.contains(key) || !value.at(key).is_number()) {
				error = "Invalid placement.";
				return false;
			}
		if (!value["width"].is_number_integer() || !value["height"].is_number_integer() ||
		    !value["order"].is_number_integer() || value["order"] < 0 || value["order"] >= order.size() ||
		    value["x"] < 0 || value["y"] < 0 || value["width"] <= 0 || value["height"] <= 0 ||
		    value["x"].get<double>() + value["width"].get<double>() > video.base_width ||
		    value["y"].get<double>() + value["height"].get<double>() > video.base_height) {
			error = "Use a valid layer and dimensions within the canvas.";
			return false;
		}
		before = placement(sceneItem);
		entry["identity"] = {text_or_empty(obs_source_get_uuid(parent)),
				     obs_sceneitem_get_id(sceneItem),
				     text_or_empty(obs_source_get_uuid(source)),
				     obs_source_get_width(source),
				     obs_source_get_height(source),
				     video.base_width,
				     video.base_height};
		entry["order"] = order;
		entry["before_scale"] = {info.scale.x, info.scale.y};
		item.label = localized("Proposal.Placement", {change.scene, change.source});
	}
	auto display = [](const json &layout) {
		if (layout.is_number_integer())
			return std::to_string(layout.get<int>() + 1);
		return localized("Proposal.Geometry",
				 {layout.at("x").dump(), layout.at("y").dump(), layout.at("width").dump(),
				  layout.at("height").dump(), std::to_string(layout.at("order").get<int>() + 1)});
	};
	item.before = display(before);
	item.after = display(value);
	return true;
}
static bool write_layout(const Change &change, const json &entry, bool after, std::string &error)
{
	const auto &value = entry.at(after ? "after" : "before");
	if (change.target == ChangeTarget::FilterOrder) {
		Located located;
		if (!locate_source(change, true, located, error))
			return false;
		obs_source_filter_set_index(located.source, located.filter, value.get<size_t>());
		return true;
	}
	OBSSourceAutoRelease parent = obs_get_source_by_name(change.scene.c_str());
	auto *item = find_scene_item(parent, change.source, error, false);
	if (!item)
		return false;
	auto *source = obs_sceneitem_get_source(item);
	vec2 pos{}, scale{};
	pos.x = value["x"].get<float>();
	pos.y = value["y"].get<float>();
	scale.x = after ? value["width"].get<float>() / obs_source_get_width(source)
			: entry.at("before_scale").at(0).get<float>();
	scale.y = after ? value["height"].get<float>() / obs_source_get_height(source)
			: entry.at("before_scale").at(1).get<float>();
	obs_sceneitem_set_pos(item, &pos);
	obs_sceneitem_set_scale(item, &scale);
	obs_sceneitem_set_order_position(item, value["order"].get<int>());
	return true;
}

bool prepare_change(const Change &change, const OutputActivity &activity, json &entry, ProposalItem &item,
		    std::string &error)
{
	entry = {{"target", target_name(change.target)},
		 {"scene", change.scene},
		 {"source", change.source},
		 {"filter", change.filter},
		 {"key", change.key},
		 {"after", change.value}};
	json before;
	const UiText &ui = ui_text();

	bool ok = false;
	switch (change.target) {
	case ChangeTarget::SourcePlacement:
	case ChangeTarget::FilterOrder:
		if (activity.any()) {
			error = "Stop outputs before rearranging items.";
			return false;
		}
		ok = prepare_layout(change, entry, before, item, error);
		break;
	case ChangeTarget::SourceSetting:
	case ChangeTarget::FilterSetting:
		ok = prepare_source_setting(change, entry, before, item, error);
		break;
	case ChangeTarget::SourceVisibility: {
		OBSSourceAutoRelease scene = obs_get_source_by_name(change.scene.c_str());
		obs_sceneitem_t *scene_item = find_scene_item(scene, change.source, error);
		if (!scene_item) {
			break;
		}
		before = obs_sceneitem_visible(scene_item);
		entry["identity"] = {text_or_empty(obs_source_get_uuid(scene)), obs_sceneitem_get_id(scene_item),
				     text_or_empty(obs_source_get_uuid(obs_sceneitem_get_source(scene_item)))};
		item.before = bool_value_text(before, ui.obs, "Show", "Hide", ui);
		item.after = bool_value_text(change.value, ui.obs, "Show", "Hide", ui);
		item.label = localized("Proposal.SourceVisibility", {change.scene, change.source});
		ok = true;
		break;
	}
	case ChangeTarget::FilterEnabled: {
		Located located;
		if (!locate_source(change, true, located, error))
			break;
		before = obs_source_enabled(located.filter);
		entry["identity"] = {text_or_empty(obs_source_get_uuid(located.source)),
				     text_or_empty(obs_source_get_uuid(located.filter))};
		item.before = bool_value_text(before, ui.plugin, "Value.Enabled", "Value.Disabled", ui);
		item.after = bool_value_text(change.value, ui.plugin, "Value.Enabled", "Value.Disabled", ui);
		item.label = localized("Proposal.FilterEnabled", {change.source, change.filter});
		ok = true;
		break;
	}
	case ChangeTarget::AudioMute:
	case ChangeTarget::AudioVolumeDb:
	case ChangeTarget::AudioMonitoring:
	case ChangeTarget::AudioSyncOffsetMs:
	case ChangeTarget::AudioTracks:
		ok = prepare_audio(change, entry, before, item, error);
		break;
	case ChangeTarget::OutputSetting:
	case ChangeTarget::VideoSetting:
		ok = prepare_output(change, activity, entry, before, item, error);
		break;
	}
	if (ok) {
		const auto &id = entry.at("identity");
		if (id == "" || (id.is_array() && std::find(id.begin(), id.end(), json("")) != id.end())) {
			error = "Unable to identify the target.";
			return false;
		}
	}
	entry["before"] = before;
	item.record = {{"target", target_name(change.target)},
		       {"scene", nullable_text(change.scene)},
		       {"source", nullable_text(change.source)},
		       {"filter", nullable_text(change.filter)}};
	return ok;
}

bool is_output_entry(const json &entry)
{
	const std::string target = entry.value("target", "");
	return target == target_name(ChangeTarget::OutputSetting) || target == target_name(ChangeTarget::VideoSetting);
}

bool write_source_setting(const Change &change, const json &entry, bool to_after, std::string &error)
{
	const bool is_filter = change.target == ChangeTarget::FilterSetting;
	Located located;
	if (!locate_source(change, is_filter, located, error))
		return false;
	obs_source_t *target = is_filter ? located.filter.Get() : located.source.Get();
	if (to_after || entry.value("before_user_set", false)) {
		OBSDataAutoRelease data = single_value_data(change.key, to_after ? entry["after"] : entry["before"]);
		if (!data) {
			error = "the value could not be converted to OBS settings";
			return false;
		}
		obs_source_update(target, data);
		return true;
	}
	// 元は既定値だったため、利用者の値を消して既定値に戻す
	OBSDataAutoRelease settings = obs_source_get_settings(target);
	obs_data_unset_user_value(settings, change.key.c_str());
	obs_source_update(target, nullptr);
	return true;
}

bool write_audio(const Change &change, const json &entry, bool to_after, std::string &error)
{
	Located located;
	if (!locate_source(change, false, located, error))
		return false;
	obs_source_t *source = located.source;
	const json &value = to_after ? entry["after"] : entry["before"];
	switch (change.target) {
	case ChangeTarget::AudioMute:
		obs_source_set_muted(source, value.get<bool>());
		return true;
	case ChangeTarget::AudioVolumeDb:
		obs_source_set_volume(source,
				      to_after ? obs_db_to_mul(value.get<float>()) : entry["before_mul"].get<float>());
		return true;
	case ChangeTarget::AudioMonitoring: {
		bool enabled = false;
		if (!monitoring_enabled_from_name(value.get<std::string>(), enabled)) {
			error = "unsupported monitoring value";
			return false;
		}
		obs_source_set_monitoring_enabled(source, enabled);
		return true;
	}
	case ChangeTarget::AudioSyncOffsetMs:
		obs_source_set_sync_offset(source, to_after ? value.get<int64_t>() * 1000000
							    : entry["before_ns"].get<int64_t>());
		return true;
	case ChangeTarget::AudioTracks: {
		// トラック 7 以降のビットは道具の対象外のため、今の値を保つ
		const uint32_t current = obs_source_get_audio_mixers(source);
		const uint32_t mixers = to_after ? (current & ~0x3Fu) | tracks_to_mixers(value)
						 : entry["before_mixers"].get<uint32_t>();
		obs_source_set_audio_mixers(source, mixers);
		return true;
	}
	default:
		error = "unsupported audio target";
		return false;
	}
}

bool write_output(const json &entry, bool to_after, std::string &error)
{
	if (!output_settings_writable(error))
		return false;
	config_t *config = obs_frontend_get_profile_config();
	if (!config) {
		error = "The OBS profile settings are not available.";
		return false;
	}
	const std::string container = entry.value("file_or_section", "");
	const std::string name = entry.value("name", "");
	const json &value = to_after ? entry["after"] : entry["before"];

	if (!entry.value("json_file", false)) {
		if (to_after || entry.value("before_user_set", false)) {
			std::string text;
			if (!to_config_text(value, text)) {
				error = "value_json must be a string, number or boolean for this key";
				return false;
			}
			config_set_string(config, container.c_str(), name.c_str(), text.c_str());
		} else {
			config_remove_value(config, container.c_str(), name.c_str());
		}
		if (config_save_safe(config, "tmp", nullptr) != CONFIG_SUCCESS) {
			error = "the OBS profile settings could not be saved";
			return false;
		}
		return true;
	}

	const std::string path = profile_file_path(container);
	if (path.empty()) {
		error = "the OBS profile folder is not available";
		return false;
	}
	OBSDataAutoRelease data = obs_data_create_from_json_file(path.c_str());
	if (!data)
		data = obs_data_create();
	if (to_after || entry.value("before_present", false)) {
		OBSDataAutoRelease update = single_value_data(name, value);
		if (!update) {
			error = "the value could not be converted to OBS settings";
			return false;
		}
		obs_data_apply(data, update);
	} else {
		obs_data_erase(data, name.c_str());
	}
	// OBS の設定画面と同じく、一時ファイルを経由して書き、前の内容を .bak に残す
	if (!obs_data_save_json_safe(data, path.c_str(), "tmp", "bak")) {
		error = "the encoder settings file could not be saved: " + container;
		return false;
	}
	return true;
}

bool write_change(const json &entry, bool to_after, std::string &error)
{
	// 元の既定値や音量の丸め前の値も復元する。失敗時の巻き戻しには今回の変更前の値を使う。
	if (to_after && entry.contains("restore"))
		return write_change(entry.at("restore"), false, error);
	const Change change = change_from_entry(entry);
	switch (change.target) {
	case ChangeTarget::SourcePlacement:
	case ChangeTarget::FilterOrder:
		return write_layout(change, entry, to_after, error);
	case ChangeTarget::SourceSetting:
	case ChangeTarget::FilterSetting:
		return write_source_setting(change, entry, to_after, error);
	case ChangeTarget::SourceVisibility: {
		OBSSourceAutoRelease scene = obs_get_source_by_name(change.scene.c_str());
		obs_sceneitem_t *scene_item = find_scene_item(scene, change.source, error);
		if (!scene_item) {
			return false;
		}
		obs_sceneitem_set_visible(scene_item, (to_after ? entry["after"] : entry["before"]).get<bool>());
		return true;
	}
	case ChangeTarget::FilterEnabled: {
		Located located;
		if (!locate_source(change, true, located, error))
			return false;
		obs_source_set_enabled(located.filter, (to_after ? entry["after"] : entry["before"]).get<bool>());
		return true;
	}
	case ChangeTarget::AudioMute:
	case ChangeTarget::AudioVolumeDb:
	case ChangeTarget::AudioMonitoring:
	case ChangeTarget::AudioSyncOffsetMs:
	case ChangeTarget::AudioTracks:
		return write_audio(change, entry, to_after, error);
	case ChangeTarget::OutputSetting:
	case ChangeTarget::VideoSetting:
		return write_output(entry, to_after, error);
	}
	error = "unknown target";
	return false;
}

// 書き込んだ分を逆順に元へ戻す。戻せなかったものはログに残す
bool observed_change(const json &entry, bool rollback, std::string &error);
static bool matches_applied_value(const json &, const json &);
void restore_entries(const std::vector<const json *> &entries, std::string &failure)
{
	bool video = false;
	for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
		std::string error;
		auto change = change_from_entry(**it);
		change.value = (*it)->at("after");
		json current;
		ProposalItem item;
		if (!prepare_change(change, activity_now(), current, item, error) ||
		    (!is_output_entry(**it) && !matches_applied_value(current, **it)) ||
		    current.at("identity") != (*it)->at("identity") || !write_change(**it, false, error) ||
		    !observed_change(**it, true, error)) {
			failure += " Rollback incomplete. Check OBS.";
			obs_log(LOG_WARNING, "could not verify rollback");
		}
		video = video || (*it)->value("video", false);
	}
	if (video) {
		std::string error;
		if (!reset_video_and_verify(error)) {
			failure += " Video reset failed. Check OBS.";
			obs_log(LOG_WARNING, "could not restore the video settings: %s", error.c_str());
		}
	}
}

// 変更の一覧を前から書き込む。失敗したら書き込んだ分を戻す
static bool matches_applied_value(const json &current, const json &original)
{
	if (current.at("identity") != original.at("identity"))
		return false;
	const auto &after = original.at("after");
	if (current.contains("before_mul"))
		return current.at("before_mul") == obs_db_to_mul(after.get<float>());
	if (current.contains("before_ns"))
		return current.at("before_ns") == after.get<int64_t>() * 1000000;
	if (current.contains("before_mixers"))
		return current.at("before_mixers") ==
		       ((original.at("before_mixers").get<uint32_t>() & ~0x3Fu) | tracks_to_mixers(after));
	return current.at("before") == after;
}

bool observed_change(const json &entry, bool rollback, std::string &error)
{
	Change change = change_from_entry(entry);
	change.value = entry.at("after");
	json current;
	ProposalItem item;
	if (!prepare_change(change, activity_now(), current, item, error))
		return false;
	if (!rollback && !entry.contains("restore"))
		return matches_applied_value(current, entry);
	const auto &expected = rollback ? entry : entry.at("restore");
	for (const auto *key :
	     {"identity", "before", "before_mul", "before_ns", "before_mixers", "before_user_set", "before_present"}) {
		if (expected.contains(key) && (!current.contains(key) || current.at(key) != expected.at(key)))
			return false;
	}
	return true;
}

// Later moves can shift earlier items. Replay each parent's moves to verify the
// final order and remember the intermediate index needed for each inverse move.
static json &layout_index(json &value)
{
	return value.is_object() ? value.at("order") : value;
}

static json undo_sequence(json entries)
{
	std::map<std::pair<std::string, std::string>, json> orders;
	auto order_for = [&](const json &entry) -> json & {
		return orders[{entry.at("target").get<std::string>(), entry.at("identity")[0].get<std::string>()}];
	};
	for (auto &entry : entries) {
		if (!entry.contains("order"))
			continue;
		auto &order = order_for(entry);
		if (order.is_null())
			order = entry.at("order");
		auto id = entry.at("order").at(layout_index(entry.at("before")).get<size_t>());
		auto it = std::find(order.begin(), order.end(), id);
		const auto to = entry.contains("restore") ? entry.at("restore").at("inverse_index").get<size_t>()
							  : layout_index(entry.at("after")).get<size_t>();
		entry["inverse_index"] = std::distance(order.begin(), it);
		entry["forward_index"] = to;
		order.erase(it);
		order.insert(order.begin() + to, id);
	}
	for (auto &entry : entries) {
		if (!entry.contains("order"))
			continue;
		auto &order = order_for(entry);
		auto id = entry.at("order").at(layout_index(entry.at("before")).get<size_t>());
		layout_index(entry.at("after")) =
			std::distance(order.begin(), std::find(order.begin(), order.end(), id));
		entry["order"] = order;
	}
	std::reverse(entries.begin(), entries.end());
	return entries;
}

bool write_changes(const json &changes, std::string &error)
{
	if (!changes.is_array()) {
		error = "the proposal has no changes";
		return false;
	}
	std::vector<const json *> order;
	for (const auto &entry : changes)
		order.push_back(&entry);

	// 出力の設定が途中で書けずに一部だけ変わることを避けるため、先に確かめる
	const bool has_output =
		std::any_of(order.begin(), order.end(), [](const json *e) { return is_output_entry(*e); });
	if (has_output && !output_settings_writable(error))
		return false;

	std::vector<const json *> written;
	bool video = false;
	std::vector<json> steps;
	steps.reserve(order.size());
	for (const json *entry : order) {
		const json *step = entry;
		if (entry->contains("restore") && entry->contains("order")) {
			auto &move = steps.emplace_back(*entry);
			auto &original = move.at("restore");
			layout_index(move.at("before")) = original.at("forward_index");
			layout_index(move.at("after")) = original.at("inverse_index");
			layout_index(original.at("before")) = original.at("inverse_index");
			step = &move;
		}
		if (!write_change(*step, true, error)) {
			if (is_output_entry(*entry))
				written.push_back(entry);
			restore_entries(written, error);
			return false;
		}
		written.push_back(step);
		video = video || entry->value("video", false);
	}
	for (const auto *entry : order) {
		if (!observed_change(*entry, false, error)) {
			error = "OBS did not confirm the requested value.";
			restore_entries(written, error);
			return false;
		}
	}
	if (video && !reset_video_and_verify(error)) {
		restore_entries(written, error);
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// 追加

bool add_kind_available(const AddKindInfo &kind, std::string &error)
{
	if (!(obs_get_source_output_flags(kind.obs_id) & (OBS_SOURCE_DEPRECATED | OBS_SOURCE_CAP_DISABLED)) &&
	    obs_source_get_display_name(kind.obs_id))
		return true;
	if (kind.kind == AddKind::ApplicationAudioCapture)
		error = "Application Audio Capture is not available. It requires Windows 10 version 2004 (build 19041) "
			"or later";
	else
		error = std::string("this kind is not available in this OBS: ") + kind.obs_id;
	return false;
}

bool added_values_match(obs_source_t *source, const json &expected)
{
	OBSDataAutoRelease settings = obs_source_get_settings(source);
	const auto actual = data_to_json(settings, true);
	for (const auto &v : expected.items())
		if (!actual.contains(v.key()) || actual.at(v.key()) != v.value())
			return false;
	return true;
}

bool add_item_now(const json &data, const Selection *selection, std::string &error, CreatedItem *created)
{
	const std::string obs_id = data.value("obs_id", "");
	const std::string parent_name = data.value("parent", "");
	const std::string name = data.value("name", "");
	AddKindInfo selected{AddKind::Selected, "selected", obs_id.c_str(), selection && selection->filter};
	const AddKindInfo *kind = selection ? &selected : find_add_kind(data.value("kind_name", ""));
	if (!kind || obs_id != kind->obs_id) {
		error = "the proposal data is invalid";
		return false;
	}
	if (!add_kind_available(*kind, error))
		return false;

	OBSSourceAutoRelease parent = obs_get_source_by_name(parent_name.c_str());
	if (!parent) {
		error = (kind->is_filter ? "source not found: " : "scene not found: ") + parent_name;
		return false;
	}
	OBSDataAutoRelease settings =
		obs_data_create_from_json(dump_json(data.value("settings", json::object())).c_str());

	if (selection && !selection->file.empty()) {
		obs_data_set_string(settings, selection->type == "image_source" ? "file" : "local_file",
				    selection->file.c_str());
		if (selection->type == "ffmpeg_source") {
			obs_data_set_bool(settings, "is_local_file", true);
			// obs-ffmpeg logs the absolute input path when logging configuration changes.
			obs_data_set_bool(settings, "log_changes", false);
		}
	}
	if (kind->is_filter) {
		OBSSourceAutoRelease existing = obs_source_get_filter_by_name(parent, name.c_str());
		if (existing) {
			error = "a filter with this name already exists on " + parent_name + ": " + name;
			return false;
		}
		OBSSourceAutoRelease filter = obs_source_create(obs_id.c_str(), name.c_str(), settings, nullptr);
		if (!filter || obs_obj_invalid(filter.Get())) {
			error = "OBS could not create the filter";
			return false;
		}
		obs_source_filter_add(parent, filter);
		if (created)
			*created = {text_or_empty(obs_source_get_uuid(filter)),
				    text_or_empty(obs_source_get_uuid(parent)), 0};
		OBSSourceAutoRelease attached = obs_source_get_filter_by_name(parent, name.c_str());
		if (attached.Get() != filter.Get() || !mark_matches(parent, filter, nullptr, true) ||
		    !added_values_match(filter, data.at("settings"))) {
			if (!created && attached.Get() == filter.Get())
				obs_source_filter_remove(parent, filter);
			error = "Could not verify the added filter.";
			return false;
		}
		return true;
	}

	obs_scene_t *scene = obs_scene_from_source(parent);
	if (!scene) {
		error = "scene not found: " + parent_name;
		return false;
	}
	OBSSourceAutoRelease existing = obs_get_source_by_name(name.c_str());
	if (existing) {
		error = "a source with this name already exists: " + name;
		return false;
	}
	OBSSourceAutoRelease source = obs_source_create(obs_id.c_str(), name.c_str(), settings, nullptr);
	if (!source || obs_obj_invalid(source.Get())) {
		error = "OBS could not create the source";
		return false;
	}

	obs_sceneitem_t *scene_item = obs_scene_add(scene, source);
	if (!scene_item) {
		error = "OBS could not add the source to the scene";
		return false;
	}
	if (created)
		*created = {text_or_empty(obs_source_get_uuid(source)), text_or_empty(obs_source_get_uuid(parent)),
			    obs_sceneitem_get_id(scene_item)};
	// OBS は追加したソースを一番上に置く。色ソースは背景に使うため、一番上に置くと配信の画面を覆ってしまう。
	// そのため一番下に置く
	if (kind->kind == AddKind::ColorSource)
		obs_sceneitem_set_order(scene_item, OBS_ORDER_MOVE_BOTTOM);
	bool asset_ok = true;
	if (selection && !selection->file.empty()) {
		OBSDataAutoRelease actual = obs_source_get_settings(source);
		bool png = selection->type == "image_source";
		asset_ok = selection->file == text_or_empty(obs_data_get_string(actual, png ? "file" : "local_file")) &&
			   (png || obs_data_get_bool(actual, "is_local_file"));
	}
	if (!asset_ok || obs_scene_find_source(scene, name.c_str()) != scene_item ||
	    !mark_matches(parent, source, scene_item, true) || !added_values_match(source, data.at("settings")) ||
	    (kind->kind == AddKind::ColorSource && obs_sceneitem_get_order_position(scene_item) != 0)) {
		if (!created)
			obs_sceneitem_remove(scene_item);
		error = "Could not verify the added source.";
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// 削除。対象は AI が追加した目印のあるフィルタとソースに限る

// 削除の対象。フィルタなら付け先のソースとフィルタ、ソースならシーンの項目とそのソース
struct RemovalTarget {
	OBSSourceAutoRelease parent;
	OBSSourceAutoRelease filter;
	obs_sceneitem_t *scene_item = nullptr;
	obs_source_t *item = nullptr;
};

bool locate_removal(bool is_filter, const std::string &parent_name, const std::string &name, RemovalTarget &out,
		    std::string &error)
{
	out.parent = obs_get_source_by_name(parent_name.c_str());
	if (!out.parent) {
		error = (is_filter ? "source not found: " : "scene not found: ") + parent_name;
		return false;
	}
	if (is_filter) {
		out.filter = obs_source_get_filter_by_name(out.parent, name.c_str());
		if (!out.filter) {
			error = "filter not found on " + parent_name + ": " + name;
			return false;
		}
		out.item = out.filter;
	} else {
		out.scene_item = find_scene_item(out.parent, name, error, false);
		if (!out.scene_item)
			return false;
		out.item = obs_sceneitem_get_source(out.scene_item);
	}
	// 利用者が作ったものは削除しない。目印は追加したときに書いたもので、名前と付け先も一致する必要がある
	if (!mark_matches(out.parent, out.item, out.scene_item)) {
		error = "Cannot verify the identity of this assistant-added item. Suggest hiding, disabling "
			"or muting it instead.";
		return false;
	}
	return true;
}

// 承認の時点でも目印を確かめ直し、提案の後に別のものへ置き換わっていれば削除しない
bool remove_marked_item(const json &data, std::string &error)
{
	const bool is_filter = data.value("is_filter", false);
	RemovalTarget target;
	if (!locate_removal(is_filter, data.value("parent", ""), data.value("name", ""), target, error))
		return false;
	if (data.at("identity") != item_identity(target.parent, target.item, target.scene_item) ||
	    data.value("obs_id", "") != text_or_empty(obs_source_get_id(target.item))) {
		error = "the item changed after the proposal";
		return false;
	}
	if (is_filter) {
		obs_source_filter_remove(target.parent, target.filter);
		OBSSourceAutoRelease found = obs_source_get_filter_by_name(
			target.parent, data.at("name").get_ref<const std::string &>().c_str());
		if (!found)
			return true;
	} else {
		const auto id = obs_sceneitem_get_id(target.scene_item);
		obs_sceneitem_remove(target.scene_item);
		if (!obs_scene_find_sceneitem_by_id(obs_scene_from_source(target.parent), id))
			return true;
	}
	error = "Could not verify removal. Check OBS before retrying.";
	return false;
}

// ---------------------------------------------------------------------------
// 取得

// 色のプロパティの現在の値を "#RRGGBB" (透けるときは "#RRGGBBAA") で返す。モデルが整数の色を読み違えないようにする
void collect_color_values(obs_properties_t *props, const json &settings, json &out)
{
	for (obs_property_t *p = obs_properties_first(props); p; obs_property_next(&p)) {
		if (obs_property_get_type(p) == OBS_PROPERTY_GROUP) {
			collect_color_values(obs_property_group_content(p), settings, out);
			continue;
		}
		const std::string key = text_or_empty(obs_property_name(p));
		if (!is_color_property(p) || !settings.contains(key) || !settings[key].is_number_integer())
			continue;
		const long long color = settings[key].get<long long>();
		std::string text = obs_color_hex(color);
		const int alpha = obs_color_alpha(color);
		if (obs_property_get_type(p) == OBS_PROPERTY_COLOR_ALPHA && alpha != 255) {
			char suffix[3];
			std::snprintf(suffix, sizeof(suffix), "%02X", alpha);
			text += suffix;
		}
		out[key] = text;
	}
}

json list_options(obs_properties_t *props)
{
	json out = json::object();
	obs_property_t *p = obs_properties_first(props);
	while (p) {
		const obs_property_type type = obs_property_get_type(p);
		if (type == OBS_PROPERTY_GROUP) {
			const json nested = list_options(obs_property_group_content(p));
			out.update(nested);
		} else if (type == OBS_PROPERTY_LIST) {
			const obs_combo_format format = obs_property_list_format(p);
			json options = json::array();
			const size_t count = obs_property_list_item_count(p);
			for (size_t i = 0; i < count; ++i) {
				json option = {{"label", text_or_empty(obs_property_list_item_name(p, i))}};
				switch (format) {
				case OBS_COMBO_FORMAT_INT:
					option["value"] = obs_property_list_item_int(p, i);
					break;
				case OBS_COMBO_FORMAT_FLOAT:
					option["value"] = obs_property_list_item_float(p, i);
					break;
				case OBS_COMBO_FORMAT_STRING:
					option["value"] = text_or_empty(obs_property_list_item_string(p, i));
					break;
				case OBS_COMBO_FORMAT_BOOL:
					option["value"] = obs_property_list_item_bool(p, i);
					break;
				case OBS_COMBO_FORMAT_INVALID:
					break;
				}
				if (obs_property_list_item_disabled(p, i))
					option["disabled"] = true;
				options.push_back(std::move(option));
			}
			out[text_or_empty(obs_property_name(p))] = {{"description",
								     text_or_empty(obs_property_description(p))},
								    {"options", std::move(options)}};
		}
		obs_property_next(&p);
	}
	return out;
}

bool collect_scene_item(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto *items = static_cast<json *>(param);
	obs_source_t *source = obs_sceneitem_get_source(item);
	json entry = {{"name", text_or_empty(obs_source_get_name(source))},
		      {"type_id", text_or_empty(obs_source_get_id(source))},
		      {"visible", obs_sceneitem_visible(item)},
		      {"placement", placement(item)},
		      {"locked", obs_sceneitem_locked(item)}};
	if (mark_matches(obs_scene_get_source(obs_sceneitem_get_scene(item)), source, item))
		entry["added_by_assistant"] = true;
	if (obs_sceneitem_is_group(item)) {
		json children = json::array();
		obs_sceneitem_group_enum_items(item, collect_scene_item, &children);
		entry["items"] = std::move(children);
	}
	items->push_back(std::move(entry));
	return true;
}

bool collect_source(void *param, obs_source_t *source)
{
	// 列挙の間は OBS がソースの一覧をロックしているため、参照を取るだけにして後で読む
	static_cast<std::vector<OBSSource> *>(param)->emplace_back(source);
	return true;
}

void append_inspected_settings(obs_source_t *source, json &out)
{
	OBSDataAutoRelease settings = obs_source_get_settings(source);
	PropertiesPtr props(obs_source_properties(source));
	json current = json::object();
	const auto all = data_to_json(settings, true);
	const std::string type = obs_source_get_id(source);
	for (const auto &field : all.items()) {
		auto *p = props ? obs_properties_get(props.get(), field.key().c_str()) : nullptr;
		if (!p || obs_property_get_type(p) == OBS_PROPERTY_PATH ||
		    obs_property_get_type(p) == OBS_PROPERTY_TEXT || !allows_setting(type, field.key(), field.value()))
			continue;
		current[field.key()] = field.value();
	}
	json options = json::object();
	if (props) {
		const auto choices = list_options(props.get());
		for (const auto &field : choices.items())
			if (auto *p = obs_properties_get(props.get(), field.key().c_str());
			    p && obs_property_visible(p) && obs_property_enabled(p) &&
			    obs_property_list_type(p) != OBS_COMBO_TYPE_EDITABLE &&
			    allows_setting(type, field.key(), false) &&
			    std::all_of(field.value().at("options").begin(), field.value().at("options").end(),
					[&](const json &v) {
						return v.contains("value") &&
						       allows_setting(type, field.key(), v.at("value"));
					}))
				options[field.key()] = field.value();
	}
	json colors = json::object();
	if (props)
		collect_color_values(props.get(), current, colors);

	out["settings"] = std::move(current);
	out["property_options"] = std::move(options);
	if (!colors.empty())
		out["color_values"] = std::move(colors);
}

struct FilterList {
	json &items;
	const InspectAllowed &allowed;
};
void collect_filter(obs_source_t *parent, obs_source_t *filter, void *param)
{
	auto &list = *static_cast<FilterList *>(param);
	const std::string name = text_or_empty(obs_source_get_name(filter));
	json entry = {{"name", name},
		      {"type_id", text_or_empty(obs_source_get_id(filter))},
		      {"enabled", obs_source_enabled(filter)},
		      {"index", obs_source_filter_get_index(parent, filter)}};
	if (list.allowed && list.allowed(name))
		append_inspected_settings(filter, entry);
	else
		entry["inspection_required"] = true;
	if (mark_matches(parent, filter, nullptr))
		entry["added_by_assistant"] = true;
	list.items.push_back(std::move(entry));
}

double percent(uint64_t part, uint64_t total)
{
	return total ? round_to(100.0 * static_cast<double>(part) / static_cast<double>(total), 0.01) : 0.0;
}

} // namespace

void start_cpu_usage_monitor()
{
	if (!g_cpu_info) {
		g_cpu_info = os_cpu_usage_info_start();
		g_cpu_last_query_ns = os_gettime_ns();
	}
}

void stop_cpu_usage_monitor()
{
	os_cpu_usage_info_destroy(g_cpu_info);
	g_cpu_info = nullptr;
}

std::string read_obs_status()
{
	json out;
	out["obs_version"] = text_or_empty(obs_get_version_string());
	out["os"] = QSysInfo::prettyProductName().toStdString() + " (kernel " +
		    QSysInfo::kernelVersion().toStdString() + ", " + QSysInfo::currentCpuArchitecture().toStdString() +
		    ")";

	obs_video_info ovi = {};
	if (obs_get_video_info(&ovi)) {
		out["video"] = {
			{"base_width_px", ovi.base_width},
			{"base_height_px", ovi.base_height},
			{"output_width_px", ovi.output_width},
			{"output_height_px", ovi.output_height},
			{"fps", ovi.fps_den ? round_to(static_cast<double>(ovi.fps_num) / ovi.fps_den, 0.01) : 0.0},
			{"fps_fraction", std::to_string(ovi.fps_num) + "/" + std::to_string(ovi.fps_den)},
		};
	}

	config_t *config = obs_frontend_get_profile_config();
	if (config) {
		const OutputMode mode = output_mode(config);
		json output = {{"mode", mode == OutputMode::Advanced ? "Advanced" : "Simple"}};
		json settings = config_values(config, "Video",
					      {"BaseCX", "BaseCY", "OutputCX", "OutputCY", "FPSType", "FPSCommon",
					       "FPSInt", "FPSNum", "FPSDen"});
		if (mode == OutputMode::Simple) {
			settings.update(
				config_values(config, "SimpleOutput",
					      {"StreamEncoder", "VBitrate", "ABitrate", "Preset", "QSVPreset",
					       "NVENCPreset2", "AMDPreset", "AMDAV1Preset", "UseAdvanced",
					       "x264Settings", "RecFormat2", "RecQuality", "RecEncoder", "RecTracks"}));
		} else {
			settings.update(config_values(config, "AdvOut",
						      {"Encoder", "RecEncoder", "RecFormat2", "TrackIndex", "RecTracks",
						       "Rescale", "RescaleRes", "RecRescale", "RecRescaleRes",
						       "RecType", "Track1Bitrate", "Track2Bitrate", "Track3Bitrate",
						       "Track4Bitrate", "Track5Bitrate", "Track6Bitrate"}));
			output["streamEncoder.json"] = read_profile_json("streamEncoder.json");
			if (!encoder_id_for(config, OutputKey::Kind::RecordEncoderJson).empty())
				output["recordEncoder.json"] = read_profile_json("recordEncoder.json");
		}
		output["settings"] = std::move(settings);
		// 映像エンコーダの選択肢を設定画面と同じ名前で渡し、モデルが手順の案内で正しい名前を書けるようにする
		json choices = json::array();
		if (mode == OutputMode::Simple) {
			for (const auto &choice : simple_encoder_choices()) {
				if (obs_get_encoder_codec(choice.encoder_id))
					choices.push_back(
						{{"value", choice.value}, {"label", obs_ui_text(choice.locale_key)}});
			}
		} else {
			const char *id = nullptr;
			for (size_t i = 0; obs_enum_encoder_types(i, &id); ++i) {
				if (obs_get_encoder_type(id) != OBS_ENCODER_VIDEO ||
				    (obs_get_encoder_caps(id) &
				     (OBS_ENCODER_CAP_DEPRECATED | OBS_ENCODER_CAP_INTERNAL)))
					continue;
				choices.push_back(
					{{"value", id}, {"label", text_or_empty(obs_encoder_get_display_name(id))}});
			}
		}
		output["video_encoder_choices"] = std::move(choices);
		out["output"] = std::move(output);
	}

	// 配信キーなどを含む設定全体を送らず、サービス名に絞る
	obs_service_t *service = obs_frontend_get_streaming_service();
	if (service) {
		OBSDataAutoRelease service_settings = obs_service_get_settings(service);
		out["streaming_service"] = {{"type_id", text_or_empty(obs_service_get_id(service))},
					    {"service",
					     text_or_empty(obs_data_get_string(service_settings, "service"))}};
	}

	const OutputActivity activity = current_output_activity();
	out["active"] = {{"streaming", activity.streaming},
			 {"recording", activity.recording},
			 {"replay_buffer", activity.replay_buffer},
			 {"virtual_camera", activity.virtual_camera},
			 {"any_output_video_active", activity.video_active}};

	OBSOutputAutoRelease stream_output = obs_frontend_get_streaming_output();
	if (stream_output && activity.streaming) {
		const int dropped = obs_output_get_frames_dropped(stream_output);
		const int total = obs_output_get_total_frames(stream_output);
		out["streaming_network"] = {
			{"dropped_frames", dropped},
			{"total_frames", total},
			{"dropped_percent", percent(static_cast<uint64_t>(std::max(dropped, 0)),
						    static_cast<uint64_t>(std::max(total, 0)))},
			{"congestion_0_to_1",
			 round_to(static_cast<double>(obs_output_get_congestion(stream_output)), 0.01)},
		};
	}

	// OBS の起動か映像の設定の変更からの累計
	const uint32_t rendered = obs_get_total_frames();
	const uint32_t lagged = obs_get_lagged_frames();
	out["rendering_lag"] = {{"missed_frames", lagged},
				{"total_frames", rendered},
				{"missed_percent", percent(lagged, rendered)},
				{"counted_since", "OBS start"}};
	video_t *video = obs_get_video();
	if (video) {
		const uint32_t encoded = video_output_get_total_frames(video);
		const uint32_t skipped = video_output_get_skipped_frames(video);
		out["encoding_lag"] = {{"skipped_frames", skipped},
				       {"total_frames", encoded},
				       {"skipped_percent", percent(skipped, encoded)},
				       {"counted_since", "last video reset"}};
	}

	out["active_fps"] = round_to(obs_get_active_fps(), 0.01);
	out["average_render_time_ms"] = round_to(static_cast<double>(obs_get_average_frame_time_ns()) / 1e6, 0.01);
	out["memory_usage_mb"] = round_to(static_cast<double>(os_get_proc_resident_size()) / (1024.0 * 1024.0), 0.1);
	if (g_cpu_info) {
		const uint64_t now = os_gettime_ns();
		out["cpu_usage_percent"] = round_to(os_cpu_usage_info_query(g_cpu_info), 0.1);
		out["cpu_usage_averaged_over_s"] = round_to(static_cast<double>(now - g_cpu_last_query_ns) / 1e9, 0.1);
		g_cpu_last_query_ns = now;
	}
	return finish_json(out);
}

// 列挙と明示選択後のプロパティ取得を分離する。自由入力や機器選択を含む型は手動に戻す。
static json selected_properties(obs_properties_t *props, const std::string &type)
{
	if (!props)
		return {{"error", "No properties to inspect."}};
	json fields = json::object();
	const auto options = list_options(props);
	for (auto *p = obs_properties_first(props); p; obs_property_next(&p)) {
		const auto key = text_or_empty(obs_property_name(p));
		if (!allows_setting(type, key, false))
			return {{"error", "Manual setup required for protected input."}};
		json field = {{"label", property_label(p, key)},
			      {"visible", obs_property_visible(p)},
			      {"enabled", obs_property_enabled(p)}};
		switch (obs_property_get_type(p)) {
		case OBS_PROPERTY_INT:
			field["type"] = "integer";
			field["min"] = obs_property_int_min(p);
			field["max"] = obs_property_int_max(p);
			break;
		case OBS_PROPERTY_FLOAT:
			field["type"] = "number";
			field["min"] = obs_property_float_min(p);
			field["max"] = obs_property_float_max(p);
			break;
		case OBS_PROPERTY_BOOL:
			field["type"] = "boolean";
			break;
		case OBS_PROPERTY_COLOR:
		case OBS_PROPERTY_COLOR_ALPHA:
			field["type"] = "color";
			break;
		case OBS_PROPERTY_LIST: {
			if (obs_property_list_type(p) == OBS_COMBO_TYPE_EDITABLE)
				return {{"error", "Manual setup required for editable choices."}};
			field["type"] = "choice";
			field["options"] = options.at(key).at("options");
			for (const auto &candidate : field["options"])
				if (!candidate.contains("value") || !allows_setting(type, key, candidate["value"]))
					return {{"error", "Protected choices require manual setup."}};
			if (audio_selector(key) && obs_property_list_format(p) == OBS_COMBO_FORMAT_STRING) {
				// 音声の入力先を特定できる候補だけを示す。未選択とミックスを区別する。
				json inputs = json::array();
				for (auto option : field.at("options")) {
					const auto name = option.value("value", "");
					if (name.empty()) {
						inputs.push_back(option);
						continue;
					}
					OBSSourceAutoRelease source = obs_get_source_by_name(name.c_str());
					if (!source || !(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO))
						continue;
					option["uuid"] = text_or_empty(obs_source_get_uuid(source));
					if (option["uuid"] != "")
						inputs.push_back(option);
				}
				field["type"] = "source_choice";
				field["awaiting_audio"] =
					std::none_of(inputs.begin(), inputs.end(),
						     [](const json &item) { return item.contains("uuid"); });
				field["options"] = inputs;
			}
			break;
		}
		default:
			return {{"error", "Unsupported property. Configure this type manually in OBS."}};
		}
		fields[key] = field;
	}
	if (fields.empty())
		return {{"error", "No editable settings."}};
	return {{"properties", fields}};
}

static json inspect_selected(const Selection &s, obs_properties_t *props, const json &settings)
{
	if (!s.file.empty())
		return {{"asset", s.type == "image_source" ? "PNG" : "WAV"}};
	if (props) {
		OBSDataAutoRelease config = obs_get_source_defaults(s.type.c_str());
		OBSDataAutoRelease values = obs_data_create_from_json(dump_json(settings).c_str());
		if (config) {
			obs_data_apply(config, values);
			obs_properties_apply_settings(props, config);
		}
	}
	return selected_properties(props, s.type);
}

std::string read_selected_type(const Selection &s)
{
	if (!still_selected(s))
		return R"({"error":"Selection changed. Select again."})";
	PropertiesPtr props(s.file.empty() ? obs_get_source_properties(s.type.c_str()) : nullptr);
	auto out = inspect_selected(s, props.get(), json::object());
	out["type_id"] = s.type;
	out["category"] = s.filter ? "filter" : "input";
	out["selection"] = s.ref;
	return finish_json(out);
}

std::string read_source_types(size_t offset)
{
	json types = json::array();
	// 登録情報の列挙で個々のプラグインの設定取得を呼ばない。
	for (bool filter : {false, true}) {
		const char *id = nullptr;
		for (size_t i = 0; filter ? obs_enum_filter_types(i, &id) : obs_enum_input_types(i, &id); ++i) {
			if (!id)
				continue;
			const auto flags = obs_get_source_output_flags(id);
			const bool disabled = (flags & (OBS_SOURCE_DEPRECATED | OBS_SOURCE_CAP_DISABLED)) != 0;
			json add = nullptr;
			for (const auto &kind : add_kinds())
				if (!disabled && kind.is_filter == filter && std::strcmp(id, kind.obs_id) == 0)
					add = kind.name;
			types.push_back({{"type_id", id},
					 {"category", filter ? "filter" : "input"},
					 {"display_name", text_or_empty(obs_source_get_display_name(id))},
					 {"route", selection_route(id, filter)},
					 {"add_kind", add},
					 {"disabled_or_deprecated", disabled}});
		}
	}
	return type_page(types, offset);
}

std::string read_obs_setups()
{
	return finish_json(obs_setups());
}

std::string read_scenes_and_sources(size_t offset)
{
	json out;
	OBSSourceAutoRelease current = obs_frontend_get_current_scene();
	out["scene_controls"] = scene_controls();
	out["current_scene"] = current ? text_or_empty(obs_source_get_name(current)) : std::string();

	json scenes = json::array();
	obs_frontend_source_list list = {};
	obs_frontend_get_scenes(&list);
	for (size_t i = 0; i < list.sources.num; ++i) {
		obs_source_t *scene_source = list.sources.array[i];
		json items = json::array();
		obs_scene_t *scene = obs_scene_from_source(scene_source);
		if (scene)
			obs_scene_enum_items(scene, collect_scene_item, &items);
		scenes.push_back(
			{{"name", text_or_empty(obs_source_get_name(scene_source))}, {"items", std::move(items)}});
	}
	obs_frontend_source_list_free(&list);
	out["scenes"] = std::move(scenes);

	std::vector<OBSSource> sources;
	obs_enum_sources(collect_source, &sources);
	json audio = json::array();
	for (const auto &source : sources) {
		if (!has_audio(source))
			continue;
		audio.push_back({
			{"name", text_or_empty(obs_source_get_name(source))},
			{"type_id", text_or_empty(obs_source_get_id(source))},
			{"volume_db", volume_db(obs_source_get_volume(source))},
			{"muted", obs_source_muted(source)},
			{"monitoring", monitoring_name(obs_source_get_monitoring_enabled(source))},
			{"sync_offset_ms", obs_source_get_sync_offset(source) / 1000000},
			{"tracks", mixers_to_tracks(obs_source_get_audio_mixers(source))},
		});
	}
	out["audio_sources"] = std::move(audio);
	return scene_page(out, offset);
}

std::string read_source_details(const std::string &source_name, const InspectAllowed &allowed)
{
	OBSSourceAutoRelease source = obs_get_source_by_name(source_name.c_str());
	if (!source)
		return finish_json({{"error", "source not found"}, {"source", source_name}});

	json filters = json::array();
	FilterList list{filters, allowed};
	obs_source_enum_filters(source, collect_filter, &list);
	if (!allowed || !allowed(""))
		return finish_json({{"name", source_name},
				    {"type_id", text_or_empty(obs_source_get_id(source))},
				    {"filters", filters},
				    {"inspection_required", true}});
	json out = {{"name", source_name},
		    {"type_id", text_or_empty(obs_source_get_id(source))},
		    {"filters", std::move(filters)}};
	append_inspected_settings(source, out);
	return finish_json(out);
}

std::string read_obs_log()
{
	BPtr<char> dir = os_get_config_path_ptr("obs-studio/logs");
	if (!dir)
		return "The OBS log folder could not be located.";

	std::vector<std::string> names;
	os_dir_t *handle = os_opendir(dir);
	if (!handle)
		return "The OBS log folder could not be opened.";
	while (os_dirent *entry = os_readdir(handle)) {
		if (!entry->directory)
			names.emplace_back(entry->d_name);
	}
	os_closedir(handle);

	const std::string latest = pick_latest_log_file(names);
	if (latest.empty())
		return "No OBS log file was found.";
	BPtr<char> content = os_quick_read_utf8_file((std::string(dir.Get()) + "/" + latest).c_str());
	if (!content)
		return "The OBS log file could not be read: " + latest;
	return limit_tail(mask_secrets_in_text(last_lines(collapse_repeated_lines(content.Get()), kLogLines)));
}

OutputActivity current_output_activity()
{
	return activity_now();
}

bool settings_dialog_open()
{
	const QWidget *modal = QApplication::activeModalWidget();
	return modal && modal->objectName() == QStringLiteral("OBSBasicSettings");
}

bool revert_change(const json &entry)
{
	std::string error;
	if (current_output_activity().any() || !observed_change(entry, false, error))
		return false;
	if (entry.contains("before_user_set")) {
		auto change = change_from_entry(entry);
		change.value = entry.at("after");
		json current;
		ProposalItem item;
		if (!prepare_change(change, current_output_activity(), current, item, error) ||
		    !current.value("before_user_set", false))
			return false;
	}
	return write_change(entry, false, error) && observed_change(entry, true, error);
}
Parsed<Proposal> prepare_change_proposal(const ChangeRequest &request)
{
	Parsed<Proposal> result;
	Proposal &proposal = result.value;
	proposal.tool = kToolChangeSettings;
	proposal.reason = request.reason;

	const OutputActivity activity = current_output_activity();
	json entries = json::array();
	const bool restoring = request.restore_proposal_id != 0;
	const auto originals = restoring ? undo_sequence(request.restore_entries) : json::array();
	const size_t count = restoring ? originals.size() : request.changes.size();
	for (size_t i = 0; i < count; ++i) {
		const json *original = restoring ? &originals.at(i) : nullptr;
		Change change = original ? change_from_entry(*original) : request.changes[i];
		if ((change.target == ChangeTarget::SourcePlacement || change.target == ChangeTarget::FilterOrder) &&
		    !restoring && count != 1) {
			result.error = "Submit each layout change separately.";
			return result;
		}
		if (original)
			change.value = original->at("before");
		json entry;
		ProposalItem item;
		std::string error;
		if (!prepare_change(change, activity, entry, item, error)) {
			result.error = "changes[" + std::to_string(i) + "]: " + error;
			return result;
		}
		if (original) {
			if (!matches_applied_value(entry, *original) ||
			    (entry.contains("order") && entry.at("order") != original->at("order"))) {
				result.error = "The target or its value has changed; do not restore it.";
				return result;
			}
			entry["restore"] = *original;
			entry["restore"].erase("restore");
		}
		for (const auto &previous : entries)
			if (previous.at("identity") == entry.at("identity") && previous.at("key") == entry.at("key") &&
			    previous.at("target") == entry.at("target")) {
				result.error = "Duplicate change to the same setting.";
				return result;
			}
		proposal.items.push_back(std::move(item));
		entries.push_back(std::move(entry));
		if ((activity.streaming || activity.recording) && changes_audio_immediately(change.target))
			proposal.live_audio = true;
	}
	proposal.apply_data = {{"kind", "change"}, {"changes", std::move(entries)}};
	proposal.apply_data["activity"] = output_snapshot(activity);
	result.ok = true;
	return result;
}

Parsed<Proposal> prepare_add_proposal(const AddRequest &request, const Selection *selection, bool pending_audio,
				      const std::string &future_parent_type)
{
	Parsed<Proposal> result;
	Proposal &proposal = result.value;
	proposal.tool = kToolAddItem;
	proposal.reason = request.reason;

	if (selection && (!still_selected(*selection) || selection->ref != request.selection || request.kind ||
			  !(selection->filter ? request.scene : request.source).empty())) {
		result.error = "Selection changed or destination does not match.";
		return result;
	}
	AddKindInfo selected{AddKind::Selected, "selected", selection ? selection->type.c_str() : "",
			     selection && selection->filter};
	const AddKindInfo *kind = selection ? &selected : request.kind;
	if (!kind) {
		result.error = "kind is not one of the allowed kinds";
		return result;
	}
	if ((!selection && kind != find_add_kind(kind->name)) || !request.settings.is_object()) {
		result.error = "Invalid addition";
		return result;
	}
	if (!add_kind_available(*kind, result.error))
		return result;
	const OutputActivity activity = current_output_activity();
	if (selection && activity.any()) {
		result.error = "Stop active outputs before adding a dock selection.";
		return result;
	}
	proposal.live_audio = (activity.streaming || activity.recording) && changes_audio_immediately(kind->kind);

	const std::string parent_name = kind->is_filter ? request.source : request.scene;
	OBSSourceAutoRelease parent = obs_get_source_by_name(parent_name.c_str());
	if (parent && text_or_empty(obs_source_get_uuid(parent)).empty()) {
		result.error = "Unable to identify the parent.";
		return result;
	}
	const std::string type_name = text_or_empty(obs_source_get_display_name(kind->obs_id));
	ProposalItem item;
	if (kind->is_filter) {
		if ((!parent && future_parent_type.empty()) || (parent && !future_parent_type.empty())) {
			result.error = "source not found: " + parent_name;
			return result;
		}
		OBSSourceAutoRelease existing = parent ? obs_source_get_filter_by_name(parent, request.name.c_str())
						       : nullptr;
		if (existing) {
			result.error = "a filter with this name already exists on " + parent_name + ": " + request.name;
			return result;
		}
		// 音声のフィルターは音声を持つソースに、映像のフィルターは映像を持つソースにだけ付けられる
		const uint32_t needs = obs_get_source_output_flags(kind->obs_id) &
				       (OBS_SOURCE_AUDIO | OBS_SOURCE_VIDEO);
		if (((parent ? obs_source_get_output_flags(parent)
			     : obs_get_source_output_flags(future_parent_type.c_str())) &
		     needs) != needs) {
			result.error =
				std::string("this filter cannot be attached to ") + parent_name +
				((needs & OBS_SOURCE_AUDIO) ? " because it has no audio" : " because it has no video");
			return result;
		}
		item.label = localized("Proposal.AddFilter", {parent_name, request.name, type_name});
	} else {
		if (!parent || !obs_scene_from_source(parent)) {
			result.error = "scene not found: " + parent_name;
			return result;
		}
		OBSSourceAutoRelease existing = obs_get_source_by_name(request.name.c_str());
		if (existing) {
			result.error = "a source with this name already exists: " + request.name;
			return result;
		}
		item.label = localized("Proposal.AddSource", {parent_name, request.name, type_name});
	}
	json settings = request.settings;
	PropertiesPtr props(selection && !selection->file.empty() ? nullptr : obs_get_source_properties(kind->obs_id));
	json inspected;
	if (selection) {
		// プロパティのコールバックに未検査の値を渡さない。
		if (!settings.empty()) {
			auto base = inspect_selected(*selection, props.get(), json::object());
			if (!base.contains("properties")) {
				result.error = "Cannot configure this type.";
				return result;
			}
			for (auto &v : settings.items()) {
				auto *property = obs_properties_get(props.get(), v.key().c_str());
				if (!property || !normalize_color_value(property, v.key(), v.value(), result.error) ||
				    !check_setting(kind->obs_id, property, v.key(), v.value(), result.error)) {
					if (result.error.empty())
						result.error = "Unknown property.";
					return result;
				}
			}
		}
		inspected = inspect_selected(*selection, props.get(), settings);
		if (inspected.contains("error")) {
			result.error = inspected.at("error").get<std::string>();
			return result;
		}
		if (!pending_audio && inspected.contains("properties")) {
			for (const auto &field : inspected.at("properties"))
				if (field.value("awaiting_audio", false)) {
					result.error =
						"No matching audio source. Add the audio source first and inspect again.";
					return result;
				}
		}
		for (const auto &v : settings.items()) {
			if (!inspected.contains("properties") || !inspected.at("properties").contains(v.key())) {
				result.error = "Unknown or protected setting.";
				return result;
			}
			auto &field = inspected.at("properties").at(v.key());
			if (!field.value("visible", false) || !field.value("enabled", false)) {
				result.error = "Setting is hidden or disabled.";
				return result;
			}
			if (field.contains("options") &&
			    std::none_of(
				    field.at("options").begin(), field.at("options").end(), [&](const json &option) {
					    return option.at("value") == v.value() && !option.value("disabled", false);
				    })) {
				result.error = "Choice unavailable. Inspect the type again.";
				return result;
			}
		}
	}
	if (!props && !settings.empty()) {
		result.error = "No settings available for this type.";
		return result;
	}
	if (settings.is_object()) {
		for (auto it = settings.begin(); it != settings.end(); ++it) {
			auto *property = obs_properties_get(props.get(), it.key().c_str());
			if (!normalize_color_value(property, it.key(), it.value(), result.error) ||
			    !check_setting(kind->obs_id, property, it.key(), it.value(), result.error))
				return result;
		}
	}
	item.kind = ProposalItemKind::Add;
	item.after = add_settings_text(props.get(), settings);
	if (selection) {
		item.after += "\n" + (selection->file.empty() ? localized("Proposal.Selected", {})
							      : localized("Proposal.LocalFile", {selection->ref}));
	}
	// remove_item の引数と同じ形で記録する。追加を元に戻す提案にそのまま使える
	item.record = {{"kind", kind->is_filter ? "filter" : "source"},
		       {"source", kind->is_filter ? json(parent_name) : json()},
		       {"scene", kind->is_filter ? json() : json(parent_name)},
		       {"name", request.name}};
	proposal.items.push_back(std::move(item));
	proposal.apply_data = {
		{"kind", "add"},          {"kind_name", kind->name},
		{"obs_id", kind->obs_id}, {"is_filter", kind->is_filter},
		{"parent", parent_name},  {"parent_uuid", parent ? text_or_empty(obs_source_get_uuid(parent)) : ""},
		{"name", request.name},   {"settings", settings}};
	if (selection) {
		proposal.apply_data["selection"] = selection->ref;
		proposal.apply_data["inspected"] = inspected;
	}
	proposal.apply_data["activity"] = output_snapshot(activity);
	result.ok = true;
	return result;
}

Parsed<Proposal> prepare_remove_proposal(const RemoveRequest &request)
{
	Parsed<Proposal> result;
	Proposal &proposal = result.value;
	proposal.tool = kToolRemoveItem;
	proposal.reason = request.reason;

	const std::string parent_name = request.is_filter ? request.source : request.scene;
	RemovalTarget target;
	if (!locate_removal(request.is_filter, parent_name, request.name, target, result.error))
		return result;
	const std::string obs_id = text_or_empty(obs_source_get_id(target.item));
	const std::string type_name = text_or_empty(obs_source_get_display_name(obs_id.c_str()));
	const OutputActivity activity = current_output_activity();
	proposal.live_audio = (activity.streaming || activity.recording) && has_audio(target.item);

	ProposalItem item;
	item.kind = ProposalItemKind::Remove;
	item.label = request.is_filter ? localized("Proposal.RemoveFilter", {parent_name, request.name, type_name})
				       : localized("Proposal.RemoveSource", {parent_name, request.name, type_name});
	item.record = {{"kind", request.is_filter ? "filter" : "source"},
		       {"source", nullable_text(request.source)},
		       {"scene", nullable_text(request.scene)},
		       {"name", request.name}};
	proposal.items.push_back(std::move(item));
	proposal.apply_data = {
		{"kind", "remove"},      {"identity", item_identity(target.parent, target.item, target.scene_item)},
		{"obs_id", obs_id},      {"is_filter", request.is_filter},
		{"parent", parent_name}, {"name", request.name}};
	proposal.apply_data["activity"] = output_snapshot(activity);
	result.ok = true;
	return result;
}

static bool browser_operation(const Proposal &proposal)
{
	const auto &data = proposal.apply_data;
	return (proposal.tool == kToolAddItem || proposal.tool == kToolRemoveItem) && data.is_object() &&
	       data.value("obs_id", "") == "browser_source";
}

static std::unique_ptr<QCef> browser_panel()
{
	// OBS 33.0.3のobs-browserが公開するパネルAPI。別のABIでは仮想関数を呼ばない。
	constexpr int panel_version = 3;
	if (obs_browser_qcef_version() != panel_version)
		return {};
	return std::unique_ptr<QCef>(obs_browser_init_panel());
}

bool start_browser_if_needed(const Proposal &proposal)
{
	if (!browser_operation(proposal) || proposal.tool != kToolAddItem)
		return false;
	auto panel = browser_panel();
	return panel && !panel->init_browser();
}

bool apply_proposal(const Proposal &proposal, std::string &error, const Selection *selection, CreatedItem *created)
{
	// 初期化中の破棄を避ける。追加失敗時にも直ちに破棄されるため、作成前から照合する。
	if (browser_operation(proposal)) {
		auto panel = browser_panel();
		if (!panel || !panel->initialized()) {
			error = obs_module_text("Error.BrowserNotReady");
			return false;
		}
	}
	const json &data = proposal.apply_data;
	const std::string kind = data.is_object() ? data.value("kind", "") : std::string();
	if (proposal.state != ProposalState::Pending || !data.is_object() || !data.contains("activity") ||
	    data.at("activity") != output_snapshot(current_output_activity())) {
		error = "Output activity changed. Review a new proposal.";
		return false;
	}
	if (kind == "add" && proposal.tool == kToolAddItem) {
		AddRequest request;
		request.kind = find_add_kind(data.value("kind_name", ""));
		request.selection = data.value("selection", "");
		if (!request.kind && !selection) {
			error = "Unknown addition.";
			return false;
		}
		((selection ? selection->filter : request.kind->is_filter) ? request.source : request.scene) =
			data.at("parent").get<std::string>();
		request.name = data.at("name").get<std::string>();
		request.settings = data.at("settings");
		const auto current = prepare_add_proposal(request, selection);
		if (!current.ok || current.value.apply_data != data) {
			error = current.ok ? "The target or available settings changed. Review a new proposal."
					   : current.error;
			return false;
		}
		return add_item_now(data, selection, error, created);
	}
	if (kind == "remove" && proposal.tool == kToolRemoveItem)
		return remove_marked_item(data, error);
	if (kind == "change" && proposal.tool == kToolChangeSettings && data.contains("changes")) {
		const auto &changes = data.at("changes");
		const auto activity = current_output_activity();
		for (const auto &entry : changes) {
			Change change = change_from_entry(entry);
			change.value = entry.at("after");
			json current;
			ProposalItem item;
			if (!prepare_change(change, activity, current, item, error))
				return false;
			auto expected = entry;
			expected.erase("restore");
			if (current.at("identity") != expected.at("identity")) {
				error = "The target changed while waiting for approval.";
				return false;
			}
			if (current != expected || (!proposal.live_audio && changes_audio_immediately(change.target) &&
						    (activity.streaming || activity.recording))) {
				error = "OBS changed while waiting for approval. Read the current state and propose again.";
				return false;
			}
		}
		return write_changes(changes, error);
	}
	error = "the proposal data is invalid";
	return false;
}

} // namespace aia
