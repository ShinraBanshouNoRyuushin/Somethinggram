#include "settings/sections/sg_media_player_window.h"

#include "core/file_utilities.h"
#include "styles/palette.h"
#include "styles/style_layers.h"
#include "telestream/tsb_runtime.hpp"

#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QDir>
#include <QtCore/QPointer>
#include <QtCore/QDateTime>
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
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QScrollArea>
#include <QtCore/QProcess>
#include <QtCore/QStandardPaths>
#include <QtGui/QImage>
#include <QtGui/QPixmap>
#include <QtGui/QScreen>
#include <atomic>
#include <map>
#include <thread>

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
	std::function<void(double, const QPoint&)> onHoverTime;
	std::function<void()> onHoverLeave;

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
			if (onHoverTime) {
				onHoverTime(sec, ev->globalPosition().toPoint());
			} else {
				showHoverTooltip(ev->globalPosition().toPoint(), sec);
			}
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
		if (onHoverLeave) {
			onHoverLeave();
		}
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

// Floating MPC-HC / YouTube-style seekbar hover thumbnail preview popup.
class SgThumbPreviewPopup final : public QWidget {
public:
	explicit SgThumbPreviewPopup(QWidget *parent = nullptr)
	: QWidget(parent, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus) {
		setAttribute(Qt::WA_ShowWithoutActivating, true);
		setFixedSize(228, 156);
		auto *lay = new QVBoxLayout(this);
		lay->setContentsMargins(4, 4, 4, 4);
		lay->setSpacing(3);
		_imgLabel = new QLabel(this);
		_imgLabel->setAlignment(Qt::AlignCenter);
		_imgLabel->setFixedSize(220, 124);
		_imgLabel->setStyleSheet(u"background:#111111; border:1px solid #3c3c3c; border-radius:2px; color:#9e9e9e; font-size:11px;"_q);
		_timeLabel = new QLabel(this);
		_timeLabel->setAlignment(Qt::AlignCenter);
		_timeLabel->setStyleSheet(u"color:#eef3fa; font-size:11px; font-weight:600; background:transparent;"_q);
		lay->addWidget(_imgLabel);
		lay->addWidget(_timeLabel);
		setStyleSheet(u"QWidget { background:#1e1e1e; border:1px solid #4a4a4a; border-radius:3px; }"_q);
	}

	void setPreview(const QPixmap &pix, const QString &timeText) {
		if (!pix.isNull()) {
			_imgLabel->setPixmap(pix.scaled(_imgLabel->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
		} else {
			_imgLabel->setPixmap(QPixmap());
			_imgLabel->setText(u"Loading frame..."_q);
		}
		_timeLabel->setText(timeText);
	}

private:
	QLabel *_imgLabel = nullptr;
	QLabel *_timeLabel = nullptr;
};

SgThumbPreviewPopup *gThumbPopup = nullptr;
std::map<int, QPixmap> gThumbCache;
QString gThumbCacheUrl;
QProcess *gThumbProc = nullptr;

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

void OpenPlaylistEntriesInInternalPlayer(const QVector<MpvPlaylistItem> &entries, int startIndex, const QString &label) {
	if (entries.isEmpty()) {
		return;
	}
	auto *win = SgMediaPlayerWindow::instance();
	win->openPlaylistEntries(entries, startIndex, label, true);
}

void AppendPlaylistEntriesInInternalPlayer(const QVector<MpvPlaylistItem> &entries) {
	if (entries.isEmpty()) {
		return;
	}
	auto *win = SgMediaPlayerWindow::instance();
	win->appendPlaylistEntries(entries, true);
}

bool HasInternalPlayerPlaylist() {
	return gPlayerInstance && gPlayerInstance->hasPlaylistItems();
}

// v5.7.9 (#156): Draggable resize divider for Playlist width & Playback Control Bar height
class SgResizeHandle final : public QWidget {
public:
	explicit SgResizeHandle(Qt::Orientation orientation, QWidget *parent = nullptr)
		: QWidget(parent)
		, _orientation(orientation) {
		setObjectName(orientation == Qt::Horizontal ? u"sgMpvResizeH"_q : u"sgMpvResizeV"_q);
		setCursor(orientation == Qt::Horizontal ? Qt::SplitHCursor : Qt::SplitVCursor);
		setMouseTracking(true);
		if (orientation == Qt::Horizontal) {
			setFixedWidth(5);
			setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
		} else {
			setFixedHeight(5);
			setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		}
	}

	std::function<void(int deltaPx)> onDragDelta;
	std::function<void()> onDragFinished;

protected:
	void mousePressEvent(QMouseEvent *event) override {
		if (event->button() == Qt::LeftButton) {
			_dragging = true;
			_lastGlobal = event->globalPosition().toPoint();
			event->accept();
			return;
		}
		QWidget::mousePressEvent(event);
	}

	void mouseMoveEvent(QMouseEvent *event) override {
		if (_dragging) {
			const QPoint cur = event->globalPosition().toPoint();
			const int delta = (_orientation == Qt::Horizontal)
				? (cur.x() - _lastGlobal.x())
				: (cur.y() - _lastGlobal.y());
			if (delta != 0) {
				_lastGlobal = cur;
				if (onDragDelta) onDragDelta(delta);
			}
			event->accept();
			return;
		}
		QWidget::mouseMoveEvent(event);
	}

	void mouseReleaseEvent(QMouseEvent *event) override {
		if (_dragging && event->button() == Qt::LeftButton) {
			_dragging = false;
			if (onDragFinished) onDragFinished();
			event->accept();
			return;
		}
		QWidget::mouseReleaseEvent(event);
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		const QColor bg = st::windowBg->c;
		const QColor line = st::windowSubTextFg->c;
		p.fillRect(rect(), bg);
		QColor accent = line;
		accent.setAlpha(_hovered || _dragging ? 160 : 55);
		p.setPen(Qt::NoPen);
		p.setBrush(accent);
		if (_orientation == Qt::Horizontal) {
			p.drawRect(2, 0, 1, height());
		} else {
			p.drawRect(0, 2, width(), 1);
		}
	}

	void enterEvent(QEnterEvent *event) override {
		_hovered = true;
		update();
		QWidget::enterEvent(event);
	}

	void leaveEvent(QEvent *event) override {
		_hovered = false;
		update();
		QWidget::leaveEvent(event);
	}

private:
	Qt::Orientation _orientation;
	bool _dragging = false;
	bool _hovered = false;
	QPoint _lastGlobal;
};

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
	_autoHideTimer->setInterval(2400);
	connect(_autoHideTimer, &QTimer::timeout, this, [this] {
		if (_isCustomFullscreen) {
			const QPoint gp = QCursor::pos();
			auto cursorOver = [&](QWidget *w) {
				return w && w->isVisible() && QRect(w->mapToGlobal(QPoint(0, 0)), w->size()).contains(gp);
			};
			if (cursorOver(_bottomBar) || cursorOver(_statusBar) || cursorOver(_menuBar) || cursorOver(_fsOscOverlay)) {
				_autoHideTimer->start();
				return;
			}
			if (_fsControlsVisible) {
				_fsControlsVisible = false;
				if (_menuBar) _menuBar->hide();
				if (_bottomBar) _bottomBar->hide();
				if (_statusBar) _statusBar->hide();
			}
		}
		if (_fsOscOverlay && _fsOscOverlay->isVisible()) {
			_fsOscOverlay->hide();
		}
	});

	_cursorHideTimer = new QTimer(this);
	_cursorHideTimer->setSingleShot(true);
	connect(_cursorHideTimer, &QTimer::timeout, this, [this] {
		if (_isCustomFullscreen && TeleStream::TeleStreamRuntime::instance().config().get_runtime().mpv_hide_cursor_fullscreen) {
			hideFullscreenCursor();
		}
	});

	_seekDebounceTimer = new QTimer(this);
	_seekDebounceTimer->setSingleShot(true);
	_seekDebounceTimer->setInterval(75);
	connect(_seekDebounceTimer, &QTimer::timeout, this, [this] {
		if (_pendingSeekSec >= 0.0) {
			const double target = _pendingSeekSec;
			_pendingSeekSec = -1.0;
			_player->seekAbsolute(target);
			updateTimeLabel();
		}
	});

	_thumbDebounceTimer = new QTimer(this);
	_thumbDebounceTimer->setSingleShot(true);
	_thumbDebounceTimer->setInterval(110);
	connect(_thumbDebounceTimer, &QTimer::timeout, this, [this] {
		if (_pendingThumbSec < 0.0) return;
		const auto url = _player->currentUrl();
		if (url.isEmpty()) return;
		if (gThumbCacheUrl != url) {
			gThumbCache.clear();
			gThumbCacheUrl = url;
		}
		const int bucket = std::max(0, int(std::round(_pendingThumbSec / 2.0)) * 2);
		if (gThumbCache.count(bucket)) {
			if (gThumbPopup && gThumbPopup->isVisible()) {
				gThumbPopup->setPreview(gThumbCache[bucket], FormatTimeSec(_pendingThumbSec));
			}
			return;
		}
		const QString tmpJpg = QDir::tempPath() + QString("/sg_thumb_%1.jpg").arg(bucket);
		const double ts = _pendingThumbSec;
		QString ffmpegExe = QStandardPaths::findExecutable(u"ffmpeg"_q);
		if (ffmpegExe.isEmpty()) {
			const QString localFf = QCoreApplication::applicationDirPath() + u"/ffmpeg.exe"_q;
			if (QFileInfo::exists(localFf)) ffmpegExe = localFf;
		}
		if (!ffmpegExe.isEmpty()) {
			if (gThumbProc && gThumbProc->state() != QProcess::NotRunning) {
				gThumbProc->kill();
				gThumbProc->waitForFinished(40);
			}
			if (!gThumbProc) {
				gThumbProc = new QProcess(this);
			}
			disconnect(gThumbProc, nullptr, this, nullptr);
			connect(gThumbProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this, bucket, tmpJpg, ts](int code, QProcess::ExitStatus) {
				if (code == 0 && QFileInfo::exists(tmpJpg)) {
					QPixmap px(tmpJpg);
					if (!px.isNull()) {
						if (gThumbCache.size() > 64) gThumbCache.erase(gThumbCache.begin());
						gThumbCache[bucket] = px;
						if (gThumbPopup && gThumbPopup->isVisible()) {
							gThumbPopup->setPreview(px, FormatTimeSec(ts));
						}
					}
					QFile::remove(tmpJpg);
				}
			});
			gThumbProc->start(ffmpegExe, {
				u"-y"_q, u"-loglevel"_q, u"error"_q,
				u"-ss"_q, QString::number(bucket),
				u"-i"_q, url,
				u"-frames:v"_q, u"1"_q,
				u"-vf"_q, u"scale=220:-2"_q,
				tmpJpg
			});
			return;
		}
		// Zero-dependency in-process libmpv thumbnail extraction (works for local files AND http://127.0.0.1:8080/stream/...)
		static std::atomic<uint64_t> gThumbSeq{0};
		const uint64_t mySeq = ++gThumbSeq;
		QPointer<SgMediaPlayerWindow> self(this);
		std::thread([self, url, bucket, ts, tmpJpg, mySeq]() {
			const bool ok = SgMpvPlayer::extractFrameToJpeg(url, double(bucket), tmpJpg);
			if (!ok || !self || gThumbSeq.load() != mySeq) {
				QFile::remove(tmpJpg);
				return;
			}
			QMetaObject::invokeMethod(self, [self, bucket, ts, tmpJpg, url]() {
				if (!self || gThumbCacheUrl != url) {
					QFile::remove(tmpJpg);
					return;
				}
				QPixmap px(tmpJpg);
				QFile::remove(tmpJpg);
				if (!px.isNull()) {
					if (gThumbCache.size() > 64) gThumbCache.erase(gThumbCache.begin());
					gThumbCache[bucket] = px;
					if (gThumbPopup && gThumbPopup->isVisible()) {
						gThumbPopup->setPreview(px, FormatTimeSec(ts));
					}
				}
			}, Qt::QueuedConnection);
		}).detach();
	});

	_singleClickTimer->setSingleShot(true);
	_singleClickTimer->setInterval(190);
	connect(_singleClickTimer, &QTimer::timeout, this, [this] {
		_player->togglePause();
		_player->showOsdMessage(_player->isPaused() ? u"Paused"_q : u"Playing"_q, 900);
	});

