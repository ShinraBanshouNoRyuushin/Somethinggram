#include "settings/sections/sg_mpv_player.h"

#include "telestream/tsb_runtime.hpp"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLibrary>
#include <QtCore/QMetaObject>
#include <QtCore/QStandardPaths>
#include <QtCore/QTextStream>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>

#include <algorithm>
#include <cmath>
#include <vector>

namespace Settings {
namespace {

// Minimal canonical libmpv v2 C-API types & constants (ABI-stable across libmpv 2.x).
using mpv_handle = struct mpv_handle;

constexpr int kMpvFormatNone = 0;
constexpr int kMpvFormatString = 1;
constexpr int kMpvFormatFlag = 3;
constexpr int kMpvFormatInt64 = 4;
constexpr int kMpvFormatDouble = 5;

constexpr int kMpvEventNone = 0;
constexpr int kMpvEventShutdown = 1;
constexpr int kMpvEventLogMessage = 2;
constexpr int kMpvEventEndFile = 7;

struct MpvEventLogMessage {
	const char *prefix;
	const char *level;
	const char *text;
	int log_level;
};
constexpr int kMpvEventFileLoaded = 8;
constexpr int kMpvEventPropertyChange = 22;

struct MpvEvent {
	int event_id;
	int error;
	uint64_t reply_userdata;
	void *data;
};

struct MpvEventProperty {
	const char *name;
	int format;
	void *data;
};

struct MpvEventEndFile {
	int reason;
	int error;
	int64_t playlist_entry_id;
	int64_t playlist_insert_id;
	int playlist_insert_num_entries;
};

constexpr uint64_t kObsTimePos = 1;
constexpr uint64_t kObsDuration = 2;
constexpr uint64_t kObsPause = 3;
constexpr uint64_t kObsVolume = 4;
constexpr uint64_t kObsMute = 5;
constexpr uint64_t kObsSpeed = 6;
constexpr uint64_t kObsMediaTitle = 7;
constexpr uint64_t kObsTrackList = 8;
constexpr uint64_t kObsPlaylist = 9;
constexpr uint64_t kObsPlaylistPos = 10;
constexpr uint64_t kObsPausedForCache = 11;
constexpr uint64_t kObsAudioDelay = 12;
constexpr uint64_t kObsSubDelay = 13;
constexpr uint64_t kObsVideoParams = 14;
constexpr uint64_t kObsChapterList = 15;
constexpr uint64_t kObsPath = 16;

QString ResumeStorePath() {
	const auto base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
	QDir().mkpath(base);
	return QDir(base).filePath(u"somethinggram_mpv_resume.json"_q);
}

QString FindCandidateLibraryPath() {
	const auto appDir = QCoreApplication::applicationDirPath();
	const QStringList names = {
		u"libmpv-2.dll"_q,
		u"mpv-2.dll"_q,
		u"libmpv-1.dll"_q,
	};
	const QStringList dirs = {
		appDir,
		QDir(appDir).filePath(u"mpv"_q),
		QDir(appDir).filePath(u"lib"_q),
	};
	for (const auto &d : dirs) {
		for (const auto &n : names) {
			const auto full = QDir(d).filePath(n);
			if (QFileInfo::exists(full)) {
				return full;
			}
		}
	}
	return u"libmpv-2.dll"_q;
}

QString EndFileReasonLabel(int reason) {
	switch (reason) {
	case 0: return u"eof"_q;
	case 2: return u"stop"_q;
	case 3: return u"quit"_q;
	case 4: return u"error"_q;
	case 5: return u"redirect"_q;
	default: return u"unknown"_q;
	}
}

} // namespace

struct SgMpvPlayer::Api {
	QLibrary lib;

	mpv_handle *(*create)() = nullptr;
	int (*initialize)(mpv_handle *) = nullptr;
	void (*terminate_destroy)(mpv_handle *) = nullptr;
	void (*wakeup)(mpv_handle *) = nullptr;
	void (*free)(void *) = nullptr;
	const char *(*error_string)(int) = nullptr;
	int (*set_option)(mpv_handle *, const char *, int, void *) = nullptr;
	int (*set_option_string)(mpv_handle *, const char *, const char *) = nullptr;
	int (*request_log_messages)(mpv_handle *, const char *) = nullptr;
	int (*set_property_string)(mpv_handle *, const char *, const char *) = nullptr;
	char *(*get_property_string)(mpv_handle *, const char *) = nullptr;
	int (*observe_property)(mpv_handle *, uint64_t, const char *, int) = nullptr;
	int (*command_async)(mpv_handle *, uint64_t, const char **) = nullptr;
	MpvEvent *(*wait_event)(mpv_handle *, double) = nullptr;

	template <typename Fn>
	bool resolve(Fn &out, const char *symbol) {
		out = reinterpret_cast<Fn>(lib.resolve(symbol));
		return out != nullptr;
	}

