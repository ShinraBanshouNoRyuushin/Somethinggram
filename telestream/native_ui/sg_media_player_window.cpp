/*
Somethinggram Media Player — Built from Scratch on Telegram Desktop's Native
ANGLE OpenGL ES (4x MSAA) + lib_ui (Ui::RpWidget, Ui::PopupMenu,
PainterHighQualityEnabler, style::palette, st::normalFont/semiboldFont)
+ lib_base / lib_crl / lib_rpl Foundation (Bidivisional Foundation Law v1.54).

Fixes & Features (v5.7.10-tdesktop-7.5.3):
  - #157: Zero black/white resize or settings flashes (ANGLE FBO compositing + live style::palette
          repaints, zero Win32 child HWND, zero setStyleSheet); locked min control-bar height (108px)
          so Row 1 and Row 2 controls can never overlap.
  - #159: Fullscreen hides all chrome by default (never forces Simplified Controls when disabled);
          hovering Top/Right/Bottom edges reveals Options Bar, Playlist, or Playback Control Bar
          natively OVER the video frame with zero black bars or layout shifts.
  - #160: Working SW-render seekbar thumbnails; ANGLE glossy theme-bound H/V scrollbars; 100%
          Telegram native fonts (st::normalFont / st::semiboldFont) everywhere.
  - #161: Authentic MPC-HC 2-column playlist (clean index + title | right-aligned duration).
  - #162: Immediate clean focus on playlist append with zero flicker or TOPMOST toggle spam.
  - #164: Delete-select-previous enabled by default + deterministic duplicate re-add placement.
  - #165: Deep diagnostic logging for THUMB, FULLSCREEN_HOVER, SPLITTER, PLAYLIST_DEDUP, FOCUS.
  - #166: 100% native Telegram ANGLE + 4x MSAA + lib_ui glossy player foundation.
*/
#include "settings/sections/sg_media_player_window.h"

#include "base/call_delayed.h"
#include "base/qt/qt_common_adapters.h"
#include "crl/crl_async.h"
#include "crl/crl_on_main.h"
#include "styles/palette.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"
#include "ui/painter.h"
#include "ui/widgets/popup_menu.h"

#include "telestream/tsb_runtime.hpp"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMimeData>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QCloseEvent>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QKeyEvent>
#include <QtGui/QLinearGradient>
#include <QtGui/QMouseEvent>
#include <QtGui/QOpenGLContext>
#include <QtGui/QOpenGLFunctions>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QScreen>
#include <QtGui/QSurfaceFormat>
#include <QtGui/QWheelEvent>
#include <QtOpenGLWidgets/QOpenGLWidget>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QInputDialog>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <cmath>
#include <vector>

namespace Settings {
namespace {

QString FormatTime(double sec) {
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
			.arg(m, 2, 10, QChar('0'))
			.arg(s, 2, 10, QChar('0'));
	}
	return QString("%1:%2")
		.arg(m, 2, 10, QChar('0'))
		.arg(s, 2, 10, QChar('0'));
}

// Blend a subtle glossy top specular sheen onto an ANGLE-painted rounded pill/surface.
void PaintGlossyPill(
		QPainter &p,
		const QRectF &r,
		qreal radius,
		const QColor &fill,
		const QColor &border,
		bool elevated = true) {
	QPainterPath path;
	path.addRoundedRect(r, radius, radius);
	p.setPen(Qt::NoPen);
	p.setBrush(fill);
	p.drawPath(path);

	if (elevated) {
		QLinearGradient sheen(r.topLeft(), QPointF(r.left(), r.top() + r.height() * 0.55));
		sheen.setColorAt(0.0, QColor(255, 255, 255, 26));
		sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.setBrush(sheen);
		p.drawPath(path);
	}

	if (border.alpha() > 0) {
		p.setPen(QPen(border, 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawPath(path.simplified());
	}
}

QColor WithAlpha(const QColor &c, int alpha) {
	QColor out = c;
	out.setAlpha(std::clamp(alpha, 0, 255));
	return out;
}

} // namespace

// ============================================================================
// 1. SgAngleVideoViewport — 4x MSAA ANGLE OpenGL ES Video Surface (vo=libmpv)
// ============================================================================
class SgAngleVideoViewport final : public QOpenGLWidget {
public:
	SgAngleVideoViewport(SgMediaPlayerWindow *owner, SgMpvPlayer *player)
	: QOpenGLWidget(owner)
	, _owner(owner)
	, _player(player) {
		QSurfaceFormat fmt = QSurfaceFormat::defaultFormat();
		fmt.setSamples(4);
		fmt.setSwapInterval(1);
		fmt.setDepthBufferSize(0);
		fmt.setStencilBufferSize(0);
		setFormat(fmt);
		setUpdateBehavior(QOpenGLWidget::NoPartialUpdate);
		setMouseTracking(true);
		setFocusPolicy(Qt::StrongFocus);
	}

	~SgAngleVideoViewport() override {
		if (_player && context()) {
			makeCurrent();
			_player->freeAngleRenderContext();
			doneCurrent();
		}
	}

	void setStatusMessage(const QString &msg) {
		_statusMsg = msg;
		update();
	}

protected:
	void initializeGL() override {
		if (!_player) {
			return;
		}
		auto *glCtx = QOpenGLContext::currentContext();
		if (!glCtx) {
			return;
		}
		const auto getProc = [](void *ctx, const char *name) -> void* {
			auto *c = static_cast<QOpenGLContext*>(ctx);
			return c ? reinterpret_cast<void*>(c->getProcAddress(QByteArray(name))) : nullptr;
		};
		const bool ok = _player->initializeAngleGl(
			getProc,
			glCtx,
			[this] {
				crl::on_main(this, [this] {
					update();
				});
			});
		if (!ok) {
			_statusMsg = _player->lastError();
		}
	}

	void paintGL() override {
		if (auto *f = QOpenGLContext::currentContext() ? QOpenGLContext::currentContext()->functions() : nullptr) {
			f->glClearColor(0.04f, 0.04f, 0.06f, 1.0f);
			f->glClear(GL_COLOR_BUFFER_BIT);
		}
		const qreal dpr = devicePixelRatioF();
		const int pw = std::max(1, static_cast<int>(std::lround(width() * dpr)));
		const int ph = std::max(1, static_cast<int>(std::lround(height() * dpr)));

		if (_player && _player->isAngleRenderActive()) {
			_player->renderAngleFrame(static_cast<int>(defaultFramebufferObject()), pw, ph);
			_player->reportAngleSwap();
		}

		// If idle or libmpv unavailable, paint a sleek ANGLE-antialiased idle emblem
		if (!_player || !_player->isAngleRenderActive() || _player->currentUrl().isEmpty()) {
			QPainter p(this);
			PainterHighQualityEnabler hq(p);
			QLinearGradient bg(0, 0, 0, height());
			bg.setColorAt(0.0, QColor(12, 13, 18));
			bg.setColorAt(1.0, QColor(7, 8, 12));
			p.fillRect(rect(), bg);

			const int cx = width() / 2;
			const int cy = height() / 2;
			PaintGlossyPill(
				p,
				QRectF(cx - 34, cy - 34, 68, 68),
				34.0,
				WithAlpha(st::activeButtonBg->c, 42),
				WithAlpha(st::activeButtonBg->c, 120),
				true);
			// Play triangle emblem
			QPainterPath tri;
			tri.moveTo(cx - 10, cy - 14);
			tri.lineTo(cx + 16, cy);
			tri.lineTo(cx - 10, cy + 14);
			tri.closeSubpath();
			p.setPen(Qt::NoPen);
			p.setBrush(st::activeButtonBg->c);
			p.drawPath(tri);

			p.setFont(st::semiboldFont);
			p.setPen(QColor(235, 238, 248));
			const QString headline = _statusMsg.isEmpty()
				? u"Somethinggram ANGLE Media Player (4x MSAA)"_q
				: _statusMsg;
			p.drawText(
				QRect(24, cy + 48, width() - 48, 44),
				Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
				headline);
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (!_owner) return;
		if (e->button() == Qt::LeftButton) {
			_owner->handleVideoSingleClick();
		} else if (e->button() == Qt::RightButton) {
			_owner->handleVideoContextMenu(e->globalPosition().toPoint());
		} else if (e->button() == Qt::MiddleButton) {
			_owner->handleVideoMiddleClick();
		} else if (e->button() == Qt::BackButton) {
			_owner->handleVideoXButton(false);
		} else if (e->button() == Qt::ForwardButton) {
			_owner->handleVideoXButton(true);
		}
		e->accept();
	}

	void mouseDoubleClickEvent(QMouseEvent *e) override {
		if (_owner && e->button() == Qt::LeftButton) {
			_owner->handleVideoDoubleClick();
			e->accept();
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_owner) {
			_owner->handleVideoMouseMove(mapTo(_owner, e->pos()));
		}
		QOpenGLWidget::mouseMoveEvent(e);
	}

	void wheelEvent(QWheelEvent *e) override {
		if (_owner) {
			const int delta = e->angleDelta().y();
			const auto mods = e->modifiers();
			_owner->handleVideoWheel(
				delta,
				mods.testFlag(Qt::ShiftModifier),
				mods.testFlag(Qt::ControlModifier));
			e->accept();
		}
	}

private:
	SgMediaPlayerWindow *_owner = nullptr;
	SgMpvPlayer *_player = nullptr;
	QString _statusMsg;
};

// ============================================================================
// 2. SgAngleResizeHandle — Zero-Flicker Glossy Splitter Handle (#157)
// ============================================================================
class SgAngleResizeHandle final : public Ui::RpWidget {
public:
	SgAngleResizeHandle(QWidget *parent, Qt::Orientation orientation, std::function<void(int)> onDelta)
	: Ui::RpWidget(parent)
	, _orientation(orientation)
	, _onDelta(std::move(onDelta)) {
		setCursor(_orientation == Qt::Horizontal ? Qt::SizeHorCursor : Qt::SizeVerCursor);
		setMouseTracking(true);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);
		const QColor bg = (_dragging || _hovered)
			? WithAlpha(st::activeButtonBg->c, _dragging ? 150 : 85)
			: WithAlpha(st::windowSubTextFg->c, 28);
		p.fillRect(rect(), bg);
	}

	void enterEventHook(QEnterEvent *) override { _hovered = true; update(); }
	void leaveEventHook(QEvent *) override { _hovered = false; update(); }

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton) {
			_dragging = true;
			_lastGlobal = e->globalPosition().toPoint();
			update();
			e->accept();
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_dragging && _onDelta) {
			const QPoint cur = e->globalPosition().toPoint();
			const int delta = (_orientation == Qt::Horizontal)
				? (cur.x() - _lastGlobal.x())
				: (cur.y() - _lastGlobal.y());
			if (delta != 0) {
				_lastGlobal = cur;
				_onDelta(delta);
			}
			e->accept();
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (_dragging && e->button() == Qt::LeftButton) {
			_dragging = false;
			update();
			e->accept();
		}
	}

private:
	Qt::Orientation _orientation;
	std::function<void(int)> _onDelta;
	bool _hovered = false;
	bool _dragging = false;
	QPoint _lastGlobal;
};

// ============================================================================
// 3. SgAngleTopMenuBar — Glossy Native Options Bar (Zero QMenuBar, #159/#166)
// ============================================================================
class SgAngleTopMenuBar final : public Ui::RpWidget {
public:
	explicit SgAngleTopMenuBar(
		QWidget *parent,
		std::function<void(const QString &, const QPoint &)> onMenuTriggered)
	: Ui::RpWidget(parent)
	, _onMenuTriggered(std::move(onMenuTriggered)) {
		setMouseTracking(true);
		_items = {
			u"File"_q, u"View"_q, u"Play"_q, u"Navigate"_q,
			u"Audio"_q, u"Subtitles"_q, u"Video"_q, u"Playlist"_q, u"Help"_q
		};
	}

	void setFullscreenGlass(bool glass) {
		_glass = glass;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);

		const QColor baseBg = _glass
			? WithAlpha(st::windowBg->c, 214)
			: st::windowBg->c;
		p.fillRect(rect(), baseBg);
		// Subtle glossy bottom divider
		p.fillRect(QRect(0, height() - 1, width(), 1), WithAlpha(st::windowSubTextFg->c, 34));

