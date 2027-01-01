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
#include <regex>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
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

bool isLegacyMsgIdTag(const std::string& tag) {
    if (tag.size() <= 5 || tag.rfind("#MSG_", 0) != 0) return false;
    for (size_t i = 5; i < tag.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(tag[i]))) return false;
    }
    return true;
}

std::string urlEncodeFilename(const std::string& raw) {
    std::string out;
    out.reserve(raw.size() * 2);
    for (unsigned char c : raw) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
            || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", static_cast<unsigned int>(c));
            out += buf;
        }
    }
    return out.empty() ? std::string("media") : out;
}

int hexValLocal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

std::string urlDecodeSegment(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int h1 = hexValLocal(s[i + 1]);
            int h2 = hexValLocal(s[i + 2]);
            if (h1 >= 0 && h2 >= 0) {
                out.push_back(static_cast<char>((h1 << 4) | h2));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

int64_t nowEpochMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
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

    hub_.install_crash_handler([this]() {
        flushTransactionsNow();
    });

    cfg_.load_from_env_and_file("telestreambot.env");
    {
        std::lock_guard<std::mutex> lk(tx_mu_);
        loadTransactionsFromDiskLocked();
    }

    bool show_panel = envTruthy("SG_SHOW_PANEL") || envTruthy("TSB_SHOW_PANEL");
    bool ui_harness = envTruthy("SG_LBBDSA_UI_HARNESS");
    bool pseudo_session = envTruthy("SG_LBBDSA_PSEUDO_SESSION");
    bool full_audit = envTruthy("SG_LBBDSA_FULL_AUDIT");
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) continue;
        std::string arg(argv[i]);
        if (arg == "--somethinggram-panel" || arg == "--telestream-panel" || arg == "--tsb-panel") {
            show_panel = true;
        } else if (arg == "--sg-lbbdsa-ui-harness") {
            ui_harness = true;
        } else if (arg == "--sg-lbbdsa-pseudo-session") {
            pseudo_session = true;
        } else if (arg == "--sg-lbbdsa-full-audit") {
            full_audit = true;
        } else if (arg.rfind("--sg-port=", 0) == 0) {
            try {
                cfg_.port = std::stoi(arg.substr(10));
            } catch (...) {}
        } else if (arg.rfind("--tsb-port=", 0) == 0) {
            try {
                cfg_.port = std::stoi(arg.substr(11));
            } catch (...) {}
        }
    }
    show_panel_on_start_.store(show_panel, std::memory_order_relaxed);
    lbbdsa_ui_harness_.store(ui_harness, std::memory_order_relaxed);
    lbbdsa_pseudo_session_.store(pseudo_session, std::memory_order_relaxed);
    lbbdsa_full_audit_.store(full_audit, std::memory_order_relaxed);

    hub_.log("INFO", std::string("Somethinggram Native Engine ") + kVersionString + " initialized inside Somethinggram (" + kUpstreamTag + ").");
    hub_.trace("lifecycle", "native_startup", {
        {"tsb_version", std::string(kVersionString)},
        {"upstream_tag", std::string(kUpstreamTag)},
        {"loopback_only", !Security::kAllowNonLoopbackBind},
        {"csprng_token_bytes", Security::kSessionTokenBytes},
        {"log_level", hub_.get_log_level()}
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
    flushTransactionsNow();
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

void TeleStreamRuntime::setProxyApplyCallback(ProxyApplyCallback cb) {
    bool active = false;
    uint16_t port = 0;
    std::string name;
    {
        std::lock_guard<std::mutex> lk(proxy_cb_mu_);
        proxy_apply_cb_ = std::move(cb);
        port = active_adapter_port_;
        name = active_adapter_name_;
        active = (port != 0);
    }
    if (active) {
        ProxyApplyCallback copy;
        {
            std::lock_guard<std::mutex> lk(proxy_cb_mu_);
            copy = proxy_apply_cb_;
        }
        if (copy) copy(true, port, name);
    }
}

uint16_t TeleStreamRuntime::activeAdapterProxyPort() const {
    std::lock_guard<std::mutex> lk(proxy_cb_mu_);
    return active_adapter_port_;
}

std::string TeleStreamRuntime::activeAdapterName() const {
    std::lock_guard<std::mutex> lk(proxy_cb_mu_);
    return active_adapter_name_;
}

std::string TeleStreamRuntime::urlEncodePathSegment(const std::string& seg) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(seg.size() * 3 / 2 + 8);
    for (unsigned char c : seg) {
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out.empty() ? std::string("media") : out;
}

std::string TeleStreamRuntime::sanitizePlaylistStreamUrl(const std::string& raw_url) {
    std::string url = tsb::trim_copy(raw_url);
    if (url.empty()) return url;
    std::string query;
    const size_t qpos = url.find('?');
    if (qpos != std::string::npos) {
        query = url.substr(qpos);
        url = url.substr(0, qpos);
    }
    const size_t slash = url.rfind('/');
    if (slash == std::string::npos || slash + 1 >= url.size()) return url + query;
    const std::string prefix = url.substr(0, slash + 1);
    const std::string leaf = url.substr(slash + 1);
    const std::string decoded = urlDecodeSegment(leaf);
    return prefix + urlEncodePathSegment(decoded) + query;
}

std::string TeleStreamRuntime::sanitizePlaylistDisplayName(const std::string& caption, const std::string& fallback_filename) {
    auto clean_one = [](std::string s) -> std::string {
        try {
            static const std::regex tg_link_re(
                R"((?:https?://)?(?:www\.)?(?:t\.me|telegram\.me|telegram\.dog)/[^\s<>()\[\]"']*)",
                std::regex::icase);
            s = std::regex_replace(s, tg_link_re, " ");
            static const std::regex empty_parens_re(R"(\(\s*\)|\[\s*\])");
            s = std::regex_replace(s, empty_parens_re, " ");
        } catch (...) {}
        for (char& c : s) {
            unsigned char uc = static_cast<unsigned char>(c);
            if (uc < 0x20 || uc == 0x7F) c = ' ';
        }
        std::string collapsed;
        collapsed.reserve(s.size());
        bool prev_space = true;
        for (char c : s) {
            if (c == ' ' || c == '\t') {
                if (!prev_space) { collapsed.push_back(' '); prev_space = true; }
            } else {
                collapsed.push_back(c);
                prev_space = false;
            }
        }
        while (!collapsed.empty() && (collapsed.front() == ' ' || collapsed.front() == '|' || collapsed.front() == '-' || collapsed.front() == ':' || collapsed.front() == ','))
            collapsed.erase(collapsed.begin());
        while (!collapsed.empty() && (collapsed.back() == ' ' || collapsed.back() == '|' || collapsed.back() == '-' || collapsed.back() == ':' || collapsed.back() == ','))
            collapsed.pop_back();
        if (collapsed.size() > 220) collapsed.resize(220);
        return collapsed;
    };
    std::string out = clean_one(caption);
    if (out.empty()) out = clean_one(fallback_filename);
    if (out.empty()) out = "Stream";
    return out;
}

std::string TeleStreamRuntime::redactUrlToken(const std::string& url) {
    const size_t pos = url.find("token=");
    if (pos == std::string::npos) return url;
    size_t end = url.find('&', pos);
    if (end == std::string::npos) end = url.size();
    return url.substr(0, pos + 6) + "<redacted>" + url.substr(end);
}

uint16_t TeleStreamRuntime::uploadAdapterProxyPort() const {
    std::lock_guard<std::mutex> lk(proxy_cb_mu_);
    return upload_adapter_port_;
}

uint16_t TeleStreamRuntime::downloadAdapterProxyPort() const {
    std::lock_guard<std::mutex> lk(proxy_cb_mu_);
    return download_adapter_port_;
}

std::string TeleStreamRuntime::uploadAdapterName() const {
    std::lock_guard<std::mutex> lk(proxy_cb_mu_);
    return upload_adapter_name_;
}

std::string TeleStreamRuntime::downloadAdapterName() const {
    std::lock_guard<std::mutex> lk(proxy_cb_mu_);
    return download_adapter_name_;
}

std::pair<int, int> TeleStreamRuntime::proxyPopupSize() const {
    const auto rs = cfg_.get_runtime();
    return { rs.proxy_popup_width, rs.proxy_popup_height };
}

void TeleStreamRuntime::setProxyPopupSize(int width, int height) {
    auto rs = cfg_.get_runtime();
    const int cw = (width > 0) ? std::clamp(width, 360, 1280) : 0;
    const int ch = (height > 0) ? std::clamp(height, 420, 980) : 0;
    if (rs.proxy_popup_width == cw && rs.proxy_popup_height == ch) return;
    rs.proxy_popup_width = cw;
    rs.proxy_popup_height = ch;
    tsb::RuntimeSettings saved;
    std::string err;
    cfg_.save_runtime(rs, saved, err);
    hub_.log_module("DEBUG", "UI", "Persisted Proxy Settings popup size: " + std::to_string(cw) + "x" + std::to_string(ch));
}

AdapterTelemetrySnapshot TeleStreamRuntime::adapterTelemetrySnapshot() const {
    AdapterTelemetrySnapshot snap;
    {
        std::lock_guard<std::mutex> lk(proxy_cb_mu_);
        snap.upload.adapter_name = upload_adapter_name_;
        snap.download.adapter_name = download_adapter_name_;
        snap.split_nic_active = (active_adapter_port_ != 0);
    }
    snap.upload.running = upload_proxy_.is_running();
    snap.upload.port = upload_proxy_.port();
    snap.upload.bytes_tx = upload_proxy_.bytes_tx();
    snap.upload.bytes_rx = upload_proxy_.bytes_rx();
    snap.upload.active_conns = upload_proxy_.active_connections();
    snap.upload.routed_conns = upload_proxy_.routed_connections();
    if (snap.upload.running) {
        const auto ic = upload_proxy_.bound_interface();
        snap.upload.bind_ip = ic.ipv4;
        snap.upload.if_index = ic.if_index;
        if (!ic.name.empty()) snap.upload.adapter_name = ic.name;
    }

    snap.download.running = download_proxy_.is_running();
    snap.download.port = download_proxy_.port();
    snap.download.bytes_tx = download_proxy_.bytes_tx();
    snap.download.bytes_rx = download_proxy_.bytes_rx();
    snap.download.active_conns = download_proxy_.active_connections();
    snap.download.routed_conns = download_proxy_.routed_connections();
    if (snap.download.running) {
        const auto ic = download_proxy_.bound_interface();
        snap.download.bind_ip = ic.ipv4;
        snap.download.if_index = ic.if_index;
        if (!ic.name.empty()) snap.download.adapter_name = ic.name;
    }
    return snap;
}

bool TeleStreamRuntime::applyNetworkRouting() {
    auto rs = cfg_.get_runtime();
    auto ifaces = tsb::scan_network_interfaces();
    {
        std::string summary;
        for (size_t i = 0; i < ifaces.size(); ++i) {
            if (i > 0) summary += "; ";
            summary += ifaces[i].name + "[idx=" + std::to_string(ifaces[i].if_index)
                + ",ip=" + (ifaces[i].ipv4.empty() ? "none" : ifaces[i].ipv4)
                + "," + (ifaces[i].is_up ? "UP" : "DOWN") + "]";
        }
        hub_.log_module("INFO", "ADAPTER",
            "Enumerated " + std::to_string(ifaces.size()) + " OS adapters (cfg up='"
            + rs.net_iface_upload + "', dl='" + rs.net_iface_download + "'): " + summary);
    }
    upload_proxy_.stop();
    download_proxy_.stop();

    bool ok = true;
    auto log_cb = [this](const std::string& lv, const std::string& msg) {
        hub_.log_module(lv, "ADAPTER", msg);
    };
    auto make_trace_cb = [this](const std::string& role) {
        return [this, role](const std::string& ev, const std::string& target, int64_t bytes,
                            const std::string& adapter, const std::string& bind_ip,
                            int64_t tx_b, int64_t rx_b, const std::string& detail) {
            if (ev == "RELAY_CLOSE" || ev == "START" || ev == "STOP") {
                hub_.log_module("INFO", "ADAPTER",
                    "[" + role + "] " + ev + " target=" + target + " adapter='" + adapter
                    + "' bind_ip=" + bind_ip + " tx=" + std::to_string(tx_b)
                    + " rx=" + std::to_string(rx_b) + " total=" + std::to_string(bytes)
                    + " detail=" + detail);
            }
        };
    };

    upload_proxy_.set_direction_tag("UPLOAD");
    upload_proxy_.set_trace_callback(make_trace_cb("UPLOAD"));
    download_proxy_.set_direction_tag("DOWNLOAD");
    download_proxy_.set_trace_callback(make_trace_cb("DOWNLOAD"));

    std::string resolved_up;
    std::string resolved_dl;
    uint16_t up_port = 0;
    uint16_t dl_port = 0;
    std::string up_name = "auto";
    std::string dl_name = "auto";

    if (!rs.net_iface_upload.empty() && rs.net_iface_upload != "auto") {
        if (const auto* up = tsb::resolve_interface_for_direction(ifaces, rs.net_iface_upload)) {
            if (upload_proxy_.start(*up, log_cb)) {
                up_port = upload_proxy_.port();
                up_name = up->name;
                resolved_up = up->name + " (if=" + std::to_string(up->if_index) + ", " + up->ipv4 + ") -> 127.0.0.1:" + std::to_string(up_port);
            } else {
                ok = false;
                hub_.log_module("WARN", "ADAPTER", "Failed to start Upload SOCKS5 relay for adapter: " + rs.net_iface_upload);
            }
        } else {
            ok = false;
            hub_.log_module("WARN", "ADAPTER", "Configured Upload adapter not found/down: " + rs.net_iface_upload);
        }
    }
    if (!rs.net_iface_download.empty() && rs.net_iface_download != "auto") {
        if (const auto* dl = tsb::resolve_interface_for_direction(ifaces, rs.net_iface_download)) {
            if (download_proxy_.start(*dl, log_cb)) {
                dl_port = download_proxy_.port();
                dl_name = dl->name;
                resolved_dl = dl->name + " (if=" + std::to_string(dl->if_index) + ", " + dl->ipv4 + ") -> 127.0.0.1:" + std::to_string(dl_port);
            } else {
                ok = false;
                hub_.log_module("WARN", "ADAPTER", "Failed to start Download SOCKS5 relay for adapter: " + rs.net_iface_download);
            }
        } else {
            ok = false;
            hub_.log_module("WARN", "ADAPTER", "Configured Download adapter not found/down: " + rs.net_iface_download);
        }
    }

    uint16_t chosen_port = 0;
    std::string chosen_name = "auto";
    if (dl_port != 0) {
        chosen_port = dl_port;
        chosen_name = dl_name;
    } else if (up_port != 0) {
        chosen_port = up_port;
        chosen_name = up_name;
    }

    ProxyApplyCallback cb_copy;
    {
        std::lock_guard<std::mutex> lk(proxy_cb_mu_);
        active_adapter_port_ = chosen_port;
        active_adapter_name_ = chosen_name;
        upload_adapter_port_ = up_port;
        upload_adapter_name_ = up_name;
        download_adapter_port_ = dl_port;
        download_adapter_name_ = dl_name;
        cb_copy = proxy_apply_cb_;
    }
    if (up_port != 0 || dl_port != 0) {
        hub_.log_module("INFO", "ADAPTER",
            "Split-NIC per-direction MTProto relays active [up=" + (resolved_up.empty() ? "auto" : resolved_up)
            + ", dl=" + (resolved_dl.empty() ? "auto" : resolved_dl) + "]");
    } else {
        hub_.log_module("INFO", "ADAPTER", "Split-NIC routing set to System Default (auto) — no local SOCKS5 relay active.");
    }
    if (cb_copy) {
        cb_copy(chosen_port != 0, chosen_port, chosen_name);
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

// ============================================================================
// Persistent Local Upload/Download Transaction Resume Ledger
// ============================================================================
void TeleStreamRuntime::setTransactionsDataDir(const std::string& working_dir) {
    if (working_dir.empty()) return;
    std::lock_guard<std::mutex> lk(tx_mu_);
    std::string clean_base = working_dir;
    while (clean_base.size() > 1 && (clean_base.back() == '/' || clean_base.back() == '\\')) {
        clean_base.pop_back();
    }
    std::string target = clean_base + "/somethinggram_transactions.json";
    if (target == tx_file_path_) return;
    tx_file_path_ = target;
    loadTransactionsFromDiskLocked();
}

void TeleStreamRuntime::loadTransactionsFromDiskLocked() {
    loaded_pending_transactions_.clear();
    std::ifstream ifs(tsb::utf8_to_fs_path(tx_file_path_));
    if (!ifs) return;
    try {
        nlohmann::json j = nlohmann::json::parse(ifs);
        if (!j.is_array()) return;
        for (const auto& el : j) {
            if (!el.is_object()) continue;
            TransactionRecord r;
            r.id = el.value("id", std::string());
            r.kind = el.value("kind", std::string());
            r.peer_id = el.value("peer_id", uint64_t(0));
            r.message_id = el.value("message_id", int64_t(0));
            r.file_path = el.value("file_path", std::string());
            r.file_name = el.value("file_name", std::string());
            r.total_bytes = el.value("total_bytes", uint64_t(0));
            r.transferred_bytes = el.value("transferred_bytes", uint64_t(0));
            r.status = el.value("status", std::string("active"));
            r.updated_at_ms = el.value("updated_at_ms", int64_t(0));
            if (!r.id.empty() && (!r.file_path.empty() || (r.peer_id != 0 && r.message_id > 0))) {
                loaded_pending_transactions_.push_back(std::move(r));
            }
        }
    } catch (...) {}
}

void TeleStreamRuntime::recordTransactionUpload(
        uint64_t key,
        uint64_t peer_id,
        int64_t msg_id,
        const std::string& file_path,
        const std::string& file_name,
        uint64_t total_bytes) {
    TransactionRecord r;
    r.id = "up_" + std::to_string(key);
    r.kind = "upload";
    r.peer_id = peer_id;
    r.message_id = msg_id;
    r.file_path = file_path;
    r.file_name = file_name;
    r.total_bytes = total_bytes;
    r.transferred_bytes = 0;
    r.status = "active";
    r.updated_at_ms = nowEpochMs();
    {
        std::lock_guard<std::mutex> lk(tx_mu_);
        active_transactions_[r.id] = std::move(r);
    }
    tx_dirty_.store(true, std::memory_order_release);
}

void TeleStreamRuntime::updateTransactionProgress(uint64_t key, uint64_t transferred_bytes, uint64_t total_bytes) {
    const std::string id = "up_" + std::to_string(key);
    const int64_t now = nowEpochMs();
    bool mark_dirty = false;
    {
        std::lock_guard<std::mutex> lk(tx_mu_);
        auto it = active_transactions_.find(id);
        if (it != active_transactions_.end()) {
            it->second.transferred_bytes = transferred_bytes;
            if (total_bytes > 0) it->second.total_bytes = total_bytes;
            if (now - it->second.updated_at_ms >= 2000) {
                it->second.updated_at_ms = now;
                mark_dirty = true;
            }
        }
    }
    if (mark_dirty) {
        tx_dirty_.store(true, std::memory_order_release);
    }
}

void TeleStreamRuntime::removeTransaction(uint64_t key) {
    const std::string id = "up_" + std::to_string(key);
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(tx_mu_);
        changed = (active_transactions_.erase(id) > 0);
    }
    if (changed) {
        tx_dirty_.store(true, std::memory_order_release);
    }
}

void TeleStreamRuntime::recordTransactionDownload(
        uint64_t peer_id,
        int64_t msg_id,
        const std::string& file_path,
        const std::string& file_name,
        uint64_t total_bytes) {
    TransactionRecord r;
    r.id = "dl_" + std::to_string(peer_id) + "_" + std::to_string(msg_id);
    r.kind = "download";
    r.peer_id = peer_id;
    r.message_id = msg_id;
    r.file_path = file_path;
    r.file_name = file_name;
    r.total_bytes = total_bytes;
    r.transferred_bytes = 0;
    r.status = "active";
    r.updated_at_ms = nowEpochMs();
    {
        std::lock_guard<std::mutex> lk(tx_mu_);
        active_transactions_[r.id] = std::move(r);
    }
    tx_dirty_.store(true, std::memory_order_release);
}

void TeleStreamRuntime::removeTransactionDownload(uint64_t peer_id, int64_t msg_id) {
    const std::string id = "dl_" + std::to_string(peer_id) + "_" + std::to_string(msg_id);
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(tx_mu_);
        changed = (active_transactions_.erase(id) > 0);
    }
    if (changed) {
        tx_dirty_.store(true, std::memory_order_release);
    }
}

std::vector<TransactionRecord> TeleStreamRuntime::loadPendingTransactions() const {
    std::lock_guard<std::mutex> lk(tx_mu_);
    return loaded_pending_transactions_;
}

void TeleStreamRuntime::flushTransactionsNow() {
    namespace fs = std::filesystem;
    std::string target_path;
    nlohmann::json arr = nlohmann::json::array();
    {
        std::lock_guard<std::mutex> lk(tx_mu_);
        target_path = tx_file_path_;
        for (const auto& [k, r] : active_transactions_) {
            arr.push_back({
                {"id", r.id},
                {"kind", r.kind},
                {"peer_id", r.peer_id},
                {"message_id", r.message_id},
                {"file_path", r.file_path},
                {"file_name", r.file_name},
                {"total_bytes", r.total_bytes},
                {"transferred_bytes", r.transferred_bytes},
                {"status", r.status},
                {"updated_at_ms", r.updated_at_ms}
            });
        }
    }
    if (target_path.empty()) return;
    std::error_code ec;
    fs::path p = tsb::utf8_to_fs_path(target_path);
    fs::path tmp = tsb::utf8_to_fs_path(target_path + ".tmp");
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) return;
        ofs << arr.dump(2) << "\n";
        ofs.flush();
        if (!ofs.good()) return;
    }
    fs::rename(tmp, p, ec);
    if (ec) {
        std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
        if (ofs) {
            ofs << arr.dump(2) << "\n";
            ofs.flush();
        }
        fs::remove(tmp, ec);
    }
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
    hub_.log_module("INFO", "UPLOAD", "Enqueued Batch-of-8 upload #" + std::to_string(item.id) + ": " + item.file_name + " (" + tsb::ConsoleHub::format_bytes(sz) + ")");
    hub_.io_trace("enqueue", "upload_queue", item.file_name, static_cast<int64_t>(sz), {{"id", item.id}});
    return item.id;
}

