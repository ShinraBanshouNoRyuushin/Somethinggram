#include "settings/sections/sg_mpv_player.h"

#include "telestream/tsb_runtime.hpp"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QProcess>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonArray>
#include <QtCore/QStandardPaths>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLibrary>
#include "crl/crl_on_main.h"
#include <QtCore/QStandardPaths>
#include <QtCore/QTextStream>
#include "base/call_delayed.h"
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>

#include <algorithm>
#include <cmath>
#include <deque>
#include <unordered_map>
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
constexpr int kMpvFormatNode = 6;
constexpr int kMpvFormatNodeArray = 7;
constexpr int kMpvFormatNodeMap = 8;

struct MpvNodeList;
struct MpvNode {
	union {
		char *string;
		int flag;
		int64_t int64;
		double double_;
		MpvNodeList *list;
		void *ba;
	} u;
	int format;
};

struct MpvNodeList {
	int num;
	MpvNode *values;
	char **keys;
};

constexpr int kMpvEventNone = 0;
constexpr int kMpvEventShutdown = 1;
constexpr int kMpvEventLogMessage = 2;
constexpr int kMpvEventEndFile = 7;
constexpr int kMpvEventFileLoaded = 8;
constexpr int kMpvEventSeek = 20;
constexpr int kMpvEventPlaybackRestart = 21;
constexpr int kMpvEventPropertyChange = 22;

struct MpvEventLogMessage {
	const char *prefix;
	const char *level;
	const char *text;
	int log_level;
};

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


// Canonical libmpv render API types (ABI-stable across libmpv 2.x — ANGLE OpenGL ES & SW thumbnailer)
using mpv_render_context = struct mpv_render_context;
constexpr int kMpvRenderParamInvalid = 0;
constexpr int kMpvRenderParamApiType = 1;
constexpr int kMpvRenderParamOpenGlInitParams = 2;
constexpr int kMpvRenderParamOpenGlFbo = 3;
constexpr int kMpvRenderParamFlipY = 4;
constexpr int kMpvRenderParamSwSize = 17;
constexpr int kMpvRenderParamSwFormat = 18;
constexpr int kMpvRenderParamSwStride = 19;
constexpr int kMpvRenderParamSwPointer = 20;

struct MpvRenderParam {
	int type;
	void *data;
};

struct MpvOpenGlInitParams {
	void *(*get_proc_address)(void *ctx, const char *name);
	void *get_proc_address_ctx;
};

struct MpvOpenGlFbo {
	int fbo;
	int w;
	int h;
	int internal_format;
};

constexpr uint64_t kObsTimePos = 1;
constexpr uint64_t kObsDuration = 2;
constexpr uint64_t kObsPause = 3;
constexpr uint64_t kObsVolume = 4;
constexpr uint64_t kObsMute = 5;
constexpr uint64_t kObsSpeed = 6;
constexpr uint64_t kObsMediaTitle = 7;
constexpr uint64_t kObsTrackListCount = 8;
constexpr uint64_t kObsPlaylistCount = 9;
constexpr uint64_t kObsPlaylistPos = 10;
constexpr uint64_t kObsPausedForCache = 11;
constexpr uint64_t kObsAudioDelay = 12;
constexpr uint64_t kObsSubDelay = 13;
constexpr uint64_t kObsVideoParamsW = 14;
constexpr uint64_t kObsChapterListCount = 15;
constexpr uint64_t kObsPath = 16;
constexpr uint64_t kObsChapter = 17;
constexpr uint64_t kObsAid = 18;
constexpr uint64_t kObsSid = 19;
constexpr uint64_t kObsVid = 20;
constexpr uint64_t kObsCacheTime = 21;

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