		p.setFont(st::normalFont);
		_itemRects.clear();
		int x = 8;
		const QFontMetrics fm(st::normalFont);
		for (int i = 0; i < _items.size(); ++i) {
			const int w = fm.horizontalAdvance(_items[i]) + 18;
			const QRect r(x, 3, w, height() - 6);
			_itemRects.push_back(r);
			if (i == _hoveredIdx) {
				PaintGlossyPill(
					p, r, 6.0,
					WithAlpha(st::activeButtonBg->c, 36),
					WithAlpha(st::activeButtonBg->c, 90),
					true);
				p.setPen(st::windowActiveTextFg->c);
			} else {
				p.setPen(st::windowFg->c);
			}
			p.drawText(r, Qt::AlignCenter, _items[i]);
			x += w + 2;
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		int hit = -1;
		for (int i = 0; i < _itemRects.size(); ++i) {
			if (_itemRects[i].contains(e->pos())) {
				hit = i;
				break;
			}
		}
		if (hit != _hoveredIdx) {
			_hoveredIdx = hit;
			setCursor(hit >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
			update();
		}
	}

	void leaveEventHook(QEvent *) override {
		_hoveredIdx = -1;
		update();
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _hoveredIdx >= 0 && _hoveredIdx < _items.size()) {
			const QPoint popupPos = mapToGlobal(QPoint(_itemRects[_hoveredIdx].left(), height()));
			if (_onMenuTriggered) {
				_onMenuTriggered(_items[_hoveredIdx], popupPos);
			}
			e->accept();
		}
	}

private:
	QStringList _items;
	QVector<QRect> _itemRects;
	int _hoveredIdx = -1;
	bool _glass = false;
	std::function<void(const QString &, const QPoint &)> _onMenuTriggered;
};

// ============================================================================
// 4. SgAngleThumbPreview — Glossy ANGLE Seekbar Thumbnail Card (#160)
// ============================================================================
class SgAngleThumbPreview final : public Ui::RpWidget {
public:
	explicit SgAngleThumbPreview(QWidget *parent)
	: Ui::RpWidget(parent) {
		setAttribute(Qt::WA_TransparentForMouseEvents, true);
		resize(248, 168);
		hide();
	}

	void setTimeAndImage(double sec, const QImage &img) {
		_timeText = FormatTime(sec);
		_image = img;
		update();
	}

	void setLoadingTime(double sec) {
		_timeText = FormatTime(sec);
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);

		const QRectF card = QRectF(rect()).adjusted(2, 2, -2, -2);
		PaintGlossyPill(
			p, card, 10.0,
			WithAlpha(st::windowBg->c, 238),
			WithAlpha(st::activeButtonBg->c, 130),
			true);

		const QRect imgRect(8, 8, width() - 16, height() - 36);
		QPainterPath clipPath;
		clipPath.addRoundedRect(imgRect, 6.0, 6.0);
		p.save();
		p.setClipPath(clipPath);
		if (!_image.isNull()) {
			p.drawImage(imgRect, _image);
		} else {
			p.fillRect(imgRect, QColor(14, 15, 22));
			p.setFont(st::normalFont);
			p.setPen(st::windowSubTextFg->c);
			p.drawText(imgRect, Qt::AlignCenter, u"Previewing frame..."_q);
		}
		p.restore();

		p.setFont(st::semiboldFont);
		p.setPen(st::windowFg->c);
		p.drawText(QRect(8, height() - 26, width() - 16, 20), Qt::AlignCenter, _timeText);
	}

private:
	QString _timeText;
	QImage _image;
};

// ============================================================================
// 5. SgAngleControlBar — Locked Min-Height (108px) Glossy ANGLE Controls (#157/#159/#160/#166)
// ============================================================================
class SgAngleControlBar final : public Ui::RpWidget {
public:
	struct Callbacks {
		std::function<void(double)> onSeek;
		std::function<void(double, const QPoint &)> onSeekHover;
		std::function<void()> onSeekHoverLeave;
		std::function<void()> onPlayPause;
		std::function<void()> onStop;
		std::function<void()> onPrev;
		std::function<void()> onNext;
		std::function<void()> onFrameBack;
		std::function<void()> onFrameFwd;
		std::function<void()> onMute;
		std::function<void(int)> onVolume;
		std::function<void()> onTogglePlaylist;
		std::function<void()> onSettings;
		std::function<void()> onFullscreen;
		std::function<void(const QPoint &)> onAudioMenu;
		std::function<void(const QPoint &)> onSubMenu;
		std::function<void(const QPoint &)> onVideoMenu;
		std::function<void(const QPoint &)> onChaptersMenu;
		std::function<void()> onPrevChapter;
		std::function<void()> onNextChapter;
		std::function<void()> onAbLoop;
		std::function<void(const QPoint &)> onSpeedMenu;
		std::function<void()> onRepeat;
		std::function<void()> onShuffle;
		std::function<void()> onScreenshot;
		std::function<void()> onMediaInfo;
	};

	SgAngleControlBar(QWidget *parent, Callbacks cb)
	: Ui::RpWidget(parent)
	, _cb(std::move(cb)) {
		setMouseTracking(true);
	}

	void setFullscreenGlass(bool glass) { _glass = glass; update(); }
	void setPosition(double sec) { if (!_draggingSeek) { _position = sec; update(); } }
	void setDuration(double sec) { _duration = std::max(0.0, sec); update(); }
	void setCacheTime(double sec) { _cacheTime = std::max(0.0, sec); update(); }
	void setPaused(bool paused) { _paused = paused; update(); }
	void setMuted(bool muted) { _muted = muted; update(); }
	void setVolume(int vol) { _volume = std::clamp(vol, 0, 200); update(); }
	void setSpeed(double spd) { _speed = spd; update(); }
	void setChapters(const QVector<MpvChapter> &chs) { _chapters = chs; update(); }
	void setAbLoop(double a, double b) { _abA = a; _abB = b; update(); }
	void setAudioCount(int n) { _audioCount = n; update(); }
	void setRepeatMode(MpvRepeatMode m) { _repeat = m; update(); }
	void setShuffle(bool s) { _shuffle = s; update(); }
	void setPlaylistOpen(bool open) { _playlistOpen = open; update(); }
	void setStatusText(const QString &left, const QString &right) {
		_statusLeft = left;
		_statusRight = right;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);

		const QColor bg = _glass ? WithAlpha(st::windowBg->c, 220) : st::windowBg->c;
		p.fillRect(rect(), bg);
		p.fillRect(QRect(0, 0, width(), 1), WithAlpha(st::windowSubTextFg->c, 36));

		_buttons.clear();

		// --- 1. Seekbar strip (y = 8..24) ---
		_seekRect = QRect(14, 8, std::max(60, width() - 28), 16);
		const qreal trackY = _seekRect.center().y();
		const QRectF trackBg(_seekRect.left(), trackY - 3.0, _seekRect.width(), 6.0);
		PaintGlossyPill(p, trackBg, 3.0, WithAlpha(st::windowSubTextFg->c, 45), Qt::transparent, false);

		const double dur = (_duration > 0.0) ? _duration : 1.0;
		const double frac = std::clamp(_position / dur, 0.0, 1.0);
		const double cacheFrac = std::clamp((_position + _cacheTime) / dur, 0.0, 1.0);

		if (cacheFrac > frac) {
			const QRectF cacheR(trackBg.left(), trackBg.top(), trackBg.width() * cacheFrac, trackBg.height());
			p.setPen(Qt::NoPen);
			p.setBrush(WithAlpha(st::activeButtonBg->c, 70));
			p.drawRoundedRect(cacheR, 3.0, 3.0);
		}
		if (frac > 0.0) {
			const QRectF fillR(trackBg.left(), trackBg.top(), trackBg.width() * frac, trackBg.height());
			PaintGlossyPill(p, fillR, 3.0, st::activeButtonBg->c, Qt::transparent, true);
		}
		// Chapter ticks
		p.setPen(QPen(WithAlpha(st::windowFg->c, 165), 1.5));
		for (const auto &ch : _chapters) {
			if (ch.timeSec > 0.0 && ch.timeSec < _duration) {
				const qreal cx = trackBg.left() + trackBg.width() * (ch.timeSec / dur);
				p.drawLine(QPointF(cx, trackBg.top() - 2.0), QPointF(cx, trackBg.bottom() + 2.0));
			}
		}
		// Scrubber thumb
		const qreal thumbX = trackBg.left() + trackBg.width() * frac;
		const qreal thumbR = _seekHovered || _draggingSeek ? 7.0 : 5.5;
		PaintGlossyPill(
			p,
			QRectF(thumbX - thumbR, trackY - thumbR, thumbR * 2.0, thumbR * 2.0),
			thumbR,
			st::activeButtonBg->c,
			QColor(255, 255, 255, 180),
			true);

		// --- 2. Row 1: Transport + Time + Volume + Right Utility (y = 28..56) ---
		const int r1Y = 28;
		const int r1H = 26;
		int x = 14;
		auto addBtn = [&](const QString &id, const QString &label, int w, int y, int h, bool active = false) {
			const QRect r(x, y, w, h);
			_buttons.push_back({ id, r });
			const bool hov = (_hoveredId == id);
			const QColor fill = active
				? WithAlpha(st::activeButtonBg->c, hov ? 235 : 195)
				: WithAlpha(st::windowBgOver->c, hov ? 245 : 175);
			const QColor border = active
				? WithAlpha(st::activeButtonBg->c, 220)
				: WithAlpha(st::windowSubTextFg->c, hov ? 120 : 55);
			PaintGlossyPill(p, r, 6.0, fill, border, true);
			p.setFont(st::semiboldFont);
			p.setPen(active ? st::activeButtonFg->c : st::windowFg->c);
			p.drawText(r, Qt::AlignCenter, label);
			x += w + 5;
		};

		addBtn(u"play"_q, _paused ? u"▶"_q : u"⏸"_q, 32, r1Y, r1H, !_paused);
		addBtn(u"stop"_q, u"■"_q, 28, r1Y, r1H);
		addBtn(u"prev"_q, u"⏮"_q, 28, r1Y, r1H);
		addBtn(u"next"_q, u"⏭"_q, 28, r1Y, r1H);
		addBtn(u"fback"_q, u"◁"_q, 26, r1Y, r1H);
		addBtn(u"ffwd"_q, u"▷"_q, 26, r1Y, r1H);

		// Crisp time display
		p.setFont(st::normalFont);
		p.setPen(st::windowFg->c);
		const QString timeStr = FormatTime(_position) + u" / "_q + FormatTime(_duration);
		p.drawText(QRect(x + 4, r1Y, 130, r1H), Qt::AlignVCenter | Qt::AlignLeft, timeStr);

		// Right-aligned cluster on Row 1: Mute + Volume Slider + % + Playlist + Settings + Fullscreen
		int rx = width() - 14;
		auto addRightBtn = [&](const QString &id, const QString &label, int w, int y, int h, bool active = false) {
			rx -= w;
			const QRect r(rx, y, w, h);
			_buttons.push_back({ id, r });
			const bool hov = (_hoveredId == id);
			const QColor fill = active
				? WithAlpha(st::activeButtonBg->c, hov ? 235 : 195)
				: WithAlpha(st::windowBgOver->c, hov ? 245 : 175);
			const QColor border = active
				? WithAlpha(st::activeButtonBg->c, 220)
				: WithAlpha(st::windowSubTextFg->c, hov ? 120 : 55);
			PaintGlossyPill(p, r, 6.0, fill, border, true);
			p.setFont(st::semiboldFont);
			p.setPen(active ? st::activeButtonFg->c : st::windowFg->c);
			p.drawText(r, Qt::AlignCenter, label);
			rx -= 5;
		};

		addRightBtn(u"fs"_q, u"⛶"_q, 30, r1Y, r1H);
		addRightBtn(u"settings"_q, u"⚙"_q, 30, r1Y, r1H);
		addRightBtn(u"playlist"_q, u"☰"_q, 30, r1Y, r1H, _playlistOpen);