void TeleStreamRuntime::onNativeUploadStarted(
        uint64_t key,
        const std::string& file_name,
        uint64_t total_bytes,
        std::function<void()> cancel_cb) {
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const size_t max_slots = static_cast<size_t>(std::max(1, maxConcurrentUploads()));
    uint64_t id = 0;
    std::string assigned_status = "queued";
    {
        std::lock_guard<std::mutex> lk(queue_mu_);
        size_t active_now = 0;
        for (const auto& u : upload_queue_) {
            if (u.status == "active") ++active_now;
        }
        assigned_status = (active_now < max_slots) ? "active" : "queued";

        auto it = native_upload_key_to_id_.find(key);
        if (it != native_upload_key_to_id_.end()) {
            id = it->second;
            for (auto& u : upload_queue_) {
                if (u.id == id) {
                    u.status = assigned_status;
                    u.error_reason.clear();
                    if (total_bytes > 0) u.size_bytes = total_bytes;
                    if (!file_name.empty()) u.file_name = file_name;
                    break;
                }
            }
        } else {
            UploadQueueItem item;
            item.id = next_upload_id_++;
            item.native_key = key;
            item.file_name = file_name.empty() ? ("upload_" + std::to_string(key)) : file_name;
            item.size_bytes = total_bytes;
            item.uploaded_bytes = 0;
            item.status = assigned_status;
            item.speed_mbps = 0.0;
            id = item.id;
            native_upload_key_to_id_[key] = id;
            native_upload_speed_track_[id] = {0, now_ms};
            upload_queue_.push_back(std::move(item));
            if (upload_queue_.size() > 250) {
                upload_queue_.erase(upload_queue_.begin());
            }
        }
        if (cancel_cb) {
            native_upload_cancel_cb_[id] = std::move(cancel_cb);
        }
    }
    upload_revision_.fetch_add(1, std::memory_order_relaxed);
    hub_.log_module("INFO", "UPLOAD", "Registered native MTProto upload #" + std::to_string(id) + " [" + assigned_status + "]: " + file_name + " (" + tsb::ConsoleHub::format_bytes(total_bytes) + ")");
    hub_.trace("upload", "started", {{"id", id}, {"key", key}, {"status", assigned_status}, {"file", file_name}, {"size_bytes", total_bytes}});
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
                if (dt_ms >= 350) {
                    uint64_t dbytes = (uploaded_bytes >= tr.first) ? (uploaded_bytes - tr.first) : 0;
                    speed_mbps = (static_cast<double>(dbytes) / (1024.0 * 1024.0)) / (static_cast<double>(dt_ms) / 1000.0);
                    u.speed_mbps = (u.speed_mbps > 0.01) ? (u.speed_mbps * 0.65 + speed_mbps * 0.35) : speed_mbps;
                    tr = {uploaded_bytes, now_ms};
                    should_trace = (dt_ms >= 1000);
                }
                break;
            }
        }
    }
    updateTransactionProgress(key, uploaded_bytes, total_bytes);
    upload_revision_.fetch_add(1, std::memory_order_relaxed);
    if (should_trace) {
        hub_.io_trace("write", "mtproto_upload", "upload#" + std::to_string(id), static_cast<int64_t>(uploaded_bytes),
            {{"id", id}, {"total_bytes", total_bytes}, {"speed_mbps", std::round(speed_mbps * 100.0) / 100.0}});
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
                u.error_reason.clear();
                fname = u.file_name;
                sz = u.size_bytes;
                break;
            }
        }
        native_upload_key_to_id_.erase(it);
        native_upload_speed_track_.erase(id);
        native_upload_cancel_cb_.erase(id);
    }
    removeTransaction(key);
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
                u.error_reason = reason;
                fname = u.file_name;
                break;
            }
        }
        native_upload_key_to_id_.erase(it);
        native_upload_speed_track_.erase(id);
        native_upload_cancel_cb_.erase(id);
    }
    removeTransaction(key);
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
            if (u.size_bytes > u.uploaded_bytes) {
                s.total_remaining_bytes += (u.size_bytes - u.uploaded_bytes);
            }
        } else if (u.status == "queued") {
            ++s.queued_count;
            s.total_remaining_bytes += u.size_bytes;
        } else if (u.status == "completed") {
            ++s.completed_count;
        } else if (u.status == "failed") {
            ++s.failed_count;
        }
    }
    return s;
}