QString ExtractLeafFilename(const QString &urlOrPath) {
	const QUrl u(urlOrPath);
	const QString pathPart = (!u.scheme().isEmpty() && u.scheme() != u"file"_q && u.scheme().size() > 1)
		? u.path()
		: (u.isLocalFile() ? u.toLocalFile() : urlOrPath);
	const QString leaf = QFileInfo(pathPart).fileName();
	return leaf.isEmpty() ? urlOrPath : leaf;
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
	int (*get_property)(mpv_handle *, const char *, int, void *) = nullptr;
	void (*free_node_contents)(MpvNode *) = nullptr;
	int (*observe_property)(mpv_handle *, uint64_t, const char *, int) = nullptr;
	int (*command_async)(mpv_handle *, uint64_t, const char **) = nullptr;
	MpvEvent *(*wait_event)(mpv_handle *, double) = nullptr;
	int (*render_context_create)(mpv_render_context **, mpv_handle *, MpvRenderParam *) = nullptr;
	void (*render_context_set_update_callback)(mpv_render_context *, void (*)(void *), void *) = nullptr;
	uint64_t (*render_context_update)(mpv_render_context *) = nullptr;
	int (*render_context_render)(mpv_render_context *, MpvRenderParam *) = nullptr;
	void (*render_context_report_swap)(mpv_render_context *) = nullptr;
	void (*render_context_free)(mpv_render_context *) = nullptr;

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
		resolve(get_property, "mpv_get_property");
		resolve(free_node_contents, "mpv_free_node_contents");
		resolve(render_context_create, "mpv_render_context_create");
		resolve(render_context_set_update_callback, "mpv_render_context_set_update_callback");
		resolve(render_context_update, "mpv_render_context_update");
		resolve(render_context_render, "mpv_render_context_render");
		resolve(render_context_report_swap, "mpv_render_context_report_swap");
		resolve(render_context_free, "mpv_render_context_free");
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
	_autoPlayOnPlaylist = rs.mpv_autoplay_on_playlist;
	_fastSeekKeyframes = rs.mpv_fast_seek_keyframes;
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

QString SgMpvPlayer::sanitizeDisplayTitle(const QString &caption, const QString &fallbackUrlOrName) {
	const QString leaf = fallbackUrlOrName.isEmpty() ? QString() : ExtractLeafFilename(fallbackUrlOrName);
	const auto cleaned = ::TeleStream::TeleStreamRuntime::sanitizePlaylistDisplayName(
		caption.toUtf8().toStdString(),
		leaf.toUtf8().toStdString());
	return QString::fromUtf8(cleaned.data(), int(cleaned.size()));
}

void SgMpvPlayer::rememberSanitizedTitle(const QString &url, const QString &title) {
	if (url.isEmpty() || title.isEmpty()) {
		return;
	}
	_sanitizedTitlesByUrl.insert(url, title);
	const auto key = sanitizeResumeKey(url);
	if (!key.isEmpty()) {
		_sanitizedTitlesByUrl.insert(key, title);
	}
}

QString SgMpvPlayer::lookupSanitizedTitle(const QString &url) const {
	if (url.isEmpty()) {
		return QString();
	}
	auto it = _sanitizedTitlesByUrl.constFind(url);
	if (it != _sanitizedTitlesByUrl.constEnd() && !it.value().isEmpty()) {
		return it.value();
	}
	const auto key = sanitizeResumeKey(url);
	it = _sanitizedTitlesByUrl.constFind(key);
	if (it != _sanitizedTitlesByUrl.constEnd() && !it.value().isEmpty()) {
		return it.value();
	}
	return QString();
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


void SgMpvPlayer::freeAngleRenderContext() {
	if (_renderCtx && _api && _api->render_context_free) {
		if (_api->render_context_set_update_callback) {
			_api->render_context_set_update_callback(
				static_cast<mpv_render_context*>(_renderCtx), nullptr, nullptr);
		}
		_api->render_context_free(static_cast<mpv_render_context*>(_renderCtx));
	}
	_renderCtx = nullptr;
	_onAngleFrameUpdate = nullptr;
}

bool SgMpvPlayer::initializeAngleGl(
		AngleGetProcAddressFn getProcAddr,
		void *getProcCtx,
		std::function<void()> onFrameUpdate) {
	if (_initialized.load() && _renderCtx != nullptr) {
		return true;
	}
	if (!loadLibrary()) {
		Q_EMIT errorOccurred(_lastError);
		return false;
	}
	if (!_api->render_context_create || !_api->render_context_render || !_api->render_context_free) {
		_lastError = u"libmpv-2.dll is missing mpv_render_context OpenGL symbols."_q;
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
	const auto rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	setOptionStr("vo", "libmpv");
	setOptionStr("gpu-hwdec-interop", "auto");
	setOptionStr("hwdec", "auto-copy");
	setOptionStr("hwdec-codecs", "all");
	setOptionStr("keep-open", _autoAdvance ? "yes" : "always");
	setOptionStr("idle", "yes");
	setOptionStr("osc", "no");
	setOptionStr("osd-level", "1");
	setOptionStr("osd-bar", "no");
	setOptionStr("osd-duration", "1600");
	setOptionStr("input-default-bindings", "no");
	setOptionStr("input-vo-keyboard", "no");
	setOptionStr("input-cursor", "no");
	setOptionStr("cursor-autohide", "no");
	setOptionStr("volume-max", "200");
	setOptionStr("cache", "yes");
	setOptionStr("demuxer-max-bytes", "268435456");
	setOptionStr("demuxer-max-back-bytes", "134217728");
	setOptionStr("demuxer-lavf-o", "reconnect=1,reconnect_streamed=1,reconnect_at_eof=1,reconnect_delay_max=5");
	setOptionStr("stream-lavf-o", "reconnect=1,reconnect_streamed=1,reconnect_at_eof=1,reconnect_delay_max=5");
	setOptionStr("force-seekable", "yes");
	setOptionStr("sub-auto", "fuzzy");
	setOptionStr("slang", "en,eng,ja,jpn");
	setOptionStr("alang", "ja,jpn,en,eng");
	setOptionStr("audio-file-auto", "fuzzy");
	setOptionStr("tone-mapping", _hdrToneMap ? "auto" : "clip");
	setOptionStr("demuxer-seekable-cache", "yes");
	setOptionStr("cache-pause-initial", "no");
	setOptionStr("demuxer-readahead-secs", "60");
	setOptionStr("hr-seek", _fastSeekKeyframes ? "default" : "yes");
	setOptionStr("hr-seek-framedrop", "yes");
	setOptionStr("save-position-on-quit", "no");
	setOptionStr("network-timeout", "30");
	for (const auto &[k, v] : rs.mpv_custom_options) {
		if (!k.empty() && k != "vo" && k != "wid") {
			setOptionStr(k.c_str(), v.c_str());
		}
	}
	if (_api->request_log_messages) {
		_api->request_log_messages(ctx, "info");
	}
	const int initRc = _api->initialize(ctx);
	if (initRc < 0) {
		const char *err = _api->error_string(initRc);
		_lastError = u"mpv_initialize(ANGLE) failed: %1"_q.arg(QString::fromUtf8(err ? err : "unknown"));
		_api->terminate_destroy(ctx);
		_handle = nullptr;
		Q_EMIT errorOccurred(_lastError);
		return false;
	}

	MpvOpenGlInitParams glInit{ getProcAddr, getProcCtx };
	MpvRenderParam params[] = {
		{ kMpvRenderParamApiType, const_cast<char*>("opengl") },
		{ kMpvRenderParamOpenGlInitParams, &glInit },
		{ kMpvRenderParamInvalid, nullptr },
	};
	mpv_render_context *rctx = nullptr;
	const int rrc = _api->render_context_create(&rctx, ctx, params);
	if (rrc < 0 || !rctx) {
		const char *err = _api->error_string(rrc);
		_lastError = u"mpv_render_context_create(ANGLE OpenGL) failed: %1"_q.arg(QString::fromUtf8(err ? err : "unknown"));
		_api->terminate_destroy(ctx);
		_handle = nullptr;
		Q_EMIT errorOccurred(_lastError);
		return false;
	}
	_renderCtx = rctx;
	_onAngleFrameUpdate = std::move(onFrameUpdate);
	if (_api->render_context_set_update_callback) {
		_api->render_context_set_update_callback(
			rctx,
			[](void *cbCtx) {
				auto *self = static_cast<SgMpvPlayer*>(cbCtx);
				if (self && self->_onAngleFrameUpdate) {
					self->_onAngleFrameUpdate();
				}
			},
			this);
	}

	_api->observe_property(ctx, kObsTimePos, "time-pos", kMpvFormatDouble);
	_api->observe_property(ctx, kObsDuration, "duration", kMpvFormatDouble);
	_api->observe_property(ctx, kObsPause, "pause", kMpvFormatFlag);
	_api->observe_property(ctx, kObsVolume, "volume", kMpvFormatInt64);
	_api->observe_property(ctx, kObsMute, "mute", kMpvFormatFlag);
	_api->observe_property(ctx, kObsSpeed, "speed", kMpvFormatDouble);
	_api->observe_property(ctx, kObsMediaTitle, "media-title", kMpvFormatString);
	_api->observe_property(ctx, kObsTrackListCount, "track-list/count", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPlaylistCount, "playlist-count", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPlaylistPos, "playlist-pos", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPausedForCache, "paused-for-cache", kMpvFormatFlag);
	_api->observe_property(ctx, kObsAudioDelay, "audio-delay", kMpvFormatDouble);
	_api->observe_property(ctx, kObsSubDelay, "sub-delay", kMpvFormatDouble);
	_api->observe_property(ctx, kObsVideoParamsW, "video-params/w", kMpvFormatInt64);
	_api->observe_property(ctx, kObsChapterListCount, "chapter-list/count", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPath, "path", kMpvFormatString);
	_api->observe_property(ctx, kObsChapter, "chapter", kMpvFormatInt64);
	_api->observe_property(ctx, kObsAid, "aid", kMpvFormatInt64);
	_api->observe_property(ctx, kObsSid, "sid", kMpvFormatInt64);
	_api->observe_property(ctx, kObsVid, "vid", kMpvFormatInt64);
	_api->observe_property(ctx, kObsCacheTime, "demuxer-cache-time", kMpvFormatDouble);

	_initialized.store(true);
	startEventThread();
	if (!_shaderPreset.isEmpty() && _shaderPreset != u"none"_q) {
		applyShaderPresetInternal(_shaderPreset);
	}
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV", "Initialized libmpv via Telegram native ANGLE OpenGL ES FBO (vo=libmpv, 4x MSAA)");
	return true;
}

void SgMpvPlayer::renderAngleFrame(int fboId, int widthPx, int heightPx) {
	if (!_renderCtx || !_api || !_api->render_context_render || widthPx <= 0 || heightPx <= 0) {
		return;
	}
	if (_api->render_context_update) {
		_api->render_context_update(static_cast<mpv_render_context*>(_renderCtx));
	}
	MpvOpenGlFbo fbo{ fboId, widthPx, heightPx, 0 };
	int flipY = 1;
	MpvRenderParam params[] = {
		{ kMpvRenderParamOpenGlFbo, &fbo },
		{ kMpvRenderParamFlipY, &flipY },
		{ kMpvRenderParamInvalid, nullptr },
	};
	_api->render_context_render(static_cast<mpv_render_context*>(_renderCtx), params);
}

void SgMpvPlayer::reportAngleSwap() {
	if (_renderCtx && _api && _api->render_context_report_swap) {
		_api->render_context_report_swap(static_cast<mpv_render_context*>(_renderCtx));
	}
}

bool SgMpvPlayer::initializeSoftwareRender(std::function<void()> onFrameUpdate) {
	if (_initialized.load() && _renderCtx != nullptr) {
		if (onFrameUpdate) {
			_onAngleFrameUpdate = std::move(onFrameUpdate);
		}
		return true;
	}
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV_DEEP", "initializeSoftwareRender() starting (Qt 6.12.1 D3D11/ANGLE-safe vo=libmpv SW-render)");
	if (!loadLibrary()) {
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"ERROR", "MPV_DEEP", "loadLibrary() failed: " + _lastError.toUtf8().toStdString());
		Q_EMIT errorOccurred(_lastError);
		return false;
	}
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV_DEEP", "Loaded libmpv DLL: " + _libraryPath.toUtf8().toStdString());
	if (!_api->render_context_create || !_api->render_context_render || !_api->render_context_free) {
		_lastError = u"libmpv-2.dll is missing mpv_render_context symbols."_q;
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"ERROR", "MPV_DEEP", _lastError.toUtf8().toStdString());
		Q_EMIT errorOccurred(_lastError);
		return false;
	}
	auto *ctx = _api->create();
	if (!ctx) {
		_lastError = u"mpv_create() returned null."_q;
		::TeleStream::TeleStreamRuntime::instance().hub().log_module("ERROR", "MPV_DEEP", "mpv_create() returned null");
		Q_EMIT errorOccurred(_lastError);
		return false;
	}
	_handle = ctx;
	const auto rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	setOptionStr("vo", "libmpv");
	const QByteArray hwChoice = (rs.mpv_hwdec == "no" || rs.mpv_hwdec == "none")
		? QByteArray("no")
		: QByteArray("auto-copy");
	setOptionStr("hwdec", hwChoice.constData());
	setOptionStr("hwdec-codecs", "all");
	setOptionStr("keep-open", _autoAdvance ? "yes" : "always");
	setOptionStr("idle", "yes");
	setOptionStr("osc", "no");
	setOptionStr("osd-level", "1");
	setOptionStr("osd-bar", "no");
	setOptionStr("osd-duration", "1600");
	setOptionStr("input-default-bindings", "no");
	setOptionStr("input-vo-keyboard", "no");
	setOptionStr("input-cursor", "no");
	setOptionStr("cursor-autohide", "no");
	setOptionStr("volume-max", "200");
	setOptionStr("cache", "yes");
	setOptionStr("demuxer-max-bytes", "268435456");
	setOptionStr("demuxer-max-back-bytes", "134217728");
	setOptionStr("demuxer-lavf-o", "reconnect=1,reconnect_streamed=1,reconnect_at_eof=1,reconnect_delay_max=5");
	setOptionStr("stream-lavf-o", "reconnect=1,reconnect_streamed=1,reconnect_at_eof=1,reconnect_delay_max=5");
	setOptionStr("force-seekable", "yes");
	setOptionStr("sub-auto", "fuzzy");
	setOptionStr("slang", "en,eng,ja,jpn");
	setOptionStr("alang", "ja,jpn,en,eng");
	setOptionStr("audio-file-auto", "fuzzy");
	setOptionStr("tone-mapping", _hdrToneMap ? "auto" : "clip");
	setOptionStr("demuxer-seekable-cache", "yes");
	setOptionStr("cache-pause-initial", "no");
	setOptionStr("demuxer-readahead-secs", "60");
	setOptionStr("hr-seek", _fastSeekKeyframes ? "default" : "yes");
	setOptionStr("hr-seek-framedrop", "yes");
	setOptionStr("save-position-on-quit", "no");
	setOptionStr("network-timeout", "30");
	if (rs.mpv_color_brightness != 0) setOptionStr("brightness", std::to_string(rs.mpv_color_brightness).c_str());
	if (rs.mpv_color_contrast != 0) setOptionStr("contrast", std::to_string(rs.mpv_color_contrast).c_str());
	if (rs.mpv_color_saturation != 0) setOptionStr("saturation", std::to_string(rs.mpv_color_saturation).c_str());
	if (rs.mpv_color_gamma != 0) setOptionStr("gamma", std::to_string(rs.mpv_color_gamma).c_str());
	if (rs.mpv_color_hue != 0) setOptionStr("hue", std::to_string(rs.mpv_color_hue).c_str());
	for (const auto &[k, v] : rs.mpv_custom_options) {
		if (!k.empty() && k != "vo" && k != "wid") {
			setOptionStr(k.c_str(), v.c_str());
		}
	}
	if (_api->request_log_messages) {
		_api->request_log_messages(ctx, "warn");
	}
	const int initRc = _api->initialize(ctx);
	if (initRc < 0) {
		const char *err = _api->error_string(initRc);
		_lastError = u"mpv_initialize(SW) failed: %1"_q.arg(QString::fromUtf8(err ? err : "unknown"));
		::TeleStream::TeleStreamRuntime::instance().hub().log_module("ERROR", "MPV_DEEP", _lastError.toUtf8().toStdString());
		_api->terminate_destroy(ctx);
		_handle = nullptr;
		Q_EMIT errorOccurred(_lastError);
		return false;
	}

	MpvRenderParam params[] = {
		{ kMpvRenderParamApiType, const_cast<char*>("sw") },
		{ kMpvRenderParamInvalid, nullptr },
	};
	mpv_render_context *rctx = nullptr;
	const int rrc = _api->render_context_create(&rctx, ctx, params);
	if (rrc < 0 || !rctx) {
		const char *err = _api->error_string(rrc);
		_lastError = u"mpv_render_context_create(SW) failed: %1"_q.arg(QString::fromUtf8(err ? err : "unknown"));
		::TeleStream::TeleStreamRuntime::instance().hub().log_module("ERROR", "MPV_DEEP", _lastError.toUtf8().toStdString());
		_api->terminate_destroy(ctx);
		_handle = nullptr;
		Q_EMIT errorOccurred(_lastError);
		return false;
	}
	_renderCtx = rctx;
	_isSoftwareRender = true;
	_loggedFirstFrame.store(false);
	_onAngleFrameUpdate = std::move(onFrameUpdate);
	if (_api->render_context_set_update_callback) {
		_api->render_context_set_update_callback(
			rctx,
			[](void *cbCtx) {
				auto *self = static_cast<SgMpvPlayer*>(cbCtx);
				if (self && self->_onAngleFrameUpdate) {
					self->_onAngleFrameUpdate();
				}
			},
			this);
	}

	_api->observe_property(ctx, kObsTimePos, "time-pos", kMpvFormatDouble);
	_api->observe_property(ctx, kObsDuration, "duration", kMpvFormatDouble);
	_api->observe_property(ctx, kObsPause, "pause", kMpvFormatFlag);
	_api->observe_property(ctx, kObsVolume, "volume", kMpvFormatInt64);
	_api->observe_property(ctx, kObsMute, "mute", kMpvFormatFlag);
	_api->observe_property(ctx, kObsSpeed, "speed", kMpvFormatDouble);
	_api->observe_property(ctx, kObsMediaTitle, "media-title", kMpvFormatString);
	_api->observe_property(ctx, kObsTrackListCount, "track-list/count", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPlaylistCount, "playlist-count", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPlaylistPos, "playlist-pos", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPausedForCache, "paused-for-cache", kMpvFormatFlag);
	_api->observe_property(ctx, kObsAudioDelay, "audio-delay", kMpvFormatDouble);
	_api->observe_property(ctx, kObsSubDelay, "sub-delay", kMpvFormatDouble);
	_api->observe_property(ctx, kObsVideoParamsW, "video-params/w", kMpvFormatInt64);
	_api->observe_property(ctx, kObsChapterListCount, "chapter-list/count", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPath, "path", kMpvFormatString);
	_api->observe_property(ctx, kObsChapter, "chapter", kMpvFormatInt64);
	_api->observe_property(ctx, kObsAid, "aid", kMpvFormatInt64);
	_api->observe_property(ctx, kObsSid, "sid", kMpvFormatInt64);
	_api->observe_property(ctx, kObsVid, "vid", kMpvFormatInt64);
	_api->observe_property(ctx, kObsCacheTime, "demuxer-cache-time", kMpvFormatDouble);

	_initialized.store(true);
	startEventThread();
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV_DEEP", "Initialized libmpv SW-render surface (vo=libmpv, api=sw, hwdec=" + std::string(hwChoice.constData()) + ") — ready for playback!");
	return true;
}

bool SgMpvPlayer::renderSoftwareFrame(QImage &outImg, int widthPx, int heightPx) {
	if (!_renderCtx || !_isSoftwareRender || !_api || !_api->render_context_render || widthPx <= 0 || heightPx <= 0) {
		return false;
	}
	if (_api->render_context_update) {
		_api->render_context_update(static_cast<mpv_render_context*>(_renderCtx));
	}
	const int w = std::clamp(widthPx, 2, 3840);
	const int h = std::clamp(heightPx, 2, 2160);
	if (outImg.width() != w || outImg.height() != h || outImg.format() != QImage::Format_RGB32) {
		outImg = QImage(w, h, QImage::Format_RGB32);
		outImg.fill(Qt::black);
	}
	int swSize[2] = { w, h };
	size_t swStride = static_cast<size_t>(outImg.bytesPerLine());
	const char *swFmt = "bgr0";
	MpvRenderParam params[] = {
		{ kMpvRenderParamSwSize, swSize },
		{ kMpvRenderParamSwFormat, const_cast<char*>(swFmt) },
		{ kMpvRenderParamSwStride, &swStride },
		{ kMpvRenderParamSwPointer, outImg.bits() },
		{ kMpvRenderParamInvalid, nullptr },
	};
	const int rc = _api->render_context_render(static_cast<mpv_render_context*>(_renderCtx), params);
	if (rc == 0 && !_loggedFirstFrame.exchange(true)) {
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"INFO", "MPV_DEEP", "First video frame rendered cleanly (" + std::to_string(w) + "x" + std::to_string(h) + " bgr0)");
	}
	return rc == 0;
}

bool SgMpvPlayer::setOptionLive(const QString &key, const QString &value) {
	const QByteArray k = key.trimmed().toUtf8();
	const QByteArray v = value.trimmed().toUtf8();
	if (k.isEmpty()) return false;
	bool ok = true;
	if (_handle && _api && _api->set_property_string) {
		const int rc = _api->set_property_string(static_cast<mpv_handle*>(_handle), k.constData(), v.constData());
		ok = (rc >= 0);
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			ok ? "INFO" : "WARN", "MPV_DEEP",
			"setOptionLive(" + std::string(k.constData()) + "=" + std::string(v.constData()) + ") rc=" + std::to_string(rc));
	}
	return ok;
}