	bool loadAll(const QString &path, QString *errOut) {
		lib.setFileName(path);
		if (!lib.load()) {
			if (errOut) {
				*errOut = lib.errorString();
			}
			return false;
		}
		const bool ok =
			resolve(create, "mpv_create") &&
			resolve(initialize, "mpv_initialize") &&
			resolve(terminate_destroy, "mpv_terminate_destroy") &&
			resolve(wakeup, "mpv_wakeup") &&
			resolve(free, "mpv_free") &&
			resolve(error_string, "mpv_error_string") &&
			resolve(set_option_string, "mpv_set_option_string") &&
			resolve(set_property_string, "mpv_set_property_string") &&
			resolve(get_property_string, "mpv_get_property_string") &&
			resolve(observe_property, "mpv_observe_property") &&
			resolve(command_async, "mpv_command_async") &&
			resolve(wait_event, "mpv_wait_event");
		resolve(set_option, "mpv_set_option");
		resolve(request_log_messages, "mpv_request_log_messages");
		if (!ok && errOut) {
			*errOut = u"libmpv-2.dll loaded, but required C-API symbols are missing."_q;
		}
		return ok;
	}
};

SgMpvPlayer::SgMpvPlayer(QObject *parent)
: QObject(parent)
, _api(new Api()) {
	const auto rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	if (!rs.mpv_vo.empty()) _vo = QString::fromStdString(rs.mpv_vo);
	if (!rs.mpv_hwdec.empty()) _hwdec = QString::fromStdString(rs.mpv_hwdec);
	_hdrToneMap = rs.mpv_hdr_tonemap;
	if (!rs.mpv_shader_preset.empty()) _shaderPreset = QString::fromStdString(rs.mpv_shader_preset);
	_autoAdvance = rs.mpv_auto_advance;
	_rememberPosition = rs.mpv_remember_position;
}

SgMpvPlayer::~SgMpvPlayer() {
	shutdown();
	delete _api;
	_api = nullptr;
}

bool SgMpvPlayer::probeLibraryAvailable(QString *resolvedPath) {
	const auto candidate = FindCandidateLibraryPath();
	QLibrary probe(candidate);
	const bool loaded = probe.load();
	if (loaded) {
		if (resolvedPath) {
			*resolvedPath = probe.fileName();
		}
		probe.unload();
		return true;
	}
	return false;
}

bool SgMpvPlayer::isLibraryAvailable() const {
	return (_api && _api->lib.isLoaded()) || probeLibraryAvailable();
}

QString SgMpvPlayer::libraryPath() const {
	return _libraryPath;
}

QString SgMpvPlayer::lastError() const {
	return _lastError;
}

bool SgMpvPlayer::isInitialized() const {
	return _initialized.load();
}

bool SgMpvPlayer::loadLibrary() {
	if (_api && _api->lib.isLoaded()) {
		return true;
	}
	const auto candidate = FindCandidateLibraryPath();
	QString err;
	if (!_api->loadAll(candidate, &err)) {
		_lastError = err.isEmpty()
			? u"libmpv-2.dll was not found beside Somethinggram.exe."_q
			: err;
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"WARN", "MPV", "Dynamic load failed: " + _lastError.toUtf8().toStdString());
		return false;
	}
	_libraryPath = _api->lib.fileName();
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV", "Loaded libmpv dynamically from: " + _libraryPath.toUtf8().toStdString());
	return true;
}