bool TeleStreamRuntime::cancelUploadItem(uint64_t id) {
    std::function<void()> cb;
    uint64_t native_key = 0;
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(queue_mu_);
        auto cbit = native_upload_cancel_cb_.find(id);
        if (cbit != native_upload_cancel_cb_.end()) {
            cb = std::move(cbit->second);
            native_upload_cancel_cb_.erase(cbit);
        }
        for (auto& u : upload_queue_) {
            if (u.id == id) {
                found = true;
                native_key = u.native_key;
                if (!cb && (u.status == "active" || u.status == "queued")) {
                    u.status = "failed";
                    u.speed_mbps = 0.0;
                    u.error_reason = "cancelled by user";
                }
                break;
            }
        }
    }
    if (native_key != 0) {
        removeTransaction(native_key);
    }
    if (cb) {
        cb();
    }
    if (found) {
        upload_revision_.fetch_add(1, std::memory_order_relaxed);
        hub_.log_module("INFO", "UPLOAD", "User cancelled upload #" + std::to_string(id));
    }
    return found;
}

bool TeleStreamRuntime::dismissUploadItem(uint64_t id) {
    bool removed = false;
    {
        std::lock_guard<std::mutex> lk(queue_mu_);
        auto it = std::remove_if(upload_queue_.begin(), upload_queue_.end(),
            [id](const UploadQueueItem& u) { return u.id == id; });
        if (it != upload_queue_.end()) {
            upload_queue_.erase(it, upload_queue_.end());
            native_upload_cancel_cb_.erase(id);
            native_upload_speed_track_.erase(id);
            removed = true;
        }
    }
    if (removed) {
        upload_revision_.fetch_add(1, std::memory_order_relaxed);
        hub_.log_module("INFO", "UPLOAD", "Dismissed upload item #" + std::to_string(id));
    }
    return removed;
}

