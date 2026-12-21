#include "obs-tool-host.h"
#include "scene-state.h"
#include "core/tool-definitions.h"
#include <obs-module.h>
#include <QScopedValueRollback>
#include <QString>
#include <QTime>
#ifdef _WIN32
#include <windows.h>
#endif
#include <memory>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QFile>
#include <util/config-file.h>
#include <algorithm>

namespace aia {
namespace {
using namespace scenes;
QString trAction(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

std::string program(const State &s)
{
	if (s.busy() || uuid(s.program).empty())
		return {};
	OBSSourceAutoRelease active = obs_transition_get_active_source(s.output);
	if (!active || name_of(active) != name_of(s.program) || (!s.studio && uuid(active) != uuid(s.program)))
		return {};
	return name_of(s.program);
}

// Keep the read handle open through the mute. Checking NTFS metadata avoids reading
// an entire media file on the frontend thread on every timer tick.
#ifdef _WIN32
struct CloseFile {
	void operator()(void *h) const { CloseHandle(h); }
};
using FileGuard = std::unique_ptr<void, CloseFile>;
#else
struct FileGuard {};
#endif

QByteArray revision(const QFileInfo &file, FileGuard &guard)
{
#ifdef _WIN32
	auto path = file.absoluteFilePath();
	if (!file.isAbsolute() || path.startsWith("//") ||
	    GetDriveTypeW(path.left(3).toStdWString().c_str()) != DRIVE_FIXED)
		return {};
	auto h = CreateFileW(path.toStdWString().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
			     FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE)
		return {};
	guard.reset(h);
	FILE_BASIC_INFO info{};
	BY_HANDLE_FILE_INFORMATION id{};
	wchar_t fs[32]{};
	if (GetFileType(h) != FILE_TYPE_DISK ||
	    !GetVolumeInformationByHandleW(h, nullptr, 0, nullptr, nullptr, nullptr, fs, 32) ||
	    wcscmp(fs, L"NTFS") != 0 || !GetFileInformationByHandle(h, &id) ||
	    !GetFileInformationByHandleEx(h, FileBasicInfo, &info, sizeof(info)) || !info.ChangeTime.QuadPart ||
	    (info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY))
		return {};
	QByteArray bytes = path.toUtf8();
	for (auto v : {id.dwVolumeSerialNumber, id.nFileIndexHigh, id.nFileIndexLow, id.nFileSizeHigh, id.nFileSizeLow})
		bytes += ':' + QByteArray::number(static_cast<qulonglong>(v));
	return bytes + ':' + QByteArray::number(info.LastWriteTime.QuadPart) + ':' +
	       QByteArray::number(info.ChangeTime.QuadPart);
#else
	(void)file;
	(void)guard;
	return {};
#endif
}

json binding(const Action &a, const State &s, const List &list, std::string &error, bool verify = false,
	     FileGuard *hold = nullptr)
{
	auto fail = [&](const char *key) {
		error = trAction(key).toStdString();
		return json(nullptr);
	};
	auto *from = list.find(a.scene);
	if (!from)
		return fail("Action.Missing");
	auto *config = obs_frontend_get_user_config();
	auto *collection = config ? config_get_string(config, "Basic", "SceneCollectionFile") : nullptr;
	if (!collection || !*collection)
		return fail("Action.Unknown");
	json b = {{"scene", uuid(from)}, {"collection", collection}};
	if (a.operation == "switch") {
		auto *to = list.find(a.target);
		if (!to)
			return fail("Action.Missing");
		if (overridden(to) || uuid(s.effect).empty() || s.output.Get() != s.effect.Get())
			return fail("Action.Unknown");
		std::string type = obs_source_get_unversioned_id(s.effect);
		// OBS recreates built-in transitions with new UUIDs when loading a collection.
		bool builtin = type == "fade_transition" || type == "cut_transition";
		b["switch"] = json::array({uuid(to), type, builtin ? "" : uuid(s.effect), s.ms, s.studio});
		b["reusable"] = builtin;
	} else if (a.operation == "mute") {
		OBSSourceAutoRelease to = obs_get_source_by_name(a.target.c_str());
		if (uuid(to).empty() || name_of(to) != a.target)
			return fail("Action.Missing");
		if (obs_source_get_type(to) != OBS_SOURCE_TYPE_INPUT ||
		    !(obs_source_get_output_flags(to) & OBS_SOURCE_AUDIO))
			return fail("Action.Unknown");
		OBSDataAutoRelease config = obs_source_get_settings(to);
		std::string type = obs_source_get_unversioned_id(to);
		std::string device = obs_data_get_string(config, "device_id");
		bool wasapi = type == "wasapi_input_capture" || type == "wasapi_output_capture";
		if (wasapi && !specific_device(device))
			return fail("Action.Device");
		if (wasapi && verify) {
			auto *props = obs_source_properties(to);
			auto *items = props ? obs_properties_get(props, "device_id") : nullptr;
			bool found = false;
			for (size_t i = 0; items && i < obs_property_list_item_count(items); ++i) {
				auto *id = obs_property_list_item_string(items, i);
				if (id && device == id && !obs_property_list_item_disabled(items, i))
					found = true;
			}
			if (props)
				obs_properties_destroy(props);
			if (!found)
				return fail("Action.Unplugged");
		}
		auto fingerprint = [](const QByteArray &value) {
			return QCryptographicHash::hash(value, QCryptographicHash::Sha256).toHex().toStdString();
		};
		b["mute"] = json::array({uuid(to), type, fingerprint(QByteArray::fromStdString(device))});
		b["reusable"] = wasapi;
		if (type == "ffmpeg_source" && obs_data_get_bool(config, "is_local_file")) {
			QFileInfo file(QString::fromUtf8(obs_data_get_string(config, "local_file")));
			FileGuard temporary;
			auto token = revision(file, hold ? *hold : temporary);
			if (token.isEmpty())
				return fail("Action.FileUnreadable");
			b["asset"] = {{"ntfs", fingerprint(token)}};
			b["reusable"] = true;
		}
	}
	return b;
}

bool same_target(const json &approved, const json &current, std::string &error)
{
	auto *reason = binding_change(approved, current);
	if (!reason)
		return true;
	if (error.empty())
		error = trAction(reason).toStdString();
	return false;
}
QString description(const Action &a)
{
	auto scene = QString::fromStdString(a.scene), target = QString::fromStdString(a.target);
	auto when = a.seconds ? trAction("Action.Delay").arg(scene, QString::number(a.seconds))
			      : trAction("Action.Enter").arg(scene);
	return when + (a.operation == "notify"
			       ? trAction("Action.Notify")
			       : trAction(a.operation == "mute" ? "Action.Mute" : "Action.Switch").arg(target));
}
} // namespace

Parsed<Proposal> ObsToolHost::prepare_action(const Action &a)
{
	bool live = obs_frontend_streaming_active();
	scenes::State s;
	if (stream_ != (live ? Stream::Live : Stream::Offline) || program(s).empty())
		return {false, {}, trAction("Action.Unknown").toStdString()};
	std::vector<Action> active;
	for (auto &r : actions_)
		if (r.row.active)
			active.push_back(r.spec);
	if (conflicts(active, a))
		return {false, {}, trAction("Action.Conflict").toStdString()};
	std::string error;
	auto b = binding(a, s, scenes::List(false), error, true);
	if (b.is_null())
		return {false, {}, error};
	Proposal p;
	p.tool = kToolAction;
	auto message = description(a) + "\n" + trAction("Action.Rule");
	if (a.operation == "mute")
		message += "\n" + trAction("Action.Audio");
	if (a.operation == "switch")
		message += "\n" + trAction("Action.Video").arg(QString::fromStdString(scenes::name_of(s.effect)));
	p.reason = message.toStdString();
	nlohmann::json args = {{"scene", a.scene},
			       {"operation", a.operation},
			       {"seconds", a.seconds},
			       {"target", a.target}};
	if (a.operation == "notify")
		args["target"] = nullptr;
	p.apply_data = {{"args", args},
			{"binding", b},
			{"setup", setup_identity()},
			{"epoch", stream_epoch_},
			{"live", live}};
	return {true, p, {}};
}

bool ObsToolHost::arm_action(const Proposal &p, Approval approval, std::string &error)
{
	error = trAction("Action.Changed").toStdString();
	auto a = parse_action(p.apply_data.at("args").dump());
	if (!a.ok)
		return false;
	auto checked = prepare_action(a.value);
	if (!checked.ok) {
		error = checked.error;
		return false;
	}
	if (!same_target(p.apply_data.at("binding"), checked.value.apply_data.at("binding"), error) ||
	    p.apply_data != checked.value.apply_data)
		return false;
	bool live = stream_ == Stream::Live;
	RunningAction r{};
	r.spec = a.value;
	r.binding = p.apply_data.at("binding");
	r.row = {next_action_++, description(r.spec).toStdString(), {}, true, {}, {}};
	r.row.approval = approval;
	r.args = p.apply_data.at("args");
	if (approval == Approval::Always && !r.binding.value("reusable", true)) {
		error = trAction("Action.Unknown").toStdString();
		return false;
	}
	r.pending = !live && approval == Approval::Ask;
	if (!save_action(r)) {
		error = trAction("Action.Storage").toStdString();
		return false;
	}
	if (live)
		r.trigger.observe(program(scenes::State{}) == r.spec.scene, std::chrono::steady_clock::now(),
				  r.spec.seconds);
	actions_.push_back(std::move(r));
	++action_revision_;
	error.clear();
	return true;
}

std::vector<ActionRow> ObsToolHost::action_rows() const
{
	std::vector<ActionRow> rows;
	for (bool active : {true, false})
		for (auto i = actions_.rbegin(); i != actions_.rend(); ++i)
			if (i->row.active == active) {
				auto row = i->row;
				if (row.active) {
					bool live = stream_ == Stream::Live;
					auto period = row.approval == Approval::Always ? "Action.Ongoing"
						      : row.approval == Approval::Ask  ? "Action.Each"
										       : "Action.Single";
					row.status = trAction(live ? "Action.Now" : "Action.Later").toStdString() +
						     " " + trAction(period).toStdString() + " " + row.status;
				} else if (row.approval == Approval::Always && !row.disabled)
					row.status += " " + trAction("Action.Resume").toStdString();
				if (!row.history.empty())
					row.status +=
						" " + trAction("Action.Count").arg(row.history.size()).toStdString();
				rows.push_back(row);
			}
	return rows;
}

void ObsToolHost::retire(RunningAction &r, const std::string &reason)
{
	r.row.active = false;
	r.row.notice.clear();
	r.row.status = trAction("Action.Stopped").toStdString() + " " + reason;
	r.trigger.reset();
	if (r.row.approval == Approval::Once)
		r.binding.clear();
	r.switching = false;
	++action_revision_;
}
void ObsToolHost::stop_action(unsigned long long id)
{
	for (auto &r : actions_)
		if (r.row.active && r.row.id == id) {
			if (stream_ == Stream::Live || r.row.approval == Approval::Once)
				retire(r, {});
			else
				suspend(r, trAction("Action.Disabled").toStdString());
		}
}
void ObsToolHost::stop_actions(const char *reason)
{
	for (auto &r : actions_)
		if (r.row.active)
			retire(r, trAction(reason).toStdString());
}

void ObsToolHost::suspend(RunningAction &r, const std::string &reason)
{
	retire(r, reason);
	if (r.row.approval == Approval::Once)
		return;
	r.pending = false;
	r.row.disabled = true;
	r.row.approval = Approval::Ask;
	if (!save_action(r)) {
		// A locked record can still contain the old permission after restart.
		QFile marker(QString::fromStdString(r.file) + ".revoked");
		r.retry_disable = !marker.open(QIODevice::WriteOnly | QIODevice::NewOnly) && !marker.exists();
		r.row.damaged = !matches(r);
		r.row.status = trAction(r.row.damaged ? "Action.Corrupt" : "Action.Storage").toStdString();
	}
}

void ObsToolHost::next_stream()
{
	std::vector<Action> active;
	for (auto &r : actions_)
		if (r.row.active)
			active.push_back(r.spec);
	for (auto &r : actions_) {
		if (r.row.damaged || r.row.active || r.row.approval == Approval::Once)
			continue;
		r.row.description = description(r.spec).toStdString();
		++action_revision_;
		if (r.row.disabled) {
			if (r.row.status.empty())
				r.row.status = trAction(r.binding.contains("asset") && r.binding.at("asset").is_string()
								? "Action.FileLegacy"
								: "Action.Disabled")
						       .toStdString();
			continue;
		}
		if (!matches(r)) {
			retire(r, trAction("Action.Corrupt").toStdString());
			r.row.damaged = true;
			continue;
		}
		std::string error;
		auto now = binding(r.spec, scenes::State{}, scenes::List(false), error, true);
		if (!same_target(r.binding, now, error)) {
			suspend(r, error);
			continue;
		}
		if (r.row.approval == Approval::Always && !now.value("reusable", true)) {
			suspend(r, trAction("Action.NotReusable").toStdString());
			continue;
		}
		if (!r.pending && r.row.approval != Approval::Always) {
			r.row.status = trAction("Action.Needs").toStdString();
			continue;
		}
		if (conflicts(active, r.spec)) {
			suspend(r, trAction("Action.Conflict").toStdString());
			continue;
		}
		active.push_back(r.spec);
		r.row.active = true;
		r.row.status.clear();
		r.trigger.reset();
	}
}

void ObsToolHost::edit_action(unsigned long long id, ActionEdit edit)
{
	auto i = std::find_if(actions_.begin(), actions_.end(), [id](auto &r) { return r.row.id == id; });
	if (i == actions_.end() || i->row.approval == Approval::Once)
		return;
	auto &r = *i;
	++action_revision_;
	if (edit == ActionEdit::Delete) {
		if (QFile::remove(QString::fromStdString(r.file))) {
			QFile::remove(QString::fromStdString(r.file) + ".revoked");
			actions_.erase(i);
		} else
			retire(r, trAction("Action.Storage").toStdString());
		return;
	}
	if (r.row.damaged)
		return;
	if (edit == ActionEdit::Disable) {
		suspend(r, trAction("Action.Disabled").toStdString());
		return;
	}
	if (edit == ActionEdit::Revoke) {
		if (r.row.approval != Approval::Always)
			return;
		r.row.approval = Approval::Ask;
		r.pending = false;
		if (stream_ != Stream::Live) {
			retire(r, {});
			r.row.status = trAction("Action.Needs").toStdString();
		}
	} else {
		if (r.row.active || edit != ActionEdit::Approve)
			return;
		auto check = prepare_action(r.spec);
		if (!check.ok) {
			r.row.status = check.error;
			return;
		}
		if (auto *key = binding_change(r.binding, check.value.apply_data.at("binding"))) {
			suspend(r, trAction(key).toStdString());
			return;
		}
		// Persist the disabled state before removing the fallback marker. If removal
		// fails, do not grant a permission that would disappear on restart.
		const auto marker = QString::fromStdString(r.file) + ".revoked";
		if (QFile::exists(marker) && (!r.row.disabled || !save_action(r) || QFile::exists(marker))) {
			r.row.status = trAction("Action.Storage").toStdString();
			return;
		}
		auto approved = r;
		approved.row.approval = Approval::Ask;
		approved.row.active = true;
		approved.row.disabled = false;
		approved.row.status.clear();
		approved.trigger.reset();
		approved.pending = stream_ == Stream::Offline;
		if (!approved.pending)
			approved.trigger.observe(program(scenes::State{}) == approved.spec.scene,
						 std::chrono::steady_clock::now(), approved.spec.seconds);
		if (save_action(approved))
			r = std::move(approved);
		else
			retire(r, trAction("Action.Storage").toStdString());
		return;
	}
	if (!save_action(r))
		retire(r, trAction("Action.Storage").toStdString());
}

void ObsToolHost::action_event(obs_frontend_event event)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		restore_actions();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTING:
		if (stream_ == Stream::Stopped && !obs_frontend_streaming_active()) {
			stream_ = Stream::Offline;
			next_stream();
		}
		if (stream_ == Stream::Offline) {
			stream_ = Stream::Starting;
			++stream_epoch_;
		}
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		if (stream_ == Stream::Starting || stream_ == Stream::Offline) {
			stream_ = Stream::Started;
			++stream_epoch_;
			tick_actions();
		}
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		for (auto &r : actions_)
			if (r.retry_disable && r.row.disabled)
				suspend(r, trAction("Action.Disabled").toStdString());
		[[fallthrough]];
	case OBS_FRONTEND_EVENT_STREAMING_STOPPING:
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		if (stream_ == Stream::Live || stream_ == Stream::Started || event == OBS_FRONTEND_EVENT_EXIT)
			stop_actions("Action.End");
		stream_ = event == OBS_FRONTEND_EVENT_STREAMING_STOPPED ? Stream::Stopped : Stream::Stopping;
		++stream_epoch_;
		break;
	case OBS_FRONTEND_EVENT_SCENE_CHANGED:
	case OBS_FRONTEND_EVENT_TRANSITION_STOPPED:
		tick_actions();
		break;
	default:
		break;
	}
}

