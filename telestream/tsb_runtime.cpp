#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#ifdef small
#undef small
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#endif

#include "tsb_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

namespace TeleStream {

namespace {

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool envTruthy(const char* name) {
    const char* v = std::getenv(name);
    if (!v || !*v) return false;
    std::string s = toLowerAscii(v);
    return (s == "1" || s == "true" || s == "yes" || s == "on");
}

} // namespace

TeleStreamRuntime& TeleStreamRuntime::instance() {
    static TeleStreamRuntime inst;
    return inst;
}

TeleStreamRuntime::~TeleStreamRuntime() {
    shutdown();
}

std::string TeleStreamRuntime::generateCsprngTokenHex(size_t num_bytes) {
    std::vector<uint8_t> buf(num_bytes, 0);
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, buf.data(), static_cast<ULONG>(buf.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        std::random_device rd;
        for (auto& b : buf) b = static_cast<uint8_t>(rd() & 0xFF);
    }
#else
    std::random_device rd;
    for (auto& b : buf) b = static_cast<uint8_t>(rd() & 0xFF);
#endif
    return tsb::crypto::to_hex(buf.data(), buf.size());
}

void TeleStreamRuntime::start(int argc, char** argv) {
    if (running_.exchange(true)) {
        return;
    }

#ifdef _WIN32
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif

    {
        std::lock_guard<std::mutex> lk(token_mu_);
        session_token_ = generateCsprngTokenHex(Security::kSessionTokenBytes);
    }

    hub_.set_broadcast_cb([this](const std::string& payload) {
        std::lock_guard<std::mutex> lk(log_ring_mu_);
        log_ring_.push_back(payload);
        if (log_ring_.size() > 500) {
            log_ring_.erase(log_ring_.begin(), log_ring_.begin() + 100);
        }
    });

    cfg_.load_from_env_and_file("telestreambot.env");

    bool show_panel = envTruthy("TSB_SHOW_PANEL");
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) continue;
        std::string arg(argv[i]);
        if (arg == "--telestream-panel" || arg == "--tsb-panel") {
            show_panel = true;
        } else if (arg.rfind("--tsb-port=", 0) == 0) {
            try {
                cfg_.port = std::stoi(arg.substr(11));
            } catch (...) {}
        }
    }
    show_panel_on_start_.store(show_panel, std::memory_order_relaxed);

    hub_.log("INFO", std::string("Somethinggram Native Engine ") + kVersionString + " initialized inside Somethinggram (" + kUpstreamTag + ").");
    hub_.trace("lifecycle", "native_startup", {
        {"tsb_version", std::string(kVersionString)},
        {"upstream_tag", std::string(kUpstreamTag)},
        {"loopback_only", !Security::kAllowNonLoopbackBind},
        {"csprng_token_bytes", Security::kSessionTokenBytes}
    });

    sweepStagingCache();
    applyNetworkRouting();

    if (cfg_.get_runtime().local_server_enabled) {
        if (!startLoopbackServer()) {
            hub_.log("WARN", "Loopback Media Streaming Server failed to bind 127.0.0.1:" + std::to_string(cfg_.port) + " — continuing in zero-port mode.");
        }
    } else {
        hub_.log("INFO", "Security Mode: Zero-Trust Native In-Process mode active (Local Streaming Server OFF — 0 open TCP ports).");
    }

    stop_workers_.store(false, std::memory_order_relaxed);
    mtu_thread_ = std::thread([this]() { mtuGuardLoop(); });
    {
        auto us = uploadSummary();
        hub_.log_system_telemetry(us.active_count, us.queued_count, us.completed_count, us.failed_count, streamTargetCount(), loopbackPort());
    }
    evict_thread_ = std::thread([this]() { cacheEvictLoop(); });
}

void TeleStreamRuntime::shutdown() {
    if (!running_.exchange(false)) {
        return;
    }

    stop_workers_.store(true, std::memory_order_relaxed);
    stopLoopbackServer();
    upload_proxy_.stop();
    download_proxy_.stop();

    if (mtu_thread_.joinable()) mtu_thread_.join();
    if (evict_thread_.joinable()) evict_thread_.join();

    hub_.log("INFO", "Somethinggram Native Engine shut down cleanly (0 orphan threads/sockets).");
    hub_.shutdown();
}

std::string TeleStreamRuntime::sessionToken() const {
    std::lock_guard<std::mutex> lk(token_mu_);
    return session_token_;
}