bool TeleStreamRuntime::retryUploadItem(uint64_t id) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(queue_mu_);
        for (auto& u : upload_queue_) {
            if (u.id == id && u.status == "failed") {
                u.status = "queued";
                u.error_reason.clear();
                ok = true;
                break;
            }
        }
    }
    if (ok) {
        upload_revision_.fetch_add(1, std::memory_order_relaxed);
        hub_.log_module("INFO", "UPLOAD", "Re-queued failed upload #" + std::to_string(id));
    }
    return ok;
}

size_t TeleStreamRuntime::clearCompletedUploads() {
    size_t removed = 0;
    {
        std::lock_guard<std::mutex> lk(queue_mu_);
        const size_t before = upload_queue_.size();
        upload_queue_.erase(
            std::remove_if(upload_queue_.begin(), upload_queue_.end(),
                [](const UploadQueueItem& u) { return u.status == "completed" || u.status == "failed"; }),
            upload_queue_.end());
        removed = before - upload_queue_.size();
    }
    if (removed > 0) {
        upload_revision_.fetch_add(1, std::memory_order_relaxed);
        hub_.log_module("INFO", "UPLOAD", "Cleared " + std::to_string(removed) + " completed/failed upload item(s).");
    }
    return removed;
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
        // Strip legacy fabricated #MSG_<id> tags
        if (isLegacyMsgIdTag(e.tag)) {
            e.tag.clear();
        }
        if (el.contains("chat_id") && el["chat_id"].is_string()) e.chat_id = el["chat_id"].get<std::string>();
        else if (el.contains("chat_id") && el["chat_id"].is_number_integer()) e.chat_id = std::to_string(el["chat_id"].get<int64_t>());
        if (el.contains("chat_title") && el["chat_title"].is_string()) e.chat_title = el["chat_title"].get<std::string>();
        if (el.contains("text") && el["text"].is_string()) e.text = el["text"].get<std::string>();
        if (el.contains("message_id") && el["message_id"].is_number_integer()) e.message_id = el["message_id"].get<int64_t>();
        if (e.text.empty() && !e.title.empty()) {
            e.text = e.title;
        }
        if (e.title.empty() && !e.text.empty()) {
            auto nl = e.text.find('\n');
            e.title = (nl == std::string::npos) ? e.text.substr(0, 64) : e.text.substr(0, std::min<size_t>(nl, 64));
        }
        if (!e.title.empty() || !e.tag.empty() || !e.text.empty()) {
            out.push_back(std::move(e));
        }
    }
    return out;
}