	buildUi();
	buildMenuBar();
	buildFloatingOscOverlay();
	connectPlayerSignals();
	applySomethinggramTheme();

	const auto initCfg = TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	applyUiStyle(QString::fromStdString(initCfg.mpv_ui_style));

	// v5.7.9 (#155): Live MPC-HC status-bar telemetry refresh timer (1s)
	_telemetryTimer = new QTimer(this);
	_telemetryTimer->setInterval(1000);
	connect(_telemetryTimer, &QTimer::timeout, this, [this] {
		if (isVisible() && _player && _player->isInitialized()) {
			updateStatusBar();
		}
	});
	_telemetryTimer->start();

	// v5.7.9 (#150): Restore persistent playlist from previous session
	{
		QVector<MpvPlaylistItem> savedItems;
		int savedIdx = 0;
		if (SgMpvPlayer::loadPersistentPlaylist(&savedItems, &savedIdx) && !savedItems.isEmpty()) {
			_cachedItems = savedItems;
			_cachedCurrentIndex = savedIdx;
			rebuildPlaylistView();
		}
	}

	_nativeMouseFilter = new SgWin32VideoMouseFilter(this, _videoSurface);
	if (qApp) {
		qApp->installNativeEventFilter(_nativeMouseFilter);
		connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
			shutdownForQuit();
		});
	}
}

void SgMediaPlayerWindow::shutdownForQuit() {
	if (_shutdownDone) return;
	_shutdownDone = true;
	TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV_DEEP", "SgMediaPlayerWindow::shutdownForQuit() — releasing timers, overlays, native filter, and libmpv.");
	if (_autoHideTimer) _autoHideTimer->stop();
	if (_cursorHideTimer) _cursorHideTimer->stop();
	if (_seekDebounceTimer) _seekDebounceTimer->stop();
	if (_thumbDebounceTimer) _thumbDebounceTimer->stop();
	if (_singleClickTimer) _singleClickTimer->stop();
	restoreFullscreenCursor();
	if (_fsOscOverlay) {
		_fsOscOverlay->hide();
		_fsOscOverlay->deleteLater();
		_fsOscOverlay = nullptr;
	}
	if (gThumbPopup) {
		gThumbPopup->hide();
		gThumbPopup->deleteLater();
		gThumbPopup = nullptr;
	}
	if (_nativeMouseFilter) {
		if (qApp) {
			qApp->removeNativeEventFilter(_nativeMouseFilter);
		}
		delete _nativeMouseFilter;
		_nativeMouseFilter = nullptr;
	}
	if (_player) {
		_player->shutdown();
	}
	hide();
	if (gPlayerInstance == this) {
		gPlayerInstance = nullptr;
	}
}

