#include "obs-tool-host.h"

#include "core/tool-definitions.h"
#include "obs-tools.h"
#include <obs-module.h>
#include <obs.hpp>
#include <QString>
#include <set>

namespace aia {
using nlohmann::json;
namespace {
std::string target_id(const std::string &name, const std::string &filter)
{
	OBSSourceAutoRelease parent = obs_get_source_by_name(name.c_str());
	if (!parent || !obs_source_get_uuid(parent) || !*obs_source_get_uuid(parent))
		return {};
	std::string id = obs_source_get_uuid(parent);
	if (filter.empty())
		return id;
	OBSSourceAutoRelease child = obs_source_get_filter_by_name(parent, filter.c_str());
	if (!child || !obs_source_get_uuid(child) || !*obs_source_get_uuid(child))
		return {};
	return id + "/" + obs_source_get_uuid(child);
}
std::string grant_key(const std::string &name, const std::string &filter)
{
	return json::array({name, filter}).dump();
}
} // namespace
bool ObsToolHost::permitted(const std::string &name, const std::string &filter) const
{
	auto found = grants_.find(grant_key(name, filter));
	return found != grants_.end() && found->second == target_id(name, filter);
}

Parsed<Proposal> ObsToolHost::prepare_inspection(const json &args)
{
	Parsed<Proposal> result;
	result.error = "Choose a registered type or an existing source and optional filter.";
	if (!args.is_object() || args.size() != 1 || !args.contains("candidates") ||
	    !args.at("candidates").is_array() || args.at("candidates").empty())
		return result;
	auto &p = result.value;
	p.tool = kToolInspect;
	p.reason = obs_module_text("Inspect.Reason");
	p.apply_data = {{"pending", json::array()}, {"selected", json::array()}};
	std::set<std::string> seen;
	for (auto c : args.at("candidates")) {
		if (!c.is_object() || c.size() != 4)
			return result;
		for (auto k : {"type_id", "source", "filter", "purpose"}) {
			if (!c.contains(k))
				return result;
			if (c[k].is_null())
				c[k] = "";
			if (!c[k].is_string() || c[k].get<std::string>().find('\0') != std::string::npos)
				return result;
		}
		auto type = c["type_id"].get<std::string>(), source = c["source"].get<std::string>(),
		     filter = c["filter"].get<std::string>();
		if (type.empty() == source.empty() || (!filter.empty() && source.empty()) || c["purpose"] == "" ||
		    !seen.insert(json::array({type, source, filter}).dump()).second)
			return result;
		ProposalItem item;
		item.after = c.at("purpose").get<std::string>();
		bool granted = false;
		if (!type.empty()) {
			if (select_item(type, "", "check").ref.empty())
				return result;
			for (const auto &[ref, selected] : selections_)
				if (selected.type == type && still_selected(selected)) {
					c["selection"] = ref;
					granted = true;
					break;
				}
			item.label = QString::fromUtf8(obs_module_text("Inspect.Type"))
					     .arg(QString::fromUtf8(obs_source_get_display_name(type.c_str())) + " — " +
						  QString::fromStdString(type))
					     .toStdString();
		} else {
			auto id = target_id(source, filter);
			if (id.empty())
				return result;
			c["identity"] = id;
			granted = permitted(source, filter);
			const auto label = QString::fromUtf8(
				obs_module_text(filter.empty() ? "Inspect.Source" : "Inspect.Filter"));
			item.label = (filter.empty() ? label.arg(QString::fromStdString(source))
						     : label.arg(QString::fromStdString(source),
								 QString::fromStdString(filter)))
					     .toStdString();
		}
		c.erase("purpose");
		if (granted) {
			c.erase("identity");
			p.apply_data["selected"].push_back(c);
		} else {
			p.items.push_back(item);
			p.apply_data["pending"].push_back(c);
		}
	}
	result.ok = true;
	result.error.clear();
	return result;
}

bool ObsToolHost::inspect(const Proposal &p, const std::vector<bool> &choices, json &out)
{
	if (p.tool != kToolInspect || p.state != ProposalState::Pending ||
	    choices.size() != p.apply_data.at("pending").size())
		return false;
	auto updated = grants_;
	auto types = selections_;
	out = {{"selected", p.apply_data.at("selected")}};
	for (size_t i = 0; i < choices.size(); ++i) {
		if (!choices[i])
			continue;
		auto c = p.apply_data.at("pending")[i];
		auto type = c.at("type_id").get<std::string>();
		if (type.empty()) {
			std::string source = c.at("source"), filter = c.at("filter");
			auto id = target_id(source, filter);
			if (id.empty() || c.at("identity") != id)
				return false;
			updated[grant_key(source, filter)] = id;
			c.erase("identity");
		} else {
			auto ref = "S" + std::to_string(next_selection_++);
			auto item = select_item(type, "", ref);
			if (item.ref.empty())
				return false;
			types.emplace(ref, std::move(item));
			c["selection"] = ref;
		}
		out["selected"].push_back(c);
	}
	grants_ = std::move(updated);
	selections_ = std::move(types);
	return true;
}

const Selection *ObsToolHost::selection(const std::string &ref) const
{
	auto it = selections_.find(ref);
	return it == selections_.end() ? nullptr : &it->second;
}
std::vector<std::pair<std::string, std::string>> ObsToolHost::selectable_types()
{
	return aia::selectable_types();
}
std::string ObsToolHost::select_local(const std::string &type, const std::string &file)
{
	auto item = select_item(type, file, "S" + std::to_string(next_selection_++));
	if (item.ref.empty())
		return {};

	const auto ref = item.ref;
	selections_.emplace(ref, std::move(item));
	return ref;
}

std::string ObsToolHost::run_read_tool(const std::string &name, const std::string &arguments)
{
	const auto args = nlohmann::json::parse(arguments, nullptr, false);
	const auto invalid = R"({"status":"error","error":"invalid read arguments"})";
	if (!args.is_object())
		return invalid;
	if (name == kToolSelectedType) {
		if (args.size() != 1 || !args.contains("selection") || !args["selection"].is_string())
			return invalid;
		auto *item = selection(args["selection"].get<std::string>());
		if (!item)
			return R"({"error":"Ask the user to select this item in the dock."})";
		return read_selected_type(*item);
	}
	if (name == kToolListSourceTypes || name == kToolListScenesAndSources) {
		if (name == kToolListScenesAndSources && args.empty())
			return read_scenes_and_sources();
		if (args.size() != 1 || !args.contains("offset"))
			return invalid;
		const auto &offset = args.at("offset");
		if (!offset.is_null() && !offset.is_number_unsigned())
			return invalid;
		const auto start = offset.is_null() ? size_t{0} : offset.get<size_t>();
		return name == kToolListSourceTypes ? read_source_types(start) : read_scenes_and_sources(start);
	}
	if (name != kToolGetSourceDetails && !args.empty())
		return invalid;
	if (name == kToolListSetups)
		return read_obs_setups();
	if (name == kToolGetObsStatus)
		return read_obs_status();
	if (name == kToolReadLog)
		return read_obs_log();
	if (name == kToolGetSourceDetails) {
		if (args.size() != 1 || !args.contains("source") || !args.at("source").is_string())
			return invalid;
		const std::string source = args.at("source").get<std::string>();
		if (source.find('\0') != std::string::npos)
			return invalid;
		if (source.empty())
			return R"({"status":"error","error":"source must not be empty"})";
		return read_source_details(source,
					   [&](const std::string &filter) { return permitted(source, filter); });
	}
	return R"({"status":"error","error":"unknown tool"})";
}

Parsed<Proposal> ObsToolHost::prepare_change(const ChangeRequest &request)
{
	for (const auto &c : request.changes)
		if ((c.target == ChangeTarget::SourceSetting || c.target == ChangeTarget::FilterSetting) &&
		    !permitted(c.source, c.target == ChangeTarget::FilterSetting ? c.filter : ""))
			return {false, {}, "Use request_inspection for this exact target first."};
	if (request.restore_proposal_id)
		for (const auto &v : request.restore_entries)
			if ((v.at("target") == "source_setting" || v.at("target") == "filter_setting") &&
			    !permitted(v.at("source"),
				       v.at("target") == "filter_setting" ? v.at("filter").get<std::string>() : ""))
				return {false, {}, "Select the original target first."};
	return prepare_change_proposal(request);
}

Parsed<Proposal> ObsToolHost::prepare_add(const AddRequest &request)
{
	return prepare_add_proposal(request, selection(request.selection));
}

Parsed<Proposal> ObsToolHost::prepare_remove(const RemoveRequest &request)
{
	return prepare_remove_proposal(request);
}

bool ObsToolHost::awaiting_initialization(const Proposal &proposal)
{
	return start_browser_if_needed(proposal);
}

bool ObsToolHost::apply(const Proposal &proposal, std::string &error)
{
	if (proposal.tool == kToolAction)
		return false;
	if (proposal.tool == kToolSetup)
		return apply_setup(proposal, error);
	if (proposal.tool == kToolScene)
		return apply_scene(proposal, error);
	if (proposal.tool == kToolBatch)
		return apply_batch(proposal, error);
	const auto &data = proposal.apply_data;
	if (data.contains("changes"))
		for (const auto &v : data.at("changes"))
			if ((v.at("target") == "source_setting" || v.at("target") == "filter_setting") &&
			    !permitted(v.at("source"),
				       v.at("target") == "filter_setting" ? v.at("filter").get<std::string>() : "")) {
				error = "Inspection target changed.";
				return false;
			}
	return apply_proposal(proposal, error, data.is_object() ? selection(data.value("selection", "")) : nullptr);
}

} // namespace aia
