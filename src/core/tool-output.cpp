#include "tool-output.h"
#include "secrets.h"

namespace aia {

namespace {

constexpr const char *kTruncatedHead = "\n[truncated: the rest was omitted]";
constexpr const char *kTruncatedTail = "[truncated: earlier lines were omitted]\n";

bool is_continuation(unsigned char c)
{
	return (c & 0xC0) == 0x80;
}

} // namespace

std::string scene_page(const nlohmann::json &input, size_t offset, size_t max_bytes)
{
	using nlohmann::json;
	auto dump = [](const json &v) {
		return v.dump(-1, ' ', false, json::error_handler_t::replace);
	};
	auto controls = input.at("scene_controls");
	auto transitions = std::move(controls.at("transitions"));
	controls["transitions"] = json::array();
	json page = mask_secrets_in_json(json{{"current_scene", input.at("current_scene")},
					      {"scene_controls", controls},
					      {"scenes", json::array()},
					      {"audio_sources", json::array()},
					      {"next_offset", nullptr}});
	auto bytes = dump(page).size();
	if (bytes > max_bytes)
		return R"({"error":"scene controls too large"})";
	size_t index = 0;
	// Count the serialized bytes of each new row, including its separators and scene header.
	auto append = [&](json &rows, const json &value, const json *scene_name = nullptr) {
		if (index < offset) {
			++index;
			return true;
		}
		auto row = mask_secrets_in_json(value);
		auto extra = dump(row).size() + !rows.empty();
		json scene;
		if (scene_name) {
			scene = {{"name", mask_secrets_in_json(*scene_name)}, {"items", json::array()}};
			extra += dump(scene).size();
		}
		auto digits = std::to_string(index + 1).size();
		if (bytes + extra + (digits > 4 ? digits - 4 : 0) > max_bytes) {
			if (offset == index) {
				page["error"] = "row too large";
				++index;
			}
			page["next_offset"] = index;
			return false;
		}
		if (scene_name) {
			scene["items"].push_back(std::move(row));
			rows.push_back(std::move(scene));
		} else {
			rows.push_back(std::move(row));
		}
		++index;
		bytes += extra;
		return true;
	};
	auto finish = [&] {
		auto result = dump(page);
		if (result.size() > max_bytes)
			return json{{"error", "row too large"}, {"next_offset", index}}.dump();
		return result;
	};
	for (const auto &t : transitions)
		if (!append(page["scene_controls"]["transitions"], t))
			return finish();
	auto &scenes = page["scenes"];
	for (const auto &scene : input.at("scenes")) {
		const auto &items = scene.at("items");
		if (items.empty() && !append(scenes, scene))
			return finish();
		const auto start = scenes.size();
		for (const auto &item : items) {
			const bool first = scenes.size() == start;
			if (!append(first ? scenes : scenes.back()["items"], item, first ? &scene.at("name") : nullptr))
				return finish();
		}
	}
	for (const auto &audio : input.at("audio_sources"))
		if (!append(page["audio_sources"], audio))
			return finish();
	if (offset > index)
		return R"({"error":"invalid offset"})";
	return finish();
}

std::string type_page(const nlohmann::json &types, size_t offset, size_t max_bytes)
{
	using nlohmann::json;
	if (!types.is_array() || offset > types.size())
		return R"({"error":"invalid offset"})";
	std::string result = R"({"types":[)";
	for (size_t i = offset; i < types.size(); ++i) {
		const auto row = mask_secrets_in_json(types[i]).dump(-1, ' ', false, json::error_handler_t::replace);
		const auto suffix = std::string(R"(],"next_offset":)") +
				    (i + 1 == types.size() ? "null" : std::to_string(i + 1)) + "}";
		if (result.size() + row.size() + suffix.size() + (i != offset) > max_bytes) {
			if (i == offset)
				return json({{"error", "type too large"}, {"next_offset", i + 1}}).dump();
			return result + R"(],"next_offset":)" + std::to_string(i) + "}";
		}
		if (i != offset)
			result += ',';
		result += row;
	}
	return result + R"(],"next_offset":null})";
}

std::string limit_head(const std::string &text, size_t max_bytes)
{
	if (text.size() <= max_bytes)
		return text;
	size_t end = max_bytes;
	while (end > 0 && is_continuation(static_cast<unsigned char>(text[end])))
		--end;
	return text.substr(0, end) + kTruncatedHead;
}

std::string limit_tail(const std::string &text, size_t max_bytes)
{
	if (text.size() <= max_bytes)
		return text;
	size_t start = text.size() - max_bytes;
	while (start < text.size() && is_continuation(static_cast<unsigned char>(text[start])))
		++start;
	// 行の途中から始めないよう、次の改行の後ろから残す
	const size_t newline = text.find('\n', start);
	if (newline != std::string::npos && newline + 1 < text.size())
		start = newline + 1;
	return kTruncatedTail + text.substr(start);
}

} // namespace aia