		// Volume percentage label
		rx -= 40;
		p.setFont(st::normalFont);
		p.setPen(st::windowSubTextFg->c);
		p.drawText(QRect(rx, r1Y, 38, r1H), Qt::AlignVCenter | Qt::AlignRight, QString("%1%").arg(_volume));
		rx -= 6;

		// Volume slider
		const int volW = 84;
		rx -= volW;
		_volRect = QRect(rx, r1Y + 5, volW, r1H - 10);
		const qreal vy = _volRect.center().y();
		const QRectF vTrack(_volRect.left(), vy - 2.5, _volRect.width(), 5.0);
		PaintGlossyPill(p, vTrack, 2.5, WithAlpha(st::windowSubTextFg->c, 50), Qt::transparent, false);
		const double vFrac = _muted ? 0.0 : std::clamp(_volume / 100.0, 0.0, 1.0);
		if (vFrac > 0.0) {
			PaintGlossyPill(p, QRectF(vTrack.left(), vTrack.top(), vTrack.width() * vFrac, 5.0), 2.5, st::activeButtonBg->c, Qt::transparent, true);
		}
		const qreal vx = vTrack.left() + vTrack.width() * vFrac;
		PaintGlossyPill(p, QRectF(vx - 5.0, vy - 5.0, 10.0, 10.0), 5.0, st::activeButtonBg->c, QColor(255, 255, 255, 180), true);
		rx -= 6;

		addRightBtn(u"mute"_q, _muted ? u"🔇"_q : u"🔊"_q, 30, r1Y, r1H, _muted);

		// --- 3. Row 2: MPC-HC Track/Chapter/Speed Pills (y = 59..84) ---
		// Guaranteed zero overlap with Row 1 (r1Y+r1H = 54 < 59) because kMinControlBarHeight = 108!
		const int r2Y = 59;
		const int r2H = 24;
		x = 14;
		addBtn(u"audio"_q, _audioCount > 0 ? QString("Audio (%1)").arg(_audioCount) : u"Audio"_q, 66, r2Y, r2H);
		addBtn(u"sub"_q, u"Sub"_q, 46, r2Y, r2H);
		addBtn(u"video"_q, u"Video"_q, 52, r2Y, r2H);
		addBtn(u"ch"_q, QString("Ch (%1)").arg(_chapters.size()), 56, r2Y, r2H);
		addBtn(u"pch"_q, u"«Ch"_q, 38, r2Y, r2H);
		addBtn(u"nch"_q, u"Ch»"_q, 38, r2Y, r2H);
		const bool abActive = (_abA >= 0.0 || _abB >= 0.0);
		addBtn(u"ab"_q, abActive ? u"A-B*"_q : u"A-B"_q, 42, r2Y, r2H, abActive);
		addBtn(u"speed"_q, QString("%1x").arg(_speed, 0, 'f', 1), 46, r2Y, r2H, std::abs(_speed - 1.0) > 0.02);

		rx = width() - 14;
		addRightBtn(u"info"_q, u"i"_q, 26, r2Y, r2H);
		addRightBtn(u"shot"_q, u"📷"_q, 28, r2Y, r2H);
		addRightBtn(u"shuffle"_q, u"🔀"_q, 28, r2Y, r2H, _shuffle);
		const QString repLbl = (_repeat == MpvRepeatMode::One) ? u"🔂"_q : u"🔁"_q;
		addRightBtn(u"repeat"_q, repLbl, 28, r2Y, r2H, _repeat != MpvRepeatMode::Off);

		// --- 4. Status Telemetry Strip (y = 87..height-3) ---
		const int stY = height() - 20;
		p.setFont(st::normalFont);
		p.setPen(st::windowSubTextFg->c);
		p.drawText(QRect(14, stY, width() / 2 - 14, 18), Qt::AlignVCenter | Qt::AlignLeft, _statusLeft);
		p.drawText(QRect(width() / 2, stY, width() / 2 - 14, 18), Qt::AlignVCenter | Qt::AlignRight, _statusRight);
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_draggingSeek) {
			const double sec = posToSeekSec(e->pos().x());
			_position = sec;
			update();
			if (_cb.onSeekHover) {
				_cb.onSeekHover(sec, mapToGlobal(QPoint(e->pos().x(), _seekRect.top())));
			}
			return;
		}
		if (_draggingVol) {
			const int vol = posToVolume(e->pos().x());
			_volume = vol;
			update();
			if (_cb.onVolume) {
				_cb.onVolume(vol);
			}
			return;
		}
		const bool inSeek = _seekRect.adjusted(0, -4, 0, 4).contains(e->pos());
		if (inSeek) {
			_seekHovered = true;
			setCursor(Qt::PointingHandCursor);
			if (_cb.onSeekHover && _duration > 0.0) {
				_cb.onSeekHover(posToSeekSec(e->pos().x()), mapToGlobal(QPoint(e->pos().x(), _seekRect.top())));
			}
			update();
			return;
		} else if (_seekHovered) {
			_seekHovered = false;
			if (_cb.onSeekHoverLeave) {
				_cb.onSeekHoverLeave();
			}
			update();
		}

		QString hit;
		for (const auto &b : _buttons) {
			if (b.rect.contains(e->pos())) {
				hit = b.id;
				break;
			}
		}
		if (hit != _hoveredId) {
			_hoveredId = hit;
			setCursor((!hit.isEmpty() || _volRect.contains(e->pos())) ? Qt::PointingHandCursor : Qt::ArrowCursor);
			update();
		}
	}

	void leaveEventHook(QEvent *) override {
		_hoveredId.clear();
		if (_seekHovered) {
			_seekHovered = false;
			if (_cb.onSeekHoverLeave) {
				_cb.onSeekHoverLeave();
			}
		}
		update();
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		if (_seekRect.adjusted(0, -4, 0, 4).contains(e->pos())) {
			_draggingSeek = true;
			const double sec = posToSeekSec(e->pos().x());
			_position = sec;
			update();
			if (_cb.onSeek) _cb.onSeek(sec);
			e->accept();
			return;
		}
		if (_volRect.adjusted(-4, -4, 4, 4).contains(e->pos())) {
			_draggingVol = true;
			const int vol = posToVolume(e->pos().x());
			_volume = vol;
			update();
			if (_cb.onVolume) _cb.onVolume(vol);
			e->accept();
			return;
		}
		for (const auto &b : _buttons) {
			if (!b.rect.contains(e->pos())) continue;
			const QPoint gpos = mapToGlobal(QPoint(b.rect.left(), b.rect.top()));
			if (b.id == u"play"_q && _cb.onPlayPause) _cb.onPlayPause();
			else if (b.id == u"stop"_q && _cb.onStop) _cb.onStop();
			else if (b.id == u"prev"_q && _cb.onPrev) _cb.onPrev();
			else if (b.id == u"next"_q && _cb.onNext) _cb.onNext();
			else if (b.id == u"fback"_q && _cb.onFrameBack) _cb.onFrameBack();
			else if (b.id == u"ffwd"_q && _cb.onFrameFwd) _cb.onFrameFwd();
			else if (b.id == u"mute"_q && _cb.onMute) _cb.onMute();
			else if (b.id == u"playlist"_q && _cb.onTogglePlaylist) _cb.onTogglePlaylist();
			else if (b.id == u"settings"_q && _cb.onSettings) _cb.onSettings();
			else if (b.id == u"fs"_q && _cb.onFullscreen) _cb.onFullscreen();
			else if (b.id == u"audio"_q && _cb.onAudioMenu) _cb.onAudioMenu(gpos);
			else if (b.id == u"sub"_q && _cb.onSubMenu) _cb.onSubMenu(gpos);
			else if (b.id == u"video"_q && _cb.onVideoMenu) _cb.onVideoMenu(gpos);
			else if (b.id == u"ch"_q && _cb.onChaptersMenu) _cb.onChaptersMenu(gpos);
			else if (b.id == u"pch"_q && _cb.onPrevChapter) _cb.onPrevChapter();
			else if (b.id == u"nch"_q && _cb.onNextChapter) _cb.onNextChapter();
			else if (b.id == u"ab"_q && _cb.onAbLoop) _cb.onAbLoop();
			else if (b.id == u"speed"_q && _cb.onSpeedMenu) _cb.onSpeedMenu(gpos);
			else if (b.id == u"repeat"_q && _cb.onRepeat) _cb.onRepeat();
			else if (b.id == u"shuffle"_q && _cb.onShuffle) _cb.onShuffle();
			else if (b.id == u"shot"_q && _cb.onScreenshot) _cb.onScreenshot();
			else if (b.id == u"info"_q && _cb.onMediaInfo) _cb.onMediaInfo();
			e->accept();
			return;
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton) {
			if (_draggingSeek) {
				_draggingSeek = false;
				if (_cb.onSeek) _cb.onSeek(posToSeekSec(e->pos().x()));
			}
			_draggingVol = false;
		}
	}

private:
	struct BtnHit { QString id; QRect rect; };

	double posToSeekSec(int x) const {
		if (_seekRect.width() <= 0 || _duration <= 0.0) return 0.0;
		const double frac = std::clamp(double(x - _seekRect.left()) / double(_seekRect.width()), 0.0, 1.0);
		return frac * _duration;
	}

	int posToVolume(int x) const {
		if (_volRect.width() <= 0) return 100;
		const double frac = std::clamp(double(x - _volRect.left()) / double(_volRect.width()), 0.0, 1.0);
		return static_cast<int>(std::lround(frac * 100.0));
	}

	Callbacks _cb;
	QVector<BtnHit> _buttons;
	QRect _seekRect;
	QRect _volRect;
	QString _hoveredId;
	bool _glass = false;
	bool _seekHovered = false;
	bool _draggingSeek = false;
	bool _draggingVol = false;
	bool _paused = true;
	bool _muted = false;
	bool _shuffle = false;
	bool _playlistOpen = true;
	MpvRepeatMode _repeat = MpvRepeatMode::Off;
	double _position = 0.0;
	double _duration = 0.0;
	double _cacheTime = 0.0;
	double _speed = 1.0;
	double _abA = -1.0;
	double _abB = -1.0;
	int _volume = 100;
	int _audioCount = 0;
	QVector<MpvChapter> _chapters;
	QString _statusLeft = u"Ready"_q;
	QString _statusRight;
};

// ============================================================================
// 6. SgAnglePlaylistDrawer — Authentic MPC-HC 2-Column Playlist + ANGLE Glossy Scrollbars (#160/#161/#164)
// ============================================================================
class SgAnglePlaylistDrawer final : public Ui::RpWidget {
public:
	struct Callbacks {
		std::function<void()> onClose;
		std::function<void(int)> onActivateRow;
		std::function<void(int, const QPoint &)> onContextMenu;
		std::function<void()> onDeleteSelected;
	};

	SgAnglePlaylistDrawer(QWidget *parent, Callbacks cb)
	: Ui::RpWidget(parent)
	, _cb(std::move(cb)) {
		setMouseTracking(true);
		setFocusPolicy(Qt::StrongFocus);
	}

	void setFullscreenGlass(bool glass) { _glass = glass; update(); }

	void setItems(const QVector<MpvPlaylistItem> &items, int currentIndex) {
		_items = items;
		_currentIndex = currentIndex;
		// Prune out-of-range selections
		QVector<int> validSel;
		for (int idx : _selectedRows) {
			if (idx >= 0 && idx < _items.size()) {
				validSel.push_back(idx);
			}
		}
		_selectedRows = validSel;
		clampScroll();
		update();
	}

	void selectSingleRow(int row) {
		_selectedRows.clear();
		if (row >= 0 && row < _items.size()) {
			_selectedRows.push_back(row);
			_anchorRow = row;
			ensureRowVisible(row);
		}
		update();
	}

	[[nodiscard]] QVector<int> selectedRows() const {
		if (!_selectedRows.isEmpty()) {
			return _selectedRows;
		}
		if (_currentIndex >= 0 && _currentIndex < _items.size()) {
			return { _currentIndex };
		}
		return {};
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);

		const QColor bg = _glass ? WithAlpha(st::windowBg->c, 224) : st::windowBg->c;
		p.fillRect(rect(), bg);
		p.fillRect(QRect(0, 0, 1, height()), WithAlpha(st::windowSubTextFg->c, 36));

