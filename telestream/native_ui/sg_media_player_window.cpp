#include "settings/sections/sg_media_player_window.h"

#include "core/file_utilities.h"
#include "styles/palette.h"
#include "styles/style_layers.h"
#include "telestream/tsb_runtime.hpp"

#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFileInfo>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QAction>
#include <QtGui/QClipboard>
#include <QtGui/QCloseEvent>
#include <QtGui/QColor>
#include <QtGui/QCursor>
#include <QtGui/QFont>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeyEvent>
#include <QtGui/QKeySequence>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPalette>
#include <QtGui/QShortcut>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QApplication>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSlider>
#include <QtWidgets/QToolTip>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#endif

namespace Settings {

namespace {

SgMediaPlayerWindow *gPlayerInstance = nullptr;

QString FormatTimeSec(double sec) {
	if (!std::isfinite(sec) || sec < 0.0) {
		sec = 0.0;
	}
	const int total = static_cast<int>(std::floor(sec));
	const int h = total / 3600;
	const int m = (total % 3600) / 60;
	const int s = total % 60;
	if (h > 0) {
		return QString("%1:%2:%3")
			.arg(h)
			.arg(m, 2, 10, QLatin1Char('0'))
			.arg(s, 2, 10, QLatin1Char('0'));
	}
	return QString("%1:%2")
		.arg(m, 2, 10, QLatin1Char('0'))
		.arg(s, 2, 10, QLatin1Char('0'));
}

double ParseTimeText(const QString &text, bool *okOut) {
	const auto parts = text.trimmed().split(QLatin1Char(':'));
	if (parts.isEmpty() || parts.size() > 3) {
		if (okOut) *okOut = false;
		return 0.0;
	}
	double total = 0.0;
	for (const auto &p : parts) {
		bool ok = false;
		const double v = p.trimmed().toDouble(&ok);
		if (!ok || v < 0.0) {
			if (okOut) *okOut = false;
			return 0.0;
		}
		total = total * 60.0 + v;
	}
	if (okOut) *okOut = true;
	return total;
}

QString ColorHex(const QColor &c) {
	return c.name(QColor::HexRgb);
}

QString ColorRgba(const QColor &c, int alpha) {
	return QString("rgba(%1, %2, %3, %4)")
		.arg(c.red()).arg(c.green()).arg(c.blue()).arg(alpha);
}

QPushButton *MakeToolBtn(QWidget *parent, const QString &text, const QString &tooltip, int minW = 30) {
	auto *btn = new QPushButton(text, parent);
	btn->setToolTip(tooltip);
	btn->setCursor(Qt::PointingHandCursor);
	btn->setFocusPolicy(Qt::NoFocus);
	btn->setMinimumWidth(minW);
	btn->setFixedHeight(26);
	return btn;
}

QString FormatTrackLabel(const MpvTrack &t) {
	QStringList parts;
	parts << QString("#%1").arg(t.id);
	if (!t.title.isEmpty()) parts << t.title;
	if (!t.lang.isEmpty()) parts << QString("[%1]").arg(t.lang.toUpper());
	if (!t.codec.isEmpty()) parts << t.codec.toUpper();
	if (t.type == u"video"_q && t.width > 0 && t.height > 0) {
		parts << QString("%1x%2").arg(t.width).arg(t.height);
	}
	if (t.type == u"audio"_q && t.channels > 0) {
		parts << QString("%1ch").arg(t.channels);
	}
	if (t.external) parts << u"(External)"_q;
	return parts.join(u" "_q);
}

} // namespace

// ============================================================================
// SgSeekBar — MPC-HC-style interactive seekbar with instant click-to-seek,
// smooth drag scrubbing, hover timestamp + chapter tooltip, chapter ticks,
// buffered cache range, and A-B loop indicator.
// ============================================================================
class SgSeekBar final : public QWidget {
public:
	explicit SgSeekBar(QWidget *parent = nullptr) : QWidget(parent) {
		setMouseTracking(true);
		setCursor(Qt::PointingHandCursor);
		setFocusPolicy(Qt::NoFocus);
		setFixedHeight(22);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	}

	std::function<void(double)> onSeekCommit;
	std::function<void(double)> onSeekPreview;

	void setDuration(double durSec) {
		_duration = std::max(0.0, durSec);
		update();
	}
	void setPosition(double posSec) {
		if (!_dragging) {
			_position = std::max(0.0, posSec);
			update();
		}
	}
	void setCacheTime(double cacheSec) {
		_cacheTime = std::max(0.0, cacheSec);
		update();
	}
	void setChapters(const QVector<MpvChapter> &chapters) {
		_chapters = chapters;
		update();
	}
	void setAbLoop(double aSec, double bSec) {
		_abA = aSec;
		_abB = bSec;
		update();
	}
	void setColors(const QColor &trackBg, const QColor &cacheBg, const QColor &accent, const QColor &tickColor, const QColor &abColor) {
		_trackBg = trackBg;
		_cacheBg = cacheBg;
		_accent = accent;
		_tickColor = tickColor;
		_abColor = abColor;
		update();
	}
	[[nodiscard]] bool isDragging() const { return _dragging; }

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const int pad = 8;
		const int barH = _hovered || _dragging ? 7 : 5;
		const int barY = (height() - barH) / 2;
		const int barW = std::max(1, width() - 2 * pad);
		const QRectF groove(pad, barY, barW, barH);

		// Groove background
		p.setPen(Qt::NoPen);
		p.setBrush(_trackBg);
		p.drawRoundedRect(groove, barH / 2.0, barH / 2.0);

		if (_duration > 0.0) {
			// Buffered cache bar
			if (_cacheTime > 0.0) {
				const double cFrac = std::clamp(_cacheTime / _duration, 0.0, 1.0);
				const QRectF cacheRect(pad, barY, barW * cFrac, barH);
				p.setBrush(_cacheBg);
				p.drawRoundedRect(cacheRect, barH / 2.0, barH / 2.0);
			}

			// Progress fill
			const double pFrac = std::clamp(_position / _duration, 0.0, 1.0);
			const QRectF fillRect(pad, barY, barW * pFrac, barH);
			p.setBrush(_accent);
			p.drawRoundedRect(fillRect, barH / 2.0, barH / 2.0);

			// A-B Loop highlight
			if (_abA >= 0.0) {
				const double aFrac = std::clamp(_abA / _duration, 0.0, 1.0);
				const double bFrac = (_abB > _abA) ? std::clamp(_abB / _duration, 0.0, 1.0) : aFrac;
				const qreal ax = pad + barW * aFrac;
				const qreal bx = pad + barW * bFrac;
				p.setBrush(_abColor);
				if (bx > ax + 1.0) {
					p.drawRect(QRectF(ax, barY - 2, bx - ax, barH + 4));
				} else {
					p.drawRect(QRectF(ax - 1.5, barY - 3, 3.0, barH + 6));
				}
			}

			// Chapter tick markers
			p.setBrush(_tickColor);
			for (const auto &ch : _chapters) {
				if (ch.timeSec <= 0.1 || ch.timeSec >= _duration - 0.1) {
					continue;
				}
				const double cFrac = std::clamp(ch.timeSec / _duration, 0.0, 1.0);
				const qreal cx = pad + barW * cFrac;
				p.drawRect(QRectF(cx - 1.0, barY - 2.0, 2.0, barH + 4.0));
			}

			// Thumb handle
			const qreal hx = pad + barW * pFrac;
			const qreal hr = (_hovered || _dragging) ? 7.0 : 5.5;
			p.setBrush(_accent);
			p.setPen(QPen(Qt::white, 1.5));
			p.drawEllipse(QPointF(hx, height() / 2.0), hr, hr);
		}
	}

	void mousePressEvent(QMouseEvent *ev) override {
		if (ev->button() == Qt::LeftButton && _duration > 0.0) {
			_dragging = true;
			const double sec = xToSeconds(ev->position().x());
			_position = sec;
			update();
			if (onSeekCommit) {
				onSeekCommit(sec);
			}
			ev->accept();
			return;
		}
		QWidget::mousePressEvent(ev);
	}

	void mouseMoveEvent(QMouseEvent *ev) override {
		_hovered = true;
		if (_duration > 0.0) {
			const double sec = xToSeconds(ev->position().x());
			showHoverTooltip(ev->globalPosition().toPoint(), sec);
			if (_dragging) {
				_position = sec;
				update();
				if (onSeekPreview) {
					onSeekPreview(sec);
				}
			}
		}
		update();
		ev->accept();
	}

	void mouseReleaseEvent(QMouseEvent *ev) override {
		if (ev->button() == Qt::LeftButton && _dragging) {
			_dragging = false;
			if (_duration > 0.0) {
				const double sec = xToSeconds(ev->position().x());
				_position = sec;
				update();
				if (onSeekCommit) {
					onSeekCommit(sec);
				}
			}
			ev->accept();
			return;
		}
		QWidget::mouseReleaseEvent(ev);
	}

	void leaveEvent(QEvent *ev) override {
		_hovered = false;
		update();
		QWidget::leaveEvent(ev);
	}

private:
	double xToSeconds(qreal x) const {
		const int pad = 8;
		const int barW = std::max(1, width() - 2 * pad);
		const double frac = std::clamp((x - pad) / double(barW), 0.0, 1.0);
		return frac * _duration;
	}

	void showHoverTooltip(const QPoint &globalPos, double sec) const {
		QString tip = FormatTimeSec(sec);
		QString chName;
		for (const auto &ch : _chapters) {
			if (ch.timeSec <= sec + 0.05) {
				chName = ch.title;
			} else {
				break;
			}
		}
		if (!chName.isEmpty()) {
			tip += u" — "_q + chName;
		}
		QToolTip::showText(globalPos + QPoint(0, -34), tip, const_cast<SgSeekBar*>(this));
	}

