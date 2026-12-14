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

    hub_.log("INFO", std::string("TeleStream Native Engine ") + kVersionString + " initialized inside Telegram Desktop (" + kUpstreamTag + ").");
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

    hub_.log("INFO", "TeleStream Native Engine shut down cleanly (0 orphan threads/sockets).");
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
    hub_.log("INFO", "Enqueued Batch-of-8 upload #" + std::to_string(item.id) + ": " + item.file_name + " (" + tsb::ConsoleHub::format_bytes(sz) + ")");
    return item.id;
}

std::vector<UploadQueueItem> TeleStreamRuntime::snapshotUploadQueue() const {
    std::lock_guard<std::mutex> lk(queue_mu_);
    return upload_queue_;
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
    while (!stop_workers_.load(std::memory_order_relaxed)) {
        evictExpiredStreamCaches();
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

    // Extract Host header for strict DNS-rebinding check
    std::string host_hdr;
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
            {"service", "Telegram-Client-Telestream"},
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
            {"version", std::string(kVersionString)},
            {"max_concurrent_uploads", rs.effective_concurrent_uploads()},
            {"upload_queue_count", snapshotUploadQueue().size()},
            {"upload_proxy_running", isUploadProxyRunning()},
            {"download_proxy_running", isDownloadProxyRunning()},
            {"mtu_auto_fix_enabled", rs.mtu_auto_fix_enabled},
            {"mtu_target_value", rs.mtu_target_value},
            {"stream_max_cache_seconds", rs.stream_max_cache_seconds},
            {"uptime", hub_.uptime_str()}
        });
    } else {
        sendJson(404, "Not Found", {{"error", "Endpoint not found"}});
    }

    ::closesocket(cs);
#else
    (void)client_sock;
#endif
}

} // namespace TeleStream
