#include "change-request.h"
#include "secrets.h"

#include <limits>
#include <set>
#include <algorithm>
#include <cctype>

namespace aia {

namespace {

using nlohmann::json;

std::string string_or_empty(const json &object, const char *key)
{
	const auto it = object.find(key);
	return it != object.end() && it->is_string() &&
			       it->get_ref<const std::string &>().find('\0') == std::string::npos
		       ? it->get<std::string>()
		       : std::string();
}

std::string check_value(const ChangeTargetInfo &info, const json &value)
{
	switch (info.target) {
	case ChangeTarget::FilterOrder:
		return value.is_number_integer() && value >= 0 ? std::string() : "Expected a filter index.";
	case ChangeTarget::SourcePlacement:
		if (!value.is_object() || value.size() != 5)
			return "Expected a placement.";
		for (const char *key : {"x", "y", "width", "height", "order"})
			if (!value.contains(key) || !value.at(key).is_number_integer())
				return "Expected integer placement values.";
		return {};
	case ChangeTarget::SourceVisibility:
	case ChangeTarget::FilterEnabled:
	case ChangeTarget::AudioMute:
		return value.is_boolean() ? std::string() : "value_json must be true or false";
	case ChangeTarget::AudioVolumeDb:
		if (!value.is_number())
			return "value_json must be a number in dB";
		if (value.get<double>() < kMinVolumeDb || value.get<double>() > kMaxVolumeDb)
			return "volume must be between -100 and 0 dB. Use a gain filter to amplify";
		return std::string();
	case ChangeTarget::AudioMonitoring: {
		const std::string v = value.is_string() ? value.get<std::string>() : std::string();
		if (v == kMonitoringOff || v == kMonitoringAndOutput)
			return std::string();
		return "value_json must be \"off\" or \"monitor_and_output\"";
	}
	case ChangeTarget::AudioSyncOffsetMs:
		if (!value.is_number_integer())
			return "value_json must be an integer in milliseconds";
		if (value.get<long long>() < kMinSyncOffsetMs || value.get<long long>() > kMaxSyncOffsetMs)
			return "sync offset must be between -950 and 20000 ms";
		return std::string();
	case ChangeTarget::AudioTracks: {
		if (!value.is_array())
			return "value_json must be an array of enabled track numbers (1-6)";
		for (const auto &track : value) {
			if (!track.is_number_integer() || track.get<int>() < 1 || track.get<int>() > 6)
				return "track numbers must be integers from 1 to 6";
		}
		return std::string();
	}
	case ChangeTarget::SourceSetting:
	case ChangeTarget::FilterSetting:
	case ChangeTarget::OutputSetting:
	case ChangeTarget::VideoSetting:
		return value.is_null() ? "value_json must not be null" : std::string();
	}
	return "unknown target";
}

} // namespace

const std::vector<ChangeTargetInfo> &change_targets()
{
	static const std::vector<ChangeTargetInfo> targets = {
		{ChangeTarget::SourceSetting, "source_setting", false, true, false, true},
		{ChangeTarget::FilterSetting, "filter_setting", false, true, true, true},
		{ChangeTarget::SourcePlacement, "source_placement", true, true, false, false},
		{ChangeTarget::FilterOrder, "filter_order", false, true, true, false},
		{ChangeTarget::SourceVisibility, "source_visibility", true, true, false, false},
		{ChangeTarget::FilterEnabled, "filter_enabled", false, true, true, false},
		{ChangeTarget::AudioMute, "audio_mute", false, true, false, false},
		{ChangeTarget::AudioVolumeDb, "audio_volume_db", false, true, false, false},
		{ChangeTarget::AudioMonitoring, "audio_monitoring", false, true, false, false},
		{ChangeTarget::AudioSyncOffsetMs, "audio_sync_offset_ms", false, true, false, false},
		{ChangeTarget::AudioTracks, "audio_tracks", false, true, false, false},
		{ChangeTarget::OutputSetting, "output_setting", false, false, false, true},
		{ChangeTarget::VideoSetting, "video_setting", false, false, false, true},
	};
	return targets;
}

const ChangeTargetInfo *find_change_target(const std::string &name)
{
	for (const auto &info : change_targets()) {
		if (name == info.name)
			return &info;
	}
	return nullptr;
}

static bool contains_mask(const json &value)
{
	if (value.is_string()) {
		const auto &s = value.get_ref<const std::string &>();
		return s == kMaskedValue || s.find("=***") != std::string::npos ||
		       s.find("/***") != std::string::npos || s.find("Bearer ***") != std::string::npos;
	}
	if (value.is_structured())
		for (const auto &child : value)
			if (contains_mask(child))
				return true;
	return false;
}

bool allows_setting(const std::string &type_id, const std::string &key, const json &value)
{
	if (key.empty() || key.find('\0') != std::string::npos || is_secret_field_name(key) || value.is_structured() ||
	    value.is_null() || value.is_discarded() || contains_mask(value))
		return false;
	std::string field = key;
	std::transform(field.begin(), field.end(), field.begin(),
		       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	if (type_id == "image_source" && field != "linear_alpha" && field != "unload")
		return false;
	if (type_id == "ffmpeg_source" && field != "looping" && field != "restart_on_activate" &&
	    field != "close_when_inactive" && field != "clear_on_media_end" && field != "speed_percent")
		return false;
	if (field.find("device") != std::string::npos || field == "input" || field == "playlist" ||
	    field == "is_local_file" || field == "local_file" || field == "file" || field == "path" ||
	    field == "file_path" || field == "input_format" || field == "ffmpeg_options" || field == "css" ||
	    field == "local_file_path" || field == "reroute_audio_device")
		return false;
	if (value.is_string() && value.get_ref<const std::string &>().find('\0') != std::string::npos)
		return false;
	if (field == "url") {
		if (type_id != "browser_source" || key != "url" || !value.is_string())
			return false;
		const auto &url = value.get_ref<const std::string &>();
		return (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0) &&
		       url.find_first_of(" \t\n\r\\") == std::string::npos;
	}
	if (!value.is_string())
		return true;
	const auto &s = value.get_ref<const std::string &>();
	return s.find("://") == std::string::npos && s.rfind("file:", 0) != 0 && s.find('\\') == std::string::npos &&
	       s.find('/') == std::string::npos;
}

Parsed<ChangeRequest> parse_change_settings(const std::string &arguments)
{
	Parsed<ChangeRequest> result;
	const json args = json::parse(arguments, nullptr, false);
	if (args.is_discarded() || !args.is_object()) {
		result.error = "arguments must be a JSON object";
		return result;
	}
	result.value.reason = string_or_empty(args, "reason");
	const auto changes = args.find("changes");
	const auto restore = args.find("restore_proposal_id");
	if (restore != args.end() && !restore->is_null()) {
		if (!restore->is_number_integer() || *restore <= 0 || *restore > std::numeric_limits<int>::max() ||
		    changes == args.end() || !changes->is_array() || !changes->empty()) {
			result.error = "restore_proposal_id requires a positive ID and an empty changes array";
			return result;
		}
		result.value.restore_proposal_id = restore->get<int>();
		result.ok = true;
		return result;
	}
	if (changes == args.end() || !changes->is_array() || changes->empty()) {
		result.error = "changes must be a non-empty array";
		return result;
	}

	for (size_t i = 0; i < changes->size(); ++i) {
		const json &item = (*changes)[i];
		const std::string prefix = "changes[" + std::to_string(i) + "]: ";
		if (!item.is_object()) {
			result.error = prefix + "must be an object";
			return result;
		}
		const ChangeTargetInfo *info = find_change_target(string_or_empty(item, "target"));
		if (!info) {
			result.error = prefix + "unknown target";
			return result;
		}
		Change change;
		change.target = info->target;
		change.scene = string_or_empty(item, "scene");
		change.source = string_or_empty(item, "source");
		change.filter = string_or_empty(item, "filter");
		change.key = string_or_empty(item, "key");
		if ((info->needs_scene && change.scene.empty()) || (info->needs_source && change.source.empty()) ||
		    (info->needs_filter && change.filter.empty()) || (info->needs_key && change.key.empty())) {
			result.error = prefix + "missing scene, source, filter or key for target " + info->name;
			return result;
		}
		const std::string value_text = string_or_empty(item, "value_json");
		change.value = json::parse(value_text, nullptr, false);
		if (contains_mask(change.value)) {
			result.error = prefix + "do not write masked values; use restore_proposal_id to undo";
			return result;
		}
		if (change.value.is_discarded()) {
			result.error = prefix + "value_json is not valid JSON";
			return result;
		}
		if ((change.target == ChangeTarget::SourceSetting || change.target == ChangeTarget::FilterSetting) &&
		    !allows_setting(change.target == ChangeTarget::SourceSetting ? "browser_source" : "", change.key,
				    change.value)) {
			result.error = prefix + "This input requires manual selection in OBS.";
			return result;
		}
		const std::string value_error = check_value(*info, change.value);
		if (!value_error.empty()) {
			result.error = prefix + value_error;
			return result;
		}
		result.value.changes.push_back(std::move(change));
	}
	result.ok = true;
	return result;
}

Parsed<AddRequest> parse_add_item(const std::string &arguments)
{
	Parsed<AddRequest> result;
	const json args = json::parse(arguments, nullptr, false);
	if (args.is_discarded() || !args.is_object()) {
		result.error = "arguments must be a JSON object";
		return result;
	}
	AddRequest &request = result.value;
	request.reason = string_or_empty(args, "reason");
	const auto kind = string_or_empty(args, "kind");
	request.kind = find_add_kind(kind);
	request.selection = string_or_empty(args, "selection");
	if (kind == "selected") {
		if (request.selection.empty()) {
			result.error = "Select an item in the dock first.";
			return result;
		}
	} else if (!request.kind || !request.selection.empty()) {
		result.error = "kind is not one of the allowed kinds";
		return result;
	}
	request.source = string_or_empty(args, "source");
	request.scene = string_or_empty(args, "scene");
	request.name = string_or_empty(args, "name");
	if (request.name.empty()) {
		result.error = "name must not be empty";
		return result;
	}
	if (!request.kind && request.source.empty() == request.scene.empty()) {
		result.error = "Choose exactly one destination.";
		return result;
	}
	if (request.kind && request.kind->is_filter && request.source.empty()) {
		result.error = "source is required to add a filter";
		return result;
	}
	if (request.kind && !request.kind->is_filter && request.scene.empty()) {
		result.error = "scene is required to add a source";
		return result;
	}
	const std::string settings_text = string_or_empty(args, "settings_json");
	if (!settings_text.empty()) {
		request.settings = json::parse(settings_text, nullptr, false);
		if (contains_mask(request.settings)) {
			result.error = "do not add items with masked settings";
			return result;
		}
		if (request.settings.is_discarded() || !request.settings.is_object()) {
			result.error = "settings_json must be a JSON object";
			return result;
		}
	}
	for (const auto &setting : request.settings.items()) {
		if (!allows_setting(request.kind ? request.kind->obs_id : "", setting.key(), setting.value())) {
			result.error = "This input requires manual selection in OBS.";
			return result;
		}
	}
	result.ok = true;
	return result;
}

bool check_addition(json current, const json &expected, const BatchAddition &a,
		    const std::map<std::string, std::string> &ids)
{
	if (!a.parent_ref.empty()) {
		if (!ids.count(a.parent_ref) || !current.contains("parent_uuid") ||
		    current.at("parent_uuid") != ids.at(a.parent_ref))
			return false;
		current["parent_uuid"] = "";
	}
	bool bound = a.audio_ref.empty();
	if (!a.audio_ref.empty() &&
	    (!ids.count(a.audio_ref) || !current.contains("settings") || !current.at("settings").contains(a.audio_key)))
		return false;
	if (current.contains("inspected") && current.at("inspected").is_object() &&
	    current.at("inspected").contains("properties")) {
		for (auto &field : current["inspected"]["properties"].items()) {
			if (field.value().value("type", "") != "source_choice")
				continue;
			auto &options = field.value()["options"];
			for (auto it = options.begin(); it != options.end();) {
				const auto id = it->value("uuid", "");
				const auto match = std::find_if(ids.begin(), ids.end(),
								[&](const auto &e) { return e.second == id; });
				if (id.empty() || match == ids.end()) {
					++it;
					continue;
				}
				if (match->first == a.audio_ref && field.key() == a.audio_key &&
				    !it->value("disabled", false) &&
				    it->at("value") == current.at("settings").at(a.audio_key))
					bound = true;
				it = options.erase(it);
			}
			field.value()["awaiting_audio"] = std::none_of(
				options.begin(), options.end(), [](const json &v) { return v.contains("uuid"); });
		}
	}
	if (!a.audio_ref.empty())
		current["settings"].erase(a.audio_key);
	return bound && current == expected;
}

Parsed<BatchRequest> parse_batch(const std::string &arguments)
{
	Parsed<BatchRequest> result;
	result.error = "Invalid batch. Use unique IDs, earlier references and valid scene operations.";
	auto &r = result.value;
	auto &a = r.arguments;
	a = json::parse(arguments, nullptr, false);
	if (!a.is_object() || a.size() != 4 || !a.contains("changes") || !a["changes"].is_array() ||
	    !a.contains("additions") || !a["additions"].is_array())
		return result;
	r.scene = string_or_empty(a, "scene");
	r.reason = string_or_empty(a, "reason");
	if (r.scene.empty() || r.reason.empty() || (a["changes"].empty() && a["additions"].empty()))
		return result;
	if (!a["changes"].empty()) {
		auto changes = parse_change_settings(json{{"changes", a["changes"]}}.dump());
		if (!changes.ok) {
			result.error = changes.error;
			return result;
		}
		std::set<json> keys;
		for (size_t i = 0; i < changes.value.changes.size(); ++i) {
			auto &c = changes.value.changes[i];
			const auto &raw = a.at("changes").at(i);
			const auto *info = find_change_target(raw.at("target").get<std::string>());
			if (!info || (!info->needs_key && !c.key.empty()) || (!info->needs_filter && !c.filter.empty()))
				return result;
			for (auto &v : raw.items()) {
				if (v.key() != "target" && v.key() != "value_json" && v.key() != "scene" &&
				    v.key() != "source" && v.key() != "filter" && v.key() != "key")
					return result;
			}
			if (c.target == ChangeTarget::OutputSetting || c.target == ChangeTarget::VideoSetting ||
			    (!c.scene.empty() && c.scene != r.scene) ||
			    (!c.key.empty() && !allows_setting("", c.key, c.value)) ||
			    !keys.insert(json::array({c.target, c.source, c.filter, c.key})).second)
				return result;
		}
		r.changes = std::move(changes.value.changes);
	}
	std::set<std::string> ids, names;
	for (const auto &v : a.at("additions")) {
		if (!v.is_object() || v.size() != 10)
			return result;
		for (auto key : {"id", "kind", "selection", "name", "source", "parent_ref", "audio_key", "audio_ref",
				 "settings_json"}) {
			if (!v.contains(key) || (!v.at(key).is_null() && string_or_empty(v, key).empty()))
				return result;
		}
		if (!v.contains("layout") || !v.at("settings_json").is_string())
			return result;
		BatchAddition item;
		item.id = string_or_empty(v, "id");
		item.parent_ref = string_or_empty(v, "parent_ref");
		item.audio_ref = string_or_empty(v, "audio_ref");
		item.audio_key = string_or_empty(v, "audio_key");
		item.layout = v.at("layout");
		if (item.id.empty() || ids.count(item.id) ||
		    (!item.parent_ref.empty() && !ids.count(item.parent_ref)) ||
		    (!item.audio_ref.empty() && !ids.count(item.audio_ref)) ||
		    item.audio_key.empty() != item.audio_ref.empty())
			return result;
		auto args = v;
		if (!item.parent_ref.empty()) {
			if (!v.at("source").is_null())
				return result;
			args["source"] = item.parent_ref;
		}
		if (args["source"].is_null())
			args["scene"] = r.scene;
		auto add = parse_add_item(args.dump());
		if (!add.ok) {
			result.error = add.error;
			return result;
		}
		auto &req = add.value;
		if ((req.kind && (req.kind->kind == AddKind::BrowserSource ||
				  req.kind->kind == AddKind::ApplicationAudioCapture)) ||
		    !names.insert(req.name).second || req.settings.contains(item.audio_key))
			return result;
		if (!req.source.empty()) {
			if (!item.layout.is_null() && (!item.layout.is_number_integer() || item.layout < 0 ||
						       item.layout > std::numeric_limits<int>::max()))
				return result;
		} else if (!item.layout.is_null()) {
			if (!item.layout.is_object() || item.layout.size() != 5)
				return result;
			for (auto key : {"x", "y", "width", "height", "order"})
				if (!item.layout.contains(key) || !item.layout[key].is_number_integer() ||
				    item.layout[key] < 0 || item.layout[key] > std::numeric_limits<int>::max())
					return result;
		}
		item.request = std::move(req);
		ids.insert(item.id);
		r.additions.push_back(std::move(item));
	}
	result.ok = true;
	result.error.clear();
	return result;
}

Parsed<RemoveRequest> parse_remove_item(const std::string &arguments)
{
	Parsed<RemoveRequest> result;
	const json args = json::parse(arguments, nullptr, false);
	if (args.is_discarded() || !args.is_object()) {
		result.error = "arguments must be a JSON object";
		return result;
	}
	RemoveRequest &request = result.value;
	request.reason = string_or_empty(args, "reason");
	const std::string kind = string_or_empty(args, "kind");
	if (kind != "filter" && kind != "source") {
		result.error = "kind must be \"filter\" or \"source\"";
		return result;
	}
	request.is_filter = kind == "filter";
	request.source = string_or_empty(args, "source");
	request.scene = string_or_empty(args, "scene");
	request.name = string_or_empty(args, "name");
	if (request.name.empty()) {
		result.error = "name must not be empty";
		return result;
	}
	if (request.is_filter && request.source.empty()) {
		result.error = "source is required to remove a filter";
		return result;
	}
	if (!request.is_filter && request.scene.empty()) {
		result.error = "scene is required to remove a source";
		return result;
	}
	result.ok = true;
	return result;
}

} // namespace aia
