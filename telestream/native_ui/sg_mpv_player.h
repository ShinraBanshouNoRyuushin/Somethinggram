#pragma once

#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QVariant>
#include <QtCore/QVector>
#include <QtGui/QImage>
#include <functional>

#include <atomic>
#include <map>
#include <cstdint>
#include <mutex>
#include <thread>

namespace Settings {

struct MpvTrack {
	int64_t id = 0;
	QString type;     // "audio", "sub", "video"
	QString title;
	QString lang;
	QString codec;
	int width = 0;
	int height = 0;
	int channels = 0;
	bool selected = false;
	bool external = false;
};

struct MpvChapter {
	int index = 0;
	QString title;
	double timeSec = 0.0;
};

struct MpvOptionInfo {
	QString name;
	QString type;
	QString value;
	QString defaultValue;
	QStringList choices;
};

struct MpvPlaylistItem {
	QString url;
	QString title;
	bool current = false;
	bool playing = false;
	double durationSec = 0.0;
};

enum class MpvRepeatMode {
	Off = 0,
	All = 1,
	One = 2,
};

// Dynamic libmpv C-API backend controller for Somethinggram (MPC-HC + MPV full feature parity).
// Uses runtime dynamic loading of libmpv-2.dll (zero fragile import-lib link dependency)
// and dispatches all state updates safely onto the Qt main thread via QueuedConnection.
class SgMpvPlayer final : public QObject {
	Q_OBJECT

public:
	explicit SgMpvPlayer(QObject *parent = nullptr);
	~SgMpvPlayer() override;

	[[nodiscard]] bool isLibraryAvailable() const;
	[[nodiscard]] QString libraryPath() const;
	[[nodiscard]] QString lastError() const;
	[[nodiscard]] bool isInitialized() const;

	// Initialize libmpv onto Telegram native ANGLE OpenGL ES FBO (vo=libmpv, zero Win32 child HWND).
	using AngleGetProcAddressFn = void *(*)(void *ctx, const char *name);
	bool initializeAngleGl(AngleGetProcAddressFn getProcAddr, void *getProcCtx, std::function<void()> onFrameUpdate);
	void renderAngleFrame(int fboId, int widthPx, int heightPx);
	void reportAngleSwap();
	void freeAngleRenderContext();
	[[nodiscard]] bool isAngleRenderActive() const { return _renderCtx != nullptr; }
	// v5.7.11 (#170): Universal Qt 6.12.1 D3D11/ANGLE-safe libmpv SW-render surface (vo=libmpv + hwdec=auto-copy)
	bool initializeSoftwareRender(std::function<void()> onFrameUpdate);
	bool renderSoftwareFrame(QImage &outImg, int widthPx, int heightPx);
	[[nodiscard]] bool isSoftwareRenderActive() const { return _renderCtx != nullptr && _isSoftwareRender; }
	bool setOptionLive(const QString &key, const QString &value);
	void setColorControl(const QString &prop, int value);
	// Legacy fallback if OpenGL context is unavailable.
	bool initialize(quintptr windowId);
	void shutdown();

	// Single file & playlist playback
	void openUrl(const QString &url, const QString &title = QString(), bool resumeIfSaved = true);
	void openPlaylistUrl(const QString &playlistUrlOrLocalPath, bool autoPlay = true);
	void openPlaylistEntries(const QVector<MpvPlaylistItem> &entries, int startIndex = 0);
	void appendPlaylistEntries(const QVector<MpvPlaylistItem> &entries, bool autoPlayIfEmpty = true);
	static void prewarmThumbnailEngine(const QString &url);
	[[nodiscard]] static QImage lookupCachedThumbnail(const QString &url, double sec);
	static QImage extractFrameImage(const QString &url, double sec, int width = 240, int height = 135, const std::atomic<uint64_t> *latestGen = nullptr, uint64_t myGen = 0);
	static bool extractFrameToJpeg(const QString &url, double sec, const QString &outJpgPath);

	void playlistAdd(const QString &url, const QString &title = QString(), bool appendPlay = false);
	void playlistRemove(int index);
	void playlistMove(int fromIndex, int toIndex);
	void playlistPlayIndex(int index);
	void playlistNext();
	void playlistPrev();
	void playlistClear();
	void setShuffle(bool enabled);
	void setRepeatMode(MpvRepeatMode mode);

	// Transport & playback controls
	void togglePause();
	void setPaused(bool paused);
	void stop();
	void flushToIdle(const QString &reason = u"idle"_q);
	void seekAbsolute(double seconds);
	void seekRelative(double deltaSeconds);
	void frameStep();
	void frameBackStep();
	void setSpeed(double speed);
	void setVolume(int volumePercent);
	void setMute(bool muted);

