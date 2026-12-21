#include "obs-tool-host.h"
#include "obs-tools.h"
#include "core/tool-definitions.h"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.hpp>
#include <QString>
#include <algorithm>

#include <set>

namespace aia {
namespace {
using nlohmann::json;

std::string message(const char *key)
{
	return obs_module_text(key);
}

std::string name_of(obs_source_t *source)
{
	return obs_source_get_name(source);
}

std::string uuid(obs_source_t *source)
{
	auto *id = obs_source_get_uuid(source);
	return id ? id : "";
}

json filters_of(obs_source_t *parent);
bool collect_scene(obs_scene_t *, obs_sceneitem_t *item, void *ptr)
{
	auto &list = *static_cast<json *>(ptr);
	auto *s = obs_sceneitem_get_source(item);
	list.push_back({obs_sceneitem_get_id(item), uuid(s), name_of(s), obs_sceneitem_locked(item), filters_of(s)});
	return true;
}
void collect_filter_order(obs_source_t *, obs_source_t *filter, void *ptr)
{
	static_cast<json *>(ptr)->push_back(uuid(filter));
}
json filters_of(obs_source_t *parent)
{
	json result = json::array();
	obs_source_enum_filters(parent, collect_filter_order, &result);
	// OBS enumerates in the reverse of obs_source_filter_get_index order.
	std::reverse(result.begin(), result.end());
	return result;
}

json scene_state(obs_source_t *parent)
{
	auto *scene = parent ? obs_scene_from_source(parent) : nullptr;
	obs_video_info video{};
	if (!scene || uuid(parent).empty() || current_output_activity().any() || !obs_get_video_info(&video) ||
	    !video.base_width || !video.base_height)
		return nullptr;
	json items = json::array();
	obs_scene_enum_items(scene, collect_scene, &items);
	return {{"uuid", uuid(parent)},          {"scene", name_of(parent)},  {"items", items},
		{"filters", filters_of(parent)}, {"width", video.base_width}, {"height", video.base_height}};
}

bool member(obs_source_t *parent, const std::string &name)
{
	if (!parent)
		return false;
	if (name_of(parent) == name)
		return true;
	return obs_scene_find_source(obs_scene_from_source(parent), name.c_str()) != nullptr;
}

struct Added {
	CreatedItem identity;
	RemoveRequest remove;
	json state;
	std::string ref;
	std::string parent_ref;
	std::string audio_ref;
};

json snapshot(obs_sceneitem_t *item)
{
	auto *source = obs_sceneitem_get_source(item);
	obs_transform_info t{};
	obs_sceneitem_get_info2(item, &t);
	obs_sceneitem_crop crop{};
	obs_sceneitem_get_crop(item, &crop);
	OBSDataAutoRelease settings = obs_source_get_settings(source);
	auto raw = obs_data_get_json(settings);
	// ファイルの場所を含む比較用の値はこの関数の呼び出し元でのみ保持する。
	return {name_of(source),
		uuid(source),
		obs_sceneitem_get_id(item),
		obs_sceneitem_visible(item),
		obs_sceneitem_locked(item),
		t.pos.x,
		t.pos.y,
		t.scale.x,
		t.scale.y,
		t.rot,
		t.alignment,
		t.bounds_type,
		t.bounds_alignment,
		t.bounds.x,
		t.bounds.y,
		t.crop_to_bounds,
		crop.top,
		crop.bottom,
		crop.left,
		crop.right,

		obs_source_muted(source),
		obs_source_get_volume(source),
		obs_source_get_audio_mixers(source),
		obs_source_get_sync_offset(source),
		obs_source_enabled(source),
		raw ? raw : ""};
}

json created_state(const Added &record)
{
	OBSSourceAutoRelease parent = obs_get_source_by_uuid(record.identity.parent.c_str());
	if (!parent)
		return nullptr;
	if (record.remove.is_filter) {
		OBSSourceAutoRelease filter = obs_source_get_filter_by_name(parent, record.remove.name.c_str());
		if (!filter || uuid(filter) != record.identity.uuid)
			return nullptr;
		OBSDataAutoRelease settings = obs_source_get_settings(filter);
		auto *raw = obs_data_get_json(settings);
		return {uuid(filter), obs_source_enabled(filter), raw ? raw : "",
			obs_source_filter_get_index(parent, filter)};
	}
	auto *scene = obs_scene_from_source(parent);
	auto *item = scene ? obs_scene_find_sceneitem_by_id(scene, record.identity.item_id) : nullptr;
	if (!item || uuid(obs_sceneitem_get_source(item)) != record.identity.uuid)
		return nullptr;
	return {{"item", snapshot(item)}, {"filters", obs_source_filter_count(obs_sceneitem_get_source(item))}};
}

std::string batch_message(const char *key, const std::string &arg)
{
	return QString::fromUtf8(obs_module_text(key)).arg(QString::fromStdString(arg)).toStdString();
}
void rollback(std::vector<Added> &made, const std::vector<json> &written, std::string &error)
{
	error = message("Batch.Failed");
	std::set<std::string> protected_refs;
	for (auto it = made.rbegin(); it != made.rend(); ++it) {
		if (!current_output_activity().any() && !protected_refs.count(it->ref) && !it->state.is_null() &&
		    created_state(*it) == it->state) {
			auto remove = prepare_remove_proposal(it->remove);
			std::string detail;
			const auto identity = json::array({it->identity.parent, it->identity.uuid,
							   it->remove.is_filter ? int64_t(-1) : it->identity.item_id});
			if (remove.ok && remove.value.apply_data.at("identity") == identity &&
			    apply_proposal(remove.value, detail)) {
				if (it->remove.is_filter) {
					const int removed = it->state.back().get<int>();
					for (auto prior = it + 1; prior != made.rend(); ++prior) {
						if (prior->remove.is_filter &&
						    prior->identity.parent == it->identity.parent &&
						    !prior->state.is_null() && prior->state.back() > removed)
							prior->state.back() = prior->state.back().get<int>() - 1;
					}
				}
				if (!it->parent_ref.empty()) {
					for (auto &parent : made)
						if (parent.ref == it->parent_ref && !parent.state.is_null()) {
							auto count = parent.state.at("filters").get<size_t>();
							if (count)
								parent.state["filters"] = count - 1;
						}
				}
				continue;
			}
		}
		protected_refs.insert(it->parent_ref);
		protected_refs.insert(it->audio_ref);
		OBSSourceAutoRelease remaining = obs_get_source_by_uuid(it->identity.uuid.c_str());
		error += "\n" + batch_message("Batch.Remaining", remaining ? name_of(remaining) : it->remove.name);
	}
	for (auto it = written.rbegin(); it != written.rend(); ++it)
		if (!revert_change(*it))
			error += "\n" + batch_message("Batch.Remaining", it->at("source"));
}

} // namespace

Parsed<Proposal> ObsToolHost::prepare_batch(const BatchRequest &r)
{
	Parsed<Proposal> result;
	result.error = message("Batch.Changed");
	OBSSourceAutoRelease parent = obs_get_source_by_name(r.scene.c_str());
	auto scene = scene_state(parent);
	if (scene.is_null())
		return result;
	auto &p = result.value;
	p.tool = kToolBatch;
	p.reason = r.reason + "\n" + message("Batch.Warning");
	auto &data = p.apply_data;
	data = {{"scene", scene}, {"arguments", r.arguments}, {"changes", json::array()}, {"additions", json::array()}};
	std::set<json> targets;
	for (const auto &change : r.changes) {
		if (!member(parent, change.source))
			return result;
		OBSSourceAutoRelease source = obs_get_source_by_name(change.source.c_str());
		if (!source || std::string(obs_source_get_id(source)) == "browser_source")
			return result;
		ChangeRequest one;
		one.changes.push_back(change);
		auto step = prepare_change(one);
		if (!step.ok) {
			result.error = step.error;
			return result;
		}
		const auto &entry = step.value.apply_data.at("changes").front();
		if (!targets.insert(json::array({entry.at("target"), entry.at("identity"), entry.at("key")})).second)
			return result;
		p.items.push_back(step.value.items.front());
		data["changes"].push_back(entry);
	}
	std::map<std::string, json> previous;
	std::map<std::string, size_t> filter_counts;
	size_t layers = scene.at("items").size();
	for (const auto &a : r.additions) {
		auto request = a.request;
		auto *s = selection(request.selection);
		if (!request.selection.empty() && !s)
			return result;
		std::string future;
		if (!a.parent_ref.empty()) {
			const auto &dest = previous.at(a.parent_ref);
			if (dest.at("is_filter").get<bool>())
				return result;
			request.source = dest.at("name").get<std::string>();
			future = dest.at("obs_id").get<std::string>();
		} else if (!request.source.empty() && !member(parent, request.source))
			return result;
		auto step = prepare_add_proposal(request, s, !a.audio_ref.empty(), future);
		if (!step.ok) {
			result.error = step.error;
			return result;
		}
		auto &info = step.value.apply_data;
		if (info.contains("inspected") && info["inspected"].contains("properties")) {
			OBSDataAutoRelease defaults =
				obs_get_source_defaults(info.at("obs_id").get<std::string>().c_str());
			for (const auto &field : info["inspected"]["properties"].items()) {
				if (field.value().value("type", "") != "source_choice")
					continue;
				if (field.key() != a.audio_key && !request.settings.contains(field.key()) &&
				    (!defaults || *obs_data_get_string(defaults, field.key().c_str()))) {
					result.error = "Specify all active audio inputs.";
					return result;
				}
			}
		}
		auto item = step.value.items.front();
		const bool filter = info.at("is_filter").get<bool>();
		if (filter != !request.source.empty() || (!a.audio_ref.empty() && !s))
			return result;
		if (filter) {
			item.after += "\n" + message("Proposal.Shared");
			auto &count = filter_counts[request.source];
			if (!count && future.empty()) {
				OBSSourceAutoRelease target = obs_get_source_by_name(request.source.c_str());
				if (!target)
					return result;
				count = obs_source_filter_count(target);
			}
			if (!a.layout.is_null()) {
				if (a.layout.get<size_t>() > count)
					return result;
				item.after += "\n" +
					      batch_message("Batch.Order", std::to_string(a.layout.get<int64_t>() + 1));
			}
			++count;
		} else {
			if (!a.layout.is_null()) {
				auto &box = a.layout;
				if (box.at("order").get<size_t>() > layers || box.at("width") == 0 ||
				    box.at("height") == 0 ||
				    box.at("x").get<int64_t>() + box.at("width").get<int64_t>() >
					    scene.at("width").get<int64_t>() ||
				    box.at("y").get<int64_t>() + box.at("height").get<int64_t>() >
					    scene.at("height").get<int64_t>())
					return result;
				item.after += "\n" + QString::fromUtf8(obs_module_text("Proposal.Geometry"))
							     .arg(QString::number(box["x"].get<int>()))
							     .arg(QString::number(box["y"].get<int>()))
							     .arg(QString::number(box["width"].get<int>()))
							     .arg(QString::number(box["height"].get<int>()))
							     .arg(QString::number(box["order"].get<int64_t>() + 1))
							     .toStdString();
			}
			++layers;
		}
		if (s && !s->file.empty() && s->type == "ffmpeg_source")
			item.after += "\n" + message("Batch.Play");
		if (!a.audio_ref.empty()) {
			const auto &source = previous.at(a.audio_ref);
			if (source.at("is_filter").get<bool>() ||
			    !(obs_get_source_output_flags(source.at("obs_id").get<std::string>().c_str()) &
			      OBS_SOURCE_AUDIO) ||
			    !info.contains("inspected") || !info.at("inspected").is_object() ||
			    !info.at("inspected").contains("properties"))
				return result;
			const auto &fields = info.at("inspected").at("properties");
			if (!fields.contains(a.audio_key))
				return result;
			const auto &field = fields.at(a.audio_key);
			if (field.at("type") != "source_choice" || field.at("visible") != true ||
			    field.at("enabled") != true)
				return result;
			item.after += "\n" + QString::fromUtf8(obs_module_text("Batch.Link"))
						     .arg(QString::fromStdString(field.at("label").get<std::string>()),
							  QString::fromStdString(source.at("name").get<std::string>()))
						     .toStdString();
		}
		previous.emplace(a.id, info);
		data["additions"].push_back(info);
		p.items.push_back(std::move(item));
	}
	result.ok = !p.items.empty();
	if (result.ok)
		result.error.clear();
	return result;
}

bool ObsToolHost::apply_batch(const Proposal &p, std::string &error)
{
	error = message("Batch.Changed");
	const auto &data = p.apply_data;
	if (p.state != ProposalState::Pending || !data.contains("arguments"))
		return false;
	auto parsed = parse_batch(data.at("arguments").dump());
	if (!parsed.ok)
		return false;
	const auto &r = parsed.value;
	auto fresh = prepare_batch(r);
	if (!fresh.ok || fresh.value.apply_data != data)
		return false;
	OBSSourceAutoRelease scene = obs_get_source_by_name(r.scene.c_str());
	json expected = data.at("scene");
	std::vector<Added> made;
	std::vector<json> written;
	std::map<std::string, std::string> ids;
	auto intact = [&]() {
		return scene_state(scene) == expected && std::all_of(made.begin(), made.end(), [](const Added &a) {
			       return !a.state.is_null() && created_state(a) == a.state;
		       });
	};
	auto execute = [&]() {
		for (size_t i = 0; i < r.changes.size(); ++i) {
			ChangeRequest one;
			one.changes.push_back(r.changes[i]);
			auto step = prepare_change(one);
			if (!step.ok || !intact())
				return false;
			auto actual = step.value.apply_data.at("changes").front();
			auto before = data.at("changes").at(i);
			if (actual.contains("order") && i) {
				before["order"] = actual.at("order");
				if (r.changes[i].target == ChangeTarget::SourcePlacement)
					before["before"]["order"] = actual["before"]["order"];
				else
					before["before"] = actual.at("before");
			}
			if (before != actual)
				return false;
			std::string detail;
			if (!apply(step.value, detail)) {
				error = detail;
				return false;
			}
			written.push_back(actual);
			if (r.changes[i].target == ChangeTarget::SourcePlacement ||
			    r.changes[i].target == ChangeTarget::FilterOrder) {
				auto now = scene_state(scene);
				if (now.is_null())
					return false;
				auto unchanged = now;
				if (r.changes[i].target == ChangeTarget::SourcePlacement) {
					auto &items = unchanged["items"];
					auto &old = expected["items"];
					const auto from = actual["before"]["order"].get<size_t>(),
						   to = actual["after"]["order"].get<size_t>();
					if (from >= old.size() || to >= items.size() || old[from] != items[to])
						return false;
					auto moved = items[to];
					items.erase(items.begin() + to);
					items.insert(items.begin() + from, moved);
				} else {
					auto restore_order = [&](json &list) {
						auto it = std::find(list.begin(), list.end(), actual.at("identity")[1]);
						if (it == list.end())
							return;
						auto old = actual["before"].get<size_t>();
						if (old >= list.size())
							return;
						auto id = *it;
						list.erase(it);
						list.insert(list.begin() + old, id);
					};
					restore_order(unchanged["filters"]);
					for (auto &layer : unchanged["items"])
						restore_order(layer[4]);
				}
				if (unchanged != expected)
					return false;
				expected = now;
			}
		}
		for (size_t i = 0; i < r.additions.size(); ++i) {
			const auto &a = r.additions[i];
			auto request = a.request;
			const auto &approved = data.at("additions").at(i);
			if (!intact())
				return false;
			if (!a.parent_ref.empty())
				request.source = approved.at("parent").get<std::string>();
			if (!a.audio_ref.empty()) {
				OBSSourceAutoRelease source = obs_get_source_by_uuid(ids.at(a.audio_ref).c_str());
				if (!source || !(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO))
					return false;
				request.settings[a.audio_key] = name_of(source);
			}
			auto step = prepare_add(request);
			if (!step.ok || !check_addition(step.value.apply_data, approved, a, ids) || !intact())
				return false;
			Added rec;
			rec.ref = a.id;
			rec.audio_ref = a.audio_ref;
			rec.parent_ref = a.parent_ref;
			rec.remove.name = request.name;
			rec.remove.source = request.source;
			rec.remove.scene = request.scene;
			rec.remove.is_filter = !request.source.empty();
			std::string detail;
			bool applied = apply_proposal(step.value, detail, selection(request.selection), &rec.identity);
			if (!applied || rec.identity.uuid.empty()) {
				if (!rec.identity.parent.empty())
					made.push_back(rec);
				return false;
			}
			made.push_back(rec);
			auto &added = made.back();
			added.state = created_state(rec);
			if (added.state.is_null())
				return false;
			ids.emplace(a.id, rec.identity.uuid);
			if (!a.layout.is_null()) {
				Change c;
				c.source = rec.remove.is_filter ? request.source : request.name;
				c.filter = rec.remove.is_filter ? request.name : "";
				c.scene = request.scene;
				c.target = rec.remove.is_filter ? ChangeTarget::FilterOrder
								: ChangeTarget::SourcePlacement;
				c.value = a.layout;
				ChangeRequest move;
				move.changes.push_back(c);
				auto layout = prepare_change(move);
				if (!layout.ok) {
					error = layout.error;
					return false;
				}
				if (current_output_activity().any() || !apply(layout.value, detail))
					return false;
				added.state = created_state(rec);
			}
			if (rec.remove.is_filter) {
				auto now = scene_state(scene);
				if (now.is_null())
					return false;
				auto stripped = now;
				bool found = false;
				auto strip = [&](json &list) {
					auto pos = std::find(list.begin(), list.end(), rec.identity.uuid);
					if (pos != list.end()) {
						list.erase(pos);
						found = true;
					}
				};
				strip(stripped["filters"]);
				for (auto &layer : stripped["items"])
					strip(layer[4]);
				if (!found || stripped != expected)
					return false;
				expected = now;
			} else {
				auto now = scene_state(scene);
				if (now.is_null())
					return false;
				auto layers = now.at("items");
				auto it = std::find_if(layers.begin(), layers.end(), [&](const json &v) {
					return v[0] == rec.identity.item_id && v[1] == rec.identity.uuid &&
					       v[2] == request.name;
				});
				if (it == layers.end())
					return false;
				layers.erase(it);
				if (layers != expected.at("items") || now.at("filters") != expected.at("filters"))
					return false;
				expected["items"] = now.at("items");
			}
			for (auto &prior : made) {
				if (prior.ref == a.parent_ref) {
					auto after = created_state(prior);
					if (after.is_null())
						return false;
					// The parent gains one filter. Other fields must remain unchanged.
					auto updated = prior.state;
					updated["filters"] = updated.at("filters").get<size_t>() + 1;
					if (after != updated)
						return false;
					prior.state = after;
				}
				if (prior.remove.is_filter && prior.remove.source == request.source &&
				    prior.ref != a.id) {
					auto state = created_state(prior);
					if (state.is_null())
						return false;
					prior.state.back() = state.back();
				}
			}
		}
		return intact();
	};
	if (!execute()) {
		if (!made.empty() || !written.empty())
			rollback(made, written, error);
		return false;
	}
	error.clear();
	return true;
}
} // namespace aia
