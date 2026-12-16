/*
 * Replay Save & Stop
 *
 * - Changes the "Stop Replay Buffer" button in the Controls dock so that it
 *   saves the replay buffer to disk first and only then stops it.
 *   OBS's default stop discards whatever is in the buffer.
 * - Shows an on-screen notification whenever a replay is saved; clicking it
 *   opens the folder with the file selected.
 * - Adds "save last N" hotkeys that save the replay and cut it down to the
 *   last N seconds.
 * - Adds a replay panel (overlay) opened with a hotkey, where the length to
 *   save can be picked with a slider.
 */

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <plugin-support.h>
#include <util/dstr.h>
#include <util/platform.h>

#include "replay-trim.hpp"
#include "overlay.hpp"
#include "settings.hpp"
#include "toast.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QThreadPool>
#include <QTimer>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Makes the Stop Replay Buffer button save the replay before stopping.";
}

#define BUTTON_NAME "replayBufferButton"
#define HOTKEY_NAME "ReplaySaveStop.SaveAndStop"
/* Upper bound on how long writing the replay may take before we give up
 * waiting. On timeout the buffer is left running, never discarded. */
#define SAVE_TIMEOUT_MS (10 * 60 * 1000)

static QPointer<QPushButton> button;
static QTimer *save_timer = nullptr;
static bool saving = false;
static obs_hotkey_id hotkey_id = OBS_INVALID_HOTKEY_ID;
static obs_hotkey_id preset_hotkeys[kPresetCount] = {OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID,
						     OBS_INVALID_HOTKEY_ID};
/* Seconds to keep from the next saved replay; 0 keeps the whole buffer. */
static int pending_trim = 0;
/* One worker so saves are post-processed in order. */
static QThreadPool *workers = nullptr;

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

static void set_active_text()
{
	if (button)
		button->setText(QString::fromUtf8(obs_module_text("SaveAndStop")));
}

static void finish_saving()
{
	saving = false;
	if (save_timer)
		save_timer->stop();
}

static void save_and_stop()
{
	if (saving || !obs_frontend_replay_buffer_active())
		return;

	saving = true;
	if (button)
		button->setText(QString::fromUtf8(obs_module_text("Saving")));
	if (save_timer)
		save_timer->start(SAVE_TIMEOUT_MS);

	obs_log(LOG_INFO, "Saving replay buffer before stopping");
	obs_frontend_replay_buffer_save();
	/* Stopping happens in on_frontend_event once the file is written. */
}

static void on_save_timeout()
{
	if (!saving)
		return;

	obs_log(LOG_WARNING, "Replay was not saved in time; "
			     "the replay buffer keeps running");
	finish_saving();
	if (obs_frontend_replay_buffer_active())
		set_active_text();
}

/* Intercepts clicks on the replay buffer button while the buffer is running.
 * While it is stopped, clicks pass through and OBS starts it as usual. */
class ButtonFilter : public QObject {
public:
	using QObject::QObject;

protected:
	bool eventFilter(QObject *obj, QEvent *event) override
	{
		auto *btn = qobject_cast<QPushButton *>(obj);
		if (!btn || !(saving || obs_frontend_replay_buffer_active()))
			return false;

		switch (event->type()) {
		case QEvent::MouseButtonPress:
		case QEvent::MouseButtonDblClick:
			return static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton;

		case QEvent::MouseButtonRelease: {
			auto *me = static_cast<QMouseEvent *>(event);
			if (me->button() != Qt::LeftButton)
				return false;
			btn->setDown(false);
			if (btn->rect().contains(me->position().toPoint()))
				save_and_stop();
			return true;
		}

		case QEvent::KeyPress:
		case QEvent::KeyRelease: {
			auto *ke = static_cast<QKeyEvent *>(event);
			int key = ke->key();
			if (key != Qt::Key_Space && key != Qt::Key_Return && key != Qt::Key_Enter &&
			    key != Qt::Key_Select)
				return false;
			if (event->type() == QEvent::KeyRelease && !ke->isAutoRepeat())
				save_and_stop();
			return true;
		}

		default:
			return false;
		}
	}
};