	double _duration = 0.0;
	double _position = 0.0;
	double _cacheTime = 0.0;
	double _abA = -1.0;
	double _abB = -1.0;
	bool _dragging = false;
	bool _hovered = false;
	QVector<MpvChapter> _chapters;
	QColor _trackBg{ 60, 65, 75 };
	QColor _cacheBg{ 95, 110, 130 };
	QColor _accent{ 64, 167, 227 };
	QColor _tickColor{ 245, 245, 245 };
	QColor _abColor{ 255, 193, 7, 170 };
};

// ============================================================================
// SgWin32VideoMouseFilter — Intercepts Win32 mouse messages sent to mpv's
// native D3D11 child HWND inside _videoSurface so MPC-HC click/double-click/
// right-click/middle-click/wheel/side-button actions work 100% reliably.
// ============================================================================
class SgWin32VideoMouseFilter final : public QAbstractNativeEventFilter {
public:
	SgWin32VideoMouseFilter(SgMediaPlayerWindow *win, QWidget *surface)
	: _win(win)
	, _surface(surface) {}

	bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override {
		Q_UNUSED(result);
#ifdef Q_OS_WIN
		if (!_win || !_surface || !_win->isVisible()) {
			return false;
		}
		if (eventType != "windows_generic_MSG" && eventType != "windows_dispatcher_MSG") {
			return false;
		}
		auto *msg = static_cast<MSG*>(message);
		if (!msg || !msg->hwnd) {
			return false;
		}
		const HWND surfaceHwnd = reinterpret_cast<HWND>(_surface->winId());
		if (!surfaceHwnd || (msg->hwnd != surfaceHwnd && !IsChild(surfaceHwnd, msg->hwnd))) {
			return false;
		}
		switch (msg->message) {
		case WM_LBUTTONDOWN:
			_win->handleVideoSingleClick();
			return true;
		case WM_LBUTTONDBLCLK:
			_win->handleVideoDoubleClick();
			return true;
		case WM_RBUTTONUP: {
			POINT pt;
			GetCursorPos(&pt);
			_win->handleVideoContextMenu(QPoint(pt.x, pt.y));
			return true;
		}
		case WM_RBUTTONDOWN:
			return true;
		case WM_MBUTTONDOWN:
			_win->handleVideoMiddleClick();
			return true;
		case WM_MOUSEWHEEL: {
			const int delta = GET_WHEEL_DELTA_WPARAM(msg->wParam);
			const bool shift = (GET_KEYSTATE_WPARAM(msg->wParam) & MK_SHIFT) != 0;
			const bool ctrl = (GET_KEYSTATE_WPARAM(msg->wParam) & MK_CONTROL) != 0;
			_win->handleVideoWheel(delta, shift, ctrl);
			return true;
		}
		case WM_XBUTTONDOWN: {
			const WORD xbtn = GET_XBUTTON_WPARAM(msg->wParam);
			_win->handleVideoXButton(xbtn == XBUTTON2);
			return true;
		}
		case WM_MOUSEMOVE:
			_win->handleVideoMouseMove();
			return false;
		default:
			break;
		}
#else
		Q_UNUSED(eventType);
		Q_UNUSED(message);
#endif
		return false;
	}

private:
	SgMediaPlayerWindow *_win = nullptr;
	QWidget *_surface = nullptr;
};

SgMediaPlayerWindow *SgMediaPlayerWindow::instance() {
	if (!gPlayerInstance) {
		gPlayerInstance = new SgMediaPlayerWindow(nullptr);
	}
	return gPlayerInstance;
}

void OpenMediaInInternalPlayer(const QString &url, const QString &title) {
	if (url.isEmpty()) {
		return;
	}
	auto *win = SgMediaPlayerWindow::instance();
	win->openSingleUrl(url, title);
}

void OpenPlaylistInInternalPlayer(const QString &playlistUrlOrLocalPath, const QString &label) {
	if (playlistUrlOrLocalPath.isEmpty()) {
		return;
	}
	auto *win = SgMediaPlayerWindow::instance();
	win->openPlaylistUrl(playlistUrlOrLocalPath, label, true);
}

SgMediaPlayerWindow::SgMediaPlayerWindow(QWidget *parent)
: QWidget(parent, Qt::Window)
, _player(new SgMpvPlayer(this))
, _autoHideTimer(new QTimer(this))
, _singleClickTimer(new QTimer(this)) {
	setWindowTitle(u"Somethinggram Media Player (libmpv · MPC-HC)"_q);
	setAttribute(Qt::WA_DeleteOnClose, false);
	setMouseTracking(true);
	resize(1240, 720);
	setMinimumSize(720, 420);

	_autoHideTimer->setTimerType(Qt::CoarseTimer);
	_autoHideTimer->setSingleShot(true);
	_autoHideTimer->setInterval(3000);
	connect(_autoHideTimer, &QTimer::timeout, this, [this] {
		if (isFullScreen() && !_playlistDrawer->isVisible()) {
			if (_menuBar) _menuBar->hide();
			_topBar->hide();
			_bottomBar->hide();
			if (_statusBar) _statusBar->hide();
		}
	});

	_singleClickTimer->setSingleShot(true);
	_singleClickTimer->setInterval(190);
	connect(_singleClickTimer, &QTimer::timeout, this, [this] {
		_player->togglePause();
		_player->showOsdMessage(_player->isPaused() ? u"Paused"_q : u"Playing"_q, 900);
	});

	buildUi();
	buildMenuBar();
	connectPlayerSignals();
	applySomethinggramTheme();

	_nativeMouseFilter = new SgWin32VideoMouseFilter(this, _videoSurface);
	if (qApp) {
		qApp->installNativeEventFilter(_nativeMouseFilter);
	}
}

SgMediaPlayerWindow::~SgMediaPlayerWindow() {
	if (_nativeMouseFilter) {
		if (qApp) {
			qApp->removeNativeEventFilter(_nativeMouseFilter);
		}
		delete _nativeMouseFilter;
		_nativeMouseFilter = nullptr;
	}
	if (gPlayerInstance == this) {
		gPlayerInstance = nullptr;
	}
}

