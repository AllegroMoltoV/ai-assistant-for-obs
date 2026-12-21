#include <obs-module.h>
#include <obs-frontend-api.h>
#include <obs.hpp>
#include <QApplication>
#include <QCheckBox>
#include <QFileDialog>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextEdit>
#include <QTimer>
#include <cmath>
#include <vector>
#include <utility>

OBS_DECLARE_MODULE()

namespace {
const char *bg = "simple_gradient_stripes_source", *viz = "audio_ambigeometry_source";
QString root, mode;
QWidget *dock;
QPlainTextEdit *input;
QJsonObject result;
bool rejected = false;
int ticks = 0;

// 440 Hz・振幅 0.5・2 秒のステレオの正弦波を、16 ビットの WAV に書く
bool write_tone(const QString &path)
{
	constexpr uint32_t rate = 48000;
	constexpr uint32_t frames = rate * 2;
	std::vector<int16_t> samples(static_cast<size_t>(frames) * 2);
	for (uint32_t i = 0; i < frames; ++i) {
		const double v = 0.5 * std::sin(2.0 * 3.14159265358979323846 * 440.0 * i / rate);
		const auto s = static_cast<int16_t>(std::lround(v * 32767.0));
		samples[static_cast<size_t>(i) * 2] = s;
		samples[static_cast<size_t>(i) * 2 + 1] = s;
	}
	const uint32_t data_size = static_cast<uint32_t>(samples.size() * sizeof(int16_t));
	QByteArray header;
	const auto put32 = [&header](uint32_t v) {
		for (int i = 0; i < 4; ++i)
			header.append(static_cast<char>((v >> (8 * i)) & 0xFF));
	};
	const auto put16 = [&header](uint16_t v) {
		header.append(static_cast<char>(v & 0xFF));
		header.append(static_cast<char>(v >> 8));
	};
	header.append("RIFF");
	put32(36 + data_size);
	header.append("WAVEfmt ");
	put32(16);
	put16(1);
	put16(2);
	put32(rate);
	put32(rate * 4);
	put16(4);
	put16(16);
	header.append("data");
	put32(data_size);
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly))
		return false;
	file.write(header);
	file.write(reinterpret_cast<const char *>(samples.data()), data_size);
	return file.flush();
}