static void hook_button()
{
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	if (!main)
		return;

	button = main->findChild<QPushButton *>(BUTTON_NAME);
	if (!button) {
		obs_log(LOG_WARNING,
			"Could not find the replay buffer button; "
			"use the \"%s\" hotkey instead",
			obs_module_text("SaveAndStop"));
		return;
	}

	button->installEventFilter(new ButtonFilter(button));
	save_timer = new QTimer(button);
	save_timer->setSingleShot(true);
	QObject::connect(save_timer, &QTimer::timeout, on_save_timeout);

	if (obs_frontend_replay_buffer_active())
		set_active_text();

	obs_log(LOG_INFO, "Replay buffer button now saves before stopping");
}

/* ------------------------------------------------------------------------ */
/* Post-processing of saved replays (runs on the worker thread)              */

struct SaveResult {
	QString file;
	double duration = -1.0;
	int trimmedTo = 0;
	QString error;
};

static QString clock_text(double seconds)
{
	int total = (int)(seconds + 0.5);
	int h = total / 3600, m = (total % 3600) / 60, s = total % 60;
	if (h)
		return QString::asprintf("%d:%02d:%02d", h, m, s);
	return QString::asprintf("%d:%02d", m, s);
}

static SaveResult process_replay(const QString &path, int trim_seconds, bool keep_original)
{
	SaveResult result;
	result.file = path;
	const std::string in = path.toStdString();
	result.duration = replay_probe_duration(in);

	if (trim_seconds <= 0 || (result.duration > 0 && result.duration <= trim_seconds + 1))
		return result; /* nothing to cut */

	QFileInfo info(path);
	const QString trimmed = info.dir().filePath(
		QStringLiteral("%1_last%2s.%3").arg(info.completeBaseName()).arg(trim_seconds).arg(info.suffix()));
	const std::string out = trimmed.toStdString();

	std::string error;
	if (!replay_trim_tail(in, out, trim_seconds, error)) {
		obs_log(LOG_WARNING, "Trimming '%s' failed: %s", in.c_str(), error.c_str());
		result.error = QString::fromStdString(error);
		return result;
	}

	result.trimmedTo = trim_seconds;
	result.file = trimmed;
	result.duration = replay_probe_duration(out);

	/* Replace the full-length file with the trimmed one. If the original
	 * is still in use (e.g. OBS is remuxing it), keep both. */
	if (!keep_original && os_unlink(in.c_str()) == 0 && os_rename(out.c_str(), in.c_str()) == 0)
		result.file = path;

	obs_log(LOG_INFO, "Saved last %d seconds of the replay to '%s'", trim_seconds,
		result.file.toStdString().c_str());
	return result;
}

static void show_result(const SaveResult &r)
{
	const QString name = QFileInfo(r.file).fileName();
	const QString length = r.duration > 0 ? clock_text(r.duration) : QStringLiteral("?");

	if (!r.error.isEmpty()) {
		toast_show(T("Toast.TrimFailed"), T("Toast.TrimFailed.Detail").arg(name), r.file, true);
		return;
	}

	QString title = r.trimmedTo > 0 ? T("Toast.SavedLast").arg(format_length(r.trimmedTo)) : T("Toast.Saved");
	toast_show(title, QStringLiteral("%1\n%2 · %3").arg(name, T("Toast.Length"), length), r.file);
}

static void on_replay_saved()
{
	const int trim = pending_trim;
	pending_trim = 0;

	char *raw = obs_frontend_get_last_replay();
	const QString path = QString::fromUtf8(raw ? raw : "");
	bfree(raw);
	if (path.isEmpty())
		return;

	const bool keep = settings().keepOriginal;
	workers->start([path, trim, keep]() {
		SaveResult r = process_replay(path, trim, keep);
		QMetaObject::invokeMethod(
			QCoreApplication::instance(), [r]() { show_result(r); }, Qt::QueuedConnection);
	});
}

/* ------------------------------------------------------------------------ */
/* "Save last N" hotkeys                                                     */

/* Saves the last `seconds` of the buffer (0 = all of it). */
static void save_length(int seconds)
{
	if (!obs_frontend_replay_buffer_active()) {
		toast_show(T("Toast.NotRunning"), T("Toast.NotRunning.Detail"), QString(), true);
		return;
	}
	pending_trim = seconds;
	obs_frontend_replay_buffer_save();
}

