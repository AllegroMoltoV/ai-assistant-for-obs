#pragma once
#include "obs-tools.h"
#include <obs-frontend-api.h>
#include <obs.hpp>
namespace aia::scenes {
using nlohmann::json;
inline std::string name_of(obs_source_t *s)
{
	return s && obs_source_get_name(s) ? obs_source_get_name(s) : "";
}

inline std::string uuid(obs_source_t *s)
{
	return s && !obs_source_removed(s) && obs_source_get_uuid(s) ? obs_source_get_uuid(s) : "";
}

struct List {
	obs_frontend_source_list entries{};
	explicit List(bool effects)
	{
		if (effects)
			obs_frontend_get_transitions(&entries);
		else
			obs_frontend_get_scenes(&entries);
	}
	~List() { obs_frontend_source_list_free(&entries); }
	obs_source_t *find(const std::string &name) const
	{
		obs_source_t *match = nullptr;
		if (name.empty())
			return nullptr;
		for (size_t i = 0; i < entries.sources.num; i++) {
			auto *s = entries.sources.array[i];
			if (name_of(s) == name) {
				if (match || uuid(s).empty())
					return nullptr;
				match = s;
			}
		}
		return match;
	}
};

struct State {
	bool studio = obs_frontend_preview_program_mode_active();
	OBSSourceAutoRelease program = obs_frontend_get_current_scene();
	OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
	OBSSourceAutoRelease effect = obs_frontend_get_current_transition();
	OBSSourceAutoRelease output = obs_get_output_source(0);
	int ms = obs_frontend_get_transition_duration();
	bool busy() const
	{
		return !output || obs_source_get_type(output) != OBS_SOURCE_TYPE_TRANSITION ||
		       obs_transition_is_active(output);
	}
	bool ready() const
	{
		return !current_output_activity().any() && !busy() && effect && output.Get() == effect.Get() &&
		       !uuid(effect).empty() && !uuid(program).empty() && (!studio || !uuid(preview).empty());
	}
};

inline bool overridden(obs_source_t *s)
{
	if (!s)
		return false;
	OBSDataAutoRelease settings = obs_source_get_private_settings(s);
	return *obs_data_get_string(settings, "transition") != '\0';
}

inline json identity(obs_source_t *s)
{
	return json::array({name_of(s), uuid(s)});
}

} // namespace aia::scenes