SgMediaPlayerWindow::~SgMediaPlayerWindow() {
	shutdownForQuit();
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
	// v5.7.7 (#130): Authentic 1:1 MPC-HC Classic Chrome has no custom 40px top bar; keep hidden
	_topBar->hide();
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
		_pendingSeekSec = sec;
		_seekDebounceTimer->start();
		_timeLabel->setText(QString("%1 / %2").arg(FormatTimeSec(sec), FormatTimeSec(_player->duration())));
	};
	_seekBar->onSeekPreview = [this](double sec) {
		_seeking = true;
		_timeLabel->setText(QString("%1 / %2").arg(FormatTimeSec(sec), FormatTimeSec(_player->duration())));
	};
	_seekBar->onHoverTime = [this](double sec, const QPoint &globalPos) {
		handleSeekHover(sec, globalPos);
	};
	_seekBar->onHoverLeave = [this] {
		handleSeekHoverLeave();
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

	_speedBtn = MakeToolBtn(_bottomBar, u"1.0x"_q, u"Playback Speed ([ / ] / Backspace)"_q, 46);
	_chaptersBtn = MakeToolBtn(_bottomBar, u"Ch (0)"_q, u"Chapters Menu"_q, 66);
	_audioBtn = MakeToolBtn(_bottomBar, u"Audio"_q, u"Audio Tracks & Sync (A)"_q, 78);
	_subBtn = MakeToolBtn(_bottomBar, u"Sub"_q, u"Subtitles & Sync (S)"_q, 66);
	_abLoopBtn = MakeToolBtn(_bottomBar, u"A-B"_q, u"A-B Loop (L)"_q, 42);
	_videoBtn = MakeToolBtn(_bottomBar, u"Video"_q, u"Video Tracks, Aspect, Zoom, Rotate, Hwdec & Shaders"_q, 56);
	_settingsBtn = MakeToolBtn(_bottomBar, u"⚙"_q, u"Player Options & MPV Settings (O)"_q, 34);
	_fullscreenBtn = MakeToolBtn(_bottomBar, u"⛶"_q, u"Fullscreen (F / Double-Click)"_q, 34);

	// v5.7.9 (#153): Restored & fully populated playback control bar
	_barRepeatBtn = MakeToolBtn(_bottomBar, u"🔁"_q, u"Cycle Repeat Mode"_q, 30);
	_barShuffleBtn = MakeToolBtn(_bottomBar, u"🔀"_q, u"Toggle Shuffle"_q, 30);
	_screenshotBtn = MakeToolBtn(_bottomBar, u"📷"_q, u"Take Screenshot"_q, 30);
	_mediaInfoBtn = MakeToolBtn(_bottomBar, u"ℹ"_q, u"Media Info & Properties (Shift+I)"_q, 28);
	auto *plIconBtn = MakeToolBtn(_bottomBar, u"☰"_q, u"Toggle Playlist Drawer (P)"_q, 30);
	connect(plIconBtn, &QPushButton::clicked, this, [this] {
		setPlaylistDrawerVisible(!isPlaylistDrawerVisible());
	});
	connect(_barRepeatBtn, &QPushButton::clicked, this, [this] { cycleRepeatMode(); });
	connect(_barShuffleBtn, &QPushButton::clicked, this, [this] {
		const bool next = !_player->isShuffle();
		_player->setShuffle(next);
		_shuffleBtn->setText(next ? u"Shuffle: On"_q : u"Shuffle"_q);
		_barShuffleBtn->setToolTip(next ? u"Shuffle: On"_q : u"Shuffle: Off"_q);
	});
	connect(_screenshotBtn, &QPushButton::clicked, this, [this] {
		const QString dir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
		const QString path = (dir.isEmpty() ? QDir::tempPath() : dir)
			+ u"/Somethinggram_"_q + QDateTime::currentDateTime().toString(u"yyyyMMdd_HHmmss"_q) + u".png"_q;
		_player->takeScreenshot(path);
		_player->showOsdMessage(u"Screenshot saved"_q, 1200);
	});
	connect(_mediaInfoBtn, &QPushButton::clicked, this, [this] { showMediaInfoDialog(); });

	// Row 1: Primary transport, chapters, frame-step, time, volume, playlist, options, fullscreen
	ctrlRow->addWidget(_playPauseBtn);
	ctrlRow->addWidget(_stopBtn);
	ctrlRow->addSpacing(3);
	ctrlRow->addWidget(_prevBtn);
	ctrlRow->addWidget(_nextBtn);
	ctrlRow->addWidget(_frameBackBtn);
	ctrlRow->addWidget(_frameFwdBtn);
	ctrlRow->addSpacing(6);
	ctrlRow->addWidget(_timeLabel);
	ctrlRow->addStretch(1);
	_volumePctLabel = new QLabel(u"100%"_q, _bottomBar);
	_volumePctLabel->setObjectName(u"sgMpvVolPct"_q);
	_volumePctLabel->setAlignment(Qt::AlignCenter);
	_volumePctLabel->setFixedWidth(40);
	ctrlRow->addWidget(_muteBtn);
	ctrlRow->addWidget(_volumeSlider);
	ctrlRow->addWidget(_volumePctLabel);
	ctrlRow->addSpacing(4);
	ctrlRow->addWidget(plIconBtn);
	ctrlRow->addWidget(_settingsBtn);
	ctrlRow->addWidget(_fullscreenBtn);
	botLay->addLayout(ctrlRow);

	// Row 2: Rich playback controls (Audio, Subtitles, Video/Shaders, Chapters, A-B Loop, Repeat, Shuffle, Screenshot, Speed, Media Info)
	auto *ctrlRow2 = new QHBoxLayout();
	ctrlRow2->setSpacing(4);
	ctrlRow2->addWidget(_audioBtn);
	ctrlRow2->addWidget(_subBtn);
	ctrlRow2->addWidget(_videoBtn);
	ctrlRow2->addWidget(_chaptersBtn);
	ctrlRow2->addWidget(_prevChapterBtn);
	ctrlRow2->addWidget(_nextChapterBtn);
	ctrlRow2->addWidget(_abLoopBtn);
	ctrlRow2->addWidget(_speedBtn);
	ctrlRow2->addStretch(1);
	ctrlRow2->addWidget(_barRepeatBtn);
	ctrlRow2->addWidget(_barShuffleBtn);
	ctrlRow2->addWidget(_screenshotBtn);
	ctrlRow2->addWidget(_mediaInfoBtn);
	botLay->addLayout(ctrlRow2);

	// v5.7.9 (#156): Draggable horizontal border above playback control bar
	const auto szCfg = TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	_bottomBar->setMinimumHeight(56);
	_bottomBar->setMaximumHeight(180);
	_bottomBar->setFixedHeight(std::clamp(szCfg.mpv_control_bar_height, 56, 180));
	_bottomBarResizeHandle = new SgResizeHandle(Qt::Vertical, mainCol);
	_bottomBarResizeHandle->onDragDelta = [this](int dy) {
		if (!_bottomBar) return;
		const int nextH = std::clamp(_bottomBar->height() - dy, 56, 180);
		_bottomBar->setFixedHeight(nextH);
	};
	_bottomBarResizeHandle->onDragFinished = [this] {
		if (!_bottomBar) return;
		auto &rt = TeleStream::TeleStreamRuntime::instance();
		auto c = rt.config().get_runtime();
		c.mpv_control_bar_height = std::clamp(_bottomBar->height(), 56, 180);
		auto _savedCfg = c; std::string _saveErr; rt.config().save_runtime(c, _savedCfg, _saveErr);
		rt.hub().log_module("DEBUG", "UI", "Persisted control bar height=" + std::to_string(c.mpv_control_bar_height));
	};
	mainLayout->addWidget(_bottomBarResizeHandle);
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

	// v5.7.9 (#156): Draggable vertical border between video viewport and Playlist drawer
	_playlistResizeHandle = new SgResizeHandle(Qt::Horizontal, contentRow);
	_playlistResizeHandle->onDragDelta = [this](int dx) {
		if (!_playlistDrawer) return;
		const int nextW = std::clamp(_playlistDrawer->width() - dx, 160, 640);
		_playlistDrawer->setFixedWidth(nextW);
	};
	_playlistResizeHandle->onDragFinished = [this] {
		if (!_playlistDrawer) return;
		auto &rt = TeleStream::TeleStreamRuntime::instance();
		auto c = rt.config().get_runtime();
		c.mpv_playlist_width = std::clamp(_playlistDrawer->width(), 160, 640);
		auto _savedCfg = c; std::string _saveErr; rt.config().save_runtime(c, _savedCfg, _saveErr);
		rt.hub().log_module("DEBUG", "UI", "Persisted playlist drawer width=" + std::to_string(c.mpv_playlist_width));
	};
	root->addWidget(_playlistResizeHandle);
	_playlistResizeHandle->hide();

	// Right collapsible MPC-HC Playlist Drawer
	_playlistDrawer = new QWidget(contentRow);
	_playlistDrawer->setObjectName(u"sgMpvPlaylistDrawer"_q);
	_playlistDrawer->setMinimumWidth(160);
	_playlistDrawer->setMaximumWidth(640);
	_playlistDrawer->setFixedWidth(std::clamp(szCfg.mpv_playlist_width, 160, 640));
	auto *plLay = new QVBoxLayout(_playlistDrawer);
	plLay->setContentsMargins(10, 10, 10, 10);
	plLay->setSpacing(7);

	auto *plHdrRow = new QHBoxLayout();
	plHdrRow->setContentsMargins(2, 0, 0, 0);
	plHdrRow->setSpacing(4);
	_playlistHeaderLabel = new QLabel(u"Playlist"_q, _playlistDrawer);
	_playlistHeaderLabel->setObjectName(u"sgMpvPlaylistHeader"_q);
	_playlistCloseBtn = MakeToolBtn(_playlistDrawer, u"×"_q, u"Hide Playlist (P)"_q, 22);
	_playlistCloseBtn->setFixedSize(22, 20);
	_playlistCloseBtn->setObjectName(u"sgMpvPlaylistClose"_q);
	connect(_playlistCloseBtn, &QPushButton::clicked, this, [this] {
		setPlaylistDrawerVisible(false);
	});
	plHdrRow->addWidget(_playlistHeaderLabel, 1);
	plHdrRow->addWidget(_playlistCloseBtn);
	plLay->addLayout(plHdrRow);

	_playlistSearch = new QLineEdit(_playlistDrawer);
	_playlistSearch->setPlaceholderText(u"Filter playlist..."_q);
	_playlistSearch->setClearButtonEnabled(true);
	_playlistSearch->hide(); // Authentic 1:1 MPC-HC clean playlist dock (filter accessible via Playlist menu)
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
	// v5.7.8 (#138): True 1:1 MPC-HC clean docked playlist — actions live in right-click context menu & top Playlist menu
	_shuffleBtn->hide();
	_repeatBtn->hide();
	_addFileBtn->hide();
	_moveUpBtn->hide();
	_moveDownBtn->hide();
	_removeItemBtn->hide();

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
	connect(_settingsBtn, &QPushButton::clicked, this, [this] { showSettingsDialog(0); });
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
	viewMenu->addAction(u"Maximize (Bordered Fullscreen)"_q, this, [this] {
		if (_isCustomFullscreen) exitFullscreenMode();
		isMaximized() ? showNormal() : showMaximized();
	});
	viewMenu->addAction(u"Fullscreen (Borderless / Exclusive)\tF"_q, this, [this] { toggleFullscreenMode(); });
	viewMenu->addAction(u"Always on Top\tCtrl+T"_q, this, [this] { toggleAlwaysOnTop(); });
	auto *styleSub = viewMenu->addMenu(u"Player UI Style"_q);
	styleSub->addAction(u"MPC-HC Classic (1:1 Chrome)"_q, this, [this] {
		applyUiStyle(u"mpc-hc"_q);
		auto &rt = TeleStream::TeleStreamRuntime::instance();
		auto cfg = rt.config().get_runtime();
		cfg.mpv_ui_style = "mpc-hc";
		tsb::RuntimeSettings saved{}; std::string err;
		rt.config().save_runtime(cfg, saved, err);
	});
	styleSub->addAction(u"MPV Floating OSC HUD (1:1)"_q, this, [this] {
		applyUiStyle(u"mpv"_q);
		auto &rt = TeleStream::TeleStreamRuntime::instance();
		auto cfg = rt.config().get_runtime();
		cfg.mpv_ui_style = "mpv";
		tsb::RuntimeSettings saved{}; std::string err;
		rt.config().save_runtime(cfg, saved, err);
	});
	auto *presetsSub = viewMenu->addMenu(u"Presets"_q);
	presetsSub->addAction(u"Minimal\t1"_q, this, [this] {
		if (_topBar) _topBar->hide();
		if (_statusBar) _statusBar->hide();
	});
	presetsSub->addAction(u"Compact\t2"_q, this, [this] {
		if (_topBar) _topBar->hide();
		if (_bottomBar) _bottomBar->show();
		if (_statusBar) _statusBar->show();
	});
	presetsSub->addAction(u"Normal\t3"_q, this, [this] {
		if (_menuBar) _menuBar->show();
		if (_topBar) _topBar->hide();
		if (_bottomBar) _bottomBar->show();
		if (_statusBar) _statusBar->show();
	});
	viewMenu->addSeparator();
	viewMenu->addAction(u"Media Info && Properties\tShift+I"_q, this, [this] { showMediaInfoDialog(); });
	viewMenu->addAction(u"Toggle MPV Stats Overlay\tI"_q, this, [this] { _player->toggleStatsOverlay(); });
	viewMenu->addSeparator();
	viewMenu->addAction(u"Options... (MPC-HC & MPV Settings)\tO"_q, this, [this] { showSettingsDialog(0); });
	viewMenu->addAction(u"MPV Advanced Options (All)..."_q, this, [this] { showSettingsDialog(3); });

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

	// Help Menu (MPC-HC parity)
	auto *helpMenu = _menuBar->addMenu(u"&Help"_q);
	helpMenu->addAction(u"Player Options & MPV Settings\tO"_q, this, [this] { showSettingsDialog(0); });
	helpMenu->addAction(u"About Somethinggram Media Player"_q, this, [this] {
		QMessageBox::about(this, u"About Somethinggram Media Player"_q,
			u"Somethinggram Media Player (MPC-HC + libmpv Hybrid)\n\n"
			"100% native libmpv engine with full MPC-HC interface, "
			"complete MPV option exposure, instant borderless/exclusive fullscreen, "
			"seekbar thumbnail preview, and selection-ordered playlist playback."_q);
	});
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
	// v5.7.9 (#146): Strictly adhere to Somethinggram's active uploaded color profile theme
	const QColor winBg = st::windowBg->c;
	const QColor winBgOver = st::windowBgOver->c;
	const QColor winFg = st::windowFg->c;
	const QColor subFg = st::windowSubTextFg->c;
	const QColor accent = st::windowBgActive->c;

	const QString bgHex = ColorHex(winBg);
	const QString barHex = ColorHex(winBgOver);
	const QString fgHex = ColorHex(winFg);
	const QString subHex = ColorHex(subFg);
	const QString accHex = ColorHex(accent);
	const QString borderRgba = ColorRgba(subFg, 55);
	const QString btnBg = ColorRgba(winFg, 18);
	const QString btnHover = ColorRgba(accent, 42);
	const QString btnPress = ColorRgba(accent, 75);

	setStyleSheet(QString(
		"SgMediaPlayerWindow { background:%1; color:%3; font-family:'Segoe UI',sans-serif; }"
		"QMenuBar#sgMpvMenuBar { background:%2; color:%3; border-bottom:1px solid %6; font-size:12px; }"
		"QMenuBar#sgMpvMenuBar::item { background:transparent; padding:4px 9px; }"
		"QMenuBar#sgMpvMenuBar::item:selected { background:%5; color:#ffffff; }"
		"QMenu { background:%2; color:%3; border:1px solid %6; padding:3px; }"
		"QMenu::item { padding:5px 22px 5px 14px; }"
		"QMenu::item:selected { background:%5; color:#ffffff; }"
		"QMenu::separator { height:1px; background:%6; margin:4px 6px; }"
		"QWidget#sgMpvTopBar { background:%2; border-bottom:1px solid %6; }"
		"QWidget#sgMpvSurface { background:#000000; }"
		"QWidget#sgMpvBottomBar { background:%2; border-top:1px solid %6; }"
		"QWidget#sgMpvStatusBar { background:%1; border-top:1px solid %6; }"
		"QLabel#sgMpvStatus { color:%4; font-size:11px; }"
		"QWidget#sgMpvPlaylistDrawer { background:%1; border-left:1px solid %6; }"
		"QLabel#sgMpvPlaylistHeader { color:%3; font-size:12px; font-weight:600; }"
		"QLabel#sgMpvTime, QLabel#sgMpvVolPct { color:%3; font-size:11px; font-family:'Consolas','Segoe UI',monospace; }"
		"QListWidget#sgMpvPlaylistList { background:%2; color:%3; border:1px solid %6; outline:0; font-size:12px; }"
		"QListWidget#sgMpvPlaylistList::item { padding:5px 8px; border-bottom:1px solid %6; }"
		"QListWidget#sgMpvPlaylistList::item:selected { background:%5; color:#ffffff; }"
		"QPushButton { background:%7; color:%3; border:1px solid %6; border-radius:3px; padding:2px 6px; font-size:11px; }"
		"QPushButton:hover { background:%8; border-color:%5; }"
		"QPushButton:pressed { background:%9; }"
		"QPushButton#sgMpvPlaylistClose { background:transparent; border:none; font-size:14px; font-weight:600; }"
		"QSlider::groove:horizontal { height:4px; background:%6; border-radius:2px; }"
		"QSlider::sub-page:horizontal { background:%5; border-radius:2px; }"
		"QSlider::handle:horizontal { width:11px; height:11px; margin:-4px 0; border-radius:5px; background:%5; }"
		"QLineEdit { background:%2; color:%3; border:1px solid %6; border-radius:3px; padding:3px 6px; }"
	).arg(bgHex, barHex, fgHex, subHex, accHex, borderRgba, btnBg, btnHover, btnPress));

	if (_fsOscOverlay) {
		_fsOscOverlay->setStyleSheet(QString(
			"QWidget#sgFsOsc { background:%1; border:1px solid %2; border-radius:8px; }"
			"QLabel { color:%3; font-family:'Consolas','Segoe UI',monospace; font-size:12px; background:transparent; }"
			"QPushButton { background:%4; color:%3; border:1px solid %2; border-radius:4px; padding:3px 8px; font-size:12px; }"
			"QPushButton:hover { background:%5; color:#ffffff; }"
		).arg(ColorRgba(winBgOver, 232), ColorRgba(subFg, 90), fgHex, ColorRgba(winFg, 22), accHex));
	}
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

void SgMediaPlayerWindow::bringToForegroundWin32(const char *reason) {
	show();
	raise();
	activateWindow();
#ifdef Q_OS_WIN
	auto forceFocusOnce = [this, reason](const char *stage) {
		if (_shutdownDone || !isVisible()) return;
		HWND hwnd = reinterpret_cast<HWND>(winId());
		if (!hwnd) return;
		HWND fgBefore = ::GetForegroundWindow();
		::AllowSetForegroundWindow(ASFW_ANY);
		if (::IsIconic(hwnd)) {
			::ShowWindow(hwnd, SW_RESTORE);
		}
		DWORD fgTid = fgBefore ? ::GetWindowThreadProcessId(fgBefore, nullptr) : 0;
		DWORD myTid = ::GetCurrentThreadId();
		bool attached = false;
		if (fgTid && fgTid != myTid) {
			attached = (::AttachThreadInput(fgTid, myTid, TRUE) != 0);
		}
		::SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
		if (!_alwaysOnTop) {
			::SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
		}
		::BringWindowToTop(hwnd);
		::SetForegroundWindow(hwnd);
		::SetActiveWindow(hwnd);
		if (attached) {
			::AttachThreadInput(fgTid, myTid, FALSE);
		}
		HWND fgAfter = ::GetForegroundWindow();
		TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"DEBUG", "WIN32_FOCUS",
			std::string("bringToForegroundWin32(") + reason + "/" + stage
			+ ") hwnd=" + std::to_string(reinterpret_cast<uintptr_t>(hwnd))
			+ " fg_before=" + std::to_string(reinterpret_cast<uintptr_t>(fgBefore))
			+ " fg_after=" + std::to_string(reinterpret_cast<uintptr_t>(fgAfter))
			+ " matched=" + std::string(fgAfter == hwnd ? "1" : "0"));
	};
	forceFocusOnce("sync");
	QTimer::singleShot(0, this, [forceFocusOnce] { forceFocusOnce("t0ms"); });
	QTimer::singleShot(120, this, [forceFocusOnce] { forceFocusOnce("t120ms"); });
#else
	Q_UNUSED(reason);
#endif
}