static void save_preset(int index)
{
	const int seconds = settings().presetSeconds[index];
	if (seconds > 0)
		save_length(seconds);
}

/* ------------------------------------------------------------------------ */
/* Replay panel (overlay)                                                    */

#define OVERLAY_HOTKEY_NAME "ReplaySaveStop.Overlay"
static obs_hotkey_id overlay_hotkey = OBS_INVALID_HOTKEY_ID;
static uint64_t buffer_started_ns = 0;

static int buffer_max_seconds()
{
	if (!obs_frontend_replay_buffer_active())
		return 0;
	obs_output_t *output = obs_frontend_get_replay_buffer_output();
	if (!output)
		return 0;
	obs_data_t *s = obs_output_get_settings(output);
	int max = (int)obs_data_get_int(s, "max_time_sec");
	obs_data_release(s);
	obs_output_release(output);
	return max;
}

static int buffer_seconds()
{
	const int max = buffer_max_seconds();
	if (max <= 0 || !buffer_started_ns)
		return 0;
	const int elapsed = (int)((os_gettime_ns() - buffer_started_ns) / 1000000000ULL);
	return elapsed < max ? elapsed : max;
}

static const OverlayActions overlay_actions = {
	buffer_seconds,
	buffer_max_seconds,
	save_length,
	save_and_stop,
	[]() {
		if (!obs_frontend_replay_buffer_active())
			obs_frontend_replay_buffer_start();
	},
};

static void toggle_overlay()
{
	overlay_toggle(overlay_actions);
}

static void on_overlay_hotkey(void *, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (pressed)
		QMetaObject::invokeMethod(QCoreApplication::instance(), toggle_overlay, Qt::QueuedConnection);
}

/* Human-readable binding of the overlay hotkey, e.g. "Alt+Shift+Z". */
static QString overlay_hotkey_text()
{
	struct Ctx {
		QString text;
	} ctx;
	obs_enum_hotkey_bindings(
		[](void *data, size_t, obs_hotkey_binding_t *binding) {
			auto *c = static_cast<Ctx *>(data);
			if (obs_hotkey_binding_get_hotkey_id(binding) != overlay_hotkey || !c->text.isEmpty())
				return true;
			obs_key_combination_t combo = obs_hotkey_binding_get_key_combination(binding);
			struct dstr str = {};
			obs_key_combination_to_str(combo, &str);
			c->text = QString::fromUtf8(str.array ? str.array : "");
			dstr_free(&str);
			return true;
		},
		&ctx);
	return ctx.text;
}

static void show_start_toast()
{
	const QString key = overlay_hotkey_text();
	toast_show(T("Toast.Started"), key.isEmpty() ? T("Toast.Started.NoKey") : T("Toast.Started.Detail").arg(key),
		   QString());
}

static void on_preset_hotkey(void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (!pressed)
		return;
	const int index = (int)(intptr_t)data;
	QMetaObject::invokeMethod(
		QCoreApplication::instance(), [index]() { save_preset(index); }, Qt::QueuedConnection);
}

static QByteArray preset_description(int index)
{
	const int seconds = settings().presetSeconds[index];
	if (seconds <= 0)
		return T("Hotkey.PresetOff").arg(index + 1).toUtf8();
	return T("Hotkey.Preset").arg(format_length(seconds)).toUtf8();
}

static void update_preset_descriptions()
{
	for (int i = 0; i < kPresetCount; i++)
		obs_hotkey_set_description(preset_hotkeys[i], preset_description(i).constData());
}

static void open_settings(void *)
{
	settings_show_dialog(update_preset_descriptions);
}

/* ------------------------------------------------------------------------ */