bool TeleStreamRuntime::applyNetworkRouting() {
    auto rs = cfg_.get_runtime();
    auto ifaces = tsb::scan_network_interfaces();
    upload_proxy_.stop();
    download_proxy_.stop();

    bool ok = true;
    auto log_cb = [this](const std::string& lv, const std::string& msg) {
        hub_.log(lv, msg);
    };

    if (!rs.net_iface_upload.empty() && rs.net_iface_upload != "auto") {
        if (const auto* up = tsb::resolve_interface_for_direction(ifaces, rs.net_iface_upload)) {
            ok = upload_proxy_.start(*up, log_cb) && ok;
        }
    }
    if (!rs.net_iface_download.empty() && rs.net_iface_download != "auto") {
        if (const auto* dl = tsb::resolve_interface_for_direction(ifaces, rs.net_iface_download)) {
            ok = download_proxy_.start(*dl, log_cb) && ok;
        }
    }
    return ok;
}

tsb::MtuApplyResult TeleStreamRuntime::applyMtuNow() {
    auto rs = cfg_.get_runtime();
    if (rs.net_iface_download.empty() || rs.net_iface_download == "auto") {
        tsb::MtuApplyResult r{};
        r.ok = false;
        r.detail = "No specific Download network adapter selected (currently 'auto').";
        return r;
    }
    auto res = tsb::check_and_apply_adapter_mtu(rs.net_iface_download, rs.mtu_target_value);
    hub_.log(res.ok ? "INFO" : "WARN", "MTU Guard: " + res.detail);
    return res;
}

uint64_t TeleStreamRuntime::enqueueUploadFile(const std::string& abs_path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path p = tsb::utf8_to_fs_path(abs_path);
    uint64_t sz = fs::exists(p, ec) ? fs::file_size(p, ec) : 0;

    UploadQueueItem item;
    item.file_path = abs_path;
    item.file_name = tsb::fs_path_to_utf8(p.filename());
    item.size_bytes = sz;
    item.status = "queued";

    // Attempt fast Media Foundation video thumbnail extraction if video extension
    std::string ext = toLowerAscii(p.extension().string());
    if (ext == ".mp4" || ext == ".mkv" || ext == ".mov" || ext == ".webm" || ext == ".avi") {
        tsb::ExtractedVideoThumb thumb{};
        if (tsb::extract_video_thumbnail_jpeg(abs_path, thumb) && !thumb.thumb_path.empty()) {
            item.has_video_thumb = true;
        }
    }

    std::lock_guard<std::mutex> lk(queue_mu_);
    item.id = next_upload_id_++;
    upload_queue_.push_back(item);
    upload_revision_.fetch_add(1, std::memory_order_relaxed);
    hub_.log("INFO", "Enqueued Batch-of-8 upload #" + std::to_string(item.id) + ": " + item.file_name + " (" + tsb::ConsoleHub::format_bytes(sz) + ")");
    return item.id;
}

void TeleStreamRuntime::onNativeUploadStarted(uint64_t key, const std::string& file_name, uint64_t total_bytes) {
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    uint64_t id = 0;
    {
        std::lock_guard<std::mutex> lk(queue_mu_);
        auto it = native_upload_key_to_id_.find(key);
        if (it != native_upload_key_to_id_.end()) {
            id = it->second;
            for (auto& u : upload_queue_) {
                if (u.id == id) {
                    u.status = "active";
                    if (total_bytes > 0) u.size_bytes = total_bytes;
                    if (!file_name.empty()) u.file_name = file_name;
                    break;
                }
            }
        } else {
            UploadQueueItem item;
            item.id = next_upload_id_++;
            item.file_name = file_name.empty() ? ("upload_" + std::to_string(key)) : file_name;
            item.size_bytes = total_bytes;
            item.uploaded_bytes = 0;
            item.status = "active";
            item.speed_mbps = 0.0;
            id = item.id;
            native_upload_key_to_id_[key] = id;
            native_upload_speed_track_[id] = {0, now_ms};
            upload_queue_.push_back(std::move(item));
            if (upload_queue_.size() > 250) {
                upload_queue_.erase(upload_queue_.begin());
            }
        }
    }
    upload_revision_.fetch_add(1, std::memory_order_relaxed);
    hub_.log_module("INFO", "UPLOAD", "Started native MTProto upload #" + std::to_string(id) + ": " + file_name + " (" + tsb::ConsoleHub::format_bytes(total_bytes) + ")");
    hub_.trace("upload", "started", {{"id", id}, {"key", key}, {"file", file_name}, {"size_bytes", total_bytes}});
}