void ObsToolHost::tick_actions()
{
	if (ticking_)
		return;
	QScopedValueRollback guard(ticking_, true);
	if (stream_ == Stream::Stopped && !obs_frontend_streaming_active()) {
		stream_ = Stream::Offline;
		next_stream();
	}
	if (stream_ != Stream::Started && stream_ != Stream::Live)
		return;
	if (!obs_frontend_streaming_active()) {
		if (stream_ == Stream::Live) {
			stop_actions("Action.End");
			stream_ = Stream::Stopping;
			++stream_epoch_;
		}
		return;
	}
	if (stream_ == Stream::Started) {
		stream_ = Stream::Live;
		for (auto &r : actions_)
			if (r.row.active) {
				std::string error;
				if (!matches(r) ||
				    !same_target(r.binding,
						 binding(r.spec, scenes::State{}, scenes::List(false), error, true),
						 error)) {
					suspend(r, error);
					continue;
				}
				if (r.pending) {
					r.pending = false;
					if (!save_action(r)) {
						suspend(r, trAction("Action.Storage").toStdString());
						continue;
					}
				}
				r.row.status.clear();
				++action_revision_;
			}
	}
	if (std::none_of(actions_.begin(), actions_.end(), [](auto &r) { return r.row.active; }))
		return;
	scenes::State state;
	auto current = program(state);
	if (current.empty()) {
		if (!state.busy())
			stop_actions("Action.Unknown");
		return;
	}
	scenes::List list(false);
	auto now = std::chrono::steady_clock::now();
	// Observe departures before an immediate switch can change Program again.
	enum class Phase { Other, Departures, Entries };
	for (auto phase : {Phase::Other, Phase::Departures, Phase::Entries})
		for (auto &r : actions_) {
			auto &a = r.spec;
			const bool switching = a.operation == "switch";
			const auto step = !switching           ? Phase::Other
					  : current == a.scene ? Phase::Entries
							       : Phase::Departures;
			if (!r.row.active || phase != step)
				continue;
			std::string error;
			if (!same_target(r.binding, binding(a, state, list, error), error)) {
				suspend(r, error);
				continue;
			}
			auto done = [&]() {
				auto time = QTime::currentTime().toString("HH:mm:ss");
				r.row.history.push_back(time.toStdString());
				if (a.operation == "notify")
					r.row.notice = (time + " " +
							trAction("Action.Alert")
								.arg(QString::fromStdString(a.scene),
								     QString::number(a.seconds)))
							       .toStdString();
				r.row.status = trAction(a.operation == "notify" ? "Action.Notified" : "Action.Done")
						       .toStdString();
				++action_revision_;
			};
			if (r.switching) {
				r.switching = false;
				if (current != a.target) {
					retire(r, trAction("Action.Interrupted").toStdString());
					continue;
				}
				done();
			}
			auto waiting = r.trigger.waiting();
			if (!r.trigger.observe(current == a.scene, now, a.seconds)) {
				if (waiting != r.trigger.waiting()) {
					r.row.notice.clear();
					r.row.status =
						trAction(waiting ? "Action.Cancelled" : "Action.Wait").toStdString();
					++action_revision_;
				}
				continue;
			}
			if (stream_ != Stream::Live || !obs_frontend_streaming_active() ||
			    program(scenes::State{}) != current)
				return;
			FileGuard hold;
			if (!matches(r) ||
			    !same_target(r.binding,
					 binding(a, scenes::State{}, scenes::List(false), error, true, &hold), error)) {
				suspend(r, error);
				continue;
			}
			if (switching) {
				r.switching = true;
				obs_frontend_set_current_scene(list.find(a.target));
				return;
			}
			if (a.operation == "mute") {
				OBSSourceAutoRelease audio = obs_get_source_by_name(a.target.c_str());
				if (scenes::uuid(audio) != r.binding.at("mute").at(0).get<std::string>()) {
					retire(r, trAction("Action.Changed").toStdString());
					continue;
				}
				if (!obs_source_muted(audio))
					obs_source_set_muted(audio, true);
				if (!r.row.active)
					continue;
				if (!obs_source_muted(audio)) {
					retire(r, trAction("Action.Unknown").toStdString());
					continue;
				}
			}
			done();
		}
}
} // namespace aia
