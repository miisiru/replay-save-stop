#pragma once

#include <QString>

constexpr int kPresetCount = 4;

enum class ToastCorner { TopRight = 0, TopLeft, BottomRight, BottomLeft };

struct PluginSettings {
	bool toastEnabled = true;
	int toastSeconds = 5;
	ToastCorner toastCorner = ToastCorner::TopRight;
	/* Length in seconds for each "save last N" hotkey; 0 disables it. */
	int presetSeconds[kPresetCount] = {30, 120, 300, 600};
	/* Keep the full-length replay next to the trimmed one. */
	bool keepOriginal = false;
};

PluginSettings &settings();
void settings_load();
void settings_save();

/* "30초", "2분", "1분 30초" */
QString format_length(int seconds);

/* Shows the settings dialog; calls on_saved after the user accepts. */
void settings_show_dialog(void (*on_saved)());
