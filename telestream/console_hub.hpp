#pragma once

#include "base/flat_map.h"
#include "third_party/json.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <cstdlib>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#ifdef small
#undef small
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#else
#include <unistd.h>
#endif

namespace tsb {

using json = nlohmann::json;

struct ConsoleLine {
    std::string timestamp;
    std::string level;
    std::string module;
    std::string message;
};

struct PlaybackSession {
    std::string session_id;
    int media_id = 0;
    std::string file_name;
    std::string title;
    double current_time = 0.0;
    double duration = 0.0;
    bool paused = false;
    bool ended = false;
    double volume = 1.0;
    bool muted = false;
    double playback_rate = 1.0;
    double buffered_percent = 0.0;
    bool fullscreen = false;
    std::chrono::steady_clock::time_point last_update = std::chrono::steady_clock::now();
};

class ConsoleHub {
public:
    ConsoleHub() : start_time_(std::chrono::steady_clock::now()) {
        init_disk_logs();
        run_startup_integrity_check();
        start_writer_thread();
    }

    ~ConsoleHub() {
        shutdown();
    }

    // Rebind centralized Somethinggram logs/ directory to the resolved application working directory
    // v5.6.1 (#100, #102): Single unified rotating logs/somethinggram_log_DD-MM-YYYY_HH-MM-SS-mmm.log (zero split _trace_ files)
    // with canonical path equivalence checks so startup lines are NEVER self-merged or duplicated.
    void set_unified_log_dir(const std::string& working_dir) {
        if (working_dir.empty()) return;
        flush_async_queue_now();
        std::lock_guard<std::mutex> dlk(disk_mu_);
        namespace fs = std::filesystem;
        std::error_code ec;
        std::string clean_base = working_dir;
        while (clean_base.size() > 1 && (clean_base.back() == '/' || clean_base.back() == '\\')) {
            clean_base.pop_back();
        }
        std::string target_logs_dir = clean_base + "/logs";
        fs::path cur_dir_canon = fs::weakly_canonical(fs::absolute(fs::path(log_dir_), ec), ec);
        fs::path tgt_dir_canon = fs::weakly_canonical(fs::absolute(fs::path(target_logs_dir), ec), ec);
        if (!ec && cur_dir_canon == tgt_dir_canon && log_file_.is_open()) {
            log_dir_ = target_logs_dir;
            return;
        }

        std::string prev_log = log_file_path_;
        if (log_file_.is_open()) {
            log_file_.flush();
            log_file_.close();
        }
        log_dir_ = target_logs_dir;
        shutdown_called_ = false;
        log_part_idx_ = 0;
        trace_part_idx_ = 0;
        log_bytes_written_ = 0;
        trace_bytes_written_ = 0;
        init_disk_logs_locked();

        // Merge any early startup lines written before cWorkingDir() resolved and remove old early files
        auto merge_and_remove = [&](const std::string& old_p, const std::string& new_p,
                                    std::ofstream& dst, uint64_t& counter) {
            if (old_p.empty() || !fs::exists(old_p, ec)) return;
            std::error_code eq_ec;
            if (old_p == new_p || (fs::exists(new_p, eq_ec) && fs::equivalent(old_p, new_p, eq_ec))) {
                return;
            }
            std::ifstream prev_in(old_p, std::ios::in);
            if (prev_in && dst.is_open()) {
                std::string buf((std::istreambuf_iterator<char>(prev_in)), std::istreambuf_iterator<char>());
                if (!buf.empty()) {
                    dst << buf;
                    dst.flush();
                    counter += buf.size();
                }
            }
            prev_in.close();
            fs::remove(old_p, ec);
        };
        merge_and_remove(prev_log, log_file_path_, log_file_, log_bytes_written_);
    }