		// Header (y = 0..34)
		const int hdrH = 34;
		p.fillRect(QRect(1, 0, width() - 1, hdrH), WithAlpha(st::windowBgOver->c, _glass ? 130 : 210));
		p.setFont(st::semiboldFont);
		p.setPen(st::windowFg->c);
		const QString hdrText = _items.isEmpty()
			? u"Playlist"_q
			: QString("Playlist (%1)").arg(_items.size());
		p.drawText(QRect(12, 0, width() - 44, hdrH), Qt::AlignVCenter | Qt::AlignLeft, hdrText);

		// Close button
		_closeRect = QRect(width() - 30, 5, 24, 24);
		if (_closeHovered) {
			PaintGlossyPill(p, _closeRect, 6.0, WithAlpha(st::activeButtonBg->c, 45), WithAlpha(st::activeButtonBg->c, 95), true);
		}
		p.setPen(st::windowSubTextFg->c);
		p.drawText(_closeRect, Qt::AlignCenter, u"✕"_q);
		p.fillRect(QRect(1, hdrH - 1, width() - 1, 1), WithAlpha(st::windowSubTextFg->c, 30));

		// List viewport area
		const int sbThick = 9;
		const int contentTop = hdrH;
		const int contentW = std::max(40, width() - sbThick - 4);
		const int contentH = std::max(40, height() - contentTop - sbThick - 4);
		_listRect = QRect(2, contentTop, contentW, contentH);

		// Compute max text width for smooth horizontal scrolling
		const QFontMetrics fm(st::normalFont);
		_maxContentWidth = contentW;
		for (int i = 0; i < _items.size(); ++i) {
			const int tw = 42 + fm.horizontalAdvance(_items[i].title) + 64;
			if (tw > _maxContentWidth) _maxContentWidth = tw;
		}
		clampScroll();

		p.save();
		p.setClipRect(_listRect);
		for (int i = 0; i < _items.size(); ++i) {
			const int ry = contentTop + i * kRowHeight - _scrollY;
			if (ry + kRowHeight < contentTop || ry > _listRect.bottom()) {
				continue;
			}
			const QRect rowR(_listRect.left() + 4, ry + 1, _listRect.width() - 8, kRowHeight - 2);
			const bool isCur = (i == _currentIndex);
			const bool isSel = _selectedRows.contains(i);
			const bool isHov = (i == _hoveredRow);

			if (isCur || isSel || isHov) {
				const QColor fill = isCur
					? WithAlpha(st::activeButtonBg->c, 42)
					: (isSel ? WithAlpha(st::activeButtonBg->c, 28) : WithAlpha(st::windowBgOver->c, 180));
				const QColor border = isCur
					? WithAlpha(st::activeButtonBg->c, 120)
					: Qt::transparent;
				PaintGlossyPill(p, rowR, 6.0, fill, border, isCur);
			}

			// Authentic MPC-HC 2-Column Layout (#161):
			// Left column: subtle clean row index (1.) + active play triangle + crisp title (NO ugly brackets!)
			// Right column: right-aligned duration (MM:SS)
			const int durW = (_items[i].durationSec > 0.0) ? 52 : 0;
			const int leftX = rowR.left() + 8 - _scrollX;

			p.setFont(isCur ? st::semiboldFont : st::normalFont);
			// Clean MPC-HC index number
			p.setPen(isCur ? st::windowActiveTextFg->c : st::windowSubTextFg->c);
			const QString idxStr = isCur
				? QString("▶ %1.").arg(i + 1)
				: QString("%1.").arg(i + 1);
			p.drawText(QRect(leftX, rowR.top(), 36, rowR.height()), Qt::AlignVCenter | Qt::AlignLeft, idxStr);

			// Clean title
			p.setPen(isCur ? st::windowActiveTextFg->c : st::windowFg->c);
			const int titleW = std::max(60, _maxContentWidth - 46 - durW);
			p.drawText(QRect(leftX + 36, rowR.top(), titleW, rowR.height()), Qt::AlignVCenter | Qt::AlignLeft, _items[i].title);

			// Right-aligned duration column (pinned to right edge of row)
			if (durW > 0) {
				const QRect durR(rowR.right() - durW - 6, rowR.top(), durW, rowR.height());
				p.fillRect(durR, bg);
				p.setFont(st::normalFont);
				p.setPen(st::windowSubTextFg->c);
				p.drawText(durR, Qt::AlignVCenter | Qt::AlignRight, FormatTime(_items[i].durationSec));
			}
		}
		p.restore();

		// --- ANGLE Glossy Theme-Bound Vertical Scrollbar (#160) ---
		const int totalH = _items.size() * kRowHeight;
		_vScrollTrack = QRect(width() - sbThick - 2, contentTop + 2, sbThick, contentH - 4);
		if (totalH > contentH) {
			PaintGlossyPill(p, _vScrollTrack, 4.0, WithAlpha(st::scrollBg->c, 160), Qt::transparent, false);
			const int thumbH = std::max(28, int(qreal(contentH) / totalH * _vScrollTrack.height()));
			const int maxScrollY = std::max(1, totalH - contentH);
			const int thumbY = _vScrollTrack.top() + int(qreal(_scrollY) / maxScrollY * (_vScrollTrack.height() - thumbH));
			_vScrollThumb = QRect(_vScrollTrack.left() + 1, thumbY, sbThick - 2, thumbH);
			PaintGlossyPill(
				p, _vScrollThumb, 3.5,
				_draggingVScroll ? st::scrollBarBgOver->c : st::scrollBarBg->c,
				WithAlpha(st::activeButtonBg->c, 60),
				true);
		} else {
			_vScrollThumb = QRect();
		}

		// --- ANGLE Glossy Theme-Bound Horizontal Scrollbar (#160) ---
		_hScrollTrack = QRect(4, height() - sbThick - 2, contentW - 4, sbThick);
		if (_maxContentWidth > contentW) {
			PaintGlossyPill(p, _hScrollTrack, 4.0, WithAlpha(st::scrollBg->c, 160), Qt::transparent, false);
			const int thumbW = std::max(36, int(qreal(contentW) / _maxContentWidth * _hScrollTrack.width()));
			const int maxScrollX = std::max(1, _maxContentWidth - contentW);
			const int thumbX = _hScrollTrack.left() + int(qreal(_scrollX) / maxScrollX * (_hScrollTrack.width() - thumbW));
			_hScrollThumb = QRect(thumbX, _hScrollTrack.top() + 1, thumbW, sbThick - 2);
			PaintGlossyPill(
				p, _hScrollThumb, 3.5,
				_draggingHScroll ? st::scrollBarBgOver->c : st::scrollBarBg->c,
				WithAlpha(st::activeButtonBg->c, 60),
				true);
		} else {
			_hScrollThumb = QRect();
		}
	}

	void wheelEvent(QWheelEvent *e) override {
		if (e->modifiers().testFlag(Qt::ShiftModifier) || std::abs(e->angleDelta().x()) > std::abs(e->angleDelta().y())) {
			const int dx = (e->angleDelta().x() != 0) ? e->angleDelta().x() : e->angleDelta().y();
			_scrollX -= dx / 2;
		} else {
			_scrollY -= e->angleDelta().y() / 2;
		}
		clampScroll();
		update();
		e->accept();
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_draggingVScroll) {
			const int totalH = _items.size() * kRowHeight;
			const int maxScrollY = std::max(1, totalH - _listRect.height());
			const int trackSpan = std::max(1, _vScrollTrack.height() - _vScrollThumb.height());
			const int dy = e->pos().y() - _dragStartPos.y();
			_scrollY = _dragStartScroll + int(qreal(dy) / trackSpan * maxScrollY);
			clampScroll();
			update();
			return;
		}
		if (_draggingHScroll) {
			const int maxScrollX = std::max(1, _maxContentWidth - _listRect.width());
			const int trackSpan = std::max(1, _hScrollTrack.width() - _hScrollThumb.width());
			const int dx = e->pos().x() - _dragStartPos.x();
			_scrollX = _dragStartScroll + int(qreal(dx) / trackSpan * maxScrollX);
			clampScroll();
			update();
			return;
		}
		const bool ch = _closeRect.contains(e->pos());
		const int hr = rowAt(e->pos());
		if (ch != _closeHovered || hr != _hoveredRow) {
			_closeHovered = ch;
			_hoveredRow = hr;
			setCursor((ch || hr >= 0) ? Qt::PointingHandCursor : Qt::ArrowCursor);
			update();
		}
	}

	void leaveEventHook(QEvent *) override {
		_closeHovered = false;
		_hoveredRow = -1;
		update();
	}

	void mousePressEvent(QMouseEvent *e) override {
		setFocus();
		if (e->button() == Qt::LeftButton) {
			if (_closeRect.contains(e->pos())) {
				if (_cb.onClose) _cb.onClose();
				e->accept();
				return;
			}
			if (!_vScrollThumb.isNull() && _vScrollThumb.contains(e->pos())) {
				_draggingVScroll = true;
				_dragStartPos = e->pos();
				_dragStartScroll = _scrollY;
				update();
				return;
			}
			if (!_hScrollThumb.isNull() && _hScrollThumb.contains(e->pos())) {
				_draggingHScroll = true;
				_dragStartPos = e->pos();
				_dragStartScroll = _scrollX;
				update();
				return;
			}
			const int row = rowAt(e->pos());
			if (row >= 0) {
				if (e->modifiers().testFlag(Qt::ControlModifier)) {
					if (_selectedRows.contains(row)) _selectedRows.removeAll(row);
					else _selectedRows.push_back(row);
					_anchorRow = row;
				} else if (e->modifiers().testFlag(Qt::ShiftModifier) && _anchorRow >= 0) {
					_selectedRows.clear();
					const int lo = std::min(_anchorRow, row);
					const int hi = std::max(_anchorRow, row);
					for (int r = lo; r <= hi; ++r) _selectedRows.push_back(r);
				} else {
					_selectedRows = { row };
					_anchorRow = row;
				}
				update();
			}
		} else if (e->button() == Qt::RightButton) {
			const int row = rowAt(e->pos());
			if (row >= 0 && !_selectedRows.contains(row)) {
				_selectedRows = { row };
				_anchorRow = row;
				update();
			}
			if (_cb.onContextMenu) {
				_cb.onContextMenu(row, e->globalPosition().toPoint());
			}
		}
	}

	void mouseReleaseEvent(QMouseEvent *) override {
		_draggingVScroll = false;
		_draggingHScroll = false;
		update();
	}

	void mouseDoubleClickEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton) {
			const int row = rowAt(e->pos());
			if (row >= 0 && _cb.onActivateRow) {
				_cb.onActivateRow(row);
				e->accept();
			}
		}
	}

	void keyPressEvent(QKeyEvent *e) override {
		if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) {
			if (_cb.onDeleteSelected) _cb.onDeleteSelected();
			e->accept();
			return;
		}
		if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
			const auto sel = selectedRows();
			if (!sel.isEmpty() && _cb.onActivateRow) {
				_cb.onActivateRow(sel.first());
				e->accept();
				return;
			}
		}
		if (e->key() == Qt::Key_Up && !_items.isEmpty()) {
			const int cur = _selectedRows.isEmpty() ? std::max(0, _currentIndex) : _selectedRows.last();
			selectSingleRow(std::max(0, cur - 1));
			e->accept();
			return;
		}
		if (e->key() == Qt::Key_Down && !_items.isEmpty()) {
			const int cur = _selectedRows.isEmpty() ? std::max(0, _currentIndex) : _selectedRows.last();
			selectSingleRow(std::min(int(_items.size()) - 1, cur + 1));
			e->accept();
			return;
		}
		Ui::RpWidget::keyPressEvent(e);
	}