bool SgMpvPlayer::initialize(quintptr windowId) {
	if (_initialized.load()) {
		return true;
	}
	if (!loadLibrary()) {
		Q_EMIT errorOccurred(_lastError);
		return false;
	}
	auto *ctx = _api->create();
	if (!ctx) {
		_lastError = u"mpv_create() returned null."_q;
		Q_EMIT errorOccurred(_lastError);
		return false;
	}
	_handle = ctx;

	// Attach native Win32 child HWND via canonical 64-bit INT64 wid + D3D11 gpu context
	const QByteArray envVo = qgetenv("SG_MPV_VO").trimmed();
	if (!envVo.isEmpty()) {
		_vo = QString::fromUtf8(envVo);
	}
	if (_vo.isEmpty() || _vo == u"gpu-next"_q) {
		// Default to vo=gpu + d3d11 for 100% reliable Win32 child HWND compositing
		_vo = u"gpu"_q;
	}
	auto configureCtx = [&](mpv_handle *h, const QString &voChoice) {
		_handle = h;
		int64_t widVal = static_cast<int64_t>(windowId);
		if (_api->set_option) {
			_api->set_option(h, "wid", kMpvFormatInt64, &widVal);
		} else {
			setOptionStr("wid", QByteArray::number(static_cast<qulonglong>(windowId)).constData());
		}
		setOptionStr("vo", voChoice.toUtf8().constData());
		setOptionStr("gpu-api", "d3d11");
		setOptionStr("gpu-context", "d3d11");
		setOptionStr("hwdec", _hwdec.toUtf8().constData());
		setOptionStr("keep-open", "yes");
		setOptionStr("idle", "yes");
		setOptionStr("force-window", "yes");
		setOptionStr("osc", "no");
		setOptionStr("osd-bar", "no");
		setOptionStr("input-default-bindings", "no");
		setOptionStr("input-vo-keyboard", "no");
		setOptionStr("volume-max", "200");
		setOptionStr("cache", "yes");
		setOptionStr("demuxer-max-bytes", "268435456");
		setOptionStr("demuxer-max-back-bytes", "67108864");
		setOptionStr("demuxer-lavf-o", "reconnect=1,reconnect_streamed=1,reconnect_delay_max=5");
		setOptionStr("sub-auto", "fuzzy");
		setOptionStr("slang", "en,eng,ja,jpn");
		setOptionStr("alang", "ja,jpn,en,eng");
		setOptionStr("audio-file-auto", "fuzzy");
		setOptionStr("tone-mapping", _hdrToneMap ? "auto" : "clip");
		setOptionStr("target-colorspace-hint", _hdrToneMap ? "yes" : "no");
		setOptionStr("hr-seek", "yes");
		setOptionStr("hr-seek-framedrop", "yes");
		setOptionStr("save-position-on-quit", "no");
		setOptionStr("network-timeout", "30");
		if (_api->request_log_messages) {
			_api->request_log_messages(h, "info");
		}
	};
	configureCtx(ctx, _vo);
	int initRc = _api->initialize(ctx);
	if (initRc < 0 && _vo != u"gpu"_q) {
		_api->terminate_destroy(ctx);
		ctx = _api->create();
		_vo = u"gpu"_q;
		if (ctx) {
			configureCtx(ctx, _vo);
			initRc = _api->initialize(ctx);
		}
	}
	if (initRc < 0) {
		_lastError = QString::fromUtf8(_api->error_string(initRc));
		_api->terminate_destroy(ctx);
		_handle = nullptr;
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"ERROR", "MPV", "mpv_initialize failed: " + _lastError.toUtf8().toStdString());
		Q_EMIT errorOccurred(_lastError);
		return false;
	}

	_api->observe_property(ctx, kObsTimePos, "time-pos", kMpvFormatDouble);
	_api->observe_property(ctx, kObsDuration, "duration", kMpvFormatDouble);
	_api->observe_property(ctx, kObsPause, "pause", kMpvFormatFlag);
	_api->observe_property(ctx, kObsVolume, "volume", kMpvFormatDouble);
	_api->observe_property(ctx, kObsMute, "mute", kMpvFormatFlag);
	_api->observe_property(ctx, kObsSpeed, "speed", kMpvFormatDouble);
	_api->observe_property(ctx, kObsMediaTitle, "media-title", kMpvFormatString);
	_api->observe_property(ctx, kObsTrackList, "track-list", kMpvFormatString);
	_api->observe_property(ctx, kObsPlaylist, "playlist", kMpvFormatString);
	_api->observe_property(ctx, kObsPlaylistPos, "playlist-pos", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPausedForCache, "paused-for-cache", kMpvFormatFlag);
	_api->observe_property(ctx, kObsAudioDelay, "audio-delay", kMpvFormatDouble);
	_api->observe_property(ctx, kObsSubDelay, "sub-delay", kMpvFormatDouble);
	_api->observe_property(ctx, kObsVideoParams, "video-params", kMpvFormatString);
	_api->observe_property(ctx, kObsChapterList, "chapter-list", kMpvFormatString);
	_api->observe_property(ctx, kObsPath, "path", kMpvFormatString);

	applyShaderPresetInternal(_shaderPreset);
	_initialized.store(true);
	startEventThread();
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV", "Initialized libmpv player (vo=" + _vo.toUtf8().toStdString()
		+ ", hwdec=" + _hwdec.toUtf8().toStdString() + ")");
	return true;
}

void SgMpvPlayer::shutdown() {
	if (_rememberPosition && !_currentUrl.isEmpty() && _position > 3.0) {
		saveResumePosition(_currentUrl, _position, _duration);
	}
	stopEventThread();
	if (_handle && _api && _api->terminate_destroy) {
		_api->terminate_destroy(static_cast<mpv_handle*>(_handle));
		_handle = nullptr;
	}
	_initialized.store(false);
}

void SgMpvPlayer::setOptionStr(const char *name, const char *value) {
	if (_handle && _api && _api->set_option_string) {
		_api->set_option_string(static_cast<mpv_handle*>(_handle), name, value);
	}
}

void SgMpvPlayer::setPropertyStr(const char *name, const QString &value) {
	if (_handle && _api && _api->set_property_string) {
		const auto utf8 = value.toUtf8();
		_api->set_property_string(static_cast<mpv_handle*>(_handle), name, utf8.constData());
	}
}

QString SgMpvPlayer::getPropertyStr(const char *name) const {
	if (!_handle || !_api || !_api->get_property_string || !_api->free) {
		return QString();
	}
	char *raw = _api->get_property_string(static_cast<mpv_handle*>(_handle), name);
	if (!raw) {
		return QString();
	}
	const auto out = QString::fromUtf8(raw);
	_api->free(raw);
	return out;
}

void SgMpvPlayer::commandAsync(const QStringList &args) {
	if (!_handle || !_api || !_api->command_async || args.isEmpty()) {
		return;
	}
	std::vector<QByteArray> bufs;
	bufs.reserve(args.size());
	for (const auto &a : args) {
		bufs.push_back(a.toUtf8());
	}
	std::vector<const char*> ptrs;
	ptrs.reserve(bufs.size() + 1);
	for (const auto &b : bufs) {
		ptrs.push_back(b.constData());
	}
	ptrs.push_back(nullptr);
	_api->command_async(static_cast<mpv_handle*>(_handle), 0, ptrs.data());
}

