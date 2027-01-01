#pragma once

#include "base/timer.h"
#include "base/unique_qptr.h"
#include "rpl/lifetime.h"
#include "rpl/producer.h"
#include "settings/sections/sg_mpv_player.h"
#include "ui/rp_widget.h"

#include <QtCore/QPoint>
#include <QtCore/QRect>
#include <QtCore/QString>
#include <QtCore/QVector>
#include <atomic>

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Settings {

class SgAngleVideoViewport;
class SgAngleTopMenuBar;
class SgAngleControlBar;
class SgAnglePlaylistDrawer;
class SgAngleThumbPreview;
class SgAngleResizeHandle;
class SgAngleSettingsSheet;

// Somethinggram Media Player — Built from scratch on Telegram Desktop's native
// ANGLE OpenGL ES (4x MSAA) + lib_ui (Ui::RpWidget, Ui::PopupMenu, PainterHighQualityEnabler,
// Ui::Animations::Simple, style::palette) + lib_base/lib_crl/lib_rpl foundation.
// ZERO raw Qt Widgets (QPushButton/QMenuBar/QMenu/QListWidget/QDialog/QSlider),
// ZERO setStyleSheet(), ZERO QTimer, ZERO raw Win32 child HWND overlays.
class SgMediaPlayerWindow final : public Ui::RpWidget {
public:
	static SgMediaPlayerWindow *instance();

	void openSingleUrl(const QString &url, const QString &title = QString());
	void openPlaylistUrl(const QString &playlistUrlOrLocalPath, const QString &label = QString(), bool showDrawer = true);
	void openPlaylistEntries(const QVector<MpvPlaylistItem> &entries, int startIndex = 0, const QString &label = QString(), bool showDrawer = true);
	void appendPlaylistEntries(const QVector<MpvPlaylistItem> &entries, bool showDrawer = true, bool autoPlayIfEmpty = false);
	void openOrFocusPlayer();
	[[nodiscard]] bool hasPlaylistItems() const;
	[[nodiscard]] int playlistCount() const { return int(_cachedItems.size()); }

	void setPlaylistDrawerVisible(bool visible);
	[[nodiscard]] bool isPlaylistDrawerVisible() const;
	[[nodiscard]] bool isCustomFullscreen() const { return _isCustomFullscreen; }
	void showSettingsDialog(int initialPage = -1);
	[[nodiscard]] SgMpvPlayer *player() const { return _player; }

	void applySomethinggramTheme();

	// Video viewport interaction entry points (composited directly via ANGLE QOpenGLWidget).
	void handleVideoSingleClick();
	void handleVideoDoubleClick();
	void handleVideoDoubleClickAt(const QPoint &localPos, int viewportWidth);
	void handleVideoSeekClick(double deltaSec);
	void handleVideoContextMenu(const QPoint &globalPos);
	void handleVideoMiddleClick();
	void handleVideoWheel(int delta, bool shiftHeld, bool ctrlHeld);
	void handleVideoXButton(bool isForward);
	void handleVideoMouseMove(const QPoint &windowLocalPos);

protected:
	void closeEvent(QCloseEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void paintEvent(QPaintEvent *event) override;

private:
	explicit SgMediaPlayerWindow(QWidget *parent = nullptr);
	~SgMediaPlayerWindow() override;

	void buildUi();
	void connectPlayerEvents();
	void layoutChildren();
	void updateFullscreenHoverOverlays(const QPoint &localPos);
	void hideAllFullscreenOverlays();
	void enterFullscreenMode();
	void exitFullscreenMode();
	void toggleFullscreenMode();
	void hideFullscreenCursor();
	void restoreFullscreenCursor();
	void toggleAlwaysOnTop();
	void openExternalCurrent();
	void cycleRepeatMode();
	void bringToForegroundClean(const char *reason);
	void handleSeekHover(double sec, const QPoint &globalPos);
	void handleSeekHoverLeave();
	void showMenuAt(const QString &menuKey, const QPoint &globalPos);
	void showPlaylistContextMenu(int row, const QPoint &globalPos);
	void removeSelectedPlaylistItems();
	void addFilesDialog();
	void openPlaylistFileDialog();
	void showJumpToTimePrompt();
	void showOpenUrlPrompt();
	void showMediaInfoToast();
	void shutdownForQuit();

	static constexpr int kTopMenuHeight = 32;
	static constexpr int kMinControlBarHeight = 108;
	static constexpr int kMaxControlBarHeight = 168;
	static constexpr int kMinPlaylistWidth = 230;
	static constexpr int kMaxPlaylistWidth = 560;
	static constexpr int kResizeHandleThickness = 5;

	SgMpvPlayer *_player = nullptr;
	bool _alwaysOnTop = false;
	bool _isCustomFullscreen = false;
	bool _shutdownDone = false;
	bool _playlistVisible = true;
	bool _preFsMaximized = false;
	bool _preFsPlaylistVisible = true;
	bool _contextMenuOpen = false;
	bool _win32CursorHidden = false;
	bool _fsTopHoverVisible = false;
	bool _fsRightHoverVisible = false;
	bool _fsBottomHoverVisible = false;

	int _controlBarHeight = kMinControlBarHeight;
	int _playlistWidth = 300;
	QRect _preFsGeometry;
	QPoint _lastCursorPos;
	QString _playlistLabel;

	SgAngleVideoViewport *_videoViewport = nullptr;
	SgAngleTopMenuBar *_topMenuBar = nullptr;
	SgAngleControlBar *_controlBar = nullptr;
	SgAnglePlaylistDrawer *_playlistDrawer = nullptr;
	SgAngleResizeHandle *_playlistResizeHandle = nullptr;
	SgAngleResizeHandle *_controlBarResizeHandle = nullptr;
	SgAngleThumbPreview *_thumbPreview = nullptr;
	SgAngleSettingsSheet *_settingsSheet = nullptr;
	base::unique_qptr<Ui::PopupMenu> _activePopupMenu;

	base::Timer _cursorHideTimer;
	base::Timer _fsOverlayHideTimer;
	base::Timer _telemetryTimer;
	base::Timer _singleClickTimer;
	base::Timer _thumbDebounceTimer;
	base::Timer _focusGuard50Timer;
	base::Timer _focusGuard180Timer;
	QByteArray _pendingFocusReason;
	double _pendingThumbSec = -1.0;
	QPoint _pendingThumbGlobalPos;
	std::atomic<uint64_t> _thumbReqGen{ 0 };

	QVector<MpvPlaylistItem> _cachedItems;
	int _cachedCurrentIndex = -1;
	rpl::lifetime _lifetime;
};

// Convenience entry points callable from anywhere in Somethinggram UI/patches.
void OpenMediaInInternalPlayer(const QString &url, const QString &title = QString());
void OpenPlaylistInInternalPlayer(const QString &playlistUrlOrLocalPath, const QString &label = QString());
void OpenPlaylistEntriesInInternalPlayer(const QVector<MpvPlaylistItem> &entries, int startIndex = 0, const QString &label = QString());
void AppendPlaylistEntriesInInternalPlayer(const QVector<MpvPlaylistItem> &entries);
void OpenOrFocusInternalPlayer();
[[nodiscard]] bool HasInternalPlayerPlaylist();
[[nodiscard]] bool IsInternalPlayerVisible();
[[nodiscard]] int InternalPlayerPlaylistCount();
[[nodiscard]] rpl::producer<int> InternalPlayerPlaylistCountValue();

} // namespace Settings