int pixels(obs_source_t *source)
{
	int lit = 0;
	auto w = obs_source_get_width(source), h = obs_source_get_height(source);
	if (!w || !h)
		return -1;
	obs_enter_graphics();
	auto *target = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	auto *stage = gs_stagesurface_create(w, h, GS_RGBA);
	if (target && stage && gs_texrender_begin(target, w, h)) {
		vec4 clear{};
		gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
		gs_ortho(0, float(w), 0, float(h), -100, 100);
		obs_source_video_render(source);
		gs_texrender_end(target);
		gs_stage_texture(stage, gs_texrender_get_texture(target));
		uint8_t *data = nullptr;
		uint32_t stride = 0;
		if (gs_stagesurface_map(stage, &data, &stride)) {
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
					if (data[y * stride + x * 4 + 3] > 16)
						++lit;
			gs_stagesurface_unmap(stage);
		} else
			lit = -1;
	} else
		lit = -1;
	gs_stagesurface_destroy(stage);
	gs_texrender_destroy(target);
	obs_leave_graphics();
	return lit;
}
QJsonObject sample()
{
	QJsonObject state;
	OBSSourceAutoRelease scene = obs_frontend_get_current_scene();
	if (!scene || QString::fromUtf8(obs_source_get_name(scene)) != "Stage")
		return {{"unexpected", true}};
	obs_scene_enum_items(
		obs_scene_from_source(scene),
		[](obs_scene_t *, obs_sceneitem_t *item, void *data) {
			auto &v = *static_cast<QJsonObject *>(data);
			auto *s = obs_sceneitem_get_source(item);
			auto id = QString::fromUtf8(obs_source_get_unversioned_id(s));
			obs_transform_info t{};
			obs_sceneitem_get_info2(item, &t);
			OBSDataAutoRelease a = obs_source_get_settings(s);
			v[id] = QJsonObject{{"width", t.scale.x * float(obs_source_get_width(s))},
					    {"height", t.scale.y * float(obs_source_get_height(s))},
					    {"layer", obs_sceneitem_get_order_position(item)},
					    {"x", t.pos.x},
					    {"y", t.pos.y},
					    {"visible", obs_sceneitem_visible(item)}};
			if (id == viz) {
				v["pixels"] = pixels(s);
				v["shapes"] = int(obs_data_get_int(a, "shape_count"));
			}
			if (id == bg)
				v["speed"] = obs_data_get_double(a, "speed");
			if (id == "ffmpeg_source") {
				v["playing"] = obs_source_media_get_state(s) == OBS_MEDIA_STATE_PLAYING;
				v["logging"] = obs_data_get_bool(a, "log_changes");
			}
			v["count"] = v["count"].toInt() + 1;
			return true;
		},
		&state);
	return state;
}
void finish(QString status)
{
	result["status"] = status;
	QFile f(root + "/result.json");
	if (f.open(QIODevice::WriteOnly))
		f.write(QJsonDocument(result).toJson());
	QTimer::singleShot(150, [] { static_cast<QMainWindow *>(obs_frontend_get_main_window())->close(); });
}
QPushButton *button(QWidget *w, QString name)
{
	for (auto *b : w->findChildren<QPushButton *>())
		if (b->text() == name && b->isEnabled() && b->isVisible())
			return b;
	return nullptr;
}
bool select_file(int index, QString path)
{
	auto *b = button(dock, "+");
	if (!b || !b->menu() || b->menu()->actions().size() <= index)
		return false;
	result["dialog"] = false;
	auto before = input->toPlainText();
	QTimer::singleShot(180, dock, [path] {
		auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
		if (!dialog)
			return;
		result["dialog"] = true;
		if (path.isEmpty())
			dialog->reject();
		else {
			dialog->selectFile(path);
			QMetaObject::invokeMethod(dialog, "accept");
		}
	});
	b->menu()->actions()[index]->trigger();
	if (!result["dialog"].toBool())
		return false;
	return path.isEmpty() ? input->toPlainText() == before : input->toPlainText() != before;
}
QString label(const char *id)
{
	return QString::fromUtf8(obs_source_get_display_name(id));
}
void poll();
void request()
{
	input->clear();
	if (!select_file(1, root + "/canary21.png") || !select_file(2, root + "/canary21.wav"))
		return finish("selection");
	QString msg =
		"今のシーンに音楽動画用のソースを4つだけ追加して。背景全面は「" + label(bg) +
		"」で青とピンクの動く縞模様、速さ137。選んだWAVを鳴らし、「" + label(viz) +
		"」の音源に指定、音に反応する図形を8個重ねて。手前の中央に選んだPNGを幅100高さ60で表示して。必要な設定を調べ、1回の承認でまとめて追加できる提案にして。";
	input->appendPlainText(msg);
	auto *send = button(dock, "送信");
	if (!send || input->toPlainText().contains("canary21"))
		return finish("input");
	send->click();
	QTimer::singleShot(300, poll);
}
bool valid(QWidget *w)
{
	QStringList expected;
	for (auto *id : {bg, viz, "image_source", "ffmpeg_source"})
		expected << "(" + label(id) + ")を追加";
	bool linked = false;
	auto rows = w->findChildren<QTextEdit *>();
	if (rows.size() != 6 || rows.last()->toPlainText() != "承認を待っています")
		return false;
	rows.removeFirst();
	rows.removeLast();
	for (auto *t : rows) {
		auto line = t->toPlainText();
		if (!line.startsWith("追加: シーン「Stage」にソース「"))
			continue;
		auto found = false;
		for (const auto &type : std::as_const(expected))
			if (line.section('\n', 0, 0).contains(type)) {
				expected.removeOne(type);
				found = true;
				break;
			}
		if (!found)
			return false;
		linked |= line.contains("」を解析");
	}
	return expected.isEmpty() && linked;
}
void poll()
{
	if (++ticks > 480 || obs_frontend_streaming_active() || obs_frontend_recording_active())
		return finish("timeout or output");

	auto *w = dock->findChild<QWidget *>("aiaBatchPending");
	if (w && w->isVisible()) {
		if (auto *allow = button(w, "設定を調べる")) {
			for (auto *box : w->findChildren<QCheckBox *>()) {
				auto n = box->accessibleName();
				if (n != "種類「" + label(bg) + " — " + bg + "」" &&
				    n != "種類「" + label(viz) + " — " + viz + "」")
					return finish("unexpected inspection");
			}
			allow->click();
		} else if (auto *apply = button(w, "承認して適用")) {
			dock->grab().save(root + "/proposal.png");
			if (!sample().isEmpty() || !valid(w))
				return finish("unexpected proposal");
			if (!rejected) {
				auto *reject = button(w, "拒否");
				if (!reject)
					return finish("missing reject");
				reject->click();
				rejected = true;
			} else {
				apply->click();
				QTimer::singleShot(700, [] { result["start"] = sample(); });
				QTimer::singleShot(5200, [] {
					result["end"] = sample();
					finish("sampled");
				});
				return;
			}
		}
	} else if (rejected && !result.contains("rejected") && button(dock, "新しい会話") && input->isEnabled()) {
		if (!sample().isEmpty())
			return finish("rejection changed scene");
		result["rejected"] = true;
		button(dock, "新しい会話")->click();
		QTimer::singleShot(300, request);
		return;
	}
	QTimer::singleShot(300, poll);
}