void SgMpvPlayer::startEventThread() {
	if (_running.load()) {
		return;
	}
	_running.store(true);
	_eventThread = std::thread([this] { processEventLoop(); });
}

void SgMpvPlayer::stopEventThread() {
	_running.store(false);
	if (_handle && _api && _api->wakeup) {
		_api->wakeup(static_cast<mpv_handle*>(_handle));
	}
	if (_eventThread.joinable()) {
		_eventThread.join();
	}
}

void SgMpvPlayer::processEventLoop() {
	auto *ctx = static_cast<mpv_handle*>(_handle);
	while (_running.load() && ctx && _api && _api->wait_event) {
		MpvEvent *ev = _api->wait_event(ctx, 0.25);
		if (!ev || ev->event_id == kMpvEventNone) {
			continue;
		}
		if (ev->event_id == kMpvEventShutdown) {
			_running.store(false);
			break;
		}
		if (ev->event_id == kMpvEventLogMessage && ev->data) {
			const auto *lm = static_cast<const MpvEventLogMessage*>(ev->data);
			if (lm->text) {
				std::string msg = lm->text;
				while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r')) msg.pop_back();
				if (!msg.empty()) {
					const std::string lvl = (lm->level && (std::string(lm->level) == "error" || std::string(lm->level) == "fatal")) ? "ERROR"
						: (lm->level && std::string(lm->level) == "warn") ? "WARN" : "DEBUG";
					const std::string pfx = lm->prefix ? std::string(lm->prefix) : std::string("mpv");
					::TeleStream::TeleStreamRuntime::instance().hub().log_module(lvl, "MPV", "[" + pfx + "] " + msg);
				}
			}
			continue;
		}
		if (ev->event_id == kMpvEventFileLoaded) {
			QMetaObject::invokeMethod(this, [this] {
				if (_pendingResumeSec > 2.0 && _duration > 10.0 && _pendingResumeSec < _duration - 5.0) {
					seekAbsolute(_pendingResumeSec);
				}
				_pendingResumeSec = 0.0;
				refreshTrackList();
				refreshPlaylist();
				refreshChapters();
				refreshVideoInfoBadge();
				Q_EMIT fileLoaded();
			}, Qt::QueuedConnection);
			continue;
		}
		if (ev->event_id == kMpvEventEndFile && ev->data) {
			const auto *ef = static_cast<const MpvEventEndFile*>(ev->data);
			const auto reason = EndFileReasonLabel(ef->reason);
			const int err = ef->error;
			const auto errText = (err < 0 && _api->error_string)
				? QString::fromUtf8(_api->error_string(err))
				: QString();
			QMetaObject::invokeMethod(this, [this, reason, errText] {
				if (!errText.isEmpty()) {
					Q_EMIT errorOccurred(errText);
				}
				Q_EMIT playbackEnded(reason);
			}, Qt::QueuedConnection);
			continue;
		}
		if (ev->event_id == kMpvEventPropertyChange && ev->data) {
			const auto *prop = static_cast<const MpvEventProperty*>(ev->data);
			const uint64_t ud = ev->reply_userdata;
			if (!prop->data) {
				continue;
			}
			if (prop->format == kMpvFormatDouble) {
				const double val = *static_cast<const double*>(prop->data);
				QMetaObject::invokeMethod(this, [this, ud, val] {
					switch (ud) {
					case kObsTimePos:
						_position = val;
						Q_EMIT positionChanged(val);
						if (_rememberPosition && !_currentUrl.isEmpty() && std::abs(val - _lastSavedResumeSec) >= 5.0) {
							_lastSavedResumeSec = val;
							saveResumePosition(_currentUrl, val, _duration);
						}
						break;
					case kObsDuration:
						_duration = val;
						Q_EMIT durationChanged(val);
						break;
					case kObsVolume:
						_volume = static_cast<int>(std::lround(val));
						Q_EMIT volumeChanged(_volume);
						break;
					case kObsSpeed:
						_speed = val;
						Q_EMIT speedChanged(val);
						break;
					case kObsAudioDelay:
						_audioDelay = val;
						break;
					case kObsSubDelay:
						_subDelay = val;
						break;
					default:
						break;
					}
				}, Qt::QueuedConnection);
			} else if (prop->format == kMpvFormatFlag) {
				const bool flag = (*static_cast<const int*>(prop->data)) != 0;
				QMetaObject::invokeMethod(this, [this, ud, flag] {
					switch (ud) {
					case kObsPause:
						_paused = flag;
						Q_EMIT pauseChanged(flag);
						break;
					case kObsMute:
						_muted = flag;
						Q_EMIT muteChanged(flag);
						break;
					case kObsPausedForCache:
						_buffering = flag;
						Q_EMIT bufferingChanged(flag);
						break;
					default:
						break;
					}
				}, Qt::QueuedConnection);
			} else if (prop->format == kMpvFormatInt64) {
				const int64_t val = *static_cast<const int64_t*>(prop->data);
				QMetaObject::invokeMethod(this, [this, ud, val] {
					if (ud == kObsPlaylistPos) {
						_playlistPos = static_cast<int>(val);
						refreshPlaylist();
					}
				}, Qt::QueuedConnection);
			} else if (prop->format == kMpvFormatString) {
				const char *raw = *static_cast<const char* const*>(prop->data);
				const auto str = raw ? QString::fromUtf8(raw) : QString();
				QMetaObject::invokeMethod(this, [this, ud, str] {
					switch (ud) {
					case kObsMediaTitle:
						_mediaTitle = str;
						Q_EMIT mediaTitleChanged(str);
						break;
					case kObsPath:
						_currentUrl = str;
						break;
					case kObsTrackList:
						refreshTrackList();
						break;
					case kObsPlaylist:
						refreshPlaylist();
						break;
					case kObsChapterList:
						refreshChapters();
						break;
					case kObsVideoParams:
						refreshVideoInfoBadge();
						break;
					default:
						break;
					}
				}, Qt::QueuedConnection);
			}
		}
	}
}

