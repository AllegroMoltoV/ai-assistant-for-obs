#include "obs-tool-host.h"
#include "scene-state.h"
#include "core/tool-definitions.h"
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.hpp>
#include <QString>

namespace aia {
using namespace scenes;
namespace {
using nlohmann::json;

std::string label(const char *key, const std::string &name = {})
{
	auto s = QString::fromUtf8(obs_module_text(key));
	return name.empty() ? s.toStdString() : s.arg(QString::fromStdString(name)).toStdString();
}

std::string duration(int ms)
{
	return std::to_string(ms) + " ms";
}

} // namespace

json scene_controls()
{
	State state;
	List effects(true);
	json options = json::array();
	for (size_t i = 0; i < effects.entries.sources.num; i++) {
		auto *s = effects.entries.sources.array[i];
		options.push_back({{"name", name_of(s)}, {"fixed", obs_transition_fixed(s)}});
	}
	return {{"studio_mode", state.studio},       {"preview", name_of(state.preview)},
		{"program", name_of(state.program)}, {"transition", name_of(state.effect)},
		{"duration_ms", state.ms},           {"transitions", options},
		{"min_ms", kMinTransitionMs},        {"max_ms", kMaxTransitionMs},
		{"transition_active", state.busy()}, {"available", state.ready()}};
}

Parsed<Proposal> ObsToolHost::prepare_scene(const SceneRequest &r)
{
	State state;
	if (!state.ready())
		return {false, {}, "Stop all outputs and wait for the current transition to finish."};
	if (!r.preview.empty() && !state.studio)
		return {false, {}, "Preview requires Studio Mode. Do not switch Program instead."};
	List scenes(false), effects(true);
	if (!r.create.empty()) {
		OBSSourceAutoRelease existing = obs_get_source_by_name(r.create.c_str());
		if (existing || QString::fromStdString(r.create).trimmed().toStdString() != r.create)
			return {false, {}, "Choose a unique scene name without surrounding spaces."};
	}
	const auto &dest = r.preview.empty() ? r.program : r.preview;
	auto target = scenes.find(dest);
	if (!dest.empty() && dest != r.create && !target)
		return {false, {}, "Scene missing or ambiguous. Read the scene list again."};
	if (!r.program.empty() && overridden(target))
		return {false, {}, "The destination has a scene transition override. Check it manually in OBS."};
	auto effect = r.transition.empty() ? state.effect.Get() : effects.find(r.transition);
	if (!effect || (r.duration_ms && obs_transition_fixed(effect)))
		return {false, {}, "Select an existing transition. Fixed transitions do not accept duration."};
	Proposal p;
	p.tool = kToolScene;
	p.reason = r.reason + "\n" + label("Scene.Note");
	if (!r.program.empty() && state.studio && name_of(state.program) != r.program)
		p.reason += "\n" + label("Scene.Swap");
	if (effect != state.effect.Get() || (r.duration_ms && state.ms != r.duration_ms))
		p.reason += "\n" + label("Scene.Global");
	if (!r.create.empty()) {
		ProposalItem item{label("Scene.Create"), "", label("Scene.Name", r.create), ProposalItemKind::Add};
		item.record = {{"scene", r.create}};
		p.items.push_back(item);
	}
	if (effect != state.effect.Get()) {
		p.items.push_back({label("Scene.Transition"), label("Scene.Effect", name_of(state.effect)),
				   label("Scene.Effect", r.transition)});
	}
	if (!obs_transition_fixed(effect) &&
	    (effect != state.effect.Get() || (r.duration_ms && state.ms != r.duration_ms))) {
		const auto before = obs_transition_fixed(state.effect) ? label("Scene.Fixed") : duration(state.ms);
		p.items.push_back(
			{label("Scene.Duration"), before, duration(r.duration_ms ? r.duration_ms : state.ms)});
	}
	auto from = r.preview.empty() ? state.program.Get() : state.preview.Get();
	if (!dest.empty() && name_of(from) != dest)
		p.items.push_back({label(r.preview.empty() ? "Scene.Program" : "Scene.Preview"),
				   label("Scene.Name", name_of(from)), label("Scene.Name", dest)});
	if (p.items.empty())
		return {false, {}, "No changes needed."};
	p.apply_data = {{"create", r.create},
			{"preview", r.preview},
			{"program", r.program},
			{"transition", r.transition},
			{"ms", r.duration_ms},
			{"studio", state.studio},
			{"before_program", identity(state.program)},
			{"before_preview", identity(state.preview)},
			{"before_transition", identity(state.effect)},
			{"before_ms", state.ms},
			{"target", identity(target)},
			{"effect", identity(effect)}};
	return {true, std::move(p), {}};
}

bool ObsToolHost::apply_scene(const Proposal &p, std::string &error)
{
	const auto &d = p.apply_data;
	SceneRequest r{p.reason, d.at("create"), d.at("preview"), d.at("program"), d.at("transition"), d.at("ms")};
	auto fresh = prepare_scene(r);
	error = label("Scene.Stale");
	if (!fresh.ok || fresh.value.apply_data != d)
		return false;
	error = label("Scene.Incomplete");
	created_scene_id_.clear();
	if (!r.create.empty()) {
		OBSSceneAutoRelease scene = obs_scene_create(r.create.c_str());
		if (!scene)
			return false;
		auto s = obs_scene_get_source(scene);
		created_scene_id_ = uuid(s);
		if (created_scene_id_.empty() || name_of(s) != r.create)
			return false;
	}
	auto unchanged = [&](const State &state) {
		return state.ready() && state.studio == d.at("studio") &&
		       identity(state.program) == d.at("before_program") &&
		       identity(state.preview) == d.at("before_preview");
	};
	State now;
	if (!unchanged(now) || identity(now.effect) != d.at("before_transition") || now.ms != d.at("before_ms"))
		return false;
	if (identity(now.effect) != d.at("effect")) {
		List effects(true);
		auto s = effects.find(r.transition);
		if (!s || identity(s) != d.at("effect"))
			return false;
		obs_frontend_set_current_transition(s);
	}
	State selected;
	if (!unchanged(selected) || identity(selected.effect) != d.at("effect") || selected.ms != now.ms)
		return false;
	if (r.duration_ms && r.duration_ms != now.ms)
		obs_frontend_set_transition_duration(r.duration_ms);
	State configured;
	if (!unchanged(configured) || identity(configured.effect) != d.at("effect") ||
	    configured.ms != (r.duration_ms ? r.duration_ms : now.ms))
		return false;
	const auto &dest = r.preview.empty() ? r.program : r.preview;
	if (!dest.empty()) {
		List scenes(false);
		auto s = scenes.find(dest);
		if (!s || uuid(s) != (dest == r.create ? created_scene_id_ : d.at("target").at(1).get<std::string>()))
			return false;
		if (!r.preview.empty()) {
			if (s != configured.preview.Get())
				obs_frontend_set_current_preview_scene(s);
		} else if (s != configured.program.Get()) {
			if (overridden(s))
				return false;
			obs_frontend_set_current_scene(s);
		}
	}
	error.clear();
	return true;
}

bool ObsToolHost::scene_finished(const Proposal &p, std::string &error)
{
	const auto &d = p.apply_data;
	State state;
	if (state.output && obs_source_get_type(state.output) == OBS_SOURCE_TYPE_TRANSITION &&
	    obs_transition_is_active(state.output) && !current_output_activity().any())
		return false;
	error = label("Scene.Incomplete");
	if (!state.ready() || state.studio != d.at("studio") || identity(state.effect) != d.at("effect") ||
	    state.ms != (d.at("ms") == 0 ? d.at("before_ms") : d.at("ms")))
		return true;
	if (d.at("create") != "") {
		List scenes(false);
		if (uuid(scenes.find(d.at("create"))) != created_scene_id_)
			return true;
	}
	auto matches = [&](const char *key, obs_source_t *s) {
		const auto &dest = d.at(key);
		if (dest == "")
			return identity(s) == d.at(std::string("before_") + key);
		return dest == name_of(s) &&
		       uuid(s) ==
			       (dest == d.at("create") ? created_scene_id_ : d.at("target").at(1).get<std::string>());
	};
	if (!matches("program", state.program))
		return true;
	if ((d.at("program") == "" || d.at("program") == d.at("before_program").at(0)) &&
	    !matches("preview", state.preview))
		return true;
	if (d.at("program") != "") {
		// Studio Mode may render a private duplicate with a different UUID.
		OBSSourceAutoRelease active = obs_transition_get_active_source(state.output);
		if (!active || name_of(active) != name_of(state.program) ||
		    (!state.studio && uuid(active) != uuid(state.program)))
			return true;
	}
	error.clear();
	return true;
}
} // namespace aia