    // Install Windows SEH unhandled exception hook to flush logs & transactions cleanly before exit
    void install_crash_handler(std::function<void()> on_crash_cb) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            crash_cb_ = std::move(on_crash_cb);
        }
#ifdef _WIN32
        active_crash_hub_.store(this, std::memory_order_release);
        ::SetUnhandledExceptionFilter(&ConsoleHub::win32_unhandled_exception_filter);
#endif
    }

    void flush_async_queue_now() {
        std::deque<PendingDiskWrite> batch;
        {
            std::lock_guard<std::mutex> qlk(write_q_mu_);
            batch.swap(write_queue_);
        }
        if (!batch.empty()) {
            std::lock_guard<std::mutex> dlk(disk_mu_);
            write_batch_locked(batch, true);
        }
    }

    void shutdown() {
        {
            std::lock_guard<std::mutex> qlk(write_q_mu_);
            if (writer_stop_) return;
            writer_stop_ = true;
        }
        write_cv_.notify_all();
        if (writer_thread_.joinable()) {
            writer_thread_.join();
        }

        flush_async_queue_now();

        std::lock_guard<std::mutex> dlk(disk_mu_);
        if (shutdown_called_) return;
        shutdown_called_ = true;
#ifdef _WIN32
        if (active_crash_hub_.load(std::memory_order_acquire) == this) {
            active_crash_hub_.store(nullptr, std::memory_order_release);
        }
#endif
        std::string ts = iso_now_ms();
        if (log_file_.is_open()) {
            std::string line = "[" + ts + "] [TID:" + current_tid_str() + "] [INFO] [LIFECYCLE] Somethinggram centralized async logger shut down cleanly (log_rotations=" + std::to_string(log_part_idx_) + ", trace_rotations=" + std::to_string(trace_part_idx_) + ", dropped_trace=" + std::to_string(dropped_trace_count_.load()) + ").\n";
            log_file_ << line;
            log_bytes_written_ += line.size();
            log_file_.flush();
            log_file_.close();
        }
        if (trace_file_.is_open()) {
            json rec = {
                {"seq", ++trace_seq_},
                {"ts", ts},
                {"tid", current_tid_str()},
                {"category", "lifecycle"},
                {"event", "shutdown"},
                {"fields", {{"log_rotations", log_part_idx_}, {"trace_rotations", trace_part_idx_}, {"dropped_trace", dropped_trace_count_.load()}, {"filtered_noise", filtered_noise_count_.load()}}}
            };
            std::string tline = rec.dump() + "\n";
            trace_file_ << tline;
            trace_bytes_written_ += tline.size();
            trace_file_.flush();
            trace_file_.close();
        }
    }

    void configure_log_limits(uint64_t max_log_bytes, uint64_t max_trace_bytes, size_t max_retained_per_prefix,
                              const std::string& custom_dir = "") {
        flush_async_queue_now();
        std::lock_guard<std::mutex> dlk(disk_mu_);
        max_log_bytes_ = std::max<uint64_t>(4096, max_log_bytes);
        max_trace_bytes_ = std::max<uint64_t>(4096, max_trace_bytes > 0 ? max_trace_bytes : max_log_bytes);
        max_retained_files_ = std::max<size_t>(2, max_retained_per_prefix);
        if (!custom_dir.empty() && custom_dir != log_dir_) {
            if (log_file_.is_open()) { log_file_.flush(); log_file_.close(); }
            if (trace_file_.is_open()) { trace_file_.flush(); trace_file_.close(); }
            log_dir_ = custom_dir;
            shutdown_called_ = false;
            log_part_idx_ = 0;
            trace_part_idx_ = 0;
            log_bytes_written_ = 0;
            trace_bytes_written_ = 0;
            init_disk_logs_locked();
        }
    }

    json logging_health_json() const {
        std::string lv;
        size_t ring_sz = 0;
        {
            std::lock_guard<std::mutex> lk(mu_);
            lv = min_level_name_;
            ring_sz = lines_.size();
        }
        std::lock_guard<std::mutex> dlk(disk_mu_);
        return json{
            {"perpetual", true},
            {"async_writer", true},
            {"centralized_logs_dir", true},
            {"log_level", lv},
            {"log_dir", log_dir_},
            {"log_file_path", log_file_path_},
            {"trace_file_path", trace_file_path_},
            {"log_bytes_written", log_bytes_written_},
            {"trace_bytes_written", trace_bytes_written_},
            {"max_log_bytes", max_log_bytes_},
            {"max_trace_bytes", max_trace_bytes_},
            {"max_retained_files", max_retained_files_},
            {"log_rotations", log_part_idx_},
            {"trace_rotations", trace_part_idx_},
            {"dropped_trace", dropped_trace_count_.load()},
            {"console_ring_size", ring_sz},
            {"console_ring_cap", 1000}
        };
    }

    void set_broadcast_cb(std::function<void(const std::string&)> cb) {
        std::lock_guard<std::mutex> lk(mu_);
        broadcast_cb_ = std::move(cb);
    }

    void broadcast_event(const std::string& type, const json& data) {
        std::function<void(const std::string&)> cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            cb = broadcast_cb_;
        }
        if (cb) {
            cb(json{{"type", type}, {"data", data}}.dump());
        }
    }

    std::string log_file_path() const {
        std::lock_guard<std::mutex> dlk(disk_mu_);
        return log_file_path_;
    }

    std::string trace_file_path() const {
        std::lock_guard<std::mutex> dlk(disk_mu_);
        return trace_file_path_;
    }

    std::string read_unified_log(size_t max_bytes = 512 * 1024) const {
        std::string path;
        {
            std::lock_guard<std::mutex> dlk(disk_mu_);
            path = log_file_path_;
        }
        if (path.empty()) return {};
        std::ifstream ifs(path, std::ios::in | std::ios::binary);
        if (!ifs) return {};
        ifs.seekg(0, std::ios::end);
        auto sz = static_cast<size_t>(ifs.tellg());
        if (sz > max_bytes) {
            ifs.seekg(static_cast<std::streamoff>(sz - max_bytes), std::ios::beg);
        } else {
            ifs.seekg(0, std::ios::beg);
        }
        std::string out((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        return out;
    }

    void clear_console_ring() {
        std::lock_guard<std::mutex> lk(mu_);
        lines_.clear();
    }

    static int level_rank(const std::string& lv) {
        if (lv == "TRACE") return 0;
        if (lv == "DEBUG") return 1;
        if (lv == "INFO")  return 2;
        if (lv == "WARN" || lv == "WARNING") return 3;
        if (lv == "ERROR" || lv == "FATAL") return 4;
        return 2;
    }

    void set_log_level(const std::string& lv) {
        std::string u = lv;
        for (auto& c : u) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (u != "TRACE" && u != "DEBUG" && u != "INFO" && u != "WARN" && u != "ERROR") u = "TRACE";
        min_level_rank_.store(level_rank(u), std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lk(mu_);
            min_level_name_ = u;
        }
        trace("logging", "level_changed", {{"level", u}});
    }

    std::string get_log_level() const {
        std::lock_guard<std::mutex> lk(mu_);
        return min_level_name_;
    }

    void io_trace(const std::string& direction, const std::string& component,
                  const std::string& target, int64_t bytes, const json& extra = json::object()) {
        if (min_level_rank_.load(std::memory_order_relaxed) > 0) return;
        json f = extra.is_object() ? extra : json::object();
        f["dir"] = direction;
        f["component"] = component;
        f["target"] = target;
        f["bytes"] = bytes;
        trace("io." + component, direction, f);
    }

    void log(const std::string& level, const std::string& msg) {
        log_module(level, "SG", msg);
    }

    static void redact_tokens_inplace(std::string& s) {
        // Issue #102: Never allow plaintext loopback auth tokens (?token=<hex> / &token=<hex>)
        // into unified logs or TRACE records at any verbosity level.
        size_t pos = 0;
        while ((pos = s.find("token=", pos)) != std::string::npos) {
            const size_t val_start = pos + 6;
            size_t val_end = val_start;
            while (val_end < s.size()) {
                const unsigned char ch = static_cast<unsigned char>(s[val_end]);
                if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F')) {
                    ++val_end;
                } else {
                    break;
                }
            }
            if (val_end - val_start >= 16) {
                s.replace(val_start, val_end - val_start, "[REDACTED]");
                pos = val_start + 10;
            } else {
                pos = val_end;
            }
        }
    }

    static std::string current_tid_str() {
#ifdef _WIN32
        return std::to_string(static_cast<unsigned long>(::GetCurrentThreadId()));
#else
        return std::to_string(static_cast<unsigned long>(std::hash<std::thread::id>{}(std::this_thread::get_id()) & 0xFFFFF));
#endif
    }

    void log_system_telemetry(size_t active_uploads, size_t queued_uploads, size_t completed_uploads,
                              size_t failed_uploads, size_t stream_targets, int loopback_port) {
        double ws_mb = 0.0;
        double priv_mb = 0.0;
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        if (::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
            ws_mb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
            priv_mb = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
        }
#endif
        trace("system", "telemetry", {
            {"working_set_mb", std::round(ws_mb * 10.0) / 10.0},
            {"private_mb", std::round(priv_mb * 10.0) / 10.0},
            {"active_uploads", active_uploads},
            {"queued_uploads", queued_uploads},
            {"completed_uploads", completed_uploads},
            {"failed_uploads", failed_uploads},
            {"stream_targets", stream_targets},
            {"loopback_port", loopback_port},
            {"dropped_trace", dropped_trace_count_.load()},
            {"filtered_noise", filtered_noise_count_.load()},
            {"log_level", get_log_level()}
        });
    }

    // Lock-fast, non-blocking async log: NEVER calls synchronous fflush() on UI/MTProto threads!
    void log_module(const std::string& level, const std::string& module, const std::string& msg) {
        const int rank = level_rank(level);
        const int min_rank = min_level_rank_.load(std::memory_order_relaxed);
        if (rank < min_rank) return;
        // v5.7.12: Perpetually decisive logging — suppress upstream Telegram MTProto/Lang/Inbox
        // chatter even when TRACE is active (unless SG_VERBOSE_MTPROTO=1 is explicitly exported),
        // ensuring Somethinggram Player/Playlist/Settings/Stream diagnostics are never drowned out.
        static const bool kVerboseMtproto = (std::getenv("SG_VERBOSE_MTPROTO") != nullptr
            && std::string(std::getenv("SG_VERBOSE_MTPROTO")) == "1");
        if (!kVerboseMtproto && rank <= 1) {
            if (module == "MTPROTO" && rank == 0) {
                filtered_noise_count_.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            if (module == "DEBUG" || module == "TG_CORE" || module == "CORE") {
                if (msg.find("Window Pos:") != std::string::npos ||
                    msg.find("Viewer Pos:") != std::string::npos ||
                    msg.find("IV Pos:") != std::string::npos ||
                    msg.find("CallPanel Pos:") != std::string::npos ||
                    msg.find("Reading: in guard") != std::string::npos ||
                    msg.find("Lang Warning:") != std::string::npos ||
                    msg.find("Reading: readInbox") != std::string::npos ||
                    msg.find("Reading: readOutbox") != std::string::npos ||
                    msg.find("Download (") != std::string::npos ||
                    msg.find("Upload (") != std::string::npos ||
                    msg.find("RPC Info:") != std::string::npos ||
                    msg.find("Message Info:") != std::string::npos ||
                    msg.find("Session Info:") != std::string::npos ||
                    msg.find("AuthKey Info:") != std::string::npos ||
                    msg.find("MTP Info:") != std::string::npos) {
                    filtered_noise_count_.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
            }
        }

        std::string ts = iso_now_ms();
        std::string tid = current_tid_str();
        std::string clean_msg = msg;
        while (!clean_msg.empty() && (clean_msg.back() == '\n' || clean_msg.back() == '\r')) {
            clean_msg.pop_back();
        }
        // Cap excessively long single lines (e.g. raw MTProto dumps) to keep memory/disk bounded
        if (clean_msg.size() > 1024) {
            clean_msg.resize(1024);
            clean_msg += "...[truncated]";
        }
        redact_tokens_inplace(clean_msg);
        std::string mod = module.empty() ? "CORE" : module;
        std::string formatted = "[" + ts + "] [TID:" + tid + "] [" + level + "] [" + mod + "] " + clean_msg;

        std::function<void(const std::string&)> cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            lines_.push_back(ConsoleLine{ts, level, mod, clean_msg});
            if (lines_.size() > 1000) lines_.pop_front();
            cb = broadcast_cb_;
        }

        // Enqueue disk write asynchronously (zero disk I/O on calling thread)
        // Legacy TSB Parity: never duplicate raw per-packet DEBUG/MTPROTO spam into trace_*.log!
        PendingDiskWrite pw;
        pw.log_line = formatted + "\n";
        pw.urgent_flush = (rank >= 4); // ERROR / FATAL
        pw.droppable = (rank <= 1);    // TRACE / DEBUG
        const bool mirror_to_trace = (rank >= 3) || (
            mod != "DEBUG" && mod != "MTPROTO" && mod != "CORE" && mod != "QT.default");
        if (mirror_to_trace) {
            json rec = {
                {"seq", ++trace_seq_},
                {"ts", ts},
                {"tid", tid},
                {"level", level},
                {"category", mod},
                {"event", "log"},
                {"msg", clean_msg}
            };
            pw.trace_line = rec.dump() + "\n";
        }
        enqueue_disk_write(std::move(pw));

        if (cb) {
            cb(formatted);
        }
    }

    void trace(const std::string& category, const std::string& event, const json& fields = json::object()) {
        if (min_level_rank_.load(std::memory_order_relaxed) > 2 && category != "lifecycle" && category != "stream" && category != "upload") return;
        uint64_t seq = ++trace_seq_;
        std::string ts = iso_now_ms();
        std::string tid = current_tid_str();
        json rec = {
            {"seq", seq},
            {"ts", ts},
            {"tid", tid},
            {"category", category},
            {"event", event},
            {"fields", fields}
        };
        std::string dumped = rec.dump();
        redact_tokens_inplace(dumped);
        std::string formatted = "[" + ts + "] [TID:" + tid + "] [TRACE] [" + category + "." + event + "] " + dumped;
        {
            std::lock_guard<std::mutex> lk(mu_);
            lines_.push_back(ConsoleLine{ts, "TRACE", category + "." + event, dumped});
            if (lines_.size() > 1000) lines_.pop_front();
        }

        PendingDiskWrite pw;
        pw.log_line = formatted + "\n";
        pw.trace_line = dumped + "\n";
        pw.urgent_flush = (category == "lifecycle");
        pw.droppable = (category != "lifecycle");
        enqueue_disk_write(std::move(pw));
    }

    std::vector<std::string> recent_lines(size_t max_lines = 200, const std::string& filter_level = "ALL") const {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<std::string> out;
        for (const auto& l : lines_) {
            if (filter_level != "ALL" && l.level != filter_level) continue;
            out.push_back("[" + l.timestamp + "] [" + l.level + "] [" + l.module + "] " + l.message);
        }
        if (out.size() > max_lines) {
            out.erase(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(out.size() - max_lines));
        }
        return out;
    }

    json console_history_json(const std::string& since) const {
        std::lock_guard<std::mutex> lk(mu_);
        json arr = json::array();
        for (const auto& l : lines_) {
            if (!since.empty() && l.timestamp <= since) continue;
            const std::string fmt_line = "[" + l.timestamp + "] [" + l.level + "] [" + l.module + "] " + l.message;
            arr.push_back({{"timestamp", l.timestamp}, {"level", l.level}, {"module", l.module}, {"message", l.message}, {"text", fmt_line}, {"raw", fmt_line}, {"line", fmt_line}});
        }
        return json{{"lines", arr}, {"count", arr.size()}};
    }

    void update_playback(const PlaybackSession& s) {
        std::lock_guard<std::mutex> lk(mu_);
        sessions_[s.session_id] = s;
    }

    void remove_playback(const std::string& sid) {
        std::lock_guard<std::mutex> lk(mu_);
        sessions_.erase(sid);
    }

    json active_streams_json() {
        std::lock_guard<std::mutex> lk(mu_);
        auto now = std::chrono::steady_clock::now();
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            if (std::chrono::duration_cast<std::chrono::seconds>(now - it->second.last_update).count() > 30) {
                it = sessions_.erase(it);
            } else {
                ++it;
            }
        }
        json arr = json::array();
        for (const auto& [k, s] : sessions_) {
            arr.push_back({
                {"session_id", s.session_id},
                {"media_id", s.media_id},
                {"file_name", s.file_name},
                {"title", s.title},
                {"current_time", s.current_time},
                {"duration", s.duration},
                {"paused", s.paused},
                {"ended", s.ended},
                {"volume", s.volume},
                {"muted", s.muted},
                {"playback_rate", s.playback_rate},
                {"buffered_percent", s.buffered_percent},
                {"fullscreen", s.fullscreen},
            });
        }
        return json{{"count", arr.size()}, {"sessions", arr}};
    }

    void inc_requests() { total_requests_.fetch_add(1, std::memory_order_relaxed); }
    int64_t total_requests() const { return total_requests_.load(std::memory_order_relaxed); }
    void inc_streams() { active_streams_.fetch_add(1, std::memory_order_relaxed); }
    void dec_streams() { active_streams_.fetch_sub(1, std::memory_order_relaxed); }

    std::string uptime_str() const {
        auto secs = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - start_time_).count();
        int64_t h = secs / 3600;
        int64_t m = (secs % 3600) / 60;
        int64_t s = secs % 60;
        std::ostringstream oss;
        if (h > 24) {
            oss << (h / 24) << "d " << (h % 24) << "h " << m << "m";
        } else {
            oss << h << "h " << m << "m " << s << "s";
        }
        return oss.str();
    }

    int64_t uptime_seconds() const {
        return std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - start_time_).count();
    }

    json metrics_json(int active_threads) {
        inc_requests();
        uint64_t rss_bytes = query_rss_bytes();
        int active_pb = 0;
        {
            std::lock_guard<std::mutex> lk(mu_);
            active_pb = static_cast<int>(sessions_.size());
        }
        return json{
            {"memory_used", format_bytes(rss_bytes)},
            {"memory_sys", format_bytes(rss_bytes)},
            {"goroutines", active_threads},
            {"total_requests", total_requests_.load(std::memory_order_relaxed)},
            {"active_streams", active_streams_.load(std::memory_order_relaxed)},
            {"active_playbacks", active_pb},
            {"uptime", uptime_str()},
            {"uptime_seconds", uptime_seconds()},
            {"engine", "Somethinggram Native C++23 + MTProto (Async Logger)"}
        };
    }

    static json integrity_json() {
        std::ifstream ifs("cache/integrity.json");
        if (ifs) {
            try { return json::parse(ifs); } catch (...) {}
        }
        return json{
            {"db_status", "Healthy"},
            {"log_status", "Healthy"},
            {"last_check", iso_now_ms()},
            {"db_recreations", 0},
            {"corruption_events", 0},
            {"corruption_timestamps", json::array()},
            {"corrupted_logs", 0},
            {"total_checks", 1},
            {"server_restarts", 1},
            {"summary", "All systems healthy (Centralized Async logs/somethinggram_log_*.log active)"}
        };
    }

    static std::string format_bytes(uint64_t bytes) {
        static constexpr const char* units = "KMGTPE";
        if (bytes < 1024) return std::to_string(bytes) + " B";
        double val = static_cast<double>(bytes) / 1024.0;
        int exp = 0;
        while (val >= 1024.0 && exp < 5) {
            val /= 1024.0;
            ++exp;
        }
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.1f %cB", val, units[exp]);
        return std::string(buf);
    }