void SgMpvPlayer::openUrl(const QString &url, const QString &title, bool resumeIfSaved) {
	if (url.isEmpty()) {
		return;
	}
	_currentUrl = url;
	_pendingResumeSec = (resumeIfSaved && _rememberPosition) ? loadResumePosition(url) : 0.0;
	_lastSavedResumeSec = 0.0;
	if (!title.isEmpty()) {
		_mediaTitle = title;
		Q_EMIT mediaTitleChanged(title);
	}
	_playlist = { MpvPlaylistItem{ url, title.isEmpty() ? QFileInfo(QUrl(url).path()).fileName() : title, true, true } };
	_playlistPos = 0;
	Q_EMIT playlistChanged(_playlist, 0);
	if (_initialized.load()) {
		commandAsync({ u"loadfile"_q, url, u"replace"_q });
		setPaused(false);
	}
}

void SgMpvPlayer::openPlaylistUrl(const QString &playlistUrlOrLocalPath, bool autoPlay) {
	if (playlistUrlOrLocalPath.isEmpty()) {
		return;
	}
	const auto parsed = parseM3uFileOrText(playlistUrlOrLocalPath);
	if (!parsed.isEmpty()) {
		openPlaylistEntries(parsed, 0);
		if (!autoPlay) {
			setPaused(true);
		}
		return;
	}
	if (_initialized.load()) {
		commandAsync({ u"loadlist"_q, playlistUrlOrLocalPath, u"replace"_q });
		setPaused(!autoPlay);
	}
}

void SgMpvPlayer::openPlaylistEntries(const QVector<MpvPlaylistItem> &entries, int startIndex) {
	if (entries.isEmpty()) {
		return;
	}
	_playlist = entries;
	const int idx = std::clamp(startIndex, 0, int(entries.size()) - 1);
	for (int i = 0; i < _playlist.size(); ++i) {
		_playlist[i].current = (i == idx);
		_playlist[i].playing = (i == idx);
	}
	_playlistPos = idx;
	_currentUrl = _playlist[idx].url;
	_mediaTitle = _playlist[idx].title;
	Q_EMIT mediaTitleChanged(_mediaTitle);
	Q_EMIT playlistChanged(_playlist, idx);

	if (!_initialized.load()) {
		return;
	}
	_pendingResumeSec = _rememberPosition ? loadResumePosition(_playlist[idx].url) : 0.0;
	commandAsync({ u"loadfile"_q, _playlist[idx].url, u"replace"_q });
	for (int i = 0; i < _playlist.size(); ++i) {
		if (i == idx) {
			continue;
		}
		commandAsync({ u"loadfile"_q, _playlist[i].url, u"append"_q });
	}
	if (idx > 0) {
		// Ensure exact order by moving the start item back into its original index.
		commandAsync({ u"playlist-move"_q, u"0"_q, QString::number(idx + 1) });
	}
	setPaused(false);
}

void SgMpvPlayer::playlistAdd(const QString &url, const QString &title, bool appendPlay) {
	if (url.isEmpty()) {
		return;
	}
	_playlist.append(MpvPlaylistItem{ url, title.isEmpty() ? QFileInfo(QUrl(url).path()).fileName() : title, false, false });
	Q_EMIT playlistChanged(_playlist, _playlistPos);
	if (_initialized.load()) {
		commandAsync({ u"loadfile"_q, url, appendPlay ? u"append-play"_q : u"append"_q });
	}
}

void SgMpvPlayer::playlistRemove(int index) {
	if (index < 0 || index >= _playlist.size()) {
		return;
	}
	_playlist.removeAt(index);
	if (_initialized.load()) {
		commandAsync({ u"playlist-remove"_q, QString::number(index) });
	}
	Q_EMIT playlistChanged(_playlist, _playlistPos);
}

void SgMpvPlayer::playlistMove(int fromIndex, int toIndex) {
	if (fromIndex < 0 || fromIndex >= _playlist.size()
		|| toIndex < 0 || toIndex >= _playlist.size()
		|| fromIndex == toIndex) {
		return;
	}
	const auto item = _playlist.takeAt(fromIndex);
	_playlist.insert(toIndex, item);
	if (_initialized.load()) {
		const int mpvTarget = (toIndex > fromIndex) ? (toIndex + 1) : toIndex;
		commandAsync({ u"playlist-move"_q, QString::number(fromIndex), QString::number(mpvTarget) });
	}
	Q_EMIT playlistChanged(_playlist, _playlistPos);
}

