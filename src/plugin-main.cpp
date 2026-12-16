/*
 * Replay Save & Stop
 *
 * Changes the "Stop Replay Buffer" button in the Controls dock so that it
 * saves the replay buffer to disk first and only then stops it.
 * OBS's default stop discards whatever is in the buffer.
 */

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <plugin-support.h>

#include <QEvent>
#include <QKeyEvent>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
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

static void on_frontend_event(enum obs_frontend_event event, void *)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		hook_button();
		break;

	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED:
		set_active_text();
		break;

	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_SAVED:
		if (saving) {
			finish_saving();
			obs_frontend_replay_buffer_stop();
		}
		break;

	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
		finish_saving();
		break;

	case OBS_FRONTEND_EVENT_EXIT:
		finish_saving();
		save_timer = nullptr; /* owned by the button */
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
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	if (main)
		QMetaObject::invokeMethod(main, save_and_stop, Qt::QueuedConnection);
}

static void on_save(obs_data_t *data, bool saving_data, void *)
{
	if (saving_data) {
		obs_data_array_t *keys = obs_hotkey_save(hotkey_id);
		obs_data_set_array(data, HOTKEY_NAME, keys);
		obs_data_array_release(keys);
	} else {
		obs_data_array_t *keys = obs_data_get_array(data, HOTKEY_NAME);
		obs_hotkey_load(hotkey_id, keys);
		obs_data_array_release(keys);
	}
}

bool obs_module_load(void)
{
	obs_log(LOG_INFO, "plugin loaded (version %s)", PLUGIN_VERSION);
	hotkey_id = obs_hotkey_register_frontend(HOTKEY_NAME, obs_module_text("SaveAndStop"), on_hotkey, nullptr);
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
}