private:
	static constexpr int kRowHeight = 30;

	int rowAt(const QPoint &pt) const {
		if (!_listRect.contains(pt)) return -1;
		const int idx = (pt.y() - _listRect.top() + _scrollY) / kRowHeight;
		return (idx >= 0 && idx < _items.size()) ? idx : -1;
	}

	void clampScroll() {
		const int maxY = std::max(0, int(_items.size()) * kRowHeight - _listRect.height());
		const int maxX = std::max(0, _maxContentWidth - _listRect.width());
		_scrollY = std::clamp(_scrollY, 0, maxY);
		_scrollX = std::clamp(_scrollX, 0, maxX);
	}

	void ensureRowVisible(int row) {
		const int topY = row * kRowHeight;
		const int botY = topY + kRowHeight;
		if (topY < _scrollY) _scrollY = topY;
		else if (botY > _scrollY + _listRect.height()) _scrollY = botY - _listRect.height();
		clampScroll();
	}

	Callbacks _cb;
	QVector<MpvPlaylistItem> _items;
	QVector<int> _selectedRows;
	int _currentIndex = -1;
	int _anchorRow = -1;
	int _hoveredRow = -1;
	int _scrollY = 0;
	int _scrollX = 0;
	int _maxContentWidth = 260;
	bool _glass = false;
	bool _closeHovered = false;
	bool _draggingVScroll = false;
	bool _draggingHScroll = false;
	QPoint _dragStartPos;
	int _dragStartScroll = 0;
	QRect _closeRect;
	QRect _listRect;
	QRect _vScrollTrack;
	QRect _vScrollThumb;
	QRect _hScrollTrack;
	QRect _hScrollThumb;
};

// ============================================================================
// 7. SgAngleSettingsSheet — Zero-Flicker Native ANGLE Settings Overlay (Zero QDialog!)
// ============================================================================
class SgAngleSettingsSheet final : public Ui::RpWidget {
public:
	explicit SgAngleSettingsSheet(QWidget *parent, SgMpvPlayer *player, std::function<void()> onSettingsChanged)
	: Ui::RpWidget(parent)
	, _player(player)
	, _onChanged(std::move(onSettingsChanged)) {
		setMouseTracking(true);
		hide();
	}

	void reloadFromConfig() {
		_rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);

		// Translucent backdrop
		p.fillRect(rect(), QColor(0, 0, 0, 115));

		const int cardW = std::min(460, width() - 40);
		const int cardH = std::min(430, height() - 40);
		_cardRect = QRect((width() - cardW) / 2, (height() - cardH) / 2, cardW, cardH);

		PaintGlossyPill(
			p, _cardRect, 14.0,
			WithAlpha(st::windowBg->c, 246),
			WithAlpha(st::activeButtonBg->c, 130),
			true);

		p.setFont(st::semiboldFont);
		p.setPen(st::windowFg->c);
		p.drawText(QRect(_cardRect.left() + 18, _cardRect.top() + 14, cardW - 60, 26),
			Qt::AlignVCenter | Qt::AlignLeft,
			u"Player Settings (ANGLE 4x MSAA)"_q);

		_closeRect = QRect(_cardRect.right() - 36, _cardRect.top() + 12, 26, 26);
		PaintGlossyPill(p, _closeRect, 6.0, WithAlpha(st::windowBgOver->c, 200), Qt::transparent, true);
		p.setPen(st::windowSubTextFg->c);
		p.drawText(_closeRect, Qt::AlignCenter, u"✕"_q);

		_rows.clear();
		int y = _cardRect.top() + 52;
		auto drawToggle = [&](const QString &key, const QString &label, bool value) {
			const QRect r(_cardRect.left() + 16, y, cardW - 32, 34);
			_rows.push_back({ key, r });
			if (_hoveredKey == key) {
				PaintGlossyPill(p, r, 8.0, WithAlpha(st::windowBgOver->c, 190), Qt::transparent, false);
			}
			p.setFont(st::normalFont);
			p.setPen(st::windowFg->c);
			p.drawText(r.adjusted(10, 0, -56, 0), Qt::AlignVCenter | Qt::AlignLeft, label);

			// Native Telegram-style pill switch
			const QRect sw(r.right() - 44, r.center().y() - 10, 36, 20);
			PaintGlossyPill(
				p, sw, 10.0,
				value ? st::activeButtonBg->c : WithAlpha(st::windowSubTextFg->c, 75),
				Qt::transparent,
				true);
			const int knobX = value ? (sw.right() - 17) : (sw.left() + 3);
			PaintGlossyPill(p, QRectF(knobX, sw.top() + 3, 14, 14), 7.0, QColor(255, 255, 255), Qt::transparent, false);
			y += 38;
		};

		drawToggle(u"autoplay"_q, u"Auto-play when opening playlist"_q, _rs.mpv_autoplay_on_playlist);
		drawToggle(u"resume"_q, u"Remember playback position"_q, _rs.mpv_remember_position);
		drawToggle(u"fastseek"_q, u"Fast keyframe seeking"_q, _rs.mpv_fast_seek_keyframes);
		drawToggle(u"thumbs"_q, u"Seekbar hover thumbnails (SW-Render)"_q, _rs.mpv_seekbar_thumbnails);
		drawToggle(u"delprev"_q, u"Select previous item when deleting from playlist"_q, _rs.mpv_playlist_delete_select_prev);
		drawToggle(u"hdr"_q, u"HDR tone-mapping"_q, _rs.mpv_hdr_tonemap);
		drawToggle(u"deint"_q, u"Deinterlace video"_q, _player ? _player->isDeinterlace() : false);
		drawToggle(u"osc"_q, u"Simplified Fullscreen Controls (OFF = Edge-Hover)"_q, _rs.mpv_fullscreen_simple_controls);
		drawToggle(u"autohide"_q, u"Auto-hide mouse cursor in fullscreen"_q, _rs.mpv_cursor_hide_delay_ms > 0);
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		QString hit;
		for (const auto &r : _rows) {
			if (r.rect.contains(e->pos())) {
				hit = r.key;
				break;
			}
		}
		if (hit != _hoveredKey) {
			_hoveredKey = hit;
			setCursor((!hit.isEmpty() || _closeRect.contains(e->pos())) ? Qt::PointingHandCursor : Qt::ArrowCursor);
			update();
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) return;
		if (!_cardRect.contains(e->pos()) || _closeRect.contains(e->pos())) {
			hide();
			return;
		}
		for (const auto &r : _rows) {
			if (!r.rect.contains(e->pos())) continue;
			auto &cfg = ::TeleStream::TeleStreamRuntime::instance().config();
			auto rs = cfg.get_runtime();
			if (r.key == u"autoplay"_q) {
				rs.mpv_autoplay_on_playlist = !rs.mpv_autoplay_on_playlist;
				if (_player) _player->setAutoPlayOnPlaylist(rs.mpv_autoplay_on_playlist);
			} else if (r.key == u"resume"_q) {
				rs.mpv_remember_position = !rs.mpv_remember_position;
				if (_player) _player->setRememberPosition(rs.mpv_remember_position);
			} else if (r.key == u"fastseek"_q) {
				rs.mpv_fast_seek_keyframes = !rs.mpv_fast_seek_keyframes;
				if (_player) _player->setFastSeekKeyframes(rs.mpv_fast_seek_keyframes);
			} else if (r.key == u"thumbs"_q) {
				rs.mpv_seekbar_thumbnails = !rs.mpv_seekbar_thumbnails;
			} else if (r.key == u"delprev"_q) {
				rs.mpv_playlist_delete_select_prev = !rs.mpv_playlist_delete_select_prev;
			} else if (r.key == u"hdr"_q) {
				rs.mpv_hdr_tonemap = !rs.mpv_hdr_tonemap;
				if (_player) _player->setHdrToneMapping(rs.mpv_hdr_tonemap);
			} else if (r.key == u"deint"_q) {
				if (_player) _player->setDeinterlace(!_player->isDeinterlace());
			} else if (r.key == u"osc"_q) {
				rs.mpv_fullscreen_simple_controls = !rs.mpv_fullscreen_simple_controls;
			} else if (r.key == u"autohide"_q) {
				rs.mpv_cursor_hide_delay_ms = (rs.mpv_cursor_hide_delay_ms > 0) ? 0 : 2200;
			}
			::tsb::RuntimeSettings savedRs; std::string saveErr; cfg.save_runtime(rs, savedRs, saveErr);
			_rs = rs;
			update();
			if (_onChanged) _onChanged();
			return;
		}
	}

private:
	struct RowHit { QString key; QRect rect; };
	SgMpvPlayer *_player = nullptr;
	std::function<void()> _onChanged;
	::tsb::RuntimeSettings _rs;
	QRect _cardRect;
	QRect _closeRect;
	QVector<RowHit> _rows;
	QString _hoveredKey;
};

// ============================================================================
// 8. SgMediaPlayerWindow — Main Telegram Native ANGLE/lib_ui Window
// ============================================================================
SgMediaPlayerWindow *SgMediaPlayerWindow::instance() {
	static SgMediaPlayerWindow *s_inst = nullptr;
	if (!s_inst) {
		s_inst = new SgMediaPlayerWindow(nullptr);
	}
	return s_inst;
}

SgMediaPlayerWindow::SgMediaPlayerWindow(QWidget *parent)
: Ui::RpWidget(parent)
, _player(new SgMpvPlayer(this)) {
	setWindowTitle(u"Somethinggram Media Player"_q);
	setMinimumSize(680, 440);
	resize(1240, 740);
	setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus);
	setAttribute(Qt::WA_OpaquePaintEvent, true);

	buildUi();
	connectPlayerEvents();

	// Live Telegram theme subscription — zero QSS, zero flicker (#157/#166)!
	style::PaletteChanged(
	) | rpl::on_next([=] {
		applySomethinggramTheme();
	}, _lifetime);

	_cursorHideTimer.setCallback([=] { hideFullscreenCursor(); });
	_fsOverlayHideTimer.setCallback([=] {
		if (_isCustomFullscreen && !_contextMenuOpen) {
			hideAllFullscreenOverlays();
		}
	});
	_telemetryTimer.setCallback([=] {
		if (!_player || !isVisible()) return;
		const auto rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
		const QString stateStr = _player->isBuffering()
			? u"Buffering..."_q
			: (_player->isPaused() ? u"Paused"_q : u"Playing"_q);
		const QString rightStr = _player->getStatusBarTelemetry(
			rs.mpv_detailed_stats_status_bar,
			rs.mpv_detailed_stats_extended);
		if (_controlBar) {
			_controlBar->setStatusText(stateStr, rightStr);
		}
	});
	_telemetryTimer.callEach(800);

	_singleClickTimer.setCallback([=] {
		if (_player) _player->togglePause();
	});

	_thumbDebounceTimer.setCallback([=] {
		if (!_player || _pendingThumbSec < 0.0) return;
		const QString url = _player->currentUrl();
		if (url.isEmpty()) return;
		const double sec = _pendingThumbSec;
		const uint64_t gen = ++_thumbReqGen;
		crl::async([this, url, sec, gen] {
			QImage img = SgMpvPlayer::extractFrameImage(url, sec, 240, 135);
			crl::on_main(this, [this, img = std::move(img), sec, gen] {
				if (gen == _thumbReqGen && _thumbPreview && _thumbPreview->isVisible()) {
					_thumbPreview->setTimeAndImage(sec, img);
				}
			});
		});
	});

	QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this] {
		shutdownForQuit();
	});

	applySomethinggramTheme();
	layoutChildren();
}

SgMediaPlayerWindow::~SgMediaPlayerWindow() {
	shutdownForQuit();
}

void SgMediaPlayerWindow::shutdownForQuit() {
	if (_shutdownDone) return;
	_shutdownDone = true;
	_cursorHideTimer.cancel();
	_fsOverlayHideTimer.cancel();
	_telemetryTimer.cancel();
	_singleClickTimer.cancel();
	_thumbDebounceTimer.cancel();
	if (_player) {
		_player->shutdown();
	}
}