void SgMediaPlayerWindow::buildFloatingOscOverlay() {
	if (_fsOscOverlay) return;
	_fsOscOverlay = new QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
	_fsOscOverlay->setObjectName(u"sgMpvFloatingOsc"_q);
	_fsOscOverlay->setAttribute(Qt::WA_ShowWithoutActivating, true);
	_fsOscOverlay->setAttribute(Qt::WA_TranslucentBackground, false);
	_fsOscOverlay->setStyleSheet(
		u"QWidget#sgMpvFloatingOsc { background-color: rgba(18, 22, 30, 232); border: 1px solid rgba(255, 255, 255, 42); border-radius: 10px; }"
		"QPushButton { background-color: rgba(255, 255, 255, 18); color: #f0f4fa; border: none; border-radius: 5px; padding: 4px 10px; font-weight: 600; }"
		"QPushButton:hover { background-color: rgba(56, 152, 236, 180); color: #ffffff; }"
		"QLabel { color: #e2eaf4; font-family: 'Segoe UI', sans-serif; font-size: 12px; font-weight: 600; background: transparent; }"_q);

	auto *lay = new QHBoxLayout(_fsOscOverlay);
	lay->setContentsMargins(14, 8, 14, 8);
	lay->setSpacing(8);

	auto *btnPrev = new QPushButton(u"|◀"_q, _fsOscOverlay);
	_oscPlayBtn = new QPushButton(u"❚❚"_q, _fsOscOverlay);
	auto *btnNext = new QPushButton(u"▶|"_q, _fsOscOverlay);
	_oscTimeLabel = new QLabel(u"00:00 / 00:00"_q, _fsOscOverlay);
	auto *btnBack = new QPushButton(u"-5s"_q, _fsOscOverlay);
	auto *btnFwd = new QPushButton(u"+5s"_q, _fsOscOverlay);
	_oscFsBtn = new QPushButton(u"⛶"_q, _fsOscOverlay);

	connect(btnPrev, &QPushButton::clicked, this, [this] { _player->playlistPrev(); });
	connect(_oscPlayBtn, &QPushButton::clicked, this, [this] { _player->togglePause(); });
	connect(btnNext, &QPushButton::clicked, this, [this] { _player->playlistNext(); });
	connect(btnBack, &QPushButton::clicked, this, [this] { _player->seekRelative(-5.0); });
	connect(btnFwd, &QPushButton::clicked, this, [this] { _player->seekRelative(5.0); });
	connect(_oscFsBtn, &QPushButton::clicked, this, [this] { toggleFullscreenMode(); });

	lay->addWidget(btnPrev);
	lay->addWidget(_oscPlayBtn);
	lay->addWidget(btnNext);
	lay->addWidget(btnBack);
	lay->addWidget(btnFwd);
	lay->addSpacing(8);
	lay->addWidget(_oscTimeLabel, 1);
	lay->addWidget(_oscFsBtn);

	_fsOscOverlay->setFixedSize(460, 44);
	_fsOscOverlay->hide();
}

void SgMediaPlayerWindow::positionAndShowFloatingOsc() {
	if (!_fsOscOverlay || _shutdownDone) return;
	if (_oscPlayBtn) _oscPlayBtn->setText(_player->isPaused() ? u"▶"_q : u"❚❚"_q);
	if (_oscTimeLabel) {
		_oscTimeLabel->setText(QString("%1 / %2").arg(
			FormatTimeSec(_player->position()),
			FormatTimeSec(_player->duration())));
	}
	QRect targetRect = geometry();
	if (_isCustomFullscreen) {
		if (auto *scr = screen() ? screen() : QGuiApplication::primaryScreen()) {
			targetRect = scr->geometry();
		}
	}
	const int x = targetRect.center().x() - (_fsOscOverlay->width() / 2);
	const int y = targetRect.bottom() - _fsOscOverlay->height() - 28;
	_fsOscOverlay->move(x, y);
	if (!_fsOscOverlay->isVisible()) {
		_fsOscOverlay->show();
	}
	_fsOscOverlay->raise();
}

void SgMediaPlayerWindow::applyUiStyle(const QString &style) {
	_uiStyle = (style == u"mpv"_q) ? u"mpv"_q : u"mpc-hc"_q;
	if (_topBar) _topBar->hide(); // Never show legacy 40px _topBar in either style
	if (!_isCustomFullscreen) {
		const bool isMpv = (_uiStyle == u"mpv"_q);
		if (_menuBar) _menuBar->setVisible(!isMpv);
		if (_bottomBar) _bottomBar->setVisible(!isMpv);
		if (_statusBar) _statusBar->setVisible(!isMpv);
		if (!isMpv && _fsOscOverlay) _fsOscOverlay->hide();
	}
	TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV_DEEP", "Applied player UI style: " + _uiStyle.toUtf8().toStdString());
}

void SgMediaPlayerWindow::openSingleUrl(const QString &url, const QString &title) {
	applySomethinggramTheme();
	_playlistLabel.clear();
	setPlaylistDrawerVisible(false);
	bringToForegroundWin32("openSingleUrl");
	ensureMpvInitialized();
	_player->openUrl(url, title, true);
}

void SgMediaPlayerWindow::openPlaylistUrl(const QString &playlistUrlOrLocalPath, const QString &label, bool showDrawer) {
	applySomethinggramTheme();
	_playlistLabel = label;
	setPlaylistDrawerVisible(showDrawer);
	bringToForegroundWin32("openPlaylistUrl");
	ensureMpvInitialized();
	_player->openPlaylistUrl(playlistUrlOrLocalPath, true);
}

void SgMediaPlayerWindow::openPlaylistEntries(const QVector<MpvPlaylistItem> &entries, int startIndex, const QString &label, bool showDrawer) {
	if (entries.isEmpty()) return;
	applySomethinggramTheme();
	_playlistLabel = label;
	setPlaylistDrawerVisible(showDrawer);
	bringToForegroundWin32("openPlaylistEntries");
	ensureMpvInitialized();
	const bool autoPlay = TeleStream::TeleStreamRuntime::instance().config().get_runtime().mpv_autoplay_on_playlist;
	_player->setAutoPlayOnPlaylist(autoPlay);
	_player->openPlaylistEntries(entries, startIndex);
	if (!autoPlay) {
		_player->setPaused(true);
	}
}

void SgMediaPlayerWindow::setPlaylistDrawerVisible(bool visible) {
	_playlistDrawer->setVisible(visible);
	if (_playlistResizeHandle) _playlistResizeHandle->setVisible(visible && !_isCustomFullscreen);
	_playlistToggleBtn->setText(visible ? u"Hide List"_q : u"Playlist"_q);
}

bool SgMediaPlayerWindow::isPlaylistDrawerVisible() const {
	return _playlistDrawer && _playlistDrawer->isVisible();
}

void SgMediaPlayerWindow::appendPlaylistEntries(const QVector<MpvPlaylistItem> &entries, bool showDrawer) {
	if (entries.isEmpty()) return;
	applySomethinggramTheme();
	if (showDrawer) setPlaylistDrawerVisible(true);
	bringToForegroundWin32("appendPlaylistEntries");
	ensureMpvInitialized();
	_player->appendPlaylistEntries(entries);
	// v5.7.9 (#144): Re-assert focus after Qt/Win32 finishes closing the chat context menu
	QPointer<SgMediaPlayerWindow> self(this);
	QTimer::singleShot(45, this, [self] {
		if (self && self->isVisible()) {
			self->raise();
			self->activateWindow();
			self->bringToForegroundWin32("append_playlist_post_ctx_45ms");
		}
	});
	QTimer::singleShot(160, this, [self] {
		if (self && self->isVisible()) {
			self->raise();
			self->activateWindow();
			self->bringToForegroundWin32("append_playlist_post_ctx_160ms");
		}
	});
}

bool SgMediaPlayerWindow::hasPlaylistItems() const {
	return !_cachedItems.isEmpty() || (_player && !_player->playlist().isEmpty());
}

void SgMediaPlayerWindow::rebuildPlaylistView() {
	const QString filter = _playlistSearch->text().trimmed();
	_playlistWidget->clear();
	for (int i = 0; i < _cachedItems.size(); ++i) {
		const auto &it = _cachedItems[i];
		if (!filter.isEmpty() && !it.title.contains(filter, Qt::CaseInsensitive)) {
			continue;
		}
		// v5.7.8 (#137): Keep playlist item number intact ([1], [2], ...) and display a small playing icon alongside active item
		const QString prefix = (i == _cachedCurrentIndex)
			? QString("▸ [%1] ").arg(i + 1)
			: QString("  [%1] ").arg(i + 1);
		auto *row = new QListWidgetItem(prefix + it.title, _playlistWidget);
		row->setData(Qt::UserRole, i);
		row->setToolTip(it.title);
		if (i == _cachedCurrentIndex) {
			QFont f = row->font();
			f.setBold(true);
			row->setFont(f);
			row->setForeground(QBrush(QColor(0x4D, 0xA6, 0xFF)));
		}
	}
	// v5.7.8 (#136): Authentic MPC-HC header strictly "Playlist" (no duplicate or count numbers)
	_playlistHeaderLabel->setText(u"Playlist"_q);
}

void SgMediaPlayerWindow::removeSelectedPlaylistItems() {
	const auto selected = _playlistWidget->selectedItems();
	if (selected.isEmpty()) {
		return;
	}
	int minRow = _playlistWidget->count();
	QVector<int> origIndices;
	origIndices.reserve(selected.size());
	for (auto *item : selected) {
		minRow = std::min(minRow, _playlistWidget->row(item));
		origIndices.append(item->data(Qt::UserRole).toInt());
	}
	const auto cfg = TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	if (cfg.mpv_playlist_delete_select_prev) {
		_pendingSelectRowAfterDelete = std::max(0, minRow - 1);
	} else {
		_pendingSelectRowAfterDelete = -1;
	}
	std::sort(origIndices.begin(), origIndices.end(), std::greater<int>());
	origIndices.erase(std::unique(origIndices.begin(), origIndices.end()), origIndices.end());
	for (int idx : origIndices) {
		_player->playlistRemove(idx);
	}
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "PLAYLIST", "Removed " + std::to_string(origIndices.size()) + " playlist item(s) (select_prev=" + std::string(cfg.mpv_playlist_delete_select_prev ? "1" : "0") + ")");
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
	const auto stCfg = TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	_statusCodecLabel->setText(_player->getStatusBarTelemetry(
		stCfg.mpv_detailed_stats_status_bar,
		stCfg.mpv_detailed_stats_extended));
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
	// v5.7.9 (#154): Full modeless MediaInfo.dll / ffprobe / libmpv Properties dialog with Copy & Save As
	if (_mediaInfoDlg) {
		_mediaInfoDlg->close();
		_mediaInfoDlg->deleteLater();
		_mediaInfoDlg = nullptr;
	}
	const QColor winBg = st::windowBg->c;
	const QColor winBgOver = st::windowBgOver->c;
	const QColor winFg = st::windowFg->c;
	const QColor subFg = st::windowSubTextFg->c;
	const QColor accent = st::windowBgActive->c;

	_mediaInfoDlg = new QDialog(this, Qt::Window);
	_mediaInfoDlg->setAttribute(Qt::WA_DeleteOnClose, true);
	connect(_mediaInfoDlg, &QObject::destroyed, this, [this] { _mediaInfoDlg = nullptr; });
	_mediaInfoDlg->setWindowTitle(u"Properties — MediaInfo / ffprobe Profile"_q);
	_mediaInfoDlg->resize(760, 560);
	_mediaInfoDlg->setStyleSheet(QString(
		"QDialog { background:%1; color:%3; font-family:'Segoe UI',sans-serif; font-size:12px; }"
		"QTabWidget::pane { border:1px solid %6; background:%2; }"
		"QTabBar::tab { background:%1; color:%4; padding:6px 14px; border:1px solid %6; }"
		"QTabBar::tab:selected { background:%2; color:%3; border-bottom-color:%2; font-weight:600; }"
		"QPlainTextEdit { background:%2; color:%3; border:none; font-family:'Consolas','Courier New',monospace; font-size:12px; padding:8px; }"
		"QPushButton { background:%2; color:%3; border:1px solid %6; border-radius:3px; padding:5px 14px; }"
		"QPushButton:hover { background:%5; color:#ffffff; }"
	).arg(ColorHex(winBg), ColorHex(winBgOver), ColorHex(winFg), ColorHex(subFg), ColorHex(accent), ColorRgba(subFg, 65)));

	auto *lay = new QVBoxLayout(_mediaInfoDlg);
	lay->setContentsMargins(10, 10, 10, 10);
	lay->setSpacing(8);

	auto *tabs = new QTabWidget(_mediaInfoDlg);
	auto *txtDetailed = new QPlainTextEdit(tabs);
	txtDetailed->setReadOnly(true);
	txtDetailed->setPlainText(_player->getDetailedMediaProfile());
	tabs->addTab(txtDetailed, u"MediaInfo / ffprobe"_q);

	auto *txtSummary = new QPlainTextEdit(tabs);
	txtSummary->setReadOnly(true);
	txtSummary->setPlainText(_player->getMediaInfoSummary());
	tabs->addTab(txtSummary, u"Details Summary"_q);
	lay->addWidget(tabs, 1);

	auto *btnRow = new QHBoxLayout();
	auto *btnRefresh = new QPushButton(u"Refresh"_q, _mediaInfoDlg);
	auto *btnCopy = new QPushButton(u"Copy to Clipboard"_q, _mediaInfoDlg);
	auto *btnSave = new QPushButton(u"Save As..."_q, _mediaInfoDlg);
	auto *btnClose = new QPushButton(u"Close"_q, _mediaInfoDlg);
	connect(btnRefresh, &QPushButton::clicked, _mediaInfoDlg, [this, txtDetailed, txtSummary] {
		txtDetailed->setPlainText(_player->getDetailedMediaProfile());
		txtSummary->setPlainText(_player->getMediaInfoSummary());
	});
	connect(btnCopy, &QPushButton::clicked, _mediaInfoDlg, [txtDetailed] {
		QGuiApplication::clipboard()->setText(txtDetailed->toPlainText());
	});
	connect(btnSave, &QPushButton::clicked, _mediaInfoDlg, [this, txtDetailed] {
		const QString dst = QFileDialog::getSaveFileName(
			_mediaInfoDlg, u"Save MediaInfo Profile"_q, u"mediainfo_profile.txt"_q, u"Text Files (*.txt)"_q);
		if (!dst.isEmpty()) {
			QFile f(dst);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				f.write(txtDetailed->toPlainText().toUtf8());
				f.close();
			}
		}
	});
	connect(btnClose, &QPushButton::clicked, _mediaInfoDlg, &QDialog::close);
	btnRow->addWidget(btnRefresh);
	btnRow->addWidget(btnCopy);
	btnRow->addWidget(btnSave);
	btnRow->addStretch(1);
	btnRow->addWidget(btnClose);
	lay->addLayout(btnRow);

	_mediaInfoDlg->show();
	_mediaInfoDlg->raise();
	_mediaInfoDlg->activateWindow();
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
	const auto action = TeleStream::TeleStreamRuntime::instance().config().get_runtime().mpv_double_click_action;
	if (action == "maximize") {
		if (_isCustomFullscreen) exitFullscreenMode();
		isMaximized() ? showNormal() : showMaximized();
	} else if (action == "play_pause" || action == "playpause") {
		_player->togglePause();
	} else {
		toggleFullscreenMode();
	}
}

