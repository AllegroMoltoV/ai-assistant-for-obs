#pragma once

#include "change-request.h"

namespace aia {

// OBS 33 OBSBasic::SetTransitionDuration clamps editable durations to this interval.
inline constexpr int kMinTransitionMs = 50;
inline constexpr int kMaxTransitionMs = 20000;

struct SceneRequest {
	std::string reason, create, preview, program, transition;
	int duration_ms = 0;
};

Parsed<SceneRequest> parse_scene_request(const std::string &arguments);
} // namespace aia
