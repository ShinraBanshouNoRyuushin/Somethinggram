#pragma once

#include "settings/sections/sg_mpv_player.h"

#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtWidgets/QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSlider;
class QTimer;

namespace Settings {

// Somethinggram-themed internal media player window powered by libmpv (gpu-next + libass)
// with a collapsible MPC-HC / mpv-style playlist drawer.
class SgMediaPlayerWindow final : public QWidget {
	Q_OBJECT

public:
	static SgMediaPlayerWindow *instance();

	void openSingleUrl(const QString &url, const QString &title = QString());
	void openPlaylistUrl(const QString &playlistUrlOrLocalPath, const QString &label = QString(), bool showDrawer = true);
	void openPlaylistEntries(const QVector<MpvPlaylistItem> &entries, int startIndex = 0, const QString &label = QString(), bool showDrawer = true);

	void setPlaylistDrawerVisible(bool visible);
	[[nodiscard]] bool isPlaylistDrawerVisible() const;
	[[nodiscard]] SgMpvPlayer *player() const { return _player; }

	void applySomethinggramTheme();

protected:
	void closeEvent(QCloseEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	explicit SgMediaPlayerWindow(QWidget *parent = nullptr);
	~SgMediaPlayerWindow() override;

	void buildUi();
	void connectPlayerSignals();
	void ensureMpvInitialized();
	void rebuildPlaylistView();
	void updateTimeLabel();
	void updateFallbackBanner();
	void showAudioMenu();
	void showSubtitleMenu();
	void showSpeedMenu();
	void showShaderMenu();
	void toggleFullscreenMode();
	void toggleAlwaysOnTop();
	void openExternalCurrent();
	void cycleRepeatMode();
	void updateAbLoopButton();

	SgMpvPlayer *_player = nullptr;
	bool _mpvAttempted = false;
	bool _seeking = false;
	bool _alwaysOnTop = false;
	QString _playlistLabel;

	// Layout containers
	QWidget *_topBar = nullptr;
	QWidget *_videoSurface = nullptr;
	QWidget *_fallbackBanner = nullptr;
	QLabel *_fallbackLabel = nullptr;
	QWidget *_bottomBar = nullptr;
	QWidget *_playlistDrawer = nullptr;

	// Top bar widgets
	QLabel *_titleLabel = nullptr;
	QLabel *_badgeLabel = nullptr;
	QPushButton *_pinBtn = nullptr;
	QPushButton *_playlistToggleBtn = nullptr;
	QPushButton *_externalBtn = nullptr;

	// Bottom transport widgets
	QSlider *_seekSlider = nullptr;
	QLabel *_timeLabel = nullptr;
	QPushButton *_prevBtn = nullptr;
	QPushButton *_playPauseBtn = nullptr;
	QPushButton *_nextBtn = nullptr;
	QPushButton *_frameBackBtn = nullptr;
	QPushButton *_frameFwdBtn = nullptr;
	QPushButton *_muteBtn = nullptr;
	QSlider *_volumeSlider = nullptr;
	QPushButton *_speedBtn = nullptr;
	QPushButton *_audioBtn = nullptr;
	QPushButton *_subBtn = nullptr;
	QPushButton *_abLoopBtn = nullptr;
	QPushButton *_shaderBtn = nullptr;
	QPushButton *_fullscreenBtn = nullptr;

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
	QVector<MpvPlaylistItem> _cachedItems;
	int _cachedCurrentIndex = -1;
};

// Convenience entry points callable from anywhere in Somethinggram UI/patches.
void OpenMediaInInternalPlayer(const QString &url, const QString &title = QString());
void OpenPlaylistInInternalPlayer(const QString &playlistUrlOrLocalPath, const QString &label = QString());

} // namespace Settings