void SgMpvPlayer::setColorControl(const QString &prop, int value) {
	setOptionLive(prop, QString::number(std::clamp(value, -100, 100)));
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
		_vo = u"gpu"_q;
	}
	const auto rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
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
		const QString effHwdec = _hwdec.isEmpty() ? u"d3d11va"_q : _hwdec;
		setOptionStr("hwdec", effHwdec.toUtf8().constData());
		setOptionStr("hwdec-codecs", "all");
		setOptionStr("keep-open", _autoAdvance ? "yes" : "always");
		setOptionStr("idle", "yes");
		setOptionStr("force-window", "yes");
		setOptionStr("osc", "no");
		setOptionStr("osd-level", "1");
		setOptionStr("osd-bar", "yes");
		setOptionStr("osd-duration", "1600");
		setOptionStr("input-default-bindings", "no");
		setOptionStr("input-vo-keyboard", "no");
		setOptionStr("input-cursor", "no");
		setOptionStr("cursor-autohide", "no");
		setOptionStr("volume-max", "200");
		setOptionStr("cache", "yes");
		setOptionStr("demuxer-max-bytes", "268435456");
		setOptionStr("demuxer-max-back-bytes", "134217728");
		setOptionStr("demuxer-lavf-o", "reconnect=1,reconnect_streamed=1,reconnect_at_eof=1,reconnect_delay_max=5");
		setOptionStr("stream-lavf-o", "reconnect=1,reconnect_streamed=1,reconnect_at_eof=1,reconnect_delay_max=5");
		setOptionStr("force-seekable", "yes");
		setOptionStr("sub-auto", "fuzzy");
		setOptionStr("slang", "en,eng,ja,jpn");
		setOptionStr("alang", "ja,jpn,en,eng");
		setOptionStr("audio-file-auto", "fuzzy");
		setOptionStr("tone-mapping", _hdrToneMap ? "auto" : "clip");
		setOptionStr("target-colorspace-hint", _hdrToneMap ? "yes" : "no");
		setOptionStr("demuxer-seekable-cache", "yes");
		setOptionStr("cache-pause-initial", "no");
		setOptionStr("demuxer-readahead-secs", "60");
		setOptionStr("d3d11-exclusive-fs", (rs.mpv_fullscreen_mode == "exclusive") ? "yes" : "no");
		setOptionStr("hr-seek", _fastSeekKeyframes ? "default" : "yes");
		setOptionStr("hr-seek-framedrop", "yes");
		setOptionStr("save-position-on-quit", "no");
		setOptionStr("network-timeout", "30");
		for (const auto &[k, v] : rs.mpv_custom_options) {
			if (!k.empty()) {
				setOptionStr(k.c_str(), v.c_str());
			}
		}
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
	_api->observe_property(ctx, kObsTrackListCount, "track-list/count", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPlaylistCount, "playlist-count", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPlaylistPos, "playlist-pos", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPausedForCache, "paused-for-cache", kMpvFormatFlag);
	_api->observe_property(ctx, kObsAudioDelay, "audio-delay", kMpvFormatDouble);
	_api->observe_property(ctx, kObsSubDelay, "sub-delay", kMpvFormatDouble);
	_api->observe_property(ctx, kObsVideoParamsW, "video-params/w", kMpvFormatInt64);
	_api->observe_property(ctx, kObsChapterListCount, "chapter-list/count", kMpvFormatInt64);
	_api->observe_property(ctx, kObsPath, "path", kMpvFormatString);
	_api->observe_property(ctx, kObsChapter, "chapter", kMpvFormatInt64);
	_api->observe_property(ctx, kObsAid, "aid", kMpvFormatString);
	_api->observe_property(ctx, kObsSid, "sid", kMpvFormatString);
	_api->observe_property(ctx, kObsVid, "vid", kMpvFormatString);
	_api->observe_property(ctx, kObsCacheTime, "demuxer-cache-time", kMpvFormatDouble);

	applyShaderPresetInternal(_shaderPreset);
	_initialized.store(true);
	startEventThread();
	const auto activeHwdec = getPropertyStr("hwdec-current").toUtf8().toStdString();
	const auto activeVo = getPropertyStr("current-vo").toUtf8().toStdString();
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV_DEEP", "Initialized libmpv player (vo=" + _vo.toUtf8().toStdString()
		+ ", current_vo=" + activeVo
		+ ", hwdec_req=" + _hwdec.toUtf8().toStdString()
		+ ", hwdec_current=" + activeHwdec
		+ ", wid=" + std::to_string(static_cast<unsigned long long>(windowId)) + ")");
	return true;
}

void SgMpvPlayer::shutdown() {
	savePersistentPlaylist();
	resetThumbnailEngine();
	if (_rememberPosition && !_currentUrl.isEmpty() && _position > 3.0) {
		saveResumePosition(_currentUrl, _position, _duration);
	}
	freeAngleRenderContext();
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

int64_t SgMpvPlayer::getPropertyInt(const char *name, int64_t fallback) const {
	const auto s = getPropertyStr(name);
	if (s.isEmpty()) {
		return fallback;
	}
	bool ok = false;
	const auto v = s.toLongLong(&ok);
	return ok ? v : fallback;
}

double SgMpvPlayer::getPropertyDouble(const char *name, double fallback) const {
	const auto s = getPropertyStr(name);
	if (s.isEmpty()) {
		return fallback;
	}
	bool ok = false;
	const auto v = s.toDouble(&ok);
	return (ok && std::isfinite(v)) ? v : fallback;
}

bool SgMpvPlayer::getPropertyBool(const char *name, bool fallback) const {
	const auto s = getPropertyStr(name).trimmed().toLower();
	if (s == u"yes"_q || s == u"true"_q || s == u"1"_q) {
		return true;
	}
	if (s == u"no"_q || s == u"false"_q || s == u"0"_q) {
		return false;
	}
	return fallback;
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
			crl::on_main(this, [this] {
				if (_pendingResumeSec > 2.0 && _duration > 10.0 && _pendingResumeSec < _duration - 5.0) {
					seekAbsolute(_pendingResumeSec);
				}
				_pendingResumeSec = 0.0;
				refreshTrackList();
				refreshPlaylist();
				refreshChapters();
				refreshVideoInfoBadge();
				Q_EMIT fileLoaded();
			});
			continue;
		}
		if (ev->event_id == kMpvEventEndFile && ev->data) {
			const auto *ef = static_cast<const MpvEventEndFile*>(ev->data);
			const auto reason = EndFileReasonLabel(ef->reason);
			const int err = ef->error;
			const auto errText = (err < 0 && _api->error_string)
				? QString::fromUtf8(_api->error_string(err))
				: QString();
			crl::on_main(this, [this, reason, errText] {
				if (!errText.isEmpty()) {
					Q_EMIT errorOccurred(errText);
				}
				Q_EMIT playbackEnded(reason);
			});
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
				crl::on_main(this, [this, ud, val] {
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
					case kObsCacheTime:
						_cacheTime = val;
						Q_EMIT cacheTimeChanged(val);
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
				});
			} else if (prop->format == kMpvFormatFlag) {
				const bool flag = (*static_cast<const int*>(prop->data)) != 0;
				crl::on_main(this, [this, ud, flag] {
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
				});
			} else if (prop->format == kMpvFormatInt64) {
				const int64_t val = *static_cast<const int64_t*>(prop->data);
				crl::on_main(this, [this, ud, val] {
					switch (ud) {
					case kObsPlaylistPos:
						_playlistPos = static_cast<int>(val);
						if (_playlistPos >= 0 && _playlistPos < _playlist.size()) {
							_currentUrl = _playlist[_playlistPos].url;
							const auto knownTitle = lookupSanitizedTitle(_currentUrl);
							_mediaTitle = !knownTitle.isEmpty() ? knownTitle : _playlist[_playlistPos].title;
							Q_EMIT mediaTitleChanged(_mediaTitle);
						}
						if (!_loadingPlaylistBatch.load()) {
							refreshPlaylist();
						}
						break;
					case kObsPlaylistCount:
						if (!_loadingPlaylistBatch.load()) {
							refreshPlaylist();
						}
						break;
					case kObsTrackListCount:
						refreshTrackList();
						break;
					case kObsChapterListCount:
						refreshChapters();
						break;
					case kObsChapter:
						_currentChapter = static_cast<int>(val);
						Q_EMIT chapterIndexChanged(_currentChapter);
						break;
					case kObsVideoParamsW:
						refreshVideoInfoBadge();
						break;
					default:
						break;
					}
				});
			} else if (prop->format == kMpvFormatString) {
				const char *raw = *static_cast<const char* const*>(prop->data);
				const QString s = raw ? QString::fromUtf8(raw) : QString();
				crl::on_main(this, [this, ud, s] {
					switch (ud) {
					case kObsMediaTitle: {
						// Preserve sanitized caption if we have one for the active URL;
						// otherwise sanitize mpv's media-title so raw uploaded filenames never leak.
						const auto known = lookupSanitizedTitle(_currentUrl);
						const auto resolved = !known.isEmpty()
							? known
							: (s.isEmpty() ? _mediaTitle : sanitizeDisplayTitle(s, _currentUrl));
						if (!resolved.isEmpty() && resolved != _mediaTitle) {
							_mediaTitle = resolved;
							Q_EMIT mediaTitleChanged(_mediaTitle);
						}
						break;
					}
					case kObsPath:
						if (!s.isEmpty()) {
							_currentUrl = s;
							const auto known = lookupSanitizedTitle(s);
							if (!known.isEmpty() && known != _mediaTitle) {
								_mediaTitle = known;
								Q_EMIT mediaTitleChanged(_mediaTitle);
							}
						}
						break;
					case kObsAid:
					case kObsSid:
					case kObsVid:
						refreshTrackList();
						break;
					default:
						break;
					}
				});
			}
		}
	}
}

void SgMpvPlayer::openUrl(const QString &url, const QString &title, bool resumeIfSaved) {
	if (url.isEmpty()) {
		return;
	}
	const QString cleanTitle = sanitizeDisplayTitle(title, url);
	rememberSanitizedTitle(url, cleanTitle);

	_currentUrl = url;
	_pendingResumeSec = (resumeIfSaved && _rememberPosition) ? loadResumePosition(url) : 0.0;
	_lastSavedResumeSec = 0.0;
	_mediaTitle = cleanTitle;
	Q_EMIT mediaTitleChanged(cleanTitle);

	_playlist = { MpvPlaylistItem{ url, cleanTitle, true, true } };
	_playlistPos = 0;
	Q_EMIT playlistChanged(_playlist, 0);

	if (_initialized.load()) {
		commandAsync({ u"loadfile"_q, url, u"replace"_q });
		setPaused(false);
	}
	prewarmThumbnailEngine(url);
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
		base::call_delayed(450, this, [this] { refreshPlaylist(); });
	}
}

void SgMpvPlayer::openPlaylistEntries(const QVector<MpvPlaylistItem> &entries, int startIndex) {
	if (entries.isEmpty()) {
		return;
	}
	QVector<MpvPlaylistItem> sanitized;
	sanitized.reserve(entries.size());
	for (const auto &rawItem : entries) {
		if (rawItem.url.trimmed().isEmpty()) {
			continue;
		}
		MpvPlaylistItem item = rawItem;
		item.title = sanitizeDisplayTitle(rawItem.title, rawItem.url);
		rememberSanitizedTitle(item.url, item.title);
		sanitized.append(item);
	}
	if (sanitized.isEmpty()) {
		return;
	}

	const int idx = std::clamp(startIndex, 0, int(sanitized.size()) - 1);
	for (int i = 0; i < sanitized.size(); ++i) {
		sanitized[i].current = (i == idx);
		sanitized[i].playing = (i == idx);
	}
	_playlist = sanitized;
	_playlistPos = idx;
	_currentUrl = _playlist[idx].url;
	_mediaTitle = _playlist[idx].title;
	Q_EMIT mediaTitleChanged(_mediaTitle);
	Q_EMIT playlistChanged(_playlist, idx);

	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV", "Loading playlist batch (" + std::to_string(_playlist.size())
		+ " items, start=" + std::to_string(idx) + ")");

	if (!_initialized.load()) {
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"WARN", "MPV_DEEP", "openPlaylistEntries() called before init — auto-initializing SW render now!");
		if (!initializeSoftwareRender(_onAngleFrameUpdate)) {
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"ERROR", "MPV_DEEP", "Auto-init failed in openPlaylistEntries() — cannot play!");
			return;
		}
	}
	_loadingPlaylistBatch.store(true);
	_pendingResumeSec = _rememberPosition ? loadResumePosition(_playlist[idx].url) : 0.0;

	// Queue item[idx] as replace, then append all remaining items in exact order.
	commandAsync({ u"loadfile"_q, _playlist[idx].url, u"replace"_q });
	prewarmThumbnailEngine(_playlist[idx].url);
	for (int i = 0; i < _playlist.size(); ++i) {
		if (i == idx) {
			continue;
		}
		commandAsync({ u"loadfile"_q, _playlist[i].url, u"append"_q });
	}
	if (idx > 0) {
		commandAsync({ u"playlist-move"_q, u"0"_q, QString::number(idx + 1) });
	}
	setPaused(false);

	// Release batch guard once mpv has processed all queued append commands.
	base::call_delayed(450, this, [this] {
		_loadingPlaylistBatch.store(false);
		refreshPlaylist();
	});
}