void SgMediaPlayerWindow::buildUi() {
	auto *outerVBox = new QVBoxLayout(this);
	outerVBox->setContentsMargins(0, 0, 0, 0);
	outerVBox->setSpacing(0);

	// Top MPC-HC Menu Bar
	_menuBar = new QMenuBar(this);
	_menuBar->setObjectName(u"sgMpvMenuBar"_q);
	_menuBar->setFixedHeight(26);
	outerVBox->addWidget(_menuBar);

	// Content row: left player column + right collapsible playlist drawer
	auto *contentRow = new QWidget(this);
	auto *root = new QHBoxLayout(contentRow);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(0);
	outerVBox->addWidget(contentRow, 1);

	auto *mainCol = new QWidget(contentRow);
	auto *mainLayout = new QVBoxLayout(mainCol);
	mainLayout->setContentsMargins(0, 0, 0, 0);
	mainLayout->setSpacing(0);

	// Top bar
	_topBar = new QWidget(mainCol);
	_topBar->setObjectName(u"sgMpvTopBar"_q);
	_topBar->setFixedHeight(40);
	auto *topLay = new QHBoxLayout(_topBar);
	topLay->setContentsMargins(12, 4, 12, 4);
	topLay->setSpacing(8);

	_titleLabel = new QLabel(u"Somethinggram Media Player"_q, _topBar);
	_titleLabel->setObjectName(u"sgMpvTitle"_q);
	_titleLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

	_badgeLabel = new QLabel(u"libmpv · MPC-HC"_q, _topBar);
	_badgeLabel->setObjectName(u"sgMpvBadge"_q);

	_pinBtn = MakeToolBtn(_topBar, u"Pin"_q, u"Always on Top (Ctrl+T)"_q, 44);
	_playlistToggleBtn = MakeToolBtn(_topBar, u"Playlist"_q, u"Toggle Playlist Drawer (P)"_q, 68);
	_externalBtn = MakeToolBtn(_topBar, u"External"_q, u"Open Current Stream in External Player"_q, 68);

	topLay->addWidget(_titleLabel, 1);
	topLay->addWidget(_badgeLabel);
	topLay->addWidget(_pinBtn);
	topLay->addWidget(_playlistToggleBtn);
	topLay->addWidget(_externalBtn);
	mainLayout->addWidget(_topBar);

	// Native video surface HWND
	_videoSurface = new QWidget(mainCol);
	_videoSurface->setObjectName(u"sgMpvSurface"_q);
	_videoSurface->setAttribute(Qt::WA_NativeWindow, true);
	_videoSurface->setAttribute(Qt::WA_DontCreateNativeAncestors, true);
	_videoSurface->setUpdatesEnabled(false);
	_videoSurface->setMouseTracking(true);
	_videoSurface->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	_videoSurface->installEventFilter(this);
	mainLayout->addWidget(_videoSurface, 1);

	// Fallback banner (only visible if libmpv-2.dll missing/failed)
	_fallbackBanner = new QWidget(mainCol);
	_fallbackBanner->setObjectName(u"sgMpvFallback"_q);
	auto *fbLay = new QHBoxLayout(_fallbackBanner);
	fbLay->setContentsMargins(14, 8, 14, 8);
	_fallbackLabel = new QLabel(_fallbackBanner);
	_fallbackLabel->setWordWrap(true);
	auto *fbExtBtn = MakeToolBtn(_fallbackBanner, u"Open in External Player"_q, u"Launch stream in system player"_q, 160);
	connect(fbExtBtn, &QPushButton::clicked, this, [this] { openExternalCurrent(); });
	fbLay->addWidget(_fallbackLabel, 1);
	fbLay->addWidget(fbExtBtn);
	_fallbackBanner->hide();
	mainLayout->addWidget(_fallbackBanner);

	// Bottom transport & custom SgSeekBar
	_bottomBar = new QWidget(mainCol);
	_bottomBar->setObjectName(u"sgMpvBottomBar"_q);
	auto *botLay = new QVBoxLayout(_bottomBar);
	botLay->setContentsMargins(12, 5, 12, 6);
	botLay->setSpacing(4);

	_seekBar = new SgSeekBar(_bottomBar);
	_seekBar->onSeekCommit = [this](double sec) {
		_seeking = false;
		_player->seekAbsolute(sec);
		updateTimeLabel();
	};
	_seekBar->onSeekPreview = [this](double sec) {
		_seeking = true;
		_timeLabel->setText(QString("%1 / %2").arg(FormatTimeSec(sec), FormatTimeSec(_player->duration())));
	};
	botLay->addWidget(_seekBar);

	auto *ctrlRow = new QHBoxLayout();
	ctrlRow->setSpacing(4);

	_prevBtn = MakeToolBtn(_bottomBar, u"|◀"_q, u"Previous Playlist Item"_q, 30);
	_playPauseBtn = MakeToolBtn(_bottomBar, u"▶"_q, u"Play / Pause (Space / Click)"_q, 36);
	_stopBtn = MakeToolBtn(_bottomBar, u"■"_q, u"Stop Playback"_q, 30);
	_nextBtn = MakeToolBtn(_bottomBar, u"▶|"_q, u"Next Playlist Item"_q, 30);
	_prevChapterBtn = MakeToolBtn(_bottomBar, u"«Ch"_q, u"Previous Chapter (PgUp)"_q, 38);
	_nextChapterBtn = MakeToolBtn(_bottomBar, u"Ch»"_q, u"Next Chapter (PgDn)"_q, 38);
	_frameBackBtn = MakeToolBtn(_bottomBar, u"◁"_q, u"Previous Frame (,)"_q, 26);
	_frameFwdBtn = MakeToolBtn(_bottomBar, u"▷"_q, u"Next Frame (.)"_q, 26);

	_timeLabel = new QLabel(u"00:00 / 00:00"_q, _bottomBar);
	_timeLabel->setObjectName(u"sgMpvTime"_q);
	_timeLabel->setMinimumWidth(98);

	_muteBtn = MakeToolBtn(_bottomBar, u"🔊"_q, u"Mute / Unmute (M / Middle-Click)"_q, 30);
	_volumeSlider = new QSlider(Qt::Horizontal, _bottomBar);
	_volumeSlider->setRange(0, 200);
	_volumeSlider->setValue(100);
	_volumeSlider->setFixedWidth(74);
	_volumeSlider->setToolTip(u"Volume (0–200%, Mouse Wheel)"_q);
	_volumeSlider->setFocusPolicy(Qt::NoFocus);

	_speedBtn = MakeToolBtn(_bottomBar, u"1.0x"_q, u"Playback Speed ([ / ] / Backspace)"_q, 44);
	_chaptersBtn = MakeToolBtn(_bottomBar, u"Ch (0)"_q, u"Chapters Menu"_q, 56);
	_audioBtn = MakeToolBtn(_bottomBar, u"Audio"_q, u"Audio Tracks & Sync (A)"_q, 54);
	_subBtn = MakeToolBtn(_bottomBar, u"Sub"_q, u"Subtitles & Sync (S)"_q, 46);
	_abLoopBtn = MakeToolBtn(_bottomBar, u"A-B"_q, u"A-B Loop (L)"_q, 40);
	_videoBtn = MakeToolBtn(_bottomBar, u"Video"_q, u"Video Tracks, Aspect, Zoom, Rotate, Hwdec & Shaders"_q, 52);
	_fullscreenBtn = MakeToolBtn(_bottomBar, u"⛶"_q, u"Fullscreen (F / Double-Click)"_q, 30);

	ctrlRow->addWidget(_prevBtn);
	ctrlRow->addWidget(_playPauseBtn);
	ctrlRow->addWidget(_stopBtn);
	ctrlRow->addWidget(_nextBtn);
	ctrlRow->addSpacing(3);
	ctrlRow->addWidget(_prevChapterBtn);
	ctrlRow->addWidget(_nextChapterBtn);
	ctrlRow->addSpacing(3);
	ctrlRow->addWidget(_frameBackBtn);
	ctrlRow->addWidget(_frameFwdBtn);
	ctrlRow->addSpacing(6);
	ctrlRow->addWidget(_timeLabel);
	ctrlRow->addStretch(1);
	ctrlRow->addWidget(_muteBtn);
	ctrlRow->addWidget(_volumeSlider);
	ctrlRow->addSpacing(4);
	ctrlRow->addWidget(_speedBtn);
	ctrlRow->addWidget(_chaptersBtn);
	ctrlRow->addWidget(_audioBtn);
	ctrlRow->addWidget(_subBtn);
	ctrlRow->addWidget(_abLoopBtn);
	ctrlRow->addWidget(_videoBtn);
	ctrlRow->addWidget(_fullscreenBtn);
	botLay->addLayout(ctrlRow);
	mainLayout->addWidget(_bottomBar);

	// Bottom MPC-HC Status Bar
	_statusBar = new QWidget(mainCol);
	_statusBar->setObjectName(u"sgMpvStatusBar"_q);
	_statusBar->setFixedHeight(22);
	auto *statLay = new QHBoxLayout(_statusBar);
	statLay->setContentsMargins(12, 0, 12, 0);
	statLay->setSpacing(12);
	_statusStateLabel = new QLabel(u"Ready"_q, _statusBar);
	_statusStateLabel->setObjectName(u"sgMpvStatus"_q);
	_statusChapterLabel = new QLabel(QString(), _statusBar);
	_statusChapterLabel->setObjectName(u"sgMpvStatus"_q);
	_statusCodecLabel = new QLabel(QString(), _statusBar);
	_statusCodecLabel->setObjectName(u"sgMpvStatus"_q);
	statLay->addWidget(_statusStateLabel);
	statLay->addWidget(_statusChapterLabel, 1);
	statLay->addWidget(_statusCodecLabel);
	mainLayout->addWidget(_statusBar);

	root->addWidget(mainCol, 1);

	// Right collapsible MPC-HC Playlist Drawer
	_playlistDrawer = new QWidget(contentRow);
	_playlistDrawer->setObjectName(u"sgMpvPlaylistDrawer"_q);
	_playlistDrawer->setFixedWidth(320);
	auto *plLay = new QVBoxLayout(_playlistDrawer);
	plLay->setContentsMargins(10, 10, 10, 10);
	plLay->setSpacing(7);

	_playlistHeaderLabel = new QLabel(u"Playlist (0)"_q, _playlistDrawer);
	_playlistHeaderLabel->setObjectName(u"sgMpvPlaylistHeader"_q);
	plLay->addWidget(_playlistHeaderLabel);

	_playlistSearch = new QLineEdit(_playlistDrawer);
	_playlistSearch->setPlaceholderText(u"Filter playlist..."_q);
	_playlistSearch->setClearButtonEnabled(true);
	plLay->addWidget(_playlistSearch);

	_playlistWidget = new QListWidget(_playlistDrawer);
	_playlistWidget->setObjectName(u"sgMpvPlaylistList"_q);
	_playlistWidget->setSelectionMode(QAbstractItemView::ExtendedSelection);
	_playlistWidget->setContextMenuPolicy(Qt::CustomContextMenu);
	_playlistWidget->installEventFilter(this);
	plLay->addWidget(_playlistWidget, 1);

	// Dedicated Delete shortcut scoped to playlist widget so Delete ALWAYS deletes selected items
	auto *delShortcut = new QShortcut(QKeySequence::Delete, _playlistWidget);
	delShortcut->setContext(Qt::WidgetShortcut);
	connect(delShortcut, &QShortcut::activated, this, [this] { removeSelectedPlaylistItems(); });

	auto *plRow1 = new QHBoxLayout();
	plRow1->setSpacing(5);
	_shuffleBtn = MakeToolBtn(_playlistDrawer, u"Shuffle"_q, u"Toggle Shuffle"_q, 62);
	_repeatBtn = MakeToolBtn(_playlistDrawer, u"Repeat: Off"_q, u"Cycle Repeat Mode"_q, 86);
	_addFileBtn = MakeToolBtn(_playlistDrawer, u"+ Add"_q, u"Add Media File(s) to Playlist"_q, 60);
	plRow1->addWidget(_shuffleBtn);
	plRow1->addWidget(_repeatBtn);
	plRow1->addWidget(_addFileBtn);
	plLay->addLayout(plRow1);

	auto *plRow2 = new QHBoxLayout();
	plRow2->setSpacing(5);
	_moveUpBtn = MakeToolBtn(_playlistDrawer, u"Up"_q, u"Move Selected Item Up"_q, 54);
	_moveDownBtn = MakeToolBtn(_playlistDrawer, u"Down"_q, u"Move Selected Item Down"_q, 58);
	_removeItemBtn = MakeToolBtn(_playlistDrawer, u"Remove (Del)"_q, u"Remove Selected Item(s) (Delete)"_q, 90);
	plRow2->addWidget(_moveUpBtn);
	plRow2->addWidget(_moveDownBtn);
	plRow2->addWidget(_removeItemBtn);
	plLay->addLayout(plRow2);

	root->addWidget(_playlistDrawer);
	_playlistDrawer->hide();

	// Wire UI controls
	connect(_pinBtn, &QPushButton::clicked, this, [this] { toggleAlwaysOnTop(); });
	connect(_playlistToggleBtn, &QPushButton::clicked, this, [this] {
		setPlaylistDrawerVisible(!isPlaylistDrawerVisible());
	});
	connect(_externalBtn, &QPushButton::clicked, this, [this] { openExternalCurrent(); });
	connect(_prevBtn, &QPushButton::clicked, this, [this] { _player->playlistPrev(); });
	connect(_playPauseBtn, &QPushButton::clicked, this, [this] { _player->togglePause(); });
	connect(_stopBtn, &QPushButton::clicked, this, [this] { _player->stop(); });
	connect(_nextBtn, &QPushButton::clicked, this, [this] { _player->playlistNext(); });
	connect(_prevChapterBtn, &QPushButton::clicked, this, [this] { _player->prevChapter(); });
	connect(_nextChapterBtn, &QPushButton::clicked, this, [this] { _player->nextChapter(); });
	connect(_frameBackBtn, &QPushButton::clicked, this, [this] { _player->frameBackStep(); });
	connect(_frameFwdBtn, &QPushButton::clicked, this, [this] { _player->frameStep(); });
	connect(_muteBtn, &QPushButton::clicked, this, [this] { _player->setMute(!_player->isMuted()); });
	connect(_volumeSlider, &QSlider::valueChanged, this, [this](int val) { _player->setVolume(val); });
	connect(_speedBtn, &QPushButton::clicked, this, [this] { showSpeedMenu(); });
	connect(_chaptersBtn, &QPushButton::clicked, this, [this] { showChaptersMenu(); });
	connect(_audioBtn, &QPushButton::clicked, this, [this] { showAudioMenu(); });
	connect(_subBtn, &QPushButton::clicked, this, [this] { showSubtitleMenu(); });
	connect(_abLoopBtn, &QPushButton::clicked, this, [this] { _player->toggleABLoop(); });
	connect(_videoBtn, &QPushButton::clicked, this, [this] { showVideoMenu(); });
	connect(_fullscreenBtn, &QPushButton::clicked, this, [this] { toggleFullscreenMode(); });

	connect(_playlistSearch, &QLineEdit::textChanged, this, [this] { rebuildPlaylistView(); });
	connect(_playlistWidget, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
		if (!item) return;
		const int origIdx = item->data(Qt::UserRole).toInt();
		_player->playlistPlayIndex(origIdx);
	});
	connect(_playlistWidget, &QListWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
		showPlaylistContextMenu(pos);
	});
	connect(_shuffleBtn, &QPushButton::clicked, this, [this] {
		const bool next = !_player->isShuffle();
		_player->setShuffle(next);
		_shuffleBtn->setText(next ? u"Shuffle: On"_q : u"Shuffle"_q);
	});
	connect(_repeatBtn, &QPushButton::clicked, this, [this] { cycleRepeatMode(); });
	connect(_addFileBtn, &QPushButton::clicked, this, [this] { addFilesDialog(); });
	connect(_moveUpBtn, &QPushButton::clicked, this, [this] {
		const auto *cur = _playlistWidget->currentItem();
		if (!cur) return;
		const int idx = cur->data(Qt::UserRole).toInt();
		if (idx > 0) _player->playlistMove(idx, idx - 1);
	});
	connect(_moveDownBtn, &QPushButton::clicked, this, [this] {
		const auto *cur = _playlistWidget->currentItem();
		if (!cur) return;
		const int idx = cur->data(Qt::UserRole).toInt();
		if (idx + 1 < _cachedItems.size()) _player->playlistMove(idx, idx + 1);
	});
	connect(_removeItemBtn, &QPushButton::clicked, this, [this] { removeSelectedPlaylistItems(); });
}

