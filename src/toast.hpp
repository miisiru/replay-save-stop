#pragma once

#include <QString>

/* Shows a small always-on-top notification in a screen corner (see
 * settings). If `file` is not empty, clicking it opens the folder with the
 * file selected. A new toast replaces the previous one. */
void toast_show(const QString &title, const QString &detail, const QString &file, bool error = false);
void toast_close();