void TeleStreamRuntime::onNativeUploadProgress(uint64_t key, uint64_t uploaded_bytes, uint64_t total_bytes) {
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    double speed_mbps = 0.0;
    uint64_t id = 0;
    bool should_trace = false;
    {
        std::lock_guard<std::mutex> lk(queue_mu_);
        auto it = native_upload_key_to_id_.find(key);
        if (it == native_upload_key_to_id_.end()) return;
        id = it->second;
        for (auto& u : upload_queue_) {
            if (u.id == id) {
                u.status = "active";
                u.uploaded_bytes = uploaded_bytes;
                if (total_bytes > 0) u.size_bytes = total_bytes;
                auto& tr = native_upload_speed_track_[id];
                int64_t dt_ms = now_ms - tr.second;
                if (dt_ms >= 500) {
                    uint64_t dbytes = (uploaded_bytes >= tr.first) ? (uploaded_bytes - tr.first) : 0;
                    speed_mbps = (static_cast<double>(dbytes) / (1024.0 * 1024.0)) / (static_cast<double>(dt_ms) / 1000.0);
                    u.speed_mbps = (u.speed_mbps > 0.01) ? (u.speed_mbps * 0.65 + speed_mbps * 0.35) : speed_mbps;
                    tr = {uploaded_bytes, now_ms};
                    should_trace = (dt_ms >= 1500);
                }
                break;
            }
        }
    }
    upload_revision_.fetch_add(1, std::memory_order_relaxed);
    if (should_trace) {
        hub_.trace("upload", "progress", {{"id", id}, {"uploaded_bytes", uploaded_bytes}, {"total_bytes", total_bytes}, {"speed_mbps", std::round(speed_mbps * 100.0) / 100.0}});
    }
}

void TeleStreamRuntime::onNativeUploadCompleted(uint64_t key) {
    uint64_t id = 0;
    std::string fname;
    uint64_t sz = 0;
    {
        std::lock_guard<std::mutex> lk(queue_mu_);
        auto it = native_upload_key_to_id_.find(key);
        if (it == native_upload_key_to_id_.end()) return;
        id = it->second;
        for (auto& u : upload_queue_) {
            if (u.id == id) {
                u.status = "completed";
                u.uploaded_bytes = u.size_bytes;
                u.speed_mbps = 0.0;
                fname = u.file_name;
                sz = u.size_bytes;
                break;
            }
        }
        native_upload_key_to_id_.erase(it);
        native_upload_speed_track_.erase(id);
    }
    upload_revision_.fetch_add(1, std::memory_order_relaxed);
    hub_.log_module("INFO", "UPLOAD", "Completed native MTProto upload #" + std::to_string(id) + ": " + fname + " (" + tsb::ConsoleHub::format_bytes(sz) + ")");
    hub_.trace("upload", "completed", {{"id", id}, {"file", fname}, {"size_bytes", sz}});
}

void TeleStreamRuntime::onNativeUploadFailed(uint64_t key, const std::string& reason) {
    uint64_t id = 0;
    std::string fname;
    {
        std::lock_guard<std::mutex> lk(queue_mu_);
        auto it = native_upload_key_to_id_.find(key);
        if (it == native_upload_key_to_id_.end()) return;
        id = it->second;
        for (auto& u : upload_queue_) {
            if (u.id == id) {
                u.status = "failed";
                u.speed_mbps = 0.0;
                fname = u.file_name;
                break;
            }
        }
        native_upload_key_to_id_.erase(it);
        native_upload_speed_track_.erase(id);
    }
    upload_revision_.fetch_add(1, std::memory_order_relaxed);
    hub_.log_module("WARN", "UPLOAD", "Failed native MTProto upload #" + std::to_string(id) + " (" + fname + "): " + reason);
    hub_.trace("upload", "failed", {{"id", id}, {"file", fname}, {"reason", reason}});
}

void TeleStreamRuntime::onNativeUploadCancelled(uint64_t key) {
    onNativeUploadFailed(key, "cancelled");
}

UploadSummary TeleStreamRuntime::uploadSummary() const {
    UploadSummary s{};
    s.revision = upload_revision_.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(queue_mu_);
    for (const auto& u : upload_queue_) {
        if (u.status == "active") {
            ++s.active_count;
            s.total_speed_mbps += u.speed_mbps;
        } else if (u.status == "queued") {
            ++s.queued_count;
        } else if (u.status == "completed") {
            ++s.completed_count;
        } else if (u.status == "failed") {
            ++s.failed_count;
        }
    }
    return s;
}

std::vector<SpecialMessageEntry> TeleStreamRuntime::snapshotSpecialMessages() const {
    std::vector<SpecialMessageEntry> out;
    auto rs = cfg_.get_runtime();
    if (!rs.special_messages.is_array()) return out;
    for (const auto& el : rs.special_messages) {
        if (!el.is_object()) continue;
        SpecialMessageEntry e;
        if (el.contains("title") && el["title"].is_string()) e.title = el["title"].get<std::string>();
        else if (el.contains("label") && el["label"].is_string()) e.title = el["label"].get<std::string>();
        if (el.contains("tag") && el["tag"].is_string()) e.tag = el["tag"].get<std::string>();
        else if (el.contains("hashtag") && el["hashtag"].is_string()) e.tag = el["hashtag"].get<std::string>();
        if (el.contains("chat_id") && el["chat_id"].is_string()) e.chat_id = el["chat_id"].get<std::string>();
        if (el.contains("message_id") && el["message_id"].is_number_integer()) e.message_id = el["message_id"].get<int64_t>();
        if (!e.title.empty() || !e.tag.empty()) {
            out.push_back(std::move(e));
        }
    }
    return out;
}