void SgMediaPlayerWindow::handleVideoContextMenu(const QPoint &globalPos) {
	_singleClickTimer->stop();
	// v5.7.9 (#152): Keep cursor strictly visible while context menu is open in fullscreen
	_contextMenuOpen = true;
	restoreFullscreenCursor();
	if (_cursorHideTimer) _cursorHideTimer->stop();
	QMenu menu(this);
	menu.addAction(_player->isPaused() ? u"Play\tSpace"_q : u"Pause\tSpace"_q, this, [this] { _player->togglePause(); });
	menu.addAction(u"Stop"_q, this, [this] { _player->stop(); });
	menu.addSeparator();

	auto *navSub = menu.addMenu(u"Navigate && Chapters"_q);
	navSub->addAction(u"Previous Chapter\tPgUp"_q, this, [this] { _player->prevChapter(); });
	navSub->addAction(u"Next Chapter\tPgDn"_q, this, [this] { _player->nextChapter(); });
	navSub->addAction(u"Jump To Time...\tCtrl+G"_q, this, [this] { showJumpToTimeDialog(); });
	navSub->addSeparator();
	populateChaptersMenu(navSub);

	auto *audioSub = menu.addMenu(QString("Audio (%1)").arg(_player->audioTracks().size()));
	populateAudioMenu(audioSub);

	auto *subSub = menu.addMenu(QString("Subtitles (%1)").arg(_player->subtitleTracks().size()));
	populateSubtitleMenu(subSub);

	auto *vidSub = menu.addMenu(u"Video && Shaders"_q);
	populateVideoMenu(vidSub);

	auto *speedSub = menu.addMenu(QString("Speed (%1x)").arg(_player->speed(), 0, 'f', 2));
	for (double s : { 0.5, 0.75, 1.0, 1.25, 1.5, 2.0 }) {
		speedSub->addAction(QString("%1x").arg(s, 0, 'f', 2), this, [this, s] { _player->setSpeed(s); });
	}

	menu.addSeparator();
	menu.addAction(u"Toggle Playlist Drawer\tP"_q, this, [this] { setPlaylistDrawerVisible(!isPlaylistDrawerVisible()); });
	menu.addAction(u"Save Screenshot\tCtrl+S"_q, this, [this] { _player->takeScreenshot(); });
	menu.addAction(u"Media Info && Properties\tShift+I"_q, this, [this] { showMediaInfoDialog(); });
	menu.addSeparator();
	menu.addAction(_isCustomFullscreen ? u"Exit Fullscreen\tF"_q : u"Fullscreen\tF"_q, this, [this] { toggleFullscreenMode(); });
	menu.addAction(isMaximized() ? u"Restore Window"_q : u"Maximize (Bordered)"_q, this, [this] {
		if (_isCustomFullscreen) exitFullscreenMode();
		isMaximized() ? showNormal() : showMaximized();
	});
	menu.addAction(u"Options... (Settings && MPV)\tO"_q, this, [this] { showSettingsDialog(0); });
	auto *pinAct = menu.addAction(u"Always on Top\tCtrl+T"_q);
	pinAct->setCheckable(true);
	pinAct->setChecked(_alwaysOnTop);
	connect(pinAct, &QAction::triggered, this, [this] { toggleAlwaysOnTop(); });

	menu.exec(globalPos);
	_contextMenuOpen = false;
	if (_isCustomFullscreen) {
		const auto cfg = TeleStream::TeleStreamRuntime::instance().config().get_runtime();
		if (cfg.mpv_hide_cursor_fullscreen && _cursorHideTimer) {
			_cursorHideTimer->start(std::clamp(cfg.mpv_cursor_hide_delay_ms, 200, 15000));
		}
	}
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

void SgMediaPlayerWindow::hideFullscreenCursor() {
	if (_win32CursorHidden || _contextMenuOpen) return;
	_win32CursorHidden = true;
	setCursor(Qt::BlankCursor);
	if (_videoSurface) _videoSurface->setCursor(Qt::BlankCursor);
#ifdef Q_OS_WIN
	while (ShowCursor(FALSE) >= 0) {}
#endif
}

void SgMediaPlayerWindow::restoreFullscreenCursor() {
	if (!_win32CursorHidden) return;
	_win32CursorHidden = false;
	unsetCursor();
	if (_videoSurface) _videoSurface->unsetCursor();
#ifdef Q_OS_WIN
	while (ShowCursor(TRUE) < 0) {}
#endif
}

void SgMediaPlayerWindow::handleVideoMouseMove() {
	if (_isCustomFullscreen) {
		const QPoint curPos = QCursor::pos();
		if ((curPos - _lastFullscreenCursorPos).manhattanLength() < 4) {
			return;
		}
		_lastFullscreenCursorPos = curPos;
		restoreFullscreenCursor();
		const auto cfg = TeleStream::TeleStreamRuntime::instance().config().get_runtime();
		if (cfg.mpv_fullscreen_show_controls_on_move) {
			// v5.7.9 (#142): Float overlays OVER 100% edge-to-edge video (NEVER shrink _videoSurface / zero black bars)
			const QRect wr = geometry();
			const bool nearBottom = (curPos.y() >= wr.bottom() - 120);
			const bool overOsc = (_fsOscOverlay && _fsOscOverlay->isVisible()
				&& _fsOscOverlay->geometry().adjusted(-14, -18, 14, 18).contains(curPos));
			if (nearBottom || overOsc || !cfg.mpv_fullscreen_instant_hide_overlays) {
				_fsControlsVisible = true;
				positionAndShowFloatingOsc();
				if (!cfg.mpv_fullscreen_instant_hide_overlays) {
					_autoHideTimer->start();
				} else {
					_autoHideTimer->stop();
				}
			} else if (cfg.mpv_fullscreen_instant_hide_overlays) {
				// Immediate 0ms hide when cursor leaves overlay zone
				_fsControlsVisible = false;
				if (_fsOscOverlay && _fsOscOverlay->isVisible()) {
					_fsOscOverlay->hide();
				}
			}
		}
		if (cfg.mpv_hide_cursor_fullscreen && _cursorHideTimer && !_contextMenuOpen) {
			_cursorHideTimer->start(std::clamp(cfg.mpv_cursor_hide_delay_ms, 200, 15000));
		}
	} else if (_uiStyle == u"mpv"_q) {
		positionAndShowFloatingOsc();
		_autoHideTimer->start();
	}
}

void SgMediaPlayerWindow::enterFullscreenMode() {
	if (_isCustomFullscreen) return;
	_isCustomFullscreen = true;
	_fsControlsVisible = false;
	_lastFullscreenCursorPos = QCursor::pos();
	_preFsMaximized = isMaximized();
	_preFsGeometry = normalGeometry().isValid() ? normalGeometry() : geometry();
	_preFsPlaylistVisible = _playlistDrawer && _playlistDrawer->isVisible();

	// Instant 0ms chrome hide for true fullscreen
	if (_menuBar) _menuBar->hide();
	if (_topBar) _topBar->hide();
	if (_bottomBar) _bottomBar->hide();
	if (_statusBar) _statusBar->hide();
	if (_playlistDrawer) _playlistDrawer->hide();
	if (_playlistResizeHandle) _playlistResizeHandle->hide();
	if (_bottomBarResizeHandle) _bottomBarResizeHandle->hide();
	_autoHideTimer->stop();

	const auto cfg = TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	const bool isExclusive = (cfg.mpv_fullscreen_mode == "exclusive");
	_player->setExclusiveFullscreenHint(isExclusive);

#ifdef Q_OS_WIN
	HWND hwnd = reinterpret_cast<HWND>(winId());
	if (hwnd) {
		_preFsWinStyle = static_cast<quintptr>(GetWindowLongPtrW(hwnd, GWL_STYLE));
		_preFsWinExStyle = static_cast<quintptr>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
		MONITORINFO mi{};
		mi.cbSize = sizeof(mi);
		HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
		if (GetMonitorInfoW(mon, &mi)) {
			const LONG_PTR fsStyle = static_cast<LONG_PTR>(_preFsWinStyle)
				& ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU);
			SetWindowLongPtrW(hwnd, GWL_STYLE, fsStyle | WS_POPUP);
			const LONG_PTR fsExStyle = static_cast<LONG_PTR>(_preFsWinExStyle)
				& ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);
			SetWindowLongPtrW(hwnd, GWL_EXSTYLE, fsExStyle);
			SetWindowPos(
				hwnd,
				HWND_TOPMOST,
				mi.rcMonitor.left,
				mi.rcMonitor.top,
				mi.rcMonitor.right - mi.rcMonitor.left,
				mi.rcMonitor.bottom - mi.rcMonitor.top,
				SWP_FRAMECHANGED | SWP_SHOWWINDOW);
			if (!isExclusive && !_alwaysOnTop) {
				SetWindowPos(
					hwnd,
					HWND_NOTOPMOST,
					mi.rcMonitor.left,
					mi.rcMonitor.top,
					mi.rcMonitor.right - mi.rcMonitor.left,
					mi.rcMonitor.bottom - mi.rcMonitor.top,
					SWP_NOACTIVATE | SWP_SHOWWINDOW);
			}
			SetForegroundWindow(hwnd);
			if (auto *scr = screen() ? screen() : QGuiApplication::primaryScreen()) {
				setGeometry(scr->geometry());
			}
			update();
		} else {
			showFullScreen();
		}
	} else {
		showFullScreen();
	}
#else
	showFullScreen();
#endif

	if (_fsOscOverlay) _fsOscOverlay->hide();
	if (cfg.mpv_hide_cursor_fullscreen) {
		hideFullscreenCursor();
	}
	TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "FULLSCREEN",
		"Entered fullscreen (mode=" + cfg.mpv_fullscreen_mode
		+ ", geom=" + std::to_string(width()) + "x" + std::to_string(height()) + ").");
}

