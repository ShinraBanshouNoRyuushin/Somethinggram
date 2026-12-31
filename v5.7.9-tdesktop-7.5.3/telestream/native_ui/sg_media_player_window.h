#pragma once

#include "settings/sections/sg_mpv_player.h"

#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtWidgets/QWidget>

class QDialog;
class QLabel;
class QLineEdit;
class QListWidget;
class QMenu;
class QMenuBar;
class QPushButton;
class QSlider;
class QTimer;

namespace Settings {

class SgSeekBar;
class SgWin32VideoMouseFilter;
class SgResizeHandle;

// Somethinggram-themed internal media player window powered by libmpv (D3D11 + libass)
// with full MPC-HC + MPV GUI, Win32 click-through over the native video HWND,
// custom chapter-aware seekbar, and collapsible multi-select playlist drawer.
class SgMediaPlayerWindow final : public QWidget {
	Q_OBJECT

public:
	static SgMediaPlayerWindow *instance();

	void openSingleUrl(const QString &url, const QString &title = QString());
	void openPlaylistUrl(const QString &playlistUrlOrLocalPath, const QString &label = QString(), bool showDrawer = true);
	void openPlaylistEntries(const QVector<MpvPlaylistItem> &entries, int startIndex = 0, const QString &label = QString(), bool showDrawer = true);
	void appendPlaylistEntries(const QVector<MpvPlaylistItem> &entries, bool showDrawer = true);
	[[nodiscard]] bool hasPlaylistItems() const;

	void setPlaylistDrawerVisible(bool visible);
	[[nodiscard]] bool isPlaylistDrawerVisible() const;
	[[nodiscard]] bool isCustomFullscreen() const { return _isCustomFullscreen; }
	void showSettingsDialog(int initialPage = 0);
	[[nodiscard]] SgMpvPlayer *player() const { return _player; }

	void applySomethinggramTheme();