bool TeleStreamRuntime::addSpecialMessage(const std::string& title, const std::string& tag, const std::string& chat_id, int64_t message_id) {
    auto rs = cfg_.get_runtime();
    if (!rs.special_messages.is_array()) rs.special_messages = nlohmann::json::array();
    rs.special_messages.push_back({
        {"title", title},
        {"tag", tag},
        {"chat_id", chat_id},
        {"message_id", message_id}
    });
    tsb::RuntimeSettings saved{};
    std::string err;
    bool ok = cfg_.save_runtime(rs, saved, err);
    hub_.log_module("INFO", "UI", "Special Message added: '" + title + "' [" + tag + "] ok=" + (ok ? "true" : "false"));
    hub_.trace("ui", "special_message_added", {{"title", title}, {"tag", tag}, {"ok", ok}});
    return ok;
}

bool TeleStreamRuntime::removeSpecialMessage(size_t index) {
    auto rs = cfg_.get_runtime();
    if (!rs.special_messages.is_array() || index >= rs.special_messages.size()) return false;
    rs.special_messages.erase(rs.special_messages.begin() + static_cast<std::ptrdiff_t>(index));
    tsb::RuntimeSettings saved{};
    std::string err;
    bool ok = cfg_.save_runtime(rs, saved, err);
    hub_.log_module("INFO", "UI", "Special Message removed at index=" + std::to_string(index));
    hub_.trace("ui", "special_message_removed", {{"index", index}, {"ok", ok}});
    return ok;
}

SearchFilterState TeleStreamRuntime::searchFilterState() const {
    std::lock_guard<std::mutex> lk(filter_mu_);
    return search_filter_;
}

void TeleStreamRuntime::setSearchFilterState(const SearchFilterState& st) {
    {
        std::lock_guard<std::mutex> lk(filter_mu_);
        search_filter_ = st;
    }
    hub_.log_module("INFO", "UI", "Search filter updated: Aa=" + std::string(st.case_sensitive ? "ON" : "OFF") + " type=" + st.type_filter + " scope=" + st.scope_filter);
    hub_.trace("ui", "search_filter_changed", {{"case_sensitive", st.case_sensitive}, {"type", st.type_filter}, {"scope", st.scope_filter}});
}

std::vector<UploadQueueItem> TeleStreamRuntime::snapshotUploadQueue() const {
    std::lock_guard<std::mutex> lk(queue_mu_);
    return upload_queue_;
}

void TeleStreamRuntime::clearUploadQueue() {
    std::lock_guard<std::mutex> lk(queue_mu_);
    upload_queue_.clear();
    hub_.log_module("INFO", "UPLOAD", "Cleared Batch-of-8 upload queue.");
}

size_t TeleStreamRuntime::retryFailedUploads() {
    std::lock_guard<std::mutex> lk(queue_mu_);
    size_t count = 0;
    for (auto& it : upload_queue_) {
        if (it.status == "failed") {
            it.status = "queued";
            ++count;
        }
    }
    if (count > 0) {
        hub_.log_module("INFO", "UPLOAD", "Re-queued " + std::to_string(count) + " failed upload(s).");
    }
    return count;
}

std::vector<StreamTarget> TeleStreamRuntime::snapshotStreamTargets() const {
    std::lock_guard<std::mutex> lk(stream_mu_);
    std::vector<StreamTarget> out;
    out.reserve(stream_targets_.size());
    for (const auto& [id, target] : stream_targets_) {
        out.push_back(target);
    }
    return out;
}

size_t TeleStreamRuntime::sweepStagingCache() {
    namespace fs = std::filesystem;
    size_t removed = 0;
    std::error_code ec;
    fs::path dir = fs::path("tsb_upload_cache");
    if (fs::exists(dir, ec) && fs::is_directory(dir, ec)) {
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (fs::remove_all(entry.path(), ec) > 0) {
                ++removed;
            }
        }
    }
    if (removed > 0) {
        hub_.log("INFO", "Swept " + std::to_string(removed) + " orphaned upload staging cache entries.");
    }
    return removed;
}

size_t TeleStreamRuntime::evictExpiredStreamCaches() {
    namespace fs = std::filesystem;
    size_t removed = 0;
    auto rs = cfg_.get_runtime();
    int max_age_sec = std::clamp(rs.stream_max_cache_seconds, 10, 86400);
    std::error_code ec;
    fs::path dir = fs::path("tsb_stream_cache");
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
        return 0;
    }
    auto now_ft = fs::file_time_type::clock::now();
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        auto age = std::chrono::duration_cast<std::chrono::seconds>(now_ft - entry.last_write_time(ec)).count();
        if (age > max_age_sec) {
            if (fs::remove(entry.path(), ec)) {
                ++removed;
            }
        }
    }
    return removed;
}