void SgMediaPlayerWindow::buildUi() {
	_videoViewport = new SgAngleVideoViewport(this, _player);

	_topMenuBar = new SgAngleTopMenuBar(this, [this](const QString &key, const QPoint &gpos) {
		showMenuAt(key, gpos);
	});

	SgAngleControlBar::Callbacks cb;
	cb.onSeek = [this](double sec) { if (_player) _player->seekAbsolute(sec); };
	cb.onSeekHover = [this](double sec, const QPoint &gpos) { handleSeekHover(sec, gpos); };
	cb.onSeekHoverLeave = [this] { handleSeekHoverLeave(); };
	cb.onPlayPause = [this] { if (_player) _player->togglePause(); };
	cb.onStop = [this] { if (_player) _player->stop(); };
	cb.onPrev = [this] { if (_player) _player->playlistPrev(); };
	cb.onNext = [this] { if (_player) _player->playlistNext(); };
	cb.onFrameBack = [this] { if (_player) _player->frameBackStep(); };
	cb.onFrameFwd = [this] { if (_player) _player->frameStep(); };
	cb.onMute = [this] { if (_player) _player->setMute(!_player->isMuted()); };
	cb.onVolume = [this](int v) { if (_player) _player->setVolume(v); };
	cb.onTogglePlaylist = [this] { setPlaylistDrawerVisible(!_playlistVisible); };
	cb.onSettings = [this] { showSettingsDialog(0); };
	cb.onFullscreen = [this] { toggleFullscreenMode(); };
	cb.onAudioMenu = [this](const QPoint &gpos) { showMenuAt(u"Audio"_q, gpos); };
	cb.onSubMenu = [this](const QPoint &gpos) { showMenuAt(u"Subtitles"_q, gpos); };
	cb.onVideoMenu = [this](const QPoint &gpos) { showMenuAt(u"Video"_q, gpos); };
	cb.onChaptersMenu = [this](const QPoint &gpos) { showMenuAt(u"Navigate"_q, gpos); };
	cb.onPrevChapter = [this] { if (_player) _player->prevChapter(); };
	cb.onNextChapter = [this] { if (_player) _player->nextChapter(); };
	cb.onAbLoop = [this] { if (_player) _player->toggleABLoop(); };
	cb.onSpeedMenu = [this](const QPoint &gpos) { showMenuAt(u"Speed"_q, gpos); };
	cb.onRepeat = [this] { cycleRepeatMode(); };
	cb.onShuffle = [this] { if (_player) _player->setShuffle(!_player->isShuffle()); };
	cb.onScreenshot = [this] { if (_player) _player->takeScreenshot(); };
	cb.onMediaInfo = [this] { showMediaInfoToast(); };
	_controlBar = new SgAngleControlBar(this, std::move(cb));

	SgAnglePlaylistDrawer::Callbacks pcb;
	pcb.onClose = [this] { setPlaylistDrawerVisible(false); };
	pcb.onActivateRow = [this](int row) { if (_player) _player->playlistPlayIndex(row); };
	pcb.onContextMenu = [this](int row, const QPoint &gpos) { showPlaylistContextMenu(row, gpos); };
	pcb.onDeleteSelected = [this] { removeSelectedPlaylistItems(); };
	_playlistDrawer = new SgAnglePlaylistDrawer(this, std::move(pcb));

	// Issue #157: Zero-flicker resize handles with strict clamped floors
	_playlistResizeHandle = new SgAngleResizeHandle(this, Qt::Horizontal, [this](int dx) {
		const int nextW = std::clamp(_playlistWidth - dx, kMinPlaylistWidth, std::min(kMaxPlaylistWidth, width() - 420));
		if (nextW != _playlistWidth) {
			_playlistWidth = nextW;
			layoutChildren();
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"DEBUG", "SPLITTER", "Playlist width=" + std::to_string(_playlistWidth));
		}
	});
	_controlBarResizeHandle = new SgAngleResizeHandle(this, Qt::Vertical, [this](int dy) {
		const int nextH = std::clamp(_controlBarHeight - dy, kMinControlBarHeight, kMaxControlBarHeight);
		if (nextH != _controlBarHeight) {
			_controlBarHeight = nextH;
			layoutChildren();
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"DEBUG", "SPLITTER", "ControlBar height=" + std::to_string(_controlBarHeight) + " (min locked=108)");
		}
	});

	_thumbPreview = new SgAngleThumbPreview(this);
	_settingsSheet = new SgAngleSettingsSheet(this, _player, [this] {
		// Smooth in-place repaint — zero QSS teardown or white border flash (#157)!
		update();
		if (_controlBar) _controlBar->update();
		if (_playlistDrawer) _playlistDrawer->update();
	});
}

void SgMediaPlayerWindow::connectPlayerEvents() {
	if (!_player) return;
	QObject::connect(_player, &SgMpvPlayer::positionChanged, this, [this](double sec) {
		if (_controlBar) _controlBar->setPosition(sec);
	});
	QObject::connect(_player, &SgMpvPlayer::durationChanged, this, [this](double sec) {
		if (_controlBar) _controlBar->setDuration(sec);
		if (_cachedCurrentIndex >= 0 && _cachedCurrentIndex < _cachedItems.size() && sec > 0.0) {
			_cachedItems[_cachedCurrentIndex].durationSec = sec;
			if (_playlistDrawer) _playlistDrawer->setItems(_cachedItems, _cachedCurrentIndex);
		}
	});
	QObject::connect(_player, &SgMpvPlayer::cacheTimeChanged, this, [this](double sec) {
		if (_controlBar) _controlBar->setCacheTime(sec);
	});
	QObject::connect(_player, &SgMpvPlayer::pauseChanged, this, [this](bool paused) {
		if (_controlBar) _controlBar->setPaused(paused);
	});
	QObject::connect(_player, &SgMpvPlayer::volumeChanged, this, [this](int v) {
		if (_controlBar) _controlBar->setVolume(v);
	});
	QObject::connect(_player, &SgMpvPlayer::muteChanged, this, [this](bool m) {
		if (_controlBar) _controlBar->setMuted(m);
	});
	QObject::connect(_player, &SgMpvPlayer::speedChanged, this, [this](double spd) {
		if (_controlBar) _controlBar->setSpeed(spd);
	});
	QObject::connect(_player, &SgMpvPlayer::mediaTitleChanged, this, [this](const QString &title) {
		setWindowTitle(title.isEmpty() ? u"Somethinggram Media Player"_q : (title + u" — Somethinggram Player"_q));
	});
	QObject::connect(_player, &SgMpvPlayer::chaptersChanged, this, [this](const QVector<MpvChapter> &chs) {
		if (_controlBar) _controlBar->setChapters(chs);
	});
	QObject::connect(_player, &SgMpvPlayer::tracksChanged, this, [this](const QVector<MpvTrack> &aud, const QVector<MpvTrack> &) {
		if (_controlBar) _controlBar->setAudioCount(aud.size());
	});
	QObject::connect(_player, &SgMpvPlayer::abLoopChanged, this, [this](double a, double b) {
		if (_controlBar) _controlBar->setAbLoop(a, b);
	});
	QObject::connect(_player, &SgMpvPlayer::playlistChanged, this, [this](const QVector<MpvPlaylistItem> &items, int curIdx) {
		_cachedItems = items;
		_cachedCurrentIndex = curIdx;
		if (_playlistDrawer) {
			_playlistDrawer->setItems(_cachedItems, _cachedCurrentIndex);
		}
	});
	QObject::connect(_player, &SgMpvPlayer::errorOccurred, this, [this](const QString &err) {
		if (_videoViewport) _videoViewport->setStatusMessage(err);
	});
}

void SgMediaPlayerWindow::applySomethinggramTheme() {
	// Zero QSS! Live Telegram style::palette repaint only — eliminates white border flashes (#157/#166).
	update();
	if (_topMenuBar) _topMenuBar->update();
	if (_controlBar) _controlBar->update();
	if (_playlistDrawer) _playlistDrawer->update();
	if (_thumbPreview) _thumbPreview->update();
	if (_settingsSheet) _settingsSheet->update();
}

void SgMediaPlayerWindow::layoutChildren() {
	const int W = width();
	const int H = height();
	if (W <= 0 || H <= 0) return;

	if (_isCustomFullscreen) {
		// Issue #159: Video occupies 100% of screen geometry — ZERO black bars!
		if (_videoViewport) {
			_videoViewport->setGeometry(0, 0, W, H);
			_videoViewport->lower();
		}
		if (_playlistResizeHandle) _playlistResizeHandle->hide();
		if (_controlBarResizeHandle) _controlBarResizeHandle->hide();

		// Overlays float OVER the video frame on edge hover ONLY
		if (_topMenuBar) {
			_topMenuBar->setFullscreenGlass(true);
			_topMenuBar->setGeometry(0, 0, W, kTopMenuHeight);
			_topMenuBar->setVisible(_fsTopHoverVisible);
			if (_fsTopHoverVisible) _topMenuBar->raise();
		}
		if (_controlBar) {
			_controlBar->setFullscreenGlass(true);
			const int cbH = std::max(kMinControlBarHeight, _controlBarHeight);
			_controlBar->setGeometry(0, H - cbH, W, cbH);
			_controlBar->setVisible(_fsBottomHoverVisible);
			if (_fsBottomHoverVisible) _controlBar->raise();
		}
		if (_playlistDrawer) {
			_playlistDrawer->setFullscreenGlass(true);
			const int topOff = _fsTopHoverVisible ? kTopMenuHeight : 0;
			const int botOff = _fsBottomHoverVisible ? std::max(kMinControlBarHeight, _controlBarHeight) : 0;
			const int pw = std::clamp(_playlistWidth, kMinPlaylistWidth, std::min(kMaxPlaylistWidth, W / 2));
			_playlistDrawer->setGeometry(W - pw, topOff, pw, std::max(100, H - topOff - botOff));
			_playlistDrawer->setVisible(_fsRightHoverVisible);
			if (_fsRightHoverVisible) _playlistDrawer->raise();
		}
	} else {
		// Windowed mode: all docked chrome visible cleanly around ANGLE video viewport
		const int cbH = std::clamp(_controlBarHeight, kMinControlBarHeight, kMaxControlBarHeight);
		const int pw = _playlistVisible ? std::clamp(_playlistWidth, kMinPlaylistWidth, std::min(kMaxPlaylistWidth, std::max(kMinPlaylistWidth, W - 400))) : 0;
		const int handleW = _playlistVisible ? kResizeHandleThickness : 0;
		const int videoW = std::max(240, W - pw - handleW);
		const int videoH = std::max(160, H - kTopMenuHeight - cbH - kResizeHandleThickness);

		if (_topMenuBar) {
			_topMenuBar->setFullscreenGlass(false);
			_topMenuBar->setGeometry(0, 0, W, kTopMenuHeight);
			_topMenuBar->show();
		}
		if (_videoViewport) {
			_videoViewport->setGeometry(0, kTopMenuHeight, videoW, videoH);
			_videoViewport->show();
		}
		if (_controlBarResizeHandle) {
			_controlBarResizeHandle->setGeometry(0, kTopMenuHeight + videoH, videoW, kResizeHandleThickness);
			_controlBarResizeHandle->show();
		}
		if (_controlBar) {
			_controlBar->setFullscreenGlass(false);
			_controlBar->setGeometry(0, kTopMenuHeight + videoH + kResizeHandleThickness, videoW, cbH);
			_controlBar->setPlaylistOpen(_playlistVisible);
			_controlBar->show();
		}
		if (_playlistResizeHandle) {
			if (_playlistVisible) {
				_playlistResizeHandle->setGeometry(videoW, kTopMenuHeight, handleW, H - kTopMenuHeight);
				_playlistResizeHandle->show();
			} else {
				_playlistResizeHandle->hide();
			}
		}
		if (_playlistDrawer) {
			_playlistDrawer->setFullscreenGlass(false);
			if (_playlistVisible) {
				_playlistDrawer->setGeometry(videoW + handleW, kTopMenuHeight, pw, H - kTopMenuHeight);
				_playlistDrawer->show();
			} else {
				_playlistDrawer->hide();
			}
		}
	}

	if (_settingsSheet && _settingsSheet->isVisible()) {
		_settingsSheet->setGeometry(rect());
		_settingsSheet->raise();
	}
	if (_thumbPreview && _thumbPreview->isVisible()) {
		_thumbPreview->raise();
	}
}

