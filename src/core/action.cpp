#include "action.h"
#include <limits>
#include <map>

namespace aia {
Parsed<Action> parse_action(const std::string &arguments)
{
	using nlohmann::json;
	Parsed<Action> result;
	result.error =
		"Specify one Program entry action. Use a named audio source for mute, a different scene for switch, or null for notify.";
	auto v = json::parse(arguments, nullptr, false);
	if (!v.is_object() || v.size() != 4 || !v.contains("seconds") || !v["seconds"].is_number_unsigned() ||
	    v["seconds"].get<unsigned long long>() > std::numeric_limits<int>::max())
		return result;
	auto field = [&](const char *key, std::string &s) {
		if (!v.contains(key) || !v[key].is_string())
			return false;
		s = v[key].get<std::string>();
		return s.find_first_not_of(" \t\r\n") != std::string::npos &&
		       s.find_first_of("\0\r\n", 0, 3) == std::string::npos;
	};
	auto &a = result.value;
	if (!field("scene", a.scene) || !field("operation", a.operation) || !v.contains("target"))
		return result;
	a.seconds = v["seconds"].get<int>();
	if (a.operation == "notify")
		result.ok = v["target"].is_null() && a.seconds > 0;
	else if (field("target", a.target))
		result.ok = (a.operation == "mute" && !a.seconds) || (a.operation == "switch" && a.scene != a.target);
	return result;
}

bool specific_device(const std::string &device)
{
	if (device.empty())
		return false;
	auto key = device;
	for (auto &c : key)
		if (c >= 'A' && c <= 'Z')
			c = static_cast<char>(c - 'A' + 'a');
	return key != "default";
}

const char *binding_change(const nlohmann::json &approved, const nlohmann::json &current)
{
	if (!approved.is_object() || !current.is_object())
		return "Action.Unknown";
	if (approved.contains("asset") && approved.at("asset").is_string())
		return "Action.FileLegacy";
	if (approved == current)
		return nullptr;
	for (auto field : {"collection", "scene", "mute", "asset", "switch"}) {
		auto old = approved.find(field), now = current.find(field);
		if (old == approved.end() && now == current.end())
			continue;
		if (old != approved.end() && now != current.end() && *old == *now)
			continue;
		std::string key = field;
		if (key == "collection")
			return "Action.CollectionChanged";
		if (key == "scene")
			return "Action.SceneChanged";
		if (key == "asset")
			return "Action.FileChanged";
		if (key == "switch")
			return "Action.SwitchChanged";
		return "Action.AudioChanged";
	}
	return "Action.TargetChanged";
}

bool conflicts(const std::vector<Action> &active, const Action &next)
{
	std::map<std::string, std::string> edges;
	for (const auto &a : active) {
		if (a.scene == next.scene && a.operation == next.operation &&
		    (a.operation == "switch" || (a.target == next.target && a.seconds == next.seconds)))
			return true;
		if (a.operation == "switch")
			edges[a.scene] = a.target;
	}
	if (next.operation != "switch")
		return false;
	auto node = next.target;
	for (size_t i = 0; i <= edges.size(); ++i) {
		if (node == next.scene)
			return true;
		auto it = edges.find(node);
		if (it == edges.end())
			return false;
		node = it->second;
	}
	return true;
}

bool SceneTrigger::observe(bool inside, Time now, int seconds)
{
	if (!inside)
		entered_.reset();
	else if (inside_.has_value() && !*inside_)
		entered_ = now;
	inside_ = inside;
	if (!entered_ || now - *entered_ < std::chrono::seconds(seconds))
		return false;
	entered_.reset();
	return true;
}
} // namespace aia