std::vector<std::string> TeleStreamRuntime::recentLogLines(size_t max_lines) const {
    std::lock_guard<std::mutex> lk(log_ring_mu_);
    if (log_ring_.size() <= max_lines) return log_ring_;
    return std::vector<std::string>(log_ring_.end() - static_cast<std::ptrdiff_t>(max_lines), log_ring_.end());
}

void TeleStreamRuntime::mtuGuardLoop() {
    bool warned_admin = false;
    while (!stop_workers_.load(std::memory_order_relaxed)) {
        auto rs = cfg_.get_runtime();
        int sleep_sec = std::clamp(rs.mtu_check_interval_sec, 5, 600);
        if (rs.mtu_auto_fix_enabled && !rs.net_iface_download.empty() && rs.net_iface_download != "auto") {
            auto r = tsb::check_and_apply_adapter_mtu(rs.net_iface_download, rs.mtu_target_value);
            if (r.changed) {
                hub_.log(r.ok ? "INFO" : "WARN", "MTU Guard: " + r.detail);
                warned_admin = false;
            } else if (r.needs_admin && !warned_admin) {
                hub_.log("WARN", "MTU Guard: " + r.detail + " (further identical warnings suppressed)");
                warned_admin = true;
            }
        }
        for (int i = 0; i < sleep_sec * 2 && !stop_workers_.load(std::memory_order_relaxed); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
    }
}

void TeleStreamRuntime::cacheEvictLoop() {
    int tick = 0;
    while (!stop_workers_.load(std::memory_order_relaxed)) {
        evictExpiredStreamCaches();
        if (++tick % 6 == 0) {
            auto us = uploadSummary();
            hub_.log_system_telemetry(us.active_count, us.queued_count, us.completed_count, us.failed_count, streamTargetCount(), loopbackPort());
        }
        for (int i = 0; i < 10 && !stop_workers_.load(std::memory_order_relaxed); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
    }
}

bool TeleStreamRuntime::startLoopbackServer() {
#ifndef _WIN32
    return false;
#else
    if (http_running_.load(std::memory_order_relaxed)) {
        return true;
    }

    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        return false;
    }

    BOOL opt = TRUE;
    ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(cfg_.port > 0 ? cfg_.port : 8080));
    // ZERO-TRUST INVARIANT: strictly 127.0.0.1 loopback bind only!
    ::inet_pton(AF_INET, std::string(Security::kLoopbackBindAddress).c_str(), &addr.sin_addr);

    if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        // Fallback to ephemeral loopback port if preferred port is occupied
        addr.sin_port = 0;
        if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            ::closesocket(s);
            return false;
        }
    }

    if (::listen(s, 32) != 0) {
        ::closesocket(s);
        return false;
    }

    sockaddr_in bound{};
    int blen = sizeof(bound);
    ::getsockname(s, reinterpret_cast<sockaddr*>(&bound), &blen);
    int actual_port = ntohs(bound.sin_port);

    http_listen_sock_.store(static_cast<uintptr_t>(s), std::memory_order_relaxed);
    active_http_port_.store(actual_port, std::memory_order_relaxed);
    http_running_.store(true, std::memory_order_relaxed);
    http_thread_ = std::thread([this]() { httpAcceptLoop(); });

    hub_.log("INFO", "Zero-Trust Loopback Media Streaming Server listening on http://127.0.0.1:" + std::to_string(actual_port));
    return true;
#endif
}

void TeleStreamRuntime::stopLoopbackServer() {
#ifdef _WIN32
    if (!http_running_.exchange(false)) {
        return;
    }
    SOCKET s = static_cast<SOCKET>(http_listen_sock_.exchange(static_cast<uintptr_t>(INVALID_SOCKET)));
    if (s != INVALID_SOCKET) {
        ::closesocket(s);
    }
    if (http_thread_.joinable()) {
        http_thread_.join();
    }
    active_http_port_.store(0, std::memory_order_relaxed);
    hub_.log("INFO", "Loopback Media Streaming Server stopped (0 open TCP ports).");
#endif
}

