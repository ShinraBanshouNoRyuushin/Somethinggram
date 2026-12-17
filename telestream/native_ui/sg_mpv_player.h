#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QVariant>
#include <QtCore/QVector>

#include <atomic>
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
	bool selected = false;
	bool external = false;
};

struct MpvChapter {
	int index = 0;
	QString title;
	double timeSec = 0.0;
};

struct MpvPlaylistItem {
	QString url;
	QString title;
	bool current = false;
	bool playing = false;
};

enum class MpvRepeatMode {
	Off = 0,
	All = 1,
	One = 2,
};

// Dynamic libmpv C-API backend controller for Somethinggram.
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

	// Attach native Win32 child HWND (from a Qt WA_NativeWindow widget) and initialize mpv.
	bool initialize(quintptr windowId);
	void shutdown();

	// Single file & playlist playback
	void openUrl(const QString &url, const QString &title = QString(), bool resumeIfSaved = true);
	void openPlaylistUrl(const QString &playlistUrlOrLocalPath, bool autoPlay = true);
	void openPlaylistEntries(const QVector<MpvPlaylistItem> &entries, int startIndex = 0);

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
	void seekAbsolute(double seconds);
	void seekRelative(double deltaSeconds);
	void frameStep();
	void frameBackStep();
	void setSpeed(double speed);
	void setVolume(int volumePercent);
	void setMute(bool muted);

	// Tracks, sync, A-B loop & rendering
	void setAudioTrack(int64_t trackId);
	void setSubtitleTrack(int64_t trackId); // 0 = disable
	void loadExternalSubtitle(const QString &filePath);
	void cycleAudioTrack();
	void cycleSubtitleTrack();
	void setAudioDelay(double seconds);
	void setSubDelay(double seconds);
	void toggleABLoop();
	void clearABLoop();

	// Video backend options (safe at runtime or pre-init)
	void setVo(const QString &vo);
	void setHwdec(const QString &hwdec);
	void setHdrToneMapping(bool enabled);
	void setShaderPreset(const QString &preset); // "none" | "deband" | "anime4k-fast" | "anime4k-hq"
	void setAutoAdvance(bool enabled);
	void setRememberPosition(bool enabled);

	// State getters
	[[nodiscard]] bool isPaused() const { return _paused; }
	[[nodiscard]] bool isMuted() const { return _muted; }
	[[nodiscard]] bool isBuffering() const { return _buffering; }
	[[nodiscard]] bool isShuffle() const { return _shuffle; }
	[[nodiscard]] MpvRepeatMode repeatMode() const { return _repeatMode; }
	[[nodiscard]] double position() const { return _position; }
	[[nodiscard]] double duration() const { return _duration; }
	[[nodiscard]] double speed() const { return _speed; }
	[[nodiscard]] int volume() const { return _volume; }
	[[nodiscard]] double audioDelay() const { return _audioDelay; }
	[[nodiscard]] double subDelay() const { return _subDelay; }
	[[nodiscard]] QString mediaTitle() const { return _mediaTitle; }
	[[nodiscard]] QString currentUrl() const { return _currentUrl; }
	[[nodiscard]] QString videoInfoBadge() const { return _videoInfoBadge; }
	[[nodiscard]] QString shaderPreset() const { return _shaderPreset; }
	[[nodiscard]] int playlistPos() const { return _playlistPos; }
	[[nodiscard]] QVector<MpvPlaylistItem> playlist() const { return _playlist; }
	[[nodiscard]] QVector<MpvTrack> audioTracks() const { return _audioTracks; }
	[[nodiscard]] QVector<MpvTrack> subtitleTracks() const { return _subtitleTracks; }
	[[nodiscard]] QVector<MpvChapter> chapters() const { return _chapters; }
	[[nodiscard]] double abLoopA() const { return _abLoopA; }
	[[nodiscard]] double abLoopB() const { return _abLoopB; }

	// Static M3U/M3U8 parser used by ShowLivestreamPlaylistBox and LBBDSA verification.
	[[nodiscard]] static QVector<MpvPlaylistItem> parseM3uFileOrText(const QString &pathOrText);
	[[nodiscard]] static bool probeLibraryAvailable(QString *resolvedPath = nullptr);
	[[nodiscard]] static QString sanitizeResumeKey(const QString &urlOrPath);

Q_SIGNALS:
	void positionChanged(double seconds);
	void durationChanged(double seconds);
	void pauseChanged(bool paused);
	void bufferingChanged(bool buffering);
	void volumeChanged(int volumePercent);
	void muteChanged(bool muted);
	void speedChanged(double speed);
	void mediaTitleChanged(const QString &title);
	void videoInfoChanged(const QString &badge);
	void playlistChanged(const QVector<Settings::MpvPlaylistItem> &items, int currentIndex);
	void tracksChanged(const QVector<Settings::MpvTrack> &audio, const QVector<Settings::MpvTrack> &subs);
	void chaptersChanged(const QVector<Settings::MpvChapter> &chapters);
	void abLoopChanged(double aSec, double bSec);
	void fileLoaded();
	void playbackEnded(const QString &reason);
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
	void saveResumePosition(const QString &url, double seconds, double duration);
	[[nodiscard]] double loadResumePosition(const QString &url) const;
	void applyShaderPresetInternal(const QString &preset);
	void commandAsync(const QStringList &args);
	void setOptionStr(const char *name, const char *value);
	void setPropertyStr(const char *name, const QString &value);
	[[nodiscard]] QString getPropertyStr(const char *name) const;

	Api *_api = nullptr;
	void *_handle = nullptr; // mpv_handle*
	QString _libraryPath;
	QString _lastError;
	std::atomic<bool> _running{false};
	std::atomic<bool> _initialized{false};
	std::thread _eventThread;

	// Cached options
	QString _vo = u"gpu-next"_q;
	QString _hwdec = u"d3d11va-copy"_q;
	bool _hdrToneMap = true;
	QString _shaderPreset = u"none"_q;
	bool _autoAdvance = true;
	bool _rememberPosition = true;

	// Cached playback state
	bool _paused = false;
	bool _muted = false;
	bool _buffering = false;
	bool _shuffle = false;
	MpvRepeatMode _repeatMode = MpvRepeatMode::Off;
	double _position = 0.0;
	double _duration = 0.0;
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
	QVector<MpvPlaylistItem> _playlist;
	QVector<MpvTrack> _audioTracks;
	QVector<MpvTrack> _subtitleTracks;
	QVector<MpvChapter> _chapters;
	mutable std::mutex _mutex;
};

} // namespace Settings