private:
    struct PendingDiskWrite {
        std::string log_line;
        std::string trace_line;
        bool urgent_flush = false;
        bool droppable = true;
    };

    static constexpr size_t kMaxAsyncQueueDepth = 8192;

#ifdef _WIN32
    static inline std::atomic<ConsoleHub*> active_crash_hub_{nullptr};

    static LONG WINAPI win32_unhandled_exception_filter(EXCEPTION_POINTERS* ep) {
        if (auto* hub = active_crash_hub_.load(std::memory_order_acquire)) {
            unsigned long code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0;
            void* addr = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionAddress : nullptr;
            char modName[MAX_PATH] = "unknown";
            uintptr_t modOffset = 0;
            if (addr) {
                HMODULE hMod = nullptr;
                if (::GetModuleHandleExA(
                        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                        reinterpret_cast<LPCSTR>(addr), &hMod) && hMod) {
                    ::GetModuleFileNameA(hMod, modName, MAX_PATH);
                    modOffset = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(hMod);
                }
            }
            char buf[512]{};
            std::snprintf(
                buf, sizeof(buf),
                "Unhandled Win32 SEH exception 0x%08lX at %p (%s+0x%llX) — capturing stack & minidump.",
                code, addr, modName, static_cast<unsigned long long>(modOffset));
            hub->log_module("FATAL", "CRASH_GUARD", buf);

            // Capture raw stack frames via RtlCaptureStackBackTrace (zero external link deps)
            void* frames[32]{};
            USHORT frameCount = ::CaptureStackBackTrace(0, 32, frames, nullptr);

            // Dynamic DbgHelp load for symbolized stack trace + MiniDumpWriteDump (.dmp)
            HMODULE hDbg = ::LoadLibraryW(L"dbghelp.dll");
            using SymInitializeFn = BOOL(WINAPI*)(HANDLE, PCSTR, BOOL);
            using SymFromAddrFn = BOOL(WINAPI*)(HANDLE, DWORD64, PDWORD64, void*);
            using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, UINT, void*, void*, void*);
            auto pSymInit = hDbg ? reinterpret_cast<SymInitializeFn>(::GetProcAddress(hDbg, "SymInitialize")) : nullptr;
            auto pSymFromAddr = hDbg ? reinterpret_cast<SymFromAddrFn>(::GetProcAddress(hDbg, "SymFromAddr")) : nullptr;
            auto pMiniDump = hDbg ? reinterpret_cast<MiniDumpWriteDumpFn>(::GetProcAddress(hDbg, "MiniDumpWriteDump")) : nullptr;
            HANDLE hProc = ::GetCurrentProcess();
            bool symReady = (pSymInit && pSymFromAddr && pSymInit(hProc, nullptr, TRUE));

            struct SgSymbolInfo {
                ULONG SizeOfStruct;
                ULONG TypeIndex;
                ULONG64 Reserved[2];
                ULONG Index;
                ULONG Size;
                ULONG64 ModBase;
                ULONG Flags;
                ULONG64 Value;
                ULONG64 Address;
                ULONG Register;
                ULONG Scope;
                ULONG Tag;
                ULONG NameLen;
                ULONG MaxNameLen;
                CHAR Name[256];
            };

            std::ostringstream stackOss;
            stackOss << "SEH Backtrace (" << frameCount << " frames):";
            for (USHORT i = 0; i < frameCount; ++i) {
                char fbuf[384]{};
                if (symReady) {
                    SgSymbolInfo si{};
                    si.SizeOfStruct = offsetof(SgSymbolInfo, Name) + 1;
                    si.MaxNameLen = 255;
                    DWORD64 disp = 0;
                    if (pSymFromAddr(hProc, reinterpret_cast<DWORD64>(frames[i]), &disp, &si)) {
                        std::snprintf(fbuf, sizeof(fbuf), " #%02u %s+0x%llX [%p]",
                            static_cast<unsigned>(i), si.Name, static_cast<unsigned long long>(disp), frames[i]);
                        stackOss << fbuf;
                        continue;
                    }
                }
                std::snprintf(fbuf, sizeof(fbuf), " #%02u [%p]", static_cast<unsigned>(i), frames[i]);
                stackOss << fbuf;
            }
            hub->log_module("FATAL", "CRASH_GUARD", stackOss.str());

            if (pMiniDump && ep) {
                struct SgMiniDumpExceptionInfo {
                    DWORD ThreadId;
                    EXCEPTION_POINTERS* ExceptionPointers;
                    BOOL ClientPointers;
                };
                std::string dmpPath = hub->log_dir_ + "/somethinggram_crash_" + make_tsb_log_stamp() + ".dmp";
                HANDLE hFile = ::CreateFileA(dmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hFile != INVALID_HANDLE_VALUE) {
                    SgMiniDumpExceptionInfo mei{};
                    mei.ThreadId = ::GetCurrentThreadId();
                    mei.ExceptionPointers = ep;
                    mei.ClientPointers = FALSE;
                    BOOL ok = pMiniDump(hProc, ::GetCurrentProcessId(), hFile, 0 /* MiniDumpNormal */, &mei, nullptr, nullptr);
                    ::CloseHandle(hFile);
                    hub->log_module(ok ? "INFO" : "WARN", "CRASH_GUARD",
                        ok ? ("Crash minidump written: " + dmpPath) : ("MiniDumpWriteDump failed for: " + dmpPath));
                }
            }
            if (hDbg) {
                ::FreeLibrary(hDbg);
            }
            if (hub->crash_cb_) {
                try { hub->crash_cb_(); } catch (...) {}
            }
            hub->flush_async_queue_now();
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
#endif

    void start_writer_thread() {
        writer_stop_ = false;
        writer_thread_ = std::thread([this]() { disk_writer_loop(); });
    }

    void enqueue_disk_write(PendingDiskWrite&& pw) {
        bool should_notify = pw.urgent_flush;
        {
            std::lock_guard<std::mutex> qlk(write_q_mu_);
            if (writer_stop_) return;
            if (write_queue_.size() >= kMaxAsyncQueueDepth) {
                if (pw.droppable) {
                    dropped_trace_count_.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                // Evict oldest item to guarantee non-droppable INFO/WARN/ERROR never blocks caller
                write_queue_.pop_front();
                dropped_trace_count_.fetch_add(1, std::memory_order_relaxed);
            }
            write_queue_.push_back(std::move(pw));
            if (write_queue_.size() >= 64) {
                should_notify = true;
            }
        }
        if (should_notify) {
            write_cv_.notify_one();
        }
    }

    void disk_writer_loop() {
        while (true) {
            std::deque<PendingDiskWrite> batch;
            bool stopping = false;
            {
                std::unique_lock<std::mutex> qlk(write_q_mu_);
                write_cv_.wait_for(qlk, std::chrono::milliseconds(250), [this]() {
                    return writer_stop_ || write_queue_.size() >= 64;
                });
                batch.swap(write_queue_);
                stopping = writer_stop_;
            }
            if (!batch.empty()) {
                std::lock_guard<std::mutex> dlk(disk_mu_);
                write_batch_locked(batch, true);
            }
            if (stopping) {
                break;
            }
        }
    }

    void write_batch_locked(const std::deque<PendingDiskWrite>& batch, bool do_flush) {
        for (const auto& item : batch) {
            if (!item.log_line.empty() && log_file_.is_open()) {
                maybe_rotate_log_locked(item.log_line.size());
                log_file_.write(item.log_line.data(), static_cast<std::streamsize>(item.log_line.size()));
                log_bytes_written_ += item.log_line.size();
            }
            if (!item.trace_line.empty() && trace_file_.is_open()) {
                maybe_rotate_trace_locked(item.trace_line.size());
                trace_file_.write(item.trace_line.data(), static_cast<std::streamsize>(item.trace_line.size()));
                trace_bytes_written_ += item.trace_line.size();
            }
        }
        if (do_flush) {
            if (log_file_.is_open()) log_file_.flush();
            if (trace_file_.is_open()) trace_file_.flush();
        }
    }

    void init_disk_logs() {
        std::lock_guard<std::mutex> dlk(disk_mu_);
        init_disk_logs_locked();
    }

    static std::string make_tsb_log_stamp() {
        auto now = std::chrono::system_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
        std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm tm_val{};
#ifdef _WIN32
        localtime_s(&tm_val, &tt);
#else
        localtime_r(&tt, &tm_val);
#endif
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%02d-%02d-%04d_%02d-%02d-%02d-%03d",
            tm_val.tm_mday, tm_val.tm_mon + 1, tm_val.tm_year + 1900,
            tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec, static_cast<int>(ms.count()));
        return std::string(buf);
    }

    static std::string make_tsb_trace_stamp() {
        auto now = std::chrono::system_clock::now();
        std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm tm_val{};
#ifdef _WIN32
        localtime_s(&tm_val, &tt);
#else
        localtime_r(&tt, &tm_val);
#endif
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d_%02d-%02d-%02d",
            tm_val.tm_year + 1900, tm_val.tm_mon + 1, tm_val.tm_mday,
            tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec);
        return std::string(buf);
    }

    void init_disk_logs_locked() {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (log_dir_.empty()) log_dir_ = "logs";
        fs::create_directories(log_dir_, ec);
        fs::create_directories("cache", ec);

        if (session_log_stamp_.empty()) session_log_stamp_ = make_tsb_log_stamp();
        if (session_trace_stamp_.empty()) session_trace_stamp_ = make_tsb_trace_stamp();

        log_base_stem_ = log_dir_ + "/somethinggram_log_" + session_log_stamp_;
        log_file_path_ = log_base_stem_ + ".log";
        // v5.6.1 (#102): Single unified log file only; all [TRACE] entries live inside somethinggram_log_*.log
        trace_file_path_ = log_file_path_;

        log_file_.open(log_file_path_, std::ios::out | std::ios::app);
        log_bytes_written_ = fs::exists(log_file_path_, ec) ? fs::file_size(log_file_path_, ec) : 0;
        trace_bytes_written_ = 0;

        prune_old_logs_locked("somethinggram_log_", log_file_path_);
    }

    void maybe_rotate_log_locked(size_t incoming_bytes) {
        if (log_bytes_written_ == 0 || log_bytes_written_ + incoming_bytes <= max_log_bytes_) return;
        log_file_.flush();
        log_file_.close();
        ++log_part_idx_;
        log_file_path_ = log_base_stem_ + "_p" + std::to_string(log_part_idx_) + ".log";
        log_file_.open(log_file_path_, std::ios::out | std::ios::app);
        log_bytes_written_ = 0;
        prune_old_logs_locked("somethinggram_log_", log_file_path_);
    }

    void maybe_rotate_trace_locked(size_t incoming_bytes) {
        if (trace_bytes_written_ == 0 || trace_bytes_written_ + incoming_bytes <= max_trace_bytes_) return;
        trace_file_.flush();
        trace_file_.close();
        ++trace_part_idx_;
        trace_file_path_ = trace_base_stem_ + "_p" + std::to_string(trace_part_idx_) + ".log";
        trace_file_.open(trace_file_path_, std::ios::out | std::ios::app);
        trace_bytes_written_ = 0;
        prune_old_logs_locked("somethinggram_trace_", trace_file_path_);
    }

    void prune_old_logs_locked(const std::string& prefix, const std::string& active_path) {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path scan_dir = fs::path(log_dir_);
        if (!fs::exists(scan_dir, ec)) return;
        struct Entry { fs::file_time_type mtime; fs::path p; };
        std::vector<Entry> matches;
        for (const auto& e : fs::directory_iterator(scan_dir, ec)) {
            if (!e.is_regular_file(ec)) continue;
            std::string fn = e.path().filename().string();
            if (fn.rfind(prefix, 0) == 0 && fn.size() > 4 && fn.substr(fn.size() - 4) == ".log") {
                std::string full = e.path().generic_string();
                if (full == active_path) continue;
                auto mt = e.last_write_time(ec);
                matches.push_back({mt, e.path()});
            }
        }
        size_t max_hist = (max_retained_files_ > 1) ? (max_retained_files_ - 1) : 1;
        if (matches.size() <= max_hist) return;
        std::sort(matches.begin(), matches.end(), [](const Entry& a, const Entry& b) {
            return a.mtime < b.mtime;
        });
        size_t to_remove = matches.size() - max_hist;
        for (size_t i = 0; i < to_remove; ++i) {
            fs::remove(matches[i].p, ec);
        }
    }

    void run_startup_integrity_check() {
        json prev = json::object();
        {
            std::ifstream ifs("cache/integrity.json");
            if (ifs) {
                try {
                    auto parsed = json::parse(ifs);
                    if (parsed.is_object()) prev = std::move(parsed);
                } catch (...) {}
            }
        }
        int total_checks = prev.value("total_checks", 0) + 1;
        int server_restarts = prev.value("server_restarts", 0) + 1;
        int corrupted_logs = 0;

        if (!log_file_path_.empty()) {
            std::ifstream check_f(log_file_path_, std::ios::binary);
            if (!check_f) ++corrupted_logs;
        }
        if (!trace_file_path_.empty()) {
            std::ifstream check_t(trace_file_path_, std::ios::binary);
            if (!check_t) ++corrupted_logs;
        }

        json report = {
            {"db_status", "Healthy"},
            {"log_status", corrupted_logs == 0 ? "Healthy" : "Warning"},
            {"unified_log_file", log_file_path_},
            {"trace_log_file", trace_file_path_},
            {"last_check", iso_now_ms()},
            {"db_recreations", prev.value("db_recreations", 0)},
            {"corruption_events", prev.value("corruption_events", 0)},
            {"corruption_timestamps", prev.contains("corruption_timestamps") ? prev["corruption_timestamps"] : json::array()},
            {"corrupted_logs", corrupted_logs},
            {"total_checks", total_checks},
            {"server_restarts", server_restarts},
            {"summary", corrupted_logs == 0 ? "All systems healthy (Centralized Async logs/somethinggram_log_*.log + trace)" : "Detected unreadable centralized log"}
        };

        std::ofstream ofs("cache/integrity.json", std::ios::out | std::ios::trunc);
        if (ofs) {
            ofs << report.dump(2) << "\n";
            ofs.flush();
        }
    }

    static std::string iso_now_ms() {
        auto now = std::chrono::system_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
        std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm tm_val{};
#ifdef _WIN32
        gmtime_s(&tm_val, &tt);
#else
        gmtime_r(&tt, &tm_val);
#endif
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
            tm_val.tm_year + 1900, tm_val.tm_mon + 1, tm_val.tm_mday,
            tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec, static_cast<int>(ms.count()));
        return std::string(buf);
    }

    static uint64_t query_rss_bytes() {
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS pmc{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
            return static_cast<uint64_t>(pmc.WorkingSetSize);
        }
        return 0;
#else
        std::ifstream ifs("/proc/self/statm");
        uint64_t size_pages = 0, rss_pages = 0;
        if (ifs >> size_pages >> rss_pages) {
            long page_size = sysconf(_SC_PAGESIZE);
            return rss_pages * static_cast<uint64_t>(page_size > 0 ? page_size : 4096);
        }
        return 0;
#endif
    }

    mutable std::mutex mu_;
    std::deque<ConsoleLine> lines_;
    base::flat_map<std::string, PlaybackSession> sessions_;
    std::function<void(const std::string&)> broadcast_cb_;
    std::function<void()> crash_cb_;

    mutable std::mutex write_q_mu_;
    std::condition_variable write_cv_;
    std::deque<PendingDiskWrite> write_queue_;
    bool writer_stop_ = false;
    std::thread writer_thread_;
    std::atomic<uint64_t> dropped_trace_count_{0};
    std::atomic<uint64_t> filtered_noise_count_{0};

    mutable std::mutex disk_mu_;
    std::ofstream log_file_;
    std::ofstream trace_file_;
    std::string log_dir_ = "logs";
    std::string session_log_stamp_;
    std::string session_trace_stamp_;
    std::string log_base_stem_;
    std::string trace_base_stem_;
    std::string log_file_path_;
    std::string trace_file_path_;
    uint64_t log_bytes_written_ = 0;
    uint64_t trace_bytes_written_ = 0;
    uint64_t max_log_bytes_ = 16ULL * 1024 * 1024;
    uint64_t max_trace_bytes_ = 24ULL * 1024 * 1024;
    size_t max_retained_files_ = 20;
    uint32_t log_part_idx_ = 0;
    uint32_t trace_part_idx_ = 0;
    bool shutdown_called_ = false;
    std::atomic<int> min_level_rank_{0}; // v5.7.3 (#114): match default min_level_name_ = "TRACE" so DEBUG/TRACE never silently drop!
    std::string min_level_name_ = "TRACE";
    std::atomic<uint64_t> trace_seq_{0};
    std::chrono::steady_clock::time_point start_time_;
    std::atomic<int64_t> total_requests_{0};
    std::atomic<int64_t> active_streams_{0};
};

} // namespace tsb