	// Called by Win32 native event filter for mouse input over the embedded mpv HWND.
	void handleVideoSingleClick();
	void handleVideoDoubleClick();
	void handleVideoContextMenu(const QPoint &globalPos);
	void handleVideoMiddleClick();
	void handleVideoWheel(int delta, bool shiftHeld, bool ctrlHeld);
	void handleVideoXButton(bool isForward);
	void handleVideoMouseMove();

protected:
	void closeEvent(QCloseEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	explicit SgMediaPlayerWindow(QWidget *parent = nullptr);
	~SgMediaPlayerWindow() override;

	void buildUi();
	void buildMenuBar();
	void connectPlayerSignals();
	void ensureMpvInitialized();
	void rebuildPlaylistView();
	void removeSelectedPlaylistItems();
	void updateTimeLabel();
	void updateStatusBar();
	void updateFallbackBanner();
	void populateVideoMenu(QMenu *menu);
	void populateAudioMenu(QMenu *menu);
	void populateSubtitleMenu(QMenu *menu);
	void populateChaptersMenu(QMenu *menu);
	void showVideoMenu();
	void showAudioMenu();
	void showSubtitleMenu();
	void showChaptersMenu();
	void showSpeedMenu();
	void showJumpToTimeDialog();
	void showOpenUrlDialog();
	void showMediaInfoDialog();
	void showPlaylistContextMenu(const QPoint &pos);
	void addFilesDialog();
	void openPlaylistFileDialog();
	void enterFullscreenMode();
	void exitFullscreenMode();
	void toggleFullscreenMode();
	void hideFullscreenCursor();
	void restoreFullscreenCursor();
	void handleSeekHover(double sec, const QPoint &globalPos);
	void handleSeekHoverLeave();
	void toggleAlwaysOnTop();
	void openExternalCurrent();
	void cycleRepeatMode();
	void updateAbLoopButton();
	void bringToForegroundWin32(const char *reason);
	void buildFloatingOscOverlay();
	void positionAndShowFloatingOsc();
	void applyUiStyle(const QString &style);
	void shutdownForQuit();

	SgMpvPlayer *_player = nullptr;
	SgWin32VideoMouseFilter *_nativeMouseFilter = nullptr;
	bool _mpvAttempted = false;
	bool _seeking = false;
	bool _alwaysOnTop = false;
	bool _isCustomFullscreen = false;
	bool _shutdownDone = false;
	QString _uiStyle = u"mpc-hc"_q;
	QWidget *_fsOscOverlay = nullptr;
	QPushButton *_oscPlayBtn = nullptr;
	QLabel *_oscTimeLabel = nullptr;
	QPushButton *_oscFsBtn = nullptr;
	QPoint _lastFullscreenCursorPos;
	bool _preFsMaximized = false;
	bool _preFsPlaylistVisible = false;
	bool _win32CursorHidden = false;
	QRect _preFsGeometry;
	quintptr _preFsWinStyle = 0;
	quintptr _preFsWinExStyle = 0;
	QString _playlistLabel;

	// Layout containers
	QMenuBar *_menuBar = nullptr;
	QMenu *_navigateMenu = nullptr;
	QMenu *_audioMenu = nullptr;
	QMenu *_subtitleMenu = nullptr;
	QMenu *_videoMenu = nullptr;
	QWidget *_topBar = nullptr;
	QWidget *_videoSurface = nullptr;
	QWidget *_fallbackBanner = nullptr;
	QLabel *_fallbackLabel = nullptr;
	QWidget *_bottomBar = nullptr;
	QWidget *_statusBar = nullptr;
	QWidget *_playlistDrawer = nullptr;

	// Top bar widgets
	QLabel *_titleLabel = nullptr;
	QLabel *_badgeLabel = nullptr;
	QPushButton *_pinBtn = nullptr;
	QPushButton *_playlistToggleBtn = nullptr;
	QPushButton *_externalBtn = nullptr;

	// Bottom transport widgets
	SgSeekBar *_seekBar = nullptr;
	QLabel *_timeLabel = nullptr;
	QPushButton *_prevBtn = nullptr;
	QPushButton *_playPauseBtn = nullptr;
	QPushButton *_stopBtn = nullptr;
	QPushButton *_nextBtn = nullptr;
	QPushButton *_prevChapterBtn = nullptr;
	QPushButton *_nextChapterBtn = nullptr;
	QPushButton *_frameBackBtn = nullptr;
	QPushButton *_frameFwdBtn = nullptr;
	QPushButton *_muteBtn = nullptr;
	QSlider *_volumeSlider = nullptr;
	QLabel *_volumePctLabel = nullptr;
	QPushButton *_playlistCloseBtn = nullptr;
	bool _fsControlsVisible = false;
	bool _contextMenuOpen = false;
	int _pendingSelectRowAfterDelete = -1;
	SgResizeHandle *_playlistResizeHandle = nullptr;
	SgResizeHandle *_bottomBarResizeHandle = nullptr;
	QPushButton *_barRepeatBtn = nullptr;
	QPushButton *_barShuffleBtn = nullptr;
	QPushButton *_screenshotBtn = nullptr;
	QPushButton *_mediaInfoBtn = nullptr;
	QDialog *_optionsDlg = nullptr;
	QDialog *_mediaInfoDlg = nullptr;
	QTimer *_telemetryTimer = nullptr;
	QPushButton *_speedBtn = nullptr;
	QPushButton *_chaptersBtn = nullptr;
	QPushButton *_audioBtn = nullptr;
	QPushButton *_subBtn = nullptr;
	QPushButton *_abLoopBtn = nullptr;
	QPushButton *_videoBtn = nullptr;
	QPushButton *_settingsBtn = nullptr;
	QPushButton *_fullscreenBtn = nullptr;
	QTimer *_cursorHideTimer = nullptr;
	QTimer *_seekDebounceTimer = nullptr;
	double _pendingSeekSec = -1.0;
	QTimer *_thumbDebounceTimer = nullptr;
	double _pendingThumbSec = -1.0;
	QPoint _pendingThumbPos;

	// Status bar labels
	QLabel *_statusStateLabel = nullptr;
	QLabel *_statusChapterLabel = nullptr;
	QLabel *_statusCodecLabel = nullptr;

	// Playlist drawer widgets
	QLabel *_playlistHeaderLabel = nullptr;
	QLineEdit *_playlistSearch = nullptr;
	QListWidget *_playlistWidget = nullptr;
	QPushButton *_shuffleBtn = nullptr;
	QPushButton *_repeatBtn = nullptr;
	QPushButton *_addFileBtn = nullptr;
	QPushButton *_moveUpBtn = nullptr;
	QPushButton *_moveDownBtn = nullptr;
	QPushButton *_removeItemBtn = nullptr;

	QTimer *_autoHideTimer = nullptr;
	QTimer *_singleClickTimer = nullptr;
	QVector<MpvPlaylistItem> _cachedItems;
	int _cachedCurrentIndex = -1;
};

// Convenience entry points callable from anywhere in Somethinggram UI/patches.
void OpenMediaInInternalPlayer(const QString &url, const QString &title = QString());
void OpenPlaylistInInternalPlayer(const QString &playlistUrlOrLocalPath, const QString &label = QString());
void OpenPlaylistEntriesInInternalPlayer(const QVector<MpvPlaylistItem> &entries, int startIndex = 0, const QString &label = QString());
void AppendPlaylistEntriesInInternalPlayer(const QVector<MpvPlaylistItem> &entries);
[[nodiscard]] bool HasInternalPlayerPlaylist();

} // namespace Settings
