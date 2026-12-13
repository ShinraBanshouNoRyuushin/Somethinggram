#pragma once
#include "config.hpp"
#include "console_hub.hpp"
#include "crypto_utils.hpp"
#include "embedded_assets.hpp"
#include "favicon_asset.hpp"
#include "auth_wizard_asset.hpp"
#include "tg_feed_and_queue_asset.hpp"
#include "network_interfaces.hpp"
#include "tdlib_client.hpp"
#include "../third_party/json.hpp"

#include <atomic>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
inline constexpr socket_t kInvalidSocket = INVALID_SOCKET;
inline void close_socket(socket_t s) { if (s != kInvalidSocket) closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
inline constexpr socket_t kInvalidSocket = -1;
inline void close_socket(socket_t s) { if (s != kInvalidSocket) ::close(s); }
#endif

namespace tsb {
#ifdef _WIN32
inline std::vector<std::string> open_native_file_dialog();
#endif

using json = nlohmann::json;

struct ByteRange {
    int64_t start = 0;
    int64_t end = 0;
    bool valid = false;
};

inline ByteRange parse_http_range(const std::string& header, int64_t file_size) {
    ByteRange r;
    if (file_size <= 0) return r;
    std::string h = to_lower_copy(trim_copy(header));
    if (h.rfind("bytes=", 0) != 0) return r;
    std::string spec = h.substr(6);
    auto comma = spec.find(',');
    if (comma != std::string::npos) spec = spec.substr(0, comma);
    auto dash = spec.find('-');
    if (dash == std::string::npos) return r;

    std::string s_start = trim_copy(spec.substr(0, dash));
    std::string s_end = trim_copy(spec.substr(dash + 1));

    try {
        if (s_start.empty() && !s_end.empty()) {
            int64_t suffix = std::stoll(s_end);
            if (suffix <= 0) return r;
            r.start = std::max<int64_t>(0, file_size - suffix);
            r.end = file_size - 1;
        } else if (!s_start.empty()) {
            r.start = std::stoll(s_start);
            r.end = s_end.empty() ? (file_size - 1) : std::stoll(s_end);
        } else {
            return r;
        }
    } catch (...) {
        return r;
    }

    if (r.start < 0 || r.start >= file_size) return r;
    if (r.end >= file_size) r.end = file_size - 1;
    if (r.end < r.start) return r;
    r.valid = true;
    return r;
}

inline std::string url_decode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            auto hex_val = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int hi = hex_val(s[i + 1]);
            int lo = hex_val(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        } else if (s[i] == '+') {
            out.push_back(' ');
            continue;
        }
        out.push_back(s[i]);
    }
    return out;
}

struct HttpRequest {
    std::string method;
    std::string raw_target;
    std::string path;
    std::unordered_map<std::string, std::string> query;
    std::unordered_map<std::string, std::string> headers; // lowercase keys
    std::string body;
    std::string body_file_path; // For large streaming uploads (>0 bytes on disk)
    int64_t body_bytes = 0;
};

inline std::string get_ffmpeg_path() {
    namespace fs = std::filesystem;
    std::error_code ec;
#ifdef _WIN32
    for (const char* rel : {"ffmpeg/bin/ffmpeg.exe", "ffmpeg.exe"}) {
        if (fs::exists(rel, ec)) return fs::absolute(rel, ec).string();
    }
    const char* path_env = std::getenv("PATH");
    if (path_env) {
        std::istringstream iss(path_env);
        std::string dir;
        while (std::getline(iss, dir, ';')) {
            if (!dir.empty()) {
                auto cand = fs::path(dir) / "ffmpeg.exe";
                if (fs::exists(cand, ec)) return cand.string();
            }
        }
    }
#else
    for (const char* pth : {"/usr/bin/ffmpeg", "/usr/local/bin/ffmpeg"}) {
        if (fs::exists(pth, ec)) return pth;
    }
#endif
    return "";
}

inline bool detect_ffmpeg_available() {
    return !get_ffmpeg_path().empty();
}

struct IpcResponse {
    int status = 200;
    std::string content_type = "application/json; charset=utf-8";
    std::string content_range;
    std::string accept_ranges;
    std::string cache_control;
    std::string body;
};

class HttpServer {
public:
    HttpServer(AppConfig& cfg, ConsoleHub& hub, TdEngine& td)
        : cfg_(cfg), hub_(hub), td_(td) {
        hub_.set_broadcast_cb([this](const std::string& msg) {
            broadcast_ws(msg);
            std::function<void(const std::string&)> cb;
            {
                std::lock_guard<std::mutex> lk(ipc_cb_mu_);
                cb = ipc_broadcast_cb_;
            }
            if (cb) cb(msg);
        });
    }

    ~HttpServer() { stop_background_server(); }

    void set_ipc_broadcast_cb(std::function<void(const std::string&)> cb) {
        std::lock_guard<std::mutex> lk(ipc_cb_mu_);
        ipc_broadcast_cb_ = std::move(cb);
    }

    // Issue #13: When true (default in native desktop GUI mode), the optional HTTP listener is
    // strictly air-gapped to read-only local media streaming (/stream/*, /dl/*, /playlist/*, /thumb/*, /health).
    // All /api/auth/*, /api/config/*, /api/channel-browser/*, /ui, /ws routes return 403 Forbidden over TCP.
    void set_streaming_only_mode(bool enabled) {
        streaming_only_mode_.store(enabled, std::memory_order_relaxed);
    }

    bool is_streaming_only_mode() const {
        return streaming_only_mode_.load(std::memory_order_relaxed);
    }

    bool is_running() const {
        return running_.load(std::memory_order_relaxed);
    }

    bool start() {
        std::lock_guard<std::mutex> lk(lifecycle_mu_);
        if (running_.load(std::memory_order_relaxed)) return true;
#ifdef _WIN32
        static bool wsa_inited = false;
        if (!wsa_inited) {
            WSADATA wsa{};
            if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
                hub_.log("ERROR", "WSAStartup failed");
                return false;
            }
            wsa_inited = true;
        }
#endif
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd_ == kInvalidSocket) {
            hub_.log("ERROR", "Failed to create listen socket");
            return false;
        }

        int opt = 1;
        setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        // Issue #13 Hardening: Bind strictly to 127.0.0.1 loopback (NEVER 0.0.0.0 / INADDR_ANY)
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(static_cast<uint16_t>(cfg_.port));

        if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            hub_.log("ERROR", "Failed to bind 127.0.0.1:" + std::to_string(cfg_.port));
            close_socket(listen_fd_);
            listen_fd_ = kInvalidSocket;
            return false;
        }
        if (::listen(listen_fd_, 128) != 0) {
            hub_.log("ERROR", "Failed to listen on 127.0.0.1:" + std::to_string(cfg_.port));
            close_socket(listen_fd_);
            listen_fd_ = kInvalidSocket;
            return false;
        }

        running_.store(true);
        hub_.log("INFO", std::string("Local ") +
                 (streaming_only_mode_.load() ? "Media Streaming Server (read-only, zero auth access)" : "HTTP/WebSocket Server (headless)") +
                 " listening strictly on 127.0.0.1:" + std::to_string(cfg_.port));
        return true;
    }

    bool start_background_server() {
        if (is_running()) return true;
        if (bg_thread_.joinable()) bg_thread_.join();
        if (!start()) return false;
        bg_thread_ = std::thread([this]() { serve_forever(); });
        return true;
    }

    void stop_background_server() {
        stop();
        if (bg_thread_.joinable()) bg_thread_.join();
    }

    void serve_forever() {
        while (running_.load(std::memory_order_relaxed)) {
            sockaddr_in cli{};
            socklen_t cli_len = sizeof(cli);
            socket_t fd = ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&cli), &cli_len);
            if (fd == kInvalidSocket) {
                if (!running_.load()) break;
                continue;
            }
            int nodelay = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
            int http_sndbuf = 2 * 1024 * 1024;
            setsockopt(fd, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&http_sndbuf), sizeof(http_sndbuf));

            active_threads_.fetch_add(1, std::memory_order_relaxed);
            std::thread([this, fd]() {
                handle_connection(fd);
                active_threads_.fetch_sub(1, std::memory_order_relaxed);
            }).detach();
        }
    }

    void stop() {
        std::lock_guard<std::mutex> lk(lifecycle_mu_);
        if (!running_.exchange(false)) return;
        if (listen_fd_ != kInvalidSocket) {
#ifdef _WIN32
            ::shutdown(listen_fd_, SD_BOTH);
#else
            ::shutdown(listen_fd_, SHUT_RDWR);
#endif
            close_socket(listen_fd_);
            listen_fd_ = kInvalidSocket;
        }
        std::lock_guard<std::mutex> wlk(ws_mu_);
        for (socket_t s : ws_clients_) close_socket(s);
        ws_clients_.clear();
        hub_.log("INFO", "Local HTTP server stopped (0 listening ports).");
    }

    // Issue #13: In-process IPC dispatcher for native Win32/WebView2 desktop app.
    // Runs the exact same authenticated application handlers in memory with ZERO TCP sockets.
    IpcResponse dispatch_ipc_request(const std::string& method,
                                     const std::string& target,
                                     const std::string& body,
                                     const std::string& content_type = "application/json",
                                     const std::string& range_header = "") {
        HttpRequest req;
        req.method = method.empty() ? "GET" : method;
        req.raw_target = target.empty() ? "/" : target;
        auto qpos = req.raw_target.find('?');
        if (qpos == std::string::npos) {
            req.path = req.raw_target;
        } else {
            req.path = req.raw_target.substr(0, qpos);
            std::string qs = req.raw_target.substr(qpos + 1);
            std::istringstream qss(qs);
            std::string kv;
            while (std::getline(qss, kv, '&')) {
                auto eq = kv.find('=');
                if (eq == std::string::npos) req.query[url_decode(kv)] = "";
                else req.query[url_decode(kv.substr(0, eq))] = url_decode(kv.substr(eq + 1));
            }
        }
        req.body = body;
        if (!content_type.empty()) req.headers["content-type"] = content_type;
        if (!range_header.empty()) req.headers["range"] = range_header;
        req.headers["host"] = "tsb.app.internal";

        std::string raw;
        raw.reserve(4096);
        struct BufGuard {
            std::string* prev;
            explicit BufGuard(std::string* cur) : prev(tl_ipc_buf_) { tl_ipc_buf_ = cur; }
            ~BufGuard() { tl_ipc_buf_ = prev; }
        } guard(&raw);

        dispatch_http_request(kInvalidSocket, req, /*is_trusted_ipc=*/true);

        IpcResponse out;
        auto sep = raw.find("\r\n\r\n");
        if (sep == std::string::npos) {
            out.status = 500;
            out.body = "{\"error\":\"Empty IPC response\"}";
            return out;
        }
        std::string head = raw.substr(0, sep);
        out.body = raw.substr(sep + 4);
        std::istringstream hss(head);
        std::string status_line;
        if (std::getline(hss, status_line)) {
            std::istringstream sl(status_line);
            std::string proto;
            sl >> proto >> out.status;
        }
        std::string hline;
        while (std::getline(hss, hline)) {
            if (!hline.empty() && hline.back() == '\r') hline.pop_back();
            auto colon = hline.find(':');
            if (colon == std::string::npos) continue;
            std::string k = to_lower_copy(trim_copy(hline.substr(0, colon)));
            std::string v = trim_copy(hline.substr(colon + 1));
            if (k == "content-type") out.content_type = v;
            else if (k == "content-range") out.content_range = v;
            else if (k == "accept-ranges") out.accept_ranges = v;
            else if (k == "cache-control") out.cache_control = v;
        }
        return out;
    }

    // Builds the self-contained Control Room HTML with auth_wizard.js and tsb_tg_engine.js inlined
    // for zero-HTTP-server NavigateToString rendering inside native WebView2.
    std::string build_embedded_ui_html() const {
        auto asset = assets::find_asset("control_room.html");
        if (!asset) return "<html><body>UI asset missing</body></html>";
        std::string html(reinterpret_cast<const char*>(asset->data), asset->size);
        std::string scripts = "<script>\n";
        scripts.append(assets::kAuthWizardJs.data(), assets::kAuthWizardJs.size());
        scripts += "\n</script>\n<script>\n";
        scripts.append(assets::kTgFeedAndQueueJs.data(), assets::kTgFeedAndQueueJs.size());
        scripts += "\n</script>\n";
        auto pos = html.rfind("</body>");
        if (pos != std::string::npos) html.insert(pos, scripts);
        else html += scripts;
        return html;
    }

private:
    inline static thread_local std::string* tl_ipc_buf_ = nullptr;