bool TeleStreamRuntime::addSpecialMessage(
        const std::string& title,
        const std::string& tag,
        const std::string& chat_id,
        int64_t message_id,
        const std::string& chat_title,
        const std::string& full_text) {
    auto rs = cfg_.get_runtime();
    if (!rs.special_messages.is_array()) rs.special_messages = nlohmann::json::array();
    std::string clean_tag = isLegacyMsgIdTag(tag) ? std::string() : tag;
    std::string effective_text = full_text.empty() ? title : full_text;
    // Deduplicate by (chat_id, message_id) if message_id > 0
    bool updated = false;
    if (message_id > 0 && !chat_id.empty()) {
        for (auto& el : rs.special_messages) {
            if (!el.is_object()) continue;
            if (el.value("chat_id", std::string()) == chat_id && el.value("message_id", int64_t(0)) == message_id) {
                el["title"] = title;
                el["tag"] = clean_tag;
                el["chat_title"] = chat_title;
                el["text"] = effective_text;
                updated = true;
                break;
            }
        }
    }
    if (!updated) {
        rs.special_messages.push_back({
            {"title", title},
            {"tag", clean_tag},
            {"chat_id", chat_id},
            {"chat_title", chat_title},
            {"text", effective_text},
            {"message_id", message_id}
        });
    }
    tsb::RuntimeSettings saved{};
    std::string err;
    bool ok = cfg_.save_runtime(rs, saved, err);
    special_revision_.fetch_add(1, std::memory_order_relaxed);
    hub_.log_module("INFO", "UI", "Special Message pinned: '" + title + "' chat=" + chat_id + " msg=" + std::to_string(message_id) + " ok=" + (ok ? "true" : "false"));
    hub_.trace("ui", "special_message_added", {{"title", title}, {"chat_id", chat_id}, {"message_id", message_id}, {"ok", ok}});
    return ok;
}

bool TeleStreamRuntime::updateSpecialMessageText(size_t index, const std::string& full_text, const std::string& chat_title) {
    if (full_text.empty()) return false;
    auto rs = cfg_.get_runtime();
    if (!rs.special_messages.is_array() || index >= rs.special_messages.size()) return false;
    auto& entry = rs.special_messages[index];
    if (!entry.is_object()) return false;
    const std::string prev = entry.value("text", std::string(""));
    if (prev == full_text && (chat_title.empty() || !entry.value("chat_title", std::string("")).empty())) {
        return false;
    }
    entry["text"] = full_text;
    if (!chat_title.empty() && entry.value("chat_title", std::string("")).empty()) {
        entry["chat_title"] = chat_title;
    }
    tsb::RuntimeSettings saved{};
    std::string err;
    if (!cfg_.save_runtime(rs, saved, err)) return false;
    special_revision_.fetch_add(1, std::memory_order_relaxed);
    hub_.log_module("INFO", "SPECIAL", "Hydrated Special Message #" + std::to_string(index + 1) + " (" + std::to_string(full_text.size()) + " bytes)");
    return true;
}

bool TeleStreamRuntime::removeSpecialMessage(size_t index) {
    auto rs = cfg_.get_runtime();
    if (!rs.special_messages.is_array() || index >= rs.special_messages.size()) return false;
    rs.special_messages.erase(rs.special_messages.begin() + static_cast<std::ptrdiff_t>(index));
    tsb::RuntimeSettings saved{};
    std::string err;
    bool ok = cfg_.save_runtime(rs, saved, err);
    special_revision_.fetch_add(1, std::memory_order_relaxed);
    hub_.log_module("INFO", "UI", "Special Message removed at index=" + std::to_string(index));
    hub_.trace("ui", "special_message_removed", {{"index", index}, {"ok", ok}});
    return ok;
}

int TeleStreamRuntime::specialPaneHeight() const {
    return cfg_.get_runtime().special_pane_height;
}

void TeleStreamRuntime::setSpecialPaneHeight(int height) {
    auto rs = cfg_.get_runtime();
    rs.special_pane_height = (height > 0) ? std::clamp(height, 84, 1200) : 0;
    tsb::RuntimeSettings saved{};
    std::string err;
    cfg_.save_runtime(rs, saved, err);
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
    std::vector<std::function<void()>> cancels;
    std::vector<uint64_t> keys;
    {
        std::lock_guard<std::mutex> lk(queue_mu_);
        for (auto& [id, cb] : native_upload_cancel_cb_) {
            if (cb) cancels.push_back(std::move(cb));
        }
        for (const auto& [k, id] : native_upload_key_to_id_) {
            keys.push_back(k);
        }
        native_upload_cancel_cb_.clear();
        native_upload_key_to_id_.clear();
        native_upload_speed_track_.clear();
        upload_queue_.clear();
    }
    for (uint64_t k : keys) {
        removeTransaction(k);
    }
    for (auto& cb : cancels) {
        cb();
    }
    upload_revision_.fetch_add(1, std::memory_order_relaxed);
    hub_.log_module("INFO", "UPLOAD", "Cleared Batch-of-8 upload queue (cancelled " + std::to_string(cancels.size()) + " active/queued native upload entities).");
}