void SgMediaPlayerWindow::buildMenuBar() {
	// File Menu
	auto *fileMenu = _menuBar->addMenu(u"&File"_q);
	fileMenu->addAction(u"Open File(s)...\tCtrl+O"_q, this, [this] { addFilesDialog(); });
	fileMenu->addAction(u"Open URL / Stream...\tCtrl+U"_q, this, [this] { showOpenUrlDialog(); });
	fileMenu->addAction(u"Open Playlist (M3U/M3U8)..."_q, this, [this] { openPlaylistFileDialog(); });
	fileMenu->addSeparator();
	fileMenu->addAction(u"Save Screenshot\tCtrl+S"_q, this, [this] { _player->takeScreenshot(); });
	fileMenu->addAction(u"Open in External Player"_q, this, [this] { openExternalCurrent(); });
	fileMenu->addSeparator();
	fileMenu->addAction(u"Close Player\tAlt+F4"_q, this, [this] { close(); });

	// View Menu
	auto *viewMenu = _menuBar->addMenu(u"&View"_q);
	viewMenu->addAction(u"Toggle Playlist Drawer\tP"_q, this, [this] {
		setPlaylistDrawerVisible(!isPlaylistDrawerVisible());
	});
	viewMenu->addAction(u"Fullscreen\tF"_q, this, [this] { toggleFullscreenMode(); });
	viewMenu->addAction(u"Always on Top\tCtrl+T"_q, this, [this] { toggleAlwaysOnTop(); });
	viewMenu->addSeparator();
	viewMenu->addAction(u"Media Info & Properties\tShift+I"_q, this, [this] { showMediaInfoDialog(); });
	viewMenu->addAction(u"Toggle MPV Stats Overlay\tI"_q, this, [this] { _player->toggleStatsOverlay(); });

	// Play Menu
	auto *playMenu = _menuBar->addMenu(u"&Play"_q);
	playMenu->addAction(u"Play / Pause\tSpace"_q, this, [this] { _player->togglePause(); });
	playMenu->addAction(u"Stop"_q, this, [this] { _player->stop(); });
	playMenu->addSeparator();
	playMenu->addAction(u"Frame Step Forward\t."_q, this, [this] { _player->frameStep(); });
	playMenu->addAction(u"Frame Step Back\t,"_q, this, [this] { _player->frameBackStep(); });
	playMenu->addSeparator();
	playMenu->addAction(u"Seek Forward +5s\tRight"_q, this, [this] { _player->seekRelative(5.0); });
	playMenu->addAction(u"Seek Backward -5s\tLeft"_q, this, [this] { _player->seekRelative(-5.0); });
	playMenu->addAction(u"Seek Forward +30s\tCtrl+Right"_q, this, [this] { _player->seekRelative(30.0); });
	playMenu->addAction(u"Seek Backward -30s\tCtrl+Left"_q, this, [this] { _player->seekRelative(-30.0); });
	playMenu->addSeparator();
	auto *speedSub = playMenu->addMenu(u"Playback Speed"_q);
	for (double s : { 0.25, 0.5, 0.75, 1.0, 1.25, 1.5, 2.0, 3.0, 4.0 }) {
		speedSub->addAction(QString("%1x").arg(s, 0, 'f', 2), this, [this, s] { _player->setSpeed(s); });
	}
	playMenu->addAction(u"Toggle A-B Loop\tL"_q, this, [this] { _player->toggleABLoop(); });
	playMenu->addAction(u"Clear A-B Loop"_q, this, [this] { _player->clearABLoop(); });
	playMenu->addSeparator();
	playMenu->addAction(u"Volume Up (+5%)\tUp"_q, this, [this] { _player->setVolume(_player->volume() + 5); });
	playMenu->addAction(u"Volume Down (-5%)\tDown"_q, this, [this] { _player->setVolume(_player->volume() - 5); });
	playMenu->addAction(u"Mute / Unmute\tM"_q, this, [this] { _player->setMute(!_player->isMuted()); });

	// Navigate Menu (dynamically populated with Chapters)
	_navigateMenu = _menuBar->addMenu(u"&Navigate"_q);
	connect(_navigateMenu, &QMenu::aboutToShow, this, [this] {
		_navigateMenu->clear();
		_navigateMenu->addAction(u"Previous Chapter\tPgUp"_q, this, [this] { _player->prevChapter(); });
		_navigateMenu->addAction(u"Next Chapter\tPgDn"_q, this, [this] { _player->nextChapter(); });
		_navigateMenu->addAction(u"Jump To Time...\tCtrl+G"_q, this, [this] { showJumpToTimeDialog(); });
		_navigateMenu->addSeparator();
		_navigateMenu->addAction(u"Previous Playlist Item"_q, this, [this] { _player->playlistPrev(); });
		_navigateMenu->addAction(u"Next Playlist Item"_q, this, [this] { _player->playlistNext(); });
		_navigateMenu->addSeparator();
		auto *chSub = _navigateMenu->addMenu(QString("Chapters (%1)").arg(_player->chapters().size()));
		populateChaptersMenu(chSub);
	});

	// Audio Menu (dynamic)
	_audioMenu = _menuBar->addMenu(u"&Audio"_q);
	connect(_audioMenu, &QMenu::aboutToShow, this, [this] {
		_audioMenu->clear();
		populateAudioMenu(_audioMenu);
	});

	// Subtitles Menu (dynamic)
	_subtitleMenu = _menuBar->addMenu(u"&Subtitles"_q);
	connect(_subtitleMenu, &QMenu::aboutToShow, this, [this] {
		_subtitleMenu->clear();
		populateSubtitleMenu(_subtitleMenu);
	});

	// Video Menu (dynamic)
	_videoMenu = _menuBar->addMenu(u"&Video"_q);
	connect(_videoMenu, &QMenu::aboutToShow, this, [this] {
		_videoMenu->clear();
		populateVideoMenu(_videoMenu);
	});

	// Playlist Menu
	auto *plMenu = _menuBar->addMenu(u"P&laylist"_q);
	plMenu->addAction(u"Show / Hide Playlist\tP"_q, this, [this] {
		setPlaylistDrawerVisible(!isPlaylistDrawerVisible());
	});
	plMenu->addAction(u"Add File(s)..."_q, this, [this] { addFilesDialog(); });
	plMenu->addAction(u"Open M3U/M3U8..."_q, this, [this] { openPlaylistFileDialog(); });
	plMenu->addSeparator();
	plMenu->addAction(u"Remove Selected Item(s)\tDel"_q, this, [this] { removeSelectedPlaylistItems(); });
	plMenu->addAction(u"Clear Playlist"_q, this, [this] { _player->playlistClear(); });
}

