#include "scene-request.h"

namespace aia {

Parsed<SceneRequest> parse_scene_request(const std::string &arguments)
{
	Parsed<SceneRequest> result;
	result.error = "Specify scene changes only. Use null for unused fields and choose one destination.";
	auto a = nlohmann::json::parse(arguments, nullptr, false);
	if (!a.is_object() || a.size() != 6)
		return result;
	auto &r = result.value;
	auto read = [&](const char *key, std::string &s) {
		if (!a.contains(key))
			return false;
		if (a.at(key).is_null())
			return true;
		if (!a.at(key).is_string())
			return false;
		s = a.at(key).get<std::string>();
		return s.find_first_not_of(" \t\r\n") != std::string::npos &&
		       s.find_first_of("\0\r\n", 0, 3) == std::string::npos;
	};
	if (!read("reason", r.reason) || r.reason.empty() || !read("create_scene", r.create) ||
	    !read("preview", r.preview) || !read("program", r.program) || !read("transition", r.transition) ||
	    !a.contains("duration_ms") || (!r.preview.empty() && !r.program.empty()))
		return result;
	auto &ms = a.at("duration_ms");
	if (!ms.is_null()) {
		if (!ms.is_number_integer() || ms.get<double>() < kMinTransitionMs ||
		    ms.get<double>() > kMaxTransitionMs) {
			result.error =
				"Use an integer within the editable transition duration range returned by list_scenes_and_sources.";
			return result;
		}
		r.duration_ms = ms.get<int>();
	}
	result.ok = !r.create.empty() || !r.preview.empty() || !r.program.empty() || !r.transition.empty() ||
		    r.duration_ms;
	return result;
}
} // namespace aia
