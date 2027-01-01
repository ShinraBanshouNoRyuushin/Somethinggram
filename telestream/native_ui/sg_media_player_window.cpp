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
#include "rpl/variable.h"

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
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QScreen>
#include <QtGui/QWheelEvent>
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
#include <map>
#include <vector>

namespace Settings {
void NotifyInternalPlayerPlaylistCount(int count);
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
		QPainterPath borderPath;
		borderPath.addRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), std::max<qreal>(0.0, radius - 0.5), std::max<qreal>(0.0, radius - 0.5));
		p.setPen(QPen(border, 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawPath(borderPath);
	}
}

QColor WithAlpha(const QColor &c, int alpha) {
	QColor out = c;
	out.setAlpha(std::clamp(alpha, 0, 255));
	return out;
}

} // namespace

// ============================================================================
// 1. SgAngleVideoViewport — Universal Qt 6.12.1 D3D11/ANGLE-Safe libmpv Surface (#170)
// ============================================================================
class SgAngleVideoViewport final : public Ui::RpWidget {
public:
	SgAngleVideoViewport(SgMediaPlayerWindow *owner, SgMpvPlayer *player)
	: Ui::RpWidget(owner)
	, _owner(owner)
	, _player(player) {
		setAttribute(Qt::WA_OpaquePaintEvent, true);
		setMouseTracking(true);
		setFocusPolicy(Qt::StrongFocus);
		if (_player) {
			const bool ok = _player->initializeSoftwareRender([this] {
				crl::on_main(this, [this] {
					update();
				});
			});
			if (!ok) {
				_statusMsg = _player->lastError();
			}
		}
	}

	~SgAngleVideoViewport() override {
		if (_player) {
			_player->freeAngleRenderContext();
		}
	}

	void setStatusMessage(const QString &msg) {
		_statusMsg = msg;
		update();
	}

	void clearFrameToIdle(const QString &msg = QString()) {
		_frameBuf = QImage();
		_statusMsg = msg;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		const qreal dpr = devicePixelRatioF();
		const int pw = std::max(2, static_cast<int>(std::lround(width() * dpr)));
		const int ph = std::max(2, static_cast<int>(std::lround(height() * dpr)));

		const bool hasMedia = _player && _player->isSoftwareRenderActive() && !_player->currentUrl().isEmpty();
		if (hasMedia && _player->renderSoftwareFrame(_frameBuf, pw, ph)) {
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			p.drawImage(rect(), _frameBuf);
			return;
		}

		// Idle or initializing: paint sleek ANGLE-antialiased idle emblem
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

		QPainterPath tri;
		tri.moveTo(cx - 10, cy - 15);
		tri.lineTo(cx + 16, cy);
		tri.lineTo(cx - 10, cy + 15);
		tri.closeSubpath();
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowFg->c);
		p.drawPath(tri);

		p.setFont(st::normalFont);
		p.setPen(WithAlpha(st::windowSubTextFg->c, 210));
		const QString sub = _statusMsg.isEmpty()
			? u"Somethinggram Player  •  MPC-HC / MPV Engine Ready"_q
			: _statusMsg;
		p.drawText(QRect(24, cy + 46, width() - 48, 28), Qt::AlignCenter, sub);
		// Proactive UX polish: subtle actionable hint below idle logo
		p.setPen(WithAlpha(st::windowSubTextFg->c, 130));
		p.drawText(QRect(24, cy + 72, width() - 48, 22), Qt::AlignCenter,
			u"Drop files here or right-click any video  ->  Add to Playlist"_q);
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_owner) {
			_owner->handleVideoMouseMove(_owner->mapFromGlobal(e->globalPosition().toPoint()));
		}
		Ui::RpWidget::mouseMoveEvent(e);
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _owner) {
			setFocus(Qt::MouseFocusReason);
			const auto mods = e->modifiers();
			if (mods.testFlag(Qt::ShiftModifier) || mods.testFlag(Qt::ControlModifier)) {
				const double delta = (e->position().x() < width() * 0.5) ? -10.0 : 10.0;
				_owner->handleVideoSeekClick(delta);
			} else {
				_owner->handleVideoSingleClick();
			}
			e->accept();
			return;
		}
		if (e->button() == Qt::MiddleButton && _owner) {
			_owner->handleVideoMiddleClick();
			e->accept();
			return;
		}
		if (e->button() == Qt::RightButton && _owner) {
			_owner->handleVideoContextMenu(e->globalPosition().toPoint());
			e->accept();
			return;
		}
		if (e->button() == Qt::BackButton && _owner) {
			_owner->handleVideoXButton(false);
			e->accept();
			return;
		}
		if (e->button() == Qt::ForwardButton && _owner) {
			_owner->handleVideoXButton(true);
			e->accept();
			return;
		}
		Ui::RpWidget::mousePressEvent(e);
	}

	void mouseDoubleClickEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _owner) {
			_owner->handleVideoDoubleClickAt(e->position().toPoint(), width());
			e->accept();
			return;
		}
		Ui::RpWidget::mouseDoubleClickEvent(e);
	}

	void wheelEvent(QWheelEvent *e) override {
		if (_owner) {
			const auto mods = e->modifiers();
			_owner->handleVideoWheel(
				e->angleDelta().y(),
				(mods & Qt::ShiftModifier) != 0,
				(mods & Qt::ControlModifier) != 0);
			e->accept();
			return;
		}
		Ui::RpWidget::wheelEvent(e);
	}

