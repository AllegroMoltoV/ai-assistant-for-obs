#include "obs-selection.h"
#include "core/add-kinds.h"
#include <obs.hpp>
#include <QFileInfo>
#include <QFile>
#include <QCryptographicHash>

namespace aia {
std::string selection_route(const std::string &id, bool filter)
{
	const auto flags = obs_get_source_output_flags(id.c_str());
	if (flags & (OBS_SOURCE_DEPRECATED | OBS_SOURCE_CAP_DISABLED))
		return "disabled_or_deprecated";
	for (auto &fixed : add_kinds())
		if (id == fixed.obs_id)
			return "built_in";
	if (id == "image_source")
		return "choose_png";
	if (id == "ffmpeg_source")
		return "choose_wav";
	// 機器、外部入力、操作を受け取る型を汎用の映像生成に含めない。
	if (flags & (OBS_SOURCE_ASYNC | OBS_SOURCE_INTERACTION | OBS_SOURCE_COMPOSITE | OBS_SOURCE_DO_NOT_DUPLICATE))
		return "manual_input";
	if (!filter && (!(flags & OBS_SOURCE_VIDEO) || (flags & OBS_SOURCE_AUDIO)))
		return "manual_capture";
	return "select_to_inspect";
}

static bool registered(const std::string &type, bool &filter)
{
	for (bool f : {false, true}) {
		const char *id = nullptr;
		for (size_t i = 0; f ? obs_enum_filter_types(i, &id) : obs_enum_input_types(i, &id); ++i) {
			if (id && type == id) {
				filter = f;
				return true;
			}
		}
	}
	return false;
}

std::vector<std::pair<std::string, std::string>> selectable_types()
{
	std::vector<std::pair<std::string, std::string>> result;
	for (bool filter : {false, true}) {
		const char *id = nullptr;
		for (size_t i = 0; filter ? obs_enum_filter_types(i, &id) : obs_enum_input_types(i, &id); ++i) {
			if (!id || selection_route(id, filter) != "select_to_inspect")
				continue;
			const char *display = obs_source_get_display_name(id);
			if (display)
				result.emplace_back(id, std::string(display) + " — " + id);
		}
	}
	return result;
}

static std::string fingerprint(const std::string &path, bool image)
{
	const auto name = QString::fromStdString(path);
	if (name.startsWith("//") || name.startsWith("\\\\") || !QFileInfo(name).isAbsolute() ||
	    !QFileInfo(name).isFile())
		return {};
	QFile file(name);
	if (!file.open(QIODevice::ReadOnly))
		return {};
	const auto header = file.peek(12);
	if (image ? !header.startsWith(QByteArray::fromHex("89504e470d0a1a0a"))
		  : !(header.startsWith("RIFF") && header.mid(8, 4) == "WAVE"))
		return {};
	QCryptographicHash hash(QCryptographicHash::Sha256);
	return hash.addData(&file) ? hash.result().toHex().toStdString() : std::string();
}

bool still_selected(const Selection &s)
{
	bool filter = false;
	if (s.ref.empty() || !registered(s.type, filter) || filter != s.filter)
		return false;
	auto route = selection_route(s.type, filter);
	if (route == "select_to_inspect")
		return s.file.empty();
	if (route != "choose_png" && route != "choose_wav")
		return false;
	return !s.fingerprint.empty() && s.fingerprint == fingerprint(s.file, route == "choose_png");
}

Selection select_item(const std::string &type, const std::string &file, const std::string &ref)
{
	Selection s;
	if (!registered(type, s.filter))
		return {};
	s.type = type;
	s.file = file;
	s.ref = ref;
	if (!file.empty()) {
		const auto route = selection_route(type, s.filter);
		if (route != "choose_png" && route != "choose_wav")
			return {};
		s.fingerprint = fingerprint(file, route == "choose_png");
		if (s.fingerprint.empty())
			return {};
	} else if (!still_selected(s))
		return {};
	return s;
}
} // namespace aia
