#include "settings/sections/sg_media_player_window.h"

#include "core/file_utilities.h"
#include "styles/palette.h"
#include "styles/style_layers.h"
#include "telestream/tsb_runtime.hpp"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QAction>
#include <QtGui/QCloseEvent>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QKeyEvent>
#include <QtGui/QPalette>
#include <QtWidgets/QApplication>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMenu>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSlider>
#include <QtWidgets/QStyleFactory>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>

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

QString ColorHex(const QColor &c) {
	return c.name(QColor::HexRgb);
}

QString ColorRgba(const QColor &c, int alpha) {
	return QString("rgba(%1, %2, %3, %4)")
		.arg(c.red()).arg(c.green()).arg(c.blue()).arg(alpha);
}

QPushButton *MakeToolBtn(QWidget *parent, const QString &text, const QString &tooltip, int minW = 32) {
	auto *btn = new QPushButton(text, parent);
	btn->setToolTip(tooltip);
	btn->setCursor(Qt::PointingHandCursor);
	btn->setFocusPolicy(Qt::NoFocus);
	btn->setMinimumWidth(minW);
	btn->setFixedHeight(28);
	return btn;
}

} // namespace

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
, _autoHideTimer(new QTimer(this)) {
	setWindowTitle(u"Somethinggram Media Player (libmpv)"_q);
	setAttribute(Qt::WA_DeleteOnClose, false);
	setMouseTracking(true);
	resize(1180, 680);
	setMinimumSize(640, 380);

	_autoHideTimer->setTimerType(Qt::CoarseTimer);
	_autoHideTimer->setSingleShot(true);
	_autoHideTimer->setInterval(3000);
	connect(_autoHideTimer, &QTimer::timeout, this, [this] {
		if (isFullScreen() && !_playlistDrawer->isVisible()) {
			_topBar->hide();
			_bottomBar->hide();
		}
	});

	buildUi();
	connectPlayerSignals();
	applySomethinggramTheme();
}

SgMediaPlayerWindow::~SgMediaPlayerWindow() {
	if (gPlayerInstance == this) {
		gPlayerInstance = nullptr;
	}
}