void SgMediaPlayerWindow::exitFullscreenMode() {
	if (!_isCustomFullscreen) return;
	_isCustomFullscreen = false;
	_fsControlsVisible = false;
	if (_cursorHideTimer) _cursorHideTimer->stop();
	_autoHideTimer->stop();
	restoreFullscreenCursor();
	_player->setExclusiveFullscreenHint(false);

#ifdef Q_OS_WIN
	HWND hwnd = reinterpret_cast<HWND>(winId());
	if (hwnd && _preFsWinStyle != 0) {
		SetWindowLongPtrW(hwnd, GWL_STYLE, static_cast<LONG_PTR>(_preFsWinStyle));
		SetWindowLongPtrW(hwnd, GWL_EXSTYLE, static_cast<LONG_PTR>(_preFsWinExStyle));
		SetWindowPos(
			hwnd,
			_alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
			_preFsGeometry.x(),
			_preFsGeometry.y(),
			std::max(720, _preFsGeometry.width()),
			std::max(420, _preFsGeometry.height()),
			SWP_FRAMECHANGED | SWP_SHOWWINDOW);
		if (_preFsMaximized) {
			showMaximized();
		}
	} else {
		_preFsMaximized ? showMaximized() : showNormal();
	}
#else
	_preFsMaximized ? showMaximized() : showNormal();
#endif

	if (_fsOscOverlay) _fsOscOverlay->hide();
	const bool isMpv = (_uiStyle == u"mpv"_q);
	if (_menuBar) _menuBar->setVisible(!isMpv);
	if (_topBar) _topBar->hide();
	if (_bottomBar) _bottomBar->setVisible(!isMpv);
	if (_statusBar) _statusBar->setVisible(!isMpv);
	if (_playlistDrawer && _preFsPlaylistVisible) _playlistDrawer->show();
	if (_playlistResizeHandle && _preFsPlaylistVisible) _playlistResizeHandle->show();
	if (_bottomBarResizeHandle) _bottomBarResizeHandle->setVisible(!isMpv);
	TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "FULLSCREEN", "Exited fullscreen cleanly (ui_style=" + _uiStyle.toUtf8().toStdString() + ").");
}

void SgMediaPlayerWindow::toggleFullscreenMode() {
	if (_isCustomFullscreen || isFullScreen()) {
		exitFullscreenMode();
	} else {
		enterFullscreenMode();
	}
}

