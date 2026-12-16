#include "toast.hpp"
#include "settings.hpp"

#include <obs-module.h>

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QLabel>
#include <QMouseEvent>
#include <QPointer>
#include <QProcess>
#include <QScreen>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace {
void open_folder(const QString &file)
{
#ifdef _WIN32
	QProcess::startDetached("explorer.exe", {QStringLiteral("/select,") + QDir::toNativeSeparators(file)});
#else
	QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(file).absolutePath()));
#endif
}

class Toast : public QWidget {
public:
	Toast(const QString &title, const QString &detail, const QString &file, bool error)
		: QWidget(nullptr,
			  Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus),
		  file_(file)
	{
		setAttribute(Qt::WA_DeleteOnClose);
		setAttribute(Qt::WA_ShowWithoutActivating);
		setAttribute(Qt::WA_TranslucentBackground);

		auto *frame = new QFrame(this);
		frame->setObjectName("toastFrame");
		frame->setStyleSheet(QStringLiteral("#toastFrame { background: rgba(24, 25, 31, 235);"
						    " border: 1px solid %1; border-radius: 10px; }"
						    "QLabel { color: #e6e6e6; background: transparent; }")
					     .arg(error ? "#d9534f" : "#3c7cf0"));

		auto *titleLabel = new QLabel(title, frame);
		titleLabel->setStyleSheet("font-size: 15px; font-weight: bold;");
		auto *detailLabel = new QLabel(detail, frame);
		detailLabel->setStyleSheet("font-size: 12px; color: #b8b8b8;");
		detailLabel->setWordWrap(true);

		auto *inner = new QVBoxLayout(frame);
		inner->setContentsMargins(16, 12, 16, 12);
		inner->setSpacing(4);
		inner->addWidget(titleLabel);
		inner->addWidget(detailLabel);
		if (!file.isEmpty()) {
			auto *hint = new QLabel(QString::fromUtf8(obs_module_text("Toast.ClickToOpen")), frame);
			hint->setStyleSheet("font-size: 11px; color: #7fa7f5;");
			inner->addWidget(hint);
			setCursor(Qt::PointingHandCursor);
		}

		auto *outer = new QVBoxLayout(this);
		outer->setContentsMargins(0, 0, 0, 0);
		outer->addWidget(frame);
		setFixedWidth(340);
		adjustSize();
	}

	void place()
	{
		QScreen *screen = QGuiApplication::primaryScreen();
		if (!screen)
			return;
		const QRect area = screen->availableGeometry();
		const int margin = 24;
		const ToastCorner corner = settings().toastCorner;
		const bool left = corner == ToastCorner::TopLeft || corner == ToastCorner::BottomLeft;
		const bool top = corner == ToastCorner::TopLeft || corner == ToastCorner::TopRight;
		int x = left ? area.left() + margin : area.right() - width() - margin;
		int y = top ? area.top() + margin : area.bottom() - height() - margin;
		move(x, y);
	}

protected:
	void mousePressEvent(QMouseEvent *event) override
	{
		if (event->button() == Qt::LeftButton && !file_.isEmpty())
			open_folder(file_);
		close();
	}

private:
	QString file_;
};

QPointer<Toast> active;
} // namespace

void toast_close()
{
	if (active)
		active->close();
}

void toast_show(const QString &title, const QString &detail, const QString &file, bool error)
{
	if (!settings().toastEnabled)
		return;

	toast_close();
	auto *toast = new Toast(title, detail, file, error);
	toast->place();
	toast->show();
	toast->raise();
	active = toast;

	QPointer<Toast> guard = toast;
	QTimer::singleShot(settings().toastSeconds * 1000, toast, [guard]() {
		if (guard)
			guard->close();
	});
}