void SgMediaPlayerWindow::connectPlayerSignals() {
	connect(_player, &SgMpvPlayer::positionChanged, this, [this](double pos) {
		if (!_seeking) {
			_seekBar->setPosition(pos);
			updateTimeLabel();
		}
	});
	connect(_player, &SgMpvPlayer::durationChanged, this, [this](double dur) {
		_seekBar->setDuration(dur);
		updateTimeLabel();
	});
	connect(_player, &SgMpvPlayer::cacheTimeChanged, this, [this](double cacheSec) {
		_seekBar->setCacheTime(cacheSec);
	});
	connect(_player, &SgMpvPlayer::pauseChanged, this, [this](bool paused) {
		_playPauseBtn->setText(paused ? u"▶"_q : u"⏸"_q);
		updateStatusBar();
	});
	connect(_player, &SgMpvPlayer::bufferingChanged, this, [this](bool buffering) {
		if (buffering) {
			_badgeLabel->setText(u"Buffering…"_q);
		} else if (!_player->videoInfoBadge().isEmpty()) {
			_badgeLabel->setText(_player->videoInfoBadge());
		}
		updateStatusBar();
	});
	connect(_player, &SgMpvPlayer::volumeChanged, this, [this](int vol) {
		_volumeSlider->blockSignals(true);
		_volumeSlider->setValue(vol);
		_volumeSlider->blockSignals(false);
	});
	connect(_player, &SgMpvPlayer::muteChanged, this, [this](bool muted) {
		_muteBtn->setText(muted ? u"🔇"_q : u"🔊"_q);
	});
	connect(_player, &SgMpvPlayer::speedChanged, this, [this](double speed) {
		_speedBtn->setText(QString("%1x").arg(speed, 0, 'f', 1));
	});
	connect(_player, &SgMpvPlayer::mediaTitleChanged, this, [this](const QString &title) {
		if (!title.isEmpty()) {
			_titleLabel->setText(title);
			setWindowTitle(title + u" — Somethinggram Player"_q);
		}
	});
	connect(_player, &SgMpvPlayer::videoInfoChanged, this, [this](const QString &badge) {
		if (!badge.isEmpty()) {
			_badgeLabel->setText(badge);
		}
		updateStatusBar();
	});
	connect(_player, &SgMpvPlayer::playlistChanged, this, [this](const QVector<MpvPlaylistItem> &items, int curIdx) {
		_cachedItems = items;
		_cachedCurrentIndex = curIdx;
		rebuildPlaylistView();
	});
	connect(_player, &SgMpvPlayer::tracksChanged, this, [this](const QVector<MpvTrack> &audio, const QVector<MpvTrack> &subs) {
		_audioBtn->setText(audio.isEmpty() ? u"Audio"_q : QString("Audio (%1)").arg(audio.size()));
		_subBtn->setText(subs.isEmpty() ? u"Sub"_q : QString("Sub (%1)").arg(subs.size()));
	});
	connect(_player, &SgMpvPlayer::chaptersChanged, this, [this](const QVector<MpvChapter> &chapters) {
		_chaptersBtn->setText(QString("Ch (%1)").arg(chapters.size()));
		_seekBar->setChapters(chapters);
		updateStatusBar();
	});
	connect(_player, &SgMpvPlayer::chapterIndexChanged, this, [this](int) {
		updateStatusBar();
	});
	connect(_player, &SgMpvPlayer::abLoopChanged, this, [this](double aSec, double bSec) {
		_seekBar->setAbLoop(aSec, bSec);
		updateAbLoopButton();
	});
	connect(_player, &SgMpvPlayer::errorOccurred, this, [this](const QString &) {
		updateFallbackBanner();
	});
}

void SgMediaPlayerWindow::applySomethinggramTheme() {
	const QColor bg = st::windowBg->c;
	const QColor bgOver = st::windowBgOver->c;
	const QColor fg = st::windowFg->c;
	const QColor subFg = st::windowSubTextFg->c;
	const QColor accent = st::windowBgActive->c;
	const QColor border = st::windowSubTextFg->c;

	_seekBar->setColors(
		bgOver,
		QColor(accent.red(), accent.green(), accent.blue(), 90),
		accent,
		fg,
		QColor(255, 193, 7, 180));

	setStyleSheet(QString(
		"QWidget { background-color: %1; color: %2; font-family: 'Segoe UI', sans-serif; font-size: 12px; }"
		"QMenuBar#sgMpvMenuBar { background-color: %1; color: %2; border-bottom: 1px solid %6; padding: 1px 4px; }"
		"QMenuBar#sgMpvMenuBar::item { background: transparent; padding: 3px 9px; border-radius: 4px; }"
		"QMenuBar#sgMpvMenuBar::item:selected { background-color: %7; color: %4; }"
		"QWidget#sgMpvSurface { background-color: #000000; }"
		"QWidget#sgMpvTopBar { background-color: %1; border-bottom: 1px solid %6; }"
		"QWidget#sgMpvBottomBar { background-color: %1; border-top: 1px solid %6; }"
		"QWidget#sgMpvStatusBar { background-color: %3; border-top: 1px solid %6; }"
		"QWidget#sgMpvPlaylistDrawer { background-color: %1; border-left: 1px solid %6; }"
		"QWidget#sgMpvFallback { background-color: %3; border-top: 1px solid %6; }"
		"QLabel { background-color: transparent; }"
		"QLabel#sgMpvTitle { font-size: 13px; font-weight: 600; color: %2; }"
		"QLabel#sgMpvBadge { font-size: 11px; font-weight: 600; color: %4; background-color: %3; border: 1px solid %6; padding: 2px 9px; border-radius: 10px; }"
		"QLabel#sgMpvPlaylistHeader { font-size: 13px; font-weight: 600; color: %2; }"
		"QLabel#sgMpvTime { font-size: 11px; font-weight: 600; color: %5; }"
		"QLabel#sgMpvStatus { font-size: 11px; color: %5; }"
		"QPushButton { background-color: %3; color: %2; border: 1px solid %6; border-radius: 5px; padding: 2px 8px; font-weight: 600; }"
		"QPushButton:hover { background-color: %7; border-color: %4; color: %4; }"
		"QPushButton:pressed { background-color: %4; color: #ffffff; border-color: %4; }"
		"QMenu { background-color: %1; color: %2; border: 1px solid %6; padding: 4px; }"
		"QMenu::item { padding: 5px 22px 5px 12px; border-radius: 4px; }"
		"QMenu::item:selected { background-color: %7; color: %4; }"
		"QMenu::separator { height: 1px; background: %6; margin: 4px 8px; }"
		"QLineEdit { background-color: %3; color: %2; border: 1px solid %6; border-radius: 5px; padding: 4px 8px; }"
		"QLineEdit:focus { border-color: %4; }"
		"QListWidget { background-color: %1; border: 1px solid %6; border-radius: 5px; outline: 0; }"
		"QListWidget::item { padding: 6px 8px; border-radius: 4px; }"
		"QListWidget::item:hover { background-color: %3; }"
		"QListWidget::item:selected { background-color: %7; color: %4; }"
		"QSlider { background: transparent; }"
		"QSlider::groove:horizontal { height: 5px; background: %3; border-radius: 2px; }"
		"QSlider::sub-page:horizontal { background: %4; border-radius: 2px; }"
		"QSlider::handle:horizontal { width: 12px; height: 12px; margin: -4px 0; border-radius: 6px; background: %4; }"
		"QScrollBar:vertical { background: %1; width: 8px; margin: 0; }"
		"QScrollBar::handle:vertical { background: %3; border-radius: 4px; min-height: 24px; }"
		"QScrollBar::handle:vertical:hover { background: %4; }"
		"QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
	).arg(
		ColorHex(bg),
		ColorHex(fg),
		ColorHex(bgOver),
		ColorHex(accent),
		ColorHex(subFg),
		ColorRgba(border, 70),
		ColorRgba(accent, 48)));
}

void SgMediaPlayerWindow::ensureMpvInitialized() {
	if (_player->isInitialized()) {
		_fallbackBanner->hide();
		return;
	}
	if (!_mpvAttempted) {
		_mpvAttempted = true;
		ensurePolished();
		_videoSurface->show();
		const auto wid = _videoSurface->winId();
		if (!_player->initialize(wid)) {
			updateFallbackBanner();
		} else {
			_fallbackBanner->hide();
		}
	}
}

void SgMediaPlayerWindow::updateFallbackBanner() {
	if (!_player->isInitialized()) {
		const auto err = _player->lastError();
		_fallbackLabel->setText(err.isEmpty()
			? u"libmpv-2.dll is not available beside Somethinggram.exe — click Open in External Player."_q
			: u"libmpv unavailable: "_q + err);
		_fallbackBanner->show();
	} else {
		_fallbackBanner->hide();
	}
}

void SgMediaPlayerWindow::openSingleUrl(const QString &url, const QString &title) {
	applySomethinggramTheme();
	_playlistLabel.clear();
	setPlaylistDrawerVisible(false);
	show();
	raise();
	activateWindow();
	ensureMpvInitialized();
	_player->openUrl(url, title, true);
}

void SgMediaPlayerWindow::openPlaylistUrl(const QString &playlistUrlOrLocalPath, const QString &label, bool showDrawer) {
	applySomethinggramTheme();
	_playlistLabel = label;
	setPlaylistDrawerVisible(showDrawer);
	show();
	raise();
	activateWindow();
	ensureMpvInitialized();
	_player->openPlaylistUrl(playlistUrlOrLocalPath, true);
}

void SgMediaPlayerWindow::openPlaylistEntries(const QVector<MpvPlaylistItem> &entries, int startIndex, const QString &label, bool showDrawer) {
	applySomethinggramTheme();
	_playlistLabel = label;
	setPlaylistDrawerVisible(showDrawer);
	show();
	raise();
	activateWindow();
	ensureMpvInitialized();
	_player->openPlaylistEntries(entries, startIndex);
}