void SgMediaPlayerWindow::toggleAlwaysOnTop() {
	_alwaysOnTop = !_alwaysOnTop;
	_pinBtn->setText(_alwaysOnTop ? u"Pinned"_q : u"Pin"_q);
#ifdef Q_OS_WIN
	// Direct Win32 SetWindowPos avoids Qt::setWindowFlag() recreating child HWNDs (fixes 0xC0000005 sgMpvTopBarWindow crash)
	HWND hwnd = reinterpret_cast<HWND>(winId());
	if (hwnd) {
		SetWindowPos(
			hwnd,
			_alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
			0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	}
#else
	setWindowFlag(Qt::WindowStaysOnTopHint, _alwaysOnTop);
	show();
#endif
}

void SgMediaPlayerWindow::handleSeekHover(double sec, const QPoint &globalPos) {
	const auto cfg = TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	if (!cfg.mpv_seekbar_thumbnails) {
		QToolTip::showText(globalPos + QPoint(0, -34), FormatTimeSec(sec), _seekBar);
		return;
	}
	if (!gThumbPopup) {
		gThumbPopup = new SgThumbPreviewPopup(nullptr);
	}
	const int bucket = std::max(0, int(std::round(sec / 2.0)) * 2);
	QPixmap cached;
	if (gThumbCacheUrl == _player->currentUrl() && gThumbCache.count(bucket)) {
		cached = gThumbCache[bucket];
	}
	gThumbPopup->setPreview(cached, FormatTimeSec(sec));
	int px = globalPos.x() - gThumbPopup->width() / 2;
	int py = _seekBar->mapToGlobal(QPoint(0, 0)).y() - gThumbPopup->height() - 8;
	if (auto *scr = QGuiApplication::screenAt(globalPos)) {
		const QRect sg = scr->availableGeometry();
		px = std::clamp(px, sg.left() + 4, sg.right() - gThumbPopup->width() - 4);
		py = std::max(sg.top() + 4, py);
	}
	gThumbPopup->move(px, py);
	if (!gThumbPopup->isVisible()) gThumbPopup->show();

	_pendingThumbSec = sec;
	_pendingThumbPos = globalPos;
	if (_thumbDebounceTimer) _thumbDebounceTimer->start();
}

void SgMediaPlayerWindow::handleSeekHoverLeave() {
	_pendingThumbSec = -1.0;
	if (_thumbDebounceTimer) _thumbDebounceTimer->stop();
	if (gThumbPopup) gThumbPopup->hide();
}

void SgMediaPlayerWindow::showSettingsDialog(int initialPage) {
	// v5.7.9 (#147, #148, #146): Modeless, non-Always-on-Top by default, Somethinggram-themed,
	// 22 distinct 1:1 clsid2/mpc-hc Options tree pages wired to libmpv & config.
	if (_optionsDlg) {
		_optionsDlg->raise();
		_optionsDlg->activateWindow();
		return;
	}
	auto &rt = TeleStream::TeleStreamRuntime::instance();
	auto cfg = rt.config().get_runtime();

	Qt::WindowFlags flags = Qt::Window | Qt::WindowTitleHint | Qt::WindowCloseButtonHint;
	if (cfg.mpv_options_always_on_top) {
		flags |= Qt::WindowStaysOnTopHint;
	}
	_optionsDlg = new QDialog(nullptr, flags);
	_optionsDlg->setAttribute(Qt::WA_DeleteOnClose, true);
	connect(_optionsDlg, &QObject::destroyed, this, [this] { _optionsDlg = nullptr; });
	_optionsDlg->setWindowTitle(u"Options — Somethinggram Player"_q);
	_optionsDlg->resize(880, 590);

	// #146: Strict active Somethinggram uploaded theme
	const QColor winBg = st::windowBg->c;
	const QColor winBgOver = st::windowBgOver->c;
	const QColor winFg = st::windowFg->c;
	const QColor subFg = st::windowSubTextFg->c;
	const QColor accent = st::windowBgActive->c;
	_optionsDlg->setStyleSheet(QString(
		"QDialog { background:%1; color:%3; font-family:'Segoe UI',sans-serif; font-size:12px; }"
		"QLabel, QCheckBox, QRadioButton { color:%3; background:transparent; }"
		"QTreeWidget { background:%2; color:%3; border:1px solid %6; outline:0; }"
		"QTreeWidget::item { padding:3px 6px; }"
		"QTreeWidget::item:selected { background:%5; color:#ffffff; }"
		"QFrame#sgOptPane { background:%2; border:1px solid %6; }"
		"QLabel#sgOptHeader { background:%1; color:%3; font-weight:600; font-size:12px; padding:6px 10px; border-bottom:1px solid %6; }"
		"QTableWidget, QLineEdit, QComboBox, QSpinBox, QPlainTextEdit { background:%1; color:%3; border:1px solid %6; border-radius:2px; padding:3px 6px; }"
		"QHeaderView::section { background:%2; color:%3; border:1px solid %6; padding:4px; }"
		"QPushButton { background:%2; color:%3; border:1px solid %6; border-radius:3px; padding:4px 16px; min-width:68px; }"
		"QPushButton:hover { background:%5; color:#ffffff; }"
		"QGroupBox { border:1px solid %6; margin-top:8px; padding-top:10px; color:%3; }"
		"QGroupBox::title { subcontrol-origin:margin; left:8px; padding:0 4px; }"
	).arg(ColorHex(winBg), ColorHex(winBgOver), ColorHex(winFg), ColorHex(subFg), ColorHex(accent), ColorRgba(subFg, 65)));

	auto *mainV = new QVBoxLayout(_optionsDlg);
	mainV->setContentsMargins(10, 10, 10, 10);
	mainV->setSpacing(8);

	auto *split = new QSplitter(Qt::Horizontal, _optionsDlg);

	auto *tree = new QTreeWidget(split);
	tree->setHeaderHidden(true);
	tree->setFixedWidth(205);
	tree->setIndentation(14);

	auto addNode = [](QTreeWidgetItem *parent, const QString &label, int pageIdx) -> QTreeWidgetItem* {
		auto *it = new QTreeWidgetItem(parent, { label });
		it->setData(0, Qt::UserRole, pageIdx);
		return it;
	};
	auto addRoot = [tree](const QString &label, int pageIdx) -> QTreeWidgetItem* {
		auto *it = new QTreeWidgetItem(tree, { label });
		it->setData(0, Qt::UserRole, pageIdx);
		return it;
	};

	auto *itPlayer     = addRoot(u"Player"_q, 0);
	/* 1 */ addNode(itPlayer, u"Toolbar"_q, 1);
	/* 2 */ addNode(itPlayer, u"User Interface"_q, 2);
	/* 3 */ addNode(itPlayer, u"Formats"_q, 3);
	/* 4 */ addNode(itPlayer, u"Keys"_q, 4);
	/* 5 */ addNode(itPlayer, u"Mouse"_q, 5);
	/* 6 */ addNode(itPlayer, u"Logo"_q, 6);

	auto *itPlayback   = addRoot(u"Playback"_q, 7);
	/* 8 */ addNode(itPlayback, u"Output"_q, 8);
	/* 9 */ addNode(itPlayback, u"Shaders"_q, 9);
	/* 10 */ addNode(itPlayback, u"Fullscreen"_q, 10);
	/* 11 */ addNode(itPlayback, u"Capture"_q, 11);

	auto *itInternal   = addRoot(u"Internal Filters"_q, 12);
	/* 13 */ addNode(itInternal, u"Audio Switcher"_q, 13);
	/* 14 */ addNode(itInternal, u"Audio Renderer"_q, 14);

	/* 15 */ addRoot(u"External Filters"_q, 15);

	auto *itSubtitles  = addRoot(u"Subtitles"_q, 16);
	/* 17 */ addNode(itSubtitles, u"Default Style"_q, 17);
	/* 18 */ addNode(itSubtitles, u"Misc"_q, 18);

	/* 19 */ addRoot(u"Tweaks"_q, 19);
	/* 20 */ addRoot(u"Miscellaneous"_q, 20);
	/* 21 */ addRoot(u"Advanced"_q, 21);
	tree->expandAll();

	auto *rightFrame = new QFrame(split);
	rightFrame->setObjectName(u"sgOptPane"_q);
	auto *rightV = new QVBoxLayout(rightFrame);
	rightV->setContentsMargins(0, 0, 0, 0);
	rightV->setSpacing(0);
	auto *headerLbl = new QLabel(u"Player"_q, rightFrame);
	headerLbl->setObjectName(u"sgOptHeader"_q);
	rightV->addWidget(headerLbl);

	auto *pages = new QStackedWidget(rightFrame);
	rightV->addWidget(pages, 1);

	auto makeFormPage = [pages]() -> std::pair<QWidget*, QFormLayout*> {
		auto *w = new QWidget(pages);
		auto *f = new QFormLayout(w);
		f->setContentsMargins(14, 12, 14, 12);
		f->setSpacing(8);
		pages->addWidget(w);
		return { w, f };
	};

	// Page 0: Player (PPagePlayer)
	auto [p0, f0] = makeFormPage();
	auto *cbAutoPlay = new QCheckBox(u"Auto-play on playlist creation or new file addition"_q, p0);
	cbAutoPlay->setChecked(cfg.mpv_autoplay_on_playlist);
	auto *cbRememberPos = new QCheckBox(u"Remember file position"_q, p0);
	cbRememberPos->setChecked(cfg.mpv_remember_position);
	auto *cbAutoAdv = new QCheckBox(u"Auto-advance to next playlist item"_q, p0);
	cbAutoAdv->setChecked(cfg.mpv_auto_advance);
	auto *cbDelSelPrev = new QCheckBox(u"Select previous playlist item after deleting an item"_q, p0);
	cbDelSelPrev->setChecked(cfg.mpv_playlist_delete_select_prev);
	auto *cbOptOnTop = new QCheckBox(u"Keep Options window always on top"_q, p0);
	cbOptOnTop->setChecked(cfg.mpv_options_always_on_top);
	auto *cbDetailedStatus = new QCheckBox(u"Show detailed media telemetry in status bar (bitrate, codec, FPS)"_q, p0);
	cbDetailedStatus->setChecked(cfg.mpv_detailed_stats_status_bar);
	auto *cbExtendedStatus = new QCheckBox(u"Show extended telemetry in status bar (HWDec, pixfmt, drops, cache, A/V sync)"_q, p0);
	cbExtendedStatus->setChecked(cfg.mpv_detailed_stats_extended);
	f0->addRow(cbAutoPlay);
	f0->addRow(cbRememberPos);
	f0->addRow(cbAutoAdv);
	f0->addRow(cbDelSelPrev);
	f0->addRow(cbOptOnTop);
	f0->addRow(cbDetailedStatus);
	f0->addRow(cbExtendedStatus);

	// Page 1: Toolbar (PPagePlayer Toolbar)
	auto [p1, f1] = makeFormPage();
	auto *spCtrlH = new QSpinBox(p1);
	spCtrlH->setRange(56, 180);
	spCtrlH->setSuffix(u" px"_q);
	spCtrlH->setValue(std::clamp(cfg.mpv_control_bar_height, 56, 180));
	auto *spPlW = new QSpinBox(p1);
	spPlW->setRange(160, 640);
	spPlW->setSuffix(u" px"_q);
	spPlW->setValue(std::clamp(cfg.mpv_playlist_width, 160, 640));
	f1->addRow(u"Playback Control Bar Height (draggable):"_q, spCtrlH);
	f1->addRow(u"Playlist Drawer Width (draggable):"_q, spPlW);
	f1->addRow(new QLabel(u"Tip: Drag the horizontal border above the playback bar or the vertical border beside the playlist to resize live."_q, p1));

	// Page 2: User Interface (PPageTheme)
	auto [p2, f2] = makeFormPage();
	auto *cmbStyle = new QComboBox(p2);
	cmbStyle->addItem(u"MPC-HC Classic (Somethinggram Active Theme)"_q, u"mpc-hc"_q);
	cmbStyle->addItem(u"MPV Minimal Floating OSC"_q, u"mpv"_q);
	cmbStyle->setCurrentIndex(cfg.mpv_ui_style == "mpv" ? 1 : 0);
	auto *cbSeekThumb = new QCheckBox(u"Show fast hover video frame thumbnail on seekbar"_q, p2);
	cbSeekThumb->setChecked(cfg.mpv_seekbar_thumbnails);
	auto *cbFastSeek = new QCheckBox(u"Fast seek (snap to nearest keyframe)"_q, p2);
	cbFastSeek->setChecked(cfg.mpv_fast_seek_keyframes);
	f2->addRow(u"Interface Layout:"_q, cmbStyle);
	f2->addRow(cbSeekThumb);
	f2->addRow(cbFastSeek);
	f2->addRow(new QLabel(u"Color Palette: Strictly synchronized with Somethinggram's active uploaded color profile theme."_q, p2));

	// Page 3: Formats (PPageFormats)
	auto [p3, f3] = makeFormPage();
	f3->addRow(new QLabel(u"Supported Container & Stream Formats (libmpv / FFmpeg):"_q, p3));
	auto *fmtList = new QPlainTextEdit(p3);
	fmtList->setReadOnly(true);
	fmtList->setPlainText(u"Video: .mp4, .mkv, .webm, .avi, .mov, .ts, .m2ts, .flv, .wmv, .ogv, .3gp\nAudio: .mp3, .flac, .aac, .m4a, .opus, .ogg, .wav, .alac, .ac3, .dts\nPlaylists & Streams: .m3u, .m3u8, HTTP/HTTPS, Somethinggram 127.0.0.1 Loopback Streams"_q);
	f3->addRow(fmtList);

	// Page 4: Keys (PPageAccelTbl)
	auto *p4 = new QWidget(pages);
	auto *v4 = new QVBoxLayout(p4);
	v4->setContentsMargins(12, 10, 12, 10);
	auto *keyTbl = new QTableWidget(p4);
	keyTbl->setColumnCount(2);
	keyTbl->setHorizontalHeaderLabels({ u"Command"_q, u"Key / Shortcut"_q });
	keyTbl->horizontalHeader()->setStretchLastSection(true);
	keyTbl->verticalHeader()->setVisible(false);
	keyTbl->setEditTriggers(QAbstractItemView::NoEditTriggers);
	const QList<QPair<QString, QString>> keyRows = {
		{ u"Play / Pause"_q, u"Space / Left Click"_q },
		{ u"Toggle Fullscreen"_q, u"F / Alt+Enter / Double-Click"_q },
		{ u"Exit Fullscreen"_q, u"Escape"_q },
		{ u"Toggle Playlist Drawer"_q, u"P"_q },
		{ u"Delete Selected Playlist Item(s)"_q, u"Delete"_q },
		{ u"Media Info & Properties (MediaInfo/ffprobe)"_q, u"Shift+I"_q },
		{ u"Player Options"_q, u"O"_q },
		{ u"Seek Backward / Forward 5s"_q, u"Left / Right"_q },
		{ u"Frame Step Backward / Forward"_q, u", / ."_q },
		{ u"Previous / Next Chapter"_q, u"PgUp / PgDn"_q },
		{ u"Playback Speed - / + / Reset"_q, u"[ / ] / Backspace"_q },
		{ u"Volume Up / Down / Mute"_q, u"Up / Down / M / Wheel"_q },
		{ u"Cycle Audio / Subtitle Track"_q, u"A / S"_q },
		{ u"Toggle A-B Loop"_q, u"L"_q },
		{ u"Always on Top"_q, u"Ctrl+T"_q },
	};
	keyTbl->setRowCount(keyRows.size());
	for (int r = 0; r < keyRows.size(); ++r) {
		keyTbl->setItem(r, 0, new QTableWidgetItem(keyRows[r].first));
		keyTbl->setItem(r, 1, new QTableWidgetItem(keyRows[r].second));
	}
	v4->addWidget(keyTbl, 1);
	pages->addWidget(p4);

	// Page 5: Mouse (PPageMouse)
	auto [p5, f5] = makeFormPage();
	auto *cmbDblClick = new QComboBox(p5);
	cmbDblClick->addItem(u"Toggle Fullscreen"_q, u"fullscreen"_q);
	cmbDblClick->addItem(u"Maximize Window"_q, u"maximize"_q);
	cmbDblClick->addItem(u"Play / Pause"_q, u"play_pause"_q);
	cmbDblClick->setCurrentIndex(
		cfg.mpv_double_click_action == "maximize" ? 1
		: ((cfg.mpv_double_click_action == "play_pause" || cfg.mpv_double_click_action == "playpause") ? 2 : 0));
	f5->addRow(u"Left Double-Click on Video:"_q, cmbDblClick);
	f5->addRow(u"Left Single-Click:"_q, new QLabel(u"Play / Pause"_q, p5));
	f5->addRow(u"Middle Click:"_q, new QLabel(u"Mute / Unmute"_q, p5));
	f5->addRow(u"Mouse Wheel:"_q, new QLabel(u"Volume (Shift+Wheel: Seek, Ctrl+Wheel: Zoom)"_q, p5));
	f5->addRow(u"Right Click:"_q, new QLabel(u"Context Menu (Cursor stays visible in fullscreen)"_q, p5));

	// Page 6: Logo (PPageLogo)
	auto [p6, f6] = makeFormPage();
	auto *cmbLogo = new QComboBox(p6);
	cmbLogo->addItem(u"Somethinggram Internal Emblem (Default)"_q);
	cmbLogo->addItem(u"Minimal Solid Black"_q);
	f6->addRow(u"Idle Surface Logo:"_q, cmbLogo);

	// Page 7: Playback (PPagePlayback)
	auto [p7, f7] = makeFormPage();
	auto *spDefVol = new QSpinBox(p7);
	spDefVol->setRange(0, 200);
	spDefVol->setSuffix(u"%"_q);
	spDefVol->setValue(_player ? _player->volume() : 100);
	auto *spCacheSec = new QSpinBox(p7);
	spCacheSec->setRange(5, 300);
	spCacheSec->setSuffix(u" s"_q);
	spCacheSec->setValue(60);
	f7->addRow(u"Current Volume:"_q, spDefVol);
	f7->addRow(u"Demuxer Readahead Cache:"_q, spCacheSec);

	// Page 8: Output (PPageOutput)
	auto [p8, f8] = makeFormPage();
	auto *cmbVo = new QComboBox(p8);
	for (const char *v : { "gpu", "gpu-next", "d3d11" }) cmbVo->addItem(QString::fromLatin1(v), QString::fromLatin1(v));
	cmbVo->setCurrentIndex(std::max(0, cmbVo->findData(QString::fromStdString(cfg.mpv_vo))));
	auto *cmbHwdec = new QComboBox(p8);
	for (const char *m : { "d3d11va", "auto", "auto-copy", "d3d11va-copy", "no" }) cmbHwdec->addItem(QString::fromLatin1(m), QString::fromLatin1(m));
	cmbHwdec->setCurrentIndex(std::max(0, cmbHwdec->findData(QString::fromStdString(cfg.mpv_hwdec))));
	auto *cbHdr = new QCheckBox(u"Enable HDR10 / HLG to SDR tone-mapping (libplacebo)"_q, p8);
	cbHdr->setChecked(cfg.mpv_hdr_tonemap);
	f8->addRow(u"Video Output (VO):"_q, cmbVo);
	f8->addRow(u"Hardware Decoder (hwdec):"_q, cmbHwdec);
	f8->addRow(cbHdr);

	// Page 9: Shaders (PPageShaders)
	auto [p9, f9] = makeFormPage();
	auto *cmbShader = new QComboBox(p9);
	for (const char *s : { "none", "deband", "anime4k-fast", "anime4k-hq" }) cmbShader->addItem(QString::fromLatin1(s), QString::fromLatin1(s));
	cmbShader->setCurrentIndex(std::max(0, cmbShader->findData(QString::fromStdString(cfg.mpv_shader_preset))));
	f9->addRow(u"GLSL Shader Preset:"_q, cmbShader);

	// Page 10: Fullscreen (PPageFullscreen — includes #142 instant-hide toggle!)
	auto [p10, f10] = makeFormPage();
	auto *cmbFsMode = new QComboBox(p10);
	cmbFsMode->addItem(u"Borderless Fullscreen (Instant, zero-flicker)"_q, u"borderless"_q);
	cmbFsMode->addItem(u"Exclusive Fullscreen (Topmost hardware priority)"_q, u"exclusive"_q);
	cmbFsMode->setCurrentIndex(cfg.mpv_fullscreen_mode == "exclusive" ? 1 : 0);
	auto *cbFsShowCtrl = new QCheckBox(u"Float controls OVER video when moving cursor to edge in fullscreen"_q, p10);
	cbFsShowCtrl->setChecked(cfg.mpv_fullscreen_show_controls_on_move);
	auto *cbFsInstantHide = new QCheckBox(u"Hide fullscreen overlays immediately when cursor leaves (0ms delay)"_q, p10);
	cbFsInstantHide->setChecked(cfg.mpv_fullscreen_instant_hide_overlays);
	auto *cbFsSimple = new QCheckBox(u"Use simplified floating controls in fullscreen mode"_q, p10);
	cbFsSimple->setChecked(cfg.mpv_fullscreen_simple_controls);
	auto *cbHideCursor = new QCheckBox(u"Auto-hide mouse pointer in fullscreen"_q, p10);
	cbHideCursor->setChecked(cfg.mpv_hide_cursor_fullscreen);
	auto *spCursorDelay = new QSpinBox(p10);
	spCursorDelay->setRange(200, 15000);
	spCursorDelay->setSingleStep(200);
	spCursorDelay->setSuffix(u" ms"_q);
	spCursorDelay->setValue(cfg.mpv_cursor_hide_delay_ms);
	f10->addRow(u"Fullscreen Mode:"_q, cmbFsMode);
	f10->addRow(cbFsShowCtrl);
	f10->addRow(cbFsInstantHide);
	f10->addRow(cbFsSimple);
	f10->addRow(cbHideCursor);
	f10->addRow(u"Pointer Hide Delay:"_q, spCursorDelay);

	// Page 11: Capture (PPageCapture)
	auto [p11, f11] = makeFormPage();
	auto *cmbShotFmt = new QComboBox(p11);
	cmbShotFmt->addItems({ u"png"_q, u"jpg"_q, u"webp"_q });
	f11->addRow(u"Screenshot Format:"_q, cmbShotFmt);
	f11->addRow(u"Output Folder:"_q, new QLabel(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation), p11));

	// Page 12: Internal Filters (PPageInternalFilters)
	auto [p12, f12] = makeFormPage();
	auto *cbDeint = new QCheckBox(u"Enable Deinterlacing (yadif)"_q, p12);
	cbDeint->setChecked(_player && _player->isDeinterlace());
	f12->addRow(cbDeint);
	f12->addRow(new QLabel(u"Active Internal Demuxer/Decoder: FFmpeg / libavformat + libavcodec (embedded in libmpv-2.dll)"_q, p12));

	// Page 13: Audio Switcher (PPageAudioSwitcher)
	auto [p13, f13] = makeFormPage();
	auto *cbNorm = new QCheckBox(u"Enable Dynamic Audio Normalization (dynaudnorm)"_q, p13);
	auto *cmbChannels = new QComboBox(p13);
	cmbChannels->addItems({ u"auto-safe"_q, u"stereo"_q, u"5.1"_q, u"7.1"_q });
	f13->addRow(cbNorm);
	f13->addRow(u"Channel Downmix:"_q, cmbChannels);

	// Page 14: Audio Renderer (PPageAudioRenderer)
	auto [p14, f14] = makeFormPage();
	auto *cmbAo = new QComboBox(p14);
	cmbAo->addItems({ u"wasapi"_q, u"auto"_q, u"sdl"_q });
	auto *cbPitch = new QCheckBox(u"Preserve audio pitch when changing playback speed"_q, p14);
	cbPitch->setChecked(true);
	f14->addRow(u"Audio Output Driver:"_q, cmbAo);
	f14->addRow(cbPitch);

	// Page 15: External Filters (PPageExternalFilters)
	auto [p15, f15] = makeFormPage();
	auto *edVf = new QLineEdit(p15);
	edVf->setPlaceholderText(u"e.g. eq=brightness=0.05:contrast=1.05"_q);
	f15->addRow(u"Custom FFmpeg Video Filter (vf):"_q, edVf);
	f15->addRow(new QLabel(u"External Media Analyzers: MediaInfo.dll & ffprobe.exe auto-detected in app directory or PATH."_q, p15));

	// Page 16: Subtitles (PPageSubtitles)
	auto [p16, f16] = makeFormPage();
	auto *edSlang = new QLineEdit(u"en,eng,jpn"_q, p16);
	auto *cmbSubAuto = new QComboBox(p16);
	cmbSubAuto->addItems({ u"fuzzy"_q, u"exact"_q, u"all"_q, u"no"_q });
	f16->addRow(u"Preferred Subtitle Languages (slang):"_q, edSlang);
	f16->addRow(u"Auto-Load External Subtitles:"_q, cmbSubAuto);

	// Page 17: Default Style (PPageSubStyle)
	auto [p17, f17] = makeFormPage();
	auto *spSubScale = new QSpinBox(p17);
	spSubScale->setRange(50, 250);
	spSubScale->setSuffix(u"%"_q);
	spSubScale->setValue(int(std::round((_player ? _player->subScale() : 1.0) * 100.0)));
	auto *spSubPos = new QSpinBox(p17);
	spSubPos->setRange(0, 100);
	spSubPos->setSuffix(u"%"_q);
	spSubPos->setValue(100);
	f17->addRow(u"Subtitle Font Scale:"_q, spSubScale);
	f17->addRow(u"Vertical Position (sub-pos):"_q, spSubPos);

	// Page 18: Subtitles Misc (PPageSubMisc)
	auto [p18, f18] = makeFormPage();
	auto *cbSubBlend = new QCheckBox(u"Blend subtitles directly onto video frame (blend-subtitles)"_q, p18);
	f18->addRow(cbSubBlend);

	// Page 19: Tweaks (PPageTweaks)
	auto [p19, f19] = makeFormPage();
	auto *cbKeepAwake = new QCheckBox(u"Prevent display sleep during active playback"_q, p19);
	cbKeepAwake->setChecked(true);
	f19->addRow(cbKeepAwake);

	// Page 20: Miscellaneous (PPageMisc)
	auto [p20, f20] = makeFormPage();
	auto *btnResetLayout = new QPushButton(u"Reset Resizable Splitter Borders to Default"_q, p20);
	connect(btnResetLayout, &QPushButton::clicked, _optionsDlg, [this, spCtrlH, spPlW] {
		spCtrlH->setValue(76);
		spPlW->setValue(300);
		if (_bottomBar) _bottomBar->setFixedHeight(76);
		if (_playlistDrawer) _playlistDrawer->setFixedWidth(300);
	});
	f20->addRow(u"Persistent Playlist:"_q, new QLabel(u"Enabled (auto-saved across restarts)"_q, p20));
	f20->addRow(btnResetLayout);

	// Page 21: Advanced (PPageAdvanced — 100% live libmpv option parity)
	auto *p21 = new QWidget(pages);
	auto *v21 = new QVBoxLayout(p21);
	v21->setContentsMargins(10, 10, 10, 10);
	v21->setSpacing(6);
	auto *optSearch = new QLineEdit(p21);
	optSearch->setPlaceholderText(u"Filter all libmpv options (e.g. hwdec, scale, deband, sub-font)..."_q);
	auto *optTbl = new QTableWidget(p21);
	optTbl->setColumnCount(2);
	optTbl->setHorizontalHeaderLabels({ u"MPV Option"_q, u"Value"_q });
	optTbl->horizontalHeader()->setStretchLastSection(true);
	optTbl->verticalHeader()->setVisible(false);
	const QStringList allOpts = _player ? _player->listAllOptionNames() : QStringList();
	auto populateAdvTable = [this, optTbl, allOpts](const QString &filter) {
		optTbl->setRowCount(0);
		int shown = 0;
		for (const auto &name : allOpts) {
			if (!filter.isEmpty() && !name.contains(filter, Qt::CaseInsensitive)) continue;
			const int r = optTbl->rowCount();
			optTbl->insertRow(r);
			auto *kItem = new QTableWidgetItem(name);
			kItem->setFlags(kItem->flags() & ~Qt::ItemIsEditable);
			const auto info = _player->getOptionInfo(name);
			optTbl->setItem(r, 0, kItem);
			optTbl->setItem(r, 1, new QTableWidgetItem(info.value));
			if (++shown >= 150) break;
		}
	};
	populateAdvTable(QString());
	connect(optSearch, &QLineEdit::textChanged, _optionsDlg, populateAdvTable);
	v21->addWidget(optSearch);
	v21->addWidget(optTbl, 1);
	pages->addWidget(p21);

	connect(tree, &QTreeWidget::currentItemChanged, _optionsDlg, [pages, headerLbl](QTreeWidgetItem *cur, QTreeWidgetItem *) {
		if (!cur) return;
		const int idx = cur->data(0, Qt::UserRole).toInt();
		pages->setCurrentIndex(std::clamp(idx, 0, pages->count() - 1));
		headerLbl->setText(cur->text(0));
	});

	tree->setCurrentItem(itPlayer);
	if (initialPage > 0 && initialPage < pages->count()) {
		pages->setCurrentIndex(initialPage);
	}

	split->addWidget(tree);
	split->addWidget(rightFrame);
	split->setStretchFactor(1, 1);
	mainV->addWidget(split, 1);

	auto *btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel, _optionsDlg);
	auto applyChanges = [=, this]() {
		auto &runtime = TeleStream::TeleStreamRuntime::instance();
		auto c = runtime.config().get_runtime();
		c.mpv_autoplay_on_playlist = cbAutoPlay->isChecked();
		c.mpv_remember_position = cbRememberPos->isChecked();
		c.mpv_auto_advance = cbAutoAdv->isChecked();
		c.mpv_playlist_delete_select_prev = cbDelSelPrev->isChecked();
		c.mpv_options_always_on_top = cbOptOnTop->isChecked();
		c.mpv_detailed_stats_status_bar = cbDetailedStatus->isChecked();
		c.mpv_detailed_stats_extended = cbExtendedStatus->isChecked();
		c.mpv_control_bar_height = spCtrlH->value();
		c.mpv_playlist_width = spPlW->value();
		c.mpv_ui_style = cmbStyle->currentData().toString().toStdString();
		c.mpv_seekbar_thumbnails = cbSeekThumb->isChecked();
		c.mpv_fast_seek_keyframes = cbFastSeek->isChecked();
		c.mpv_double_click_action = cmbDblClick->currentData().toString().toStdString();
		c.mpv_vo = cmbVo->currentData().toString().toStdString();
		c.mpv_hwdec = cmbHwdec->currentData().toString().toStdString();
		c.mpv_hdr_tonemap = cbHdr->isChecked();
		c.mpv_shader_preset = cmbShader->currentData().toString().toStdString();
		c.mpv_fullscreen_mode = cmbFsMode->currentData().toString().toStdString();
		c.mpv_fullscreen_show_controls_on_move = cbFsShowCtrl->isChecked();
		c.mpv_fullscreen_instant_hide_overlays = cbFsInstantHide->isChecked();
		c.mpv_fullscreen_simple_controls = cbFsSimple->isChecked();
		c.mpv_hide_cursor_fullscreen = cbHideCursor->isChecked();
		c.mpv_cursor_hide_delay_ms = spCursorDelay->value();
		auto _savedCfg = c; std::string _saveErr; runtime.config().save_runtime(c, _savedCfg, _saveErr);

		if (_bottomBar) _bottomBar->setFixedHeight(c.mpv_control_bar_height);
		if (_playlistDrawer) _playlistDrawer->setFixedWidth(c.mpv_playlist_width);
		applyUiStyle(QString::fromStdString(c.mpv_ui_style));
		applySomethinggramTheme();
		if (_player) {
			_player->setVo(QString::fromStdString(c.mpv_vo));
			_player->setHwdec(QString::fromStdString(c.mpv_hwdec));
			_player->setHdrToneMapping(c.mpv_hdr_tonemap);
			_player->setShaderPreset(QString::fromStdString(c.mpv_shader_preset));
			_player->setAutoAdvance(c.mpv_auto_advance);
			_player->setRememberPosition(c.mpv_remember_position);
			_player->setAutoPlayOnPlaylist(c.mpv_autoplay_on_playlist);
			_player->setFastSeekKeyframes(c.mpv_fast_seek_keyframes);
			_player->setVolume(spDefVol->value());
			_player->setDeinterlace(cbDeint->isChecked());
			_player->setSubScale(spSubScale->value() / 100.0);
			_player->setMpvOptionOrProperty(u"sub-pos"_q, QString::number(spSubPos->value()));
			_player->setMpvOptionOrProperty(u"slang"_q, edSlang->text().trimmed());
			_player->setMpvOptionOrProperty(u"sub-auto"_q, cmbSubAuto->currentText());
			_player->setMpvOptionOrProperty(u"audio-channels"_q, cmbChannels->currentText());
			_player->setMpvOptionOrProperty(u"audio-pitch-correction"_q, cbPitch->isChecked() ? u"yes"_q : u"no"_q);
			_player->setMpvOptionOrProperty(u"screenshot-format"_q, cmbShotFmt->currentText());
			if (!edVf->text().trimmed().isEmpty()) {
				_player->setMpvOptionOrProperty(u"vf"_q, edVf->text().trimmed());
			}
		}
		updateStatusBar();
	};
	connect(btns, &QDialogButtonBox::accepted, _optionsDlg, [this, applyChanges] {
		applyChanges();
		if (_optionsDlg) _optionsDlg->close();
	});
	connect(btns->button(QDialogButtonBox::Apply), &QPushButton::clicked, _optionsDlg, applyChanges);
	connect(btns, &QDialogButtonBox::rejected, _optionsDlg, &QDialog::close);
	mainV->addWidget(btns);

	_optionsDlg->show();
	_optionsDlg->raise();
	_optionsDlg->activateWindow();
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
	case Qt::Key_O:
		showSettingsDialog(0);
		return;
	case Qt::Key_Escape:
		if (_isCustomFullscreen || isFullScreen()) {
			exitFullscreenMode();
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
