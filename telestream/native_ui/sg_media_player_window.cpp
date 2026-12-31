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

	// v5.7.7 (#130): Authentic 1:1 MPC-HC classic icon transport bar (text pills moved into top MPC-HC menus)
	_prevChapterBtn->hide();
	_nextChapterBtn->hide();
	_chaptersBtn->hide();
	_audioBtn->hide();
	_subBtn->hide();
	_abLoopBtn->hide();
	_videoBtn->hide();

	auto *plIconBtn = MakeToolBtn(_bottomBar, u"☰"_q, u"Toggle Playlist Drawer (P)"_q, 30);
	connect(plIconBtn, &QPushButton::clicked, this, [this] {
		setPlaylistDrawerVisible(!isPlaylistDrawerVisible());
	});

	ctrlRow->addWidget(_playPauseBtn);
	ctrlRow->addWidget(_stopBtn);
	ctrlRow->addSpacing(4);
	ctrlRow->addWidget(_prevBtn);
	ctrlRow->addWidget(_nextBtn);
	ctrlRow->addSpacing(4);
	ctrlRow->addWidget(_frameBackBtn);
	ctrlRow->addWidget(_frameFwdBtn);
	ctrlRow->addSpacing(8);
	ctrlRow->addWidget(_timeLabel);
	ctrlRow->addStretch(1);
	ctrlRow->addWidget(_speedBtn);
	ctrlRow->addSpacing(4);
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
	viewMenu->addAction(u"Media Info & Properties\tShift+I"_q, this, [this] { showMediaInfoDialog(); });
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
	// v5.7.8 (#138): Authentic 1:1 MPC-HC 2.8.7 Dark Theme (neutral charcoal, zero Telegram purple/lime bleed)
	_seekBar->setColors(
		QColor(0x1A, 0x1A, 0x1A),          // groove bg
		QColor(0x52, 0x52, 0x52, 180),     // buffered
		QColor(0x4D, 0xA6, 0xFF),          // progress fill (MPC-HC crisp blue)
		QColor(0xD8, 0xD8, 0xD8),          // handle thumb
		QColor(0xC8, 0xC8, 0xC8, 190));    // chapter ticks

	setStyleSheet(u""
		"QWidget { background-color: #1e1e1e; color: #e0e0e0; font-family: 'Segoe UI', sans-serif; font-size: 12px; }"
		"QMenuBar#sgMpvMenuBar { background-color: #262626; color: #e0e0e0; border-bottom: 1px solid #3a3a3a; padding: 1px 2px; }"
		"QMenuBar#sgMpvMenuBar::item { background: transparent; padding: 3px 8px; border-radius: 2px; }"
		"QMenuBar#sgMpvMenuBar::item:selected { background-color: #3c3c3c; color: #ffffff; }"
		"QWidget#sgMpvSurface { background-color: #000000; }"
		"QWidget#sgMpvTopBar { background-color: #262626; border-bottom: 1px solid #3a3a3a; }"
		"QWidget#sgMpvBottomBar { background-color: #262626; border-top: 1px solid #3a3a3a; }"
		"QWidget#sgMpvStatusBar { background-color: #1e1e1e; border-top: 1px solid #333333; }"
		"QWidget#sgMpvPlaylistDrawer { background-color: #232323; border-left: 1px solid #3a3a3a; }"
		"QWidget#sgMpvFallback { background-color: #262626; border-top: 1px solid #3a3a3a; }"
		"QLabel { background-color: transparent; color: #e0e0e0; }"
		"QLabel#sgMpvTitle { font-size: 12px; font-weight: 600; color: #e0e0e0; }"
		"QLabel#sgMpvBadge { font-size: 11px; font-weight: 600; color: #cfcfcf; background-color: #2e2e2e; border: 1px solid #444444; padding: 1px 7px; border-radius: 2px; }"
		"QLabel#sgMpvPlaylistHeader { font-size: 12px; font-weight: 600; color: #d8d8d8; padding: 2px 2px; }"
		"QLabel#sgMpvTime { font-size: 11px; font-weight: 500; color: #c8c8c8; }"
		"QLabel#sgMpvStatus { font-size: 11px; color: #b8b8b8; }"
		"QLabel#sgMpvVolPct { font-size: 11px; color: #d8d8d8; background-color: #2c2c2c; border: 1px solid #444444; padding: 1px 4px; }"
		"QPushButton { background-color: transparent; color: #d6d6d6; border: 1px solid transparent; border-radius: 2px; padding: 2px 6px; font-weight: 500; }"
		"QPushButton:hover { background-color: #383838; border-color: #505050; color: #ffffff; }"
		"QPushButton:pressed { background-color: #464646; border-color: #606060; color: #ffffff; }"
		"QPushButton#sgMpvPlaylistClose { background: transparent; border: none; color: #a8a8a8; font-size: 14px; padding: 0; }"
		"QPushButton#sgMpvPlaylistClose:hover { background-color: #3d3d3d; color: #ffffff; }"
		"QMenu { background-color: #252525; color: #e0e0e0; border: 1px solid #454545; padding: 3px; }"
		"QMenu::item { padding: 4px 20px 4px 12px; border-radius: 2px; }"
		"QMenu::item:selected { background-color: #3b3b3b; color: #ffffff; }"
		"QMenu::separator { height: 1px; background: #3c3c3c; margin: 3px 6px; }"
		"QLineEdit { background-color: #1c1c1c; color: #e0e0e0; border: 1px solid #444444; border-radius: 2px; padding: 3px 6px; }"
		"QLineEdit:focus { border-color: #4da6ff; }"
		"QListWidget { background-color: #262626; color: #dcdcdc; border: 1px solid #3a3a3a; border-radius: 0px; outline: 0; }"
		"QListWidget::item { padding: 4px 6px; border-radius: 0px; }"
		"QListWidget::item:hover { background-color: #333333; }"
		"QListWidget::item:selected { background-color: #344a63; color: #ffffff; }"
		"QSlider { background: transparent; }"
		"QSlider::groove:horizontal { height: 4px; background: #181818; border: 1px solid #444444; border-radius: 0px; }"
		"QSlider::sub-page:horizontal { background: #6b6b6b; border-radius: 0px; }"
		"QSlider::handle:horizontal { width: 8px; height: 14px; margin: -5px 0; border-radius: 1px; background: #cfcfcf; border: 1px solid #555555; }"
		"QScrollBar:vertical { background: #1e1e1e; width: 10px; margin: 0; }"
		"QScrollBar::handle:vertical { background: #424242; border-radius: 0px; min-height: 24px; }"
		"QScrollBar::handle:vertical:hover { background: #5a5a5a; }"
		"QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
	""_q);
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
	menu.addAction(_isCustomFullscreen ? u"Exit Fullscreen\tF"_q : u"Fullscreen\tF"_q, this, [this] { toggleFullscreenMode(); });
	menu.addAction(isMaximized() ? u"Restore Window"_q : u"Maximize (Bordered)"_q, this, [this] {
		if (_isCustomFullscreen) exitFullscreenMode();
		isMaximized() ? showNormal() : showMaximized();
	});
	menu.addAction(u"Options... (Settings & MPV)\tO"_q, this, [this] { showSettingsDialog(0); });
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