void SgMpvPlayer::playlistAdd(const QString &url, const QString &title, bool appendPlay) {
	if (url.isEmpty()) {
		return;
	}
	const QString cleanTitle = sanitizeDisplayTitle(title, url);
	rememberSanitizedTitle(url, cleanTitle);
	const bool wasEmpty = _playlist.isEmpty();
	_playlist.append(MpvPlaylistItem{ url, cleanTitle, wasEmpty && appendPlay, wasEmpty && appendPlay });
	if (wasEmpty && appendPlay) {
		_playlistPos = 0;
		_currentUrl = url;
		_mediaTitle = cleanTitle;
		Q_EMIT mediaTitleChanged(_mediaTitle);
	}
	Q_EMIT playlistChanged(_playlist, _playlistPos);
	if (_initialized.load()) {
		const bool shouldPlay = appendPlay && _autoPlayOnPlaylist;
		if (!shouldPlay && _playlist.size() <= 1) { setPaused(true); }
		commandAsync({ u"loadfile"_q, url, shouldPlay ? u"append-play"_q : u"append"_q });
	}
}

void SgMpvPlayer::flushToIdle(const QString &reason) {
	const QString prevTitle = _mediaTitle;
	const bool hadMedia = !_currentUrl.isEmpty();
	_currentUrl.clear();
	_mediaTitle.clear();
	_videoInfoBadge.clear();
	_position = 0.0;
	_duration = 0.0;
	_cacheTime = 0.0;
	_paused = true;
	_buffering = false;
	_abLoopA = -1.0;
	_abLoopB = -1.0;
	_chapters.clear();
	_currentChapter = -1;
	_videoTracks.clear();
	_audioTracks.clear();
	_subtitleTracks.clear();
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "PLAYER",
		"flushToIdle reason=" + reason.toStdString()
		+ " hadMedia=" + std::to_string(int(hadMedia))
		+ " prevTitle='" + prevTitle.toStdString()
		+ "' remainingPlaylist=" + std::to_string(_playlist.size()));
	Q_EMIT mediaTitleChanged(QString());
	Q_EMIT videoInfoChanged(QString());
	Q_EMIT positionChanged(0.0);
	Q_EMIT durationChanged(0.0);
	Q_EMIT cacheTimeChanged(0.0);
	Q_EMIT pauseChanged(true);
	Q_EMIT bufferingChanged(false);
	Q_EMIT abLoopChanged(-1.0, -1.0);
	Q_EMIT chaptersChanged(_chapters);
	Q_EMIT chapterIndexChanged(-1);
	Q_EMIT tracksChanged(_audioTracks, _subtitleTracks);
	Q_EMIT videoTracksChanged(_videoTracks);
	Q_EMIT idleFlushed(reason);
}

void SgMpvPlayer::playlistRemove(int index) {
	if (index < 0 || index >= _playlist.size()) {
		return;
	}
	const bool wasPlayingItem = (index == _playlistPos);
	const QString removedTitle = _playlist[index].title;
	const int prevCount = _playlist.size();
	_playlist.removeAt(index);
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "PLAYLIST",
		"playlistRemove idx=" + std::to_string(index)
		+ " title='" + removedTitle.toStdString()
		+ "' wasPlaying=" + std::to_string(int(wasPlayingItem))
		+ " count=" + std::to_string(prevCount) + "->" + std::to_string(_playlist.size()));
	if (_playlist.isEmpty()) {
		_playlistPos = -1;
		if (_initialized.load()) {
			commandAsync({ u"stop"_q });
			commandAsync({ u"playlist-clear"_q });
		}
		flushToIdle(u"playlist_last_item_deleted"_q);
		savePersistentPlaylist();
		Q_EMIT playlistChanged(_playlist, -1);
		return;
	}
	if (index < _playlistPos) {
		--_playlistPos;
	} else if (wasPlayingItem) {
		_playlistPos = std::min(_playlistPos, int(_playlist.size()) - 1);
	}
	if (_initialized.load()) {
		commandAsync({ u"playlist-remove"_q, QString::number(index) });
	}
	savePersistentPlaylist();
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
	if (_playlistPos == fromIndex) {
		_playlistPos = toIndex;
	} else if (fromIndex < _playlistPos && toIndex >= _playlistPos) {
		--_playlistPos;
	} else if (fromIndex > _playlistPos && toIndex <= _playlistPos) {
		++_playlistPos;
	}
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
	prewarmThumbnailEngine(_currentUrl);
	for (int i = 0; i < _playlist.size(); ++i) {
		_playlist[i].current = (i == index);
		_playlist[i].playing = (i == index);
	}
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
	const int prevCount = _playlist.size();
	_playlist.clear();
	_playlistPos = -1;
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "PLAYLIST",
		"playlistClear cleared=" + std::to_string(prevCount));
	if (_initialized.load()) {
		commandAsync({ u"stop"_q });
		commandAsync({ u"playlist-clear"_q });
	}
	flushToIdle(u"playlist_cleared"_q);
	savePersistentPlaylist();
	Q_EMIT playlistChanged(_playlist, -1);
}

void SgMpvPlayer::setShuffle(bool enabled) {
	_shuffle = enabled;
	if (_initialized.load()) {
		commandAsync({ enabled ? u"playlist-shuffle"_q : u"playlist-unshuffle"_q });
		base::call_delayed(150, this, [this] { refreshPlaylist(); });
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
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "PLAYER", "transport stop requested");
	if (_initialized.load()) {
		commandAsync({ u"stop"_q });
	}
	flushToIdle(u"transport_stop"_q);
}

void SgMpvPlayer::seekAbsolute(double seconds) {
	const double clamped = (_duration > 0.0)
		? std::clamp(seconds, 0.0, _duration)
		: std::max(0.0, seconds);
	_position = clamped;
	Q_EMIT positionChanged(clamped);
	if (_initialized.load()) {
		commandAsync({ u"seek"_q, QString::number(clamped, 'f', 2), _fastSeekKeyframes ? u"absolute+keyframes"_q : u"absolute+exact"_q });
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
		showOsdMessage(QString("Speed: %1x").arg(clamped, 0, 'f', 2));
	}
	Q_EMIT speedChanged(clamped);
}

void SgMpvPlayer::setVolume(int volumePercent) {
	const int clamped = std::clamp(volumePercent, 0, 200);
	_volume = clamped;
	if (_initialized.load()) {
		setPropertyStr("volume", QString::number(clamped));
		showOsdMessage(QString("Volume: %1%").arg(clamped), 1000);
	}
	Q_EMIT volumeChanged(clamped);
}

void SgMpvPlayer::setMute(bool muted) {
	_muted = muted;
	if (_initialized.load()) {
		setPropertyStr("mute", muted ? u"yes"_q : u"no"_q);
		showOsdMessage(muted ? u"Muted"_q : u"Unmuted"_q, 1000);
	}
	Q_EMIT muteChanged(muted);
}

void SgMpvPlayer::setVideoTrack(int64_t trackId) {
	if (_initialized.load()) {
		setPropertyStr("vid", trackId <= 0 ? u"no"_q : QString::number(trackId));
		showOsdMessage(trackId <= 0 ? u"Video: Off"_q : QString("Video Track #%1").arg(trackId));
		base::call_delayed(100, this, [this] { refreshTrackList(); });
	}
}

void SgMpvPlayer::setAudioTrack(int64_t trackId) {
	if (_initialized.load()) {
		setPropertyStr("aid", trackId <= 0 ? u"no"_q : QString::number(trackId));
		showOsdMessage(trackId <= 0 ? u"Audio: Off"_q : QString("Audio Track #%1").arg(trackId));
		base::call_delayed(100, this, [this] { refreshTrackList(); });
	}
}

void SgMpvPlayer::setSubtitleTrack(int64_t trackId) {
	if (_initialized.load()) {
		setPropertyStr("sid", trackId <= 0 ? u"no"_q : QString::number(trackId));
		showOsdMessage(trackId <= 0 ? u"Subtitles: Off"_q : QString("Subtitle Track #%1").arg(trackId));
		base::call_delayed(100, this, [this] { refreshTrackList(); });
	}
}

void SgMpvPlayer::loadExternalSubtitle(const QString &filePath) {
	if (_initialized.load() && !filePath.isEmpty()) {
		commandAsync({ u"sub-add"_q, filePath, u"select"_q });
		showOsdMessage(u"Loaded subtitle: "_q + QFileInfo(filePath).fileName());
		base::call_delayed(200, this, [this] { refreshTrackList(); });
	}
}

void SgMpvPlayer::cycleAudioTrack() {
	if (_initialized.load()) {
		commandAsync({ u"cycle"_q, u"audio"_q });
		base::call_delayed(100, this, [this] { refreshTrackList(); });
	}
}

void SgMpvPlayer::cycleSubtitleTrack() {
	if (_initialized.load()) {
		commandAsync({ u"cycle"_q, u"sub"_q });
		base::call_delayed(100, this, [this] { refreshTrackList(); });
	}
}

void SgMpvPlayer::setAudioDelay(double seconds) {
	_audioDelay = seconds;
	if (_initialized.load()) {
		setPropertyStr("audio-delay", QString::number(seconds, 'f', 3));
		showOsdMessage(QString("Audio Delay: %1 ms").arg(int(std::lround(seconds * 1000.0))));
	}
}

void SgMpvPlayer::setSubDelay(double seconds) {
	_subDelay = seconds;
	if (_initialized.load()) {
		setPropertyStr("sub-delay", QString::number(seconds, 'f', 3));
		showOsdMessage(QString("Subtitle Delay: %1 ms").arg(int(std::lround(seconds * 1000.0))));
	}
}

void SgMpvPlayer::setSubScale(double scale) {
	const double clamped = std::clamp(scale, 0.3, 3.0);
	_subScale = clamped;
	if (_initialized.load()) {
		setPropertyStr("sub-scale", QString::number(clamped, 'f', 2));
		showOsdMessage(QString("Subtitle Scale: %1%").arg(int(std::lround(clamped * 100.0))));
	}
}

void SgMpvPlayer::setChapter(int chapterIndex) {
	if (!_initialized.load() || _chapters.isEmpty()) {
		return;
	}
	const int clamped = std::clamp(chapterIndex, 0, int(_chapters.size()) - 1);
	_currentChapter = clamped;
	setPropertyStr("chapter", QString::number(clamped));
	showOsdMessage(QString("Chapter %1/%2: %3")
		.arg(clamped + 1)
		.arg(_chapters.size())
		.arg(_chapters[clamped].title.isEmpty() ? QString("Chapter %1").arg(clamped + 1) : _chapters[clamped].title));
	Q_EMIT chapterIndexChanged(clamped);
}

void SgMpvPlayer::nextChapter() {
	if (!_initialized.load()) {
		return;
	}
	if (!_chapters.isEmpty()) {
		const int nextIdx = std::min(int(_chapters.size()) - 1, std::max(0, _currentChapter + 1));
		setChapter(nextIdx);
	} else {
		commandAsync({ u"add"_q, u"chapter"_q, u"1"_q });
	}
}

void SgMpvPlayer::prevChapter() {
	if (!_initialized.load()) {
		return;
	}
	if (!_chapters.isEmpty()) {
		const int prevIdx = std::max(0, _currentChapter - 1);
		setChapter(prevIdx);
	} else {
		commandAsync({ u"add"_q, u"chapter"_q, u"-1"_q });
	}
}

