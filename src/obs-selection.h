#pragma once
#include <string>
#include <vector>
#include <utility>
#include <nlohmann/json.hpp>

namespace aia {
struct Selection {
	std::string ref;
	std::string type;
	bool filter = false;
	std::string file;
	std::string fingerprint;
};
std::string selection_route(const std::string &id, bool filter);
std::vector<std::pair<std::string, std::string>> selectable_types();
Selection select_item(const std::string &type, const std::string &file, const std::string &ref);
bool still_selected(const Selection &selection);
std::string read_selected_type(const Selection &selection);
} // namespace aia