static void on_frontend_event(enum obs_frontend_event event, void *)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		hook_button();
		break;

	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED:
		buffer_started_ns = os_gettime_ns();
		set_active_text();
		show_start_toast();
		overlay_refresh();
		break;

	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_SAVED:
		on_replay_saved();
		if (saving) {
			finish_saving();
			obs_frontend_replay_buffer_stop();
		}
		break;

	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
		finish_saving();
		pending_trim = 0;
		buffer_started_ns = 0;
		overlay_refresh();
		break;

	case OBS_FRONTEND_EVENT_EXIT:
		finish_saving();
		save_timer = nullptr; /* owned by the button */
		toast_close();
		overlay_close();
		break;

	default:
		break;
	}
}

static void on_hotkey(void *, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (!pressed)
		return;
	/* Hotkeys fire on the hotkey thread; UI work belongs on the Qt thread. */
	QMetaObject::invokeMethod(QCoreApplication::instance(), save_and_stop, Qt::QueuedConnection);
}

static QByteArray preset_hotkey_name(int index)
{
	return QStringLiteral("ReplaySaveStop.SavePreset%1").arg(index + 1).toUtf8();
}

static void on_save(obs_data_t *data, bool saving_data, void *)
{
	auto io = [&](obs_hotkey_id id, const char *name) {
		if (saving_data) {
			obs_data_array_t *keys = obs_hotkey_save(id);
			obs_data_set_array(data, name, keys);
			obs_data_array_release(keys);
		} else {
			obs_data_array_t *keys = obs_data_get_array(data, name);
			obs_hotkey_load(id, keys);
			obs_data_array_release(keys);
		}
	};
	io(hotkey_id, HOTKEY_NAME);

	/* The panel hotkey defaults to Alt+Shift+Z until the user changes it. */
	if (!saving_data && !obs_data_has_user_value(data, OVERLAY_HOTKEY_NAME)) {
		obs_data_array_t *keys = obs_data_array_create();
		obs_data_t *combo = obs_data_create();
		obs_data_set_bool(combo, "alt", true);
		obs_data_set_bool(combo, "shift", true);
		obs_data_set_string(combo, "key", "OBS_KEY_Z");
		obs_data_array_push_back(keys, combo);
		obs_hotkey_load(overlay_hotkey, keys);
		obs_data_release(combo);
		obs_data_array_release(keys);
	} else {
		io(overlay_hotkey, OVERLAY_HOTKEY_NAME);
	}
	for (int i = 0; i < kPresetCount; i++)
		io(preset_hotkeys[i], preset_hotkey_name(i).constData());
}

bool obs_module_load(void)
{
	obs_log(LOG_INFO, "plugin loaded (version %s)", PLUGIN_VERSION);
	if (!replay_ffmpeg_available())
		obs_log(LOG_WARNING, "FFmpeg libraries not found; \"save last N\" will save the whole buffer");
	settings_load();

	workers = new QThreadPool();
	workers->setMaxThreadCount(1);

	hotkey_id = obs_hotkey_register_frontend(HOTKEY_NAME, obs_module_text("SaveAndStop"), on_hotkey, nullptr);
	for (int i = 0; i < kPresetCount; i++)
		preset_hotkeys[i] = obs_hotkey_register_frontend(preset_hotkey_name(i).constData(),
								 preset_description(i).constData(), on_preset_hotkey,
								 (void *)(intptr_t)i);

	overlay_hotkey = obs_hotkey_register_frontend(OVERLAY_HOTKEY_NAME, obs_module_text("Hotkey.Overlay"),
						      on_overlay_hotkey, nullptr);

	obs_frontend_add_tools_menu_item(
		obs_module_text("Overlay.MenuItem"), [](void *) { toggle_overlay(); }, nullptr);
	obs_frontend_add_tools_menu_item(obs_module_text("Settings.MenuItem"), open_settings, nullptr);
	obs_frontend_add_save_callback(on_save, nullptr);
	obs_frontend_add_event_callback(on_frontend_event, nullptr);
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(on_frontend_event, nullptr);
	obs_frontend_remove_save_callback(on_save, nullptr);
	if (hotkey_id != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(hotkey_id);
	if (overlay_hotkey != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(overlay_hotkey);
	for (obs_hotkey_id id : preset_hotkeys)
		if (id != OBS_INVALID_HOTKEY_ID)
			obs_hotkey_unregister(id);

	if (workers) {
		workers->waitForDone();
		delete workers;
		workers = nullptr;
	}
}