void SgMpvPlayer::toggleABLoop() {
	if (_abLoopA < 0.0) {
		_abLoopA = _position;
		if (_initialized.load()) {
			setPropertyStr("ab-loop-a", QString::number(_abLoopA, 'f', 2));
			showOsdMessage(QString("A-B Loop: Set A (%1s)").arg(_abLoopA, 0, 'f', 1));
		}
	} else if (_abLoopB < 0.0) {
		_abLoopB = std::max(_position, _abLoopA + 0.5);
		if (_initialized.load()) {
			setPropertyStr("ab-loop-b", QString::number(_abLoopB, 'f', 2));
			showOsdMessage(QString("A-B Loop: Active (%1s - %2s)").arg(_abLoopA, 0, 'f', 1).arg(_abLoopB, 0, 'f', 1));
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
		showOsdMessage(u"A-B Loop: Cleared"_q);
	}
	Q_EMIT abLoopChanged(-1.0, -1.0);
}

void SgMpvPlayer::setAspectRatio(const QString &aspectRatio) {
	_aspectRatio = aspectRatio;
	if (!_initialized.load()) {
		return;
	}
	if (aspectRatio == u"auto"_q || aspectRatio.isEmpty()) {
		setPropertyStr("video-aspect-override", u"-1"_q);
		setPropertyStr("keepaspect", u"yes"_q);
		showOsdMessage(u"Aspect Ratio: Auto"_q);
	} else if (aspectRatio == u"stretch"_q) {
		setPropertyStr("video-aspect-override", u"-1"_q);
		setPropertyStr("keepaspect", u"no"_q);
		showOsdMessage(u"Aspect Ratio: Stretch to Window"_q);
	} else {
		setPropertyStr("keepaspect", u"yes"_q);
		setPropertyStr("video-aspect-override", aspectRatio);
		showOsdMessage(u"Aspect Ratio: "_q + aspectRatio);
	}
}

void SgMpvPlayer::setVideoZoom(double log2Zoom) {
	_videoZoom = std::clamp(log2Zoom, -1.0, 2.0);
	if (_initialized.load()) {
		setPropertyStr("video-zoom", QString::number(_videoZoom, 'f', 3));
		const int pct = int(std::lround(std::pow(2.0, _videoZoom) * 100.0));
		showOsdMessage(QString("Zoom: %1%").arg(pct));
	}
}

void SgMpvPlayer::setVideoRotate(int degrees) {
	const int norm = ((degrees % 360) + 360) % 360;
	_videoRotate = norm;
	if (_initialized.load()) {
		setPropertyStr("video-rotate", QString::number(norm));
		showOsdMessage(QString("Rotate: %1 deg").arg(norm));
	}
}

void SgMpvPlayer::setDeinterlace(bool enabled) {
	_deinterlace = enabled;
	if (_initialized.load()) {
		setPropertyStr("deinterlace", enabled ? u"yes"_q : u"no"_q);
		showOsdMessage(enabled ? u"Deinterlace: On"_q : u"Deinterlace: Off"_q);
	}
}

void SgMpvPlayer::takeScreenshot(const QString &destPath) {
	if (!_initialized.load()) {
		return;
	}
	QString outPath = destPath;
	if (outPath.isEmpty()) {
		const auto picDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
		const auto sgDir = QDir(picDir.isEmpty() ? QDir::homePath() : picDir).filePath(u"Somethinggram Screenshots"_q);
		QDir().mkpath(sgDir);
		const auto ts = QDateTime::currentDateTime().toString(u"yyyyMMdd_HHmmss"_q);
		outPath = QDir(sgDir).filePath(QString("Somethinggram_%1.png").arg(ts));
	}
	commandAsync({ u"screenshot-to-file"_q, outPath, u"subtitles"_q });
	showOsdMessage(u"Screenshot saved: "_q + QFileInfo(outPath).fileName(), 2200);
}

void SgMpvPlayer::showOsdMessage(const QString &text, int durationMs) {
	if (_initialized.load() && !text.isEmpty()) {
		commandAsync({ u"show-text"_q, text, QString::number(std::max(300, durationMs)) });
	}
}

void SgMpvPlayer::toggleStatsOverlay() {
	if (_initialized.load()) {
		commandAsync({ u"script-binding"_q, u"stats/display-stats-toggle"_q });
	}
}

QString SgMpvPlayer::getMediaInfoSummary() const {
	QStringList lines;
	lines << QString("Title: %1").arg(_mediaTitle.isEmpty() ? u"(none)"_q : _mediaTitle);
	lines << QString("Source: %1").arg(sanitizeResumeKey(_currentUrl));
	if (_initialized.load()) {
		const auto fmt = getPropertyStr("file-format");
		const auto vcodec = getPropertyStr("video-codec");
		const auto acodec = getPropertyStr("audio-codec");
		const auto w = getPropertyInt("video-params/w");
		const auto h = getPropertyInt("video-params/h");
		const auto fps = getPropertyDouble("container-fps");
		const auto hwCur = getPropertyStr("hwdec-current");
		const auto voCur = getPropertyStr("current-vo");
		const auto sr = getPropertyInt("audio-params/samplerate");
		const auto ch = getPropertyStr("audio-params/channels");
		if (!fmt.isEmpty()) lines << QString("Container: %1").arg(fmt);
		if (w > 0 && h > 0) lines << QString("Resolution: %1 x %2 @ %3 fps").arg(w).arg(h).arg(fps, 0, 'f', 2);
		if (!vcodec.isEmpty()) lines << QString("Video Codec: %1").arg(vcodec);
		if (!voCur.isEmpty() || !hwCur.isEmpty()) lines << QString("Renderer / HWDec: %1 / %2").arg(voCur.isEmpty() ? _vo : voCur, hwCur.isEmpty() ? u"software"_q : hwCur);
		if (!acodec.isEmpty()) lines << QString("Audio Codec: %1 (%2 Hz, %3)").arg(acodec).arg(sr).arg(ch);
	}
	lines << QString("Tracks: %1 Video, %2 Audio, %3 Subtitles")
		.arg(_videoTracks.size()).arg(_audioTracks.size()).arg(_subtitleTracks.size());
	lines << QString("Chapters: %1").arg(_chapters.size());
	lines << QString("Playlist: %1 item(s) (active #%2)").arg(_playlist.size()).arg(_playlistPos + 1);
	return lines.join(QLatin1Char('\n'));
}

QString SgMpvPlayer::getStatusBarTelemetry(bool showDetails, bool extended) const {
	if (!showDetails || !_initialized.load()) {
		return _videoInfoBadge;
	}
	QStringList parts;
	const auto w = getPropertyInt("video-params/w");
	const auto h = getPropertyInt("video-params/h");
	if (w > 0 && h > 0) {
		parts << QString("%1x%2").arg(w).arg(h);
	}
	auto vcodec = getPropertyStr("video-codec");
	if (vcodec.contains(QLatin1Char(' '))) {
		vcodec = vcodec.section(QLatin1Char(' '), 0, 0);
	}
	const double vbr = getPropertyDouble("video-bitrate", 0.0);
	if (!vcodec.isEmpty()) {
		if (vbr > 1000.0) {
			parts << (vbr >= 1000000.0
				? QString("%1 (%2 Mbps)").arg(vcodec).arg(vbr / 1000000.0, 0, 'f', 2)
				: QString("%1 (%2 kbps)").arg(vcodec).arg(int(vbr / 1000.0)));
		} else {
			parts << vcodec;
		}
	}
	const double fps = getPropertyDouble("estimated-vf-fps", getPropertyDouble("container-fps", 0.0));
	if (fps > 0.1) {
		parts << QString("%1 fps").arg(fps, 0, 'f', 2);
	}
	auto acodec = getPropertyStr("audio-codec");
	if (acodec.contains(QLatin1Char(' '))) {
		acodec = acodec.section(QLatin1Char(' '), 0, 0);
	}
	const double abr = getPropertyDouble("audio-bitrate", 0.0);
	const auto sr = getPropertyInt("audio-params/samplerate");
	const auto ch = getPropertyStr("audio-params/channels");
	if (!acodec.isEmpty()) {
		QString aStr = acodec;
		if (sr > 0) aStr += QString(" %1kHz").arg(sr / 1000.0, 0, 'f', (sr % 1000 == 0) ? 0 : 1);
		if (!ch.isEmpty()) aStr += QString(" %1").arg(ch);
		if (abr > 1000.0) aStr += QString(" (%1 kbps)").arg(int(abr / 1000.0));
		parts << aStr;
	}
	if (extended) {
		const auto hw = getPropertyStr("hwdec-current");
		const auto pf = getPropertyStr("video-params/pixelformat");
		const auto prim = getPropertyStr("video-params/primaries");
		const auto drops = getPropertyInt("frame-drop-count", 0) + getPropertyInt("decoder-frame-drop-count", 0);
		const double cacheSec = getPropertyDouble("demuxer-cache-duration", _cacheTime);
		const double avSyncMs = getPropertyDouble("avsync", 0.0) * 1000.0;
		parts << QString("HW:%1").arg(hw.isEmpty() ? u"sw"_q : hw);
		if (!pf.isEmpty()) parts << pf;
		if (!prim.isEmpty()) parts << prim;
		parts << QString("Drops:%1").arg(drops);
		if (cacheSec > 0.05) parts << QString("Cache:%1s").arg(cacheSec, 0, 'f', 1);
		parts << QString("A/V:%1ms").arg(avSyncMs, 0, 'f', 1);
	}
	return parts.isEmpty() ? _videoInfoBadge : parts.join(u" · "_q);
}

QString SgMpvPlayer::getDetailedMediaProfile() const {
	QStringList out;
	const QString target = _currentUrl;
	out << u"=== Somethinggram Media Profile (MediaInfo / ffprobe / libmpv) ==="_q;
	out << QString("Title: %1").arg(_mediaTitle.isEmpty() ? u"(none)"_q : _mediaTitle);
	out << QString("Source: %1").arg(sanitizeResumeKey(target));
	out << QString();

	// 1. Try MediaInfo.dll dynamically (zero hard link dependency)
	bool mediaInfoOk = false;
	if (!target.isEmpty() && !target.startsWith(u"http://"_q, Qt::CaseInsensitive) && !target.startsWith(u"https://"_q, Qt::CaseInsensitive)) {
		const QString appDir = QCoreApplication::applicationDirPath();
		const QStringList miCands = { appDir + u"/MediaInfo.dll"_q, u"MediaInfo.dll"_q };
		for (const auto &cand : miCands) {
			QLibrary miLib(cand);
			if (!miLib.load()) continue;
			using FnNew = void* (__stdcall *)();
			using FnOpen = size_t (__stdcall *)(void*, const wchar_t*);
			using FnOpt = const wchar_t* (__stdcall *)(void*, const wchar_t*, const wchar_t*);
			using FnInform = const wchar_t* (__stdcall *)(void*, size_t);
			using FnClose = void (__stdcall *)(void*);
			using FnDel = void (__stdcall *)(void*);
			auto fnNew = reinterpret_cast<FnNew>(miLib.resolve("MediaInfo_New"));
			auto fnOpen = reinterpret_cast<FnOpen>(miLib.resolve("MediaInfo_Open"));
			auto fnOpt = reinterpret_cast<FnOpt>(miLib.resolve("MediaInfo_Option"));
			auto fnInform = reinterpret_cast<FnInform>(miLib.resolve("MediaInfo_Inform"));
			auto fnClose = reinterpret_cast<FnClose>(miLib.resolve("MediaInfo_Close"));
			auto fnDel = reinterpret_cast<FnDel>(miLib.resolve("MediaInfo_Delete"));
			if (fnNew && fnOpen && fnInform && fnClose && fnDel) {
				if (void *h = fnNew()) {
					if (fnOpt) fnOpt(h, L"Complete", L"1");
					const std::wstring wpath = target.toStdWString();
					if (fnOpen(h, wpath.c_str()) != 0) {
						const wchar_t *info = fnInform(h, 0);
						if (info && *info) {
							out << u"[MediaInfo.dll Complete Report]"_q;
							out << QString::fromWCharArray(info).trimmed();
							out << QString();
							mediaInfoOk = true;
						}
						fnClose(h);
					}
					fnDel(h);
				}
			}
			miLib.unload();
			if (mediaInfoOk) break;
		}
	}

	// 2. Try ffprobe.exe if MediaInfo.dll was unavailable
	bool ffprobeOk = false;
	if (!mediaInfoOk && !target.isEmpty()) {
		const QString appDir = QCoreApplication::applicationDirPath();
		QString ffprobeExe = QFileInfo::exists(appDir + u"/ffprobe.exe"_q)
			? (appDir + u"/ffprobe.exe"_q)
			: u"ffprobe"_q;
		QProcess proc;
		proc.start(ffprobeExe, {
			u"-v"_q, u"error"_q,
			u"-show_format"_q, u"-show_streams"_q, u"-show_chapters"_q,
			u"-of"_q, u"default=noprint_wrappers=0"_q,
			target
		});
		if (proc.waitForStarted(600) && proc.waitForFinished(2500) && proc.exitCode() == 0) {
			const QString stdoutText = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
			if (!stdoutText.isEmpty()) {
				out << u"[ffprobe Stream & Container Report]"_q;
				out << stdoutText;
				out << QString();
				ffprobeOk = true;
			}
		}
	}

	// 3. Always include Live libmpv / FFmpeg Demuxer & Decoder Telemetry
	out << QString("[Live libmpv / FFmpeg Telemetry] (Engines: MediaInfo.dll=%1, ffprobe=%2)")
		.arg(mediaInfoOk ? u"active"_q : u"fallback"_q, ffprobeOk ? u"active"_q : u"fallback"_q);
	if (_initialized.load()) {
		const auto fmt = getPropertyStr("file-format");
		const auto fsize = getPropertyInt("file-size", 0);
		const double dur = getPropertyDouble("duration", _duration);
		const double vbr = getPropertyDouble("video-bitrate", 0.0);
		const double abr = getPropertyDouble("audio-bitrate", 0.0);
		const auto vcodec = getPropertyStr("video-codec");
		const auto vfmt = getPropertyStr("video-format");
		const auto w = getPropertyInt("video-params/w");
		const auto h = getPropertyInt("video-params/h");
		const double aspect = getPropertyDouble("video-params/aspect", 0.0);
		const double cfps = getPropertyDouble("container-fps", 0.0);
		const double vfps = getPropertyDouble("estimated-vf-fps", 0.0);
		const auto pixfmt = getPropertyStr("video-params/pixelformat");
		const auto hwPixfmt = getPropertyStr("video-params/hw-pixelformat");
		const auto cspace = getPropertyStr("video-params/colormatrix");
		const auto prim = getPropertyStr("video-params/primaries");
		const auto gamma = getPropertyStr("video-params/gamma");
		const auto sigPeak = getPropertyDouble("video-params/sig-peak", 0.0);
		const auto hwCur = getPropertyStr("hwdec-current");
		const auto voCur = getPropertyStr("current-vo");
		const auto drops = getPropertyInt("frame-drop-count", 0);
		const auto decDrops = getPropertyInt("decoder-frame-drop-count", 0);
		const auto acodec = getPropertyStr("audio-codec");
		const auto asr = getPropertyInt("audio-params/samplerate");
		const auto ach = getPropertyStr("audio-params/channels");
		const auto afmt = getPropertyStr("audio-params/format");
		const double cacheSec = getPropertyDouble("demuxer-cache-duration", _cacheTime);
		const double avSyncMs = getPropertyDouble("avsync", 0.0) * 1000.0;

		out << u"General:"_q;
		if (!fmt.isEmpty()) out << QString("  Container Format     : %1").arg(fmt);
		if (fsize > 0) out << QString("  File Size            : %1 MiB (%2 bytes)").arg(fsize / (1024.0 * 1024.0), 0, 'f', 2).arg(fsize);
		if (dur > 0.0) out << QString("  Duration             : %1 s").arg(dur, 0, 'f', 2);
		if (fsize > 0 && dur > 0.5) out << QString("  Overall Bitrate      : %1 kbps").arg(int((fsize * 8.0 / dur) / 1000.0));

		out << u"Video:"_q;
		if (!vcodec.isEmpty()) out << QString("  Codec / Format       : %1 (%2)").arg(vcodec, vfmt);
		if (w > 0 && h > 0) out << QString("  Resolution / DAR     : %1 x %2 (DAR %3)").arg(w).arg(h).arg(aspect, 0, 'f', 3);
		if (vbr > 0.0) out << QString("  Live Video Bitrate   : %1 kbps (%2 Mbps)").arg(int(vbr / 1000.0)).arg(vbr / 1000000.0, 0, 'f', 2);
		if (cfps > 0.0 || vfps > 0.0) out << QString("  Frame Rate           : %1 fps (actual %2 fps)").arg(cfps, 0, 'f', 3).arg(vfps, 0, 'f', 3);
		if (!pixfmt.isEmpty()) out << QString("  Pixel Format         : %1 (hw: %2)").arg(pixfmt, hwPixfmt.isEmpty() ? u"none"_q : hwPixfmt);
		if (!cspace.isEmpty() || !prim.isEmpty() || !gamma.isEmpty()) {
			out << QString("  Color / HDR          : matrix=%1, primaries=%2, transfer=%3, peak=%4")
				.arg(cspace, prim, gamma).arg(sigPeak, 0, 'f', 2);
		}
		out << QString("  Renderer / HWDec     : %1 / %2").arg(voCur.isEmpty() ? _vo : voCur, hwCur.isEmpty() ? u"software"_q : hwCur);
		out << QString("  Dropped Frames       : VO=%1, Decoder=%2").arg(drops).arg(decDrops);

		out << u"Audio:"_q;
		if (!acodec.isEmpty()) out << QString("  Codec                : %1").arg(acodec);
		if (abr > 0.0) out << QString("  Live Audio Bitrate   : %1 kbps").arg(int(abr / 1000.0));
		if (asr > 0) out << QString("  Sample Rate / Ch     : %1 Hz, %2 (%3)").arg(asr).arg(ach, afmt);

		out << u"Playback & Buffer:"_q;
		out << QString("  Demuxer Cache        : %1 s").arg(cacheSec, 0, 'f', 2);
		out << QString("  A/V Sync Offset      : %1 ms").arg(avSyncMs, 0, 'f', 2);
	}
	out << QString("Tracks: %1 Video, %2 Audio, %3 Subtitles | Chapters: %4 | Playlist: %5 item(s) (active #%6)")
		.arg(_videoTracks.size()).arg(_audioTracks.size()).arg(_subtitleTracks.size())
		.arg(_chapters.size()).arg(_playlist.size()).arg(_playlistPos + 1);
	for (const auto &t : _videoTracks) {
		out << QString("  [V#%1] %2 %3 %4").arg(t.id).arg(t.codec, t.lang, t.title).trimmed();
	}
	for (const auto &t : _audioTracks) {
		out << QString("  [A#%1] %2 %3 %4%5").arg(t.id).arg(t.codec, t.lang, t.title, t.selected ? u" (active)"_q : QString()).trimmed();
	}
	for (const auto &t : _subtitleTracks) {
		out << QString("  [S#%1] %2 %3 %4%5").arg(t.id).arg(t.codec, t.lang, t.title, t.selected ? u" (active)"_q : QString()).trimmed();
	}
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MEDIAINFO",
		"Generated detailed profile (MediaInfo.dll=" + std::string(mediaInfoOk ? "1" : "0")
		+ ", ffprobe=" + std::string(ffprobeOk ? "1" : "0") + ")");
	return out.join(QLatin1Char('\n'));
}