void SgMediaPlayerWindow::updateFullscreenHoverOverlays(const QPoint &localPos) {
	if (!_isCustomFullscreen) return;
	const int W = width();
	const int H = height();
	const int cbH = std::max(kMinControlBarHeight, _controlBarHeight);
	const int pw = std::clamp(_playlistWidth, kMinPlaylistWidth, std::min(kMaxPlaylistWidth, W / 2));

	const bool wantTop = (localPos.y() <= kTopMenuHeight + 12);
	const bool wantRight = (localPos.x() >= W - (_fsRightHoverVisible ? pw : 28));
	const bool wantBottom = (localPos.y() >= H - cbH - 12);

	if (wantTop != _fsTopHoverVisible || wantRight != _fsRightHoverVisible || wantBottom != _fsBottomHoverVisible) {
		_fsTopHoverVisible = wantTop;
		_fsRightHoverVisible = wantRight;
		_fsBottomHoverVisible = wantBottom;
		layoutChildren();
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"DEBUG", "FULLSCREEN_HOVER",
			"pos=(" + std::to_string(localPos.x()) + "," + std::to_string(localPos.y())
			+ ") top=" + std::to_string(int(wantTop))
			+ " right=" + std::to_string(int(wantRight))
			+ " bottom=" + std::to_string(int(wantBottom)));
	}

	if (wantTop || wantRight || wantBottom) {
		_fsOverlayHideTimer.cancel();
	} else {
		_fsOverlayHideTimer.callOnce(450);
	}
}

void SgMediaPlayerWindow::hideAllFullscreenOverlays() {
	if (!_isCustomFullscreen) return;
	if (_fsTopHoverVisible || _fsRightHoverVisible || _fsBottomHoverVisible) {
		_fsTopHoverVisible = false;
		_fsRightHoverVisible = false;
		_fsBottomHoverVisible = false;
		layoutChildren();
	}
}

void SgMediaPlayerWindow::enterFullscreenMode() {
	if (_isCustomFullscreen) return;
	_preFsMaximized = isMaximized();
	_preFsGeometry = geometry();
	_preFsPlaylistVisible = _playlistVisible;
	_isCustomFullscreen = true;
	_fsTopHoverVisible = false;
	_fsRightHoverVisible = false;
	_fsBottomHoverVisible = false;

	showFullScreen();
	layoutChildren();

	const auto rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	if (rs.mpv_cursor_hide_delay_ms > 0) {
		_cursorHideTimer.callOnce(rs.mpv_cursor_hide_delay_ms);
	}
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "FULLSCREEN_HOVER",
		"Entered ANGLE fullscreen (all chrome hidden, edge-hover active, simplified_osc="
		+ std::string(rs.mpv_fullscreen_simple_controls ? "1" : "0") + ")");
}

void SgMediaPlayerWindow::exitFullscreenMode() {
	if (!_isCustomFullscreen) return;
	_isCustomFullscreen = false;
	_fsTopHoverVisible = false;
	_fsRightHoverVisible = false;
	_fsBottomHoverVisible = false;
	_cursorHideTimer.cancel();
	_fsOverlayHideTimer.cancel();
	restoreFullscreenCursor();

	showNormal();
	if (_preFsMaximized) {
		showMaximized();
	} else if (_preFsGeometry.isValid()) {
		setGeometry(_preFsGeometry);
	}
	_playlistVisible = _preFsPlaylistVisible;
	layoutChildren();
}

void SgMediaPlayerWindow::toggleFullscreenMode() {
	if (_isCustomFullscreen) exitFullscreenMode();
	else enterFullscreenMode();
}

void SgMediaPlayerWindow::hideFullscreenCursor() {
	if (!_isCustomFullscreen || _contextMenuOpen || _fsTopHoverVisible || _fsRightHoverVisible || _fsBottomHoverVisible) {
		return;
	}
	setCursor(Qt::BlankCursor);
	if (_videoViewport) _videoViewport->setCursor(Qt::BlankCursor);
	_win32CursorHidden = true;
}

void SgMediaPlayerWindow::restoreFullscreenCursor() {
	if (_win32CursorHidden) {
		unsetCursor();
		if (_videoViewport) _videoViewport->unsetCursor();
		_win32CursorHidden = false;
	}
}

void SgMediaPlayerWindow::bringToForegroundClean(const char *reason) {
	// Issue #162: Single clean foreground activation — ZERO TOPMOST->NOTOPMOST flicker spam!
	if (isMinimized()) {
		showNormal();
	} else if (!isVisible()) {
		show();
	}
	raise();
	activateWindow();
#ifdef Q_OS_WIN
	if (HWND hwnd = reinterpret_cast<HWND>(winId())) {
		::AllowSetForegroundWindow(ASFW_ANY);
		::SetForegroundWindow(hwnd);
	}
#endif
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "FOCUS", std::string("Clean foreground activation reason=") + (reason ? reason : "unknown"));
}

void SgMediaPlayerWindow::openSingleUrl(const QString &url, const QString &title) {
	bringToForegroundClean("open_single");
	if (_player) {
		_player->openUrl(url, title, true);
	}
}

void SgMediaPlayerWindow::openPlaylistUrl(const QString &playlistUrlOrLocalPath, const QString &label, bool showDrawer) {
	_playlistLabel = label;
	setPlaylistDrawerVisible(showDrawer);
	bringToForegroundClean("open_playlist_url");
	if (_player) {
		_player->openPlaylistUrl(playlistUrlOrLocalPath, true);
	}
}

void SgMediaPlayerWindow::openPlaylistEntries(const QVector<MpvPlaylistItem> &entries, int startIndex, const QString &label, bool showDrawer) {
	_playlistLabel = label;
	setPlaylistDrawerVisible(showDrawer);
	bringToForegroundClean("open_playlist_entries");
	if (_player) {
		_player->openPlaylistEntries(entries, startIndex);
	}
}

void SgMediaPlayerWindow::appendPlaylistEntries(const QVector<MpvPlaylistItem> &entries, bool showDrawer) {
	// Issue #162: Immediately focus player & update ONLY the playlist without theme teardown or flicker!
	if (showDrawer && !_playlistVisible && !_isCustomFullscreen) {
		_playlistVisible = true;
		layoutChildren();
	}
	if (_player) {
		_player->appendPlaylistEntries(entries);
	}
	bringToForegroundClean("append_playlist");
}

bool SgMediaPlayerWindow::hasPlaylistItems() const {
	return !_cachedItems.isEmpty();
}

void SgMediaPlayerWindow::setPlaylistDrawerVisible(bool visible) {
	_playlistVisible = visible;
	if (!_isCustomFullscreen) {
		layoutChildren();
	}
}

bool SgMediaPlayerWindow::isPlaylistDrawerVisible() const {
	return _playlistVisible;
}

void SgMediaPlayerWindow::showSettingsDialog(int) {
	if (!_settingsSheet) return;
	_settingsSheet->reloadFromConfig();
	_settingsSheet->setGeometry(rect());
	_settingsSheet->show();
	_settingsSheet->raise();
}

void SgMediaPlayerWindow::handleSeekHover(double sec, const QPoint &globalPos) {
	const auto rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	if (!rs.mpv_seekbar_thumbnails || !_thumbPreview || !_player || _player->duration() <= 0.0) {
		return;
	}
	const QPoint localPt = mapFromGlobal(globalPos);
	const int px = std::clamp(localPt.x() - _thumbPreview->width() / 2, 8, std::max(8, width() - _thumbPreview->width() - 8));
	const int py = std::max(8, localPt.y() - _thumbPreview->height() - 10);
	_thumbPreview->move(px, py);
	_thumbPreview->setLoadingTime(sec);
	if (!_thumbPreview->isVisible()) {
		_thumbPreview->show();
		_thumbPreview->raise();
	}
	_pendingThumbSec = sec;
	_pendingThumbGlobalPos = globalPos;
	_thumbDebounceTimer.callOnce(65);
}

void SgMediaPlayerWindow::handleSeekHoverLeave() {
	_thumbDebounceTimer.cancel();
	_pendingThumbSec = -1.0;
	if (_thumbPreview) {
		_thumbPreview->hide();
	}
}

void SgMediaPlayerWindow::handleVideoSingleClick() {
	_singleClickTimer.callOnce(210);
}

void SgMediaPlayerWindow::handleVideoDoubleClick() {
	_singleClickTimer.cancel();
	toggleFullscreenMode();
}

void SgMediaPlayerWindow::handleVideoMiddleClick() {
	if (_player) _player->togglePause();
}

void SgMediaPlayerWindow::handleVideoWheel(int delta, bool shiftHeld, bool ctrlHeld) {
	if (!_player || delta == 0) return;
	const int steps = (delta > 0) ? 1 : -1;
	if (shiftHeld || ctrlHeld) {
		_player->seekRelative(steps * 5.0);
	} else {
		_player->setVolume(std::clamp(_player->volume() + steps * 5, 0, 200));
	}
}

void SgMediaPlayerWindow::handleVideoXButton(bool isForward) {
	if (!_player) return;
	if (isForward) _player->playlistNext();
	else _player->playlistPrev();
}

void SgMediaPlayerWindow::handleVideoMouseMove(const QPoint &windowLocalPos) {
	if (_isCustomFullscreen) {
		restoreFullscreenCursor();
		updateFullscreenHoverOverlays(windowLocalPos);
		const auto rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
		if (rs.mpv_cursor_hide_delay_ms > 0) {
			_cursorHideTimer.callOnce(rs.mpv_cursor_hide_delay_ms);
		}
	}
}

void SgMediaPlayerWindow::handleVideoContextMenu(const QPoint &globalPos) {
	showMenuAt(u"Context"_q, globalPos);
}