void SgMpvPlayer::playlistPlayIndex(int index) {
	if (index < 0 || index >= _playlist.size()) {
		return;
	}
	_playlistPos = index;
	_currentUrl = _playlist[index].url;
	_mediaTitle = _playlist[index].title;
	Q_EMIT mediaTitleChanged(_mediaTitle);
	if (_initialized.load()) {
		setPropertyStr("playlist-pos", QString::number(index));
		setPaused(false);
	}
	Q_EMIT playlistChanged(_playlist, index);
}

void SgMpvPlayer::playlistNext() {
	if (_initialized.load()) {
		commandAsync({ u"playlist-next"_q, u"weak"_q });
	}
}

void SgMpvPlayer::playlistPrev() {
	if (_initialized.load()) {
		commandAsync({ u"playlist-prev"_q, u"weak"_q });
	}
}

void SgMpvPlayer::playlistClear() {
	_playlist.clear();
	_playlistPos = -1;
	if (_initialized.load()) {
		commandAsync({ u"playlist-clear"_q });
	}
	Q_EMIT playlistChanged(_playlist, -1);
}

void SgMpvPlayer::setShuffle(bool enabled) {
	_shuffle = enabled;
	if (_initialized.load()) {
		commandAsync({ enabled ? u"playlist-shuffle"_q : u"playlist-unshuffle"_q });
	}
}

void SgMpvPlayer::setRepeatMode(MpvRepeatMode mode) {
	_repeatMode = mode;
	if (!_initialized.load()) {
		return;
	}
	switch (mode) {
	case MpvRepeatMode::Off:
		setPropertyStr("loop-playlist", u"no"_q);
		setPropertyStr("loop-file", u"no"_q);
		break;
	case MpvRepeatMode::All:
		setPropertyStr("loop-file", u"no"_q);
		setPropertyStr("loop-playlist", u"inf"_q);
		break;
	case MpvRepeatMode::One:
		setPropertyStr("loop-playlist", u"no"_q);
		setPropertyStr("loop-file", u"inf"_q);
		break;
	}
}

void SgMpvPlayer::togglePause() {
	setPaused(!_paused);
}

void SgMpvPlayer::setPaused(bool paused) {
	_paused = paused;
	if (_initialized.load()) {
		setPropertyStr("pause", paused ? u"yes"_q : u"no"_q);
	}
	Q_EMIT pauseChanged(paused);
}

void SgMpvPlayer::stop() {
	if (_initialized.load()) {
		commandAsync({ u"stop"_q });
	}
}

void SgMpvPlayer::seekAbsolute(double seconds) {
	if (_initialized.load()) {
		commandAsync({ u"seek"_q, QString::number(std::max(0.0, seconds), 'f', 2), u"absolute"_q });
	}
}

void SgMpvPlayer::seekRelative(double deltaSeconds) {
	if (_initialized.load()) {
		commandAsync({ u"seek"_q, QString::number(deltaSeconds, 'f', 2), u"relative"_q });
	}
}

void SgMpvPlayer::frameStep() {
	if (_initialized.load()) {
		commandAsync({ u"frame-step"_q });
	}
}

void SgMpvPlayer::frameBackStep() {
	if (_initialized.load()) {
		commandAsync({ u"frame-back-step"_q });
	}
}

void SgMpvPlayer::setSpeed(double speed) {
	const double clamped = std::clamp(speed, 0.25, 4.0);
	_speed = clamped;
	if (_initialized.load()) {
		setPropertyStr("speed", QString::number(clamped, 'f', 2));
	}
	Q_EMIT speedChanged(clamped);
}

void SgMpvPlayer::setVolume(int volumePercent) {
	const int clamped = std::clamp(volumePercent, 0, 200);
	_volume = clamped;
	if (_initialized.load()) {
		setPropertyStr("volume", QString::number(clamped));
	}
	Q_EMIT volumeChanged(clamped);
}

void SgMpvPlayer::setMute(bool muted) {
	_muted = muted;
	if (_initialized.load()) {
		setPropertyStr("mute", muted ? u"yes"_q : u"no"_q);
	}
	Q_EMIT muteChanged(muted);
}

void SgMpvPlayer::setAudioTrack(int64_t trackId) {
	if (_initialized.load()) {
		setPropertyStr("aid", trackId <= 0 ? u"no"_q : QString::number(trackId));
	}
}

void SgMpvPlayer::setSubtitleTrack(int64_t trackId) {
	if (_initialized.load()) {
		setPropertyStr("sid", trackId <= 0 ? u"no"_q : QString::number(trackId));
	}
}

void SgMpvPlayer::loadExternalSubtitle(const QString &filePath) {
	if (_initialized.load() && !filePath.isEmpty()) {
		commandAsync({ u"sub-add"_q, filePath, u"select"_q });
	}
}

void SgMpvPlayer::cycleAudioTrack() {
	if (_initialized.load()) {
		commandAsync({ u"cycle"_q, u"audio"_q });
	}
}

void SgMpvPlayer::cycleSubtitleTrack() {
	if (_initialized.load()) {
		commandAsync({ u"cycle"_q, u"sub"_q });
	}
}

void SgMpvPlayer::setAudioDelay(double seconds) {
	_audioDelay = seconds;
	if (_initialized.load()) {
		setPropertyStr("audio-delay", QString::number(seconds, 'f', 3));
	}
}