static QString PersistentPlaylistJsonPath() {
	QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
	if (dir.isEmpty()) {
		dir = QDir::tempPath() + u"/Somethinggram"_q;
	}
	QDir().mkpath(dir);
	return dir + u"/player_playlist.json"_q;
}

void SgMpvPlayer::savePersistentPlaylist() const {
	QVector<MpvPlaylistItem> snap;
	int activeIdx = -1;
	{
		std::lock_guard<std::mutex> lk(_mutex);
		snap = _playlist;
		activeIdx = _playlistPos;
	}
	QJsonArray arr;
	for (const auto &it : snap) {
		if (it.url.isEmpty()) continue;
		QJsonObject obj;
		obj.insert(u"url"_q, it.url);
		obj.insert(u"title"_q, it.title);
		arr.append(obj);
	}
	QJsonObject root;
	root.insert(u"version"_q, 1);
	root.insert(u"active_index"_q, activeIdx);
	root.insert(u"items"_q, arr);
	const QString path = PersistentPlaylistJsonPath();
	const QString tmp = path + u".tmp"_q;
	QFile f(tmp);
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		f.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
		f.close();
		QFile::remove(path);
		QFile::rename(tmp, path);
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"DEBUG", "PLAYLIST", "Saved persistent playlist: " + std::to_string(arr.size()) + " item(s), active=" + std::to_string(activeIdx));
	}
}

bool SgMpvPlayer::loadPersistentPlaylist(QVector<MpvPlaylistItem> *outItems, int *outActiveIndex) {
	if (!outItems) return false;
	outItems->clear();
	if (outActiveIndex) *outActiveIndex = 0;
	const QString path = PersistentPlaylistJsonPath();
	QFile f(path);
	if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
		return false;
	}
	const auto doc = QJsonDocument::fromJson(f.readAll());
	f.close();
	if (!doc.isObject()) return false;
	const auto root = doc.object();
	const auto arr = root.value(u"items"_q).toArray();
	for (const auto &v : arr) {
		if (!v.isObject()) continue;
		const auto obj = v.toObject();
		MpvPlaylistItem item;
		item.url = obj.value(u"url"_q).toString();
		item.title = obj.value(u"title"_q).toString();
		if (!item.url.isEmpty()) {
			outItems->push_back(std::move(item));
		}
	}
	if (outActiveIndex) {
		const int idx = root.value(u"active_index"_q).toInt(0);
		*outActiveIndex = outItems->isEmpty() ? 0 : std::clamp(idx, 0, int(outItems->size()) - 1);
	}
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "PLAYLIST", "Restored persistent playlist: " + std::to_string(outItems->size()) + " item(s)");
	return !outItems->isEmpty();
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
		showOsdMessage(u"Hardware Decode: "_q + hwdec);
	}
}

void SgMpvPlayer::setHdrToneMapping(bool enabled) {
	_hdrToneMap = enabled;
	if (_initialized.load()) {
		setPropertyStr("tone-mapping", enabled ? u"auto"_q : u"clip"_q);
		setPropertyStr("target-colorspace-hint", enabled ? u"yes"_q : u"no"_q);
		showOsdMessage(enabled ? u"HDR Tone-Mapping: On"_q : u"HDR Tone-Mapping: Off"_q);
	}
}

void SgMpvPlayer::setShaderPreset(const QString &preset) {
	_shaderPreset = preset;
	if (_initialized.load()) {
		applyShaderPresetInternal(preset);
		showOsdMessage(u"Shader Preset: "_q + preset);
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
	if (preset == u"anime4k-fast"_q && QFileInfo::exists(QDir(shadersDir).filePath(u"Anime4K_Restore_CNN_M.glsl"_q))) {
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
		setPropertyStr("keep-open", enabled ? u"yes"_q : u"always"_q);
	}
}

void SgMpvPlayer::setRememberPosition(bool enabled) {
	_rememberPosition = enabled;
}

void SgMpvPlayer::refreshTrackList() {
	if (!_initialized.load()) {
		return;
	}
	const int count = static_cast<int>(getPropertyInt("track-list/count", 0));
	QVector<MpvTrack> video;
	QVector<MpvTrack> audio;
	QVector<MpvTrack> subs;
	for (int i = 0; i < count; ++i) {
		const QByteArray pfx = QString("track-list/%1/").arg(i).toUtf8();
		MpvTrack t;
		t.id = getPropertyInt((pfx + "id").constData(), 0);
		t.type = getPropertyStr((pfx + "type").constData());
		t.title = getPropertyStr((pfx + "title").constData());
		t.lang = getPropertyStr((pfx + "lang").constData());
		t.codec = getPropertyStr((pfx + "codec").constData());
		t.width = static_cast<int>(getPropertyInt((pfx + "demux-w").constData(), 0));
		t.height = static_cast<int>(getPropertyInt((pfx + "demux-h").constData(), 0));
		t.channels = static_cast<int>(getPropertyInt((pfx + "demux-channel-count").constData(), 0));
		t.selected = getPropertyBool((pfx + "selected").constData(), false);
		t.external = getPropertyBool((pfx + "external").constData(), false);
		if (t.type == u"video"_q) {
			video.append(t);
		} else if (t.type == u"audio"_q) {
			audio.append(t);
		} else if (t.type == u"sub"_q) {
			subs.append(t);
		}
	}
	_videoTracks = video;
	_audioTracks = audio;
	_subtitleTracks = subs;
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV", "Tracks refreshed: video=" + std::to_string(video.size())
		+ ", audio=" + std::to_string(audio.size())
		+ ", sub=" + std::to_string(subs.size()));
	Q_EMIT videoTracksChanged(video);
	Q_EMIT tracksChanged(audio, subs);
}

void SgMpvPlayer::refreshPlaylist() {
	if (!_initialized.load() || _loadingPlaylistBatch.load()) {
		return;
	}
	const int count = static_cast<int>(getPropertyInt("playlist/count", 0));
	if (count <= 0) {
		return;
	}
	QVector<MpvPlaylistItem> items;
	items.reserve(count);
	int curIdx = static_cast<int>(getPropertyInt("playlist-pos", -1));
	for (int i = 0; i < count; ++i) {
		const QByteArray pfx = QString("playlist/%1/").arg(i).toUtf8();
		MpvPlaylistItem item;
		item.url = getPropertyStr((pfx + "filename").constData());
		const QString mpvTitle = getPropertyStr((pfx + "title").constData());
		const QString known = lookupSanitizedTitle(item.url);
		if (!known.isEmpty()) {
			item.title = known;
		} else if (!mpvTitle.isEmpty()) {
			item.title = sanitizeDisplayTitle(mpvTitle, item.url);
		} else {
			item.title = sanitizeDisplayTitle(QString(), item.url);
		}
		item.current = getPropertyBool((pfx + "current").constData(), i == curIdx);
		item.playing = getPropertyBool((pfx + "playing").constData(), i == curIdx);
		if (item.current) {
			curIdx = i;
		}
		items.append(item);
	}
	if (!items.isEmpty()) {
		_playlist = items;
		_playlistPos = curIdx;
		Q_EMIT playlistChanged(_playlist, curIdx);
	}
}