private:
	SgMediaPlayerWindow *_owner = nullptr;
	SgMpvPlayer *_player = nullptr;
	QImage _frameBuf;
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

	void resetToIdle() {
		_position = 0.0;
		_duration = 0.0;
		_cacheTime = 0.0;
		_paused = true;
		_draggingSeek = false;
		_chapters.clear();
		_abA = -1.0;
		_abB = -1.0;
		_audioCount = 0;
		_statusLeft = u"Idle"_q;
		_statusRight = u"Ready"_q;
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
		// Scrubber thumb (softly dimmed in clean idle state when duration == 0)
		const qreal thumbX = trackBg.left() + trackBg.width() * frac;
		const qreal thumbR = (_duration > 0.0 && (_seekHovered || _draggingSeek)) ? 7.0 : 5.5;
		const QColor thumbFill = (_duration > 0.0)
			? st::activeButtonBg->c
			: WithAlpha(st::windowSubTextFg->c, 110);
		const QColor thumbBorder = (_duration > 0.0)
			? QColor(255, 255, 255, 180)
			: WithAlpha(st::windowSubTextFg->c, 145);
		PaintGlossyPill(
			p,
			QRectF(thumbX - thumbR, trackY - thumbR, thumbR * 2.0, thumbR * 2.0),
			thumbR,
			thumbFill,
			thumbBorder,
			_duration > 0.0);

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

			// Authentic MPC-HC 2-Column Layout (#161/#168):
			// Crisp play-indicator gutter + dynamic index width (zero oversized gap!) + clipped title (zero highlight bleed!)
			const int durW = (_items[i].durationSec > 0.0) ? 54 : 0;
			const int rowRightClip = rowR.right() - (durW > 0 ? durW + 10 : 8);
			const QRect textClipRect(rowR.left() + 6, rowR.top(), std::max(20, rowRightClip - (rowR.left() + 6)), rowR.height());
			const int leftX = rowR.left() + 8 - _scrollX;
			const int playGutter = 14;
			const int idxW = std::max(18, fm.horizontalAdvance(QString("%1.").arg(std::max<int>(9, int(_items.size())))) + 4);

			p.save();
			p.setClipRect(textClipRect.intersected(_listRect));
			p.setFont(isCur ? st::semiboldFont : st::normalFont);
			if (isCur) {
				p.setPen(st::windowActiveTextFg->c);
				p.drawText(QRect(leftX, rowR.top(), playGutter, rowR.height()), Qt::AlignVCenter | Qt::AlignLeft, u"▶"_q);
			}
			p.setPen(isCur ? st::windowActiveTextFg->c : st::windowSubTextFg->c);
			p.drawText(QRect(leftX + playGutter, rowR.top(), idxW, rowR.height()), Qt::AlignVCenter | Qt::AlignRight, QString("%1.").arg(i + 1));

			// Clean title starting immediately after index + 6px gap
			p.setPen(isCur ? st::windowActiveTextFg->c : st::windowFg->c);
			const int titleX = leftX + playGutter + idxW + 6;
			const int titleW = std::max(60, _maxContentWidth - playGutter - idxW - 14 - durW);
			p.drawText(QRect(titleX, rowR.top(), titleW, rowR.height()), Qt::AlignVCenter | Qt::AlignLeft, _items[i].title);
			p.restore();

			// Right-aligned duration column (pinned to right edge of row, matching active pill fill cleanly)
			if (durW > 0) {
				const QRect durR(rowR.right() - durW - 6, rowR.top() + 1, durW, rowR.height() - 2);
				p.setFont(st::normalFont);
				p.setPen(isCur ? st::windowActiveTextFg->c : st::windowSubTextFg->c);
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
// 7. SgAngleSettingsSheet — 100% 1:1 MPC-HC 20-Page Options Tree + Complete MPV Backend (#167)
//    Grounded in upstream clsid2/mpc-hc (PPageSheet.cpp) & mpv-player/mpv (options/options.c).
//    100% Telegram native ANGLE/lib_ui (Ui::RpWidget + PainterHighQualityEnabler + style::palette).
// ============================================================================
class SgAngleSettingsSheet final : public Ui::RpWidget {
public:
	explicit SgAngleSettingsSheet(QWidget * /*unusedParent*/, SgMpvPlayer *player, std::function<void()> onSettingsChanged)
	: Ui::RpWidget(nullptr)
	, _player(player)
	, _onChanged(std::move(onSettingsChanged)) {
		// v5.7.13 (#186): Independent parentless top-level window (NOT Always-on-Top, NO Win32 owner)
		// Clicking elsewhere loses focus naturally and sends it behind the active window while staying open.
		setWindowFlags(Qt::Window);
		setWindowTitle(u"Options — Somethinggram Player"_q);
		setMinimumSize(640, 460);
		resize(860, 600);
		setMouseTracking(true);
		hide();
		_outsideHintTimer.setCallback([this] {
			_outsideClickHint = false;
			update();
		});
		_pages = {
			{ 0,  u"Player"_q, false },
			{ 1,  u"  Formats & History"_q, true },
			{ 2,  u"  Keys"_q, true },
			{ 3,  u"  Mouse"_q, true },
			{ 4,  u"  Theme & Logo"_q, true },
			{ 5,  u"  Toolbar & Layout"_q, true },
			{ 6,  u"Playback"_q, false },
			{ 7,  u"  Output (MPV VO / GPU)"_q, true },
			{ 8,  u"  Fullscreen"_q, true },
			{ 9,  u"  Shaders & Scaling"_q, true },
			{ 10, u"  HDR & Color Controls"_q, true },
			{ 11, u"Internal Filters / Cache"_q, false },
			{ 12, u"Audio Renderer & Switcher"_q, false },
			{ 13, u"Subtitles"_q, false },
			{ 14, u"  Default Style"_q, true },
			{ 15, u"  Misc"_q, true },
			{ 16, u"Playlist"_q, false },
			{ 17, u"Tweaks"_q, false },
			{ 18, u"Misc"_q, false },
			{ 19, u"MPV Advanced (mpv.conf)"_q, false },
		};
	}

	void reloadFromConfig() {
		_rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
		update();
	}

	void setInitialPage(int pageIdx) {
		_activePage = std::clamp(pageIdx, 0, int(_pages.size()) - 1);
		_rightScrollY = 0;
		_outsideClickHint = false;
		_outsideHintTimer.cancel();
		update();
	}

	[[nodiscard]] int activePage() const { return _activePage; }
	[[nodiscard]] QString activePageName() const {
		return (_activePage >= 0 && _activePage < _pages.size())
			? _pages[_activePage].label.trimmed()
			: u"Player"_q;
	}

	void persistLastPage(int pageIdx) {
		const int clamped = std::clamp(pageIdx, 0, int(_pages.size()) - 1);
		auto &cfg = ::TeleStream::TeleStreamRuntime::instance().config();
		auto rs = cfg.get_runtime();
		if (rs.mpv_settings_last_page != clamped) {
			rs.mpv_settings_last_page = clamped;
			::tsb::RuntimeSettings savedRs;
			std::string saveErr;
			cfg.save_runtime(rs, savedRs, saveErr);
		}
		_rs.mpv_settings_last_page = clamped;
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		PainterHighQualityEnabler hq(p);

		p.fillRect(rect(), st::windowBg->c);
		const int cardW = std::max(320, width() - 4);
		const int cardH = std::max(260, height() - 4);
		_cardRect = QRect(2, 2, cardW, cardH);

		// Proactive UX polish: pulse card border gently when outside-click is blocked
		const QColor cardBorder = _outsideClickHint
			? WithAlpha(st::activeButtonBg->c, 235)
			: WithAlpha(st::activeButtonBg->c, 130);
		PaintGlossyPill(
			p, _cardRect, 14.0,
			WithAlpha(st::windowBg->c, 248),
			cardBorder,
			true);

		// Header bar
		const int hdrH = 46;
		p.setFont(st::semiboldFont);
		p.setPen(st::windowFg->c);
		p.drawText(QRect(_cardRect.left() + 18, _cardRect.top(), cardW - 250, hdrH),
			Qt::AlignVCenter | Qt::AlignLeft,
			u"Options — Somethinggram Player"_q);

		// Proactive UX polish: active section badge or manual-close feedback pill in header
		const QString pillText = _outsideClickHint
			? u"Manual close only (✕ or Esc)"_q
			: activePageName();
		const int pillW = std::min(200, p.fontMetrics().horizontalAdvance(pillText) + 22);
		const QRect pillRect(_cardRect.right() - 44 - pillW, _cardRect.top() + 11, pillW, 24);
		PaintGlossyPill(
			p, pillRect, 12.0,
			_outsideClickHint ? WithAlpha(st::activeButtonBg->c, 65) : WithAlpha(st::windowBgOver->c, 210),
			_outsideClickHint ? WithAlpha(st::activeButtonBg->c, 185) : WithAlpha(st::activeButtonBg->c, 95),
			true);
		p.setFont(st::normalFont);
		p.setPen(_outsideClickHint ? st::windowActiveTextFg->c : st::windowSubTextFg->c);
		p.drawText(pillRect, Qt::AlignCenter, pillText);

		// Proactive UX polish: crimson hover highlight on manual ✕ close button
		_closeRect = QRect(_cardRect.right() - 36, _cardRect.top() + 10, 26, 26);
		PaintGlossyPill(
			p, _closeRect, 6.0,
			_closeHovered ? QColor(215, 62, 62, 220) : WithAlpha(st::windowBgOver->c, 200),
			Qt::transparent, true);
		p.setFont(st::semiboldFont);
		p.setPen(_closeHovered ? QColor(255, 255, 255) : st::windowSubTextFg->c);
		p.drawText(_closeRect, Qt::AlignCenter, u"✕"_q);
		p.fillRect(QRect(_cardRect.left() + 1, _cardRect.top() + hdrH, cardW - 2, 1), WithAlpha(st::windowSubTextFg->c, 36));

		// Left MPC-HC Options Tree (225px)
		const int treeW = 228;
		_treeRect = QRect(_cardRect.left() + 8, _cardRect.top() + hdrH + 8, treeW, cardH - hdrH - 16);
		_treeHits.clear();
		p.save();
		p.setClipRect(_treeRect);
		int ty = _treeRect.top() - _treeScrollY;
		for (const auto &pg : _pages) {
			const QRect r(_treeRect.left() + 2, ty, _treeRect.width() - 4, 26);
			_treeHits.push_back({ pg.id, r });
			const bool isAct = (pg.id == _activePage);
			const bool isHov = (pg.id == _hoveredTreeId);
			if (isAct || isHov) {
				PaintGlossyPill(
					p, r, 6.0,
					isAct ? WithAlpha(st::activeButtonBg->c, 48) : WithAlpha(st::windowBgOver->c, 180),
					isAct ? WithAlpha(st::activeButtonBg->c, 130) : Qt::transparent,
					isAct);
			}
			p.setFont(pg.isChild ? st::normalFont : st::semiboldFont);
			p.setPen(isAct ? st::windowActiveTextFg->c : (pg.isChild ? st::windowSubTextFg->c : st::windowFg->c));
			p.drawText(r.adjusted(10, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, pg.label);
			ty += 28;
		}
		_maxTreeScroll = std::max(0, int(_pages.size()) * 28 - _treeRect.height());
		p.restore();

		// Vertical divider
		p.fillRect(QRect(_treeRect.right() + 6, _cardRect.top() + hdrH + 1, 1, cardH - hdrH - 2), WithAlpha(st::windowSubTextFg->c, 36));

		// Right controls viewport
		_rightRect = QRect(_treeRect.right() + 14, _cardRect.top() + hdrH + 10, _cardRect.right() - (_treeRect.right() + 24), cardH - hdrH - 20);
		_rows.clear();
		p.save();
		p.setClipRect(_rightRect);

		int y = _rightRect.top() - _rightScrollY;
		auto drawSection = [&](const QString &title) {
			p.setFont(st::semiboldFont);
			p.setPen(st::windowActiveTextFg->c);
			p.drawText(QRect(_rightRect.left() + 6, y, _rightRect.width() - 12, 24), Qt::AlignVCenter | Qt::AlignLeft, title);
			y += 28;
		};
		auto drawInfo = [&](const QString &line) {
			p.setFont(st::normalFont);
			p.setPen(st::windowSubTextFg->c);
			p.drawText(QRect(_rightRect.left() + 8, y, _rightRect.width() - 16, 22), Qt::AlignVCenter | Qt::AlignLeft, line);
			y += 24;
		};
		auto drawToggle = [&](const QString &key, const QString &label, bool value) {
			const QRect r(_rightRect.left() + 2, y, _rightRect.width() - 6, 32);
			_rows.push_back({ key, r, QString() });
			if (_hoveredKey == key) {
				PaintGlossyPill(p, r, 7.0, WithAlpha(st::windowBgOver->c, 190), Qt::transparent, false);
			}
			p.setFont(st::normalFont);
			p.setPen(st::windowFg->c);
			p.drawText(r.adjusted(8, 0, -54, 0), Qt::AlignVCenter | Qt::AlignLeft, label);
			const QRect sw(r.right() - 42, r.center().y() - 9, 34, 18);
			PaintGlossyPill(p, sw, 9.0, value ? st::activeButtonBg->c : WithAlpha(st::windowSubTextFg->c, 75), Qt::transparent, true);
			const int knobX = value ? (sw.right() - 16) : (sw.left() + 2);
			PaintGlossyPill(p, QRectF(knobX, sw.top() + 2, 14, 14), 7.0, QColor(255, 255, 255), Qt::transparent, false);
			y += 35;
		};
		auto drawCycle = [&](const QString &key, const QString &label, const QString &valDisplay) {
			const QRect r(_rightRect.left() + 2, y, _rightRect.width() - 6, 32);
			_rows.push_back({ key, r, valDisplay });
			if (_hoveredKey == key) {
				PaintGlossyPill(p, r, 7.0, WithAlpha(st::windowBgOver->c, 190), Qt::transparent, false);
			}
			p.setFont(st::normalFont);
			p.setPen(st::windowFg->c);
			p.drawText(r.adjusted(8, 0, -170, 0), Qt::AlignVCenter | Qt::AlignLeft, label);
			const QRect badge(r.right() - 160, r.top() + 4, 152, 24);
			PaintGlossyPill(p, badge, 6.0, WithAlpha(st::activeButtonBg->c, 36), WithAlpha(st::activeButtonBg->c, 110), true);
			p.setFont(st::semiboldFont);
			p.setPen(st::windowActiveTextFg->c);
			p.drawText(badge, Qt::AlignCenter, valDisplay);
			y += 35;
		};
		auto drawActionBtn = [&](const QString &key, const QString &label, const QString &payload = QString()) {
			const QRect r(_rightRect.left() + 6, y, std::min(320, _rightRect.width() - 16), 30);
			_rows.push_back({ key, r, payload });
			PaintGlossyPill(
				p, r, 7.0,
				(_hoveredKey == key) ? WithAlpha(st::activeButtonBg->c, 75) : WithAlpha(st::activeButtonBg->c, 40),
				WithAlpha(st::activeButtonBg->c, 125),
				true);
			p.setFont(st::semiboldFont);
			p.setPen(st::windowFg->c);
			p.drawText(r, Qt::AlignCenter, label);
			y += 36;
		};

		auto getMpvOpt = [&](const std::string &k, const QString &defVal) -> QString {
			auto it = _rs.mpv_custom_options.find(k);
			return (it != _rs.mpv_custom_options.end()) ? QString::fromStdString(it->second) : defVal;
		};

		switch (_activePage) {
		case 0: // Player
			drawSection(u"Player (MPC-HC PPagePlayer)"_q);
			drawCycle(u"ui_style"_q, u"Player UI Style"_q, QString::fromStdString(_rs.mpv_ui_style));
			drawToggle(u"autoplay"_q, u"Auto-play when opening playlist"_q, _rs.mpv_autoplay_on_playlist);
			drawToggle(u"resume"_q, u"Remember file playback position"_q, _rs.mpv_remember_position);
			drawToggle(u"autoadv"_q, u"Auto-advance to next playlist item"_q, _rs.mpv_auto_advance);
			drawToggle(u"opt_ontop"_q, u"Keep Options window always on top"_q, _rs.mpv_options_always_on_top);
			drawToggle(u"close_outside"_q, u"Close Player Settings when clicking outside"_q, _rs.mpv_settings_close_on_outside_click);
			drawToggle(u"remember_page"_q, u"Remember last opened settings section"_q, _rs.mpv_settings_remember_last_page);
			drawCycle(u"after_pb"_q, u"After Playback"_q, QString::fromStdString(_rs.mpv_after_playback));
			break;
		case 1: // Formats & History
			drawSection(u"Formats & History (MPC-HC PPageFormats)"_q);
			drawToggle(u"resume"_q, u"Keep history of recently opened files & positions"_q, _rs.mpv_remember_position);
			drawToggle(u"mpv:save-position-on-quit"_q, u"MPV save-position-on-quit"_q, getMpvOpt("save-position-on-quit", u"no"_q) == u"yes"_q);
			drawInfo(u"Supported containers: MKV, MP4, WebM, AVI, MOV, TS, M2TS, FLV, MP3, FLAC, OGG, M3U8."_q);
			break;
		case 2: // Keys
			drawSection(u"Keyboard Shortcuts (MPC-HC PPageAccelTbl)"_q);
			drawInfo(u"Space / K  —  Play / Pause        |   F / Alt+Enter  —  Fullscreen"_q);
			drawInfo(u"Left / Right  —  Seek -/+ 5s       |   Shift+Left/Right  —  Frame Step"_q);
			drawInfo(u"Up / Down  —  Volume +/- 5%        |   M  —  Mute / Unmute"_q);
			drawInfo(u"Ctrl+7  —  Toggle Playlist         |   O  —  Player Options"_q);
			drawInfo(u"A / V  —  Cycle Audio / Subtitles  |   S  —  Save Screenshot"_q);
			drawInfo(u"I  —  Stats Overlay                |   PageUp / PageDown  —  Prev / Next Track"_q);
			drawInfo(u"Ctrl+G  —  Jump to Time            |   Ctrl+A  —  Always on Top"_q);
			break;
		case 3: // Mouse
			drawSection(u"Mouse Bindings (MPC-HC PPageMouse)"_q);
			drawCycle(u"dblclick"_q, u"Left Double-Click Action"_q, QString::fromStdString(_rs.mpv_double_click_action));
			drawInfo(u"Mouse Wheel  —  Adjust Volume (+/- 5%)"_q);
			drawInfo(u"XButton1 / XButton2  —  Previous / Next Playlist Track"_q);
			drawInfo(u"Right-Click  —  Full MPC-HC Context Menu"_q);
			break;
		case 4: // Theme & Logo
			drawSection(u"Theme & Logo (MPC-HC PPageTheme / PPageLogo)"_q);
			drawInfo(u"Foundation: 100% Telegram Native ANGLE / lib_ui + live style::palette."_q);
			drawCycle(u"view_preset"_q, u"View Preset"_q, QString::fromStdString(_rs.mpv_view_preset));
			drawToggle(u"show_menu"_q, u"Show Caption & Menu Bar"_q, _rs.mpv_show_caption_menu);
			drawToggle(u"show_seek"_q, u"Show Seek Bar"_q, _rs.mpv_show_seekbar);
			drawToggle(u"show_ctrl"_q, u"Show Transport Controls"_q, _rs.mpv_show_controls);
			drawToggle(u"show_stat"_q, u"Show Status Bar"_q, _rs.mpv_show_status_bar);
			break;
		case 5: // Toolbar & Layout
			drawSection(u"Toolbar & Layout (MPC-HC PPageToolBar)"_q);
			drawToggle(u"thumbs"_q, u"Seekbar hover thumbnail preview (SW-Render)"_q, _rs.mpv_seekbar_thumbnails);
			drawToggle(u"stats_bar"_q, u"Detailed bitrate / codec / FPS telemetry in status bar"_q, _rs.mpv_detailed_stats_status_bar);
			drawToggle(u"stats_ext"_q, u"Extended telemetry (hwdec, pixfmt, drops, cache, A/V sync)"_q, _rs.mpv_detailed_stats_extended);
			drawCycle(u"pl_width"_q, u"Default Playlist Width (px)"_q, QString::number(_rs.mpv_playlist_width));
			drawCycle(u"cb_height"_q, u"Control Bar Height (px)"_q, QString::number(_rs.mpv_control_bar_height));
			break;
		case 6: // Playback
			drawSection(u"Playback (MPC-HC PPagePlayback)"_q);
			drawToggle(u"fastseek"_q, u"Fast keyframe seeking (eliminates seek lag)"_q, _rs.mpv_fast_seek_keyframes);
			drawToggle(u"autoadv"_q, u"Auto-advance to next item in playlist"_q, _rs.mpv_auto_advance);
			drawCycle(u"mpv_cycle:hr-seek"_q, u"MPV hr-seek mode"_q, getMpvOpt("hr-seek", _rs.mpv_fast_seek_keyframes ? u"default"_q : u"yes"_q));
			drawCycle(u"mpv_cycle:loop-file"_q, u"MPV loop-file"_q, getMpvOpt("loop-file", u"no"_q));
			drawCycle(u"mpv_cycle:loop-playlist"_q, u"MPV loop-playlist"_q, getMpvOpt("loop-playlist", u"no"_q));
			drawToggle(u"mpv:hr-seek-framedrop"_q, u"MPV hr-seek-framedrop"_q, getMpvOpt("hr-seek-framedrop", u"yes"_q) == u"yes"_q);
			break;
		case 7: // Output (MPV VO / GPU)
			drawSection(u"Output & Video Renderer (MPC-HC PPageOutput + MPV VO)"_q);
			drawCycle(u"mpv_vo"_q, u"Video Output (vo)"_q, QString::fromStdString(_rs.mpv_vo));
			drawCycle(u"mpv_hwdec"_q, u"Hardware Decoder (hwdec)"_q, QString::fromStdString(_rs.mpv_hwdec));
			drawCycle(u"mpv_cycle:gpu-api"_q, u"MPV gpu-api"_q, getMpvOpt("gpu-api", u"d3d11"_q));
			drawCycle(u"mpv_cycle:video-sync"_q, u"MPV video-sync"_q, getMpvOpt("video-sync", u"audio"_q));
			drawToggle(u"mpv:interpolation"_q, u"MPV Temporal Interpolation (smooth motion)"_q, getMpvOpt("interpolation", u"no"_q) == u"yes"_q);
			drawCycle(u"mpv_cycle:tscale"_q, u"MPV Interpolation Filter (tscale)"_q, getMpvOpt("tscale", u"oversample"_q));
			drawToggle(u"deint"_q, u"Deinterlace video"_q, _player ? _player->isDeinterlace() : false);
			break;
		case 8: // Fullscreen
			drawSection(u"Fullscreen (MPC-HC PPageFullscreen)"_q);
			drawCycle(u"fs_mode"_q, u"Fullscreen Mode"_q, QString::fromStdString(_rs.mpv_fullscreen_mode));
			drawToggle(u"fs_hover"_q, u"Show edge-hover controls on mouse move"_q, _rs.mpv_fullscreen_show_controls_on_move);
			drawToggle(u"fs_inst"_q, u"Instant hide overlays (0 ms) when cursor leaves"_q, _rs.mpv_fullscreen_instant_hide_overlays);
			drawToggle(u"osc"_q, u"Simplified Fullscreen Controls (OFF = Edge-Hover)"_q, _rs.mpv_fullscreen_simple_controls);
			drawToggle(u"autohide"_q, u"Auto-hide mouse cursor in fullscreen"_q, _rs.mpv_cursor_hide_delay_ms > 0);
			drawCycle(u"cursor_ms"_q, u"Cursor auto-hide delay (ms)"_q, QString::number(_rs.mpv_cursor_hide_delay_ms));
			break;
		case 9: // Shaders & Scaling
			drawSection(u"Shaders & Scaling (MPC-HC PPageShaders + MPV Scalers)"_q);
			drawCycle(u"shader_preset"_q, u"GLSL Shader Preset"_q, QString::fromStdString(_rs.mpv_shader_preset));
			drawCycle(u"mpv_cycle:scale"_q, u"Luma Upscaler (scale)"_q, getMpvOpt("scale", u"spline36"_q));
			drawCycle(u"mpv_cycle:cscale"_q, u"Chroma Upscaler (cscale)"_q, getMpvOpt("cscale", u"spline36"_q));
			drawCycle(u"mpv_cycle:dscale"_q, u"Downscaler (dscale)"_q, getMpvOpt("dscale", u"mitchell"_q));
			drawToggle(u"mpv:deband"_q, u"MPV Debanding (deband)"_q, getMpvOpt("deband", u"no"_q) == u"yes"_q);
			drawToggle(u"mpv:sigmoid-upscaling"_q, u"MPV Sigmoid Upscaling"_q, getMpvOpt("sigmoid-upscaling", u"yes"_q) == u"yes"_q);
			drawToggle(u"mpv:correct-downscaling"_q, u"MPV Correct Downscaling"_q, getMpvOpt("correct-downscaling", u"yes"_q) == u"yes"_q);
			drawCycle(u"mpv_cycle:dither-depth"_q, u"Dither Depth"_q, getMpvOpt("dither-depth", u"auto"_q));
			break;
		case 10: // HDR & Color
			drawSection(u"HDR Tone-Mapping & Color Controls (MPC-HC Color + MPV)"_q);
			drawToggle(u"hdr"_q, u"Enable HDR10/HLG-to-SDR Tone-Mapping"_q, _rs.mpv_hdr_tonemap);
			drawCycle(u"mpv_cycle:tone-mapping"_q, u"MPV tone-mapping curve"_q, getMpvOpt("tone-mapping", u"bt.2446a"_q));
			drawToggle(u"mpv:hdr-compute-peak"_q, u"MPV hdr-compute-peak"_q, getMpvOpt("hdr-compute-peak", u"yes"_q) == u"yes"_q);
			drawCycle(u"color_bright"_q, u"Brightness (-100..100)"_q, QString::number(_rs.mpv_color_brightness));
			drawCycle(u"color_cont"_q, u"Contrast (-100..100)"_q, QString::number(_rs.mpv_color_contrast));
			drawCycle(u"color_sat"_q, u"Saturation (-100..100)"_q, QString::number(_rs.mpv_color_saturation));
			drawCycle(u"color_gamma"_q, u"Gamma (-100..100)"_q, QString::number(_rs.mpv_color_gamma));
			drawCycle(u"color_hue"_q, u"Hue (-100..100)"_q, QString::number(_rs.mpv_color_hue));
			drawActionBtn(u"color_reset"_q, u"Reset All Color Controls to 0"_q);
			break;
		case 11: // Internal Filters / Demuxer & Cache
			drawSection(u"Internal Filters, Demuxer & Stream Cache (MPC-HC + MPV)"_q);
			drawToggle(u"mpv:cache"_q, u"Enable Stream Cache (cache)"_q, getMpvOpt("cache", u"yes"_q) == u"yes"_q);
			drawCycle(u"mpv_cycle:demuxer-max-bytes"_q, u"Forward Cache Size (demuxer-max-bytes)"_q, getMpvOpt("demuxer-max-bytes", u"134217728"_q));
			drawCycle(u"mpv_cycle:demuxer-max-back-bytes"_q, u"Back Cache Size (demuxer-max-back-bytes)"_q, getMpvOpt("demuxer-max-back-bytes", u"67108864"_q));
			drawCycle(u"mpv_cycle:demuxer-readahead-secs"_q, u"Readahead Seconds"_q, getMpvOpt("demuxer-readahead-secs", u"15"_q));
			drawCycle(u"mpv_cycle:network-timeout"_q, u"Network Timeout (sec)"_q, getMpvOpt("network-timeout", u"30"_q));
			drawToggle(u"mpv:vd-lavc-fast"_q, u"FFmpeg Fast Decoding (vd-lavc-fast)"_q, getMpvOpt("vd-lavc-fast", u"no"_q) == u"yes"_q);
			break;
		case 12: // Audio Renderer & Switcher
			drawSection(u"Audio Renderer & Switcher (MPC-HC PPageAudioSwitcher + MPV)"_q);
			drawCycle(u"mpv_cycle:ao"_q, u"Audio Output Driver (ao)"_q, getMpvOpt("ao", u"wasapi"_q));
			drawToggle(u"mpv:audio-exclusive"_q, u"WASAPI Exclusive Mode (audio-exclusive)"_q, getMpvOpt("audio-exclusive", u"no"_q) == u"yes"_q);
			drawCycle(u"mpv_cycle:audio-channels"_q, u"Speaker Layout (audio-channels)"_q, getMpvOpt("audio-channels", u"auto-safe"_q));
			drawCycle(u"mpv_cycle:volume-max"_q, u"Max Software Volume Boost (%)"_q, getMpvOpt("volume-max", u"200"_q));
			drawToggle(u"mpv:audio-pitch-correction"_q, u"Pitch Correction on Speed Change"_q, getMpvOpt("audio-pitch-correction", u"yes"_q) == u"yes"_q);
			drawToggle(u"mpv:audio-normalize-downmix"_q, u"Normalize Surround Downmix"_q, getMpvOpt("audio-normalize-downmix", u"no"_q) == u"yes"_q);
			drawCycle(u"mpv_cycle:gapless-audio"_q, u"Gapless Audio"_q, getMpvOpt("gapless-audio", u"weak"_q));
			break;
		case 13: // Subtitles
			drawSection(u"Subtitles (MPC-HC PPageSubtitles + MPV)"_q);
			drawCycle(u"mpv_cycle:sub-auto"_q, u"Auto-load External Subtitles (sub-auto)"_q, getMpvOpt("sub-auto", u"fuzzy"_q));
			drawToggle(u"mpv:sub-visibility"_q, u"Show Subtitles (sub-visibility)"_q, getMpvOpt("sub-visibility", u"yes"_q) == u"yes"_q);
			drawToggle(u"mpv:sub-ass"_q, u"Render ASS/SSA Styling (sub-ass)"_q, getMpvOpt("sub-ass", u"yes"_q) == u"yes"_q);
			drawCycle(u"mpv_cycle:sub-ass-override"_q, u"ASS Style Override"_q, getMpvOpt("sub-ass-override", u"no"_q));
			drawToggle(u"mpv:sub-fix-timing"_q, u"Fix Subtitle Overlap Timing"_q, getMpvOpt("sub-fix-timing", u"no"_q) == u"yes"_q);
			drawToggle(u"mpv:sub-use-margins"_q, u"Render Subtitles in Black Bars (sub-use-margins)"_q, getMpvOpt("sub-use-margins", u"yes"_q) == u"yes"_q);
			break;
		case 14: // Subtitles Default Style
			drawSection(u"Subtitle Default Style (MPC-HC PPageSubStyle + MPV)"_q);
			drawCycle(u"mpv_cycle:sub-font-size"_q, u"Subtitle Font Size"_q, getMpvOpt("sub-font-size", u"55"_q));
			drawCycle(u"mpv_cycle:sub-border-size"_q, u"Outline Border Size"_q, getMpvOpt("sub-border-size", u"3"_q));
			drawCycle(u"mpv_cycle:sub-shadow-offset"_q, u"Drop Shadow Offset"_q, getMpvOpt("sub-shadow-offset", u"1"_q));
			drawToggle(u"mpv:sub-bold"_q, u"Bold Subtitles (sub-bold)"_q, getMpvOpt("sub-bold", u"no"_q) == u"yes"_q);
			drawToggle(u"mpv:sub-italic"_q, u"Italic Subtitles (sub-italic)"_q, getMpvOpt("sub-italic", u"no"_q) == u"yes"_q);
			drawCycle(u"mpv_cycle:sub-pos"_q, u"Vertical Position % (sub-pos)"_q, getMpvOpt("sub-pos", u"100"_q));
			break;
		case 15: // Subtitles Misc
			drawSection(u"Subtitles Misc (MPC-HC PPageSubMisc + MPV)"_q);
			drawCycle(u"mpv_cycle:sub-codepage"_q, u"Character Encoding (sub-codepage)"_q, getMpvOpt("sub-codepage", u"auto"_q));
			drawToggle(u"mpv:sub-gray"_q, u"Grayscale Image Subtitles (sub-gray)"_q, getMpvOpt("sub-gray", u"no"_q) == u"yes"_q);
			drawCycle(u"mpv_cycle:blend-subtitles"_q, u"Blend Subtitles into Video"_q, getMpvOpt("blend-subtitles", u"no"_q));
			break;
		case 16: // Playlist
			drawSection(u"Playlist Behavior (MPC-HC + Somethinggram)"_q);
			drawToggle(u"delprev"_q, u"Select previous item when deleting from playlist"_q, _rs.mpv_playlist_delete_select_prev);
			drawCycle(u"readd_mode"_q, u"When Re-Adding Already-Present Item"_q,
				_rs.mpv_playlist_readd_mode == "move_to_end" ? u"Move to End"_q : u"Append at End"_q);
			drawToggle(u"autoplay"_q, u"Auto-play when opening new playlist"_q, _rs.mpv_autoplay_on_playlist);
			drawToggle(u"autoadv"_q, u"Auto-advance to next track"_q, _rs.mpv_auto_advance);
			break;
		case 17: // Tweaks
			drawSection(u"Tweaks (MPC-HC PPageTweaks + MPV OSD/Screenshot)"_q);
			drawToggle(u"fastseek"_q, u"Fast seek (on keyframe)"_q, _rs.mpv_fast_seek_keyframes);
			drawCycle(u"mpv_cycle:screenshot-format"_q, u"Screenshot Image Format"_q, getMpvOpt("screenshot-format", u"png"_q));
			drawCycle(u"mpv_cycle:osd-duration"_q, u"OSD Message Duration (ms)"_q, getMpvOpt("osd-duration", u"1600"_q));
			drawCycle(u"mpv_cycle:osd-font-size"_q, u"OSD Font Size"_q, getMpvOpt("osd-font-size", u"38"_q));
			break;
		case 18: // Misc
			drawSection(u"Miscellaneous (MPC-HC PPageMisc)"_q);
			drawToggle(u"opt_ontop"_q, u"Options Window Always on Top"_q, _rs.mpv_options_always_on_top);
			drawActionBtn(u"reset_all"_q, u"Reset All Player & MPV Settings to Defaults"_q);
			break;
		case 19: // MPV Advanced (mpv.conf 576+ Option Inspector)
			drawSection(u"MPV Advanced — Full mpv.conf Key/Value Backend (576+ Options)"_q);
			drawInfo(u"Add or edit ANY upstream mpv-player/mpv option (options/options.c) live:"_q);
			drawActionBtn(u"mpv_add_custom"_q, u"+ Add / Edit Custom MPV Option (key=value)..."_q);
			if (_rs.mpv_custom_options.empty()) {
				drawInfo(u"(No custom mpv.conf overrides yet — click above to add any libmpv option.)"_q);
			} else {
				for (const auto &[k, v] : _rs.mpv_custom_options) {
					const QString qk = QString::fromStdString(k);
					const QString qv = QString::fromStdString(v);
					drawCycle(u"mpv_del:"_q + qk, qk + u"  =  "_q + qv, u"Remove ✕"_q);
				}
			}
			break;
		}

		_maxRightScroll = std::max(0, (y + _rightScrollY) - _rightRect.bottom() + 12);
		p.restore();
	}

	void wheelEvent(QWheelEvent *e) override {
		const int dy = e->angleDelta().y() / 2;
		if (_treeRect.contains(e->position().toPoint())) {
			_treeScrollY = std::clamp(_treeScrollY - dy, 0, _maxTreeScroll);
		} else {
			_rightScrollY = std::clamp(_rightScrollY - dy, 0, _maxRightScroll);
		}
		update();
		e->accept();
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		int hitTree = -1;
		for (const auto &t : _treeHits) {
			if (t.rect.contains(e->pos())) {
				hitTree = t.id;
				break;
			}
		}
		QString hitKey;
		for (const auto &r : _rows) {
			if (r.rect.contains(e->pos())) {
				hitKey = r.key;
				break;
			}
		}
		const bool hitClose = _closeRect.contains(e->pos());
		if (hitTree != _hoveredTreeId || hitKey != _hoveredKey || hitClose != _closeHovered) {
			_hoveredTreeId = hitTree;
			_hoveredKey = hitKey;
			_closeHovered = hitClose;
			setCursor((hitTree >= 0 || !hitKey.isEmpty() || hitClose) ? Qt::PointingHandCursor : Qt::ArrowCursor);
			update();
		}
	}

	void keyPressEvent(QKeyEvent *e) override {
		if (e->key() == Qt::Key_Escape) {
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"INFO", "SETTINGS",
				"closed trigger=esc_key page=" + std::to_string(_activePage));
			hide();
			e->accept();
			return;
		}
		Ui::RpWidget::keyPressEvent(e);
	}

	void closeEvent(QCloseEvent *e) override {
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"INFO", "SETTINGS",
			"closed trigger=window_close page=" + std::to_string(_activePage));
		hide();
		e->ignore();
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) return;
		if (_closeRect.contains(e->pos())) {
			_outsideHintTimer.cancel();
			_outsideClickHint = false;
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"INFO", "SETTINGS",
				"closed trigger=close_button page=" + std::to_string(_activePage)
				+ " (" + activePageName().toStdString() + ")");
			hide();
			return;
		}
		if (!_cardRect.contains(e->pos())) {
			if (_rs.mpv_settings_close_on_outside_click) {
				_outsideHintTimer.cancel();
				_outsideClickHint = false;
				::TeleStream::TeleStreamRuntime::instance().hub().log_module(
					"INFO", "SETTINGS",
					"closed trigger=outside_click option_enabled=true page=" + std::to_string(_activePage));
				hide();
			} else {
				// Default behavior: manual close only; give subtle visual feedback
				_outsideClickHint = true;
				_outsideHintTimer.callOnce(1800);
				update();
				::TeleStream::TeleStreamRuntime::instance().hub().log_module(
					"INFO", "SETTINGS",
					"outside_click ignored (close_on_outside_click=false, manual_close_only) page="
					+ std::to_string(_activePage));
			}
			return;
		}
		for (const auto &t : _treeHits) {
			if (t.rect.contains(e->pos())) {
				_activePage = t.id;
				_rightScrollY = 0;
				persistLastPage(t.id);
				::TeleStream::TeleStreamRuntime::instance().hub().log_module(
					"INFO", "SETTINGS",
					"section_selected page=" + std::to_string(_activePage)
					+ " (" + activePageName().toStdString() + ")");
				update();
				return;
			}
		}
		for (const auto &r : _rows) {
			if (!r.rect.contains(e->pos())) continue;
			auto &cfg = ::TeleStream::TeleStreamRuntime::instance().config();
			auto rs = cfg.get_runtime();
			auto cycleVec = [](const std::string &cur, const std::vector<std::string> &vals) -> std::string {
				for (size_t i = 0; i < vals.size(); ++i) {
					if (vals[i] == cur) return vals[(i + 1) % vals.size()];
				}
				return vals.front();
			};
			auto setMpv = [&](const std::string &k, const std::string &v) {
				rs.mpv_custom_options[k] = v;
				if (_player) _player->setOptionLive(QString::fromStdString(k), QString::fromStdString(v));
			};

			if (r.key == u"autoplay"_q) {
				rs.mpv_autoplay_on_playlist = !rs.mpv_autoplay_on_playlist;
				if (_player) _player->setAutoPlayOnPlaylist(rs.mpv_autoplay_on_playlist);
			} else if (r.key == u"resume"_q) {
				rs.mpv_remember_position = !rs.mpv_remember_position;
				if (_player) _player->setRememberPosition(rs.mpv_remember_position);
			} else if (r.key == u"autoadv"_q) {
				rs.mpv_auto_advance = !rs.mpv_auto_advance;
				if (_player) _player->setAutoAdvance(rs.mpv_auto_advance);
			} else if (r.key == u"fastseek"_q) {
				rs.mpv_fast_seek_keyframes = !rs.mpv_fast_seek_keyframes;
				if (_player) _player->setFastSeekKeyframes(rs.mpv_fast_seek_keyframes);
			} else if (r.key == u"thumbs"_q) {
				rs.mpv_seekbar_thumbnails = !rs.mpv_seekbar_thumbnails;
			} else if (r.key == u"delprev"_q) {
				rs.mpv_playlist_delete_select_prev = !rs.mpv_playlist_delete_select_prev;
			} else if (r.key == u"readd_mode"_q) {
				rs.mpv_playlist_readd_mode = (rs.mpv_playlist_readd_mode == "move_to_end") ? "append" : "move_to_end";
			} else if (r.key == u"hdr"_q) {
				rs.mpv_hdr_tonemap = !rs.mpv_hdr_tonemap;
				if (_player) _player->setHdrToneMapping(rs.mpv_hdr_tonemap);
			} else if (r.key == u"deint"_q) {
				if (_player) _player->setDeinterlace(!_player->isDeinterlace());
			} else if (r.key == u"osc"_q) {
				rs.mpv_fullscreen_simple_controls = !rs.mpv_fullscreen_simple_controls;
			} else if (r.key == u"autohide"_q) {
				rs.mpv_cursor_hide_delay_ms = (rs.mpv_cursor_hide_delay_ms > 0) ? 0 : 1200;
			} else if (r.key == u"cursor_ms"_q) {
				static const std::vector<int> ds = { 0, 800, 1200, 2200, 4000 };
				auto it = std::find(ds.begin(), ds.end(), rs.mpv_cursor_hide_delay_ms);
				rs.mpv_cursor_hide_delay_ms = (it == ds.end()) ? 1200 : ds[((it - ds.begin()) + 1) % ds.size()];
			} else if (r.key == u"fs_mode"_q) {
				rs.mpv_fullscreen_mode = (rs.mpv_fullscreen_mode == "borderless") ? "exclusive" : "borderless";
			} else if (r.key == u"fs_hover"_q) {
				rs.mpv_fullscreen_show_controls_on_move = !rs.mpv_fullscreen_show_controls_on_move;
			} else if (r.key == u"fs_inst"_q) {
				rs.mpv_fullscreen_instant_hide_overlays = !rs.mpv_fullscreen_instant_hide_overlays;
			} else if (r.key == u"opt_ontop"_q) {
				rs.mpv_options_always_on_top = !rs.mpv_options_always_on_top;
			} else if (r.key == u"close_outside"_q) {
				rs.mpv_settings_close_on_outside_click = !rs.mpv_settings_close_on_outside_click;
				_outsideClickHint = false;
				_outsideHintTimer.cancel();
			} else if (r.key == u"remember_page"_q) {
				rs.mpv_settings_remember_last_page = !rs.mpv_settings_remember_last_page;
				if (rs.mpv_settings_remember_last_page) {
					rs.mpv_settings_last_page = _activePage;
				}
			} else if (r.key == u"ui_style"_q) {
				rs.mpv_ui_style = (rs.mpv_ui_style == "mpc-hc") ? "mpv" : "mpc-hc";
			} else if (r.key == u"after_pb"_q) {
				rs.mpv_after_playback = cycleVec(rs.mpv_after_playback, { "do_nothing", "play_next", "exit" });
			} else if (r.key == u"dblclick"_q) {
				rs.mpv_double_click_action = cycleVec(rs.mpv_double_click_action, { "fullscreen", "maximize", "play_pause" });
			} else if (r.key == u"view_preset"_q) {
				rs.mpv_view_preset = cycleVec(rs.mpv_view_preset, { "normal", "compact", "minimal" });
				rs.mpv_show_caption_menu = (rs.mpv_view_preset == "normal");
				rs.mpv_show_seekbar = (rs.mpv_view_preset != "minimal");
				rs.mpv_show_controls = (rs.mpv_view_preset != "minimal");
				rs.mpv_show_status_bar = (rs.mpv_view_preset == "normal");
			} else if (r.key == u"show_menu"_q) { rs.mpv_show_caption_menu = !rs.mpv_show_caption_menu;
			} else if (r.key == u"show_seek"_q) { rs.mpv_show_seekbar = !rs.mpv_show_seekbar;
			} else if (r.key == u"show_ctrl"_q) { rs.mpv_show_controls = !rs.mpv_show_controls;
			} else if (r.key == u"show_stat"_q) { rs.mpv_show_status_bar = !rs.mpv_show_status_bar;
			} else if (r.key == u"stats_bar"_q) { rs.mpv_detailed_stats_status_bar = !rs.mpv_detailed_stats_status_bar;
			} else if (r.key == u"stats_ext"_q) { rs.mpv_detailed_stats_extended = !rs.mpv_detailed_stats_extended;
			} else if (r.key == u"pl_width"_q) {
				rs.mpv_playlist_width = (rs.mpv_playlist_width >= 440) ? 240 : rs.mpv_playlist_width + 40;
			} else if (r.key == u"cb_height"_q) {
				rs.mpv_control_bar_height = (rs.mpv_control_bar_height >= 148) ? 108 : rs.mpv_control_bar_height + 10;
			} else if (r.key == u"mpv_vo"_q) {
				rs.mpv_vo = cycleVec(rs.mpv_vo, { "libmpv", "gpu", "gpu-next", "direct3d" });
			} else if (r.key == u"mpv_hwdec"_q) {
				rs.mpv_hwdec = cycleVec(rs.mpv_hwdec, { "auto-copy", "d3d11va-copy", "d3d11va", "nvdec", "auto-safe", "no" });
				if (_player) _player->setOptionLive(u"hwdec"_q, QString::fromStdString(rs.mpv_hwdec));
			} else if (r.key == u"shader_preset"_q) {
				rs.mpv_shader_preset = cycleVec(rs.mpv_shader_preset, { "none", "deband", "anime4k-fast", "anime4k-hq" });
				if (_player) _player->setShaderPreset(QString::fromStdString(rs.mpv_shader_preset));
			} else if (r.key == u"color_bright"_q) {
				rs.mpv_color_brightness = (rs.mpv_color_brightness >= 40) ? -40 : rs.mpv_color_brightness + 10;
				if (_player) _player->setColorControl(u"brightness"_q, rs.mpv_color_brightness);
			} else if (r.key == u"color_cont"_q) {
				rs.mpv_color_contrast = (rs.mpv_color_contrast >= 40) ? -40 : rs.mpv_color_contrast + 10;
				if (_player) _player->setColorControl(u"contrast"_q, rs.mpv_color_contrast);
			} else if (r.key == u"color_sat"_q) {
				rs.mpv_color_saturation = (rs.mpv_color_saturation >= 40) ? -40 : rs.mpv_color_saturation + 10;
				if (_player) _player->setColorControl(u"saturation"_q, rs.mpv_color_saturation);
			} else if (r.key == u"color_gamma"_q) {
				rs.mpv_color_gamma = (rs.mpv_color_gamma >= 40) ? -40 : rs.mpv_color_gamma + 10;
				if (_player) _player->setColorControl(u"gamma"_q, rs.mpv_color_gamma);
			} else if (r.key == u"color_hue"_q) {
				rs.mpv_color_hue = (rs.mpv_color_hue >= 40) ? -40 : rs.mpv_color_hue + 10;
				if (_player) _player->setColorControl(u"hue"_q, rs.mpv_color_hue);
			} else if (r.key == u"color_reset"_q) {
				rs.mpv_color_brightness = rs.mpv_color_contrast = rs.mpv_color_saturation = rs.mpv_color_gamma = rs.mpv_color_hue = 0;
				if (_player) {
					for (const char *c : { "brightness", "contrast", "saturation", "gamma", "hue" }) {
						_player->setColorControl(QString::fromLatin1(c), 0);
					}
				}
			} else if (r.key == u"reset_all"_q) {
				rs.mpv_custom_options.clear();
				rs.mpv_color_brightness = rs.mpv_color_contrast = rs.mpv_color_saturation = rs.mpv_color_gamma = rs.mpv_color_hue = 0;
				rs.mpv_playlist_readd_mode = "append";
				rs.mpv_playlist_delete_select_prev = true;
				rs.mpv_fast_seek_keyframes = true;
				rs.mpv_seekbar_thumbnails = true;
				rs.mpv_settings_close_on_outside_click = false;
				rs.mpv_settings_remember_last_page = true;
				rs.mpv_settings_last_page = 0;
			} else if (r.key == u"mpv_add_custom"_q) {
				bool ok = false;
				const QString kv = QInputDialog::getText(this, u"Add / Edit MPV Option"_q,
					u"Enter any upstream mpv.conf option as key=value (e.g. deband-iterations=2 or sub-font=Segoe UI):"_q,
					QLineEdit::Normal, QString(), &ok).trimmed();
				if (ok && kv.contains('=')) {
					const int eq = kv.indexOf('=');
					const std::string k = kv.left(eq).trimmed().toUtf8().toStdString();
					const std::string v = kv.mid(eq + 1).trimmed().toUtf8().toStdString();
					if (!k.empty()) setMpv(k, v);
				}
			} else if (r.key.startsWith(u"mpv_del:"_q)) {
				rs.mpv_custom_options.erase(r.key.mid(8).toUtf8().toStdString());
			} else if (r.key.startsWith(u"mpv:"_q)) {
				const std::string k = r.key.mid(4).toUtf8().toStdString();
				const auto it = rs.mpv_custom_options.find(k);
				const std::string nextVal = (it != rs.mpv_custom_options.end() && it->second == "yes") ? "no" : "yes";
				setMpv(k, nextVal);
			} else if (r.key.startsWith(u"mpv_cycle:"_q)) {
				const std::string k = r.key.mid(10).toUtf8().toStdString();
				const std::string cur = rs.mpv_custom_options.count(k) ? rs.mpv_custom_options[k] : "";
				static const std::map<std::string, std::vector<std::string>> kCycles = {
					{ "hr-seek", { "default", "yes", "no", "always" } },
					{ "loop-file", { "no", "inf" } },
					{ "loop-playlist", { "no", "inf" } },
					{ "gpu-api", { "d3d11", "opengl", "vulkan", "auto" } },
					{ "video-sync", { "audio", "display-resample", "display-vdrop", "desync" } },
					{ "tscale", { "oversample", "linear", "catmull_rom", "mitchell", "bicubic" } },
					{ "scale", { "spline36", "ewa_lanczossharp", "bilinear", "lanczos", "bicubic" } },
					{ "cscale", { "spline36", "ewa_lanczossharp", "bilinear", "mitchell" } },
					{ "dscale", { "mitchell", "hermite", "catmull_rom", "bilinear" } },
					{ "dither-depth", { "auto", "8", "10", "no" } },
					{ "tone-mapping", { "bt.2446a", "hable", "mobius", "reinhard", "spline", "clip" } },
					{ "demuxer-max-bytes", { "67108864", "134217728", "268435456", "536870912" } },
					{ "demuxer-max-back-bytes", { "33554432", "67108864", "134217728" } },
					{ "demuxer-readahead-secs", { "10", "15", "30", "60" } },
					{ "network-timeout", { "15", "30", "60", "120" } },
					{ "ao", { "wasapi", "auto" } },
					{ "audio-channels", { "auto-safe", "stereo", "5.1", "7.1" } },
					{ "volume-max", { "100", "150", "200", "300" } },
					{ "gapless-audio", { "weak", "yes", "no" } },
					{ "sub-auto", { "fuzzy", "exact", "all", "no" } },
					{ "sub-ass-override", { "no", "yes", "force", "scale", "strip" } },
					{ "sub-font-size", { "36", "44", "55", "64", "72" } },
					{ "sub-border-size", { "0", "1", "2", "3", "4" } },
					{ "sub-shadow-offset", { "0", "1", "2", "3" } },
					{ "sub-pos", { "85", "90", "95", "100" } },
					{ "sub-codepage", { "auto", "utf-8", "cp1252", "shift_jis" } },
					{ "blend-subtitles", { "no", "yes", "video" } },
					{ "screenshot-format", { "png", "jpg", "webp" } },
					{ "osd-duration", { "1000", "1600", "2500", "4000" } },
					{ "osd-font-size", { "28", "34", "38", "46" } },
				};
				if (const auto cit = kCycles.find(k); cit != kCycles.end()) {
					setMpv(k, cycleVec(cur, cit->second));
				}
			}

			::tsb::RuntimeSettings savedRs; std::string saveErr; cfg.save_runtime(rs, savedRs, saveErr);
			_rs = rs;
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"INFO", "SETTINGS",
				"option_changed key=" + r.key.toStdString()
				+ " page=" + std::to_string(_activePage)
				+ " close_outside=" + std::to_string(int(rs.mpv_settings_close_on_outside_click))
				+ " remember_page=" + std::to_string(int(rs.mpv_settings_remember_last_page)));
			update();
			if (_onChanged) _onChanged();
			return;
		}
	}