	// Tracks, chapters, sync, A-B loop & MPC-HC video controls
	void setVideoTrack(int64_t trackId);
	void setAudioTrack(int64_t trackId);
	void setSubtitleTrack(int64_t trackId); // 0 = disable
	void loadExternalSubtitle(const QString &filePath);
	void cycleAudioTrack();
	void cycleSubtitleTrack();
	void setAudioDelay(double seconds);
	void setSubDelay(double seconds);
	void setSubScale(double scale);
	void setChapter(int chapterIndex);
	void nextChapter();
	void prevChapter();
	void toggleABLoop();
	void clearABLoop();

	// MPC-HC + MPV video & OSD controls
	void setAspectRatio(const QString &aspectRatio); // "auto", "16:9", "4:3", "2.35:1", "16:10", "stretch"
	void setVideoZoom(double log2Zoom);              // 0.0 = 100%, 0.14 = ~110%, 0.32 = ~125%, 0.58 = ~150%
	void setVideoRotate(int degrees);                // 0, 90, 180, 270
	void setDeinterlace(bool enabled);
	void takeScreenshot(const QString &destPath = QString());
	void showOsdMessage(const QString &text, int durationMs = 1600);
	void toggleStatsOverlay();
	[[nodiscard]] QString getMediaInfoSummary() const;
	[[nodiscard]] QString getDetailedMediaProfile() const;
	[[nodiscard]] QString getStatusBarTelemetry(bool showDetails, bool extended) const;
	void savePersistentPlaylist() const;
	[[nodiscard]] static bool loadPersistentPlaylist(QVector<MpvPlaylistItem> *outItems, int *outActiveIndex);
	static void resetThumbnailEngine();

	// Video backend options (safe at runtime or pre-init)
	void setVo(const QString &vo);
	void setHwdec(const QString &hwdec);
	void setHdrToneMapping(bool enabled);
	void setShaderPreset(const QString &preset); // "none" | "deband" | "anime4k-fast" | "anime4k-hq"
	void setAutoAdvance(bool enabled);
	void setRememberPosition(bool enabled);
	void setAutoPlayOnPlaylist(bool enabled);
	void setFastSeekKeyframes(bool enabled);
	void setExclusiveFullscreenHint(bool exclusive);
	[[nodiscard]] bool autoPlayOnPlaylist() const { return _autoPlayOnPlaylist; }
	[[nodiscard]] bool fastSeekKeyframes() const { return _fastSeekKeyframes; }

	// Complete libmpv / MPV option introspection & live modification (100% MPV option parity)
	[[nodiscard]] QStringList listAllOptionNames() const;
	[[nodiscard]] MpvOptionInfo getOptionInfo(const QString &name) const;
	bool setMpvOptionOrProperty(const QString &name, const QString &value, QString *errOut = nullptr);
	void applyCustomMpvOptions(const std::map<std::string, std::string> &opts);

	// State getters
	[[nodiscard]] bool isPaused() const { return _paused; }
	[[nodiscard]] bool isMuted() const { return _muted; }
	[[nodiscard]] bool isBuffering() const { return _buffering; }
	[[nodiscard]] bool isShuffle() const { return _shuffle; }
	[[nodiscard]] bool isDeinterlace() const { return _deinterlace; }
	[[nodiscard]] MpvRepeatMode repeatMode() const { return _repeatMode; }
	[[nodiscard]] double position() const { return _position; }
	[[nodiscard]] double duration() const { return _duration; }
	[[nodiscard]] double cacheTime() const { return _cacheTime; }
	[[nodiscard]] double speed() const { return _speed; }
	[[nodiscard]] int volume() const { return _volume; }
	[[nodiscard]] double audioDelay() const { return _audioDelay; }
	[[nodiscard]] double subDelay() const { return _subDelay; }
	[[nodiscard]] double subScale() const { return _subScale; }
	[[nodiscard]] QString aspectRatio() const { return _aspectRatio; }
	[[nodiscard]] double videoZoom() const { return _videoZoom; }
	[[nodiscard]] int videoRotate() const { return _videoRotate; }
	[[nodiscard]] QString hwdec() const { return _hwdec; }
	[[nodiscard]] bool hdrToneMapping() const { return _hdrToneMap; }
	[[nodiscard]] QString mediaTitle() const { return _mediaTitle; }
	[[nodiscard]] QString currentUrl() const { return _currentUrl; }
	[[nodiscard]] QString videoInfoBadge() const { return _videoInfoBadge; }
	[[nodiscard]] QString shaderPreset() const { return _shaderPreset; }
	[[nodiscard]] int playlistPos() const { return _playlistPos; }
	[[nodiscard]] int currentChapter() const { return _currentChapter; }
	[[nodiscard]] QVector<MpvPlaylistItem> playlist() const { return _playlist; }
	[[nodiscard]] QVector<MpvTrack> videoTracks() const { return _videoTracks; }
	[[nodiscard]] QVector<MpvTrack> audioTracks() const { return _audioTracks; }
	[[nodiscard]] QVector<MpvTrack> subtitleTracks() const { return _subtitleTracks; }
	[[nodiscard]] QVector<MpvChapter> chapters() const { return _chapters; }
	[[nodiscard]] double abLoopA() const { return _abLoopA; }
	[[nodiscard]] double abLoopB() const { return _abLoopB; }

