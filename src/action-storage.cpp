#include "obs-tool-host.h"
#include "core/user-data.h"
#include <obs-module.h>
#include <QFile>
#include <QDir>
#include <QSaveFile>
#include <QUuid>
#include <QString>

namespace aia {
namespace {
using nlohmann::json;
QString directory()
{
	char *raw = obs_module_config_path("actions");
	auto path = QString::fromUtf8(raw);
	bfree(raw);
	return path;
}
std::string readRecord(const std::string &path)
{
	QFile file(QString::fromStdString(path));
	if (!file.open(QIODevice::ReadOnly))
		return {};
	auto data = file.readAll();
	return file.error() == QFileDevice::NoError ? data.toStdString() : std::string{};
}
} // namespace

bool ObsToolHost::matches(const RunningAction &r) const
{
	return r.row.approval == Approval::Once || (!r.cipher.empty() && readRecord(r.file) == r.cipher);
}

bool ObsToolHost::save_action(RunningAction &r)
{
	if (r.row.approval == Approval::Once)
		return true;
	auto dir = directory();
	if (dir.isEmpty() || !QDir().mkpath(dir))
		return false;
	if (r.file.empty())
		r.file = QDir(dir).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + ".bin").toStdString();
	else if (!matches(r))
		return false;
	auto path = QString::fromStdString(r.file);
	json j = {{"version", 1},
		  {"id", QFileInfo(path).fileName().toStdString()},
		  {"args", r.args},
		  {"binding", r.binding},
		  {"always", r.row.approval == Approval::Always},
		  {"pending", r.pending},
		  {"disabled", r.row.disabled}};
	std::vector<unsigned char> data;
	if (!protect_user_data(j.dump(), data))
		return false;
	QSaveFile file(path);
	auto n = static_cast<qint64>(data.size());
	if (!file.open(QIODevice::WriteOnly) || file.write(reinterpret_cast<const char *>(data.data()), n) != n ||
	    !file.commit())
		return false;
	r.cipher.assign(data.begin(), data.end());
	r.retry_disable = false;
	QFile::remove(path + ".revoked");
	return true;
}

void ObsToolHost::restore_actions()
{
	if (loaded_)
		return;
	loaded_ = true;
	auto dir = directory();
	if (dir.isEmpty())
		return;
	for (auto &entry : QDir(dir).entryInfoList({"*.bin"}, QDir::Files | QDir::NoSymLinks)) {
		RunningAction r{};
		r.row.id = next_action_++;
		r.row.approval = Approval::Ask;
		r.row.damaged = true;
		r.row.description = obs_module_text("Action.Corrupt");
		r.file = entry.absoluteFilePath().toStdString();
		r.cipher = readRecord(r.file);
		std::string plain;
		if (unprotect_user_data({r.cipher.begin(), r.cipher.end()}, plain)) {
			auto j = json::parse(plain, nullptr, false);
			if (j.is_object() && j.size() == 7 && j["version"] == 1 &&
			    j["id"] == entry.fileName().toStdString() && j["args"].is_object() &&
			    j["binding"].is_object() && j["always"].is_boolean() && j["pending"].is_boolean() &&
			    j["disabled"].is_boolean()) {
				auto a = parse_action(j["args"].dump());
				if (a.ok) {
					r.row.damaged = false;
					r.spec = a.value;
					r.args = j["args"];
					r.binding = j["binding"];
					r.row.disabled = j["disabled"].get<bool>();
					r.row.approval = j["always"].get<bool>() ? Approval::Always : Approval::Ask;
					r.pending = j["pending"].get<bool>();
					if (QFile::exists(entry.absoluteFilePath() + ".revoked")) {
						r.pending = false;
						r.row.approval = Approval::Ask;
						r.row.disabled = true;
					}
				}
			}
		}
		actions_.push_back(std::move(r));
		++action_revision_;
	}
	next_stream();
}
} // namespace aia