void SgMpvPlayer::setSubDelay(double seconds) {
	_subDelay = seconds;
	if (_initialized.load()) {
		setPropertyStr("sub-delay", QString::number(seconds, 'f', 3));
	}
}

void SgMpvPlayer::toggleABLoop() {
	if (_abLoopA < 0.0) {
		_abLoopA = _position;
		if (_initialized.load()) {
			setPropertyStr("ab-loop-a", QString::number(_abLoopA, 'f', 2));
		}
	} else if (_abLoopB < 0.0) {
		_abLoopB = std::max(_position, _abLoopA + 0.5);
		if (_initialized.load()) {
			setPropertyStr("ab-loop-b", QString::number(_abLoopB, 'f', 2));
		}
	} else {
		clearABLoop();
		return;
	}
	Q_EMIT abLoopChanged(_abLoopA, _abLoopB);
}

void SgMpvPlayer::clearABLoop() {
	_abLoopA = -1.0;
	_abLoopB = -1.0;
	if (_initialized.load()) {
		setPropertyStr("ab-loop-a", u"no"_q);
		setPropertyStr("ab-loop-b", u"no"_q);
	}
	Q_EMIT abLoopChanged(-1.0, -1.0);
}

void SgMpvPlayer::setVo(const QString &vo) {
	_vo = vo;
	if (_initialized.load()) {
		setPropertyStr("vo", vo);
	}
}

void SgMpvPlayer::setHwdec(const QString &hwdec) {
	_hwdec = hwdec;
	if (_initialized.load()) {
		setPropertyStr("hwdec", hwdec);
	}
}

void SgMpvPlayer::setHdrToneMapping(bool enabled) {
	_hdrToneMap = enabled;
	if (_initialized.load()) {
		setPropertyStr("tone-mapping", enabled ? u"auto"_q : u"clip"_q);
		setPropertyStr("target-colorspace-hint", enabled ? u"yes"_q : u"no"_q);
	}
}

void SgMpvPlayer::setShaderPreset(const QString &preset) {
	_shaderPreset = preset;
	if (_initialized.load()) {
		applyShaderPresetInternal(preset);
	}
}

void SgMpvPlayer::applyShaderPresetInternal(const QString &preset) {
	if (preset == u"deband"_q) {
		setPropertyStr("deband", u"yes"_q);
		setPropertyStr("glsl-shaders", QString());
		return;
	}
	setPropertyStr("deband", u"no"_q);
	const auto shadersDir = QDir(QCoreApplication::applicationDirPath()).filePath(u"shaders"_q);
	if (preset == u"anime4k-fast"_q && QFileInfo::exists(QDir(shadersDir).filePath(u"Anime4K_Clamp_Highlights.glsl"_q))) {
		setPropertyStr("glsl-shaders", QDir(shadersDir).filePath(u"Anime4K_Restore_CNN_M.glsl"_q));
	} else if (preset == u"anime4k-hq"_q && QFileInfo::exists(QDir(shadersDir).filePath(u"Anime4K_Upscale_CNN_x2_VL.glsl"_q))) {
		setPropertyStr("glsl-shaders", QDir(shadersDir).filePath(u"Anime4K_Upscale_CNN_x2_VL.glsl"_q));
	} else {
		setPropertyStr("glsl-shaders", QString());
	}
}

void SgMpvPlayer::setAutoAdvance(bool enabled) {
	_autoAdvance = enabled;
	if (_initialized.load()) {
		setPropertyStr("keep-open", enabled ? u"no"_q : u"yes"_q);
	}
}

void SgMpvPlayer::setRememberPosition(bool enabled) {
	_rememberPosition = enabled;
}

void SgMpvPlayer::refreshTrackList() {
	const auto jsonStr = getPropertyStr("track-list");
	if (jsonStr.isEmpty()) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(jsonStr.toUtf8());
	if (!doc.isArray()) {
		return;
	}
	QVector<MpvTrack> audio;
	QVector<MpvTrack> subs;
	for (const auto &v : doc.array()) {
		const auto o = v.toObject();
		MpvTrack t;
		t.id = o.value(u"id"_q).toInteger();
		t.type = o.value(u"type"_q).toString();
		t.title = o.value(u"title"_q).toString();
		t.lang = o.value(u"lang"_q).toString();
		t.codec = o.value(u"codec"_q).toString();
		t.selected = o.value(u"selected"_q).toBool();
		t.external = o.value(u"external"_q).toBool();
		if (t.type == u"audio"_q) {
			audio.append(t);
		} else if (t.type == u"sub"_q) {
			subs.append(t);
		}
	}
	_audioTracks = audio;
	_subtitleTracks = subs;
	Q_EMIT tracksChanged(audio, subs);
}