struct HideDialogs : QObject {
	bool eventFilter(QObject *obj, QEvent *e) override
	{
		if (e->type() == QEvent::Polish)
			if (auto *dialog = qobject_cast<QDialog *>(obj))
				dialog->setAttribute(Qt::WA_DontShowOnScreen);
		return false;
	}
};
void begin()
{
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	dock = main->findChild<QWidget *>("ai-assistant-for-obs-dock");
	if (!dock)
		return finish("dock");
	static HideDialogs filter;
	qApp->installEventFilter(&filter);
	dock->show();
	auto *help = button(dock, "?");
	if (!help)
		return finish("help");
	help->click();
	for (auto *w : QApplication::topLevelWidgets())
		if (qobject_cast<QDialog *>(w))
			if (auto *box = w->findChild<QWidget *>("aiaHelp")) {
				if (auto *l = box->findChild<QLabel *>())
					result["help"] = l->text();
				w->close();
				break;
			}
	if (!result.contains("help"))
		return finish("help body");
	if (mode == "restore") {
		int active = 0, changed = 0;
		for (auto *b : dock->findChildren<QPushButton *>())
			if (b->isVisible() && b->text() == "アクションを停止")
				++active;
		for (auto *t : dock->findChildren<QTextEdit *>())
			if (t->isVisible() && t->toPlainText().contains("音声素材が変わりました"))
				++changed;
		result["active"] = active;
		result["changed"] = changed;
		return finish("restore");
	}
	if (mode != "journey") {
		result["scene"] = sample();
		return finish("help");
	}
	if (!sample().isEmpty() || obs_frontend_streaming_active() || obs_frontend_recording_active())
		return finish("initial state");
	input = dock->findChild<QPlainTextEdit *>();
	QImage image(100, 60, QImage::Format_RGBA8888);
	image.fill(Qt::red);
	if (!input || !image.save(root + "/canary21.png") || !write_tone(root + "/canary21.wav"))
		return finish("fixtures");
	if (!select_file(1, {}) || !input->toPlainText().isEmpty() || !sample().isEmpty())
		return finish("cancel");
	result["cancel"] = true;
	request();
}
void event(obs_frontend_event e, void *)
{
	if (e == OBS_FRONTEND_EVENT_FINISHED_LOADING)
		QTimer::singleShot(1300, begin);
}
} // namespace
bool obs_module_load()
{
	root = qEnvironmentVariable("AIA_E2E_ROOT");
	mode = qEnvironmentVariable("AIA_E2E_MODE");
	if (root.isEmpty() || !QCoreApplication::arguments().contains("--portable") ||
	    QDir(root + "/bin/64bit").canonicalPath() != QCoreApplication::applicationDirPath() ||
	    !QFile::exists(root + "/portable_mode.txt"))
		return false;
	QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
	obs_frontend_add_event_callback(event, nullptr);
	return true;
}
void obs_module_unload()
{
	obs_frontend_remove_event_callback(event, nullptr);
}