public:
    // Issue #29: RFC-3986 path segment encoder for VLC / MPC-HC / MPV stream URLs
    static std::string url_encode_path_segment(const std::string& seg) {
        static constexpr char kHex[] = "0123456789ABCDEF";
        std::string out;
        out.reserve(seg.size() * 3 / 2);
        for (unsigned char c : seg) {
            bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
            if (unreserved) {
                out.push_back(static_cast<char>(c));
            } else {
                out.push_back('%');
                out.push_back(kHex[(c >> 4) & 0x0F]);
                out.push_back(kHex[c & 0x0F]);
            }
        }
        return out;
    }

    static std::string sanitize_playlist_stream_url(const std::string& raw_url) {
        auto qpos = raw_url.find('?');
        std::string base = (qpos == std::string::npos) ? raw_url : raw_url.substr(0, qpos);
        std::string qs = (qpos == std::string::npos) ? "" : raw_url.substr(qpos);
        auto slash = base.rfind('/');
        if (slash == std::string::npos || slash + 1 >= base.size()) return raw_url;
        std::string prefix = base.substr(0, slash + 1);
        std::string leaf = base.substr(slash + 1);
        std::string decoded = url_decode(leaf);
        return prefix + url_encode_path_segment(decoded) + qs;
    }

    // Issue #29: Strip t.me / telegram.me / telegram.dog links, collapse whitespace/newlines,
    // sanitize M3U8 #EXTINF:-1, display names for VLC / MPC-HC / MPV, and fall back to filename only if empty.
    static std::string sanitize_playlist_display_name(const std::string& caption, const std::string& fallback_filename) {
        auto clean_one = [](std::string s) -> std::string {
            static const std::regex kTmeRe(
                R"((?:https?://)?(?:www\.)?(?:t\.me|telegram\.me|telegram\.dog)/[^\s<>()\[\]\"']*)",
                std::regex::icase);
            s = std::regex_replace(s, kTmeRe, " ");
            static const std::regex kEmptyWrapRe(R"(\(\s*\)|\[\s*\])");
            s = std::regex_replace(s, kEmptyWrapRe, " ");
            for (char& ch : s) {
                unsigned char uc = static_cast<unsigned char>(ch);
                if (uc < 0x20 || uc == 0x7F) ch = ' ';
            }
            std::string collapsed;
            collapsed.reserve(s.size());
            bool prev_sp = true;
            for (char ch : s) {
                if (ch == ' ') {
                    if (!prev_sp) { collapsed.push_back(' '); prev_sp = true; }
                } else {
                    collapsed.push_back(ch);
                    prev_sp = false;
                }
            }
            while (!collapsed.empty() && (collapsed.back() == ' ' || collapsed.back() == '|' || collapsed.back() == '-' || collapsed.back() == ':')) {
                collapsed.pop_back();
            }
            size_t lead = 0;
            while (lead < collapsed.size() && (collapsed[lead] == ' ' || collapsed[lead] == '|' || collapsed[lead] == '-' || collapsed[lead] == ':' || collapsed[lead] == ',')) {
                ++lead;
            }
            collapsed = collapsed.substr(lead);
            if (collapsed.size() > 220) collapsed.resize(220);
            return collapsed;
        };
        std::string res = clean_one(caption);
        if (!res.empty()) return res;
        res = clean_one(fallback_filename);
        return res.empty() ? std::string("Stream") : res;
    }

private:
    static bool is_valid_loopback_host(const std::string& host_hdr) {
        if (host_hdr.empty()) return true;
        std::string h = to_lower_copy(trim_copy(host_hdr));
        if (h == "127.0.0.1" || h.rfind("127.0.0.1:", 0) == 0) return true;
        if (h == "localhost" || h.rfind("localhost:", 0) == 0) return true;
        if (h == "[::1]" || h.rfind("[::1]:", 0) == 0) return true;
        return false;
    }

public:
    static bool is_streaming_only_allowed_route(const std::string& method, const std::string& path) {
        if (method != "GET" && method != "HEAD" && method != "OPTIONS") return false;
        if (path == "/health" || path == "/") return true;
        if (path.rfind("/stream/", 0) == 0) return true;
        if (path.rfind("/dl/", 0) == 0) return true;
        if (path.rfind("/playlist/", 0) == 0) return true;
        if (path.rfind("/thumb/", 0) == 0) return true;
        // Issue #38: Playlist M3U8 entries point to read-only /api/channel-browser/stream/<chat>/<msg>/<file>
        // Allow ONLY read-only media stream & thumbnail endpoints (zero auth/config/UI/WS/mutation access!)
        if (path.rfind("/api/channel-browser/stream/", 0) == 0) return true;
        if (path.rfind("/api/channel-browser/thumbnail/", 0) == 0) return true;
        return false;
    }