void SgMediaPlayerWindow::setPlaylistDrawerVisible(bool visible) {
	_playlistDrawer->setVisible(visible);
	_playlistToggleBtn->setText(visible ? u"Hide List"_q : u"Playlist"_q);
}

bool SgMediaPlayerWindow::isPlaylistDrawerVisible() const {
	return _playlistDrawer && _playlistDrawer->isVisible();
}

void SgMediaPlayerWindow::rebuildPlaylistView() {
	const QString filter = _playlistSearch->text().trimmed();
	_playlistWidget->clear();
	for (int i = 0; i < _cachedItems.size(); ++i) {
		const auto &it = _cachedItems[i];
		if (!filter.isEmpty() && !it.title.contains(filter, Qt::CaseInsensitive)) {
			continue;
		}
		const QString prefix = (i == _cachedCurrentIndex) ? u"▶ "_q : QString("%1. ").arg(i + 1);
		auto *row = new QListWidgetItem(prefix + it.title, _playlistWidget);
		row->setData(Qt::UserRole, i);
		row->setToolTip(it.title);
		if (i == _cachedCurrentIndex) {
			QFont f = row->font();
			f.setBold(true);
			row->setFont(f);
		}
	}
	const QString hdr = _playlistLabel.isEmpty() ? u"Playlist"_q : _playlistLabel;
	_playlistHeaderLabel->setText(QString("%1 (%2)").arg(hdr).arg(_cachedItems.size()));
}

void SgMediaPlayerWindow::removeSelectedPlaylistItems() {
	const auto selected = _playlistWidget->selectedItems();
	if (selected.isEmpty()) {
		return;
	}
	QVector<int> origIndices;
	origIndices.reserve(selected.size());
	for (auto *item : selected) {
		origIndices.append(item->data(Qt::UserRole).toInt());
	}
	// Remove in strictly descending index order so indices never shift under us.
	std::sort(origIndices.begin(), origIndices.end(), std::greater<int>());
	origIndices.erase(std::unique(origIndices.begin(), origIndices.end()), origIndices.end());
	for (int idx : origIndices) {
		_player->playlistRemove(idx);
	}
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV", "Removed " + std::to_string(origIndices.size()) + " playlist item(s) via Delete/Remove");
}

void SgMediaPlayerWindow::updateTimeLabel() {
	_timeLabel->setText(QString("%1 / %2").arg(
		FormatTimeSec(_player->position()),
		FormatTimeSec(_player->duration())));
}

void SgMediaPlayerWindow::updateStatusBar() {
	if (!_statusStateLabel) {
		return;
	}
	if (_player->isBuffering()) {
		_statusStateLabel->setText(u"Buffering..."_q);
	} else if (_player->isPaused()) {
		_statusStateLabel->setText(u"Paused"_q);
	} else if (_player->duration() > 0.0 || !_player->currentUrl().isEmpty()) {
		_statusStateLabel->setText(u"Playing"_q);
	} else {
		_statusStateLabel->setText(u"Ready"_q);
	}

	const auto chs = _player->chapters();
	const int curCh = _player->currentChapter();
	if (!chs.isEmpty() && curCh >= 0 && curCh < chs.size()) {
		_statusChapterLabel->setText(QString("Chapter %1/%2: %3")
			.arg(curCh + 1).arg(chs.size()).arg(chs[curCh].title));
	} else if (!chs.isEmpty()) {
		_statusChapterLabel->setText(QString("%1 Chapters").arg(chs.size()));
	} else {
		_statusChapterLabel->clear();
	}
	_statusCodecLabel->setText(_player->videoInfoBadge());
}

void SgMediaPlayerWindow::populateVideoMenu(QMenu *menu) {
	// Video tracks
	const auto vTracks = _player->videoTracks();
	if (!vTracks.isEmpty()) {
		auto *vtSub = menu->addMenu(QString("Video Tracks (%1)").arg(vTracks.size()));
		auto *offAct = vtSub->addAction(u"Disable Video"_q);
		connect(offAct, &QAction::triggered, this, [this] { _player->setVideoTrack(0); });
		vtSub->addSeparator();
		for (const auto &t : vTracks) {
			auto *act = vtSub->addAction(FormatTrackLabel(t));
			act->setCheckable(true);
			act->setChecked(t.selected);
			connect(act, &QAction::triggered, this, [this, id = t.id] { _player->setVideoTrack(id); });
		}
		menu->addSeparator();
	}

	// Aspect Ratio
	auto *arSub = menu->addMenu(u"Aspect Ratio"_q);
	const QVector<QPair<QString, QString>> ars = {
		{ u"Auto (Source)"_q, u"auto"_q },
		{ u"16:9 Widescreen"_q, u"16:9"_q },
		{ u"4:3 Classic"_q, u"4:3"_q },
		{ u"2.35:1 CinemaScope"_q, u"2.35:1"_q },
		{ u"16:10"_q, u"16:10"_q },
		{ u"Stretch to Window"_q, u"stretch"_q },
	};
	for (const auto &[label, val] : ars) {
		auto *act = arSub->addAction(label);
		act->setCheckable(true);
		act->setChecked(_player->aspectRatio() == val);
		connect(act, &QAction::triggered, this, [this, val] { _player->setAspectRatio(val); });
	}

	// Zoom
	auto *zmSub = menu->addMenu(u"Zoom"_q);
	const QVector<QPair<QString, double>> zooms = {
		{ u"100% (Normal)"_q, 0.0 },
		{ u"110%"_q, 0.1375 },
		{ u"125%"_q, 0.3219 },
		{ u"150%"_q, 0.5850 },
		{ u"200%"_q, 1.0 },
	};
	for (const auto &[label, val] : zooms) {
		auto *act = zmSub->addAction(label);
		act->setCheckable(true);
		act->setChecked(std::abs(_player->videoZoom() - val) < 0.05);
		connect(act, &QAction::triggered, this, [this, val] { _player->setVideoZoom(val); });
	}

	// Rotate
	auto *rotSub = menu->addMenu(u"Rotate"_q);
	for (int deg : { 0, 90, 180, 270 }) {
		auto *act = rotSub->addAction(QString("%1 deg").arg(deg));
		act->setCheckable(true);
		act->setChecked(_player->videoRotate() == deg);
		connect(act, &QAction::triggered, this, [this, deg] { _player->setVideoRotate(deg); });
	}

	auto *deintAct = menu->addAction(u"Deinterlace\tD"_q);
	deintAct->setCheckable(true);
	deintAct->setChecked(_player->isDeinterlace());
	connect(deintAct, &QAction::triggered, this, [this](bool on) { _player->setDeinterlace(on); });

	menu->addSeparator();

	// Hardware Decode
	auto *hwSub = menu->addMenu(u"Hardware Decode (hwdec)"_q);
	for (const QString &mode : { u"auto-safe"_q, u"d3d11va-copy"_q, u"d3d11va"_q, u"no"_q }) {
		auto *act = hwSub->addAction(mode);
		act->setCheckable(true);
		act->setChecked(_player->hwdec() == mode);
		connect(act, &QAction::triggered, this, [this, mode] { _player->setHwdec(mode); });
	}

	// HDR Tone-Mapping
	auto *hdrAct = menu->addAction(u"HDR10/HLG Tone-Mapping"_q);
	hdrAct->setCheckable(true);
	hdrAct->setChecked(_player->hdrToneMapping());
	connect(hdrAct, &QAction::triggered, this, [this](bool on) { _player->setHdrToneMapping(on); });

	// Shaders
	auto *shSub = menu->addMenu(u"Shader Preset"_q);
	const QVector<QPair<QString, QString>> presets = {
		{ u"None (Native)"_q, u"none"_q },
		{ u"Deband"_q, u"deband"_q },
		{ u"Anime4K Fast"_q, u"anime4k-fast"_q },
		{ u"Anime4K HQ"_q, u"anime4k-hq"_q },
	};
	for (const auto &[label, val] : presets) {
		auto *act = shSub->addAction(label);
		act->setCheckable(true);
		act->setChecked(_player->shaderPreset() == val);
		connect(act, &QAction::triggered, this, [this, val] { _player->setShaderPreset(val); });
	}
}

void SgMediaPlayerWindow::populateAudioMenu(QMenu *menu) {
	const auto tracks = _player->audioTracks();
	auto *offAct = menu->addAction(u"Disable Audio"_q);
	connect(offAct, &QAction::triggered, this, [this] { _player->setAudioTrack(0); });
	menu->addSeparator();
	if (tracks.isEmpty()) {
		auto *empty = menu->addAction(u"(No audio tracks reported)"_q);
		empty->setEnabled(false);
	} else {
		for (const auto &t : tracks) {
			auto *act = menu->addAction(FormatTrackLabel(t));
			act->setCheckable(true);
			act->setChecked(t.selected);
			connect(act, &QAction::triggered, this, [this, id = t.id] { _player->setAudioTrack(id); });
		}
	}
	menu->addSeparator();
	menu->addAction(u"Cycle Audio Track\tA"_q, this, [this] { _player->cycleAudioTrack(); });
	menu->addAction(QString("Audio Delay: +100 ms (now %1 ms)").arg(int(std::lround(_player->audioDelay() * 1000.0))), this, [this] {
		_player->setAudioDelay(_player->audioDelay() + 0.1);
	});
	menu->addAction(u"Audio Delay: -100 ms"_q, this, [this] {
		_player->setAudioDelay(_player->audioDelay() - 0.1);
	});
	menu->addAction(u"Reset Audio Delay (0 ms)"_q, this, [this] {
		_player->setAudioDelay(0.0);
	});
}