void SgMediaPlayerWindow::buildUi() {
	auto *root = new QHBoxLayout(this);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(0);

	// Left main column: top bar + native video surface + fallback banner + transport bar
	auto *mainCol = new QWidget(this);
	auto *mainLayout = new QVBoxLayout(mainCol);
	mainLayout->setContentsMargins(0, 0, 0, 0);
	mainLayout->setSpacing(0);

	// Top bar
	_topBar = new QWidget(mainCol);
	_topBar->setFixedHeight(42);
	auto *topLayout = new QHBoxLayout(_topBar);
	topLayout->setContentsMargins(12, 4, 10, 4);
	topLayout->setSpacing(8);

	_titleLabel = new QLabel(u"Somethinggram Media Player"_q, _topBar);
	_titleLabel->setObjectName(u"sgMpvTitle"_q);
	_badgeLabel = new QLabel(u"libmpv"_q, _topBar);
	_badgeLabel->setObjectName(u"sgMpvBadge"_q);
	_pinBtn = MakeToolBtn(_topBar, u"Pin"_q, u"Always on Top"_q, 42);
	_externalBtn = MakeToolBtn(_topBar, u"External"_q, u"Open Current Media in External Player"_q, 68);
	_playlistToggleBtn = MakeToolBtn(_topBar, u"Playlist (0)"_q, u"Toggle Playlist Drawer (P)"_q, 90);

	topLayout->addWidget(_titleLabel, 1);
	topLayout->addWidget(_badgeLabel);
	topLayout->addWidget(_pinBtn);
	topLayout->addWidget(_externalBtn);
	topLayout->addWidget(_playlistToggleBtn);
	mainLayout->addWidget(_topBar);

	// Native Win32 video surface for direct libmpv wid (D3D11) embedding
	_videoSurface = new QWidget(mainCol);
	_videoSurface->setObjectName(u"sgMpvVideoSurface"_q);
	_videoSurface->setAttribute(Qt::WA_NativeWindow, true);
	_videoSurface->setAttribute(Qt::WA_DontCreateNativeAncestors, true);
	_videoSurface->setAttribute(Qt::WA_NoSystemBackground, true);
	_videoSurface->setAttribute(Qt::WA_OpaquePaintEvent, true);
	_videoSurface->setAttribute(Qt::WA_UpdatesDisabled, true);
	_videoSurface->setMouseTracking(true);
	mainLayout->addWidget(_videoSurface, 1);

	// Graceful fallback banner when libmpv-2.dll is unavailable
	_fallbackBanner = new QWidget(mainCol);
	_fallbackBanner->setObjectName(u"sgMpvFallback"_q);
	auto *fbLayout = new QHBoxLayout(_fallbackBanner);
	fbLayout->setContentsMargins(12, 8, 12, 8);
	_fallbackLabel = new QLabel(
		u"libmpv-2.dll not found next to Somethinggram.exe — playlist & controls are ready; click External to launch VLC/mpv."_q,
		_fallbackBanner);
	_fallbackLabel->setWordWrap(true);
	auto *fbExtBtn = MakeToolBtn(_fallbackBanner, u"Open in External Player"_q, u"Open in external player"_q, 150);
	fbLayout->addWidget(_fallbackLabel, 1);
	fbLayout->addWidget(fbExtBtn);
	_fallbackBanner->hide();
	mainLayout->addWidget(_fallbackBanner);

	// Bottom transport bar
	_bottomBar = new QWidget(mainCol);
	_bottomBar->setObjectName(u"sgMpvBottomBar"_q);
	auto *bottomLayout = new QVBoxLayout(_bottomBar);
	bottomLayout->setContentsMargins(12, 6, 12, 8);
	bottomLayout->setSpacing(6);

	// Seek row
	auto *seekRow = new QHBoxLayout();
	seekRow->setSpacing(8);
	_seekSlider = new QSlider(Qt::Horizontal, _bottomBar);
	_seekSlider->setRange(0, 1000);
	_seekSlider->setCursor(Qt::PointingHandCursor);
	_seekSlider->setFocusPolicy(Qt::NoFocus);
	_timeLabel = new QLabel(u"00:00 / 00:00"_q, _bottomBar);
	_timeLabel->setObjectName(u"sgMpvTime"_q);
	_timeLabel->setMinimumWidth(92);
	_timeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	seekRow->addWidget(_seekSlider, 1);
	seekRow->addWidget(_timeLabel);
	bottomLayout->addLayout(seekRow);

	// Controls row
	auto *ctrlRow = new QHBoxLayout();
	ctrlRow->setSpacing(5);
	_prevBtn = MakeToolBtn(_bottomBar, u"|<<"_q, u"Previous Item (PgUp)"_q, 38);
	_frameBackBtn = MakeToolBtn(_bottomBar, u"<|"_q, u"Previous Frame (Shift+Left)"_q, 32);
	_playPauseBtn = MakeToolBtn(_bottomBar, u"Play"_q, u"Play / Pause (Space)"_q, 54);
	_frameFwdBtn = MakeToolBtn(_bottomBar, u"|>"_q, u"Next Frame (Shift+Right)"_q, 32);
	_nextBtn = MakeToolBtn(_bottomBar, u">>|"_q, u"Next Item (PgDn)"_q, 38);
	_muteBtn = MakeToolBtn(_bottomBar, u"Vol"_q, u"Mute / Unmute (M)"_q, 38);
	_volumeSlider = new QSlider(Qt::Horizontal, _bottomBar);
	_volumeSlider->setRange(0, 200);
	_volumeSlider->setValue(100);
	_volumeSlider->setFixedWidth(92);
	_volumeSlider->setFocusPolicy(Qt::NoFocus);
	_speedBtn = MakeToolBtn(_bottomBar, u"1.00x"_q, u"Playback Speed ([ / ])"_q, 52);
	_audioBtn = MakeToolBtn(_bottomBar, u"Audio"_q, u"Audio Track (A)"_q, 50);
	_subBtn = MakeToolBtn(_bottomBar, u"Subs"_q, u"Subtitle Track / Load External (S)"_q, 48);
	_abLoopBtn = MakeToolBtn(_bottomBar, u"A-B"_q, u"Set / Clear A-B Loop (L)"_q, 42);
	_shaderBtn = MakeToolBtn(_bottomBar, u"FX"_q, u"Video Shader / Deband Preset"_q, 38);
	_fullscreenBtn = MakeToolBtn(_bottomBar, u"Full"_q, u"Toggle Fullscreen (F)"_q, 46);

	ctrlRow->addWidget(_prevBtn);
	ctrlRow->addWidget(_frameBackBtn);
	ctrlRow->addWidget(_playPauseBtn);
	ctrlRow->addWidget(_frameFwdBtn);
	ctrlRow->addWidget(_nextBtn);
	ctrlRow->addSpacing(8);
	ctrlRow->addWidget(_muteBtn);
	ctrlRow->addWidget(_volumeSlider);
	ctrlRow->addStretch(1);
	ctrlRow->addWidget(_speedBtn);
	ctrlRow->addWidget(_audioBtn);
	ctrlRow->addWidget(_subBtn);
	ctrlRow->addWidget(_abLoopBtn);
	ctrlRow->addWidget(_shaderBtn);
	ctrlRow->addWidget(_fullscreenBtn);
	bottomLayout->addLayout(ctrlRow);

	mainLayout->addWidget(_bottomBar);
	root->addWidget(mainCol, 1);

	// Collapsible right-side MPC-HC / mpv-style Playlist Drawer
	_playlistDrawer = new QWidget(this);
	_playlistDrawer->setObjectName(u"sgMpvPlaylistDrawer"_q);
	_playlistDrawer->setFixedWidth(300);
	auto *plLayout = new QVBoxLayout(_playlistDrawer);
	plLayout->setContentsMargins(10, 10, 10, 10);
	plLayout->setSpacing(6);

	_playlistHeaderLabel = new QLabel(u"Playlist Queue (0)"_q, _playlistDrawer);
	_playlistHeaderLabel->setObjectName(u"sgMpvPlaylistHeader"_q);
	plLayout->addWidget(_playlistHeaderLabel);

	_playlistSearch = new QLineEdit(_playlistDrawer);
	_playlistSearch->setPlaceholderText(u"Filter playlist..."_q);
	_playlistSearch->setClearButtonEnabled(true);
	plLayout->addWidget(_playlistSearch);

	_playlistWidget = new QListWidget(_playlistDrawer);
	_playlistWidget->setUniformItemSizes(true);
	_playlistWidget->setAlternatingRowColors(false);
	_playlistWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	_playlistWidget->setTextElideMode(Qt::ElideRight);
	plLayout->addWidget(_playlistWidget, 1);

	auto *plRow1 = new QHBoxLayout();
	plRow1->setSpacing(4);
	_shuffleBtn = MakeToolBtn(_playlistDrawer, u"Shuffle"_q, u"Toggle Shuffle"_q, 62);
	_repeatBtn = MakeToolBtn(_playlistDrawer, u"Repeat: Off"_q, u"Cycle Repeat Mode"_q, 86);
	_addFileBtn = MakeToolBtn(_playlistDrawer, u"+ Add"_q, u"Add Local Media File to Queue"_q, 56);
	plRow1->addWidget(_shuffleBtn);
	plRow1->addWidget(_repeatBtn);
	plRow1->addWidget(_addFileBtn);
	plLayout->addLayout(plRow1);

	auto *plRow2 = new QHBoxLayout();
	plRow2->setSpacing(4);
	_moveUpBtn = MakeToolBtn(_playlistDrawer, u"Up"_q, u"Move Selected Item Up"_q, 48);
	_moveDownBtn = MakeToolBtn(_playlistDrawer, u"Down"_q, u"Move Selected Item Down"_q, 52);
	_removeItemBtn = MakeToolBtn(_playlistDrawer, u"Remove"_q, u"Remove Selected Item"_q, 64);
	plRow2->addWidget(_moveUpBtn);
	plRow2->addWidget(_moveDownBtn);
	plRow2->addWidget(_removeItemBtn);
	plRow2->addStretch(1);
	plLayout->addLayout(plRow2);

	root->addWidget(_playlistDrawer);

	// Wire UI controls
	connect(fbExtBtn, &QPushButton::clicked, this, [this] { openExternalCurrent(); });
	connect(_pinBtn, &QPushButton::clicked, this, [this] { toggleAlwaysOnTop(); });
	connect(_externalBtn, &QPushButton::clicked, this, [this] { openExternalCurrent(); });
	connect(_playlistToggleBtn, &QPushButton::clicked, this, [this] {
		setPlaylistDrawerVisible(!_playlistDrawer->isVisible());
	});

	connect(_playPauseBtn, &QPushButton::clicked, this, [this] { _player->togglePause(); });
	connect(_prevBtn, &QPushButton::clicked, this, [this] { _player->playlistPrev(); });
	connect(_nextBtn, &QPushButton::clicked, this, [this] { _player->playlistNext(); });
	connect(_frameBackBtn, &QPushButton::clicked, this, [this] { _player->frameBackStep(); });
	connect(_frameFwdBtn, &QPushButton::clicked, this, [this] { _player->frameStep(); });
	connect(_muteBtn, &QPushButton::clicked, this, [this] { _player->setMute(!_player->isMuted()); });
	connect(_volumeSlider, &QSlider::valueChanged, this, [this](int val) { _player->setVolume(val); });

	connect(_seekSlider, &QSlider::sliderPressed, this, [this] { _seeking = true; });
	connect(_seekSlider, &QSlider::sliderReleased, this, [this] {
		_seeking = false;
		const double dur = _player->duration();
		if (dur > 0.0) {
			_player->seekAbsolute((_seekSlider->value() / 1000.0) * dur);
		}
	});
	connect(_seekSlider, &QSlider::sliderMoved, this, [this](int value) {
		const double dur = _player->duration();
		if (dur > 0.0) {
			const double target = (value / 1000.0) * dur;
			_timeLabel->setText(FormatTimeSec(target) + u" / "_q + FormatTimeSec(dur));
		}
	});

	connect(_speedBtn, &QPushButton::clicked, this, [this] { showSpeedMenu(); });
	connect(_audioBtn, &QPushButton::clicked, this, [this] { showAudioMenu(); });
	connect(_subBtn, &QPushButton::clicked, this, [this] { showSubtitleMenu(); });
	connect(_abLoopBtn, &QPushButton::clicked, this, [this] { _player->toggleABLoop(); });
	connect(_shaderBtn, &QPushButton::clicked, this, [this] { showShaderMenu(); });
	connect(_fullscreenBtn, &QPushButton::clicked, this, [this] { toggleFullscreenMode(); });

	connect(_playlistSearch, &QLineEdit::textChanged, this, [this] { rebuildPlaylistView(); });
	connect(_playlistWidget, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
		if (!item) return;
		const int idx = item->data(Qt::UserRole).toInt();
		_player->playlistPlayIndex(idx);
	});
	connect(_shuffleBtn, &QPushButton::clicked, this, [this] {
		const bool next = !_player->isShuffle();
		_player->setShuffle(next);
		_shuffleBtn->setText(next ? u"Shuffle*"_q : u"Shuffle"_q);
	});
	connect(_repeatBtn, &QPushButton::clicked, this, [this] { cycleRepeatMode(); });
	connect(_addFileBtn, &QPushButton::clicked, this, [this] {
		const auto files = QFileDialog::getOpenFileNames(
			this,
			u"Add Media Files to Somethinggram Playlist"_q,
			QString(),
			u"Media Files (*.mkv *.mp4 *.avi *.webm *.mov *.flac *.mp3 *.m4a *.opus *.m3u *.m3u8);;All Files (*.*)"_q);
		for (const auto &f : files) {
			_player->playlistAdd(QUrl::fromLocalFile(f).toString(), QFileInfo(f).fileName(), false);
		}
	});
	connect(_moveUpBtn, &QPushButton::clicked, this, [this] {
		if (const auto *item = _playlistWidget->currentItem()) {
			const int idx = item->data(Qt::UserRole).toInt();
			if (idx > 0) _player->playlistMove(idx, idx - 1);
		}
	});
	connect(_moveDownBtn, &QPushButton::clicked, this, [this] {
		if (const auto *item = _playlistWidget->currentItem()) {
			const int idx = item->data(Qt::UserRole).toInt();
			if (idx + 1 < _cachedItems.size()) _player->playlistMove(idx, idx + 1);
		}
	});
	connect(_removeItemBtn, &QPushButton::clicked, this, [this] {
		if (const auto *item = _playlistWidget->currentItem()) {
			_player->playlistRemove(item->data(Qt::UserRole).toInt());
		}
	});
}