void SgMpvPlayer::refreshChapters() {
	if (!_initialized.load()) {
		return;
	}
	const int count = static_cast<int>(getPropertyInt("chapter-list/count", 0));
	QVector<MpvChapter> chs;
	chs.reserve(count);
	for (int i = 0; i < count; ++i) {
		const QByteArray pfx = QString("chapter-list/%1/").arg(i).toUtf8();
		MpvChapter ch;
		ch.index = i;
		ch.title = getPropertyStr((pfx + "title").constData());
		if (ch.title.isEmpty()) {
			ch.title = QString("Chapter %1").arg(i + 1);
		}
		ch.timeSec = getPropertyDouble((pfx + "time").constData(), 0.0);
		chs.append(ch);
	}
	_chapters = chs;
	_currentChapter = static_cast<int>(getPropertyInt("chapter", chs.isEmpty() ? -1 : 0));
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "MPV", "Chapters refreshed: count=" + std::to_string(chs.size())
		+ ", active=" + std::to_string(_currentChapter));
	Q_EMIT chaptersChanged(chs);
	Q_EMIT chapterIndexChanged(_currentChapter);
}

void SgMpvPlayer::refreshVideoInfoBadge() {
	if (!_initialized.load()) {
		return;
	}
	const int w = static_cast<int>(getPropertyInt("video-params/w", 0));
	const int h = static_cast<int>(getPropertyInt("video-params/h", 0));
	const auto prim = getPropertyStr("video-params/primaries");
	const auto codec = getPropertyStr("video-codec").split(QLatin1Char(' ')).value(0).toUpper();
	const auto acodec = getPropertyStr("audio-codec-name").toUpper();
	QStringList parts;
	if (w > 0 && h > 0) parts.append(QString("%1x%2").arg(w).arg(h));
	if (!codec.isEmpty()) parts.append(codec);
	if (!acodec.isEmpty()) parts.append(acodec);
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
		item.title = sanitizeDisplayTitle(pendingTitle, line);
		if (item.title.isEmpty()) {
			item.title = QString("Item %1").arg(out.size() + 1);
		}
		out.append(item);
		pendingTitle.clear();
	}
	return out;
}


void SgMpvPlayer::setAutoPlayOnPlaylist(bool enabled) {
	_autoPlayOnPlaylist = enabled;
}

void SgMpvPlayer::setFastSeekKeyframes(bool enabled) {
	_fastSeekKeyframes = enabled;
	if (_initialized.load()) {
		setPropertyStr("hr-seek", enabled ? u"default"_q : u"yes"_q);
	}
}

void SgMpvPlayer::setExclusiveFullscreenHint(bool exclusive) {
	if (_initialized.load()) {
		setPropertyStr("d3d11-exclusive-fs", exclusive ? u"yes"_q : u"no"_q);
	}
}

QStringList SgMpvPlayer::listAllOptionNames() const {
	QStringList names;
	if (!_initialized.load() || !_handle || !_api) {
		return names;
	}
	// libmpv exposes all top-level options & properties via "property-list" (MPV_FORMAT_NODE_ARRAY of strings).
	if (_api->get_property && _api->free_node_contents) {
		const char *listProps[] = { "property-list", "option-list" };
		for (const char *propName : listProps) {
			MpvNode node{};
			if (_api->get_property(static_cast<mpv_handle*>(_handle), propName, kMpvFormatNode, &node) >= 0) {
				if (node.format == kMpvFormatNodeArray && node.u.list && node.u.list->num > 0) {
					names.reserve(node.u.list->num);
					for (int i = 0; i < node.u.list->num; ++i) {
						const auto &el = node.u.list->values[i];
						if (el.format == kMpvFormatString && el.u.string && el.u.string[0] != '\0') {
							const QString optName = QString::fromUtf8(el.u.string);
							if (optName.startsWith(u"vo-sixel-"_q) || optName.startsWith(u"vo-tct-"_q) || optName.startsWith(u"vo-caca-"_q)) continue;
							if (propName[0] == 'p' && _api->get_property_string) {
								const QByteArray tKey = ("option-info/" + optName + "/type").toUtf8();
								char *tVal = _api->get_property_string(static_cast<mpv_handle*>(_handle), tKey.constData());
								if (!tVal) continue;
								if (_api->free) _api->free(tVal);
							}
							names.push_back(optName);
						}
					}
				}
				_api->free_node_contents(&node);
				if (!names.isEmpty()) break;
			}
		}
	}
	if (names.isEmpty() && _api->get_property_string) {
		char *raw = _api->get_property_string(static_cast<mpv_handle*>(_handle), "property-list");
		if (raw) {
			const QString str = QString::fromUtf8(raw);
			if (_api->free) _api->free(raw);
			QString cleaned = str.trimmed();
			if (cleaned.startsWith('[') && cleaned.endsWith(']')) {
				cleaned = cleaned.mid(1, cleaned.size() - 2);
			}
			const auto parts = cleaned.split(',', Qt::SkipEmptyParts);
			names.reserve(parts.size());
			for (QString part : parts) {
				part = part.trimmed();
				if (part.startsWith('"') && part.endsWith('"') && part.size() >= 2) {
					part = part.mid(1, part.size() - 2);
				}
				if (!part.isEmpty()) {
					names.push_back(part);
				}
			}
		}
	}
	names.sort(Qt::CaseInsensitive);
	return names;
}

MpvOptionInfo SgMpvPlayer::getOptionInfo(const QString &name) const {
	MpvOptionInfo info;
	info.name = name;
	if (!_initialized.load() || !_handle || !_api || !_api->get_property_string || name.isEmpty()) {
		return info;
	}
	const QByteArray nameUtf8 = name.toUtf8();
	info.value = getPropertyStr(nameUtf8.constData());
	const QByteArray typeProp = QByteArray("option-info/") + nameUtf8 + "/type";
	info.type = getPropertyStr(typeProp.constData());
	const QByteArray defProp = QByteArray("option-info/") + nameUtf8 + "/default-value";
	info.defaultValue = getPropertyStr(defProp.constData());
	const QByteArray chProp = QByteArray("option-info/") + nameUtf8 + "/choices";
	if (_api->get_property && _api->free_node_contents) {
		MpvNode cnode{};
		if (_api->get_property(static_cast<mpv_handle*>(_handle), chProp.constData(), kMpvFormatNode, &cnode) >= 0) {
			if (cnode.format == kMpvFormatNodeArray && cnode.u.list) {
				for (int i = 0; i < cnode.u.list->num; ++i) {
					const auto &el = cnode.u.list->values[i];
					if (el.format == kMpvFormatString && el.u.string && el.u.string[0] != '\0') {
						info.choices.push_back(QString::fromUtf8(el.u.string));
					}
				}
			}
			_api->free_node_contents(&cnode);
		}
	}
	if (info.choices.isEmpty()) {
		const QString chRaw = getPropertyStr(chProp.constData()).trimmed();
		if (!chRaw.isEmpty()) {
			for (QString c : chRaw.split(',', Qt::SkipEmptyParts)) {
				c = c.trimmed();
				if (!c.isEmpty()) info.choices.push_back(c);
			}
		}
	}
	return info;
}

bool SgMpvPlayer::setMpvOptionOrProperty(const QString &name, const QString &value, QString *errOut) {
	if (!_initialized.load() || !_handle || !_api || name.isEmpty()) {
		if (errOut) *errOut = u"Player is not initialized."_q;
		return false;
	}
	const QByteArray k = name.toUtf8();
	const QByteArray v = value.toUtf8();
	int rc = -1;
	if (_api->set_property_string) {
		rc = _api->set_property_string(static_cast<mpv_handle*>(_handle), k.constData(), v.constData());
	}
	if (rc < 0 && _api->set_option_string) {
		rc = _api->set_option_string(static_cast<mpv_handle*>(_handle), k.constData(), v.constData());
	}
	if (rc < 0) {
		if (errOut && _api->error_string) {
			*errOut = QString::fromUtf8(_api->error_string(rc));
		}
		return false;
	}
	return true;
}

void SgMpvPlayer::applyCustomMpvOptions(const std::map<std::string, std::string> &opts) {
	if (!_initialized.load()) return;
	for (const auto &[k, v] : opts) {
		if (!k.empty()) {
			setMpvOptionOrProperty(QString::fromUtf8(k.data(), int(k.size())),
				QString::fromUtf8(v.data(), int(v.size())));
		}
	}
}


void SgMpvPlayer::appendPlaylistEntries(const QVector<MpvPlaylistItem> &entries, bool autoPlayIfEmpty) {
	if (entries.isEmpty()) {
		return;
	}
	const bool wasEmpty = _playlist.isEmpty();
	if (wasEmpty && autoPlayIfEmpty) {
		openPlaylistEntries(entries, 0);
		return;
	}
	if (wasEmpty && !autoPlayIfEmpty) {
		// v5.7.12: Queue directly into playlist without auto-playing or spawning mpv yet
		for (const auto &rawItem : entries) {
			const QString cleanUrl = rawItem.url.trimmed();
			if (cleanUrl.isEmpty()) continue;
			MpvPlaylistItem item = rawItem;
			item.url = cleanUrl;
			item.title = sanitizeDisplayTitle(rawItem.title, cleanUrl);
			item.current = false;
			item.playing = false;
			rememberSanitizedTitle(item.url, item.title);
			_playlist.append(item);
			if (_initialized.load()) {
				setPropertyStr("pause", u"yes"_q);
				commandAsync({ u"loadfile"_q, item.url, u"append"_q });
			}
		}
		savePersistentPlaylist();
		Q_EMIT playlistChanged(_playlist, _playlistPos);
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"INFO", "PLAYLIST_ADD",
			"queued_without_autoplay count=" + std::to_string(_playlist.size()));
		return;
	}
	if (!_initialized.load()) {
		initializeSoftwareRender(_onAngleFrameUpdate);
	}
	const auto rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
	const bool moveMode = (rs.mpv_playlist_readd_mode == "move_to_end");
	const int beforeCount = int(_playlist.size());
	int addedFresh = 0;
	int readdedDup = 0;
	for (const auto &rawItem : entries) {
		const QString cleanUrl = rawItem.url.trimmed();
		if (cleanUrl.isEmpty()) {
			continue;
		}
		MpvPlaylistItem item = rawItem;
		item.url = cleanUrl;
		item.title = sanitizeDisplayTitle(rawItem.title, cleanUrl);
		item.current = false;
		item.playing = false;
		rememberSanitizedTitle(item.url, item.title);

		int existingIdx = -1;
		for (int i = 0; i < _playlist.size(); ++i) {
			if (_playlist[i].url == cleanUrl) {
				existingIdx = i;
				break;
			}
		}

		// v5.7.11 (#173): Default "append" mode (MPC-HC/VLC standard) ALWAYS appends the re-added item
		// at the exact tail position where the user added it (so re-adding an already-present item NEVER silently no-ops!).
		if (existingIdx >= 0 && moveMode) {
			const int targetIdx = int(_playlist.size()) - 1;
			if (existingIdx != targetIdx) {
				const auto existingItem = _playlist.takeAt(existingIdx);
				_playlist.append(existingItem);
				if (_playlistPos == existingIdx) {
					_playlistPos = targetIdx;
				} else if (_playlistPos > existingIdx && _playlistPos <= targetIdx) {
					_playlistPos -= 1;
				}
				if (_initialized.load()) {
					commandAsync({ u"playlist-move"_q, QString::number(existingIdx), QString::number(_playlist.size()) });
				}
			}
			++readdedDup;
		} else {
			_playlist.append(item);
			if (_initialized.load()) {
				commandAsync({ u"loadfile"_q, item.url, u"append"_q });
			}
			if (existingIdx >= 0) {
				++readdedDup;
			} else {
				++addedFresh;
			}
		}
	}
	Q_EMIT playlistChanged(_playlist, _playlistPos);
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "PLAYLIST_ADD",
		"Appended batch mode=" + rs.mpv_playlist_readd_mode
		+ " before=" + std::to_string(beforeCount)
		+ " fresh=" + std::to_string(addedFresh)
		+ " readded_dup=" + std::to_string(readdedDup)
		+ " after=" + std::to_string(_playlist.size()));
}