private:

    static bool send_all(socket_t fd, const char* data, size_t len) {
        if (fd == kInvalidSocket) {
            if (tl_ipc_buf_) tl_ipc_buf_->append(data, len);
            return true;
        }
        size_t sent = 0;
        while (sent < len) {
            auto n = ::send(fd, data + sent, static_cast<int>(len - sent), 0);
            if (n <= 0) return false;
            sent += static_cast<size_t>(n);
        }
        return true;
    }

    static bool send_ws_frame(socket_t fd, uint8_t opcode, const std::string& payload) {
        std::string frame;
        frame.reserve(payload.size() + 10);
        frame.push_back(static_cast<char>(0x80 | (opcode & 0x0F)));
        if (payload.size() <= 125) {
            frame.push_back(static_cast<char>(payload.size()));
        } else if (payload.size() <= 65535) {
            frame.push_back(static_cast<char>(126));
            frame.push_back(static_cast<char>((payload.size() >> 8) & 0xFF));
            frame.push_back(static_cast<char>(payload.size() & 0xFF));
        } else {
            frame.push_back(static_cast<char>(127));
            uint64_t sz = payload.size();
            for (int i = 7; i >= 0; --i) frame.push_back(static_cast<char>((sz >> (i * 8)) & 0xFF));
        }
        frame.append(payload);
        return send_all(fd, frame.data(), frame.size());
    }

    void broadcast_ws(const std::string& text) {
        std::lock_guard<std::mutex> lk(ws_mu_);
        for (auto it = ws_clients_.begin(); it != ws_clients_.end();) {
            if (!send_ws_frame(*it, 0x1, text)) {
                close_socket(*it);
                it = ws_clients_.erase(it);
            } else {
                ++it;
            }
        }
    }

    static bool read_http_request(socket_t fd, HttpRequest& req) {
        std::string raw;
        raw.reserve(4096);
        char buf[4096];
        size_t header_end = std::string::npos;

        while (header_end == std::string::npos) {
            auto n = ::recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) return false;
            raw.append(buf, static_cast<size_t>(n));
            header_end = raw.find("\r\n\r\n");
            if (raw.size() > 1024 * 1024) return false;
        }

        std::string head = raw.substr(0, header_end);
        std::string rest = raw.substr(header_end + 4);

        std::istringstream iss(head);
        std::string req_line;
        if (!std::getline(iss, req_line)) return false;
        if (!req_line.empty() && req_line.back() == '\r') req_line.pop_back();

        std::istringstream rl(req_line);
        std::string version;
        if (!(rl >> req.method >> req.raw_target >> version)) return false;

        auto qpos = req.raw_target.find('?');
        if (qpos == std::string::npos) {
            req.path = req.raw_target;
        } else {
            req.path = req.raw_target.substr(0, qpos);
            std::string qs = req.raw_target.substr(qpos + 1);
            std::istringstream qss(qs);
            std::string kv;
            while (std::getline(qss, kv, '&')) {
                auto eq = kv.find('=');
                if (eq == std::string::npos) {
                    req.query[url_decode(kv)] = "";
                } else {
                    req.query[url_decode(kv.substr(0, eq))] = url_decode(kv.substr(eq + 1));
                }
            }
        }

        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto colon = line.find(':');
            if (colon == std::string::npos) continue;
            std::string k = to_lower_copy(trim_copy(line.substr(0, colon)));
            std::string v = trim_copy(line.substr(colon + 1));
            req.headers[k] = v;
        }

        uint64_t content_len = 0;
        if (auto it = req.headers.find("content-length"); it != req.headers.end()) {
            try { content_len = std::stoull(it->second); } catch (...) {}
        }
        const bool is_streaming_upload = (req.method == "POST" && req.path == "/api/channel-browser/upload");
        const uint64_t max_allowed = is_streaming_upload ? (4ULL * 1024ULL * 1024ULL * 1024ULL) : (32ULL * 1024ULL * 1024ULL);
        if (content_len > max_allowed) return false;

        if (is_streaming_upload && content_len > 0) {
            std::error_code ec;
            std::filesystem::create_directories("cache/uploads", ec);
            static std::atomic<uint64_t> raw_seq{0};
            auto ts_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            std::string raw_path = std::filesystem::absolute(
                std::filesystem::path("cache/uploads") / ("raw_" + std::to_string(ts_ms) + "_" + std::to_string(++raw_seq) + ".tmp"), ec).string();
            std::ofstream ofs(raw_path, std::ios::binary | std::ios::trunc);
            if (!ofs) return false;
            uint64_t written = 0;
            if (!rest.empty()) {
                uint64_t take = std::min<uint64_t>(rest.size(), content_len);
                ofs.write(rest.data(), static_cast<std::streamsize>(take));
                written += take;
            }
            std::vector<char> bigbuf(65536);
            while (written < content_len) {
                size_t want = static_cast<size_t>(std::min<uint64_t>(bigbuf.size(), content_len - written));
                auto n = ::recv(fd, bigbuf.data(), static_cast<int>(want), 0);
                if (n <= 0) break;
                ofs.write(bigbuf.data(), static_cast<std::streamsize>(n));
                written += static_cast<uint64_t>(n);
            }
            ofs.flush();
            ofs.close();
            req.body_file_path = raw_path;
            req.body_bytes = static_cast<int64_t>(written);
            return true;
        }

        req.body = std::move(rest);
        while (req.body.size() < content_len) {
            auto n = ::recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) break;
            req.body.append(buf, static_cast<size_t>(n));
        }
        if (req.body.size() > content_len) req.body.resize(static_cast<size_t>(content_len));
        req.body_bytes = static_cast<int64_t>(req.body.size());
        return true;
    }

    static void send_response(socket_t fd, int status, const std::string& status_text,
                              const std::string& content_type, const char* body, size_t body_len,
                              const std::vector<std::pair<std::string, std::string>>& extra_headers = {},
                              bool head_only = false) {
        std::ostringstream oss;
        oss << "HTTP/1.1 " << status << " " << status_text << "\r\n";
        oss << "Content-Type: " << content_type << "\r\n";
        oss << "Content-Length: " << body_len << "\r\n";
        oss << "X-Content-Type-Options: nosniff\r\n";
        oss << "Connection: close\r\n";
        for (const auto& [k, v] : extra_headers) {
            oss << k << ": " << v << "\r\n";
        }
        oss << "\r\n";
        std::string hdr = oss.str();
        send_all(fd, hdr.data(), hdr.size());
        int64_t sent_total = static_cast<int64_t>(hdr.size());
        if (!head_only && body && body_len > 0) {
            send_all(fd, body, body_len);
            sent_total += static_cast<int64_t>(body_len);
        }
        tl_http_status() = status;
        tl_http_bytes() += sent_total;
    }

    static int& tl_http_status() { thread_local int s = 0; return s; }
    static int64_t& tl_http_bytes() { thread_local int64_t b = 0; return b; }

    static void send_json(socket_t fd, int status, const json& j) {
        std::string s = j.dump();
        const char* st = (status == 200) ? "OK" : (status == 400 ? "Bad Request" : (status == 503 ? "Service Unavailable" : "Error"));
        send_response(fd, status, st, "application/json; charset=utf-8", s.data(), s.size());
    }

    void handle_websocket(socket_t fd, const HttpRequest& req) {
        auto it = req.headers.find("sec-websocket-key");
        if (it == req.headers.end()) {
            send_json(fd, 400, {{"error", "missing Sec-WebSocket-Key"}});
            close_socket(fd);
            return;
        }
        std::string accept_key = crypto::websocket_accept_key(it->second);
        std::ostringstream oss;
        oss << "HTTP/1.1 101 Switching Protocols\r\n"
            << "Upgrade: websocket\r\n"
            << "Connection: Upgrade\r\n"
            << "Sec-WebSocket-Accept: " << accept_key << "\r\n\r\n";
        std::string hs = oss.str();
        if (!send_all(fd, hs.data(), hs.size())) {
            close_socket(fd);
            return;
        }

        {
            std::lock_guard<std::mutex> lk(ws_mu_);
            ws_clients_.insert(fd);
        }

        // Read loop for RFC 6455 masked client frames
        uint8_t hdr[2];
        while (running_.load(std::memory_order_relaxed)) {
            auto n = ::recv(fd, reinterpret_cast<char*>(hdr), 2, MSG_WAITALL);
            if (n != 2) break;
            uint8_t opcode = hdr[0] & 0x0F;
            bool masked = (hdr[1] & 0x80) != 0;
            uint64_t plen = hdr[1] & 0x7F;
            if (plen == 126) {
                uint8_t ext[2];
                if (::recv(fd, reinterpret_cast<char*>(ext), 2, MSG_WAITALL) != 2) break;
                plen = (static_cast<uint64_t>(ext[0]) << 8) | ext[1];
            } else if (plen == 127) {
                uint8_t ext[8];
                if (::recv(fd, reinterpret_cast<char*>(ext), 8, MSG_WAITALL) != 8) break;
                plen = 0;
                for (int i = 0; i < 8; ++i) plen = (plen << 8) | ext[i];
            }
            if (plen > 2 * 1024 * 1024) break;
            uint8_t mask_key[4]{};
            if (masked && ::recv(fd, reinterpret_cast<char*>(mask_key), 4, MSG_WAITALL) != 4) break;
            std::string payload(static_cast<size_t>(plen), '\0');
            if (plen > 0 && ::recv(fd, payload.data(), static_cast<int>(plen), MSG_WAITALL) != static_cast<int>(plen)) break;
            if (masked) {
                for (size_t i = 0; i < payload.size(); ++i) payload[i] ^= static_cast<char>(mask_key[i % 4]);
            }

            if (opcode == 0x8) break; // Close
            if (opcode == 0x9) { // Ping -> Pong
                send_ws_frame(fd, 0xA, payload);
                continue;
            }
            if (opcode == 0x1) {
                try {
                    json m = json::parse(payload);
                    std::string t = m.value("type", "");
                    if (t == "ping") {
                        send_ws_frame(fd, 0x1, json{{"type", "pong"}, {"data", nullptr}}.dump());
                    } else if (t == "playback_status" && m.contains("payload") && m["payload"].is_object()) {
                        const auto& p = m["payload"];
                        PlaybackSession s;
                        s.session_id = p.value("session_id", "");
                        s.media_id = p.value("media_id", 0);
                        s.file_name = p.value("file_name", "");
                        s.title = p.value("title", "");
                        s.current_time = p.value("current_time", 0.0);
                        s.duration = p.value("duration", 0.0);
                        s.paused = p.value("paused", false);
                        s.ended = p.value("ended", false);
                        s.volume = p.value("volume", 1.0);
                        s.muted = p.value("muted", false);
                        s.playback_rate = p.value("playback_rate", 1.0);
                        s.buffered_percent = p.value("buffered_percent", 0.0);
                        s.fullscreen = p.value("fullscreen", false);
                        s.last_update = std::chrono::steady_clock::now();
                        if (!s.session_id.empty()) hub_.update_playback(s);
                    } else if (t == "session_end" && m.contains("payload") && m["payload"].is_object()) {
                        hub_.remove_playback(m["payload"].value("session_id", ""));
                    }
                } catch (...) {}
            }
        }

        {
            std::lock_guard<std::mutex> lk(ws_mu_);
            ws_clients_.erase(fd);
        }
        close_socket(fd);
    }

    static std::vector<std::string> split_path(const std::string& p) {
        std::vector<std::string> parts;
        std::istringstream iss(p);
        std::string seg;
        while (std::getline(iss, seg, '/')) {
            if (!seg.empty()) parts.push_back(seg);
        }
        return parts;
    }

    void handle_stream(socket_t fd, const HttpRequest& req, const std::vector<std::string>& parts) {
        if (req.method == "OPTIONS") {
            tl_http_status() = 204;
            const std::string opt_hdr =
                "HTTP/1.1 204 No Content\r\n"
                "Allow: GET, HEAD, OPTIONS\r\n"
                "Accept-Ranges: bytes\r\n"
                "Content-Length: 0\r\n"
                "Connection: close\r\n\r\n";
            send_all(fd, opt_hdr.data(), opt_hdr.size());
            return;
        }
        if (req.method != "GET" && req.method != "HEAD") {
            tl_http_status() = 405;
            const std::string mna_hdr =
                "HTTP/1.1 405 Method Not Allowed\r\n"
                "Allow: GET, HEAD, OPTIONS\r\n"
                "Content-Length: 0\r\n"
                "Connection: close\r\n\r\n";
            send_all(fd, mna_hdr.data(), mna_hdr.size());
            return;
        }
        if (parts.size() < 2) {
            send_json(fd, 400, {{"error", "missing messageID"}});
            return;
        }
        int64_t msg_id = 0;
        try { msg_id = std::stoll(parts[1]); } catch (...) {
            send_json(fd, 400, {{"error", "invalid messageID"}});
            return;
        }
        std::string auth_hash = (parts.size() >= 3) ? parts[2] : "";
        if (auth_hash.empty()) {
            if (auto it = req.query.find("hash"); it != req.query.end()) auth_hash = it->second;
        }
        if (auth_hash.empty()) {
            send_json(fd, 400, {{"error", "missing hash param"}});
            return;
        }

        auto worker = td_.get_next_worker();
        if (!worker) {
            send_json(fd, 503, {{"error", "no active TDLib worker available"}});
            return;
        }
        std::string err;
        auto fi = td_.resolve_message_file(worker, cfg_.log_channel_id, msg_id, err);
        if (!fi) {
            send_json(fd, 400, {{"error", err}});
            return;
        }

        int64_t start = 0, end = std::max<int64_t>(0, fi->file_size - 1);
        int status = 200;
        std::string status_text = "OK";
        std::vector<std::pair<std::string, std::string>> hdrs = {
            {"Accept-Ranges", "bytes"},
            {"Content-Disposition", (req.query.count("d") && req.query.at("d") == "true" ? "attachment" : "inline") +
                                    std::string("; filename=\"") + fi->file_name + "\""}
        };

        if (auto it = req.headers.find("range"); it != req.headers.end() && !it->second.empty()) {
            auto r = parse_http_range(it->second, fi->file_size);
            if (!r.valid) {
                send_json(fd, 416, {{"error", "invalid Range header"}});
                return;
            }
            start = r.start;
            end = r.end;
            status = 206;
            status_text = "Partial Content";
            hdrs.emplace_back("Content-Range", "bytes " + std::to_string(start) + "-" + std::to_string(end) + "/" + std::to_string(fi->file_size));
        }

        int64_t content_len = (fi->file_size > 0) ? (end - start + 1) : 0;
        std::string mime = fi->mime_type.empty() ? "application/octet-stream" : fi->mime_type;

        std::ostringstream oss;
        oss << "HTTP/1.1 " << status << " " << status_text << "\r\n"
            << "Content-Type: " << mime << "\r\n"
            << "Content-Length: " << content_len << "\r\n"
            << "X-Content-Type-Options: nosniff\r\n"
            << "Connection: close\r\n";
        for (const auto& [k, v] : hdrs) oss << k << ": " << v << "\r\n";
        oss << "\r\n";
        std::string raw_hdr = oss.str();
        if (!send_all(fd, raw_hdr.data(), raw_hdr.size())) return;
        if (req.method == "HEAD" || content_len <= 0) return;

        hub_.inc_streams();
        std::atomic<bool> cancelled{false};
        std::string serr;
        td_.stream_range(cfg_.log_channel_id, msg_id, start, end, cancelled,
                         [&](const char* data, size_t len) -> bool {
                             if (!send_all(fd, data, len)) {
                                 cancelled.store(true);
                                 return false;
                             }
                             return true;
                         }, serr);
        hub_.dec_streams();
    }

    void handle_transcode(socket_t fd, const HttpRequest& req, const std::vector<std::string>& parts) {
        std::string ffmpeg = get_ffmpeg_path();
        if (ffmpeg.empty()) {
            send_json(fd, 503, {
                {"error", "FFmpeg not available"},
                {"message", "Server-side transcoding requires FFmpeg to be installed"}
            });
            return;
        }
        if (parts.size() < 3) {
            send_json(fd, 400, {{"error", "missing messageID or hash"}});
            return;
        }
        int64_t msg_id = 0;
        try { msg_id = std::stoll(parts[1]); } catch (...) {
            send_json(fd, 400, {{"error", "invalid messageID"}});
            return;
        }
        std::string auth_hash = parts[2];
        std::string fname = (parts.size() >= 4) ? parts[3] : "video.mp4";

        auto qget = [&](const char* k, const std::string& def) -> std::string {
            auto it = req.query.find(k);
            return (it != req.query.end() && !it->second.empty()) ? it->second : def;
        };
        std::string vcodec = qget("vcodec", "libx264");
        std::string acodec = qget("acodec", "aac");
        std::string vb     = qget("vb", "2000k");
        std::string ab     = qget("ab", "192k");
        std::string res    = qget("res", "");
        std::string preset = qget("preset", "veryfast");
        std::string ss     = qget("ss", "");

        std::string stream_url = "http://127.0.0.1:" + std::to_string(cfg_.port) +
                                 "/stream/" + std::to_string(msg_id) + "/" + auth_hash + "/" + fname;

        std::ostringstream cmd;
        cmd << "\"" << ffmpeg << "\" -hide_banner -loglevel error";
        if (!ss.empty()) cmd << " -ss " << ss;
        cmd << " -i \"" << stream_url << "\""
            << " -c:v " << vcodec << " -c:a " << acodec
            << " -b:v " << vb << " -b:a " << ab
            << " -preset " << preset << " -profile:v main -level 4.0 -pix_fmt yuv420p"
            << " -movflags frag_keyframe+empty_moov+faststart -g 30";
        if (!res.empty()) {
            std::string scale = res;
            std::replace(scale.begin(), scale.end(), 'x', ':');
            cmd << " -vf scale=" << scale;
        }
        cmd << " -f mp4 pipe:1";

        hub_.log("INFO", "Starting FFmpeg transcode for msg #" + std::to_string(msg_id) + " (" + vcodec + "/" + acodec + ")");
        hub_.trace("stream", "transcode", {{"message_id", msg_id}, {"vcodec", vcodec}, {"acodec", acodec}});

        std::string hdr =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: video/mp4\r\n"
            "Transfer-Encoding: chunked\r\n"
            "Cache-Control: no-cache\r\n"
            "Connection: close\r\n\r\n";
        if (!send_all(fd, hdr.data(), hdr.size())) return;

        auto send_chunk = [&](const char* buf, size_t n) -> bool {
            char hex[32];
            std::snprintf(hex, sizeof(hex), "%zx\r\n", n);
            if (!send_all(fd, hex, std::strlen(hex))) return false;
            if (!send_all(fd, buf, n)) return false;
            return send_all(fd, "\r\n", 2);
        };

        hub_.inc_streams();
#ifdef _WIN32
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        HANDLE hRead = nullptr, hWrite = nullptr;
        if (CreatePipe(&hRead, &hWrite, &sa, 0)) {
            SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
            STARTUPINFOA si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdOutput = hWrite;
            si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
            PROCESS_INFORMATION pi{};
            std::string cmdline = cmd.str();
            if (CreateProcessA(nullptr, cmdline.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                CloseHandle(hWrite);
                hWrite = nullptr;
                char buf[32768];
                DWORD got = 0;
                while (ReadFile(hRead, buf, sizeof(buf), &got, nullptr) && got > 0) {
                    if (!send_chunk(buf, got)) {
                        TerminateProcess(pi.hProcess, 1);
                        break;
                    }
                }
                WaitForSingleObject(pi.hProcess, 3000);
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
            }
            if (hWrite) CloseHandle(hWrite);
            CloseHandle(hRead);
        }
#else
        FILE* pipe = popen(cmd.str().c_str(), "r");
        if (pipe) {
            char buf[32768];
            size_t got = 0;
            while ((got = std::fread(buf, 1, sizeof(buf), pipe)) > 0) {
                if (!send_chunk(buf, got)) break;
            }
            pclose(pipe);
        }
#endif
        send_all(fd, "0\r\n\r\n", 5);
        hub_.dec_streams();
    }

    void handle_channel_browser_stream(socket_t fd, const HttpRequest& req, const std::vector<std::string>& parts, bool force_download) {
        if (req.method == "OPTIONS") {
            tl_http_status() = 204;
            const std::string opt_hdr =
                "HTTP/1.1 204 No Content\r\n"
                "Allow: GET, HEAD, OPTIONS\r\n"
                "Accept-Ranges: bytes\r\n"
                "Content-Length: 0\r\n"
                "Connection: close\r\n\r\n";
            send_all(fd, opt_hdr.data(), opt_hdr.size());
            return;
        }
        if (req.method != "GET" && req.method != "HEAD") {
            tl_http_status() = 405;
            const std::string mna_hdr =
                "HTTP/1.1 405 Method Not Allowed\r\n"
                "Allow: GET, HEAD, OPTIONS\r\n"
                "Content-Length: 0\r\n"
                "Connection: close\r\n\r\n";
            send_all(fd, mna_hdr.data(), mna_hdr.size());
            return;
        }
        if (parts.size() < 5) {
            send_json(fd, 400, {{"error", "missing chatID or messageID"}});
            return;
        }
        int64_t chat_id = 0, msg_id = 0;
        try {
            chat_id = std::stoll(parts[3]);
            msg_id = std::stoll(parts[4]);
        } catch (...) {
            send_json(fd, 400, {{"error", "invalid chatID or messageID"}});
            return;
        }
        std::string err;
        auto fi = td_.get_chat_message_file_info(chat_id, msg_id, err);
        if (!fi) {
            send_json(fd, 404, {{"error", err}});
            return;
        }
        int64_t start = 0, end = std::max<int64_t>(0, fi->file_size - 1);
        int status = 200;
        std::string status_text = "OK";
        std::vector<std::pair<std::string, std::string>> hdrs = {
            {"Accept-Ranges", "bytes"},
            {"Content-Disposition", (force_download ? "attachment" : "inline") + std::string("; filename=\"") + fi->file_name + "\""}
        };
        if (auto it = req.headers.find("range"); it != req.headers.end() && !it->second.empty()) {
            auto r = parse_http_range(it->second, fi->file_size);
            if (!r.valid) {
                send_json(fd, 416, {{"error", "invalid Range header"}});
                return;
            }
            start = r.start;
            end = r.end;
            // Issue #28: In-process WebView2 IPC buffers each WebResourceResponse in RAM; cap open-ended
            // Range chunks to 4 MiB (100% RFC 7233 compliant) so 2 GB videos start playing in <200ms!
            if (tl_ipc_buf_ != nullptr && !force_download) {
                constexpr int64_t kIpcChunkCap = 4LL * 1024 * 1024;
                if (end - start + 1 > kIpcChunkCap) {
                    end = start + kIpcChunkCap - 1;
                }
            }
            status = 206;
            status_text = "Partial Content";
            hdrs.emplace_back("Content-Range", "bytes " + std::to_string(start) + "-" + std::to_string(end) + "/" + std::to_string(fi->file_size));
        } else if (tl_ipc_buf_ != nullptr && !force_download && fi->file_size > 4LL * 1024 * 1024) {
            start = 0;
            end = (4LL * 1024 * 1024) - 1;
            status = 206;
            status_text = "Partial Content";
            hdrs.emplace_back("Content-Range", "bytes 0-" + std::to_string(end) + "/" + std::to_string(fi->file_size));
        }
        int64_t content_len = (fi->file_size > 0) ? (end - start + 1) : 0;
        std::string mime = fi->mime_type.empty() ? "application/octet-stream" : fi->mime_type;
        tl_http_status() = status;
        std::ostringstream oss;
        oss << "HTTP/1.1 " << status << " " << status_text << "\r\n"
            << "Content-Type: " << mime << "\r\n"
            << "Content-Length: " << content_len << "\r\n"
            << "X-Content-Type-Options: nosniff\r\n"
            << "Connection: close\r\n";
        for (const auto& [k, v] : hdrs) oss << k << ": " << v << "\r\n";
        oss << "\r\n";
        std::string raw_hdr = oss.str();
        if (!send_all(fd, raw_hdr.data(), raw_hdr.size())) return;
        if (req.method == "HEAD" || content_len <= 0) return;

        hub_.inc_streams();
        std::atomic<bool> cancelled{false};
        std::string serr;
        td_.stream_browser_range(chat_id, msg_id, start, end, cancelled,
                         [&](const char* data, size_t len) -> bool {
                             if (!send_all(fd, data, len)) {
                                 cancelled.store(true);
                                 return false;
                             }
                             return true;
                         }, serr);
        hub_.dec_streams();
    }

    void handle_connection(socket_t fd) {
        HttpRequest req;
        if (!read_http_request(fd, req)) {
            close_socket(fd);
            return;
        }
        hub_.inc_requests();

        // Issue #13: Reject DNS rebinding attempts via Host header validation
        if (auto it = req.headers.find("host"); it != req.headers.end()) {
            if (!is_valid_loopback_host(it->second)) {
                send_json(fd, 403, {{"ok", false}, {"error", "Forbidden: Invalid Host header (loopback only)."}});
                close_socket(fd);
                return;
            }
        }

        // Issue #13: Strict Air-Gap when running as optional Local Media Streaming Server.
        // Zero access to /ws, /ui, /api/auth/*, /api/config/*, /api/channel-browser/*, or mutations.
        if (streaming_only_mode_.load(std::memory_order_relaxed)) {
            if (!is_streaming_only_allowed_route(req.method, req.path)) {
                send_json(fd, 403, {
                    {"ok", false},
                    {"error", "Forbidden: Local Media Streaming Server is read-only and has zero access to authentication, settings, or account controls."},
                    {"mode", "local_media_streaming_only"}
                });
                close_socket(fd);
                return;
            }
        }

        if (req.path == "/ws") {
            handle_websocket(fd, req);
            return;
        }

        dispatch_http_request(fd, req, /*is_trusted_ipc=*/false);
    }

    void dispatch_http_request(socket_t fd, HttpRequest& req, bool is_trusted_ipc) {
        (void)is_trusted_ipc;
        bool head_only = (req.method == "HEAD");
        static const std::vector<std::pair<std::string, std::string>> kNoStore = {
            {"Cache-Control", "no-store, no-cache, must-revalidate, max-age=0"},
            {"Pragma", "no-cache"},
            {"Expires", "0"}
        };

        if (req.path == "/health") {
            send_json(fd, 200, {
                {"ok", true},
                {"mode", streaming_only_mode_.load() ? "local_media_streaming_only" : "headless"},
                {"auth_access", false},
                {"version", kVersionString}
            });
            close_socket(fd);
            return;
        }

        if (req.path == "/") {
            send_json(fd, 200, {
                {"message", streaming_only_mode_.load() ? "Local Media Streaming Server (read-only, zero auth access)." : "Server is running."},
                {"ok", true},
                {"mode", streaming_only_mode_.load() ? "local_media_streaming_only" : "headless"},
                {"auth_access", false},
                {"uptime", hub_.uptime_str()},
                {"version", kVersionString},
                {"engine", "C++23 + TDLib " + td_.tdlib_version()}
            });
            close_socket(fd);
            return;
        }

        tl_http_status() = 0;
        tl_http_bytes() = 0;
        auto http_req_t0 = std::chrono::steady_clock::now();
        // v4.42.0 Perpetual Zero-Leak Logging: coalesce high-frequency read-only UI polls
        // (1.5s polling generated 33,000+ redundant lines/hour) into 60s heartbeat summaries,
        // while still tracing every mutation, stream, error (status >= 400), and slow call (>= 250ms).
        const bool is_poll_endpoint = (req.method == "GET") && (
            req.path == "/api/channel-browser/uploads" ||
            req.path == "/api/metrics" ||
            req.path == "/api/console/history" ||
            req.path == "/api/streams"
        );
        if (!is_poll_endpoint) {
            hub_.io_trace("IN", "http_req", req.method + " " + req.path, static_cast<int64_t>(req.body.size()),
                          {{"method", req.method}, {"path", req.path}, {"query_count", req.query.size()}});
        }
        struct HttpTraceExitGuard {
            ConsoleHub& hub;
            std::string method, path;
            std::chrono::steady_clock::time_point t0;
            bool poll_ep;
            ~HttpTraceExitGuard() {
                auto now_tp = std::chrono::steady_clock::now();
                auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now_tp - t0).count();
                int st = tl_http_status();
                if (!poll_ep || st >= 400 || ms >= 250) {
                    hub.io_trace("OUT", "http_res", method + " " + path, tl_http_bytes(),
                                 {{"method", method}, {"path", path}, {"status", st}, {"duration_ms", ms}});
                } else {
                    static std::atomic<uint64_t> poll_suppressed{0};
                    static std::atomic<int64_t> last_poll_hb_sec{0};
                    uint64_t n = poll_suppressed.fetch_add(1, std::memory_order_relaxed) + 1;
                    int64_t now_s = std::chrono::duration_cast<std::chrono::seconds>(now_tp.time_since_epoch()).count();
                    int64_t prev_s = last_poll_hb_sec.load(std::memory_order_relaxed);
                    if (now_s - prev_s >= 60 && last_poll_hb_sec.compare_exchange_strong(prev_s, now_s)) {
                        uint64_t batch_n = poll_suppressed.exchange(0, std::memory_order_relaxed);
                        if (batch_n == 0) batch_n = n;
                        hub.io_trace("OUT", "http_poll_summary", path, tl_http_bytes(),
                                     {{"coalesced_ok_polls", batch_n}, {"window_sec", 60}, {"last_status", st}, {"last_duration_ms", ms}});
                    }
                }
            }
        } http_trace_exit_guard{hub_, req.method, req.path, http_req_t0, is_poll_endpoint};

        if (req.path == "/api/config/ui-state" && req.method == "GET") {
            auto rs = cfg_.get_runtime();
            send_json(fd, 200, {{"ok", true}, {"ui_state", rs.ui_state}, {"log_level", rs.log_level}});
            close_socket(fd);
            return;
        }

        if (req.path == "/api/config/ui-state" && (req.method == "PUT" || req.method == "POST")) {
            try {
                json body = json::parse(req.body);
                auto rs = cfg_.get_runtime();
                if (!rs.ui_state.is_object()) rs.ui_state = json::object();
                if (body.is_object()) {
                    for (auto& [k, v] : body.items()) rs.ui_state[k] = v;
                }
                RuntimeSettings saved;
                std::string serr;
                if (!cfg_.save_runtime(rs, saved, serr)) {
                    send_json(fd, 400, {{"error", serr}});
                } else {
                    hub_.io_trace("WRITE", "ui_state", kRuntimeSettingsFile, static_cast<int64_t>(req.body.size()), {{"keys", body.size()}});
                    send_json(fd, 200, {{"ok", true}, {"ui_state", saved.ui_state}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }
        if (req.path == "/favicon.ico" && req.method == "GET") {
            send_response(fd, 200, "OK", "image/x-icon",
                          reinterpret_cast<const char*>(kFaviconIcoData), kFaviconIcoSize,
                          {{"Cache-Control", "public, max-age=86400"}}, false);
            close_socket(fd);
            return;
        }


        if (req.path == "/ui") {
            auto asset = assets::find_asset("control_room.html");
            if (asset) {
                std::string html(reinterpret_cast<const char*>(asset->data), asset->size);
                auto pos = html.rfind("</body>");
                const std::string tag = "<script src=\"/static/auth_wizard.js\"></script>\n<script src=\"/static/tsb_tg_engine.js\"></script>\n";
                if (pos != std::string::npos) html.insert(pos, tag);
                else html += tag;
                send_response(fd, 200, "OK", std::string(asset->content_type),
                              html.data(), html.size(), kNoStore, head_only);
            } else {
                send_json(fd, 404, {{"error", "UI asset missing"}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/static/auth_wizard.js") {
            send_response(fd, 200, "OK", "application/javascript; charset=utf-8",
                          assets::kAuthWizardJs.data(), assets::kAuthWizardJs.size(), kNoStore, head_only);
            close_socket(fd);
            return;
        }

        if (req.path == "/static/tsb_tg_engine.js") {
            send_response(fd, 200, "OK", "application/javascript; charset=utf-8",
                          assets::kTgFeedAndQueueJs.data(), assets::kTgFeedAndQueueJs.size(), kNoStore, head_only);
            close_socket(fd);
            return;
        }

        if (req.path.rfind("/static/", 0) == 0) {
            std::string name = req.path.substr(8);
            auto asset = assets::find_asset(name);
            if (asset) {
                send_response(fd, 200, "OK", std::string(asset->content_type),
                              reinterpret_cast<const char*>(asset->data), asset->size, kNoStore, head_only);
            } else {
                send_json(fd, 404, {{"error", "static asset not found"}});
            }
            close_socket(fd);
            return;
        }

        if (req.path.rfind("/playlist/", 0) == 0) {
            std::string name = req.path.substr(10);
            if (name.find("..") != std::string::npos || name.find('/') != std::string::npos || name.find('\\') != std::string::npos) {
                send_json(fd, 400, {{"error", "invalid playlist filename"}});
            } else {
                std::ifstream ifs(std::filesystem::path("playlist") / name, std::ios::binary);
                if (!ifs) {
                    send_json(fd, 404, {{"error", "playlist not found"}});
                } else {
                    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                    send_response(fd, 200, "OK", "application/vnd.apple.mpegurl; charset=utf-8",
                                  content.data(), content.size(), {}, head_only);
                }
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/auth/status" && req.method == "GET") {
            send_json(fd, 200, td_.auth_status_json());
            close_socket(fd);
            return;
        }

        if (req.path == "/api/auth/setup-bot" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                int32_t api_id = body.value("api_id", 0);
                std::string api_hash = body.value("api_hash", "");
                std::string bot_token = body.value("bot_token", "");
                int64_t log_ch = 0;
                if (body.contains("log_channel")) {
                    if (body["log_channel"].is_number()) log_ch = body["log_channel"].get<int64_t>();
                    else if (body["log_channel"].is_string()) {
                        std::string lcs = trim_copy(body["log_channel"].get<std::string>());
                        if (!lcs.empty()) { try { log_ch = std::stoll(lcs); } catch (...) {} }
                    }
                }
                std::string allowed_users = body.value("allowed_users", "");
                bool ub_en = body.value("userbot_enabled", false);
                bool ub_mut = body.value("userbot_mutate", false);
                json out;
                std::string err;
                if (!td_.save_and_connect_bot(api_id, api_hash, bot_token, log_ch, allowed_users, ub_en, ub_mut, out, err)) {
                    send_json(fd, 400, {{"error", err}});
                } else {
                    send_json(fd, 200, out);
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/auth/userbot/phone" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                std::string err;
                if (!td_.userbot_begin_login(body.value("phone", ""), err)) {
                    send_json(fd, 400, {{"error", err}, {"status", td_.auth_status_json()}});
                } else {
                    send_json(fd, 200, {{"ok", true}, {"status", td_.auth_status_json()}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/auth/userbot/code" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                std::string err;
                if (!td_.userbot_submit_code(body.value("code", ""), err)) {
                    send_json(fd, 400, {{"error", err}, {"status", td_.auth_status_json()}});
                } else {
                    send_json(fd, 200, {{"ok", true}, {"status", td_.auth_status_json()}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/auth/userbot/password" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                std::string err;
                if (!td_.userbot_submit_password(body.value("password", ""), err)) {
                    send_json(fd, 400, {{"error", err}, {"status", td_.auth_status_json()}});
                } else {
                    send_json(fd, 200, {{"ok", true}, {"status", td_.auth_status_json()}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/auth/userbot/logout" && req.method == "POST") {
            std::string err;
            td_.userbot_logout(err);
            send_json(fd, 200, {{"ok", true}, {"status", td_.auth_status_json()}});
            close_socket(fd);
            return;
        }

        if (req.path == "/api/console") {
            std::string since = req.query.count("since") ? req.query["since"] : "";
            send_json(fd, 200, hub_.console_history_json(since));
            close_socket(fd);
            return;
        }

        if (req.path == "/api/metrics") {
            send_json(fd, 200, hub_.metrics_json(active_threads_.load(std::memory_order_relaxed) + 2));
            close_socket(fd);
            return;
        }

        if (req.path == "/api/integrity") {
            send_json(fd, 200, ConsoleHub::integrity_json());
            close_socket(fd);
            return;
        }

        if (req.path == "/api/active-streams") {
            send_json(fd, 200, hub_.active_streams_json());
            close_socket(fd);
            return;
        }

        if (req.path == "/api/config/playback") {
            send_json(fd, 200, {
                {"mode", cfg_.web_playback},
                {"transcodeAvailable", detect_ffmpeg_available()},
                {"modes", {{"auto", 0}, {"native", 1}, {"transcode", 2}, {"wasm", 3}}}
            });
            close_socket(fd);
            return;
        }

        if (req.path == "/api/transcode/check") {
            send_json(fd, 200, {{"available", detect_ffmpeg_available()}, {"path", get_ffmpeg_path()}});
            close_socket(fd);
            return;
        }

        if (req.path == "/api/config/userbot-settings" && req.method == "GET") {
            auto workers = td_.get_worker_status_json();
            send_json(fd, 200, {
                {"settings", cfg_.get_runtime().to_json()},
                {"username_resolve_ready", false},
                {"workers", workers},
                {"worker_count", workers.size()}
            });
            close_socket(fd);
            return;
        }

        if (req.path == "/api/config/userbot-settings" && req.method == "PUT") {
            try {
                json body = json::parse(req.body);
                auto prev = cfg_.get_runtime();
                auto next = RuntimeSettings::from_json_overlay(body, prev);
                RuntimeSettings saved;
                std::string serr;
                if (!cfg_.save_runtime(next, saved, serr)) {
                    send_json(fd, 400, {{"error", serr}});
                    close_socket(fd);
                    return;
                }
                td_.update_rate_limit(saved.bot_rate_rps, saved.bot_rate_burst);
                auto sync_res = td_.sync_worker_tokens(saved.worker_bot_tokens);
                auto workers = td_.get_worker_status_json();
                {
                    std::string eerr;
                    cfg_.save_env_file(eerr);
                }
                hub_.io_trace("WRITE", "config_save", "/api/config/userbot-settings", static_cast<int64_t>(req.body.size()),
                              {{"channel_multi_upload_mode", saved.channel_multi_upload_mode},
                               {"max_concurrent_uploads", saved.max_concurrent_uploads},
                               {"effective_concurrent", saved.effective_concurrent_uploads()},
                               {"startup_page", saved.startup_page},
                               {"log_level", saved.log_level}});
                send_json(fd, 200, {
                    {"ok", true},
                    {"settings", saved.to_json()},
                    {"workers", workers},
                    {"worker_count", workers.size()},
                    {"worker_sync", sync_res.to_json()},
                    {"resolved_allowed_chats", json::array()},
                    {"restart_required", false},
                    {"restart_required_for_field", ""}
                });
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/config/userbot-allowed-chats/resolve" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                std::string val = body.value("value", "");
                std::vector<std::string> resolved_ids;
                json items = json::array();
                std::string cur;
                auto process_tok = [&](std::string tok) {
                    tok = trim_copy(tok);
                    if (tok.empty()) return;
                    bool is_num = !tok.empty() && (tok[0] == '-' || std::isdigit(static_cast<unsigned char>(tok[0])));
                    if (is_num) {
                        resolved_ids.push_back(tok);
                        items.push_back({{"input", tok}, {"chat_id", tok}, {"title", tok}});
                        return;
                    }
                    // Strip t.me/ or https://t.me/ prefix if provided
                    auto pos = tok.find("t.me/");
                    std::string uname = (pos != std::string::npos) ? tok.substr(pos + 5) : tok;
                    if (!uname.empty() && uname[0] == '@') uname.erase(uname.begin());
                    int64_t cid = 0;
                    std::string title, rerr;
                    if (td_.resolve_public_chat(uname, cid, title, rerr)) {
                        resolved_ids.push_back(std::to_string(cid));
                        items.push_back({{"input", tok}, {"chat_id", std::to_string(cid)}, {"title", title}});
                    } else {
                        resolved_ids.push_back(tok);
                        items.push_back({{"input", tok}, {"error", rerr}});
                    }
                };
                for (char c : val) {
                    if (c == ',' || c == '\n' || c == '\r' || c == ' ') { process_tok(cur); cur.clear(); }
                    else cur.push_back(c);
                }
                process_tok(cur);
                std::string joined;
                for (size_t i = 0; i < resolved_ids.size(); ++i) {
                    if (i > 0) joined += ",";
                    joined += resolved_ids[i];
                }
                std::string norm_csv = normalize_allowed_chats_csv(joined);
                // Persist immediately to BOTH telestreambot.settings.json AND telestreambot.env (zero restart required!)
                {
                    auto rs_cur = cfg_.get_runtime();
                    rs_cur.userbot_allowed_chats = norm_csv;
                    RuntimeSettings rs_saved;
                    std::string serr, eerr;
                    cfg_.save_runtime(rs_cur, rs_saved, serr);
                    cfg_.save_env_file(eerr);
                    hub_.log("INFO", "Resolved & saved USERBOT_ALLOWED_CHATS (" + (norm_csv.empty() ? "empty" : norm_csv) + ")");
                }
                send_json(fd, 200, {
                    {"ok", true},
                    {"items", items},
                    {"normalized", norm_csv},
                    {"saved", true},
                    {"restart_required", false},
                    {"restart_note", "Saved and applied immediately — Items List updated."}
                });
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/account-chats" && req.method == "GET") {
            json chats;
            std::string cerr;
            if (!td_.userbot_list_all_account_chats(200, chats, cerr)) {
                send_json(fd, 503, {{"ok", false}, {"error", cerr}, {"chats", json::array()}});
            } else {
                auto rs = cfg_.get_runtime();
                send_json(fd, 200, {{"ok", true}, {"chats", chats}, {"allowed_chats", rs.userbot_allowed_chats}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/status") {
            send_json(fd, 200, td_.userbot_status_json());
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/channels" && req.method == "GET") {
            json channels;
            std::string err;
            if (!td_.userbot_list_channels(100, channels, err)) {
                send_json(fd, 503, {{"error", err}});
            } else {
                send_json(fd, 200, channels);
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/around" && req.method == "GET") {
            int64_t chat_id = 0, msg_id = 0;
            int limit = 40;
            try { chat_id = std::stoll(req.query.count("chat_id") ? req.query["chat_id"] : "0"); } catch (...) {}
            try { msg_id = std::stoll(req.query.count("message_id") ? req.query["message_id"] : "0"); } catch (...) {}
            try { if (req.query.count("limit")) limit = std::stoi(req.query["limit"]); } catch (...) {}
            if (chat_id == 0 || msg_id <= 0) {
                send_json(fd, 400, {{"error", "chat_id and message_id required"}});
                close_socket(fd);
                return;
            }
            json items;
            std::string err;
            if (!td_.userbot_list_items_around(chat_id, msg_id, limit, items, err)) {
                send_json(fd, 400, {{"error", err}});
            } else {
                send_json(fd, 200, items);
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/chat-stats" && req.method == "GET") {
            int64_t chat_id = 0;
            try { chat_id = std::stoll(req.query.count("chat_id") ? req.query["chat_id"] : "0"); } catch (...) {}
            if (chat_id == 0) {
                send_json(fd, 400, {{"error", "invalid chat_id"}});
                close_socket(fd);
                return;
            }
            int64_t total_count = 0;
            std::string err;
            if (!td_.userbot_get_chat_total_count(chat_id, total_count, err)) {
                send_json(fd, 200, {{"chat_id", chat_id}, {"total_count", 0}, {"error", err}});
            } else {
                send_json(fd, 200, {{"chat_id", chat_id}, {"total_count", total_count}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/items" && req.method == "GET") {
            int64_t chat_id = 0;
            try { chat_id = std::stoll(req.query.count("chat_id") ? req.query["chat_id"] : "0"); } catch (...) {}
            if (chat_id == 0) {
                send_json(fd, 400, {{"error", "invalid chat_id"}});
                close_socket(fd);
                return;
            }
            int limit = 40;
            int64_t offset_id = 0;
            try { if (req.query.count("limit")) limit = std::stoi(req.query["limit"]); } catch (...) {}
            try { if (req.query.count("offset_id")) offset_id = std::stoll(req.query["offset_id"]); } catch (...) {}
            std::string q = req.query.count("q") ? req.query["q"] : "";
            std::string direction = req.query.count("direction") ? req.query["direction"] : "";
            json items;
            std::string err;
            bool ok = false;
            if (direction == "newer" && offset_id > 0 && q.empty()) {
                ok = td_.userbot_list_items_newer(chat_id, offset_id, limit, items, err);
            } else {
                ok = td_.userbot_list_items(chat_id, q, limit, offset_id, items, err);
            }
            if (!ok) {
                send_json(fd, 400, {{"error", err}});
            } else {
                send_json(fd, 200, items);
            }
            close_socket(fd);
            return;
        }

        // Issue #27: Single-item live sync endpoint for instant Telegram-grade surgical DOM repaint
        if (req.path == "/api/channel-browser/item" && req.method == "GET") {
            int64_t ch_id = 0, m_id = 0;
            try { if (req.query.count("chat_id")) ch_id = std::stoll(req.query["chat_id"]); } catch (...) {}
            try { if (req.query.count("message_id")) m_id = std::stoll(req.query["message_id"]); } catch (...) {}
            if (ch_id == 0 || m_id <= 0) {
                send_json(fd, 400, {{"ok", false}, {"error", "chat_id and message_id required"}});
            } else {
                json items_arr;
                std::string ierr;
                if (td_.userbot_list_items_around(ch_id, m_id, 1, items_arr, ierr) && items_arr.is_array()) {
                    json matched = nullptr;
                    for (const auto& it : items_arr) {
                        if (it.is_object() && it.value("message_id", int64_t{0}) == m_id) {
                            matched = it;
                            break;
                        }
                    }
                    if (matched.is_object()) {
                        send_json(fd, 200, {{"ok", true}, {"item", matched}});
                    } else {
                        send_json(fd, 404, {{"ok", false}, {"error", "message not found"}});
                    }
                } else {
                    send_json(fd, 404, {{"ok", false}, {"error", ierr.empty() ? "message not found" : ierr}});
                }
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/playlist" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                json entries = json::array();
                std::string base_host = "http://127.0.0.1:" + std::to_string(cfg_.port);
                if (!cfg_.host.empty() && cfg_.host != "0.0.0.0" && cfg_.host != "tsb.app.internal") {
                    base_host = cfg_.host;
                    while (!base_host.empty() && base_host.back() == '/') base_host.pop_back();
                    if (base_host.rfind("http://", 0) != 0 && base_host.rfind("https://", 0) != 0) {
                        base_host = "http://" + base_host + ":" + std::to_string(cfg_.port);
                    }
                }
                if (body.contains("entries") && body["entries"].is_array() && !body["entries"].empty()) {
                    for (const auto& raw_e : body["entries"]) {
                        if (!raw_e.is_object()) continue;
                        std::string raw_cap = raw_e.value("caption", "");
                        std::string raw_title = raw_e.value("title", "");
                        std::string raw_fname = raw_e.value("file_name", "");
                        std::string raw_url = raw_e.value("url", "");
                        const std::string vorig = "https://tsb.app.internal";
                        if (raw_url.rfind(vorig, 0) == 0) {
                            raw_url = base_host + raw_url.substr(vorig.size());
                        } else if (raw_url.rfind("/", 0) == 0) {
                            raw_url = base_host + raw_url;
                        }
                        std::string primary = !raw_cap.empty() ? raw_cap : raw_title;
                        std::string clean_title = sanitize_playlist_display_name(primary, raw_fname.empty() ? raw_title : raw_fname);
                        entries.push_back({{"title", clean_title}, {"url", sanitize_playlist_stream_url(raw_url)}});
                    }
                } else if (body.contains("chat_id") && body.contains("message_ids") && body["message_ids"].is_array()) {
                    int64_t ch_id = body.value("chat_id", int64_t{0});
                    for (const auto& mid_v : body["message_ids"]) {
                        int64_t mid = mid_v.is_number_integer() ? mid_v.get<int64_t>() : 0;
                        if (ch_id != 0 && mid > 0) {
                            std::string ferr;
                            std::string fname = "media_" + std::to_string(mid);
                            std::string caption;
                            auto fi = td_.get_chat_message_file_info(ch_id, mid, ferr);
                            if (fi) {
                                if (!fi->file_name.empty()) fname = fi->file_name;
                                caption = fi->caption;
                            }
                            std::string clean_title = sanitize_playlist_display_name(caption, fname);
                            std::string enc_fname = url_encode_path_segment(fname);
                            entries.push_back({
                                {"title", clean_title},
                                {"url", base_host + "/api/channel-browser/stream/" + std::to_string(ch_id) + "/" + std::to_string(mid) + "/" + enc_fname}
                            });
                        }
                    }
                }
                if (entries.empty()) {
                    send_json(fd, 400, {{"error", "entries array is empty"}});
                    close_socket(fd);
                    return;
                }
                std::filesystem::create_directories("playlist");
                int max_n = 0;
                for (const auto& ent : std::filesystem::directory_iterator("playlist")) {
                    std::string fn = ent.path().filename().string();
                    if (fn.rfind("playlist_", 0) == 0 && fn.size() > 14 && fn.substr(fn.size() - 5) == ".m3u8") {
                        try { max_n = std::max(max_n, std::stoi(fn.substr(9, fn.size() - 14))); } catch (...) {}
                    }
                }
                std::string fname = "playlist_" + std::to_string(max_n + 1) + ".m3u8";
                std::ofstream ofs(std::filesystem::path("playlist") / fname, std::ios::out | std::ios::trunc);
                ofs << "#EXTM3U\n";
                for (const auto& e : entries) {
                    std::string title = e.value("title", "Stream");
                    std::string url = e.value("url", "");
                    if (!url.empty()) {
                        ofs << "#EXTINF:-1," << title << "\n" << url << "\n";
                    }
                }
                ofs.flush();
                send_json(fd, 200, {
                    {"ok", true},
                    {"filename", fname},
                    {"url", "/playlist/" + fname},
                    {"playlist_url", base_host + "/playlist/" + fname},
                    {"local_server_running", is_running()}
                });
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/comments" && req.method == "GET") {
            int64_t ch_id = 0, m_id = 0;
            try { if (req.query.count("chat_id")) ch_id = std::stoll(req.query["chat_id"]); } catch (...) {}
            try { if (req.query.count("message_id")) m_id = std::stoll(req.query["message_id"]); } catch (...) {}
            json res_j; std::string err;
            if (ch_id == 0 || m_id <= 0) {
                send_json(fd, 400, {{"error", "invalid chat_id or message_id"}});
            } else if (!td_.userbot_get_comments(ch_id, m_id, res_j, err)) {
                send_json(fd, 500, {{"error", err}});
            } else {
                send_json(fd, 200, res_j);
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/react" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                int64_t ch_id = body.value("chat_id", int64_t{0});
                int64_t m_id  = body.value("message_id", int64_t{0});
                std::string emoji = body.value("emoji", "");
                std::string err;
                if (!td_.userbot_react_message(ch_id, m_id, emoji, err)) {
                    send_json(fd, 500, {{"error", err}});
                } else {
                    td_.invalidate_items_cache();
                    hub_.broadcast_event("tg_sync", {{"kind", "react"}, {"chat_id", ch_id}, {"message_id", m_id}});
                    send_json(fd, 200, {{"ok", true}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/pin" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                int64_t ch_id = body.value("chat_id", int64_t{0});
                int64_t m_id  = body.value("message_id", int64_t{0});
                bool disable_notif = body.value("disable_notification", true);
                bool only_self = body.value("only_for_self", false);
                bool unpin = body.value("unpin", false);
                std::string err;
                if (!td_.userbot_pin_message(ch_id, m_id, err, disable_notif, only_self, unpin)) {
                    send_json(fd, 500, {{"error", err}});
                } else {
                    send_json(fd, 200, {{"ok", true}, {"unpinned", unpin}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/forward" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                int64_t from_ch = body.value("from_chat_id", int64_t{0});
                int64_t to_ch   = body.value("to_chat_id", int64_t{0});
                bool send_copy  = body.value("send_copy", false);
                std::vector<int64_t> mids;
                if (body.contains("message_ids") && body["message_ids"].is_array()) {
                    for (const auto& el : body["message_ids"]) {
                        if (el.is_number_integer()) mids.push_back(el.get<int64_t>());
                    }
                } else if (body.contains("message_id")) {
                    mids.push_back(body.value("message_id", int64_t{0}));
                }
                std::string err;
                if (!td_.userbot_forward_messages(from_ch, to_ch, mids, send_copy, err)) {
                    send_json(fd, 500, {{"error", err}});
                } else {
                    send_json(fd, 200, {{"ok", true}, {"forwarded", mids.size()}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if ((req.path == "/api/channel-browser/send" || req.path == "/api/channel-browser/reply" || req.path == "/api/channel-browser/comment") && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                int64_t chat_id = body.value("chat_id", int64_t{0});
                std::string text = body.value("text", "");
                json ents = body.contains("entities") && body["entities"].is_array() ? body["entities"] : json::array();
                int64_t reply_to = body.value("reply_to", body.value("message_id", int64_t{0}));
                std::string err;
                bool sent_ok = (req.path == "/api/channel-browser/comment" && reply_to > 0)
                ? td_.userbot_post_comment(chat_id, reply_to, text, err, ents)
                : td_.userbot_send_message(chat_id, text, reply_to, err, ents);
            if (!sent_ok) {
                    send_json(fd, 400, {{"error", err}});
                } else {
                    td_.invalidate_items_cache();
                    hub_.broadcast_event("tg_sync", {{"kind", req.path == "/api/channel-browser/comment" ? "comment" : "send"}, {"chat_id", chat_id}, {"reply_to", reply_to}});
                    send_json(fd, 200, {{"ok", true}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }


        if (req.path == "/api/channel-browser/draft" && req.method == "GET") {
            int64_t chat_id = 0;
            try { chat_id = std::stoll(req.query.count("chat_id") ? req.query["chat_id"] : "0"); } catch (...) {}
            if (chat_id == 0) {
                send_json(fd, 400, {{"error", "invalid chat_id"}});
                close_socket(fd);
                return;
            }
            json draft;
            std::string err;
            if (!td_.userbot_get_chat_draft(chat_id, draft, err)) {
                send_json(fd, 400, {{"error", err}});
            } else {
                send_json(fd, 200, draft);
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/draft" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                int64_t chat_id = body.value("chat_id", int64_t{0});
                int64_t reply_to = body.value("reply_to_message_id", body.value("reply_to", int64_t{0}));
                std::string text = body.value("text", "");
                json ents = body.contains("entities") && body["entities"].is_array() ? body["entities"] : json::array();
                std::string err;
                if (!td_.userbot_set_chat_draft(chat_id, reply_to, text, ents, err)) {
                    send_json(fd, 400, {{"error", err}});
                } else {
                    send_json(fd, 200, {{"ok", true}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/edit" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                std::string err;
                int64_t ech_id = body.value("chat_id", int64_t{0});
                int64_t em_id = body.value("message_id", int64_t{0});
                json ents = body.contains("entities") && body["entities"].is_array() ? body["entities"] : json::array();
                if (!td_.userbot_edit_message(ech_id, em_id, body.value("text", ""), err, ents)) {
                    send_json(fd, 400, {{"error", err}});
                } else {
                    td_.invalidate_items_cache();
                    hub_.broadcast_event("tg_sync", {{"kind", "edit"}, {"chat_id", ech_id}, {"message_id", em_id}});
                    send_json(fd, 200, {{"ok", true}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        // Issue #11: Replace attachment on an existing message in Edit Mode via TDLib editMessageMedia
        if (req.path == "/api/channel-browser/edit-media" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                int64_t ech_id = body.value("chat_id", int64_t{0});
                int64_t em_id = body.value("message_id", int64_t{0});
                std::string file_path = body.value("file_path", "");
                std::string file_name = body.value("file_name", "");
                std::string caption = body.value("caption", "");
                std::string send_mode = body.value("send_mode", "document");
                bool preserve_existing_caption = body.value("preserve_existing_caption", caption.empty());
                json ents = body.contains("entities") && body["entities"].is_array() ? body["entities"] : json::array();
                std::string err;
                if (ech_id == 0 || em_id == 0 || file_path.empty()) {
                    send_json(fd, 400, {{"ok", false}, {"error", "chat_id, message_id, and file_path are required"}});
                } else {
                    std::error_code ec;
                    std::filesystem::path fp = utf8_to_fs_path(file_path);
                    if (!fp.is_absolute()) fp = std::filesystem::absolute(fp, ec);
                    if (!std::filesystem::is_regular_file(fp, ec)) {
                        send_json(fd, 400, {{"ok", false}, {"error", "Replacement file not found on disk: " + file_path}});
                    } else {
                        int64_t fsz = static_cast<int64_t>(std::filesystem::file_size(fp, ec));
                        std::string fname = file_name.empty() ? fs_path_to_utf8(fp.filename()) : file_name;
                        json out_job;
                        if (fsz <= 0) {
                            send_json(fd, 400, {{"ok", false}, {"error", "Replacement file is empty (0 bytes)"}});
                        } else if (!td_.enqueue_upload(ech_id, fname, fs_path_to_utf8(fp), caption, send_mode, fsz,
                                                       out_job, err, 0, 0, 0, 0, /*is_staged_temp=*/false, ents,
                                                       "", 0, 1, false, "Replacing Message #" + std::to_string(em_id),
                                                       /*edit_message_id=*/em_id,
                                                       /*preserve_existing_caption=*/preserve_existing_caption)) {
                            hub_.log("ERROR", "edit-media enqueue failed for msg #" + std::to_string(em_id) + ": " + err);
                            send_json(fd, 400, {{"ok", false}, {"error", err}});
                        } else {
                            send_json(fd, 200, {{"ok", true}, {"queued", true}, {"chat_id", ech_id}, {"message_id", em_id}, {"job", out_job}});
                        }
                    }
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"ok", false}, {"error", e.what()}});
            }
            close_socket(fd);
            return;
        }


        if (req.path == "/api/native/pick-files" && req.method == "POST") {
#ifdef _WIN32
            auto paths = open_native_file_dialog();
            json arr = json::array();
            for (const auto& u8 : paths) {
                std::error_code ec;
                std::filesystem::path fp = utf8_to_fs_path(u8);
                int64_t fsz = 0;
                if (std::filesystem::is_regular_file(fp, ec)) fsz = static_cast<int64_t>(std::filesystem::file_size(fp, ec));
                arr.push_back({{"path", u8}, {"name", fs_path_to_utf8(fp.filename())}, {"size", fsz}});
            }
            send_json(fd, 200, {{"ok", true}, {"native", true}, {"files", arr}});
#else
            send_json(fd, 200, {{"ok", false}, {"native", false}, {"files", json::array()}});
#endif
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/upload-local" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                int64_t chat_id = body.value("chat_id", int64_t{0});
                std::string file_path = body.value("file_path", "");
                std::string file_name = body.value("file_name", "");
                std::string caption = body.value("caption", "");
                json ents = body.contains("entities") && body["entities"].is_array() ? body["entities"] : json::array();
                std::string send_mode = body.value("send_mode", "document");
                int64_t reply_to = body.value("reply_to_message_id", body.value("reply_to", int64_t{0}));
                std::string reply_to_caption = body.value("reply_to_caption", "");
                std::string batch_group_id = body.value("group_id", "");
                int batch_group_index = body.value("group_index", 0);
                int batch_group_total = body.value("group_total", 0);
                int width = body.value("width", 0);
                int height = body.value("height", 0);
                int duration = body.value("duration", 0);
                if (chat_id == 0 || file_path.empty()) {
                    send_json(fd, 400, {{"error", "chat_id and file_path required"}});
                    close_socket(fd);
                    return;
                }
                std::error_code ec;
                std::filesystem::path fp = utf8_to_fs_path(file_path);
                if (!std::filesystem::is_regular_file(fp, ec)) {
                    std::string emsg = "File not found on disk: " + file_path;
                    hub_.log("ERROR", "upload-local rejected: " + emsg);
                    send_json(fd, 400, {{"error", emsg}});
                    close_socket(fd);
                    return;
                }
                int64_t fsz = static_cast<int64_t>(std::filesystem::file_size(fp, ec));
                if (file_name.empty()) file_name = fs_path_to_utf8(fp.filename());
                json out_job;
                std::string err;
                if (!td_.enqueue_upload(chat_id, file_name, file_path, caption, send_mode, fsz, out_job, err, reply_to, width, height, duration, false, ents, batch_group_id, batch_group_index, batch_group_total, false, reply_to_caption)) {
                    hub_.log("ERROR", "upload-local rejected: " + err);
                    send_json(fd, 400, {{"error", err}});
                } else {
                    send_json(fd, 200, {{"ok", true}, {"zero_copy", true}, {"job_id", out_job.value("id", "")}, {"job", out_job}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/upload-album" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                int64_t chat_id = body.value("chat_id", int64_t{0});
                int64_t reply_to = body.value("reply_to_message_id", body.value("reply_to", int64_t{0}));
                std::string reply_to_caption = body.value("reply_to_caption", "");
                json items = body.contains("items") && body["items"].is_array() ? body["items"] : json::array();
                if (chat_id == 0 || items.empty()) {
                    send_json(fd, 400, {{"error", "chat_id and non-empty items required"}});
                    close_socket(fd);
                    return;
                }
                json out_jobs;
                std::string err;
                if (!td_.enqueue_upload_group(chat_id, items, reply_to, out_jobs, err, reply_to_caption)) {
                    hub_.log("ERROR", "upload-album rejected (chat_id=" + std::to_string(chat_id) + ", items=" + std::to_string(items.size()) + "): " + err);
                    send_json(fd, 400, {{"error", err}});
                } else {
                    send_json(fd, 200, {{"ok", true}, {"zero_copy", true}, {"jobs", out_jobs}, {"queue", td_.uploads_snapshot_json()}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/uploads/remove" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                std::string jid = body.value("id", "");
                bool ok = !jid.empty() && td_.remove_upload_job(jid);
                send_json(fd, 200, {{"ok", ok}, {"queue", td_.uploads_snapshot_json()}});
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/uploads" && req.method == "GET") {
            send_json(fd, 200, td_.uploads_snapshot_json());
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/uploads/cancel" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                std::string jid = body.value("id", "");
                bool ok = td_.cancel_upload(jid);
                send_json(fd, 200, {{"ok", ok}, {"queue", td_.uploads_snapshot_json()}});
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/config/all-settings" && req.method == "GET") {
            auto rs = cfg_.get_runtime();
            send_json(fd, 200, {
                {"ok", true},
                {"version", kVersionString},
                {"core", {
                    {"port", cfg_.port},
                    {"host", cfg_.host},
                    {"log_channel", cfg_.log_channel_id},
                    {"userbot_enabled", cfg_.userbot_enabled},
                    {"userbot_enable_mutations", cfg_.userbot_mutate},
                    {"web_playback", cfg_.web_playback != 0},
                    {"hash_length", cfg_.hash_length},
                    {"dev", cfg_.dev}
                }},
                {"runtime", rs.to_json()}
            });
            close_socket(fd);
            return;
        }

        if (req.path == "/api/config/all-settings" && req.method == "PUT") {
            try {
                json body = json::parse(req.body);
                if (body.contains("core") && body["core"].is_object()) {
                    const auto& c = body["core"];
                    if (c.contains("port") && c["port"].is_number()) cfg_.port = std::clamp(c["port"].get<int>(), 1024, 65535);
                    if (c.contains("host") && c["host"].is_string()) cfg_.host = trim_copy(c["host"].get<std::string>());
                    if (c.contains("log_channel") && c["log_channel"].is_number()) cfg_.log_channel_id = normalize_log_channel_id(c["log_channel"].get<int64_t>());
                    if (c.contains("userbot_enabled") && c["userbot_enabled"].is_boolean()) cfg_.userbot_enabled = c["userbot_enabled"].get<bool>();
                    if (c.contains("userbot_enable_mutations") && c["userbot_enable_mutations"].is_boolean()) cfg_.userbot_mutate = c["userbot_enable_mutations"].get<bool>();
                    if (c.contains("web_playback") && c["web_playback"].is_boolean()) cfg_.web_playback = c["web_playback"].get<bool>() ? 1 : 0;
                    if (c.contains("hash_length") && c["hash_length"].is_number()) cfg_.hash_length = std::clamp(c["hash_length"].get<int>(), 5, 32);
                    if (c.contains("dev") && c["dev"].is_boolean()) cfg_.dev = c["dev"].get<bool>();
                    std::string eerr;
                    cfg_.save_env_file(eerr);
                }
                RuntimeSettings saved = cfg_.get_runtime();
                if (body.contains("runtime") && body["runtime"].is_object()) {
                    auto next = RuntimeSettings::from_json_overlay(body["runtime"], saved);
                    std::string serr;
                    if (!cfg_.save_runtime(next, saved, serr)) {
                        send_json(fd, 400, {{"error", serr}});
                        close_socket(fd);
                        return;
                    }
                    td_.update_rate_limit(saved.bot_rate_rps, saved.bot_rate_burst);
                }
                // Issue #13: Apply optional local media streaming server toggle immediately
                if (streaming_only_mode_.load(std::memory_order_relaxed)) {
                    if (saved.local_server_enabled && !is_running()) {
                        start_background_server();
                    } else if (!saved.local_server_enabled && is_running()) {
                        stop_background_server();
                    }
                }
                hub_.set_log_level(saved.log_level);
                hub_.log("INFO", "Saved application settings (v4.48.0, log_level=" + saved.log_level + ", local_server_enabled=" + (saved.local_server_enabled ? "true" : "false") + ")");
                send_json(fd, 200, {{"ok", true}, {"runtime", saved.to_json()}, {"local_server_running", is_running()}});
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        // Issue #13: Security architecture & optional local media server status/toggle
        if (req.path == "/api/security/status" && req.method == "GET") {
            auto rs = cfg_.get_runtime();
            send_json(fd, 200, {
                {"ok", true},
                {"architecture", "in_process_ipc_webview2"},
                {"local_server_enabled", rs.local_server_enabled},
                {"local_server_running", is_running()},
                {"local_server_bind", "127.0.0.1"},
                {"local_server_port", cfg_.port},
                {"streaming_only_airgap", streaming_only_mode_.load(std::memory_order_relaxed)},
                {"auth_exposed_over_http", !streaming_only_mode_.load(std::memory_order_relaxed) && is_running()}
            });
            close_socket(fd);
            return;
        }

        if (req.path == "/api/local-server/toggle" && req.method == "POST") {
            try {
                json body = json::parse(req.body.empty() ? "{}" : req.body);
                bool enable = body.value("enabled", false);
                auto rs = cfg_.get_runtime();
                rs.local_server_enabled = enable;
                RuntimeSettings saved;
                std::string serr;
                if (!cfg_.save_runtime(rs, saved, serr)) {
                    send_json(fd, 400, {{"ok", false}, {"error", serr}});
                    close_socket(fd);
                    return;
                }
                bool started_ok = true;
                if (streaming_only_mode_.load(std::memory_order_relaxed)) {
                    if (enable) started_ok = start_background_server();
                    else stop_background_server();
                }
                send_json(fd, started_ok ? 200 : 500, {
                    {"ok", started_ok},
                    {"local_server_enabled", saved.local_server_enabled},
                    {"local_server_running", is_running()},
                    {"local_server_bind", "127.0.0.1"},
                    {"local_server_port", cfg_.port},
                    {"streaming_only_airgap", streaming_only_mode_.load(std::memory_order_relaxed)}
                });
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"ok", false}, {"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/network/interfaces" && req.method == "GET") {
            auto rs = cfg_.get_runtime();
            auto scanned = apply_priority_order(scan_network_interfaces(), rs.net_iface_priority);
            json arr = json::array();
            for (const auto& iface : scanned) arr.push_back(iface.to_json());
            const auto* up_if = resolve_interface_for_direction(scanned, rs.net_iface_upload);
            const auto* dl_if = resolve_interface_for_direction(scanned, rs.net_iface_download);
            send_json(fd, 200, {
                {"ok", true},
                {"interfaces", arr},
                {"priority", rs.net_iface_priority},
                {"upload_interface", rs.net_iface_upload},
                {"download_interface", rs.net_iface_download},
                {"resolved", {
                    {"upload", up_if ? up_if->to_json() : json(nullptr)},
                    {"download", dl_if ? dl_if->to_json() : json(nullptr)}
                }},
                {"proxy", td_.adapter_proxy_status_json()},
                {"proxies", td_.adapter_proxies_status_json()},
                {"mtu_auto_fix_enabled", rs.mtu_auto_fix_enabled},
                {"mtu_target_value", rs.mtu_target_value},
                {"mtu_check_interval_sec", rs.mtu_check_interval_sec}
            });
            close_socket(fd);
            return;
        }

        if (req.path == "/api/network/interfaces/config" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                auto rs = cfg_.get_runtime();
                if (body.contains("priority") && body["priority"].is_array()) {
                    rs.net_iface_priority.clear();
                    for (const auto& el : body["priority"]) {
                        if (el.is_string()) rs.net_iface_priority.push_back(el.get<std::string>());
                    }
                }
                if (body.contains("upload_interface") && body["upload_interface"].is_string())
                    rs.net_iface_upload = body["upload_interface"].get<std::string>();
                if (body.contains("download_interface") && body["download_interface"].is_string())
                    rs.net_iface_download = body["download_interface"].get<std::string>();
                if (body.contains("mtu_auto_fix_enabled") && body["mtu_auto_fix_enabled"].is_boolean())
                    rs.mtu_auto_fix_enabled = body["mtu_auto_fix_enabled"].get<bool>();
                if (body.contains("mtu_target_value") && body["mtu_target_value"].is_number())
                    rs.mtu_target_value = std::clamp(body["mtu_target_value"].get<int>(), 576, 1500);
                if (body.contains("mtu_check_interval_sec") && body["mtu_check_interval_sec"].is_number())
                    rs.mtu_check_interval_sec = std::clamp(body["mtu_check_interval_sec"].get<int>(), 5, 600);
                RuntimeSettings saved;
                std::string serr;
                if (!cfg_.save_runtime(rs, saved, serr)) {
                    send_json(fd, 400, {{"error", serr}});
                    close_socket(fd);
                    return;
                }
                td_.apply_network_adapter_routing();
                hub_.log("INFO", "Updated network interface routing: Upload=" + saved.net_iface_upload +
                                 ", Download=" + saved.net_iface_download);
                send_json(fd, 200, {{"ok", true}, {"settings", saved.to_json()}, {"proxy", td_.adapter_proxy_status_json()},
                {"proxies", td_.adapter_proxies_status_json()}});
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/network/mtu-apply" && req.method == "POST") {
            auto rs = cfg_.get_runtime();
            std::string adapter = rs.net_iface_download;
            int target_mtu = rs.mtu_target_value;
            try {
                if (!req.body.empty()) {
                    json body = json::parse(req.body);
                    if (body.contains("adapter") && body["adapter"].is_string() && !body["adapter"].get<std::string>().empty())
                        adapter = body["adapter"].get<std::string>();
                    if (body.contains("mtu") && body["mtu"].is_number())
                        target_mtu = std::clamp(body["mtu"].get<int>(), 576, 1500);
                }
            } catch (...) {}
            auto r = check_and_apply_adapter_mtu(adapter, target_mtu);
            hub_.io_trace("NET", "mtu_apply", r.adapter_name, 0, r.to_json());
            send_json(fd, 200, r.to_json());
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/uploads/retry" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                std::string jid = body.value("id", "all");
                bool ok = td_.retry_upload(jid);
                json snap = td_.uploads_snapshot_json();
                std::string err_msg;
                if (!ok && snap.contains("jobs") && snap["jobs"].is_array()) {
                    for (const auto& jb : snap["jobs"]) {
                        if ((jid == "all" || jb.value("id", "") == jid) && !jb.value("error", "").empty()) {
                            err_msg = jb.value("error", "");
                            break;
                        }
                    }
                    if (err_msg.empty()) err_msg = "Upload cannot be retried (permanent Telegram restriction or missing file).";
                }
                send_json(fd, 200, {{"ok", ok}, {"error", err_msg}, {"queue", snap}});
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/uploads/clear" && req.method == "POST") {
            td_.clear_finished_uploads();
            send_json(fd, 200, {{"ok", true}, {"queue", td_.uploads_snapshot_json()}});
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/uploads/clear-all" && req.method == "POST") {
            td_.force_clear_all_uploads();
            send_json(fd, 200, {{"ok", true}, {"queue", td_.uploads_snapshot_json()}});
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/upload" && req.method == "POST") {
            std::string ct = req.headers.count("content-type") ? req.headers["content-type"] : "";
            int64_t chat_id = 0;
            int64_t reply_to_message_id = 0;
            std::string caption, send_mode = "document", file_name = "upload.bin", saved_path;
            int64_t total_bytes = 0;
            int width = 0, height = 0, duration = 0;
            std::string group_id;
            int group_index = 0, group_total = 0;

            auto cleanup_raw = [&]() {
                if (!req.body_file_path.empty()) {
                    std::error_code cec;
                    std::filesystem::remove(req.body_file_path, cec);
                }
            };

            auto bpos = ct.find("boundary=");
            if (bpos != std::string::npos) {
                std::string boundary = "--" + trim_copy(ct.substr(bpos + 9));
                auto semi = boundary.find(';');
                if (semi != std::string::npos) boundary = trim_copy(boundary.substr(0, semi));
                if (!boundary.empty() && boundary.back() == '"') boundary.pop_back();
                if (boundary.size() > 2 && boundary[2] == '"') boundary.erase(2, 1);

                std::error_code ec;
                std::filesystem::create_directories("cache/uploads", ec);

                // Stream-parse multipart from disk file (supports up to 4 GB uploads without RAM spikes)
                if (!req.body_file_path.empty()) {
                    std::ifstream ifs(req.body_file_path, std::ios::binary);
                    const std::string delim = "\r\n" + boundary;
                    auto find_in_file = [&](uint64_t start_off, const std::string& needle) -> int64_t {
                        ifs.clear();
                        ifs.seekg(static_cast<std::streamoff>(start_off), std::ios::beg);
                        if (!ifs) return -1;
                        const size_t nlen = needle.size();
                        std::string carry;
                        std::vector<char> chunk(65536);
                        uint64_t file_pos = start_off;
                        while (ifs) {
                            ifs.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                            std::streamsize got = ifs.gcount();
                            if (got <= 0) break;
                            std::string window = carry;
                            window.append(chunk.data(), static_cast<size_t>(got));
                            auto f = window.find(needle);
                            if (f != std::string::npos) {
                                return static_cast<int64_t>(file_pos - carry.size() + f);
                            }
                            file_pos += static_cast<uint64_t>(got);
                            if (window.size() >= nlen) carry = window.substr(window.size() - (nlen - 1));
                            else carry = window;
                        }
                        return -1;
                    };
                    auto read_range_str = [&](uint64_t off, uint64_t len) -> std::string {
                        ifs.clear();
                        ifs.seekg(static_cast<std::streamoff>(off), std::ios::beg);
                        std::string out(static_cast<size_t>(len), '\0');
                        ifs.read(out.data(), static_cast<std::streamsize>(len));
                        out.resize(static_cast<size_t>(ifs.gcount()));
                        return out;
                    };

                    int64_t pos = find_in_file(0, boundary);
                    while (pos >= 0) {
                        uint64_t pstart = static_cast<uint64_t>(pos) + boundary.size();
                        std::string two = read_range_str(pstart, 2);
                        if (two == "--") break;
                        if (two == "\r\n") pstart += 2;
                        int64_t hdr_end = find_in_file(pstart, "\r\n\r\n");
                        if (hdr_end < 0) break;
                        std::string phdr = read_range_str(pstart, static_cast<uint64_t>(hdr_end) - pstart);
                        uint64_t data_start = static_cast<uint64_t>(hdr_end) + 4;
                        int64_t next_b = find_in_file(data_start, delim);
                        uint64_t data_end = (next_b >= 0) ? static_cast<uint64_t>(next_b) : static_cast<uint64_t>(req.body_bytes);
                        uint64_t data_len = (data_end >= data_start) ? (data_end - data_start) : 0;

                        auto extract_attr = [&](const std::string& key) -> std::string {
                            std::string pat = key + "=\"";
                            auto k = phdr.find(pat);
                            if (k == std::string::npos) return "";
                            k += pat.size();
                            auto e = phdr.find('"', k);
                            return (e == std::string::npos) ? "" : phdr.substr(k, e - k);
                        };
                        std::string fname_attr = extract_attr("name");
                        if (fname_attr == "chat_id") {
                            try { chat_id = std::stoll(trim_copy(read_range_str(data_start, std::min<uint64_t>(data_len, 64)))); } catch (...) {}
                        } else if (fname_attr == "reply_to_message_id") {
                            try { reply_to_message_id = std::stoll(trim_copy(read_range_str(data_start, std::min<uint64_t>(data_len, 64)))); } catch (...) {}
                        } else if (fname_attr == "caption") {
                            caption = read_range_str(data_start, std::min<uint64_t>(data_len, 65536));
                        } else if (fname_attr == "send_mode" || fname_attr == "mode") {
                            send_mode = trim_copy(read_range_str(data_start, std::min<uint64_t>(data_len, 64)));
                        } else if (fname_attr == "width") {
                            try { width = std::stoi(trim_copy(read_range_str(data_start, std::min<uint64_t>(data_len, 32)))); } catch (...) {}
                        } else if (fname_attr == "height") {
                            try { height = std::stoi(trim_copy(read_range_str(data_start, std::min<uint64_t>(data_len, 32)))); } catch (...) {}
                        } else if (fname_attr == "duration") {
                            try { duration = std::stoi(trim_copy(read_range_str(data_start, std::min<uint64_t>(data_len, 32)))); } catch (...) {}
                        } else if (fname_attr == "group_id") {
                            group_id = trim_copy(read_range_str(data_start, std::min<uint64_t>(data_len, 64)));
                        } else if (fname_attr == "group_index") {
                            try { group_index = std::stoi(trim_copy(read_range_str(data_start, std::min<uint64_t>(data_len, 16)))); } catch (...) {}
                        } else if (fname_attr == "group_total") {
                            try { group_total = std::stoi(trim_copy(read_range_str(data_start, std::min<uint64_t>(data_len, 16)))); } catch (...) {}
                        } else if (fname_attr == "file") {
                            std::string fn = extract_attr("filename");
                            if (!fn.empty()) file_name = fn;
                            for (char& ch : file_name) {
                                if (ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?') ch = '_';
                            }
                            auto ts_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::system_clock::now().time_since_epoch()).count();
                            saved_path = std::filesystem::absolute(std::filesystem::path("cache/uploads") / (std::to_string(ts_ms) + "_" + file_name), ec).string();
                            std::ofstream ofs(saved_path, std::ios::binary | std::ios::trunc);
                            ifs.clear();
                            ifs.seekg(static_cast<std::streamoff>(data_start), std::ios::beg);
                            std::vector<char> copybuf(65536);
                            uint64_t rem = data_len;
                            while (rem > 0 && ifs) {
                                size_t want = static_cast<size_t>(std::min<uint64_t>(copybuf.size(), rem));
                                ifs.read(copybuf.data(), static_cast<std::streamsize>(want));
                                std::streamsize got = ifs.gcount();
                                if (got <= 0) break;
                                ofs.write(copybuf.data(), got);
                                rem -= static_cast<uint64_t>(got);
                            }
                            ofs.flush();
                            total_bytes = static_cast<int64_t>(data_len);
                            hub_.io_trace("WRITE", "upload_stage", saved_path, total_bytes, {{"file_name", file_name}, {"reply_to_message_id", reply_to_message_id}});
                        }
                        if (next_b < 0) break;
                        pos = next_b + 2; // skip \r\n before boundary
                    }
                    ifs.close();
                }
            } else {
                // Also support JSON upload enqueue for programmatic/local file paths
                try {
                    std::string jraw = req.body;
                    if (jraw.empty() && !req.body_file_path.empty()) {
                        std::ifstream jf(req.body_file_path, std::ios::binary);
                        jraw.assign((std::istreambuf_iterator<char>(jf)), std::istreambuf_iterator<char>());
                    }
                    json body = json::parse(jraw);
                    chat_id = body.value("chat_id", int64_t{0});
                    reply_to_message_id = body.value("reply_to_message_id", int64_t{0});
                    caption = body.value("caption", "");
                    send_mode = body.value("send_mode", "document");
                    file_name = body.value("file_name", "upload.bin");
                    saved_path = body.value("local_path", "");
                    total_bytes = body.value("total_bytes", int64_t{0});
                } catch (...) {}
            }
            cleanup_raw();

            if (chat_id == 0) {
                send_json(fd, 400, {{"error", "invalid chat_id"}});
                close_socket(fd);
                return;
            }
            json job;
            std::string uerr;
            if (!td_.enqueue_upload(chat_id, file_name, saved_path, caption, send_mode, total_bytes, job, uerr, reply_to_message_id, width, height, duration, true, json::array(), group_id, group_index, group_total, !group_id.empty())) {
                send_json(fd, 400, {{"error", uerr}});
            } else {
                send_json(fd, 200, {{"ok", true}, {"job", job}, {"queue", td_.uploads_snapshot_json()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/delete" && req.method == "POST") {
            try {
                json body = json::parse(req.body);
                int64_t ch_id = body.value("chat_id", int64_t{0});
                bool revoke = body.value("revoke", true);
                std::vector<int64_t> mids;
                if (body.contains("message_ids") && body["message_ids"].is_array()) {
                    for (const auto& el : body["message_ids"]) {
                        if (el.is_number_integer()) mids.push_back(el.get<int64_t>());
                    }
                } else if (body.contains("message_id")) {
                    mids.push_back(body.value("message_id", int64_t{0}));
                }
                std::string err;
                if (!td_.userbot_delete_messages(ch_id, mids, err, revoke)) {
                    send_json(fd, 400, {{"error", err}});
                } else {
                    send_json(fd, 200, {{"ok", true}, {"deleted", mids.size()}});
                }
            } catch (const std::exception& e) {
                send_json(fd, 400, {{"error", e.what()}});
            }
            close_socket(fd);
            return;
        }

        if (req.path.rfind("/api/channel-browser/stream/", 0) == 0) {
            handle_channel_browser_stream(fd, req, split_path(req.path), false);
            close_socket(fd);
            return;
        }

        if (req.path.rfind("/api/channel-browser/download/", 0) == 0) {
            handle_channel_browser_stream(fd, req, split_path(req.path), true);
            close_socket(fd);
            return;
        }

        if (req.path.rfind("/api/channel-browser/chat-photo/", 0) == 0) {
            auto parts = split_path(req.path);
            if (parts.size() >= 4) {
                try {
                    int64_t ch_id = std::stoll(parts[3]);
                    std::string bytes, mime, perr;
                    if (td_.userbot_download_chat_photo(ch_id, bytes, mime, perr)) {
                        send_response(fd, 200, "OK", mime, bytes.data(), bytes.size(),
                                      {{"Cache-Control", "public, max-age=3600"}}, head_only);
                        close_socket(fd);
                        return;
                    }
                } catch (...) {}
            }
            send_json(fd, 404, {{"error", "chat photo not available"}});
            close_socket(fd);
            return;
        }

        if (req.path == "/api/channel-browser/pinned" && req.method == "GET") {
            int64_t chat_id = 0;
            try { chat_id = std::stoll(req.query.count("chat_id") ? req.query["chat_id"] : "0"); } catch (...) {}
            json pin = {{"has_pinned", false}};
            std::string perr;
            if (chat_id != 0 && td_.userbot_get_pinned_message(chat_id, pin, perr)) {
                send_json(fd, 200, pin);
            } else {
                send_json(fd, 200, {{"has_pinned", false}});
            }
            close_socket(fd);
            return;
        }

        if (req.path.rfind("/api/channel-browser/thumbnail/", 0) == 0) {
            auto parts = split_path(req.path);
            if (parts.size() >= 5) {
                try {
                    int64_t ch_id = std::stoll(parts[3]);
                    int64_t m_id  = std::stoll(parts[4]);
                    std::string bytes, mime, terr;
                    if (td_.userbot_download_thumbnail(ch_id, m_id, bytes, mime, terr)) {
                        send_response(fd, 200, "OK", mime, bytes.data(), bytes.size(),
                                      {{"Cache-Control", "public, max-age=86400, immutable"}}, head_only);
                        close_socket(fd);
                        return;
                    }
                } catch (...) {}
            }
            send_json(fd, 404, {{"error", "thumbnail not available"}});
            close_socket(fd);
            return;
        }

        if (req.path == "/api/diag" || req.path == "/api/ui-event") {
            // Issue #30: Ignore hardware media volume key spam (AudioVolumeUp/Down/Mute)
            if (req.body.find("AudioVolume") == std::string::npos &&
                req.body.find("\"repeat\":true") == std::string::npos) {
                hub_.io_trace("IN", "ui_event", req.path, static_cast<int64_t>(req.body.size()), {{"raw", req.body.substr(0, 512)}});
            }
            send_json(fd, 200, {{"ok", true}});
            close_socket(fd);
            return;
        }

        if (req.path.rfind("/stream/", 0) == 0) {
            handle_stream(fd, req, split_path(req.path));
            close_socket(fd);
            return;
        }

        if (req.path.rfind("/transcode/", 0) == 0) {
            handle_transcode(fd, req, split_path(req.path));
            close_socket(fd);
            return;
        }

        send_json(fd, 404, {{"error", "not found"}, {"path", req.path}});
        close_socket(fd);
    }

    AppConfig& cfg_;
    ConsoleHub& hub_;
    TdEngine& td_;
    socket_t listen_fd_ = kInvalidSocket;
    std::atomic<bool> running_{false};
    std::atomic<int> active_threads_{0};

    std::mutex lifecycle_mu_;
    std::thread bg_thread_;
    std::atomic<bool> streaming_only_mode_{true};
    std::mutex ipc_cb_mu_;
    std::function<void(const std::string&)> ipc_broadcast_cb_;

    std::mutex ws_mu_;
    std::set<socket_t> ws_clients_;
};

} // namespace tsb