	// Static M3U/M3U8 parser used by ShowLivestreamPlaylistBox and LBBDSA verification.
	[[nodiscard]] static QVector<MpvPlaylistItem> parseM3uFileOrText(const QString &pathOrText);
	[[nodiscard]] static bool probeLibraryAvailable(QString *resolvedPath = nullptr);
	[[nodiscard]] static QString sanitizeResumeKey(const QString &urlOrPath);
	[[nodiscard]] static QString sanitizeDisplayTitle(const QString &caption, const QString &fallbackUrlOrName = QString());

Q_SIGNALS:
	void positionChanged(double seconds);
	void durationChanged(double seconds);
	void cacheTimeChanged(double cacheSec);
	void pauseChanged(bool paused);
	void bufferingChanged(bool buffering);
	void volumeChanged(int volumePercent);
	void muteChanged(bool muted);
	void speedChanged(double speed);
	void mediaTitleChanged(const QString &title);
	void videoInfoChanged(const QString &badge);
	void playlistChanged(const QVector<Settings::MpvPlaylistItem> &items, int currentIndex);
	void tracksChanged(const QVector<Settings::MpvTrack> &audio, const QVector<Settings::MpvTrack> &subs);
	void videoTracksChanged(const QVector<Settings::MpvTrack> &video);
	void chaptersChanged(const QVector<Settings::MpvChapter> &chapters);
	void chapterIndexChanged(int chapterIndex);
	void abLoopChanged(double aSec, double bSec);
	void fileLoaded();
	void playbackEnded(const QString &reason);
	void idleFlushed(const QString &reason);
	void errorOccurred(const QString &message);

private:
	struct Api;

	bool loadLibrary();
	void startEventThread();
	void stopEventThread();
	void processEventLoop();
	void refreshTrackList();
	void refreshPlaylist();
	void refreshChapters();
	void refreshVideoInfoBadge();
	void rememberSanitizedTitle(const QString &url, const QString &title);
	[[nodiscard]] QString lookupSanitizedTitle(const QString &url) const;
	void saveResumePosition(const QString &url, double seconds, double duration);
	[[nodiscard]] double loadResumePosition(const QString &url) const;
	void applyShaderPresetInternal(const QString &preset);
	void commandAsync(const QStringList &args);
	void setOptionStr(const char *name, const char *value);
	void setPropertyStr(const char *name, const QString &value);
	[[nodiscard]] QString getPropertyStr(const char *name) const;
	[[nodiscard]] int64_t getPropertyInt(const char *name, int64_t fallback = 0) const;
	[[nodiscard]] double getPropertyDouble(const char *name, double fallback = 0.0) const;
	[[nodiscard]] bool getPropertyBool(const char *name, bool fallback = false) const;

	Api *_api = nullptr;
	void *_handle = nullptr; // mpv_handle*
	void *_renderCtx = nullptr; // mpv_render_context*
	bool _isSoftwareRender = false;
	std::atomic<bool> _loggedFirstFrame{ false };
	std::function<void()> _onAngleFrameUpdate;
	QString _libraryPath;
	QString _lastError;
	std::atomic<bool> _running{false};
	std::atomic<bool> _initialized{false};
	std::atomic<bool> _loadingPlaylistBatch{false};
	std::thread _eventThread;

	// Cached options
	QString _vo = u"gpu"_q;
	QString _hwdec = u"d3d11va"_q;
	bool _hdrToneMap = true;
	QString _shaderPreset = u"none"_q;
	bool _autoAdvance = true;
	bool _rememberPosition = true;
	bool _autoPlayOnPlaylist = true;
	bool _fastSeekKeyframes = true;
	QString _aspectRatio = u"auto"_q;
	double _videoZoom = 0.0;
	int _videoRotate = 0;
	bool _deinterlace = false;
	double _subScale = 1.0;

	// Cached playback state
	bool _paused = false;
	bool _muted = false;
	bool _buffering = false;
	bool _shuffle = false;
	MpvRepeatMode _repeatMode = MpvRepeatMode::Off;
	double _position = 0.0;
	double _duration = 0.0;
	double _cacheTime = 0.0;
	double _speed = 1.0;
	int _volume = 100;
	double _audioDelay = 0.0;
	double _subDelay = 0.0;
	double _abLoopA = -1.0;
	double _abLoopB = -1.0;
	double _pendingResumeSec = 0.0;
	double _lastSavedResumeSec = 0.0;
	QString _mediaTitle;
	QString _currentUrl;
	QString _videoInfoBadge;
	int _playlistPos = -1;
	int _currentChapter = -1;
	QVector<MpvPlaylistItem> _playlist;
	QVector<MpvTrack> _videoTracks;
	QVector<MpvTrack> _audioTracks;
	QVector<MpvTrack> _subtitleTracks;
	QVector<MpvChapter> _chapters;
	QHash<QString, QString> _sanitizedTitlesByUrl;
	mutable std::mutex _mutex;
};

} // namespace Settings
