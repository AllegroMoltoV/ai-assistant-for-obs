#include "tool-definitions.h"

#include "add-kinds.h"
#include "change-request.h"
#include "scene-request.h"

namespace aia {

namespace {

using nlohmann::json;

json nullable_string(const char *description)
{
	return {{"type", json::array({"string", "null"})}, {"description", description}};
}

// strict のスキーマは、すべての項目を required に入れ、追加の項目を禁じる
json object_schema(json properties)
{
	json required = json::array();
	for (const auto &item : properties.items())
		required.push_back(item.key());
	return {{"type", "object"},
		{"properties", std::move(properties)},
		{"required", std::move(required)},
		{"additionalProperties", false}};
}

json function_tool(const char *name, const char *description, json parameters)
{
	return {{"type", "function"},
		{"name", name},
		{"description", description},
		{"parameters", std::move(parameters)},
		{"strict", true}};
}

json change_settings_schema()
{
	json targets = json::array();
	for (const auto &info : change_targets())
		targets.push_back(info.name);

	json change = object_schema({
		{"target",
		 {{"type", "string"},
		  {"enum", targets},
		  {"description",
		   "What to change. source_setting/filter_setting: a key in the source or filter settings. "
		   "source_placement: one ungrouped scene item, {x,y,width,height,order} in integer canvas pixels, order 0 at bottom. filter_order: OBS filter index. Submit each layout change alone. source_visibility: show or hide a scene item. filter_enabled: enable or disable a filter. "
		   "audio_mute, audio_volume_db, audio_monitoring, audio_sync_offset_ms, audio_tracks: audio "
		   "properties of a source. output_setting: an output setting such as SimpleOutput/VBitrate or "
		   "streamEncoder.json/bitrate. video_setting: a key in the Video section such as Video/FPSCommon."}}},
		{"scene",
		 nullable_string("Scene name. Required for source_visibility or source_placement, otherwise null.")},
		{"source", nullable_string("Source name. Null for output_setting and video_setting.")},
		{"filter", nullable_string("Filter name. Required for filter_setting and filter_enabled.")},
		{"key", nullable_string("Setting key. Required for source_setting, filter_setting, output_setting and "
					"video_setting. For output_setting and video_setting use Section/Key or "
					"streamEncoder.json/key or recordEncoder.json/key.")},
		{"value_json",
		 {{"type", "string"},
		  {"description",
		   "The new value encoded as JSON, for example true, -6.5, \"monitor_and_output\", [1,2] or 4500. "
		   "audio_monitoring takes \"off\" or \"monitor_and_output\"."}}},
	});

	return object_schema({
		{"reason",
		 {{"type", "string"},
		  {"description", "Why this change should fix the problem, in the user's language."}}},
		{"restore_proposal_id",
		 {{"type", json::array({"integer", "null"})},
		  {"description",
		   "To restore existing changes in an applied change_settings or propose_batch proposal, supply its proposal_id and an empty "
		   "changes array. Otherwise use null and supply the changes."}}},
		{"changes", {{"type", "array"}, {"items", std::move(change)}}},
	});
}

json add_item_schema()
{
	json kinds = json::array({"selected"});
	for (const auto &info : add_kinds())
		kinds.push_back(info.name);

	return object_schema({
		{"reason",
		 {{"type", "string"},
		  {"description", "Why this addition should fix the problem, in the user's language."}}},
		{"kind",
		 {{"type", "string"},
		  {"enum", kinds},
		  {"description", "Use selected only for an item the user selected in the dock."}}},
		{"selection",
		 nullable_string("Exact selection reference from the user for selected. Null for built-in kinds.")},
		{"source", nullable_string("For filters: the source to attach the filter to. Otherwise null.")},
		{"scene", nullable_string("For sources: the scene to place the new source in. Otherwise null.")},
		{"name", {{"type", "string"}, {"description", "Name of the new filter or source."}}},
		{"settings_json",
		 {{"type", "string"},
		  {"description",
		   "Initial settings encoded as a JSON object, for example {\"url\":\"https://...\"}. Use {} for defaults."}}},
	});
}

json inspection_schema()
{
	auto entry = object_schema(
		{{"type_id", nullable_string("New type from list_source_types, or null for an existing object.")},
		 {"source", nullable_string("Existing source or scene name.")},
		 {"filter", nullable_string("Existing filter on source, otherwise null.")},
		 {"purpose", {{"type", "string"}, {"description", "Brief purpose in the user's language."}}}});
	return object_schema({{"candidates", {{"type", "array"}, {"items", entry}}}});
}

json batch_schema()
{
	json integer = {{"type", "integer"}};
	auto box = object_schema(
		{{"x", integer}, {"y", integer}, {"width", integer}, {"height", integer}, {"order", integer}});
	auto fields = add_item_schema()["properties"];
	fields.erase("reason");
	fields.erase("scene");
	fields["kind"]["enum"] = {"selected", "noise_suppression", "gain", "compressor", "crop", "color_source"};
	fields["settings_json"]["description"] =
		"JSON object of initial property values, {} for defaults. No paths or URLs.";
	fields["id"] = {{"type", "string"}, {"description", "Unique local ID."}};
	fields["parent_ref"] = nullable_string("For filters on an earlier addition: its id, source null.");
	fields["audio_key"] = nullable_string("Exact audio choice property for audio_ref, omit from settings_json.");
	fields["audio_ref"] = nullable_string("Earlier audio addition id to bind to audio_key.");
	fields["layout"] = {
		{"anyOf", json::array({box, integer, json{{"type", "null"}}})},
		{"description",
		 "Canvas rectangle and zero-based layer at insertion, filter index for filters, null for default."}};
	auto changes = change_settings_schema()["properties"]["changes"];
	changes["items"]["properties"]["target"]["description"] =
		"Existing source or filter in this scene. Placement uses {x,y,width,height,order}, bottom layer 0.";
	changes["items"]["properties"]["target"]["enum"] = {
		"source_setting",    "filter_setting",       "source_placement", "filter_order",
		"source_visibility", "filter_enabled",       "audio_mute",       "audio_volume_db",
		"audio_monitoring",  "audio_sync_offset_ms", "audio_tracks"};
	return object_schema({{"scene", {{"type", "string"}}},
			      {"reason", {{"type", "string"}}},
			      {"changes", changes},
			      {"additions", {{"type", "array"}, {"items", object_schema(fields)}}}});
}

json remove_item_schema()
{
	return object_schema({
		{"reason",
		 {{"type", "string"}, {"description", "Why this item should be deleted, in the user's language."}}},
		{"kind",
		 {{"type", "string"},
		  {"enum", json::array({"filter", "source"})},
		  {"description", "Whether to delete a filter or a source."}}},
		{"source", nullable_string("For filters: the source the filter is attached to. Otherwise null.")},
		{"scene", nullable_string("For sources: the scene to remove the source from. Otherwise null.")},
		{"name", {{"type", "string"}, {"description", "Name of the filter or source to delete."}}},
	});
}

} // namespace

const std::vector<FunctionToolInfo> &function_tools()
{
	static const std::vector<FunctionToolInfo> tools = {
		{kToolSelectedType, ToolKind::Read,
		 "Inspect only a dock selection. Read current properties and choices again before adding.",
		 object_schema({{"selection", {{"type", "string"}}}})},
		{kToolListSourceTypes, ToolKind::Read,
		 "List registered OBS input and filter type IDs, without opening their settings. Use request_inspection for select_to_inspect types. Pass next_offset to continue.",
		 object_schema({{"offset",
				 {{"type", json::array({"integer", "null"})},
				  {"description", "Zero or null for the first page."}}}})},
		{kToolGetObsStatus, ToolKind::Read,
		 "Get the current OBS Studio status: OBS version, OS, canvas and output resolution and FPS, output mode "
		 "and output settings, whether streaming, recording, replay buffer and virtual camera are active, "
		 "dropped frames, frames skipped due to encoding lag, frames missed due to rendering lag, and CPU usage.",
		 object_schema(json::object())},
		{kToolListScenesAndSources, ToolKind::Read,
		 "List scene_controls (Studio Mode, Preview, Program, transitions, duration and availability), scenes and their items with visibility, and audio sources with volume, mute, monitoring, sync "
		 "offset and tracks. Continue with next_offset until null. A scene can span pages.",
		 object_schema({{"offset",
				 {{"type", json::array({"integer", "null"})},
				  {"description", "Zero or null for the first page."}}}})},
		{kToolGetSourceDetails, ToolKind::Read,
		 "List filters and inspect granted source or filter settings only. If inspection_required, use request_inspection for that exact object.",
		 object_schema({{"source", {{"type", "string"}, {"description", "Source name."}}}})},
		{kToolReadLog, ToolKind::Read,
		 "Read the last 300 lines of the current OBS log. Lines that repeat the same message are collapsed into one line with the count. Secrets are masked.",
		 object_schema(json::object())},
		{kToolChangeSettings, ToolKind::Operation,
		 "Propose changes to existing OBS settings. The user sees the before and after values and must approve "
		 "before anything changes. Output and video settings cannot be changed while streaming, recording, the "
		 "replay buffer or the virtual camera is active. Some output settings such as the encoder type cannot be "
		 "applied by this tool; for those, explain the steps in the OBS settings window instead.",
		 change_settings_schema()},
		{kToolInspect, ToolKind::Operation,
		 "Offer relevant types and existing objects for inspection together. Only inspect those selected. This never changes OBS.",
		 inspection_schema()},
		{kToolListSetups, ToolKind::Read,
		 "List the current and available profile and scene collection names. Use only for profile or scene collection requests.",
		 object_schema(json::object())},
		{kToolSetup, ToolKind::Operation,
		 "Submit alone while all outputs are stopped. Duplicate the active profile and activate its copy, or switch to an existing profile or scene collection.",
		 object_schema(
			 {{"action",
			   {{"type", "string"},
			    {"enum", json::array({"duplicate_profile", "switch_profile", "switch_collection"})}}},
			  {"name",
			   {{"type", "string"}, {"description", "Exact destination name. New name for a duplicate."}}},
			  {"reason", {{"type", "string"}, {"description", "Purpose in the user's language."}}}})},
		{kToolAction, ToolKind::Operation,
		 "Propose one local action for the current or next stream. Submit alone. Trigger on every completed entry into a named Program scene. Cancel pending time on exit. Never unmute.",
		 object_schema(
			 {{"scene", {{"type", "string"}, {"description", "Existing Program trigger scene name."}}},
			  {"operation", {{"type", "string"}, {"enum", json::array({"mute", "notify", "switch"})}}},
			  {"target",
			   nullable_string(
				   "Exact audio source for mute, different scene for switch, null for dock notification.")},
			  {"seconds",
			   {{"type", "integer"},
			    {"minimum", 0},
			    {"description",
			     "Continuous seconds in scene. Zero for mute, positive for notify, zero or more for switch."}}}})},
		{kToolScene, ToolKind::Operation,
		 "Propose scene creation, transition settings and one display destination. Submit alone with all outputs stopped. Use null for each unchanged field.",
		 object_schema(
			 {{"reason", {{"type", "string"}, {"description", "Purpose in the user's language."}}},
			  {"create_scene",
			   nullable_string(
				   "Unique name for a new empty scene. Repeat this name to display the created scene.")},
			  {"preview", nullable_string("Scene to show only in Studio Mode Preview. Leave program null.")},
			  {"program", nullable_string("Scene to switch Program to in either mode. Leave preview null.")},
			  {"transition", nullable_string("Existing transition name to select globally.")},
			  {"duration_ms",
			   {{"type", json::array({"integer", "null"})},
			    {"minimum", kMinTransitionMs},
			    {"maximum", kMaxTransitionMs},
			    {"description", "Global duration in milliseconds. Null for fixed transitions."}}}})},
		{kToolBatch, ToolKind::Operation,
		 "Propose existing changes then additions in order, with outputs stopped. Use approved selections or built-in kinds. Show effects and settings.",
		 batch_schema()},
		{kToolAddItem, ToolKind::Operation,
		 "Propose adding a noise suppression, gain, compressor or crop filter, an application audio capture "
		 "source, a browser source, or a color source. The user must approve before anything is added. You may also propose a dock selection after inspecting it.",
		 add_item_schema()},
		{kToolRemoveItem, ToolKind::Operation,
		 "Propose deleting a filter or source that this assistant added with add_item or propose_batch. Only items added by this "
		 "assistant can be deleted; the plugin refuses anything the user created. The user must approve, and the "
		 "deletion cannot be undone.",
		 remove_item_schema()},
	};
	return tools;
}

const FunctionToolInfo *find_function_tool(const std::string &name)
{
	for (const auto &tool : function_tools()) {
		if (name == tool.name)
			return &tool;
	}
	return nullptr;
}

json build_tools_json()
{
	json tools = json::array();
	tools.push_back({{"type", "web_search"}});
	for (const auto &tool : function_tools())
		tools.push_back(function_tool(tool.name, tool.description, tool.parameters));
	return tools;
}

} // namespace aia