private:
	struct PageDef { int id; QString label; bool isChild; };
	struct TreeHit { int id; QRect rect; };
	struct RowHit { QString key; QRect rect; QString payload; };
	SgMpvPlayer *_player = nullptr;
	std::function<void()> _onChanged;
	::tsb::RuntimeSettings _rs;
	QVector<PageDef> _pages;
	QVector<TreeHit> _treeHits;
	QVector<RowHit> _rows;
	int _activePage = 0;
	int _hoveredTreeId = -1;
	int _treeScrollY = 0;
	int _maxTreeScroll = 0;
	int _rightScrollY = 0;
	int _maxRightScroll = 0;
	QRect _cardRect;
	QRect _closeRect;
	QRect _treeRect;
	QRect _rightRect;
	QString _hoveredKey;
	bool _closeHovered = false;
	bool _outsideClickHint = false;
	base::Timer _outsideHintTimer;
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
		if (_player->currentUrl().isEmpty()) {
			if (_controlBar) {
				_controlBar->setStatusText(u"Idle"_q, u"Ready"_q);
			}
			return;
		}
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
		if (_player) {
			_player->togglePause();
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"INFO", "PLAYER_CLICK", "single_left_click -> togglePause");
		}
	});

	_thumbDebounceTimer.setCallback([=] {
		if (!_player || _pendingThumbSec < 0.0) return;
		const QString url = _player->currentUrl();
		if (url.isEmpty()) return;
		const double sec = _pendingThumbSec;
		const uint64_t gen = _thumbReqGen.fetch_add(1, std::memory_order_relaxed) + 1;
		crl::async([this, url, sec, gen] {
			QImage img = SgMpvPlayer::extractFrameImage(url, sec, 240, 135, &_thumbReqGen, gen);
			if (img.isNull()) return;
			crl::on_main(this, [this, img = std::move(img), sec, gen] {
				if (gen == _thumbReqGen.load(std::memory_order_relaxed) && _thumbPreview && _thumbPreview->isVisible()) {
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
	_focusGuard50Timer.cancel();
	_focusGuard180Timer.cancel();
	if (_settingsSheet) {
		_settingsSheet->hide();
		delete _settingsSheet;
		_settingsSheet = nullptr;
	}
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
	cb.onSettings = [this] { showSettingsDialog(-1); };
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
	_settingsSheet = new SgAngleSettingsSheet(nullptr, _player, [this] {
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
		Settings::NotifyInternalPlayerPlaylistCount(int(_cachedItems.size()));
	});
	QObject::connect(_player, &SgMpvPlayer::idleFlushed, this, [this](const QString &reason) {
		const QString idleMsg = (reason == u"playlist_last_item_deleted"_q || reason == u"playlist_cleared"_q)
			? u"Playlist empty  •  MPC-HC / MPV Engine Ready"_q
			: QString();
		if (_videoViewport) _videoViewport->clearFrameToIdle(idleMsg);
		if (_controlBar) _controlBar->resetToIdle();
		if (_thumbPreview) _thumbPreview->hide();
		setWindowTitle(u"Somethinggram Media Player"_q);
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"INFO", "PLAYER_UI",
			"idleFlushed applied to viewport & controlBar reason=" + reason.toStdString());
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

	// v5.7.13 (#186): _settingsSheet is an independent top-level window; never force-raise over player.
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
	// v5.7.12: Flicker-free Win32 foreground activation + same-PID 50ms/180ms post-popup guards.
	// Avoids redundant raise()/BringWindowToTop() when already foreground (eliminates ANGLE/DWM flicker)
	// while reclaiming focus after Telegram popup-menu teardown returns focus to MainWindow.
	const bool wasVisible = isVisible();
	if (isMinimized()) {
		showNormal();
	} else if (!wasVisible) {
		show();
	}
	auto activateWin32Once = [this](const char *phase, const char *why, bool onlyIfSamePid) {
#ifdef Q_OS_WIN
		HWND hwnd = reinterpret_cast<HWND>(winId());
		if (!hwnd) return;
		HWND beforeFg = ::GetForegroundWindow();
		DWORD fgPid = 0;
		DWORD fgTid = beforeFg ? ::GetWindowThreadProcessId(beforeFg, &fgPid) : 0;
		const DWORD myPid = ::GetCurrentProcessId();
		const bool samePid = (fgPid == myPid);
		if (beforeFg == hwnd) {
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"INFO", "FOCUS_HWND",
				std::string(phase) + " reason=" + (why ? why : "unknown") + " already_fg=1");
			return;
		}
		if (onlyIfSamePid && beforeFg != nullptr && !samePid) {
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"INFO", "FOCUS_HWND",
				std::string(phase) + " reason=" + (why ? why : "unknown") + " skipped_external_app=1");
			return;
		}
		const DWORD myTid = ::GetCurrentThreadId();
		bool attached = false;
		if (fgTid != 0 && fgTid != myTid) {
			attached = (::AttachThreadInput(fgTid, myTid, TRUE) != FALSE);
		}
		::AllowSetForegroundWindow(ASFW_ANY);
		::SetForegroundWindow(hwnd);
		::SetFocus(hwnd);
		if (attached) {
			::AttachThreadInput(fgTid, myTid, FALSE);
		}
		HWND afterFg = ::GetForegroundWindow();
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"INFO", "FOCUS_HWND",
			std::string(phase) + " reason=" + (why ? why : "unknown")
			+ " same_pid=" + std::string(samePid ? "1" : "0")
			+ " ok=" + std::string(afterFg == hwnd ? "1" : "0"));
#else
		raise();
		activateWindow();
		(void)phase;
		(void)why;
		(void)onlyIfSamePid;
#endif
	};
	// v5.7.13 (#184): Eliminate 3-shot 0ms/50ms/180ms focus ping-pong flicker.
	// Popup-menu launches wait ONE single 45ms beat for Ui::PopupMenu teardown; direct clicks activate ONCE.
	_focusGuard50Timer.cancel();
	_focusGuard180Timer.cancel();
	_pendingFocusReason = reason ? QByteArray(reason) : QByteArray("unknown");
	const bool fromPopup = (_pendingFocusReason == "open_single"
		|| _pendingFocusReason == "open_playlist_url"
		|| _pendingFocusReason == "open_playlist_entries");
	if (fromPopup) {
		_focusGuard50Timer.setCallback([this, activateWin32Once] {
			if (isVisible() && !isMinimized()) {
				activateWin32Once("single_post_popup_45ms", _pendingFocusReason.constData(), true);
			}
		});
		_focusGuard50Timer.callOnce(45);
	} else {
		activateWin32Once("single_immediate", _pendingFocusReason.constData(), false);
	}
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

void SgMediaPlayerWindow::appendPlaylistEntries(const QVector<MpvPlaylistItem> &entries, bool showDrawer, bool autoPlayIfEmpty) {
	const bool wasOpen = isVisible();
	if (wasOpen && showDrawer && !_playlistVisible && !_isCustomFullscreen) {
		_playlistVisible = true;
		layoutChildren();
	}
	if (_player) {
		_player->appendPlaylistEntries(entries, autoPlayIfEmpty);
	}
	// v5.7.13 (#184): NEVER steal foreground focus when adding items to an already-open playlist!
	// Eliminates back-and-forth focus flicker between Telegram MainWindow and Player.
	if (!wasOpen && autoPlayIfEmpty) {
		bringToForegroundClean("append_playlist_autoplay");
	}
}

void SgMediaPlayerWindow::openOrFocusPlayer() {
	if (!_playlistVisible && !_cachedItems.isEmpty() && !_isCustomFullscreen) {
		_playlistVisible = true;
		layoutChildren();
	}
	bringToForegroundClean("floating_launcher");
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

void SgMediaPlayerWindow::showSettingsDialog(int initialPage) {
	if (!_settingsSheet) return;
	_settingsSheet->reloadFromConfig();
	const auto rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	int targetPage = 0;
	if (initialPage >= 0) {
		targetPage = std::clamp(initialPage, 0, 19);
		_settingsSheet->persistLastPage(targetPage);
	} else if (rs.mpv_settings_remember_last_page) {
		targetPage = std::clamp(rs.mpv_settings_last_page, 0, 19);
	}
	_settingsSheet->setInitialPage(targetPage);
	if (!_settingsSheet->isVisible()) {
		const QRect pGeo = geometry();
		const int sx = pGeo.center().x() - _settingsSheet->width() / 2;
		const int sy = pGeo.center().y() - _settingsSheet->height() / 2;
		_settingsSheet->move(std::max(24, sx), std::max(24, sy));
	}
	_settingsSheet->show();
	_settingsSheet->raise();
	_settingsSheet->activateWindow();
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "SETTINGS",
		"opened targetPage=" + std::to_string(targetPage)
		+ " (" + _settingsSheet->activePageName().toStdString() + ")"
		+ " requested=" + std::to_string(initialPage)
		+ " remember_last_page=" + std::to_string(int(rs.mpv_settings_remember_last_page))
		+ " close_on_outside_click=" + std::to_string(int(rs.mpv_settings_close_on_outside_click)));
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
	const QString curUrl = _player->currentUrl();
	if (QImage cached = SgMpvPlayer::lookupCachedThumbnail(curUrl, sec); !cached.isNull()) {
		_thumbDebounceTimer.cancel();
		_thumbPreview->setTimeAndImage(sec, cached);
		if (!_thumbPreview->isVisible()) {
			_thumbPreview->show();
			_thumbPreview->raise();
		}
		return;
	}
	_thumbPreview->setLoadingTime(sec);
	if (!_thumbPreview->isVisible()) {
		_thumbPreview->show();
		_thumbPreview->raise();
	}
	_pendingThumbSec = sec;
	_pendingThumbGlobalPos = globalPos;
	_thumbDebounceTimer.callOnce(20);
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

void SgMediaPlayerWindow::handleVideoDoubleClickAt(const QPoint &localPos, int viewportWidth) {
	_singleClickTimer.cancel();
	if (_player && viewportWidth > 0) {
		const double ratio = double(localPos.x()) / double(viewportWidth);
		if (ratio < 0.20) {
			handleVideoSeekClick(-10.0);
			return;
		} else if (ratio > 0.80) {
			handleVideoSeekClick(10.0);
			return;
		}
	}
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "PLAYER_CLICK", "double_left_click -> toggleFullscreen");
	toggleFullscreenMode();
}

void SgMediaPlayerWindow::handleVideoSeekClick(double deltaSec) {
	_singleClickTimer.cancel();
	if (!_player) return;
	_player->seekRelative(deltaSec);
	_player->showOsdMessage(deltaSec >= 0.0 ? QString("+%1s").arg(int(deltaSec)) : QString("%1s").arg(int(deltaSec)), 900);
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "PLAYER_CLICK", "seek_click delta=" + std::to_string(int(deltaSec)) + "s");
}

void SgMediaPlayerWindow::handleVideoMiddleClick() {
	if (_player) {
		_player->togglePause();
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"INFO", "PLAYER_CLICK", "middle_click -> togglePause");
	}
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
	_activePopupMenu = base::make_unique_q<Ui::PopupMenu>(this, st::defaultPopupMenu);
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
		menu->addAction(u"Player Settings (O)"_q, [this] { showSettingsDialog(-1); });
	} else if (menuKey == u"Play"_q || menuKey == u"Context"_q) {
		menu->addAction((_player && !_player->isPaused()) ? u"Pause (Space)"_q : u"Play (Space)"_q, [this] { if (_player) _player->togglePause(); });
		menu->addAction(u"Stop"_q, [this] { if (_player) _player->stop(); });
		menu->addAction(u"Previous Track"_q, [this] { if (_player) _player->playlistPrev(); });
		menu->addAction(u"Next Track"_q, [this] { if (_player) _player->playlistNext(); });
		menu->addSeparator();
		menu->addAction(u"Toggle Fullscreen (F)"_q, [this] { toggleFullscreenMode(); });
		menu->addAction(u"Toggle Playlist"_q, [this] { setPlaylistDrawerVisible(!_playlistVisible); });
		menu->addAction(u"Screenshot (S)"_q, [this] { if (_player) _player->takeScreenshot(); });
		menu->addAction(u"Settings (O)"_q, [this] { showSettingsDialog(-1); });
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
		menu->addAction(u"Audio Delay +100ms"_q, [this] { if (_player) _player->setAudioDelay(_player->audioDelay() + 0.1); });
		menu->addAction(u"Audio Delay -100ms"_q, [this] { if (_player) _player->setAudioDelay(_player->audioDelay() - 0.1); });
		menu->addAction(u"Reset Audio Delay"_q, [this] { if (_player) _player->setAudioDelay(0.0); });
		menu->addAction(u"Audio Renderer Options..."_q, [this] { showSettingsDialog(12); });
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
		menu->addAction(u"Load External Subtitle..."_q, [this] {
			const auto f = QFileDialog::getOpenFileName(this, u"Load Subtitle"_q, QString(), u"Subtitles (*.srt *.ass *.ssa *.vtt *.sub);;All Files (*)"_q);
			if (!f.isEmpty() && _player) _player->loadExternalSubtitle(f);
		});
		menu->addAction(u"Subtitle Delay +100ms"_q, [this] { if (_player) _player->setSubDelay(_player->subDelay() + 0.1); });
		menu->addAction(u"Subtitle Delay -100ms"_q, [this] { if (_player) _player->setSubDelay(_player->subDelay() - 0.1); });
		menu->addAction(u"Subtitle Options..."_q, [this] { showSettingsDialog(13); });
	} else if (menuKey == u"Video"_q) {
		for (const QString &ar : { u"auto"_q, u"16:9"_q, u"4:3"_q, u"2.35:1"_q, u"16:10"_q }) {
			menu->addAction(u"Aspect: "_q + ar, [this, ar] { if (_player) _player->setAspectRatio(ar); });
		}
		menu->addSeparator();
		menu->addAction(u"Rotate 90°"_q, [this] { if (_player) _player->setVideoRotate((_player->videoRotate() + 90) % 360); });
		menu->addAction(u"Toggle Deinterlace"_q, [this] { if (_player) _player->setDeinterlace(!_player->isDeinterlace()); });
		menu->addAction(u"Zoom In (+10%)"_q, [this] { if (_player) _player->setVideoZoom(_player->videoZoom() + 0.14); });
		menu->addAction(u"Zoom Out (-10%)"_q, [this] { if (_player) _player->setVideoZoom(_player->videoZoom() - 0.14); });
		menu->addAction(u"Reset Zoom"_q, [this] { if (_player) _player->setVideoZoom(0.0); });
		menu->addSeparator();
		menu->addAction(u"Shaders & Scaling Options..."_q, [this] { showSettingsDialog(9); });
		menu->addAction(u"HDR & Color Controls..."_q, [this] { showSettingsDialog(10); });
		menu->addAction(u"Output / VO / HWDec Options..."_q, [this] { showSettingsDialog(7); });
	} else if (menuKey == u"Playlist"_q) {
		menu->addAction(u"Add Files..."_q, [this] { addFilesDialog(); });
		menu->addAction(u"Remove Selected (Del)"_q, [this] { removeSelectedPlaylistItems(); });
		menu->addAction(u"Clear Playlist"_q, [this] { if (_player) _player->playlistClear(); });
	} else if (menuKey == u"Speed"_q) {
		for (double spd : { 0.5, 0.75, 1.0, 1.25, 1.5, 2.0 }) {
			menu->addAction(QString("%1x").arg(spd, 0, 'f', 2), [this, spd] { if (_player) _player->setSpeed(spd); });
		}
	} else if (menuKey == u"Help"_q) {
		menu->addAction(u"Media Info / Properties"_q, [this] { showMediaInfoToast(); });
		menu->addAction(u"Keyboard Shortcuts"_q, [this] { showSettingsDialog(2); });
		menu->addAction(u"MPV Advanced Options (mpv.conf)"_q, [this] { showSettingsDialog(19); });
		menu->addSeparator();
		menu->addAction(u"Player Options... (O)"_q, [this] { showSettingsDialog(-1); });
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
	_activePopupMenu = base::make_unique_q<Ui::PopupMenu>(this, st::defaultPopupMenu);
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
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "PLAYLIST",
		"removeSelectedPlaylistItems count=" + std::to_string(rows.size())
		+ " firstRow=" + std::to_string(rows.first())
		+ " totalBefore=" + std::to_string(_cachedItems.size()));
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
		if (_settingsSheet && _settingsSheet->isVisible()) {
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"INFO", "SETTINGS",
				"closed trigger=esc_key page=" + std::to_string(_settingsSheet->activePage()));
			_settingsSheet->hide();
		} else if (_isCustomFullscreen) {
			exitFullscreenMode();
		}
		break;
	case Qt::Key_Left: _player->seekRelative(event->modifiers().testFlag(Qt::ShiftModifier) ? -30.0 : -5.0); break;
	case Qt::Key_Right: _player->seekRelative(event->modifiers().testFlag(Qt::ShiftModifier) ? 30.0 : 5.0); break;
	case Qt::Key_Up: _player->setVolume(std::clamp(_player->volume() + 5, 0, 200)); break;
	case Qt::Key_Down: _player->setVolume(std::clamp(_player->volume() - 5, 0, 200)); break;
	case Qt::Key_M: _player->setMute(!_player->isMuted()); break;
	case Qt::Key_O: showSettingsDialog(-1); break;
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

namespace {
rpl::variable<int> &GlobalPlaylistCountVar() {
	static rpl::variable<int> s_count(0);
	return s_count;
}
} // namespace

void NotifyInternalPlayerPlaylistCount(int count) {
	GlobalPlaylistCountVar() = std::max(0, count);
}

void AppendPlaylistEntriesInInternalPlayer(const QVector<MpvPlaylistItem> &entries) {
	SgMediaPlayerWindow::instance()->appendPlaylistEntries(entries, true, false);
}

void OpenOrFocusInternalPlayer() {
	SgMediaPlayerWindow::instance()->openOrFocusPlayer();
}

bool HasInternalPlayerPlaylist() {
	return SgMediaPlayerWindow::instance()->hasPlaylistItems();
}

bool IsInternalPlayerVisible() {
	return SgMediaPlayerWindow::instance()->isVisible();
}

int InternalPlayerPlaylistCount() {
	return GlobalPlaylistCountVar().current();
}

rpl::producer<int> InternalPlayerPlaylistCountValue() {
	return GlobalPlaylistCountVar().value();
}

} // namespace Settings
