#pragma once
#include "change-request.h"
#include <chrono>
#include <optional>
#include <vector>

namespace aia {

struct Action {
	std::string scene, operation, target;
	int seconds = 0;
};
Parsed<Action> parse_action(const std::string &arguments);
bool conflicts(const std::vector<Action> &active, const Action &next);

bool specific_device(const std::string &device);
const char *binding_change(const nlohmann::json &approved, const nlohmann::json &current);

enum class Approval { Once, Ask, Always };
enum class ActionEdit { Approve, Revoke, Disable, Delete };
struct ActionRow {
	unsigned long long id;
	std::string description, status;
	bool active;
	std::string notice;
	std::vector<std::string> history;
	Approval approval = Approval::Once;
	bool damaged = false, disabled = false;
};

// One edge, one execution. The first stable frame is the baseline, including when armed mid-stream.
class SceneTrigger {
public:
	using Time = std::chrono::steady_clock::time_point;
	void reset()
	{
		inside_.reset();
		entered_.reset();
	}
	bool observe(bool inside, Time now, int seconds);
	bool waiting() const { return entered_.has_value(); }

private:
	std::optional<bool> inside_;
	std::optional<Time> entered_;
};

} // namespace aia
