#include "obs-tool-host.h"
#include "obs-tools.h"
#include "core/tool-definitions.h"
#include <obs-module.h>
#include <obs.hpp>
#include <util/config-file.h>
#include <QString>
#include <algorithm>
#include <memory>

namespace aia {
namespace {
using nlohmann::json;
using Names = std::vector<std::string>;

std::string take(char *value)
{
	std::unique_ptr<char, decltype(&bfree)> owned(value, bfree);
	return value ? value : "";
}

Names names(char **values)
{
	std::unique_ptr<char *, decltype(&bfree)> owned(values, bfree);
	Names result;
	if (values)
		for (auto p = values; *p; ++p)
			result.emplace_back(*p);
	std::sort(result.begin(), result.end());
	return result;
}

struct Setup {
	std::string profile, collection;
	Names profiles, collections;
	bool valid() const
	{
		return !profile.empty() && !collection.empty() &&
		       std::count(profiles.begin(), profiles.end(), profile) == 1 &&
		       std::count(collections.begin(), collections.end(), collection) == 1;
	}
};

Setup current()
{
	try {
		return {take(obs_frontend_get_current_profile()), take(obs_frontend_get_current_scene_collection()),
			names(obs_frontend_get_profiles()), names(obs_frontend_get_scene_collections())};
	} catch (const std::exception &) {
		// OBS can temporarily have no current profile during a menu refresh.
		return {};
	}
}

bool available()
{
	OBSSourceAutoRelease out = obs_get_output_source(0);
	return !current_output_activity().any() && out && obs_source_get_type(out) == OBS_SOURCE_TYPE_TRANSITION &&
	       !obs_transition_is_active(out);
}

std::string named(const char *key, const std::string &name)
{
	return QString::fromUtf8(obs_module_text(key)).arg(QString::fromStdString(name)).toStdString();
}
} // namespace

json obs_setups()
{
	auto s = current();
	if (!s.valid())
		return {{"error", "OBS setup unavailable"}};
	return {{"profile", s.profile},
		{"collection", s.collection},
		{"profiles", s.profiles},
		{"collections", s.collections},
		{"available", available()}};
}

std::string ObsToolHost::setup_identity() const
{
	// Directory identifiers are local only. Include the revision for a switch away and back.
	auto *config = obs_frontend_get_user_config();
	auto field = [&](const char *key) {
		const auto *value = config ? config_get_string(config, "Basic", key) : nullptr;
		return value ? value : "";
	};
	return json::array({setup_revision_, field("Profile"), field("ProfileDir"), field("SceneCollection"),
			    field("SceneCollectionFile")})
		.dump();
}

bool ObsToolHost::setup_event(obs_frontend_event event)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		++profile_changes_;
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		++collection_changes_;
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGING:
	case OBS_FRONTEND_EVENT_PROFILE_RENAMED:
	case OBS_FRONTEND_EVENT_PROFILE_LIST_CHANGED:
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_RENAMED:
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_LIST_CHANGED:
		break;
	default:
		return false;
	}
	if (event != OBS_FRONTEND_EVENT_PROFILE_LIST_CHANGED &&
	    event != OBS_FRONTEND_EVENT_SCENE_COLLECTION_LIST_CHANGED) {
		for (auto &action : actions_)
			if (action.pending)
				suspend(action, obs_module_text("Action.Setup"));
		stop_actions("Action.Setup");
	}
	++setup_revision_;
	return true;
}

Parsed<Proposal> ObsToolHost::prepare_setup(const std::string &action, const std::string &name,
					    const std::string &reason)
{
	const bool collection = action == "switch_collection", duplicate = action == "duplicate_profile";
	if (!collection && !duplicate && action != "switch_profile")
		return {false, {}, "Unknown operation"};
	if (!available())
		return {false, {}, "Stop all outputs and wait for transitions to finish."};
	auto s = current();
	if (!s.valid())
		return {false, {}, "OBS setup unavailable"};
	const auto &options = collection ? s.collections : s.profiles;
	const auto &from = collection ? s.collection : s.profile;
	const auto target = QString::fromStdString(name);
	if (name.empty() || target.trimmed() != target || name == from ||
	    std::count(options.begin(), options.end(), name) != (duplicate ? 0 : 1))
		return {false, {}, "Choose a different existing destination or a new name for the duplicate."};
	Proposal p;
	p.tool = kToolSetup;
	const char *kind = collection ? "Setup.Collection" : "Setup.Profile";
	p.reason = reason + "\n" +
		   obs_module_text(collection  ? "Setup.Load"
				   : duplicate ? "Setup.Copy"
					       : "Setup.Restart") +
		   "\n" + obs_module_text("Setup.Boundary");
	p.items.push_back({obs_module_text(duplicate ? "Setup.Duplicate" : "Setup.Switch"), named(kind, from),
			   named(kind, name)});
	p.apply_data = {{"action", action},
			{"name", name},
			{"identity", setup_identity()},
			{"profile", s.profile},
			{"collection", s.collection},
			{"options", options}};
	return {true, std::move(p), {}};
}

bool ObsToolHost::apply_setup(const Proposal &p, std::string &error)
{
	const auto &data = p.apply_data;
	const std::string action = data.at("action"), name = data.at("name");
	const auto checked = prepare_setup(action, name, "");
	if (!checked.ok || checked.value.apply_data != data) {
		error = obs_module_text("Setup.Stale");
		return false;
	}
	// These APIs synchronously dispatch menu actions on the OBS UI thread.
	// Duplication can skip PROFILE_CHANGING and can fail after LIST_CHANGED.
	const auto profiles = profile_changes_, collections = collection_changes_;
	++setup_revision_;
	error = obs_module_text("Setup.Unconfirmed");
	if (action == "switch_collection")
		obs_frontend_set_current_scene_collection(name.c_str());
	else if (action == "duplicate_profile")
		obs_frontend_duplicate_profile(name.c_str());
	else
		obs_frontend_set_current_profile(name.c_str());
	bool collection = action == "switch_collection";
	if (profile_changes_ != profiles + (collection ? 0 : 1) ||
	    collection_changes_ != collections + (collection ? 1 : 0))
		return false;
	const auto after = current();
	if (!after.valid() || !available())
		return false;
	if (collection ? (after.collection != name || data.at("profile") != after.profile)
		       : (after.profile != name || data.at("collection") != after.collection))
		return false;
	error.clear();
	return true;
}
} // namespace aia