void SgMediaPlayerWindow::connectPlayerSignals() {
	connect(_player, &SgMpvPlayer::positionChanged, this, [this](double) {
		updateTimeLabel();
	});
	connect(_player, &SgMpvPlayer::durationChanged, this, [this](double) {
		updateTimeLabel();
	});
	connect(_player, &SgMpvPlayer::pauseChanged, this, [this](bool paused) {
		_playPauseBtn->setText(paused ? u"Play"_q : u"Pause"_q);
	});
	connect(_player, &SgMpvPlayer::muteChanged, this, [this](bool muted) {
		_muteBtn->setText(muted ? u"Mute"_q : u"Vol"_q);
	});
	connect(_player, &SgMpvPlayer::volumeChanged, this, [this](int vol) {
		if (!_volumeSlider->isSliderDown()) {
			_volumeSlider->blockSignals(true);
			_volumeSlider->setValue(vol);
			_volumeSlider->blockSignals(false);
		}
	});
	connect(_player, &SgMpvPlayer::speedChanged, this, [this](double spd) {
		_speedBtn->setText(QString("%1x").arg(spd, 0, 'f', 2));
	});
	connect(_player, &SgMpvPlayer::mediaTitleChanged, this, [this](const QString &title) {
		QString clean = title;
		const int qIdx = clean.indexOf(u"?token="_q);
		if (qIdx >= 0) {
			clean = clean.left(qIdx);
		}
		const auto disp = clean.isEmpty() ? u"Somethinggram Media Player"_q : clean;
		_titleLabel->setText(disp);
		setWindowTitle(disp + u" — Somethinggram Player"_q);
	});
	connect(_player, &SgMpvPlayer::videoInfoChanged, this, [this](const QString &badge) {
		_badgeLabel->setText(badge.isEmpty() ? u"libmpv"_q : badge);
	});
	connect(_player, &SgMpvPlayer::playlistChanged, this, [this](const QVector<MpvPlaylistItem> &items, int curIdx) {
		_cachedItems = items;
		_cachedCurrentIndex = curIdx;
		rebuildPlaylistView();
	});
	connect(_player, &SgMpvPlayer::abLoopChanged, this, [this](double, double) {
		updateAbLoopButton();
	});
	connect(_player, &SgMpvPlayer::errorOccurred, this, [this](const QString &msg) {
		_fallbackLabel->setText(msg);
		_fallbackBanner->show();
	});
}