void SgMediaPlayerWindow::populateSubtitleMenu(QMenu *menu) {
	const auto tracks = _player->subtitleTracks();
	auto *offAct = menu->addAction(u"Disable Subtitles"_q);
	connect(offAct, &QAction::triggered, this, [this] { _player->setSubtitleTrack(0); });
	menu->addSeparator();
	if (tracks.isEmpty()) {
		auto *empty = menu->addAction(u"(No embedded subtitles)"_q);
		empty->setEnabled(false);
	} else {
		for (const auto &t : tracks) {
			auto *act = menu->addAction(FormatTrackLabel(t));
			act->setCheckable(true);
			act->setChecked(t.selected);
			connect(act, &QAction::triggered, this, [this, id = t.id] { _player->setSubtitleTrack(id); });
		}
	}
	menu->addSeparator();
	menu->addAction(u"Cycle Subtitles\tS"_q, this, [this] { _player->cycleSubtitleTrack(); });
	menu->addAction(u"Load External Subtitle (.ass/.srt/.vtt)..."_q, this, [this] {
		const auto path = QFileDialog::getOpenFileName(
			this, u"Load External Subtitle"_q, QString(),
			u"Subtitles (*.ass *.ssa *.srt *.vtt *.sub *.sup);;All Files (*.*)"_q);
		if (!path.isEmpty()) {
			_player->loadExternalSubtitle(path);
		}
	});
	menu->addAction(QString("Subtitle Delay: +100 ms (now %1 ms)").arg(int(std::lround(_player->subDelay() * 1000.0))), this, [this] {
		_player->setSubDelay(_player->subDelay() + 0.1);
	});
	menu->addAction(u"Subtitle Delay: -100 ms"_q, this, [this] {
		_player->setSubDelay(_player->subDelay() - 0.1);
	});
	menu->addAction(u"Reset Subtitle Delay"_q, this, [this] {
		_player->setSubDelay(0.0);
	});
	menu->addSeparator();
	menu->addAction(u"Subtitle Scale +10%"_q, this, [this] { _player->setSubScale(_player->subScale() + 0.1); });
	menu->addAction(u"Subtitle Scale -10%"_q, this, [this] { _player->setSubScale(_player->subScale() - 0.1); });
	menu->addAction(u"Reset Subtitle Scale (100%)"_q, this, [this] { _player->setSubScale(1.0); });
}

void SgMediaPlayerWindow::populateChaptersMenu(QMenu *menu) {
	const auto chs = _player->chapters();
	const int cur = _player->currentChapter();
	if (chs.isEmpty()) {
		auto *empty = menu->addAction(u"(No chapters in current media)"_q);
		empty->setEnabled(false);
		return;
	}
	for (const auto &ch : chs) {
		const QString label = QString("%1. [%2] %3")
			.arg(ch.index + 1)
			.arg(FormatTimeSec(ch.timeSec))
			.arg(ch.title);
		auto *act = menu->addAction(label);
		act->setCheckable(true);
		act->setChecked(ch.index == cur);
		connect(act, &QAction::triggered, this, [this, idx = ch.index] {
			_player->setChapter(idx);
		});
	}
}