// v5.7.10 (#160): Persistent background libmpv SW-render thumbnail engine.
// Uses vo=libmpv + MPV_RENDER_API_TYPE_SW (mpv_render_context_render directly into QImage RGBA).
namespace {

struct SgPersistentThumbEngine {
	using FnCreate = mpv_handle* (*)();
	using FnSetOpt = int (*)(mpv_handle*, const char*, const char*);
	using FnInit = int (*)(mpv_handle*);
	using FnCmd = int (*)(mpv_handle*, const char**);
	using FnWait = MpvEvent* (*)(mpv_handle*, double);
	using FnDestroy = void (*)(mpv_handle*);
	using FnRenderCreate = int (*)(mpv_render_context**, mpv_handle*, MpvRenderParam*);
	using FnRenderUpdate = uint64_t (*)(mpv_render_context*);
	using FnRenderExec = int (*)(mpv_render_context*, MpvRenderParam*);
	using FnRenderFree = void (*)(mpv_render_context*);

	std::mutex mu;
	std::mutex cacheMu;
	QString cacheUrl;
	std::unordered_map<int, QImage> thumbCache;
	std::deque<int> cacheLru;
	static constexpr size_t kMaxThumbCache = 180;
	QLibrary lib;
	bool libLoaded = false;
	FnCreate fnCreate = nullptr;
	FnSetOpt fnSetOpt = nullptr;
	FnInit fnInit = nullptr;
	FnCmd fnCmd = nullptr;
	FnWait fnWait = nullptr;
	FnDestroy fnDestroy = nullptr;
	FnRenderCreate fnRenderCreate = nullptr;
	FnRenderUpdate fnRenderUpdate = nullptr;
	FnRenderExec fnRenderExec = nullptr;
	FnRenderFree fnRenderFree = nullptr;
	mpv_handle *handle = nullptr;
	mpv_render_context *renderCtx = nullptr;
	QString openUrl;

	bool ensureLib() {
		if (libLoaded) return true;
		const QString appDir = QCoreApplication::applicationDirPath();
		const QStringList cands = {
			appDir + u"/libmpv-2.dll"_q,
			appDir + u"/mpv-2.dll"_q,
			u"libmpv-2.dll"_q,
			u"mpv-2.dll"_q,
		};
		for (const auto &c : cands) {
			lib.setFileName(c);
			if (lib.load()) {
				fnCreate = reinterpret_cast<FnCreate>(lib.resolve("mpv_create"));
				fnSetOpt = reinterpret_cast<FnSetOpt>(lib.resolve("mpv_set_option_string"));
				fnInit = reinterpret_cast<FnInit>(lib.resolve("mpv_initialize"));
				fnCmd = reinterpret_cast<FnCmd>(lib.resolve("mpv_command"));
				fnWait = reinterpret_cast<FnWait>(lib.resolve("mpv_wait_event"));
				fnDestroy = reinterpret_cast<FnDestroy>(lib.resolve("mpv_terminate_destroy"));
				fnRenderCreate = reinterpret_cast<FnRenderCreate>(lib.resolve("mpv_render_context_create"));
				fnRenderUpdate = reinterpret_cast<FnRenderUpdate>(lib.resolve("mpv_render_context_update"));
				fnRenderExec = reinterpret_cast<FnRenderExec>(lib.resolve("mpv_render_context_render"));
				fnRenderFree = reinterpret_cast<FnRenderFree>(lib.resolve("mpv_render_context_free"));
				if (fnCreate && fnSetOpt && fnInit && fnCmd && fnWait && fnDestroy && fnRenderCreate && fnRenderExec && fnRenderFree) {
					libLoaded = true;
					return true;
				}
				lib.unload();
			}
		}
		return false;
	}

	void destroyHandleLocked() {
		if (renderCtx && fnRenderFree) {
			fnRenderFree(renderCtx);
		}
		renderCtx = nullptr;
		if (handle && fnDestroy) {
			fnDestroy(handle);
		}
		handle = nullptr;
		openUrl.clear();
	}

	bool ensureHandleLocked(const QString &url) {
		if (!ensureLib()) return false;
		if (handle && renderCtx && openUrl == url) {
			return true;
		}
		if (!handle || !renderCtx) {
			destroyHandleLocked();
			handle = fnCreate();
			if (!handle) return false;
			fnSetOpt(handle, "vo", "libmpv");
			fnSetOpt(handle, "ao", "null");
			fnSetOpt(handle, "aid", "no");
			fnSetOpt(handle, "sid", "no");
			fnSetOpt(handle, "vid", "auto");
			fnSetOpt(handle, "hwdec", "no");
			fnSetOpt(handle, "pause", "yes");
			fnSetOpt(handle, "keep-open", "yes");
			fnSetOpt(handle, "hr-seek", "yes");
			fnSetOpt(handle, "hr-seek-framedrop", "yes");
			fnSetOpt(handle, "vd-lavc-fast", "yes");
			fnSetOpt(handle, "vd-lavc-threads", "4");
			fnSetOpt(handle, "sws-scaler", "fast-bilinear");
			fnSetOpt(handle, "demuxer-readahead-secs", "2");
			fnSetOpt(handle, "demuxer-max-bytes", "16MiB");
			fnSetOpt(handle, "demuxer-max-back-bytes", "8MiB");
			fnSetOpt(handle, "demuxer-lavf-o", "fflags=+fastseek");
			fnSetOpt(handle, "cache", "yes");
			fnSetOpt(handle, "network-timeout", "6");
			fnSetOpt(handle, "msg-level", "all=no");
			fnSetOpt(handle, "terminal", "no");
			if (fnInit(handle) < 0) {
				destroyHandleLocked();
				return false;
			}
			MpvRenderParam rparams[] = {
				{ kMpvRenderParamApiType, const_cast<char*>("sw") },
				{ kMpvRenderParamInvalid, nullptr },
			};
			if (fnRenderCreate(&renderCtx, handle, rparams) < 0 || !renderCtx) {
				destroyHandleLocked();
				return false;
			}
		}
		const QByteArray urlUtf8 = url.toUtf8();
		const char *loadCmd[] = { "loadfile", urlUtf8.constData(), "replace", nullptr };
		if (fnCmd(handle, loadCmd) < 0) {
			destroyHandleLocked();
			return false;
		}
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
		bool loaded = false;
		while (std::chrono::steady_clock::now() < deadline) {
			MpvEvent *ev = fnWait(handle, 0.04);
			if (!ev) break;
			if (ev->event_id == kMpvEventFileLoaded || ev->event_id == kMpvEventPlaybackRestart) {
				loaded = true;
				break;
			}
			if (ev->event_id == kMpvEventEndFile || ev->event_id == kMpvEventShutdown) {
				break;
			}
		}
		if (!loaded) {
			destroyHandleLocked();
			return false;
		}
		openUrl = url;
		return true;
	}

	QImage lookupCache(const QString &url, double sec) {
		const int key = int(std::llround(std::max(0.0, sec)));
		std::lock_guard<std::mutex> clk(cacheMu);
		if (cacheUrl != url) return {};
		auto it = thumbCache.find(key);
		return (it != thumbCache.end()) ? it->second : QImage();
	}

	void storeCache(const QString &url, double sec, const QImage &img) {
		if (img.isNull()) return;
		const int key = int(std::llround(std::max(0.0, sec)));
		std::lock_guard<std::mutex> clk(cacheMu);
		if (cacheUrl != url) {
			cacheUrl = url;
			thumbCache.clear();
			cacheLru.clear();
		}
		if (thumbCache.find(key) == thumbCache.end()) {
			if (cacheLru.size() >= kMaxThumbCache) {
				thumbCache.erase(cacheLru.front());
				cacheLru.pop_front();
			}
			cacheLru.push_back(key);
		}
		thumbCache[key] = img;
	}

	void prewarm(const QString &url) {
		if (url.isEmpty()) return;
		std::lock_guard<std::mutex> lk(mu);
		if (openUrl == url && handle && renderCtx) return;
		const auto t0 = std::chrono::steady_clock::now();
		const bool ok = ensureHandleLocked(url);
		const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - t0).count();
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"DEBUG", "THUMB",
			"Prewarm thumbnailer ok=" + std::string(ok ? "1" : "0") + " latency=" + std::to_string(ms) + "ms");
	}

	QImage extractImage(const QString &url, double sec, int width, int height,
		const std::atomic<uint64_t> *latestGen = nullptr, uint64_t myGen = 0) {
		if (QImage cached = lookupCache(url, sec); !cached.isNull()) {
			return cached;
		}
		if (latestGen && latestGen->load(std::memory_order_relaxed) != myGen) {
			return {};
		}
		std::lock_guard<std::mutex> lk(mu);
		if (latestGen && latestGen->load(std::memory_order_relaxed) != myGen) {
			return {};
		}
		const auto t0 = std::chrono::steady_clock::now();
		if (!ensureHandleLocked(url)) {
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"WARN", "THUMB", "SW thumbnailer ensureHandle failed for url");
			return {};
		}
		// Drain any stale pending events before issuing exact seek (#187)
		while (true) {
			MpvEvent *staleEv = fnWait(handle, 0.0);
			if (!staleEv || staleEv->event_id == 0) break;
		}
		const QByteArray secStr = QByteArray::number(std::max(0.0, sec), 'f', 2);
		const char *seekCmd[] = { "seek", secStr.constData(), "absolute+exact", nullptr };
		if (fnCmd(handle, seekCmd) < 0) {
			destroyHandleLocked();
			return {};
		}
		bool seekCompleted = false;
		const auto seekDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2200);
		while (std::chrono::steady_clock::now() < seekDeadline) {
			if (latestGen && latestGen->load(std::memory_order_relaxed) != myGen) {
				return {};
			}
			MpvEvent *ev = fnWait(handle, 0.025);
			if (!ev || ev->event_id == 0) continue; // MPV_EVENT_NONE: keep waiting for exact frame!
			if (ev->event_id == kMpvEventPlaybackRestart) {
				seekCompleted = true;
				break;
			}
			if (ev->event_id == kMpvEventEndFile || ev->event_id == kMpvEventShutdown) {
				break;
			}
		}
		if (!seekCompleted) {
			return {};
		}
		if (fnRenderUpdate) {
			fnRenderUpdate(renderCtx);
		}
		const int w = std::clamp(width, 96, 480);
		const int h = std::clamp(height, 54, 270);
		QImage img(w, h, QImage::Format_RGBA8888);
		img.fill(Qt::black);
		int swSize[2] = { w, h };
		size_t stride = static_cast<size_t>(img.bytesPerLine());
		MpvRenderParam renderParams[] = {
			{ kMpvRenderParamSwSize, swSize },
			{ kMpvRenderParamSwFormat, const_cast<char*>("rgba") },
			{ kMpvRenderParamSwStride, &stride },
			{ kMpvRenderParamSwPointer, img.bits() },
			{ kMpvRenderParamInvalid, nullptr },
		};
		const int rc = fnRenderExec(renderCtx, renderParams);
		const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - t0).count();
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"DEBUG", "THUMB",
			"Exact SW-Render thumbnailer t=" + std::to_string(int(sec)) + "s rc=" + std::to_string(rc)
			+ " size=" + std::to_string(w) + "x" + std::to_string(h)
			+ " latency=" + std::to_string(ms) + "ms");
		if (rc < 0) {
			return {};
		}
		storeCache(url, sec, img);
		return img;
	}

	void reset() {
		std::lock_guard<std::mutex> lk(mu);
		destroyHandleLocked();
		std::lock_guard<std::mutex> clk(cacheMu);
		cacheUrl.clear();
		thumbCache.clear();
		cacheLru.clear();
	}
};

SgPersistentThumbEngine &ThumbEngine() {
	static SgPersistentThumbEngine eng;
	return eng;
}

} // namespace

void SgMpvPlayer::resetThumbnailEngine() {
	ThumbEngine().reset();
}

void SgMpvPlayer::prewarmThumbnailEngine(const QString &url) {
	if (url.isEmpty()) return;
	std::thread([url] {
		ThumbEngine().prewarm(url);
	}).detach();
}

QImage SgMpvPlayer::lookupCachedThumbnail(const QString &url, double sec) {
	if (url.isEmpty()) return {};
	return ThumbEngine().lookupCache(url, sec);
}

QImage SgMpvPlayer::extractFrameImage(const QString &url, double sec, int width, int height, const std::atomic<uint64_t> *latestGen, uint64_t myGen) {
	if (url.isEmpty()) {
		return {};
	}
	return ThumbEngine().extractImage(url, sec, width, height, latestGen, myGen);
}

bool SgMpvPlayer::extractFrameToJpeg(const QString &url, double sec, const QString &outJpgPath) {
	if (url.isEmpty() || outJpgPath.isEmpty()) {
		return false;
	}
	const QImage img = ThumbEngine().extractImage(url, sec, 240, 135);
	return !img.isNull() && img.save(outJpgPath, "JPG", 82);
}

} // namespace Settings
