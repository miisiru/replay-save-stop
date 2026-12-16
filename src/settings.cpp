#include "settings.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QMainWindow>
#include <QSpinBox>
#include <QVBoxLayout>

static PluginSettings current;

PluginSettings &settings()
{
	return current;
}

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

static char *config_file()
{
	return obs_module_config_path("settings.json");
}

void settings_load()
{
	char *path = config_file();
	obs_data_t *data = path ? obs_data_create_from_json_file(path) : nullptr;
	bfree(path);
	if (!data)
		return;

	obs_data_set_default_bool(data, "toast_enabled", current.toastEnabled);
	obs_data_set_default_int(data, "toast_seconds", current.toastSeconds);
	obs_data_set_default_int(data, "toast_corner", (int)current.toastCorner);
	obs_data_set_default_bool(data, "keep_original", current.keepOriginal);

	current.toastEnabled = obs_data_get_bool(data, "toast_enabled");
	current.toastSeconds = (int)obs_data_get_int(data, "toast_seconds");
	current.toastCorner = (ToastCorner)obs_data_get_int(data, "toast_corner");
	current.keepOriginal = obs_data_get_bool(data, "keep_original");
	for (int i = 0; i < kPresetCount; i++) {
		QByteArray key = QStringLiteral("preset_%1").arg(i + 1).toUtf8();
		obs_data_set_default_int(data, key.constData(), current.presetSeconds[i]);
		current.presetSeconds[i] = (int)obs_data_get_int(data, key.constData());
	}
	obs_data_release(data);
}

void settings_save()
{
	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}

	obs_data_t *data = obs_data_create();
	obs_data_set_bool(data, "toast_enabled", current.toastEnabled);
	obs_data_set_int(data, "toast_seconds", current.toastSeconds);
	obs_data_set_int(data, "toast_corner", (int)current.toastCorner);
	obs_data_set_bool(data, "keep_original", current.keepOriginal);
	for (int i = 0; i < kPresetCount; i++) {
		QByteArray key = QStringLiteral("preset_%1").arg(i + 1).toUtf8();
		obs_data_set_int(data, key.constData(), current.presetSeconds[i]);
	}

	char *path = config_file();
	if (path)
		obs_data_save_json_safe(data, path, "tmp", "bak");
	bfree(path);
	obs_data_release(data);
}

QString format_length(int seconds)
{
	int h = seconds / 3600, m = (seconds % 3600) / 60, s = seconds % 60;
	QStringList parts;
	if (h)
		parts << T("Unit.Hours").arg(h);
	if (m)
		parts << T("Unit.Minutes").arg(m);
	if (s || parts.isEmpty())
		parts << T("Unit.Seconds").arg(s);
	return parts.join(' ');
}

void settings_show_dialog(void (*on_saved)())
{
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());

	QDialog dialog(main);
	dialog.setWindowTitle(T("Settings.Title"));
	auto *layout = new QVBoxLayout(&dialog);

	auto *toastBox = new QGroupBox(T("Settings.Toast"), &dialog);
	auto *toastForm = new QFormLayout(toastBox);
	auto *toastEnabled = new QCheckBox(T("Settings.Toast.Enabled"), toastBox);
	toastEnabled->setChecked(current.toastEnabled);
	auto *toastSeconds = new QSpinBox(toastBox);
	toastSeconds->setRange(1, 60);
	toastSeconds->setSuffix(T("Settings.SecondsSuffix"));
	toastSeconds->setValue(current.toastSeconds);
	auto *toastCorner = new QComboBox(toastBox);
	toastCorner->addItem(T("Settings.Toast.TopRight"));
	toastCorner->addItem(T("Settings.Toast.TopLeft"));
	toastCorner->addItem(T("Settings.Toast.BottomRight"));
	toastCorner->addItem(T("Settings.Toast.BottomLeft"));
	toastCorner->setCurrentIndex((int)current.toastCorner);
	toastForm->addRow(toastEnabled);
	toastForm->addRow(T("Settings.Toast.Seconds"), toastSeconds);
	toastForm->addRow(T("Settings.Toast.Corner"), toastCorner);
	layout->addWidget(toastBox);

	auto *presetBox = new QGroupBox(T("Settings.Presets"), &dialog);
	auto *presetForm = new QFormLayout(presetBox);
	auto *presetHelp = new QLabel(T("Settings.Presets.Help"), presetBox);
	presetHelp->setWordWrap(true);
	presetForm->addRow(presetHelp);
	QSpinBox *presets[kPresetCount];
	for (int i = 0; i < kPresetCount; i++) {
		presets[i] = new QSpinBox(presetBox);
		presets[i]->setRange(0, 21600);
		presets[i]->setSingleStep(10);
		presets[i]->setSuffix(T("Settings.SecondsSuffix"));
		presets[i]->setSpecialValueText(T("Settings.Presets.Off"));
		presets[i]->setValue(current.presetSeconds[i]);
		presetForm->addRow(T("Settings.Presets.Slot").arg(i + 1), presets[i]);
	}
	auto *keepOriginal = new QCheckBox(T("Settings.KeepOriginal"), presetBox);
	keepOriginal->setChecked(current.keepOriginal);
	presetForm->addRow(keepOriginal);
	layout->addWidget(presetBox);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	layout->addWidget(buttons);

	if (dialog.exec() != QDialog::Accepted)
		return;

	current.toastEnabled = toastEnabled->isChecked();
	current.toastSeconds = toastSeconds->value();
	current.toastCorner = (ToastCorner)toastCorner->currentIndex();
	for (int i = 0; i < kPresetCount; i++)
		current.presetSeconds[i] = presets[i]->value();
	current.keepOriginal = keepOriginal->isChecked();
	settings_save();

	if (on_saved)
		on_saved();
}