void SgMediaPlayerWindow::showMenuAt(const QString &menuKey, const QPoint &globalPos) {
	_contextMenuOpen = true;
	_activePopupMenu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	auto *menu = _activePopupMenu.get();

	if (menuKey == u"File"_q) {
		menu->addAction(u"Open Files..."_q, [this] { addFilesDialog(); });
		menu->addAction(u"Open URL..."_q, [this] { showOpenUrlPrompt(); });
		menu->addAction(u"Open Playlist..."_q, [this] { openPlaylistFileDialog(); });
		menu->addSeparator();
		menu->addAction(u"Open in External Player"_q, [this] { openExternalCurrent(); });
		menu->addAction(u"Close Player"_q, [this] { close(); });
	} else if (menuKey == u"View"_q) {
		menu->addAction(_playlistVisible ? u"Hide Playlist (Ctrl+7)"_q : u"Show Playlist (Ctrl+7)"_q, [this] { setPlaylistDrawerVisible(!_playlistVisible); });
		menu->addAction(_isCustomFullscreen ? u"Exit Fullscreen (F)"_q : u"Fullscreen (F)"_q, [this] { toggleFullscreenMode(); });
		menu->addAction(_alwaysOnTop ? u"Disable Always on Top"_q : u"Always on Top (Ctrl+A)"_q, [this] { toggleAlwaysOnTop(); });
		menu->addSeparator();
		menu->addAction(u"Toggle Stats Overlay (I)"_q, [this] { if (_player) _player->toggleStatsOverlay(); });
		menu->addAction(u"Player Settings (O)"_q, [this] { showSettingsDialog(0); });
	} else if (menuKey == u"Play"_q || menuKey == u"Context"_q) {
		menu->addAction((_player && !_player->isPaused()) ? u"Pause (Space)"_q : u"Play (Space)"_q, [this] { if (_player) _player->togglePause(); });
		menu->addAction(u"Stop"_q, [this] { if (_player) _player->stop(); });
		menu->addAction(u"Previous Track"_q, [this] { if (_player) _player->playlistPrev(); });
		menu->addAction(u"Next Track"_q, [this] { if (_player) _player->playlistNext(); });
		menu->addSeparator();
		menu->addAction(u"Toggle Fullscreen (F)"_q, [this] { toggleFullscreenMode(); });
		menu->addAction(u"Toggle Playlist"_q, [this] { setPlaylistDrawerVisible(!_playlistVisible); });
		menu->addAction(u"Screenshot (S)"_q, [this] { if (_player) _player->takeScreenshot(); });
		menu->addAction(u"Settings (O)"_q, [this] { showSettingsDialog(0); });
	} else if (menuKey == u"Navigate"_q) {
		menu->addAction(u"Jump to Time... (Ctrl+G)"_q, [this] { showJumpToTimePrompt(); });
		menu->addAction(u"Previous Chapter"_q, [this] { if (_player) _player->prevChapter(); });
		menu->addAction(u"Next Chapter"_q, [this] { if (_player) _player->nextChapter(); });
		if (_player && !_player->chapters().isEmpty()) {
			menu->addSeparator();
			for (const auto &ch : _player->chapters()) {
				const int idx = ch.index;
				menu->addAction(
					QString("%1. %2 (%3)").arg(idx + 1).arg(ch.title.isEmpty() ? u"Chapter"_q : ch.title).arg(FormatTime(ch.timeSec)),
					[this, idx] { if (_player) _player->setChapter(idx); });
			}
		}
	} else if (menuKey == u"Audio"_q) {
		if (_player) {
			for (const auto &t : _player->audioTracks()) {
				const int64_t tid = t.id;
				const QString lbl = QString("%1%2 [%3]").arg(t.selected ? u"✓ "_q : u""_q).arg(t.title.isEmpty() ? u"Audio Track"_q : t.title).arg(t.lang.isEmpty() ? QString::number(tid) : t.lang);
				menu->addAction(lbl, [this, tid] { if (_player) _player->setAudioTrack(tid); });
			}
		}
		menu->addSeparator();
		menu->addAction(u"Cycle Audio Track (A)"_q, [this] { if (_player) _player->cycleAudioTrack(); });
	} else if (menuKey == u"Subtitles"_q) {
		menu->addAction(u"Disable Subtitles"_q, [this] { if (_player) _player->setSubtitleTrack(0); });
		if (_player) {
			for (const auto &t : _player->subtitleTracks()) {
				const int64_t tid = t.id;
				const QString lbl = QString("%1%2 [%3]").arg(t.selected ? u"✓ "_q : u""_q).arg(t.title.isEmpty() ? u"Subtitle"_q : t.title).arg(t.lang.isEmpty() ? QString::number(tid) : t.lang);
				menu->addAction(lbl, [this, tid] { if (_player) _player->setSubtitleTrack(tid); });
			}
		}
		menu->addSeparator();
		menu->addAction(u"Cycle Subtitles (V)"_q, [this] { if (_player) _player->cycleSubtitleTrack(); });
	} else if (menuKey == u"Video"_q) {
		for (const QString &ar : { u"auto"_q, u"16:9"_q, u"4:3"_q, u"2.35:1"_q, u"16:10"_q }) {
			menu->addAction(u"Aspect: "_q + ar, [this, ar] { if (_player) _player->setAspectRatio(ar); });
		}
		menu->addSeparator();
		menu->addAction(u"Rotate 90°"_q, [this] { if (_player) _player->setVideoRotate((_player->videoRotate() + 90) % 360); });
		menu->addAction(u"Toggle Deinterlace"_q, [this] { if (_player) _player->setDeinterlace(!_player->isDeinterlace()); });
	} else if (menuKey == u"Playlist"_q) {
		menu->addAction(u"Add Files..."_q, [this] { addFilesDialog(); });
		menu->addAction(u"Remove Selected (Del)"_q, [this] { removeSelectedPlaylistItems(); });
		menu->addAction(u"Clear Playlist"_q, [this] { if (_player) _player->playlistClear(); });
	} else if (menuKey == u"Speed"_q) {
		for (double spd : { 0.5, 0.75, 1.0, 1.25, 1.5, 2.0 }) {
			menu->addAction(QString("%1x").arg(spd, 0, 'f', 2), [this, spd] { if (_player) _player->setSpeed(spd); });
		}
	} else if (menuKey == u"Help"_q) {
		menu->addAction(u"Media Info"_q, [this] { showMediaInfoToast(); });
		menu->addAction(u"Player Settings (O)"_q, [this] { showSettingsDialog(0); });
	}

	if (!menu->empty()) {
		menu->setDestroyedCallback([this] { _contextMenuOpen = false; });
		menu->popup(globalPos);
	} else {
		_contextMenuOpen = false;
	}
}

void SgMediaPlayerWindow::showPlaylistContextMenu(int row, const QPoint &globalPos) {
	_contextMenuOpen = true;
	_activePopupMenu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	auto *menu = _activePopupMenu.get();
	if (row >= 0 && row < _cachedItems.size()) {
		menu->addAction(u"Play Item"_q, [this, row] { if (_player) _player->playlistPlayIndex(row); });
		menu->addAction(u"Copy URL"_q, [this, row] {
			if (row < _cachedItems.size()) {
				if (auto *cb = QGuiApplication::clipboard()) cb->setText(_cachedItems[row].url);
			}
		});
		menu->addAction(u"Remove Selected (Del)"_q, [this] { removeSelectedPlaylistItems(); });
		menu->addSeparator();
	}
	menu->addAction(u"Add Files..."_q, [this] { addFilesDialog(); });
	menu->addAction(u"Clear Playlist"_q, [this] { if (_player) _player->playlistClear(); });
	menu->setDestroyedCallback([this] { _contextMenuOpen = false; });
	menu->popup(globalPos);
}

void SgMediaPlayerWindow::removeSelectedPlaylistItems() {
	if (!_player || !_playlistDrawer) return;
	auto rows = _playlistDrawer->selectedRows();
	if (rows.isEmpty()) return;
	std::sort(rows.begin(), rows.end());
	const int firstDeleted = rows.first();
	for (int i = rows.size() - 1; i >= 0; --i) {
		_player->playlistRemove(rows[i]);
	}
	// Issue #164: Select previous item when deleting from playlist (default: enabled)
	const auto rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	if (rs.mpv_playlist_delete_select_prev && !_cachedItems.isEmpty()) {
		const int nextSel = std::clamp(firstDeleted - 1, 0, std::max(0, int(_cachedItems.size()) - 1));
		_playlistDrawer->selectSingleRow(nextSel);
	}
}

void SgMediaPlayerWindow::addFilesDialog() {
	const auto files = QFileDialog::getOpenFileNames(this, u"Add Media Files"_q);
	if (files.isEmpty()) return;
	QVector<MpvPlaylistItem> items;
	for (const auto &f : files) {
		MpvPlaylistItem it;
		it.url = f;
		it.title = QFileInfo(f).completeBaseName();
		items.push_back(it);
	}
	appendPlaylistEntries(items, true);
}

void SgMediaPlayerWindow::openPlaylistFileDialog() {
	const auto f = QFileDialog::getOpenFileName(this, u"Open Playlist"_q, QString(), u"Playlists (*.m3u *.m3u8 *.pls);;All Files (*)"_q);
	if (!f.isEmpty()) {
		openPlaylistUrl(f, QFileInfo(f).completeBaseName(), true);
	}
}

void SgMediaPlayerWindow::showJumpToTimePrompt() {
	if (!_player) return;
	bool ok = false;
	const QString txt = QInputDialog::getText(this, u"Jump to Time"_q, u"Seconds or MM:SS:"_q, QLineEdit::Normal, FormatTime(_player->position()), &ok);
	if (!ok || txt.trimmed().isEmpty()) return;
	const auto parts = txt.trimmed().split(':');
	double sec = 0.0;
	if (parts.size() == 1) sec = parts[0].toDouble();
	else if (parts.size() == 2) sec = parts[0].toDouble() * 60.0 + parts[1].toDouble();
	else if (parts.size() == 3) sec = parts[0].toDouble() * 3600.0 + parts[1].toDouble() * 60.0 + parts[2].toDouble();
	_player->seekAbsolute(sec);
}

void SgMediaPlayerWindow::showOpenUrlPrompt() {
	bool ok = false;
	const QString url = QInputDialog::getText(this, u"Open Stream URL"_q, u"URL:"_q, QLineEdit::Normal, QString(), &ok);
	if (ok && !url.trimmed().isEmpty()) {
		openSingleUrl(url.trimmed());
	}
}

void SgMediaPlayerWindow::showMediaInfoToast() {
	if (_player) {
		_player->showOsdMessage(_player->getMediaInfoSummary(), 3500);
	}
}

void SgMediaPlayerWindow::toggleAlwaysOnTop() {
	_alwaysOnTop = !_alwaysOnTop;
	setWindowFlag(Qt::WindowStaysOnTopHint, _alwaysOnTop);
	show();
}

void SgMediaPlayerWindow::openExternalCurrent() {
	if (_player && !_player->currentUrl().isEmpty()) {
		QDesktopServices::openUrl(QUrl::fromUserInput(_player->currentUrl()));
	}
}

void SgMediaPlayerWindow::cycleRepeatMode() {
	if (!_player) return;
	const auto cur = _player->repeatMode();
	const auto next = (cur == MpvRepeatMode::Off)
		? MpvRepeatMode::All
		: (cur == MpvRepeatMode::All ? MpvRepeatMode::One : MpvRepeatMode::Off);
	_player->setRepeatMode(next);
	if (_controlBar) _controlBar->setRepeatMode(next);
}

void SgMediaPlayerWindow::paintEvent(QPaintEvent *) {
	QPainter p(this);
	p.fillRect(rect(), QColor(10, 11, 15));
}

void SgMediaPlayerWindow::resizeEvent(QResizeEvent *event) {
	Ui::RpWidget::resizeEvent(event);
	layoutChildren();
}

void SgMediaPlayerWindow::showEvent(QShowEvent *event) {
	Ui::RpWidget::showEvent(event);
	layoutChildren();
}

void SgMediaPlayerWindow::mouseMoveEvent(QMouseEvent *event) {
	handleVideoMouseMove(event->pos());
	Ui::RpWidget::mouseMoveEvent(event);
}

void SgMediaPlayerWindow::closeEvent(QCloseEvent *event) {
	if (_isCustomFullscreen) {
		exitFullscreenMode();
	}
	if (_player) {
		_player->setPaused(true);
		_player->savePersistentPlaylist();
	}
	hide();
	event->ignore();
}

void SgMediaPlayerWindow::keyPressEvent(QKeyEvent *event) {
	if (!_player) {
		Ui::RpWidget::keyPressEvent(event);
		return;
	}
	switch (event->key()) {
	case Qt::Key_Space: _player->togglePause(); break;
	case Qt::Key_F:
	case Qt::Key_F11: toggleFullscreenMode(); break;
	case Qt::Key_Escape:
		if (_settingsSheet && _settingsSheet->isVisible()) _settingsSheet->hide();
		else if (_isCustomFullscreen) exitFullscreenMode();
		break;
	case Qt::Key_Left: _player->seekRelative(event->modifiers().testFlag(Qt::ShiftModifier) ? -30.0 : -5.0); break;
	case Qt::Key_Right: _player->seekRelative(event->modifiers().testFlag(Qt::ShiftModifier) ? 30.0 : 5.0); break;
	case Qt::Key_Up: _player->setVolume(std::clamp(_player->volume() + 5, 0, 200)); break;
	case Qt::Key_Down: _player->setVolume(std::clamp(_player->volume() - 5, 0, 200)); break;
	case Qt::Key_M: _player->setMute(!_player->isMuted()); break;
	case Qt::Key_O: showSettingsDialog(0); break;
	case Qt::Key_S: _player->takeScreenshot(); break;
	case Qt::Key_I: _player->toggleStatsOverlay(); break;
	case Qt::Key_A: _player->cycleAudioTrack(); break;
	case Qt::Key_V: _player->cycleSubtitleTrack(); break;
	case Qt::Key_PageUp: _player->playlistPrev(); break;
	case Qt::Key_PageDown: _player->playlistNext(); break;
	default:
		Ui::RpWidget::keyPressEvent(event);
		return;
	}
	event->accept();
}

// Convenience entry points
void OpenMediaInInternalPlayer(const QString &url, const QString &title) {
	SgMediaPlayerWindow::instance()->openSingleUrl(url, title);
}

void OpenPlaylistInInternalPlayer(const QString &playlistUrlOrLocalPath, const QString &label) {
	SgMediaPlayerWindow::instance()->openPlaylistUrl(playlistUrlOrLocalPath, label, true);
}

void OpenPlaylistEntriesInInternalPlayer(const QVector<MpvPlaylistItem> &entries, int startIndex, const QString &label) {
	SgMediaPlayerWindow::instance()->openPlaylistEntries(entries, startIndex, label, true);
}

void AppendPlaylistEntriesInInternalPlayer(const QVector<MpvPlaylistItem> &entries) {
	SgMediaPlayerWindow::instance()->appendPlaylistEntries(entries, true);
}

bool HasInternalPlayerPlaylist() {
	return SgMediaPlayerWindow::instance()->hasPlaylistItems();
}

} // namespace Settings