void SgMediaPlayerWindow::applySomethinggramTheme() {
	if (auto *fusion = QStyleFactory::create(u"Fusion"_q)) {
		setStyle(fusion);
	}
	setAttribute(Qt::WA_StyledBackground, true);
	if (_topBar) _topBar->setAttribute(Qt::WA_StyledBackground, true);
	if (_bottomBar) _bottomBar->setAttribute(Qt::WA_StyledBackground, true);
	if (_playlistDrawer) _playlistDrawer->setAttribute(Qt::WA_StyledBackground, true);
	const auto bg = st::windowBg->c;
	const auto fg = st::windowFg->c;
	const auto bgOver = st::windowBgOver->c;
	const auto accent = st::windowActiveTextFg->c;
	const auto subFg = st::windowSubTextFg->c;
	const auto border = st::windowSubTextFg->c;

	QPalette pal = palette();
	pal.setColor(QPalette::Window, bg);
	pal.setColor(QPalette::WindowText, fg);
	pal.setColor(QPalette::Base, bgOver);
	pal.setColor(QPalette::Text, fg);
	pal.setColor(QPalette::Button, bgOver);
	pal.setColor(QPalette::ButtonText, fg);
	pal.setColor(QPalette::Highlight, accent);
	pal.setColor(QPalette::HighlightedText, QColor(255, 255, 255));
	setPalette(pal);

	setStyleSheet(QString(
		"QWidget { background-color: %1; color: %2; font-family: 'Segoe UI', sans-serif; font-size: 12px; }"
		"QWidget#sgMpvVideoSurface { background-color: #000000; }"
		"QWidget#sgMpvBottomBar { background-color: %1; border-top: 1px solid %6; }"
		"QWidget#sgMpvPlaylistDrawer { background-color: %1; border-left: 1px solid %6; }"
		"QWidget#sgMpvFallback { background-color: %3; border-top: 1px solid %6; }"
		"QLabel { background-color: transparent; }"
		"QLabel#sgMpvTitle { font-size: 13px; font-weight: 600; color: %2; }"
		"QLabel#sgMpvBadge { font-size: 11px; font-weight: 600; color: %4; background-color: %3; border: 1px solid %6; padding: 2px 9px; border-radius: 10px; }"
		"QLabel#sgMpvPlaylistHeader { font-size: 13px; font-weight: 600; color: %2; }"
		"QLabel#sgMpvTime { font-size: 11px; font-weight: 600; color: %5; }"
		"QPushButton { background-color: %3; color: %2; border: 1px solid %6; border-radius: 6px; padding: 3px 10px; font-weight: 600; }"
		"QPushButton:hover { background-color: %7; border-color: %4; color: %4; }"
		"QPushButton:pressed { background-color: %4; color: #ffffff; border-color: %4; }"
		"QMenu { background-color: %1; color: %2; border: 1px solid %6; padding: 4px; }"
		"QMenu::item { padding: 6px 20px 6px 12px; border-radius: 4px; }"
		"QMenu::item:selected { background-color: %7; color: %4; }"
		"QMenu::separator { height: 1px; background: %6; margin: 4px 8px; }"
		"QLineEdit { background-color: %3; color: %2; border: 1px solid %6; border-radius: 6px; padding: 4px 8px; }"
		"QLineEdit:focus { border-color: %4; }"
		"QListWidget { background-color: %1; border: 1px solid %6; border-radius: 6px; outline: 0; }"
		"QListWidget::item { padding: 6px 8px; border-radius: 4px; }"
		"QListWidget::item:hover { background-color: %3; }"
		"QListWidget::item:selected { background-color: %7; color: %4; }"
		"QSlider { background: transparent; }"
		"QSlider::groove:horizontal { height: 5px; background: %3; border-radius: 2px; }"
		"QSlider::sub-page:horizontal { background: %4; border-radius: 2px; }"
		"QSlider::handle:horizontal { width: 13px; height: 13px; margin: -4px 0; border-radius: 6px; background: %4; }"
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
}

bool SgMediaPlayerWindow::isPlaylistDrawerVisible() const {
	return _playlistDrawer->isVisible();
}

void SgMediaPlayerWindow::rebuildPlaylistView() {
	const auto filter = _playlistSearch->text().trimmed();
	_playlistWidget->clear();
	int displayed = 0;
	for (int i = 0; i < _cachedItems.size(); ++i) {
		const auto &it = _cachedItems[i];
		if (!filter.isEmpty() && !it.title.contains(filter, Qt::CaseInsensitive) && !it.url.contains(filter, Qt::CaseInsensitive)) {
			continue;
		}
		const bool isCur = (i == _cachedCurrentIndex || it.current);
		const auto prefix = isCur ? u"▶ "_q : QString("%1. ").arg(i + 1);
		auto *row = new QListWidgetItem(prefix + it.title, _playlistWidget);
		row->setData(Qt::UserRole, i);
		row->setToolTip(it.title);
		if (isCur) {
			QFont f = row->font();
			f.setBold(true);
			row->setFont(f);
			row->setSelected(true);
		}
		++displayed;
	}
	const auto header = _playlistLabel.isEmpty()
		? QString("Playlist Queue (%1)").arg(_cachedItems.size())
		: QString("%1 (%2)").arg(_playlistLabel).arg(_cachedItems.size());
	_playlistHeaderLabel->setText(header);
	_playlistToggleBtn->setText(QString("Playlist (%1)").arg(_cachedItems.size()));
	Q_UNUSED(displayed);
}

void SgMediaPlayerWindow::updateTimeLabel() {
	const double pos = _player->position();
	const double dur = _player->duration();
	if (!_seeking && dur > 0.0) {
		_seekSlider->blockSignals(true);
		_seekSlider->setValue(std::clamp(static_cast<int>(std::lround((pos / dur) * 1000.0)), 0, 1000));
		_seekSlider->blockSignals(false);
	}
	_timeLabel->setText(FormatTimeSec(pos) + u" / "_q + FormatTimeSec(dur));
}

void SgMediaPlayerWindow::showAudioMenu() {
	QMenu menu(this);
	const auto tracks = _player->audioTracks();
	if (tracks.isEmpty()) {
		auto *empty = menu.addAction(u"No Audio Tracks"_q);
		empty->setEnabled(false);
	} else {
		for (const auto &t : tracks) {
			QString lbl = QString("#%1").arg(t.id);
			if (!t.lang.isEmpty()) lbl += u" ["_q + t.lang + u"]"_q;
			if (!t.title.isEmpty()) lbl += u" "_q + t.title;
			if (!t.codec.isEmpty()) lbl += u" ("_q + t.codec + u")"_q;
			auto *act = menu.addAction(lbl);
			act->setCheckable(true);
			act->setChecked(t.selected);
			connect(act, &QAction::triggered, this, [this, id = t.id] { _player->setAudioTrack(id); });
		}
	}
	menu.addSeparator();
	connect(menu.addAction(u"Audio Delay +0.1s"_q), &QAction::triggered, this, [this] { _player->setAudioDelay(_player->audioDelay() + 0.1); });
	connect(menu.addAction(u"Audio Delay -0.1s"_q), &QAction::triggered, this, [this] { _player->setAudioDelay(_player->audioDelay() - 0.1); });
	connect(menu.addAction(u"Reset Audio Delay"_q), &QAction::triggered, this, [this] { _player->setAudioDelay(0.0); });
	menu.exec(_audioBtn->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void SgMediaPlayerWindow::showSubtitleMenu() {
	QMenu menu(this);
	auto *off = menu.addAction(u"Disable Subtitles"_q);
	connect(off, &QAction::triggered, this, [this] { _player->setSubtitleTrack(0); });
	menu.addSeparator();
	for (const auto &t : _player->subtitleTracks()) {
		QString lbl = QString("#%1").arg(t.id);
		if (!t.lang.isEmpty()) lbl += u" ["_q + t.lang + u"]"_q;
		if (!t.title.isEmpty()) lbl += u" "_q + t.title;
		if (t.external) lbl += u" (ext)"_q;
		auto *act = menu.addAction(lbl);
		act->setCheckable(true);
		act->setChecked(t.selected);
		connect(act, &QAction::triggered, this, [this, id = t.id] { _player->setSubtitleTrack(id); });
	}
	menu.addSeparator();
	connect(menu.addAction(u"Load External Subtitle (.ass/.srt)..."_q), &QAction::triggered, this, [this] {
		const auto path = QFileDialog::getOpenFileName(
			this,
			u"Load External Subtitle"_q,
			QString(),
			u"Subtitles (*.ass *.ssa *.srt *.vtt *.sup);;All Files (*.*)"_q);
		if (!path.isEmpty()) {
			_player->loadExternalSubtitle(path);
		}
	});
	connect(menu.addAction(u"Sub Delay +0.1s"_q), &QAction::triggered, this, [this] { _player->setSubDelay(_player->subDelay() + 0.1); });
	connect(menu.addAction(u"Sub Delay -0.1s"_q), &QAction::triggered, this, [this] { _player->setSubDelay(_player->subDelay() - 0.1); });
	connect(menu.addAction(u"Reset Sub Delay"_q), &QAction::triggered, this, [this] { _player->setSubDelay(0.0); });
	menu.exec(_subBtn->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void SgMediaPlayerWindow::showSpeedMenu() {
	QMenu menu(this);
	const QVector<double> speeds = { 0.25, 0.5, 0.75, 1.0, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0, 4.0 };
	for (double s : speeds) {
		auto *act = menu.addAction(QString("%1x").arg(s, 0, 'f', 2));
		act->setCheckable(true);
		act->setChecked(std::abs(_player->speed() - s) < 0.01);
		connect(act, &QAction::triggered, this, [this, s] { _player->setSpeed(s); });
	}
	menu.exec(_speedBtn->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void SgMediaPlayerWindow::showShaderMenu() {
	QMenu menu(this);
	const QVector<std::pair<QString, QString>> presets = {
		{ u"none"_q, u"None (Default)"_q },
		{ u"deband"_q, u"Deband (8-bit Anime Smooth)"_q },
		{ u"anime4k-fast"_q, u"Anime4K Fast (if shaders/ present)"_q },
		{ u"anime4k-hq"_q, u"Anime4K HQ (if shaders/ present)"_q },
	};
	for (const auto &[id, label] : presets) {
		auto *act = menu.addAction(label);
		act->setCheckable(true);
		act->setChecked(_player->shaderPreset() == id);
		connect(act, &QAction::triggered, this, [this, id] { _player->setShaderPreset(id); });
	}
	menu.exec(_shaderBtn->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void SgMediaPlayerWindow::toggleFullscreenMode() {
	if (isFullScreen()) {
		showNormal();
		_topBar->show();
		_bottomBar->show();
		_fullscreenBtn->setText(u"Full"_q);
		_autoHideTimer->stop();
	} else {
		showFullScreen();
		_fullscreenBtn->setText(u"Exit"_q);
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
	const auto url = _player->currentUrl();
	if (!url.isEmpty()) {
		File::OpenUrl(url);
	}
}

void SgMediaPlayerWindow::cycleRepeatMode() {
	switch (_player->repeatMode()) {
	case MpvRepeatMode::Off:
		_player->setRepeatMode(MpvRepeatMode::All);
		_repeatBtn->setText(u"Repeat: All"_q);
		break;
	case MpvRepeatMode::All:
		_player->setRepeatMode(MpvRepeatMode::One);
		_repeatBtn->setText(u"Repeat: One"_q);
		break;
	case MpvRepeatMode::One:
		_player->setRepeatMode(MpvRepeatMode::Off);
		_repeatBtn->setText(u"Repeat: Off"_q);
		break;
	}
}

void SgMediaPlayerWindow::updateAbLoopButton() {
	const double a = _player->abLoopA();
	const double b = _player->abLoopB();
	if (a < 0.0) {
		_abLoopBtn->setText(u"A-B"_q);
	} else if (b < 0.0) {
		_abLoopBtn->setText(u"A-?"_q);
	} else {
		_abLoopBtn->setText(u"A-B*"_q);
	}
}

void SgMediaPlayerWindow::closeEvent(QCloseEvent *event) {
	_player->setPaused(true);
	hide();
	event->ignore(); // Keep instance alive for fast reopen & resume
}

void SgMediaPlayerWindow::showEvent(QShowEvent *event) {
	QWidget::showEvent(event);
}

void SgMediaPlayerWindow::mouseMoveEvent(QMouseEvent *event) {
	if (isFullScreen()) {
		_topBar->show();
		_bottomBar->show();
		_autoHideTimer->start();
	}
	QWidget::mouseMoveEvent(event);
}

void SgMediaPlayerWindow::resizeEvent(QResizeEvent *event) {
	QWidget::resizeEvent(event);
}

void SgMediaPlayerWindow::keyPressEvent(QKeyEvent *event) {
	switch (event->key()) {
	case Qt::Key_Space:
		_player->togglePause();
		return;
	case Qt::Key_Left:
		if (event->modifiers() & Qt::ShiftModifier) {
			_player->frameBackStep();
		} else {
			_player->seekRelative(-5.0);
		}
		return;
	case Qt::Key_Right:
		if (event->modifiers() & Qt::ShiftModifier) {
			_player->frameStep();
		} else {
			_player->seekRelative(5.0);
		}
		return;
	case Qt::Key_PageUp:
		_player->playlistPrev();
		return;
	case Qt::Key_PageDown:
		_player->playlistNext();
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
	case Qt::Key_P:
		setPlaylistDrawerVisible(!_playlistDrawer->isVisible());
		return;
	case Qt::Key_M:
		_player->setMute(!_player->isMuted());
		return;
	case Qt::Key_A:
		_player->cycleAudioTrack();
		return;
	case Qt::Key_S:
		_player->cycleSubtitleTrack();
		return;
	case Qt::Key_L:
		_player->toggleABLoop();
		return;
	case Qt::Key_BracketLeft:
		_player->setSpeed(_player->speed() - 0.25);
		return;
	case Qt::Key_BracketRight:
		_player->setSpeed(_player->speed() + 0.25);
		return;
	default:
		break;
	}
	QWidget::keyPressEvent(event);
}

} // namespace Settings