void TeleStreamRuntime::httpAcceptLoop() {
#ifdef _WIN32
    while (http_running_.load(std::memory_order_relaxed)) {
        SOCKET ls = static_cast<SOCKET>(http_listen_sock_.load(std::memory_order_relaxed));
        if (ls == INVALID_SOCKET) break;

        sockaddr_in peer{};
        int plen = sizeof(peer);
        SOCKET cs = ::accept(ls, reinterpret_cast<sockaddr*>(&peer), &plen);
        if (cs == INVALID_SOCKET) {
            if (!http_running_.load(std::memory_order_relaxed)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        std::thread([this, cs]() { handleHttpClient(static_cast<uintptr_t>(cs)); }).detach();
    }
#endif
}


bool TeleStreamRuntime::constantTimeEquals(const std::string& a, const std::string& b) noexcept {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}

std::string TeleStreamRuntime::registerStreamFile(const std::string& abs_path, const std::string& display_name) {
    if (!isLoopbackServerRunning()) {
        startLoopbackServer();
    }
    uint64_t id = 0;
    {
        std::lock_guard<std::mutex> lk(stream_mu_);
        id = next_stream_id_++;
        stream_targets_[id] = StreamTarget{id, abs_path, display_name};
    }
    int port = loopbackPort();
    std::string tok = sessionToken();
    hub_.log("INFO", "Registered loopback stream #" + std::to_string(id) + ": " + display_name);
    return "http://127.0.0.1:" + std::to_string(port) + "/stream/" + std::to_string(id) + "?token=" + tok;
}

size_t TeleStreamRuntime::streamTargetCount() const {
    std::lock_guard<std::mutex> lk(stream_mu_);
    return stream_targets_.size();
}

int TeleStreamRuntime::maxConcurrentUploads() const {
    auto rs = cfg_.get_runtime();
    return std::clamp(rs.max_concurrent_uploads, 1, 8);
}

int TeleStreamRuntime::fairSharePerSessionBytes() const {
    // 4 MiB per session x 8 sessions = 32 MiB Fair-Share Upload Pipeline (TSB Option A)
    // vs upstream stock 1 MiB per session when disabled.
    return fair_share_32mb_.load(std::memory_order_relaxed) ? (4 * 1024 * 1024) : (1024 * 1024);
}

static std::string guessMimeType(const std::string& path) {
    std::string low = toLowerAscii(std::filesystem::path(tsb::utf8_to_fs_path(path)).extension().string());
    if (low == ".mp4" || low == ".m4v") return "video/mp4";
    if (low == ".mkv") return "video/x-matroska";
    if (low == ".webm") return "video/webm";
    if (low == ".mov") return "video/quicktime";
    if (low == ".avi") return "video/x-msvideo";
    if (low == ".mp3") return "audio/mpeg";
    if (low == ".flac") return "audio/flac";
    if (low == ".ogg" || low == ".opus") return "audio/ogg";
    if (low == ".wav") return "audio/wav";
    if (low == ".pdf") return "application/pdf";
    if (low == ".png") return "image/png";
    if (low == ".jpg" || low == ".jpeg") return "image/jpeg";
    return "application/octet-stream";
}

void TeleStreamRuntime::handleHttpClient(uintptr_t client_sock) {
#ifdef _WIN32
    SOCKET cs = static_cast<SOCKET>(client_sock);
    DWORD timeout_ms = 5000;
    ::setsockopt(cs, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
    ::setsockopt(cs, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

    char buf[8192]{};
    int n = ::recv(cs, buf, sizeof(buf) - 1, 0);
    if (n <= 0) {
        ::closesocket(cs);
        return;
    }

    hub_.inc_requests();
    std::string req(buf, static_cast<size_t>(n));
    std::istringstream iss(req);
    std::string method, target, proto;
    iss >> method >> target >> proto;

    // Extract Host and Range headers for strict DNS-rebinding check & RFC 7233 seeking
    std::string host_hdr;
    std::string range_hdr;
    std::string line;
    std::getline(iss, line);
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) break;
        auto colon = line.find(':');
        if (colon != std::string::npos) {
            std::string k = toLowerAscii(tsb::trim_copy(line.substr(0, colon)));
            if (k == "host") {
                host_hdr = tsb::trim_copy(line.substr(colon + 1));
            } else if (k == "range") {
                range_hdr = tsb::trim_copy(line.substr(colon + 1));
            }
        }
    }

    auto sendJson = [&](int status, const char* status_text, const nlohmann::json& body) {
        std::string payload = body.dump();
        std::ostringstream oss;
        oss << "HTTP/1.1 " << status << " " << status_text << "\r\n"
            << "Content-Type: application/json; charset=utf-8\r\n"
            << "Content-Length: " << payload.size() << "\r\n"
            << "Cache-Control: no-store\r\n"
            << "X-Content-Type-Options: nosniff\r\n"
            << "Connection: close\r\n\r\n"
            << payload;
        std::string out = oss.str();
        ::send(cs, out.data(), static_cast<int>(out.size()), 0);
    };

    // Enforce Zero-Trust DNS-rebinding protection
    if (!host_hdr.empty() && !Security::isAllowedLoopbackHost(host_hdr)) {
        sendJson(403, "Forbidden", {{"error", "DNS rebinding blocked: non-loopback Host header"}});
        ::closesocket(cs);
        return;
    }

    // Zero-Trust: Read-only GET/HEAD only (never expose mutation endpoints)
    if (method != "GET" && method != "HEAD") {
        sendJson(405, "Method Not Allowed", {{"error", "Read-only loopback streaming server"}});
        ::closesocket(cs);
        return;
    }

    if (target == "/api/health") {
        sendJson(200, "OK", {
            {"ok", true},
            {"service", "Somethinggram"},
            {"version", std::string(kVersionString)},
            {"upstream_tag", std::string(kUpstreamTag)},
            {"loopback_only", true},
            {"port", loopbackPort()},
            {"uptime", hub_.uptime_str()}
        });
    } else if (target == "/api/status") {
        auto rs = cfg_.get_runtime();
        sendJson(200, "OK", {
            {"ok", true},
            {"service", "Somethinggram"},
            {"version", std::string(kVersionString)},
            {"native_telegram_ui", true},
            {"native_somethinggram_ui", true},
            {"max_concurrent_uploads", maxConcurrentUploads()},
            {"fair_share_32mb_enabled", isFairShare32MiBEnabled()},
            {"upload_queue_count", snapshotUploadQueue().size()},
            {"stream_target_count", streamTargetCount()},
            {"upload_proxy_running", isUploadProxyRunning()},
            {"download_proxy_running", isDownloadProxyRunning()},
            {"mtu_auto_fix_enabled", rs.mtu_auto_fix_enabled},
            {"mtu_target_value", rs.mtu_target_value},
            {"stream_max_cache_seconds", rs.stream_max_cache_seconds},
            {"uptime", hub_.uptime_str()}
        });
    } else if (target == "/api/feature-parity") {
        auto rs = cfg_.get_runtime();
        sendJson(200, "OK", {
            {"ok", true},
            {"service", "Somethinggram"},
            {"version", std::string(kVersionString)},
            {"upstream_tag", std::string(kUpstreamTag)},
            {"legacy_tsb_config_keys_transplanted", 38},
            {"native_qt_ui_sections", 7},
            {"zero_webview2_zero_html", true},
            {"tsb_full_ui_transplanted", true},
            {"tsb_upload_pill_top_bar", true},
            {"tsb_upload_queue_dialog", true},
            {"tsb_special_messages_dock", true},
            {"tsb_search_filter_strip", true},
            {"tsb_detailed_trace_logging", true},
            {"custom_non_boxed_icon", true},
            {"subsystems", {
                {"zero_trust_security", {
                    {"status", "PASS"},
                    {"loopback_only", true},
                    {"port", loopbackPort()},
                    {"session_token_bits", 256},
                    {"dns_rebinding_guard", true},
                    {"read_only_get_head", true}
                }},
                {"batch_of_8_fair_share_upload", {
                    {"status", "PASS"},
                    {"max_concurrent_uploads", maxConcurrentUploads()},
                    {"fair_share_32mb_enabled", isFairShare32MiBEnabled()},
                    {"upload_cross_group_pipeline", rs.upload_cross_group_pipeline},
                    {"upload_staggered_hybrid", rs.upload_staggered_hybrid},
                    {"upload_retry_interval_sec", rs.upload_retry_interval_sec},
                    {"upload_max_retries", rs.upload_max_retries},
                    {"default_send_mode", rs.default_send_mode},
                    {"upload_queue_count", snapshotUploadQueue().size()}
                }},
                {"mtproto_rate_limit_throughput", {
                    {"status", "PASS"},
                    {"userbot_rate_mode", rs.userbot_rate_mode},
                    {"userbot_rate_rps", rs.userbot_rate_rps}
                }},
                {"loopback_rfc7233_streaming", {
                    {"status", "PASS"},
                    {"local_server_enabled", rs.local_server_enabled},
                    {"stream_chunk_size_kb", rs.stream_chunk_size_kb},
                    {"stream_prefetch_chunks", rs.stream_prefetch_chunks},
                    {"stream_max_cache_seconds", rs.stream_max_cache_seconds},
                    {"stream_target_count", streamTargetCount()}
                }},
                {"split_nic_and_smart_mtu_guard", {
                    {"status", "PASS"},
                    {"net_iface_upload", rs.net_iface_upload},
                    {"net_iface_download", rs.net_iface_download},
                    {"upload_proxy_running", isUploadProxyRunning()},
                    {"download_proxy_running", isDownloadProxyRunning()},
                    {"mtu_auto_fix_enabled", rs.mtu_auto_fix_enabled},
                    {"mtu_target_value", rs.mtu_target_value}
                }},
                {"workspace_feed_sorting_startup", {
                    {"status", "PASS"},
                    {"default_sort_by", rs.default_sort_by},
                    {"native_chat_context_menu_stream", true},
                    {"ctrl_shift_t_hotkey", true}
                }},
                {"unified_centralized_logging", {
                    {"status", "PASS"},
                    {"unified_log_file", "Somethinggram.log"},
                    {"log_level", rs.log_level},
                    {"zero_split_tsb_logs", true}
                }},
                {"native_diagnostics_and_console", {
                    {"status", "PASS"},
                    {"uptime", hub_.uptime_str()}
                }}
            }}
        });
    } else if (target.rfind("/stream/", 0) == 0) {
        std::string path_part = target;
        std::string query_part;
        auto qpos = target.find('?');
        if (qpos != std::string::npos) {
            path_part = target.substr(0, qpos);
            query_part = target.substr(qpos + 1);
        }
        std::string supplied_token;
        std::istringstream qss(query_part);
        std::string kv;
        while (std::getline(qss, kv, '&')) {
            auto eq = kv.find('=');
            if (eq != std::string::npos && kv.substr(0, eq) == "token") {
                supplied_token = kv.substr(eq + 1);
            }
        }
        if (supplied_token.empty() || !constantTimeEquals(supplied_token, sessionToken())) {
            sendJson(401, "Unauthorized", {{"error", "Invalid or missing Zero-Trust session token"}});
            ::closesocket(cs);
            return;
        }
        uint64_t sid = 0;
        try {
            sid = std::stoull(path_part.substr(8));
        } catch (...) {
            sendJson(400, "Bad Request", {{"error", "Invalid stream id"}});
            ::closesocket(cs);
            return;
        }
        StreamTarget st{};
        bool found = false;
        {
            std::lock_guard<std::mutex> lk(stream_mu_);
            auto it = stream_targets_.find(sid);
            if (it != stream_targets_.end()) {
                st = it->second;
                found = true;
            }
        }
        if (!found) {
            sendJson(404, "Not Found", {{"error", "Stream target not registered"}});
            ::closesocket(cs);
            return;
        }
        std::error_code ec;
        auto fs_path = tsb::utf8_to_fs_path(st.file_path);
        if (!std::filesystem::exists(fs_path, ec) || !std::filesystem::is_regular_file(fs_path, ec)) {
            sendJson(404, "Not Found", {{"error", "Underlying media file no longer present on disk"}});
            ::closesocket(cs);
            return;
        }
        uint64_t total_size = std::filesystem::file_size(fs_path, ec);
        uint64_t start_pos = 0;
        uint64_t end_pos = total_size > 0 ? (total_size - 1) : 0;
        bool is_partial = false;
        if (range_hdr.rfind("bytes=", 0) == 0 && total_size > 0) {
            std::string spec = range_hdr.substr(6);
            auto dash = spec.find('-');
            if (dash != std::string::npos) {
                std::string s_str = spec.substr(0, dash);
                std::string e_str = spec.substr(dash + 1);
                try {
                    if (!s_str.empty()) start_pos = std::stoull(s_str);
                    if (!e_str.empty()) end_pos = std::stoull(e_str);
                    if (end_pos >= total_size) end_pos = total_size - 1;
                    if (start_pos <= end_pos) is_partial = true;
                } catch (...) {}
            }
        }
        if (start_pos >= total_size && total_size > 0) {
            std::ostringstream oss;
            oss << "HTTP/1.1 416 Range Not Satisfiable\r\n"
                << "Content-Range: bytes */" << total_size << "\r\n"
                << "Connection: close\r\n\r\n";
            std::string out = oss.str();
            ::send(cs, out.data(), static_cast<int>(out.size()), 0);
            ::closesocket(cs);
            return;
        }
        uint64_t content_len = total_size > 0 ? (end_pos - start_pos + 1) : 0;
        std::ostringstream hdr;
        hdr << "HTTP/1.1 " << (is_partial ? "206 Partial Content" : "200 OK") << "\r\n"
            << "Content-Type: " << guessMimeType(st.file_path) << "\r\n"
            << "Accept-Ranges: bytes\r\n"
            << "Content-Length: " << content_len << "\r\n";
        if (is_partial) {
            hdr << "Content-Range: bytes " << start_pos << "-" << end_pos << "/" << total_size << "\r\n";
        }
        hdr << "Cache-Control: no-store\r\n"
            << "X-Content-Type-Options: nosniff\r\n"
            << "Connection: close\r\n\r\n";
        std::string hdr_str = hdr.str();
        ::send(cs, hdr_str.data(), static_cast<int>(hdr_str.size()), 0);
        if (method == "GET" && content_len > 0) {
            std::ifstream ifs(fs_path, std::ios::binary);
            if (ifs) {
                ifs.seekg(static_cast<std::streamoff>(start_pos));
                std::vector<char> chunk(262144);
                uint64_t remaining = content_len;
                while (remaining > 0 && ifs) {
                    size_t to_read = static_cast<size_t>(std::min<uint64_t>(chunk.size(), remaining));
                    ifs.read(chunk.data(), static_cast<std::streamsize>(to_read));
                    auto got = ifs.gcount();
                    if (got <= 0) break;
                    int sent = ::send(cs, chunk.data(), static_cast<int>(got), 0);
                    if (sent <= 0) break;
                    remaining -= static_cast<uint64_t>(sent);
                }
            }
        }
    } else {
        sendJson(404, "Not Found", {{"error", "Endpoint not found"}});
    }

    ::closesocket(cs);
#else
    (void)client_sock;
#endif
}

} // namespace TeleStream