size_t TeleStreamRuntime::retryFailedUploads() {
    std::lock_guard<std::mutex> lk(queue_mu_);
    size_t count = 0;
    for (auto& it : upload_queue_) {
        if (it.status == "failed") {
            it.status = "queued";
            it.error_reason.clear();
            ++count;
        }
    }
    if (count > 0) {
        upload_revision_.fetch_add(1, std::memory_order_relaxed);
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
    int max_age_sec = std::clamp(rs.stream_max_cache_seconds, 60, 86400);
    std::error_code ec;
    // v5.6.1 (#101): Evict idle in-memory stream_targets_ past TTL so map stays bounded
    {
        const int64_t now_ms = nowEpochMs();
        const int64_t ttl_ms = static_cast<int64_t>(std::max(3600, max_age_sec)) * 1000LL;
        std::lock_guard<std::mutex> lk(stream_mu_);
        for (auto it = stream_targets_.begin(); it != stream_targets_.end(); ) {
            if (it->second.last_access_ms > 0 && (now_ms - it->second.last_access_ms) > ttl_ms) {
                it = stream_targets_.erase(it);
                ++removed;
            } else {
                ++it;
            }
        }
    }
    fs::path dir = fs::path("tsb_stream_cache");
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
        return removed;
    }
    auto now_ft = fs::file_time_type::clock::now();
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        // Keep generated M3U8 playlists alive for at least 1 hour
        const bool is_m3u = (toLowerAscii(entry.path().extension().string()) == ".m3u8");
        const int eff_age = is_m3u ? std::max(3600, max_age_sec) : max_age_sec;
        auto age = std::chrono::duration_cast<std::chrono::seconds>(now_ft - entry.last_write_time(ec)).count();
        if (age > eff_age) {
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
            // v5.7.11 (#171): Never run netsh MTU reset mid-session while active download sockets are streaming
            // (netsh resets Windows TCP/IP subinterface state and drops DC5 500ms later).
            const bool has_active_dl = (download_proxy_.active_connections() > 0);
            if (!has_active_dl) {
                auto r = tsb::check_and_apply_adapter_mtu(rs.net_iface_download, rs.mtu_target_value);
                if (r.changed) {
                    hub_.log_module(r.ok ? "INFO" : "WARN", "MTU_GUARD", r.detail);
                    warned_admin = false;
                    // Immediately refresh Split-NIC proxy adapter IP/if_index after any MTU update
                    auto fresh = tsb::scan_network_interfaces();
                    for (const auto& cand : fresh) {
                        if (cand.name == rs.net_iface_download && cand.is_up && !cand.ipv4.empty()) {
                            download_proxy_.update_interface(cand);
                            break;
                        }
                    }
                } else if (r.needs_admin && !warned_admin) {
                    hub_.log_module("WARN", "MTU_GUARD", r.detail + " (further identical warnings suppressed)");
                    warned_admin = true;
                }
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
        if (tx_dirty_.exchange(false, std::memory_order_acq_rel)) {
            flushTransactionsNow();
        }
        if (++tick % 2 == 0) {
            evictExpiredStreamCaches();
        }
        if (tick % 12 == 0) {
            auto us = uploadSummary();
            hub_.log_system_telemetry(us.active_count, us.queued_count, us.completed_count, us.failed_count, streamTargetCount(), loopbackPort());
        }
        for (int i = 0; i < 5 && !stop_workers_.load(std::memory_order_relaxed); ++i) {
            if (tx_dirty_.load(std::memory_order_acquire)) break;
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
    ::inet_pton(AF_INET, std::string(Security::kLoopbackBindAddress).c_str(), &addr.sin_addr);

    if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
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

static std::string guessMimeType(const std::string& path) {
    std::string low = toLowerAscii(std::filesystem::path(tsb::utf8_to_fs_path(path)).extension().string());
    if (low == ".mp4" || low == ".m4v") return "video/mp4";
    if (low == ".mkv") return "video/x-matroska";
    if (low == ".webm") return "video/webm";
    if (low == ".mov") return "video/quicktime";
    if (low == ".avi") return "video/x-msvideo";
    if (low == ".m3u8") return "application/vnd.apple.mpegurl; charset=utf-8";
    if (low == ".mp3") return "audio/mpeg";
    if (low == ".flac") return "audio/flac";
    if (low == ".ogg" || low == ".opus") return "audio/ogg";
    if (low == ".wav") return "audio/wav";
    if (low == ".pdf") return "application/pdf";
    if (low == ".png") return "image/png";
    if (low == ".jpg" || low == ".jpeg") return "image/jpeg";
    return "application/octet-stream";
}

std::string TeleStreamRuntime::registerStreamFile(const std::string& abs_path, const std::string& display_name) {
    if (!isLoopbackServerRunning()) {
        startLoopbackServer();
    }
    std::error_code ec;
    uint64_t sz = std::filesystem::exists(tsb::utf8_to_fs_path(abs_path), ec)
        ? std::filesystem::file_size(tsb::utf8_to_fs_path(abs_path), ec)
        : 0;
    std::string mime = guessMimeType(abs_path.empty() ? display_name : abs_path);
    const std::string dedup_key = "local:" + abs_path;
    const int64_t now_ms = nowEpochMs();
    uint64_t id = 0;
    bool reused = false;
    {
        std::lock_guard<std::mutex> lk(stream_mu_);
        for (auto& [eid, tgt] : stream_targets_) {
            if (!tgt.dedup_key.empty() && tgt.dedup_key == dedup_key) {
                id = eid;
                tgt.total_size = sz;
                tgt.last_access_ms = now_ms;
                reused = true;
                break;
            }
        }
        if (!reused) {
            id = next_stream_id_++;
            stream_targets_[id] = StreamTarget{id, abs_path, display_name, sz, mime, nullptr, dedup_key, now_ms};
        }
    }
    int port = loopbackPort();
    std::string tok = sessionToken();
    if (!reused) {
        hub_.log_module("INFO", "STREAM", "Registered local loopback stream #" + std::to_string(id) + ": " + display_name);
        hub_.io_trace("register", "loopback_stream", display_name, static_cast<int64_t>(sz), {{"id", id}, {"port", port}, {"mode", "local"}});
    }
    return sanitizePlaylistStreamUrl("http://127.0.0.1:" + std::to_string(port) + "/stream/" + std::to_string(id) + "/" + urlEncodePathSegment(display_name) + "?token=" + tok);
}

std::string TeleStreamRuntime::registerCloudStreamTarget(
        const std::string& display_name,
        uint64_t total_size,
        const std::string& mime_type,
        std::function<std::string(uint64_t offset, size_t length)> fetcher) {
    if (!isLoopbackServerRunning()) {
        startLoopbackServer();
    }
    std::string mime = mime_type.empty() ? guessMimeType(display_name) : mime_type;
    const std::string dedup_key = "cloud:" + display_name + ":" + std::to_string(total_size);
    const int64_t now_ms = nowEpochMs();
    uint64_t id = 0;
    bool reused = false;
    {
        std::lock_guard<std::mutex> lk(stream_mu_);
        for (auto& [eid, tgt] : stream_targets_) {
            if (!tgt.dedup_key.empty() && tgt.dedup_key == dedup_key) {
                id = eid;
                tgt.chunk_fetcher = std::move(fetcher);
                tgt.last_access_ms = now_ms;
                reused = true;
                break;
            }
        }
        if (!reused) {
            id = next_stream_id_++;
            stream_targets_[id] = StreamTarget{id, "", display_name, total_size, mime, std::move(fetcher), dedup_key, now_ms};
        }
    }
    int port = loopbackPort();
    std::string tok = sessionToken();
    if (!reused) {
        hub_.log_module("INFO", "STREAM", "Registered on-demand cloud stream #" + std::to_string(id) + ": " + display_name + " (" + tsb::ConsoleHub::format_bytes(total_size) + ")");
        hub_.io_trace("register", "cloud_stream", display_name, static_cast<int64_t>(total_size), {{"id", id}, {"port", port}, {"mode", "cloud"}});
    }
    return sanitizePlaylistStreamUrl("http://127.0.0.1:" + std::to_string(port) + "/stream/" + std::to_string(id) + "/" + urlEncodePathSegment(display_name) + "?token=" + tok);
}

PlaylistResult TeleStreamRuntime::createLivestreamPlaylistFromUrls(
        const std::vector<std::pair<std::string, std::string>>& url_and_names) {
    namespace fs = std::filesystem;
    PlaylistResult res{};
    if (url_and_names.empty()) return res;
    if (!isLoopbackServerRunning()) {
        startLoopbackServer();
    }
    std::error_code ec;
    fs::create_directories("tsb_stream_cache", ec);
    const auto ts = nowEpochMs();
    const std::string pl_filename = "playlist_" + std::to_string(ts) + ".m3u8";
    fs::path pl_path = fs::absolute(fs::path("tsb_stream_cache") / pl_filename, ec);
    std::ofstream ofs(pl_path, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!ofs) return res;
    ofs << "#EXTM3U\n";
    for (const auto& [url, raw_name] : url_and_names) {
        if (url.empty()) continue;
        const std::string safe_url = sanitizePlaylistStreamUrl(url);
        const std::string safe_name = sanitizePlaylistDisplayName(raw_name);
        ofs << "#EXTINF:-1," << safe_name << "\n" << safe_url << "\n";
        ++res.item_count;
    }
    ofs.flush();
    ofs.close();
    if (res.item_count == 0) return res;

    res.local_path = tsb::fs_path_to_utf8(pl_path);
    res.playlist_url = sanitizePlaylistStreamUrl("http://127.0.0.1:" + std::to_string(loopbackPort())
        + "/playlist/" + pl_filename + "?token=" + sessionToken());
    hub_.log_module("INFO", "PLAYLIST", "Created Livestream M3U8 playlist (" + std::to_string(res.item_count) + " items): " + redactUrlToken(res.playlist_url));
    return res;
}

std::string TeleStreamRuntime::createLivestreamPlaylist(
        const std::vector<std::pair<std::string, std::string>>& items) {
    std::vector<std::pair<std::string, std::string>> url_and_names;
    url_and_names.reserve(items.size());
    for (const auto& [path, name] : items) {
        const auto url = registerStreamFile(path, name);
        url_and_names.emplace_back(url, name);
    }
    return createLivestreamPlaylistFromUrls(url_and_names).playlist_url;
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
    // v5.7.12: 8 MiB per-session window x 8 sessions = 64 MiB pipeline for full upload saturation
    return fair_share_32mb_.load(std::memory_order_relaxed) ? (8 * 1024 * 1024) : (2 * 1024 * 1024);
}

void TeleStreamRuntime::handleHttpClient(uintptr_t client_sock) {
#ifdef _WIN32
    SOCKET cs = static_cast<SOCKET>(client_sock);
    DWORD recv_to = 5000;
    DWORD send_to = 30000;
    ::setsockopt(cs, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&recv_to), sizeof(recv_to));
    ::setsockopt(cs, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&send_to), sizeof(send_to));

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

    auto sendJson = [&](int status, const char* status_text, const nlohmann::json& body, bool trace_req = true) {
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
        if (trace_req) {
            hub_.io_trace("send", "http_loopback", target, static_cast<int64_t>(out.size()), {{"status", status}});
        }
    };

    auto extractQueryToken = [&](const std::string& query_part) -> std::string {
        auto tpos = query_part.find("token=");
        if (tpos == std::string::npos) return {};
        auto tend = query_part.find('&', tpos + 6);
        return query_part.substr(tpos + 6, tend == std::string::npos ? std::string::npos : tend - (tpos + 6));
    };

    if (!host_hdr.empty() && !Security::isAllowedLoopbackHost(host_hdr)) {
        sendJson(403, "Forbidden", {{"error", "DNS rebinding blocked: non-loopback Host header"}});
        ::closesocket(cs);
        return;
    }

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
            {"pseudo_session_mode", lbbdsaPseudoSessionMode()},
            {"full_audit_mode", lbbdsaFullAuditMode()},
            {"max_concurrent_uploads", maxConcurrentUploads()},
            {"fair_share_32mb_enabled", isFairShare32MiBEnabled()},
            {"upload_queue_count", snapshotUploadQueue().size()},
            {"stream_target_count", streamTargetCount()},
            {"upload_proxy_running", isUploadProxyRunning()},
            {"download_proxy_running", isDownloadProxyRunning()},
            {"mtu_auto_fix_enabled", rs.mtu_auto_fix_enabled},
            {"mtu_target_value", rs.mtu_target_value},
            {"stream_max_cache_seconds", rs.stream_max_cache_seconds},
            {"log_level", hub_.get_log_level()},
            {"upload_nic", uploadAdapterName()},
            {"upload_port", uploadProxyPort()},
            {"upload_tx_bytes", upload_proxy_.bytes_tx()},
            {"upload_rx_bytes", upload_proxy_.bytes_rx()},
            {"upload_active_conns", upload_proxy_.active_connections()},
            {"upload_routed_conns", upload_proxy_.routed_connections()},
            {"download_nic", downloadAdapterName()},
            {"download_port", downloadProxyPort()},
            {"download_tx_bytes", download_proxy_.bytes_tx()},
            {"download_rx_bytes", download_proxy_.bytes_rx()},
            {"download_active_conns", download_proxy_.active_connections()},
            {"download_routed_conns", download_proxy_.routed_connections()},
            {"logging_health", hub_.logging_health_json()}
        });
    } else if (target == "/api/feature-parity") {
        sendJson(200, "OK", {
            {"ok", true},
            {"service", "Somethinggram"},
            {"version", std::string(kVersionString)},
            {"upstream_tag", std::string(kUpstreamTag)},
            {"legacy_tsb_config_keys_transplanted", 40},
            {"native_qt_ui_sections", 7},
            {"zero_webview2_zero_html", true},
            {"centralized_logs_dir", true},
            {"async_nonblocking_logger", true},
            {"on_demand_cloud_streaming", true},
            {"inline_search_filters", true},
            {"round_robin_batch8_upload", true},
            {"device_model", "Somethinggram Core Control"}
        });
    } else if (target.rfind("/playlist/", 0) == 0) {
        auto qpos = target.find('?');
        std::string path_part = (qpos == std::string::npos) ? target : target.substr(0, qpos);
        std::string query_part = (qpos == std::string::npos) ? "" : target.substr(qpos + 1);
        std::string provided_tok = extractQueryToken(query_part);

        if (provided_tok.empty() || !constantTimeEquals(provided_tok, sessionToken())) {
            sendJson(401, "Unauthorized", {{"error", "Missing or invalid Zero-Trust CSPRNG session token"}});
            ::closesocket(cs);
            return;
        }

        std::string fname = path_part.substr(10); // after "/playlist/"
        if (fname.empty() || fname.find("..") != std::string::npos || fname.find('/') != std::string::npos || fname.find('\\') != std::string::npos) {
            sendJson(400, "Bad Request", {{"error", "Invalid playlist filename"}});
            ::closesocket(cs);
            return;
        }
        std::filesystem::path pl_path = std::filesystem::path("tsb_stream_cache") / fname;
        std::ifstream ifs(pl_path, std::ios::binary);
        if (!ifs) {
            sendJson(404, "Not Found", {{"error", "Playlist not found"}});
            ::closesocket(cs);
            return;
        }
        std::string body((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        std::ostringstream hdr;
        hdr << "HTTP/1.1 200 OK\r\n"
            << "Content-Type: application/vnd.apple.mpegurl; charset=utf-8\r\n"
            << "Content-Disposition: inline; filename=\"" << fname << "\"\r\n"
            << "Content-Length: " << body.size() << "\r\n"
            << "Cache-Control: no-store\r\n"
            << "Connection: close\r\n\r\n";
        std::string hstr = hdr.str();
        ::send(cs, hstr.data(), static_cast<int>(hstr.size()), 0);
        if (method != "HEAD" && !body.empty()) {
            ::send(cs, body.data(), static_cast<int>(body.size()), 0);
        }
    } else if (target.rfind("/stream/", 0) == 0) {
        auto qpos = target.find('?');
        std::string path_part = (qpos == std::string::npos) ? target : target.substr(0, qpos);
        std::string query_part = (qpos == std::string::npos) ? "" : target.substr(qpos + 1);
        std::string provided_tok = extractQueryToken(query_part);

        if (provided_tok.empty() || !constantTimeEquals(provided_tok, sessionToken())) {
            sendJson(401, "Unauthorized", {{"error", "Missing or invalid Zero-Trust CSPRNG session token"}});
            ::closesocket(cs);
            return;
        }

        // Parse /stream/<id> or /stream/<id>/<url_encoded_name>
        std::string id_str = path_part.substr(8);
        auto slash = id_str.find('/');
        if (slash != std::string::npos) {
            id_str = id_str.substr(0, slash);
        }

        uint64_t sid = 0;
        try {
            sid = std::stoull(id_str);
        } catch (...) {
            sendJson(400, "Bad Request", {{"error", "Invalid stream ID"}});
            ::closesocket(cs);
            return;
        }

        StreamTarget st{};
        {
            std::lock_guard<std::mutex> lk(stream_mu_);
            auto it = stream_targets_.find(sid);
            if (it == stream_targets_.end()) {
                sendJson(404, "Not Found", {{"error", "Unknown stream target"}});
                ::closesocket(cs);
                return;
            }
            it->second.last_access_ms = nowEpochMs();
            st = it->second;
        }

        const bool is_cloud = static_cast<bool>(st.chunk_fetcher);
        std::ifstream ifs;
        uint64_t total_size = st.total_size;
        if (!is_cloud) {
            ifs.open(tsb::utf8_to_fs_path(st.file_path), std::ios::binary | std::ios::ate);
            if (!ifs) {
                sendJson(404, "Not Found", {{"error", "Stream file unavailable on disk"}});
                ::closesocket(cs);
                return;
            }
            total_size = static_cast<uint64_t>(ifs.tellg());
        }

        uint64_t start = 0;
        uint64_t end = (total_size > 0) ? (total_size - 1) : 0;
        bool is_range = false;

        if (range_hdr.rfind("bytes=", 0) == 0 && total_size > 0) {
            is_range = true;
            std::string spec = range_hdr.substr(6);
            auto dash = spec.find('-');
            if (dash != std::string::npos) {
                std::string s1 = spec.substr(0, dash);
                std::string s2 = spec.substr(dash + 1);
                try {
                    if (!s1.empty()) start = std::stoull(s1);
                    if (!s2.empty()) end = std::min<uint64_t>(std::stoull(s2), total_size - 1);
                } catch (...) {}
                if (start > end || start >= total_size) {
                    std::ostringstream oss;
                    oss << "HTTP/1.1 416 Range Not Satisfiable\r\n"
                        << "Content-Range: bytes */" << total_size << "\r\n"
                        << "Connection: close\r\n\r\n";
                    std::string out = oss.str();
                    ::send(cs, out.data(), static_cast<int>(out.size()), 0);
                    ::closesocket(cs);
                    return;
                }
            }
        }

        uint64_t content_len = (total_size == 0) ? 0 : (end - start + 1);
        std::string mime = st.mime_type.empty() ? guessMimeType(st.file_path.empty() ? st.display_name : st.file_path) : st.mime_type;
        std::ostringstream hdr;
        hdr << (is_range ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n")
            << "Content-Type: " << mime << "\r\n"
            << "Accept-Ranges: bytes\r\n"
            << "Content-Length: " << content_len << "\r\n";
        if (is_range) {
            hdr << "Content-Range: bytes " << start << "-" << end << "/" << total_size << "\r\n";
        }
        hdr << "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
        std::string hdr_str = hdr.str();
        ::send(cs, hdr_str.data(), static_cast<int>(hdr_str.size()), 0);

        if (method != "HEAD" && content_len > 0) {
            {
                int nodelay = 1;
                ::setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
                int sndbuf = 1024 * 1024;
                ::setsockopt(cs, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&sndbuf), sizeof(sndbuf));
            }
            hub_.inc_streams();
            const auto rs_stream = cfg_.get_runtime();
            const uint64_t req_chunk_bytes = static_cast<uint64_t>(std::clamp(rs_stream.stream_chunk_size_kb, 128, 1024)) * 1024ULL;
            const auto t_stream_start = std::chrono::steady_clock::now();
            uint64_t total_streamed_bytes = 0;
            if (is_cloud) {
                auto isClientAlive = [cs]() -> bool {
                    fd_set rfds;
                    FD_ZERO(&rfds);
                    FD_SET(cs, &rfds);
                    timeval tv{0, 0};
                    int sel = ::select(0, &rfds, nullptr, nullptr, &tv);
                    if (sel > 0 && FD_ISSET(cs, &rfds)) {
                        char peekBuf[1];
                        int pn = ::recv(cs, peekBuf, 1, MSG_PEEK);
                        if (pn <= 0) return false; // client closed/aborted Range socket (e.g. rapid seek)
                    }
                    return true;
                };
                uint64_t cur = start;
                uint64_t remaining = content_len;
                const char* stop_reason = "eof";
                hub_.log_module("INFO", "HTTP_RANGE",
                    "open sid=" + std::to_string(sid) + " range=" + std::to_string(start) + "-" + std::to_string(end)
                    + "/" + std::to_string(total_size) + " chunk_kb=" + std::to_string(rs_stream.stream_chunk_size_kb)
                    + " prefetch=" + std::to_string(rs_stream.stream_prefetch_chunks));
                while (remaining > 0 && http_running_.load(std::memory_order_relaxed)) {
                    if (!isClientAlive()) { stop_reason = "client_closed"; break; }
                    size_t to_read = static_cast<size_t>(std::min<uint64_t>(remaining, req_chunk_bytes));
                    std::string data = st.chunk_fetcher(cur, to_read);
                    if (data.empty()) {
                        stop_reason = "fetcher_empty";
                        hub_.log_module("WARN", "HTTP_RANGE",
                            "abort_empty sid=" + std::to_string(sid) + " offset=" + std::to_string(cur)
                            + " sent=" + std::to_string(total_streamed_bytes)
                            + " remaining=" + std::to_string(remaining));
                        break;
                    }
                    total_streamed_bytes += data.size();
                    size_t offset_in_buf = 0;
                    bool send_ok = true;
                    while (offset_in_buf < data.size()) {
                        int sent = ::send(cs, data.data() + offset_in_buf, static_cast<int>(data.size() - offset_in_buf), 0);
                        if (sent <= 0) { send_ok = false; break; }
                        offset_in_buf += static_cast<size_t>(sent);
                    }
                    if (!send_ok) { stop_reason = "send_err"; break; }
                    cur += data.size();
                    remaining -= std::min<uint64_t>(remaining, data.size());
                }
                hub_.log_module("INFO", "HTTP_RANGE",
                    "close sid=" + std::to_string(sid) + " start=" + std::to_string(start)
                    + " sent=" + std::to_string(total_streamed_bytes)
                    + " reason=" + std::string(stop_reason));
            } else {
                ifs.seekg(static_cast<std::streamoff>(start), std::ios::beg);
                std::vector<char> chunk(64 * 1024);
                uint64_t remaining = content_len;
                while (remaining > 0 && http_running_.load(std::memory_order_relaxed)) {
                    size_t to_read = static_cast<size_t>(std::min<uint64_t>(remaining, chunk.size()));
                    ifs.read(chunk.data(), static_cast<std::streamsize>(to_read));
                    std::streamsize got = ifs.gcount();
                    if (got <= 0) break;
                    int sent = ::send(cs, chunk.data(), static_cast<int>(got), 0);
                    if (sent <= 0) break;
                    remaining -= static_cast<uint64_t>(sent);
                }
            }
            hub_.dec_streams();
            if (is_cloud && total_streamed_bytes > 0) {
                const auto elapsed_ms = std::max<int64_t>(1,
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t_stream_start).count());
                const double mbps = (double(total_streamed_bytes) / (1024.0 * 1024.0)) / (double(elapsed_ms) / 1000.0);
                hub_.trace("stream", "cloud_transfer", {
                    {"stream_id", sid},
                    {"range_start", start},
                    {"bytes", total_streamed_bytes},
                    {"elapsed_ms", elapsed_ms},
                    {"mb_per_sec", mbps},
                    {"prefetch_chunks", rs_stream.stream_prefetch_chunks},
                    {"chunk_kb", rs_stream.stream_chunk_size_kb}
                });
            }
        }
    } else {
        // Silent 404 (prevents log spam from external local tools probing port 8080, e.g. qBittorrent)
        sendJson(404, "Not Found", {{"error", "Unknown endpoint"}}, false);
    }

    ::closesocket(cs);
#endif
}

} // namespace TeleStream