void SgMediaPlayerWindow::showVideoMenu() {
	QMenu menu(this);
	populateVideoMenu(&menu);
	menu.exec(_videoBtn->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void SgMediaPlayerWindow::showAudioMenu() {
	QMenu menu(this);
	populateAudioMenu(&menu);
	menu.exec(_audioBtn->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void SgMediaPlayerWindow::showSubtitleMenu() {
	QMenu menu(this);
	populateSubtitleMenu(&menu);
	menu.exec(_subBtn->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void SgMediaPlayerWindow::showChaptersMenu() {
	QMenu menu(this);
	populateChaptersMenu(&menu);
	menu.exec(_chaptersBtn->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void SgMediaPlayerWindow::showSpeedMenu() {
	QMenu menu(this);
	for (double s : { 0.25, 0.5, 0.75, 1.0, 1.25, 1.5, 2.0, 3.0, 4.0 }) {
		auto *act = menu.addAction(QString("%1x").arg(s, 0, 'f', 2));
		act->setCheckable(true);
		act->setChecked(std::abs(_player->speed() - s) < 0.02);
		connect(act, &QAction::triggered, this, [this, s] { _player->setSpeed(s); });
	}
	menu.exec(_speedBtn->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void SgMediaPlayerWindow::showJumpToTimeDialog() {
	bool ok = false;
	const QString input = QInputDialog::getText(
		this,
		u"Jump To Time (MPC-HC)"_q,
		u"Enter timestamp (HH:MM:SS, MM:SS, or seconds):"_q,
		QLineEdit::Normal,
		FormatTimeSec(_player->position()),
		&ok);
	if (!ok || input.trimmed().isEmpty()) {
		return;
	}
	bool parsed = false;
	const double sec = ParseTimeText(input, &parsed);
	if (parsed) {
		_player->seekAbsolute(sec);
	}
}

void SgMediaPlayerWindow::showOpenUrlDialog() {
	bool ok = false;
	const QString url = QInputDialog::getText(
		this,
		u"Open Stream URL"_q,
		u"Enter direct HTTP/HTTPS/RTSP stream URL or local path:"_q,
		QLineEdit::Normal,
		QString(),
		&ok);
	if (ok && !url.trimmed().isEmpty()) {
		openSingleUrl(url.trimmed());
	}
}

void SgMediaPlayerWindow::showMediaInfoDialog() {
	QMessageBox box(this);
	box.setWindowTitle(u"Media Info & Properties"_q);
	box.setIcon(QMessageBox::Information);
	box.setText(_player->getMediaInfoSummary());
	box.exec();
}

void SgMediaPlayerWindow::showPlaylistContextMenu(const QPoint &pos) {
	QMenu menu(this);
	auto *item = _playlistWidget->itemAt(pos);
	if (item) {
		const int origIdx = item->data(Qt::UserRole).toInt();
		menu.addAction(u"Play Item"_q, this, [this, origIdx] { _player->playlistPlayIndex(origIdx); });
		menu.addSeparator();
		menu.addAction(u"Move Up"_q, this, [this, origIdx] {
			if (origIdx > 0) _player->playlistMove(origIdx, origIdx - 1);
		});
		menu.addAction(u"Move Down"_q, this, [this, origIdx] {
			if (origIdx + 1 < _cachedItems.size()) _player->playlistMove(origIdx, origIdx + 1);
		});
		if (origIdx >= 0 && origIdx < _cachedItems.size()) {
			menu.addAction(u"Copy URL / Path"_q, this, [this, url = _cachedItems[origIdx].url] {
				if (auto *cb = QGuiApplication::clipboard()) cb->setText(url);
			});
		}
		menu.addSeparator();
		menu.addAction(u"Remove Selected\tDel"_q, this, [this] { removeSelectedPlaylistItems(); });
	}
	menu.addAction(u"Add File(s)..."_q, this, [this] { addFilesDialog(); });
	menu.addAction(u"Clear Playlist"_q, this, [this] { _player->playlistClear(); });
	menu.exec(_playlistWidget->mapToGlobal(pos));
}

void SgMediaPlayerWindow::addFilesDialog() {
	const auto paths = QFileDialog::getOpenFileNames(
		this, u"Add Media File(s) to Playlist"_q, QString(),
		u"Media Files (*.mp4 *.mkv *.webm *.mov *.avi *.ts *.m3u8 *.m3u *.mp3 *.flac *.opus);;All Files (*.*)"_q);
	if (paths.isEmpty()) {
		return;
	}
	const bool wasEmpty = _cachedItems.isEmpty();
	for (int i = 0; i < paths.size(); ++i) {
		const auto &p = paths[i];
		_player->playlistAdd(p, QFileInfo(p).completeBaseName(), wasEmpty && i == 0);
	}
	setPlaylistDrawerVisible(true);
}

void SgMediaPlayerWindow::openPlaylistFileDialog() {
	const auto path = QFileDialog::getOpenFileName(
		this, u"Open Playlist (M3U / M3U8)"_q, QString(),
		u"Playlists (*.m3u8 *.m3u);;All Files (*.*)"_q);
	if (!path.isEmpty()) {
		openPlaylistUrl(path, QFileInfo(path).completeBaseName(), true);
	}
}

void SgMediaPlayerWindow::handleVideoSingleClick() {
	raise();
	activateWindow();
	setFocus(Qt::MouseFocusReason);
	_singleClickTimer->start();
}

void SgMediaPlayerWindow::handleVideoDoubleClick() {
	_singleClickTimer->stop();
	toggleFullscreenMode();
}

void SgMediaPlayerWindow::handleVideoContextMenu(const QPoint &globalPos) {
	_singleClickTimer->stop();
	QMenu menu(this);
	menu.addAction(_player->isPaused() ? u"Play\tSpace"_q : u"Pause\tSpace"_q, this, [this] { _player->togglePause(); });
	menu.addAction(u"Stop"_q, this, [this] { _player->stop(); });
	menu.addSeparator();

	auto *navSub = menu.addMenu(u"Navigate & Chapters"_q);
	navSub->addAction(u"Previous Chapter\tPgUp"_q, this, [this] { _player->prevChapter(); });
	navSub->addAction(u"Next Chapter\tPgDn"_q, this, [this] { _player->nextChapter(); });
	navSub->addAction(u"Jump To Time...\tCtrl+G"_q, this, [this] { showJumpToTimeDialog(); });
	navSub->addSeparator();
	populateChaptersMenu(navSub);

	auto *audioSub = menu.addMenu(QString("Audio (%1)").arg(_player->audioTracks().size()));
	populateAudioMenu(audioSub);

	auto *subSub = menu.addMenu(QString("Subtitles (%1)").arg(_player->subtitleTracks().size()));
	populateSubtitleMenu(subSub);

	auto *vidSub = menu.addMenu(u"Video & Shaders"_q);
	populateVideoMenu(vidSub);

	auto *speedSub = menu.addMenu(QString("Speed (%1x)").arg(_player->speed(), 0, 'f', 2));
	for (double s : { 0.5, 0.75, 1.0, 1.25, 1.5, 2.0 }) {
		speedSub->addAction(QString("%1x").arg(s, 0, 'f', 2), this, [this, s] { _player->setSpeed(s); });
	}

	menu.addSeparator();
	menu.addAction(u"Toggle Playlist Drawer\tP"_q, this, [this] { setPlaylistDrawerVisible(!isPlaylistDrawerVisible()); });
	menu.addAction(u"Save Screenshot\tCtrl+S"_q, this, [this] { _player->takeScreenshot(); });
	menu.addAction(u"Media Info & Properties\tShift+I"_q, this, [this] { showMediaInfoDialog(); });
	menu.addSeparator();
	menu.addAction(isFullScreen() ? u"Exit Fullscreen\tF"_q : u"Fullscreen\tF"_q, this, [this] { toggleFullscreenMode(); });
	auto *pinAct = menu.addAction(u"Always on Top\tCtrl+T"_q);
	pinAct->setCheckable(true);
	pinAct->setChecked(_alwaysOnTop);
	connect(pinAct, &QAction::triggered, this, [this] { toggleAlwaysOnTop(); });

	menu.exec(globalPos);
}

void SgMediaPlayerWindow::handleVideoMiddleClick() {
	_player->setMute(!_player->isMuted());
}

void SgMediaPlayerWindow::handleVideoWheel(int delta, bool shiftHeld, bool ctrlHeld) {
	const int steps = (delta > 0) ? 1 : -1;
	if (ctrlHeld) {
		_player->seekRelative(steps * 30.0);
		_player->showOsdMessage(QString("Seek %1%2s").arg(steps > 0 ? "+" : "").arg(steps * 30), 900);
	} else if (shiftHeld) {
		_player->seekRelative(steps * 5.0);
		_player->showOsdMessage(QString("Seek %1%2s").arg(steps > 0 ? "+" : "").arg(steps * 5), 900);
	} else {
		_player->setVolume(_player->volume() + steps * 5);
	}
}

void SgMediaPlayerWindow::handleVideoXButton(bool isForward) {
	const double d = isForward ? 10.0 : -10.0;
	_player->seekRelative(d);
	_player->showOsdMessage(isForward ? u"Forward +10s"_q : u"Rewind -10s"_q, 900);
}

void SgMediaPlayerWindow::handleVideoMouseMove() {
	if (isFullScreen()) {
		if (_menuBar) _menuBar->show();
		_topBar->show();
		_bottomBar->show();
		if (_statusBar) _statusBar->show();
		_autoHideTimer->start();
	}
}

void SgMediaPlayerWindow::toggleFullscreenMode() {
	if (isFullScreen()) {
		showNormal();
		if (_menuBar) _menuBar->show();
		_topBar->show();
		_bottomBar->show();
		if (_statusBar) _statusBar->show();
		_autoHideTimer->stop();
	} else {
		showFullScreen();
		_autoHideTimer->start();
	}
}

void SgMediaPlayerWindow::toggleAlwaysOnTop() {
	_alwaysOnTop = !_alwaysOnTop;
	setWindowFlag(Qt::WindowStaysOnTopHint, _alwaysOnTop);
	_pinBtn->setText(_alwaysOnTop ? u"Pinned"_q : u"Pin"_q);
	show();
}

void SgMediaPlayerWindow::openExternalCurrent() {
	const auto target = _player->currentUrl();
	if (!target.isEmpty()) {
		File::OpenUrl(target);
	}
}

void SgMediaPlayerWindow::cycleRepeatMode() {
	const auto cur = _player->repeatMode();
	MpvRepeatMode next = MpvRepeatMode::Off;
	if (cur == MpvRepeatMode::Off) next = MpvRepeatMode::All;
	else if (cur == MpvRepeatMode::All) next = MpvRepeatMode::One;
	_player->setRepeatMode(next);
	_repeatBtn->setText(
		next == MpvRepeatMode::Off ? u"Repeat: Off"_q
		: next == MpvRepeatMode::All ? u"Repeat: All"_q
		: u"Repeat: One"_q);
}

void SgMediaPlayerWindow::updateAbLoopButton() {
	if (_player->abLoopA() >= 0.0 && _player->abLoopB() >= 0.0) {
		_abLoopBtn->setText(u"A-B✓"_q);
	} else if (_player->abLoopA() >= 0.0) {
		_abLoopBtn->setText(u"A→…"_q);
	} else {
		_abLoopBtn->setText(u"A-B"_q);
	}
}

bool SgMediaPlayerWindow::eventFilter(QObject *watched, QEvent *event) {
	if (watched == _playlistWidget && event->type() == QEvent::KeyPress) {
		auto *ke = static_cast<QKeyEvent*>(event);
		if (ke->key() == Qt::Key_Delete || ke->key() == Qt::Key_Backspace) {
			removeSelectedPlaylistItems();
			return true;
		}
		if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
			if (auto *cur = _playlistWidget->currentItem()) {
				_player->playlistPlayIndex(cur->data(Qt::UserRole).toInt());
				return true;
			}
		}
	}
	if (watched == _videoSurface) {
		if (event->type() == QEvent::MouseButtonPress) {
			auto *me = static_cast<QMouseEvent*>(event);
			if (me->button() == Qt::LeftButton) {
				handleVideoSingleClick();
				return true;
			}
			if (me->button() == Qt::RightButton) {
				handleVideoContextMenu(me->globalPosition().toPoint());
				return true;
			}
			if (me->button() == Qt::MiddleButton) {
				handleVideoMiddleClick();
				return true;
			}
		} else if (event->type() == QEvent::MouseButtonDblClick) {
			auto *me = static_cast<QMouseEvent*>(event);
			if (me->button() == Qt::LeftButton) {
				handleVideoDoubleClick();
				return true;
			}
		}
	}
	return QWidget::eventFilter(watched, event);
}

void SgMediaPlayerWindow::closeEvent(QCloseEvent *event) {
	_player->setPaused(true);
	hide();
	event->ignore();
}

void SgMediaPlayerWindow::showEvent(QShowEvent *event) {
	QWidget::showEvent(event);
	ensureMpvInitialized();
}

void SgMediaPlayerWindow::mouseMoveEvent(QMouseEvent *event) {
	handleVideoMouseMove();
	QWidget::mouseMoveEvent(event);
}

void SgMediaPlayerWindow::resizeEvent(QResizeEvent *event) {
	QWidget::resizeEvent(event);
}

void SgMediaPlayerWindow::keyPressEvent(QKeyEvent *event) {
	if (_playlistSearch->hasFocus()) {
		QWidget::keyPressEvent(event);
		return;
	}
	const bool ctrl = event->modifiers().testFlag(Qt::ControlModifier);
	const bool shift = event->modifiers().testFlag(Qt::ShiftModifier);
	const bool alt = event->modifiers().testFlag(Qt::AltModifier);

	if (ctrl && event->key() == Qt::Key_O) { addFilesDialog(); return; }
	if (ctrl && event->key() == Qt::Key_U) { showOpenUrlDialog(); return; }
	if (ctrl && event->key() == Qt::Key_G) { showJumpToTimeDialog(); return; }
	if (ctrl && event->key() == Qt::Key_S) { _player->takeScreenshot(); return; }
	if (ctrl && event->key() == Qt::Key_T) { toggleAlwaysOnTop(); return; }
	if (alt && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) { toggleFullscreenMode(); return; }
	if (shift && event->key() == Qt::Key_I) { showMediaInfoDialog(); return; }

	switch (event->key()) {
	case Qt::Key_Space:
	case Qt::Key_K:
		_player->togglePause();
		return;
	case Qt::Key_Left:
		_player->seekRelative(ctrl ? -30.0 : (shift ? -1.0 : -5.0));
		return;
	case Qt::Key_Right:
		_player->seekRelative(ctrl ? 30.0 : (shift ? 1.0 : 5.0));
		return;
	case Qt::Key_Up:
		_player->setVolume(_player->volume() + 5);
		return;
	case Qt::Key_Down:
		_player->setVolume(_player->volume() - 5);
		return;
	case Qt::Key_PageUp:
		_player->prevChapter();
		return;
	case Qt::Key_PageDown:
		_player->nextChapter();
		return;
	case Qt::Key_F:
		toggleFullscreenMode();
		return;
	case Qt::Key_Escape:
		if (isFullScreen()) {
			toggleFullscreenMode();
			return;
		}
		break;
	case Qt::Key_M:
		_player->setMute(!_player->isMuted());
		return;
	case Qt::Key_A:
		_player->cycleAudioTrack();
		return;
	case Qt::Key_S:
		_player->cycleSubtitleTrack();
		return;
	case Qt::Key_D:
		_player->setDeinterlace(!_player->isDeinterlace());
		return;
	case Qt::Key_I:
		_player->toggleStatsOverlay();
		return;
	case Qt::Key_P:
		setPlaylistDrawerVisible(!isPlaylistDrawerVisible());
		return;
	case Qt::Key_L:
		_player->toggleABLoop();
		return;
	case Qt::Key_BracketLeft:
		_player->setSpeed(_player->speed() - 0.1);
		return;
	case Qt::Key_BracketRight:
		_player->setSpeed(_player->speed() + 0.1);
		return;
	case Qt::Key_Backspace:
		_player->setSpeed(1.0);
		return;
	case Qt::Key_Period:
		_player->frameStep();
		return;
	case Qt::Key_Comma:
		_player->frameBackStep();
		return;
	case Qt::Key_Delete:
		if (_playlistDrawer->isVisible() && !_playlistWidget->selectedItems().isEmpty()) {
			removeSelectedPlaylistItems();
			return;
		}
		break;
	default:
		if (event->key() >= Qt::Key_0 && event->key() <= Qt::Key_9 && !ctrl && !alt) {
			const int digit = event->key() - Qt::Key_0;
			if (_player->duration() > 0.0) {
				_player->seekAbsolute(_player->duration() * (digit / 10.0));
			}
			return;
		}
		break;
	}
	QWidget::keyPressEvent(event);
}

} // namespace Settings
