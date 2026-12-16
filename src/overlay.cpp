#include "overlay.hpp"
#include "settings.hpp"

#include <obs-module.h>

#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace {
QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

QString clock_text(int seconds)
{
	int h = seconds / 3600, m = (seconds % 3600) / 60, s = seconds % 60;
	if (h)
		return QString::asprintf("%d:%02d:%02d", h, m, s);
	return QString::asprintf("%d:%02d", m, s);
}

constexpr int kMinSeconds = 5;

const char *kStyle = R"(
#panel { background: rgba(24, 25, 31, 240); border: 1px solid #3c7cf0; border-radius: 12px; }
QLabel { color: #e6e6e6; background: transparent; }
#title { font-size: 17px; font-weight: bold; }
#status { font-size: 12px; color: #b8b8b8; }
#length { font-size: 26px; font-weight: bold; color: #ffffff; }
QPushButton { color: #e6e6e6; background: #2d2f39; border: 1px solid #44475a; border-radius: 6px;
              padding: 6px 12px; font-size: 13px; }
QPushButton:hover { background: #3a3d4a; }
QPushButton:disabled { color: #6b6d78; }
QPushButton#primary { background: #3c7cf0; border-color: #3c7cf0; color: white; font-weight: bold; }
QPushButton#primary:hover { background: #5a92f5; }
QPushButton#close { background: transparent; border: none; font-size: 16px; padding: 2px 6px; }
QSlider::groove:horizontal { height: 6px; background: #44475a; border-radius: 3px; }
QSlider::sub-page:horizontal { background: #3c7cf0; border-radius: 3px; }
QSlider::handle:horizontal { background: white; width: 16px; margin: -6px 0; border-radius: 8px; }
)";

class Panel : public QWidget {
public:
	explicit Panel(const OverlayActions &actions)
		: QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
		  actions_(actions)
	{
		setAttribute(Qt::WA_DeleteOnClose);
		setAttribute(Qt::WA_TranslucentBackground);
		setStyleSheet(kStyle);

		auto *panel = new QFrame(this);
		panel->setObjectName("panel");
		auto *outer = new QVBoxLayout(this);
		outer->setContentsMargins(0, 0, 0, 0);
		outer->addWidget(panel);

		auto *layout = new QVBoxLayout(panel);
		layout->setContentsMargins(20, 14, 20, 18);
		layout->setSpacing(10);

		auto *header = new QHBoxLayout();
		auto *title = new QLabel(T("Overlay.Title"), panel);
		title->setObjectName("title");
		auto *closeButton = new QPushButton(QStringLiteral("✕"), panel);
		closeButton->setObjectName("close");
		closeButton->setCursor(Qt::PointingHandCursor);
		connect(closeButton, &QPushButton::clicked, this, &QWidget::close);
		header->addWidget(title);
		header->addStretch();
		header->addWidget(closeButton);
		layout->addLayout(header);

		status_ = new QLabel(panel);
		status_->setObjectName("status");
		layout->addWidget(status_);

		/* Shown while the buffer is running */
		running_ = new QWidget(panel);
		auto *runLayout = new QVBoxLayout(running_);
		runLayout->setContentsMargins(0, 0, 0, 0);
		runLayout->setSpacing(8);

		length_ = new QLabel(running_);
		length_->setObjectName("length");
		length_->setAlignment(Qt::AlignCenter);
		runLayout->addWidget(length_);

		slider_ = new QSlider(Qt::Horizontal, running_);
		slider_->setSingleStep(5);
		slider_->setPageStep(30);
		connect(slider_, &QSlider::valueChanged, this, [this](int value) {
			if (!updating_) {
				/* The user moved the slider: remember the choice. */
				all_ = value >= slider_->maximum();
				if (!all_)
					wanted_ = value;
			}
			updateLength();
		});
		runLayout->addWidget(slider_);

		auto *quick = new QHBoxLayout();
		for (int i = 0; i < kPresetCount; i++) {
			int seconds = settings().presetSeconds[i];
			if (seconds <= 0)
				continue;
			auto *b = new QPushButton(format_length(seconds), running_);
			b->setCursor(Qt::PointingHandCursor);
			connect(b, &QPushButton::clicked, this, [this, seconds]() { choose(seconds, false); });
			quick->addWidget(b);
		}
		auto *all = new QPushButton(T("Overlay.All"), running_);
		all->setCursor(Qt::PointingHandCursor);
		connect(all, &QPushButton::clicked, this, [this]() { choose(wanted_, true); });
		quick->addWidget(all);
		runLayout->addLayout(quick);

		auto *actionsRow = new QHBoxLayout();
		auto *stopButton = new QPushButton(T("SaveAndStop"), running_);
		stopButton->setCursor(Qt::PointingHandCursor);
		connect(stopButton, &QPushButton::clicked, this, [this]() {
			actions_.saveAndStop();
			close();
		});
		saveButton_ = new QPushButton(running_);
		saveButton_->setObjectName("primary");
		saveButton_->setCursor(Qt::PointingHandCursor);
		connect(saveButton_, &QPushButton::clicked, this, [this]() { save(); });
		actionsRow->addWidget(stopButton);
		actionsRow->addStretch();
		actionsRow->addWidget(saveButton_);
		runLayout->addLayout(actionsRow);
		layout->addWidget(running_);

		/* Shown while the buffer is stopped */
		startButton_ = new QPushButton(T("Overlay.Start"), panel);
		startButton_->setObjectName("primary");
		startButton_->setCursor(Qt::PointingHandCursor);
		connect(startButton_, &QPushButton::clicked, this, [this]() { actions_.startBuffer(); });
		layout->addWidget(startButton_);

		auto *hint = new QLabel(T("Overlay.Hint"), panel);
		hint->setObjectName("status");
		layout->addWidget(hint);

		setFixedWidth(420);
		refresh();

		timer_ = new QTimer(this);
		connect(timer_, &QTimer::timeout, this, [this]() { refresh(); });
		timer_->start(1000);
	}

	void place()
	{
		QScreen *screen = QGuiApplication::primaryScreen();
		if (!screen)
			return;
		adjustSize();
		const QRect area = screen->availableGeometry();
		move(area.center().x() - width() / 2, area.top() + area.height() / 6);
	}

	void refresh()
	{
		const int buffered = actions_.bufferedSeconds();
		const int max = actions_.maxSeconds();
		const bool active = max > 0;

		running_->setVisible(active);
		startButton_->setVisible(!active);

		if (!active) {
			status_->setText(T("Overlay.Stopped"));
			adjustSize();
			return;
		}

		status_->setText(T("Overlay.Status").arg(clock_text(buffered), clock_text(max)));

		/* The slider grows with the buffer. The chosen length is kept even
		 * while the buffer is still shorter than it. */
		updating_ = true;
		slider_->setRange(kMinSeconds, std::max(kMinSeconds, buffered));
		slider_->setValue(all_ ? slider_->maximum() : std::min(wanted_, slider_->maximum()));
		updating_ = false;
		updateLength();
		adjustSize();
	}

protected:
	void keyPressEvent(QKeyEvent *event) override
	{
		switch (event->key()) {
		case Qt::Key_Escape:
			close();
			return;
		case Qt::Key_Return:
		case Qt::Key_Enter:
			if (running_->isVisible())
				save();
			return;
		default:
			QWidget::keyPressEvent(event);
		}
	}

	void mousePressEvent(QMouseEvent *event) override
	{
		/* Drag the panel by its background */
		dragOffset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
	}

	void mouseMoveEvent(QMouseEvent *event) override
	{
		if (event->buttons() & Qt::LeftButton)
			move(event->globalPosition().toPoint() - dragOffset_);
	}

private:
	void choose(int seconds, bool all)
	{
		wanted_ = seconds;
		all_ = all;
		updating_ = true;
		slider_->setValue(all ? slider_->maximum() : std::min(seconds, slider_->maximum()));
		updating_ = false;
		updateLength();
	}

	bool savingAll() const { return all_ || slider_->value() >= slider_->maximum(); }

	void updateLength()
	{
		const int value = slider_->value();
		length_->setText(savingAll() ? T("Overlay.LengthAll").arg(clock_text(value))
					     : T("Overlay.Length").arg(clock_text(value)));
		saveButton_->setText(T("Overlay.Save"));
	}

	void save()
	{
		actions_.save(savingAll() ? 0 : slider_->value());
		close();
	}

	OverlayActions actions_;
	QLabel *status_ = nullptr;
	QWidget *running_ = nullptr;
	QLabel *length_ = nullptr;
	QSlider *slider_ = nullptr;
	QPushButton *saveButton_ = nullptr;
	QPushButton *startButton_ = nullptr;
	QTimer *timer_ = nullptr;
	QPoint dragOffset_;
	/* Length picked by the user, and whether "all" is picked. */
	int wanted_ = settings().presetSeconds[0] > 0 ? settings().presetSeconds[0] : 30;
	bool all_ = false;
	bool updating_ = false;
};

QPointer<Panel> active;
} // namespace

void overlay_close()
{
	if (active)
		active->close();
}

void overlay_refresh()
{
	if (active && active->isVisible())
		active->refresh();
}

void overlay_toggle(const OverlayActions &actions)
{
	/* A closed panel is deleted later; only a visible one counts as open. */
	if (active && active->isVisible()) {
		active->close();
		return;
	}
	auto *panel = new Panel(actions);
	panel->place();
	panel->show();
	panel->raise();
	panel->activateWindow();
	active = panel;
}