void SgMediaPlayerWindow::hideFullscreenCursor() {
	if (_win32CursorHidden) return;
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
			if (cfg.mpv_fullscreen_simple_controls) {
				// Opt-in simplified floating OSC (disabled by default, #134)
				positionAndShowFloatingOsc();
			} else {
				// Default (#134): Reveal the ENTIRE windowed control set in fullscreen without collapsing fullscreen
				const bool wasVisible = _fsControlsVisible;
				_fsControlsVisible = true;
				if (_fsOscOverlay) _fsOscOverlay->hide();
				if (_bottomBar && !_bottomBar->isVisible()) _bottomBar->show();
				if (_statusBar && !_statusBar->isVisible()) _statusBar->show();
				if (_menuBar) {
					const QRect wr = geometry();
					if (curPos.y() <= wr.top() + 56) {
						if (!_menuBar->isVisible()) _menuBar->show();
					}
				}
#ifdef Q_OS_WIN
				if (!wasVisible) {
					HWND hwnd = reinterpret_cast<HWND>(winId());
					if (hwnd) {
						MONITORINFO mi{};
						mi.cbSize = sizeof(mi);
						if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
							SetWindowPos(
								hwnd, nullptr,
								mi.rcMonitor.left, mi.rcMonitor.top,
								mi.rcMonitor.right - mi.rcMonitor.left,
								mi.rcMonitor.bottom - mi.rcMonitor.top,
								SWP_NOZORDER | SWP_NOACTIVATE);
						}
					}
				}
#endif
			}
			_autoHideTimer->start();
		}
		if (cfg.mpv_hide_cursor_fullscreen && _cursorHideTimer) {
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
	auto &rt = TeleStream::TeleStreamRuntime::instance();
	auto cfg = rt.config().get_runtime();

	QDialog dlg(this);
	dlg.setWindowTitle(u"Options"_q);
	dlg.resize(820, 560);
	dlg.setStyleSheet(
		u"QDialog { background:#1e1e1e; color:#e0e0e0; font-family:'Segoe UI',sans-serif; font-size:12px; }"
		"QLabel, QCheckBox, QRadioButton { color:#e0e0e0; background:transparent; }"
		"QTreeWidget { background:#232323; color:#dcdcdc; border:1px solid #3f3f3f; outline:0; }"
		"QTreeWidget::item { padding:3px 6px; }"
		"QTreeWidget::item:selected { background:#353535; color:#ffffff; }"
		"QFrame#sgOptPane { background:#232323; border:1px solid #3f3f3f; }"
		"QLabel#sgOptHeader { background:#333333; color:#ffffff; font-weight:600; font-size:12px; padding:5px 10px; border-bottom:1px solid #444444; }"
		"QTableWidget, QLineEdit, QComboBox, QSpinBox { background:#1c1c1c; color:#e0e0e0; border:1px solid #454545; border-radius:0px; padding:2px 5px; }"
		"QHeaderView::section { background:#2c2c2c; color:#dcdcdc; border:1px solid #3f3f3f; padding:4px; }"
		"QPushButton { background:#2e2e2e; color:#e0e0e0; border:1px solid #4f4f4f; border-radius:0px; padding:4px 16px; min-width:68px; }"
		"QPushButton:hover { background:#3c3c3c; border-color:#686868; color:#ffffff; }"
		"QPushButton:pressed { background:#484848; }"
		"QGroupBox { border:1px solid #3f3f3f; margin-top:8px; padding-top:10px; color:#dcdcdc; }"
		"QGroupBox::title { subcontrol-origin:margin; left:8px; padding:0 4px; }"_q);

	auto *mainV = new QVBoxLayout(&dlg);
	mainV->setContentsMargins(10, 10, 10, 10);
	mainV->setSpacing(8);

	auto *split = new QSplitter(Qt::Horizontal, &dlg);

	// Left hierarchical MPC-HC Options Tree (1:1 parity with MPC-HC 2.8.7)
	auto *tree = new QTreeWidget(split);
	tree->setHeaderHidden(true);
	tree->setFixedWidth(195);
	tree->setIndentation(14);

	auto *itPlayer = new QTreeWidgetItem(tree, { u"Player"_q });
	(void)new QTreeWidgetItem(itPlayer, { u"Toolbar"_q });
	(void)new QTreeWidgetItem(itPlayer, { u"User Interface"_q });
	(void)new QTreeWidgetItem(itPlayer, { u"Formats"_q });
	auto *itKeys = new QTreeWidgetItem(itPlayer, { u"Keys"_q });
	auto *itMouse = new QTreeWidgetItem(itPlayer, { u"Mouse"_q });
	(void)new QTreeWidgetItem(itPlayer, { u"Logo"_q });

	auto *itPlayback = new QTreeWidgetItem(tree, { u"Playback"_q });
	auto *itOutput = new QTreeWidgetItem(itPlayback, { u"Output"_q });
	auto *itShaders = new QTreeWidgetItem(itPlayback, { u"Shaders"_q });
	auto *itFullscreen = new QTreeWidgetItem(itPlayback, { u"Fullscreen"_q });
	auto *itCapture = new QTreeWidgetItem(itPlayback, { u"Capture"_q });

	auto *itInternal = new QTreeWidgetItem(tree, { u"Internal Filters"_q });
	auto *itAudioSw = new QTreeWidgetItem(itInternal, { u"Audio Switcher"_q });
	auto *itAudioRend = new QTreeWidgetItem(itInternal, { u"Audio Renderer"_q });

	auto *itExternal = new QTreeWidgetItem(tree, { u"External Filters"_q });

	auto *itSubtitles = new QTreeWidgetItem(tree, { u"Subtitles"_q });
	auto *itSubStyle = new QTreeWidgetItem(itSubtitles, { u"Default Style"_q });
	auto *itSubMisc = new QTreeWidgetItem(itSubtitles, { u"Misc"_q });

	auto *itTweaks = new QTreeWidgetItem(tree, { u"Tweaks"_q });
	auto *itMisc = new QTreeWidgetItem(tree, { u"Miscellaneous"_q });
	auto *itAdvanced = new QTreeWidgetItem(tree, { u"Advanced"_q });
	tree->expandAll();

	// Right pane frame with MPC-HC dark section banner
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

	// Page 0: Player (General, User Interface, Toolbar, Formats, Logo)
	auto *p0 = new QWidget(pages);
	auto *f0 = new QFormLayout(p0);
	f0->setContentsMargins(14, 12, 14, 12);
	f0->setSpacing(8);
	auto *cbAutoPlay = new QCheckBox(u"Auto-play on playlist creation or new file addition"_q, p0);
	cbAutoPlay->setChecked(cfg.mpv_autoplay_on_playlist);
	auto *cbRememberPos = new QCheckBox(u"Remember file position"_q, p0);
	cbRememberPos->setChecked(cfg.mpv_remember_position);
	auto *cbAutoAdv = new QCheckBox(u"Auto-advance to next playlist item"_q, p0);
	cbAutoAdv->setChecked(cfg.mpv_auto_advance);
	auto *cbSeekThumb = new QCheckBox(u"Show thumbnail preview when hovering over seekbar"_q, p0);
	cbSeekThumb->setChecked(cfg.mpv_seekbar_thumbnails);
	auto *cbFastSeek = new QCheckBox(u"Fast seek (on keyframe)"_q, p0);
	cbFastSeek->setChecked(cfg.mpv_fast_seek_keyframes);
	auto *cmbStyle = new QComboBox(p0);
	cmbStyle->addItem(u"MPC-HC Classic Dark (Default)"_q, u"mpc-hc"_q);
	cmbStyle->addItem(u"MPV Minimal Floating OSC"_q, u"mpv"_q);
	cmbStyle->setCurrentIndex(cfg.mpv_ui_style == "mpv" ? 1 : 0);
	f0->addRow(u"Interface Theme:"_q, cmbStyle);
	f0->addRow(cbAutoPlay);
	f0->addRow(cbRememberPos);
	f0->addRow(cbAutoAdv);
	f0->addRow(cbSeekThumb);
	f0->addRow(cbFastSeek);
	pages->addWidget(p0);

	// Page 1: Fullscreen & Mouse (Includes Issue #134 simplified fullscreen controls toggle, disabled by default)
	auto *p1 = new QWidget(pages);
	auto *f1 = new QFormLayout(p1);
	f1->setContentsMargins(14, 12, 14, 12);
	f1->setSpacing(8);
	auto *cmbFsMode = new QComboBox(p1);
	cmbFsMode->addItem(u"Borderless Fullscreen (Instant, zero-flicker)"_q, u"borderless"_q);
	cmbFsMode->addItem(u"Exclusive Fullscreen (Topmost hardware priority)"_q, u"exclusive"_q);
	cmbFsMode->setCurrentIndex(cfg.mpv_fullscreen_mode == "exclusive" ? 1 : 0);

	auto *cmbDblClick = new QComboBox(p1);
	cmbDblClick->addItem(u"Toggle Fullscreen"_q, u"fullscreen"_q);
	cmbDblClick->addItem(u"Maximize Window"_q, u"maximize"_q);
	cmbDblClick->addItem(u"Play / Pause"_q, u"play_pause"_q);
	cmbDblClick->setCurrentIndex(
		cfg.mpv_double_click_action == "maximize" ? 1
		: ((cfg.mpv_double_click_action == "play_pause" || cfg.mpv_double_click_action == "playpause") ? 2 : 0));

	auto *cbFsShowCtrl = new QCheckBox(u"Show controls when moving mouse in fullscreen"_q, p1);
	cbFsShowCtrl->setChecked(cfg.mpv_fullscreen_show_controls_on_move);
	auto *cbFsSimple = new QCheckBox(u"Use simplified floating controls in fullscreen mode"_q, p1);
	cbFsSimple->setChecked(cfg.mpv_fullscreen_simple_controls);
	cbFsSimple->setToolTip(u"When disabled (default), fullscreen hover reveals the complete windowed playback controls."_q);
	auto *cbHideCursor = new QCheckBox(u"Auto-hide mouse pointer in fullscreen"_q, p1);
	cbHideCursor->setChecked(cfg.mpv_hide_cursor_fullscreen);
	auto *spCursorDelay = new QSpinBox(p1);
	spCursorDelay->setRange(200, 15000);
	spCursorDelay->setSingleStep(200);
	spCursorDelay->setSuffix(u" ms"_q);
	spCursorDelay->setValue(cfg.mpv_cursor_hide_delay_ms);

	f1->addRow(u"Fullscreen Mode:"_q, cmbFsMode);
	f1->addRow(u"Double-Click Video:"_q, cmbDblClick);
	f1->addRow(cbFsShowCtrl);
	f1->addRow(cbFsSimple);
	f1->addRow(cbHideCursor);
	f1->addRow(u"Pointer Hide Delay:"_q, spCursorDelay);
	pages->addWidget(p1);

	// Page 2: Playback / Output / Shaders / Internal Filters / Subtitles
	auto *p2 = new QWidget(pages);
	auto *f2 = new QFormLayout(p2);
	f2->setContentsMargins(14, 12, 14, 12);
	f2->setSpacing(8);
	auto *cmbHwdec = new QComboBox(p2);
	for (const char *m : { "d3d11va", "auto", "auto-copy", "d3d11va-copy", "no" }) {
		cmbHwdec->addItem(QString::fromLatin1(m), QString::fromLatin1(m));
	}
	int hwIdx = cmbHwdec->findData(QString::fromStdString(cfg.mpv_hwdec));
	cmbHwdec->setCurrentIndex(hwIdx >= 0 ? hwIdx : 0);

	auto *cmbShader = new QComboBox(p2);
	for (const char *s : { "none", "deband", "anime4k-fast", "anime4k-hq" }) {
		cmbShader->addItem(QString::fromLatin1(s), QString::fromLatin1(s));
	}
	int shIdx = cmbShader->findData(QString::fromStdString(cfg.mpv_shader_preset));
	cmbShader->setCurrentIndex(shIdx >= 0 ? shIdx : 0);

	auto *cbHdr = new QCheckBox(u"Enable HDR10 / HLG to SDR tone-mapping (libplacebo)"_q, p2);
	cbHdr->setChecked(cfg.mpv_hdr_tonemap);

	auto *spVol = new QSpinBox(p2);
	spVol->setRange(0, 200);
	spVol->setSuffix(u"%"_q);
	spVol->setValue(_player ? std::clamp(int(_player->volume()), 0, 200) : 100);

	f2->addRow(u"Video Renderer:"_q, new QLabel(u"libmpv GPU (D3D11 + libass)"_q, p2));
	f2->addRow(u"Hardware Decoder (hwdec):"_q, cmbHwdec);
	f2->addRow(u"GLSL Shader Preset:"_q, cmbShader);
	f2->addRow(cbHdr);
	f2->addRow(u"Default Volume:"_q, spVol);
	pages->addWidget(p2);

	// Page 3: Advanced (Complete libmpv Options Table — 100% MPV backend parity)
	auto *p3 = new QWidget(pages);
	auto *v3 = new QVBoxLayout(p3);
	v3->setContentsMargins(10, 10, 10, 10);
	v3->setSpacing(6);
	auto *filterRow = new QHBoxLayout();
	auto *searchEdit = new QLineEdit(p3);
	searchEdit->setPlaceholderText(u"Filter all libmpv options (e.g. hwdec, cache, vo, sub-, audio-, demuxer-)..."_q);
	auto *countLbl = new QLabel(p3);
	filterRow->addWidget(searchEdit, 1);
	filterRow->addWidget(countLbl);
	v3->addLayout(filterRow);

	auto *table = new QTableWidget(p3);
	table->setColumnCount(4);
	table->setHorizontalHeaderLabels({ u"Setting (MPV Option)"_q, u"Type"_q, u"Value"_q, u"Range / Info"_q });
	table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
	table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
	table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
	table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
	table->setSelectionBehavior(QAbstractItemView::SelectRows);
	table->setSelectionMode(QAbstractItemView::SingleSelection);
	table->setEditTriggers(QAbstractItemView::NoEditTriggers);
	v3->addWidget(table, 1);

	auto *editRow = new QHBoxLayout();
	auto *optNameLbl = new QLabel(u"Select an option above"_q, p3);
	auto *optValEdit = new QLineEdit(p3);
	optValEdit->setPlaceholderText(u"New value..."_q);
	auto *btnApplyOpt = new QPushButton(u"Set"_q, p3);
	auto *btnResetOpt = new QPushButton(u"Reset"_q, p3);
	editRow->addWidget(optNameLbl);
	editRow->addWidget(optValEdit, 1);
	editRow->addWidget(btnApplyOpt);
	editRow->addWidget(btnResetOpt);
	v3->addLayout(editRow);

	ensureMpvInitialized();
	const QStringList allNames = _player->listAllOptionNames();
	auto customOpts = cfg.mpv_custom_options;

	auto populateTable = [&](const QString &filter) {
		table->setRowCount(0);
		int shown = 0;
		for (const auto &name : allNames) {
			if (!filter.isEmpty() && !name.contains(filter, Qt::CaseInsensitive)) continue;
			const int row = table->rowCount();
			table->insertRow(row);
			table->setItem(row, 0, new QTableWidgetItem(name));
			const std::string key = name.toStdString();
			const bool hasCustom = customOpts.count(key) > 0;
			QString valStr = hasCustom ? QString::fromStdString(customOpts[key]) : QString();
			QString typeStr = hasCustom ? u"custom"_q : u"libmpv"_q;
			QString infoStr;
			if (!filter.isEmpty() || shown < 120 || hasCustom) {
				const auto info = _player->getOptionInfo(name);
				if (!info.type.isEmpty()) typeStr = info.type;
				if (valStr.isEmpty()) valStr = info.value;
				infoStr = info.choices.join(u", "_q);
			}
			table->setItem(row, 1, new QTableWidgetItem(typeStr));
			table->setItem(row, 2, new QTableWidgetItem(valStr));
			table->setItem(row, 3, new QTableWidgetItem(infoStr));
			++shown;
		}
		countLbl->setText(QString("%1 / %2").arg(shown).arg(allNames.size()));
	};
	populateTable(QString());

	connect(searchEdit, &QLineEdit::textChanged, &dlg, [&](const QString &text) {
		populateTable(text.trimmed());
	});
	connect(table, &QTableWidget::currentCellChanged, &dlg, [&](int row, int, int, int) {
		if (row < 0) return;
		const QString name = table->item(row, 0)->text();
		const auto info = _player->getOptionInfo(name);
		if (!info.type.isEmpty()) table->item(row, 1)->setText(info.type);
		const std::string key = name.toStdString();
		const QString val = customOpts.count(key) ? QString::fromStdString(customOpts[key]) : info.value;
		table->item(row, 2)->setText(val);
		if (!info.choices.isEmpty()) table->item(row, 3)->setText(info.choices.join(u", "_q));
		optNameLbl->setText(name);
		optValEdit->setText(val);
	});
	connect(btnApplyOpt, &QPushButton::clicked, &dlg, [&] {
		const int row = table->currentRow();
		if (row < 0) return;
		const QString name = table->item(row, 0)->text();
		const QString val = optValEdit->text();
		QString err;
		if (!_player->setMpvOptionOrProperty(name, val, &err)) {
			QMessageBox::warning(&dlg, u"MPV Option Error"_q, QString("Failed to set '%1' = '%2':\n%3").arg(name, val, err));
			return;
		}
		customOpts[name.toStdString()] = val.toStdString();
		table->item(row, 2)->setText(val);
	});
	connect(btnResetOpt, &QPushButton::clicked, &dlg, [&] {
		const int row = table->currentRow();
		if (row < 0) return;
		const QString name = table->item(row, 0)->text();
		customOpts.erase(name.toStdString());
		const auto info = _player->getOptionInfo(name);
		table->item(row, 2)->setText(info.value);
		optValEdit->setText(info.value);
	});
	pages->addWidget(p3);

	connect(tree, &QTreeWidget::currentItemChanged, &dlg, [&](QTreeWidgetItem *cur, QTreeWidgetItem *) {
		if (!cur) return;
		headerLbl->setText(cur->text(0));
		if (cur == itFullscreen || cur == itMouse || cur == itKeys) {
			pages->setCurrentIndex(1);
		} else if (cur == itPlayback || cur == itOutput || cur == itShaders || cur == itCapture
			|| cur == itInternal || cur == itAudioSw || cur == itAudioRend
			|| cur == itExternal || cur == itSubtitles || cur == itSubStyle || cur == itSubMisc) {
			pages->setCurrentIndex(2);
		} else if (cur == itAdvanced || cur == itTweaks || cur == itMisc) {
			pages->setCurrentIndex(3);
		} else {
			pages->setCurrentIndex(0);
		}
	});
	const int startIdx = std::clamp(initialPage, 0, 3);
	tree->setCurrentItem(startIdx == 0 ? itPlayer : startIdx == 1 ? itFullscreen : startIdx == 2 ? itOutput : itAdvanced);
	pages->setCurrentIndex(startIdx);

	mainV->addWidget(split, 1);

	auto applySettings = [&]() {
		cfg.mpv_ui_style = cmbStyle->currentData().toString().toStdString();
		cfg.mpv_autoplay_on_playlist = cbAutoPlay->isChecked();
		cfg.mpv_remember_position = cbRememberPos->isChecked();
		cfg.mpv_auto_advance = cbAutoAdv->isChecked();
		cfg.mpv_seekbar_thumbnails = cbSeekThumb->isChecked();
		cfg.mpv_fast_seek_keyframes = cbFastSeek->isChecked();
		cfg.mpv_fullscreen_mode = cmbFsMode->currentData().toString().toStdString();
		cfg.mpv_double_click_action = cmbDblClick->currentData().toString().toStdString();
		cfg.mpv_hide_cursor_fullscreen = cbHideCursor->isChecked();
		cfg.mpv_cursor_hide_delay_ms = spCursorDelay->value();
		cfg.mpv_fullscreen_show_controls_on_move = cbFsShowCtrl->isChecked();
		cfg.mpv_fullscreen_simple_controls = cbFsSimple->isChecked();
		cfg.mpv_hwdec = cmbHwdec->currentData().toString().toStdString();
		cfg.mpv_shader_preset = cmbShader->currentData().toString().toStdString();
		cfg.mpv_hdr_tonemap = cbHdr->isChecked();
		cfg.mpv_custom_options = customOpts;
		tsb::RuntimeSettings savedCfg{};
		std::string saveErr;
		rt.config().save_runtime(cfg, savedCfg, saveErr);
		applyUiStyle(QString::fromStdString(cfg.mpv_ui_style));
		_player->setAutoPlayOnPlaylist(cfg.mpv_autoplay_on_playlist);
		_player->setFastSeekKeyframes(cfg.mpv_fast_seek_keyframes);
		_player->setHwdec(QString::fromStdString(cfg.mpv_hwdec));
		_player->setVolume(spVol->value());
		_player->applyCustomMpvOptions(cfg.mpv_custom_options);
	};

	auto *btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, &dlg);
	connect(btns, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (auto *ab = btns->button(QDialogButtonBox::Apply)) {
		connect(ab, &QPushButton::clicked, &dlg, applySettings);
	}
	mainV->addWidget(btns);

	if (dlg.exec() == QDialog::Accepted) {
		applySettings();
	}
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