void SgMpvPlayer::refreshPlaylist() {
	const auto jsonStr = getPropertyStr("playlist");
	if (jsonStr.isEmpty()) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(jsonStr.toUtf8());
	if (!doc.isArray()) {
		return;
	}
	QVector<MpvPlaylistItem> items;
	int curIdx = -1;
	int idx = 0;
	for (const auto &v : doc.array()) {
		const auto o = v.toObject();
		MpvPlaylistItem item;
		item.url = o.value(u"filename"_q).toString();
		item.title = o.value(u"title"_q).toString();
		if (item.title.isEmpty()) {
			const auto base = QFileInfo(QUrl(item.url).path()).fileName();
			item.title = base.isEmpty() ? item.url : base;
		}
		item.current = o.value(u"current"_q).toBool();
		item.playing = o.value(u"playing"_q).toBool();
		if (item.current) {
			curIdx = idx;
		}
		items.append(item);
		++idx;
	}
	if (!items.isEmpty()) {
		_playlist = items;
		_playlistPos = curIdx;
		Q_EMIT playlistChanged(_playlist, curIdx);
	}
}

void SgMpvPlayer::refreshChapters() {
	const auto jsonStr = getPropertyStr("chapter-list");
	if (jsonStr.isEmpty()) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(jsonStr.toUtf8());
	if (!doc.isArray()) {
		return;
	}
	QVector<MpvChapter> chs;
	int i = 0;
	for (const auto &v : doc.array()) {
		const auto o = v.toObject();
		MpvChapter ch;
		ch.index = i++;
		ch.title = o.value(u"title"_q).toString();
		ch.timeSec = o.value(u"time"_q).toDouble();
		chs.append(ch);
	}
	_chapters = chs;
	Q_EMIT chaptersChanged(chs);
}

void SgMpvPlayer::refreshVideoInfoBadge() {
	const auto jsonStr = getPropertyStr("video-params");
	if (jsonStr.isEmpty()) {
		return;
	}
	const auto o = QJsonDocument::fromJson(jsonStr.toUtf8()).object();
	const int w = o.value(u"w"_q).toInt();
	const int h = o.value(u"h"_q).toInt();
	const auto prim = o.value(u"primaries"_q).toString();
	const auto codec = getPropertyStr("video-codec").split(QLatin1Char(' ')).value(0).toUpper();
	QStringList parts;
	if (w > 0 && h > 0) parts.append(QString("%1x%2").arg(w).arg(h));
	if (!codec.isEmpty()) parts.append(codec);
	if (prim.contains(u"2020"_q)) parts.append(u"HDR"_q);
	_videoInfoBadge = parts.join(u" · "_q);
	Q_EMIT videoInfoChanged(_videoInfoBadge);
}

QString SgMpvPlayer::sanitizeResumeKey(const QString &urlOrPath) {
	// Strip ephemeral loopback token query parameter so resume keys stay stable & leak-free.
	const QUrl u(urlOrPath);
	if (!u.scheme().isEmpty() && u.hasQuery()) {
		QUrl clean = u;
		QUrlQuery q(u);
		q.removeAllQueryItems(u"token"_q);
		clean.setQuery(q);
		return clean.toString();
	}
	return urlOrPath;
}

void SgMpvPlayer::saveResumePosition(const QString &url, double seconds, double duration) {
	if (url.isEmpty() || seconds < 3.0) {
		return;
	}
	const auto key = sanitizeResumeKey(url);
	QFile rf(ResumeStorePath());
	QJsonObject root;
	if (rf.open(QIODevice::ReadOnly)) {
		root = QJsonDocument::fromJson(rf.readAll()).object();
		rf.close();
	}
	if (duration > 10.0 && seconds >= duration - 10.0) {
		root.remove(key); // Finished watching
	} else {
		root.insert(key, seconds);
	}
	if (rf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		rf.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
		rf.close();
	}
}

double SgMpvPlayer::loadResumePosition(const QString &url) const {
	if (url.isEmpty()) {
		return 0.0;
	}
	QFile rf(ResumeStorePath());
	if (!rf.open(QIODevice::ReadOnly)) {
		return 0.0;
	}
	const auto root = QJsonDocument::fromJson(rf.readAll()).object();
	return root.value(sanitizeResumeKey(url)).toDouble(0.0);
}

QVector<MpvPlaylistItem> SgMpvPlayer::parseM3uFileOrText(const QString &pathOrText) {
	QString content;
	if (QFileInfo::exists(pathOrText)) {
		QFile f(pathOrText);
		if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
			return {};
		}
		content = QString::fromUtf8(f.readAll());
	} else if (pathOrText.contains(u"#EXTM3U"_q) || pathOrText.contains(u"\n"_q)) {
		content = pathOrText;
	} else {
		return {};
	}

	QVector<MpvPlaylistItem> out;
	QString pendingTitle;
	const auto lines = content.split(QLatin1Char('\n'));
	for (const auto &rawLine : lines) {
		const auto line = rawLine.trimmed();
		if (line.isEmpty()) {
			continue;
		}
		if (line.startsWith(u"#EXTINF:"_q)) {
			const int comma = line.indexOf(QLatin1Char(','));
			pendingTitle = (comma >= 0) ? line.mid(comma + 1).trimmed() : QString();
			continue;
		}
		if (line.startsWith(QLatin1Char('#'))) {
			continue;
		}
		MpvPlaylistItem item;
		item.url = line;
		item.title = pendingTitle.isEmpty()
			? QFileInfo(QUrl(line).path()).fileName()
			: pendingTitle;
		if (item.title.isEmpty()) {
			item.title = QString("Item %1").arg(out.size() + 1);
		}
		out.append(item);
		pendingTitle.clear();
	}
	return out;
}

} // namespace Settings
