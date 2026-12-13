#pragma once
#include "config.hpp"
#include "console_hub.hpp"
#include "adapter_proxy.hpp"
#include "video_thumb_extractor.hpp"
#include "crypto_utils.hpp"
#include "crypto_utils.hpp"
#include "../third_party/json.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <deque>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace tsb {

using json = nlohmann::json;

// ============================================================================
// Dynamic Token-Bucket Rate Limiter (hot-reloadable from GUI Settings)
// ============================================================================
class DynamicRateLimiter {
public:
    DynamicRateLimiter(double rps = 10.0, int burst = 10) { update(rps, burst); }

    void update(double rps, int burst) {
        std::lock_guard<std::mutex> lk(mu_);
        rps_ = rps;
        burst_ = std::max(1, burst);
        tokens_ = static_cast<double>(burst_);
        last_refill_ = std::chrono::steady_clock::now();
    }

    void wait(const std::atomic<bool>& cancelled) {
        while (!cancelled.load(std::memory_order_relaxed)) {
            std::chrono::milliseconds sleep_ms(0);
            {
                std::lock_guard<std::mutex> lk(mu_);
                if (rps_ <= 0.0) return;
                auto now = std::chrono::steady_clock::now();
                double elapsed = std::chrono::duration<double>(now - last_refill_).count();
                if (elapsed > 0.0) {
                    tokens_ = std::min(static_cast<double>(burst_), tokens_ + elapsed * rps_);
                    last_refill_ = now;
                }
                if (tokens_ >= 1.0) {
                    tokens_ -= 1.0;
                    return;
                }
                double deficit = 1.0 - tokens_;
                double wait_sec = deficit / rps_;
                sleep_ms = std::chrono::milliseconds(std::max<int64_t>(5, static_cast<int64_t>(wait_sec * 1000.0)));
            }
            std::this_thread::sleep_for(sleep_ms);
        }
    }

    double rps() const {
        std::lock_guard<std::mutex> lk(mu_);
        return rps_;
    }

private:
    mutable std::mutex mu_;
    double rps_ = 10.0;
    int burst_ = 10;
    double tokens_ = 10.0;
    std::chrono::steady_clock::time_point last_refill_ = std::chrono::steady_clock::now();
};

// ============================================================================
// Dynamic Cross-Platform TDLib (tdjson.dll / libtdjson.so) Loader
// ============================================================================
class TdLibrary {
public:
    using fn_create_client_id = int (*)();
    using fn_send = void (*)(int, const char*);
    using fn_receive = const char* (*)(double);
    using fn_execute = const char* (*)(const char*);

    ~TdLibrary() { unload(); }

    bool load(std::string& err) {
        if (loaded_) return true;

        std::vector<std::string> candidates;
        if (const char* env_path = std::getenv("TSB_TDLIB_PATH"); env_path && *env_path) {
            candidates.emplace_back(env_path);
        }
#ifdef _WIN32
        char exe_path[MAX_PATH]{};
        if (GetModuleFileNameA(nullptr, exe_path, MAX_PATH) > 0) {
            std::filesystem::path exe_dir = std::filesystem::path(exe_path).parent_path();
            candidates.push_back((exe_dir / "tdjson.dll").string());
            candidates.push_back((exe_dir / "bin" / "tdjson.dll").string());
        }
        candidates.emplace_back("tdjson.dll");
#else
        candidates.emplace_back("./libtdjson.so");
        candidates.emplace_back("libtdjson.so");
        candidates.emplace_back("/usr/local/lib/libtdjson.so");
#endif

        for (const auto& path : candidates) {
#ifdef _WIN32
            HMODULE h = LoadLibraryA(path.c_str());
            if (!h) continue;
            auto p_create = reinterpret_cast<fn_create_client_id>(GetProcAddress(h, "td_create_client_id"));
            auto p_send = reinterpret_cast<fn_send>(GetProcAddress(h, "td_send"));
            auto p_recv = reinterpret_cast<fn_receive>(GetProcAddress(h, "td_receive"));
            auto p_exec = reinterpret_cast<fn_execute>(GetProcAddress(h, "td_execute"));
            if (p_create && p_send && p_recv && p_exec) {
                handle_ = h;
                create_client_id_ = p_create;
                send_ = p_send;
                receive_ = p_recv;
                execute_ = p_exec;
                loaded_path_ = path;
                loaded_ = true;
                return true;
            }
            FreeLibrary(h);
#else
            void* h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
            if (!h) continue;
            auto p_create = reinterpret_cast<fn_create_client_id>(dlsym(h, "td_create_client_id"));
            auto p_send = reinterpret_cast<fn_send>(dlsym(h, "td_send"));
            auto p_recv = reinterpret_cast<fn_receive>(dlsym(h, "td_receive"));
            auto p_exec = reinterpret_cast<fn_execute>(dlsym(h, "td_execute"));
            if (p_create && p_send && p_recv && p_exec) {
                handle_ = h;
                create_client_id_ = p_create;
                send_ = p_send;
                receive_ = p_recv;
                execute_ = p_exec;
                loaded_path_ = path;
                loaded_ = true;
                return true;
            }
            dlclose(h);
#endif
        }
        err = "Could not load TDLib native library (tdjson.dll / libtdjson.so). Place tdjson.dll next to tsb.exe.";
        return false;
    }

    void unload() {
        if (!handle_) return;
#ifdef _WIN32
        FreeLibrary(static_cast<HMODULE>(handle_));
#else
        dlclose(handle_);
#endif
        handle_ = nullptr;
        loaded_ = false;
    }

    bool is_loaded() const { return loaded_; }
    const std::string& loaded_path() const { return loaded_path_; }

    int create_client_id() const { return create_client_id_ ? create_client_id_() : -1; }
    void send(int cid, const std::string& req) const { if (send_) send_(cid, req.c_str()); }
    const char* receive(double timeout_sec) const { return receive_ ? receive_(timeout_sec) : nullptr; }
    json execute(const json& req) const {
        if (!execute_) return json{{"@type", "error"}, {"message", "TDLib not loaded"}};
        const char* res = execute_(req.dump().c_str());
        if (!res) return json{};
        try { return json::parse(res); } catch (...) { return json{}; }
    }

    std::string version() const {
        auto r = execute({{"@type", "getOption"}, {"name", "version"}});
        if (r.contains("value") && r["value"].is_string()) return r["value"].get<std::string>();
        return "unknown";
    }

private:
    void* handle_ = nullptr;
    bool loaded_ = false;
    std::string loaded_path_;
    fn_create_client_id create_client_id_ = nullptr;
    fn_send send_ = nullptr;
    fn_receive receive_ = nullptr;
    fn_execute execute_ = nullptr;
};

struct FileInfo {
    int32_t td_file_id = 0;
    int64_t tg_file_id = 0;
    int64_t file_size = 0;
    std::string file_name;
    std::string mime_type;
    std::string local_path;
    std::string caption;
};

struct WorkerInstance {
    int id = 0;
    int td_client_id = -1;
    std::string token;
    std::string username;
    int64_t self_id = 0;
    bool is_default = false;
    std::atomic<bool> ready{false};
    std::atomic<bool> auth_failed{false};
    std::string auth_error;
    std::string db_dir;
};

struct WorkerSyncResult {
    int active = 0;
    int started = 0;
    int removed = 0;
    std::vector<std::string> failed;

    json to_json() const {
        return json{
            {"active", active},
            {"started", started},
            {"removed", removed},
            {"failed", failed}
        };
    }
};

struct UploadJob {
    std::string id;
    uint64_t seq = 0;
    int64_t chat_id = 0;
    int64_t td_chat_id = 0;
    std::string file_name;
    std::string local_path;
    std::string effective_upload_path;
    std::string caption;
    std::string send_mode = "document";
    int64_t total_bytes = 0;
    int64_t uploaded_bytes = 0;
    int width = 0;
    int height = 0;
    int duration = 0;
    double progress_pct = 0.0;
    std::string status = "queued"; // queued | uploading | completed | cancelled | failed
    std::string error;
    bool permanent_fail = false;
    int td_file_id = 0;
    int64_t td_message_id = 0;
    int64_t reply_to_message_id = 0;
    int64_t edit_message_id = 0;
    bool preserve_existing_caption = false;
    std::string thumb_path;
    int thumb_width = 0;
    int thumb_height = 0;
    bool is_staged_temp = true;
    json caption_entities = json::array();
    int64_t created_at = 0;
    int retry_count = 0;
    int64_t next_retry_at = 0;
    int retry_interval_sec = 15;
    std::string batch_id;
    std::string group_id;
    int group_index = 0;
    int group_total = 0;
    bool group_media = false;
    std::string reply_to_caption;
    int64_t started_at_ms = 0;
    int64_t last_speed_ms = 0;
    int64_t last_speed_bytes = 0;
    double speed_bps = 0.0;
    double eta_sec = -1.0;
    bool pre_pipelined = false;
    std::deque<std::pair<int64_t, int64_t>> speed_samples;

    json to_json() const {
        return json{
            {"id", id},
            {"seq", seq},
            {"chat_id", chat_id},
            {"reply_to_message_id", reply_to_message_id},
            {"edit_message_id", edit_message_id},
            {"reply_to_caption", reply_to_caption},
            {"file_name", file_name},
            {"caption", caption},
            {"send_mode", send_mode},
            {"total_bytes", total_bytes},
            {"uploaded_bytes", uploaded_bytes},
            {"width", width},
            {"height", height},
            {"duration", duration},
            {"progress_pct", progress_pct},
            {"speed_bps", speed_bps},
            {"eta_sec", eta_sec},
            {"status", (status == "queued" && pre_pipelined && td_file_id > 0) ? std::string("uploading") : status},
            {"td_file_id", td_file_id},
            {"error", error},
            {"permanent_fail", permanent_fail},
            {"created_at", created_at},
            {"retry_count", retry_count},
            {"next_retry_at", next_retry_at},
            {"retry_interval_sec", retry_interval_sec},
            {"batch_id", batch_id.empty() ? group_id : batch_id},
            {"group_id", group_id},
            {"group_index", group_index},
            {"group_total", group_total},
            {"group_media", group_media}
        };
    }
};

inline std::string mask_token(const std::string& token) {
    if (token.empty()) return "";
    if (token.size() <= 10) return "****";
    return token.substr(0, 6) + "..." + token.substr(token.size() - 4);
}

// ============================================================================
// TDLib Multi-Worker Engine (Official Telegram C++ TDLib Core)
// ============================================================================
class TdEngine {
public:
    TdEngine(AppConfig& cfg, ConsoleHub& hub)
        : cfg_(cfg), hub_(hub), rate_limiter_(cfg.get_runtime().bot_rate_rps, cfg.get_runtime().bot_rate_burst) {}

    ~TdEngine() { shutdown(); }

    void start_async() {
        if (init_thread_.joinable()) return;
        init_thread_ = std::thread([this]() {
            std::string err;
            if (!start(err) && !cfg_.ui_preview) {
                hub_.log("WARN", "HTTP Control Room running without active TDLib connection: " + err);
            }
        });
    }

    bool start(std::string& err) {
        // Start local adapter-bound SOCKS5 proxy immediately on startup from saved settings!
        apply_network_adapter_routing();
        if (!lib_.load(err)) {
            hub_.log("WARN", "TDLib unavailable: " + err);
            return false;
        }
        tdlib_version_ = lib_.version();
        lib_.execute({{"@type", "setLogVerbosityLevel"}, {"new_verbosity_level", 1}});
        hub_.log("INFO", "Loaded official TDLib v" + tdlib_version_ + " from " + lib_.loaded_path());

        running_.store(true);
        recv_thread_ = std::thread([this]() { receive_loop(); });

        if (cfg_.ui_preview || cfg_.api_id == 0 || cfg_.api_hash.empty() || cfg_.bot_token.empty()) {
            hub_.log("INFO", "Running in UI-preview / unconfigured mode (no Telegram credentials)");
            return true;
        }

        // Start main bot client
        auto main_w = start_bot_worker(cfg_.bot_token, true, "tdlib_db/main", err);
        if (!main_w) {
            hub_.log("ERROR", "Failed to start main TDLib bot: " + err);
            return false;
        }
        {
            std::lock_guard<std::mutex> lk(workers_mu_);
            workers_.push_back(main_w);
        }
        hub_.log("INFO", "Main TDLib bot ready: @" + main_w->username);
        apply_network_adapter_routing();

        // Start configured extra worker bots
        auto rs = cfg_.get_runtime();
        if (!rs.worker_bot_tokens.empty()) {
            auto sync_res = sync_worker_tokens(rs.worker_bot_tokens);
            hub_.log("INFO", "Worker pool initialized: " + std::to_string(sync_res.active) + " active (" +
                     std::to_string(sync_res.started) + " extra started)");
        }
        // Auto-reconnect saved TDLib userbot session if enabled and session directory exists
        if (cfg_.userbot_enabled && std::filesystem::exists("tdlib_db/userbot")) {
            std::string uerr;
            ensure_userbot_client_started(uerr);
        }
        save_session_metadata();
        return true;
    }

    void shutdown() {
        bool was_running = running_.exchange(false);
        if (init_thread_.joinable() && std::this_thread::get_id() != init_thread_.get_id()) {
            init_thread_.join();
        }
        if (!was_running) return;
        {
            std::lock_guard<std::mutex> lk(workers_mu_);
            for (auto& w : workers_) {
                if (w && w->td_client_id >= 0) {
                    lib_.send(w->td_client_id, json{{"@type", "close"}}.dump());
                }
            }
            workers_.clear();
        }
        if (recv_thread_.joinable()) recv_thread_.join();
    }

    bool tdlib_loaded() const { return lib_.is_loaded(); }
    const std::string& tdlib_version() const { return tdlib_version_; }

    void update_rate_limit(double rps, int burst) {
        rate_limiter_.update(rps, burst);
    }

    json get_worker_status_json() const {
        std::lock_guard<std::mutex> lk(workers_mu_);
        json arr = json::array();
        for (const auto& w : workers_) {
            if (!w) continue;
            arr.push_back({
                {"id", w->id},
                {"username", w->username},
                {"is_default", w->is_default},
                {"token_masked", mask_token(w->token)}
            });
        }
        return arr;
    }

    size_t worker_count() const {
        std::lock_guard<std::mutex> lk(workers_mu_);
        return workers_.size();
    }

    WorkerSyncResult sync_worker_tokens(const std::vector<std::string>& raw_tokens) {
        WorkerSyncResult res;
        if (!lib_.is_loaded() || cfg_.ui_preview || cfg_.api_id == 0 || cfg_.api_hash.empty()) {
            res.active = static_cast<int>(worker_count());
            return res;
        }

        auto desired = normalize_worker_tokens(raw_tokens, cfg_.bot_token);
        std::set<std::string> desired_set(desired.begin(), desired.end());

        std::vector<std::shared_ptr<WorkerInstance>> to_stop;
        std::set<std::string> existing_tokens;

        {
            std::lock_guard<std::mutex> lk(workers_mu_);
            std::vector<std::shared_ptr<WorkerInstance>> kept;
            for (auto& w : workers_) {
                if (!w) continue;
                if (w->is_default) {
                    kept.push_back(w);
                    continue;
                }
                if (desired_set.count(w->token)) {
                    kept.push_back(w);
                    existing_tokens.insert(w->token);
                } else {
                    to_stop.push_back(w);
                }
            }
            workers_ = std::move(kept);
        }

        for (auto& w : to_stop) {
            if (w->td_client_id >= 0) {
                lib_.send(w->td_client_id, json{{"@type", "close"}}.dump());
            }
            res.removed++;
        }

        std::vector<std::string> to_start;
        for (const auto& tok : desired) {
            if (!existing_tokens.count(tok)) to_start.push_back(tok);
        }

        std::mutex fail_mu;
        std::vector<std::thread> threads;
        for (const auto& tok : to_start) {
            threads.emplace_back([&, tok]() {
                std::string hash = crypto::sha256_hex(tok).substr(0, 12);
                std::string db_dir = "tdlib_db/worker_" + hash;
                std::string err;
                auto w = start_bot_worker(tok, false, db_dir, err);
                if (w) {
                    std::lock_guard<std::mutex> lk(workers_mu_);
                    workers_.push_back(w);
                    std::lock_guard<std::mutex> flk(fail_mu);
                    res.started++;
                } else {
                    std::lock_guard<std::mutex> flk(fail_mu);
                    res.failed.push_back(mask_token(tok) + ": " + err);
                }
            });
        }
        for (auto& t : threads) {
            if (t.joinable()) t.join();
        }

        res.active = static_cast<int>(worker_count());
        return res;
    }

    // Synchronous TDLib JSON RPC with @extra correlation & timeout
    std::optional<json> send_sync(int td_client_id, json req, int timeout_ms = 15000,
                                  const std::atomic<bool>* cancel_flag = nullptr) {
        if (!lib_.is_loaded() || td_client_id < 0) return std::nullopt;
        static std::atomic<bool> dummy_cancel{false};
        rate_limiter_.wait(cancel_flag ? *cancel_flag : dummy_cancel);
        if (cancel_flag && cancel_flag->load(std::memory_order_relaxed)) return std::nullopt;

        std::string extra = "req_" + std::to_string(next_req_id_.fetch_add(1, std::memory_order_relaxed));
        req["@extra"] = extra;

        std::promise<json> prom;
        auto fut = prom.get_future();
        {
            std::lock_guard<std::mutex> lk(pending_mu_);
            pending_[extra] = std::move(prom);
        }

        const std::string req_type = req.value("@type", "unknown");
        const std::string req_dump = req.dump();
        lib_.send(td_client_id, req_dump);

        if (fut.wait_for(std::chrono::milliseconds(timeout_ms)) == std::future_status::ready) {
            auto r = fut.get();
            if (r.is_object() && r.value("@type", "") == "error") {
                const int ecode = r.value("code", 0);
                // Issue #30: TDLib returns 404 Not Found from loadChats when all chats are already loaded (normal sentinel)
                if (!(req_type == "loadChats" && ecode == 404)) {
                    hub_.io_trace("ERR", "tdlib_rpc_err", req_type, static_cast<int64_t>(req_dump.size()),
                                  {{"client_id", td_client_id}, {"code", ecode},
                                   {"message", r.value("message", "")}});
                }
            }
            return r;
        }

        {
            std::lock_guard<std::mutex> lk(pending_mu_);
            pending_.erase(extra);
        }
        hub_.io_trace("ERR", "tdlib_rpc_timeout", req_type, static_cast<int64_t>(req_dump.size()),
                      {{"client_id", td_client_id}, {"timeout_ms", timeout_ms}});
        return std::nullopt;
    }

    std::vector<std::shared_ptr<WorkerInstance>> get_all_workers() const {
        std::lock_guard<std::mutex> lk(workers_mu_);
        return workers_;
    }

    std::shared_ptr<WorkerInstance> get_next_worker() {
        std::lock_guard<std::mutex> lk(workers_mu_);
        if (workers_.empty()) return nullptr;
        size_t idx = rr_index_.fetch_add(1, std::memory_order_relaxed) % workers_.size();
        return workers_[idx];
    }

    // Resolve Telegram message_id in LOG_CHANNEL to FileInfo via TDLib
    std::optional<FileInfo> resolve_message_file(const std::shared_ptr<WorkerInstance>& w,
                                                 int64_t chat_id, int64_t tg_msg_id,
                                                 std::string& err) {
        if (!w || w->td_client_id < 0) {
            err = "no active TDLib worker";
            return std::nullopt;
        }
        // TDLib encodes Bot API message IDs as (msg_id << 20)
        int64_t td_msg_id = (tg_msg_id < (1LL << 20)) ? (tg_msg_id << 20) : tg_msg_id;
        auto resp = send_sync(w->td_client_id, {
            {"@type", "getMessage"},
            {"chat_id", chat_id},
            {"message_id", td_msg_id}
        }, 12000);
        if (!resp || resp->value("@type", "") == "error") {
            err = resp ? resp->value("message", "getMessage failed") : "getMessage timed out";
            return std::nullopt;
        }
        return extract_file_info(*resp, err);
    }

    // Parallel multi-worker TDLib byte-range streaming with adaptive chunk fallback (1MB -> 512KB -> 256KB)
    bool stream_range(int64_t chat_id, int64_t tg_msg_id,
                      int64_t start, int64_t end,
                      const std::atomic<bool>& cancelled,
                      const std::function<bool(const char*, size_t)>& sink,
                      std::string& err) {
        auto workers = get_all_workers();
        if (workers.empty()) {
            err = "no active TDLib workers";
            return false;
        }

        // Resolve per-worker TDLib file_id (each TDLib client maintains its own local file_id & file_reference)
        struct WorkerFile {
            std::shared_ptr<WorkerInstance> worker;
            FileInfo info;
        };
        std::vector<WorkerFile> pool;
        for (auto& w : workers) {
            std::string rerr;
            if (auto fi = resolve_message_file(w, chat_id, tg_msg_id, rerr)) {
                pool.push_back(WorkerFile{w, *fi});
            }
        }
        if (pool.empty()) {
            err = "failed to resolve message file across active workers";
            return false;
        }

        auto rs = cfg_.get_runtime();
        int64_t base_chunk = static_cast<int64_t>(normalize_chunk_size_kb(rs.stream_chunk_size_kb)) * 1024;
        int prefetch = std::clamp(rs.stream_prefetch_chunks, 1, 16);
        bool adaptive = rs.stream_adaptive_fallback;

        std::atomic<int64_t> active_limit{base_chunk};
        int64_t total_len = end - start + 1;
        if (total_len <= 0) return true;

        int64_t num_parts = (total_len + base_chunk - 1) / base_chunk;
        int window = static_cast<int>(std::min<int64_t>(prefetch, num_parts));

        // Fetch single aligned sub-chunk via TDLib downloadFile + readFilePart with worker failover & adaptive step-down
        auto fetch_part = [&](int64_t part_idx, int64_t part_offset, int64_t part_len) -> std::pair<std::string, std::string> {
            std::string assembled;
            assembled.reserve(static_cast<size_t>(part_len));
            int64_t done = 0;

            while (done < part_len && !cancelled.load(std::memory_order_relaxed)) {
                int64_t lim = std::min(active_limit.load(std::memory_order_relaxed), part_len - done);
                bool ok = false;
                std::string last_err;

                for (int attempt = 0; attempt < 3 && !cancelled.load(std::memory_order_relaxed); ++attempt) {
                    const auto& wf = pool[static_cast<size_t>(part_idx + attempt) % pool.size()];
                    auto dl = send_sync(wf.worker->td_client_id, {
                        {"@type", "downloadFile"},
                        {"file_id", wf.info.td_file_id},
                        {"priority", 32},
                        {"offset", part_offset + done},
                        {"limit", lim},
                        {"synchronous", true}
                    }, attempt == 0 ? 12000 : 15000, &cancelled);

                    if (dl && dl->value("@type", "") == "file") {
                        auto rd = send_sync(wf.worker->td_client_id, {
                            {"@type", "readFilePart"},
                            {"file_id", wf.info.td_file_id},
                            {"offset", part_offset + done},
                            {"count", lim}
                        }, 8000, &cancelled);
                        if (rd && rd->value("@type", "") == "data" && rd->contains("data")) {
                            // TDLib returns base64-encoded bytes in `data`
                            std::string raw = base64_decode(rd->value("data", ""));
                            if (!raw.empty()) {
                                assembled.append(raw);
                                done += static_cast<int64_t>(raw.size());
                                ok = true;
                                break;
                            }
                        }
                        // Fallback: direct local file read if TDLib already flushed to disk
                        std::string lpath = (*dl)["local"].value("path", "");
                        if (!lpath.empty()) {
                            std::ifstream f(lpath, std::ios::binary);
                            if (f) {
                                f.seekg(part_offset + done);
                                std::string buf(static_cast<size_t>(lim), '\0');
                                f.read(buf.data(), lim);
                                auto got = f.gcount();
                                if (got > 0) {
                                    buf.resize(static_cast<size_t>(got));
                                    assembled.append(buf);
                                    done += got;
                                    ok = true;
                                    break;
                                }
                            }
                        }
                        last_err = "readFilePart returned empty data";
                    } else {
                        last_err = dl ? dl->value("message", "downloadFile failed") : "downloadFile timed out";
                    }

                    // Adaptive chunk-size step-down on transient stall
                    if (adaptive && lim > 256 * 1024) {
                        int64_t next_lim = (lim > 512 * 1024) ? (512 * 1024) : (256 * 1024);
                        active_limit.store(next_lim, std::memory_order_relaxed);
                        lim = std::min(next_lim, part_len - done);
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(250 * (attempt + 1)));
                }

                if (!ok) {
                    return {"", last_err.empty() ? "chunk download failed" : last_err};
                }
            }
            return {std::move(assembled), ""};
        };

        // Bounded parallel sliding-window in-order delivery
        std::queue<std::future<std::pair<std::string, std::string>>> inflight;
        int64_t next_sched = 0;

        auto schedule_one = [&]() {
            int64_t idx = next_sched++;
            int64_t off = start + idx * base_chunk;
            int64_t len = std::min(base_chunk, (end - off) + 1);
            inflight.push(std::async(std::launch::async, fetch_part, idx, off, len));
        };

        while (next_sched < num_parts && static_cast<int>(inflight.size()) < window) {
            schedule_one();
        }

        while (!inflight.empty()) {
            auto fut = std::move(inflight.front());
            inflight.pop();
            if (next_sched < num_parts && !cancelled.load(std::memory_order_relaxed)) {
                schedule_one();
            }
            auto [bytes, perr] = fut.get();
            if (!perr.empty()) {
                err = perr;
                return false;
            }
            if (cancelled.load(std::memory_order_relaxed)) return false;
            if (!bytes.empty() && !sink(bytes.data(), bytes.size())) {
                return false;
            }
        }
        return true;
    }

    // =========================================================================
    // Channel Browser & Userbot / Bot TDLib APIs (Go TSB Feature Parity)
    // =========================================================================
    int primary_client_id() const {
        std::lock_guard<std::mutex> lk(workers_mu_);
        if (workers_.empty()) return -1;
        return workers_.front()->td_client_id;
    }

    int browser_client_id() const {
        {
            std::lock_guard<std::mutex> lk(userbot_mu_);
            if (userbot_client_id_ >= 0 && userbot_auth_state_ == "ready") {
                return userbot_client_id_;
            }
        }
        return primary_client_id();
    }

    void save_session_metadata() const {
        std::error_code ec;
        std::filesystem::create_directories("cache", ec);
        std::string bot_user;
        int64_t bot_id = 0;
        {
            std::lock_guard<std::mutex> lk(workers_mu_);
            if (!workers_.empty()) {
                bot_user = workers_.front()->username;
                bot_id = workers_.front()->self_id;
            }
        }
        std::string ub_state, ub_user, ub_phone;
        int64_t ub_id = 0;
        {
            std::lock_guard<std::mutex> lk(userbot_mu_);
            ub_state = userbot_auth_state_;
            ub_user = userbot_username_;
            ub_phone = userbot_phone_;
            ub_id = userbot_self_id_;
        }
        json meta = {
            {"version", kVersionString},
            {"env_file", cfg_.env_path},
            {"bot_session_dir", "tdlib_db/main"},
            {"bot_connected", !bot_user.empty() || primary_client_id() >= 0},
            {"bot_username", bot_user},
            {"bot_id", bot_id},
            {"userbot_session_dir", "tdlib_db/userbot"},
            {"userbot_auth_state", ub_state},
            {"userbot_username", ub_user},
            {"userbot_id", ub_id},
            {"userbot_phone_masked", ub_phone.size() > 4 ? (std::string("***") + ub_phone.substr(ub_phone.size() - 4)) : ""}
        };
        std::ofstream ofs("cache/session_meta.json", std::ios::out | std::ios::trunc);
        if (ofs) {
            ofs << meta.dump(2) << "\n";
            ofs.flush();
        }
    }

    json auth_status_json() const {
        std::string bot_user, bot_err;
        bool bot_conn = false;
        {
            std::lock_guard<std::mutex> lk(workers_mu_);
            if (!workers_.empty() && workers_.front()->ready.load()) {
                bot_conn = true;
                bot_user = workers_.front()->username;
            }
        }
        {
            std::lock_guard<std::mutex> lk(auth_mu_);
            bot_err = bot_last_error_;
        }
        std::string ub_state, ub_user, ub_phone, ub_hint, ub_err;
        {
            std::lock_guard<std::mutex> lk(userbot_mu_);
            ub_state = userbot_auth_state_;
            ub_user = userbot_username_;
            ub_phone = userbot_phone_;
            ub_hint = userbot_password_hint_;
            ub_err = userbot_auth_error_;
        }
        std::string au_csv;
        for (size_t i = 0; i < cfg_.allowed_users.size(); ++i) {
            if (i > 0) au_csv += ",";
            au_csv += std::to_string(cfg_.allowed_users[i]);
        }
        std::error_code ec;
        bool env_exists = std::filesystem::exists(cfg_.env_path, ec);
        bool ub_session_exists = std::filesystem::exists("tdlib_db/userbot", ec);
        return json{
            {"needs_setup", !cfg_.has_login_info()},
            {"bot_configured", cfg_.has_login_info()},
            {"bot_connected", bot_conn},
            {"bot_username", bot_user},
            {"bot_error", bot_err},
            {"tdlib_loaded", lib_.is_loaded()},
            {"tdlib_version", tdlib_version_},
            {"env_file_exists", env_exists},
            {"env_file_path", cfg_.env_path},
            {"userbot_enabled", cfg_.userbot_enabled},
            {"userbot_session_exists", ub_session_exists},
            {"userbot_auth_state", ub_state},
            {"userbot_username", ub_user},
            {"userbot_phone", ub_phone},
            {"userbot_password_hint", ub_hint},
            {"userbot_error", ub_err},
            {"prefill", {
                {"api_id", cfg_.api_id > 0 ? std::to_string(cfg_.api_id) : ""},
                {"api_hash_set", !cfg_.api_hash.empty()},
                {"bot_token_set", !cfg_.bot_token.empty()},
                {"log_channel", cfg_.log_channel_id != 0 ? std::to_string(cfg_.log_channel_id) : ""},
                {"allowed_users", au_csv},
                {"port", cfg_.port},
                {"userbot_enabled", cfg_.userbot_enabled},
                {"userbot_mutate", cfg_.userbot_mutate}
            }}
        };
    }

    bool save_and_connect_bot(int32_t api_id, const std::string& api_hash, const std::string& bot_token,
                              int64_t log_channel_raw, const std::string& allowed_users_csv,
                              bool userbot_enabled, bool userbot_mutate,
                              json& out_result, std::string& err) {
        if (api_id <= 0) { err = "API_ID must be a positive integer (get it from my.telegram.org)"; return false; }
        std::string h = trim_copy(api_hash);
        if (h.empty()) h = cfg_.api_hash;
        if (h.empty()) { err = "API_HASH is required (get it from my.telegram.org)"; return false; }
        std::string tok = trim_copy(bot_token);
        if (tok.empty()) tok = cfg_.bot_token;
        if (tok.empty() || tok.find(':') == std::string::npos) {
            err = "Valid BOT_TOKEN is required (format: 123456:ABC-DEF from @BotFather)";
            return false;
        }

        cfg_.api_id = api_id;
        cfg_.api_hash = h;
        cfg_.bot_token = tok;
        if (log_channel_raw != 0) cfg_.log_channel_id = normalize_log_channel_id(log_channel_raw);
        cfg_.userbot_enabled = userbot_enabled;
        cfg_.userbot_mutate = userbot_mutate;
        cfg_.allowed_users.clear();
        {
            std::string cur;
            auto flush_u = [&]() {
                std::string t = trim_copy(cur);
                cur.clear();
                if (!t.empty()) { try { cfg_.allowed_users.push_back(std::stoll(t)); } catch (...) {} }
            };
            for (char c : allowed_users_csv) {
                if (c == ',' || c == ' ' || c == ';' || c == '\n' || c == '\r') flush_u();
                else cur.push_back(c);
            }
            flush_u();
        }

        std::string save_err;
        if (!cfg_.save_env_file(save_err)) {
            err = "Failed to save " + cfg_.env_path + ": " + save_err;
            return false;
        }
        hub_.log("INFO", "Saved credentials to " + cfg_.env_path);
        hub_.trace("auth", "env_saved", {{"env_path", cfg_.env_path}, {"api_id", api_id}});

        bool connected = false;
        std::string connect_note;

        // Ensure TDLib is loaded and receive loop is running
        std::string td_err;
        if (!lib_.is_loaded()) {
            if (lib_.load(td_err)) {
                tdlib_version_ = lib_.version();
                lib_.execute({{"@type", "setLogVerbosityLevel"}, {"new_verbosity_level", 1}});
                if (!running_.exchange(true)) {
                    recv_thread_ = std::thread([this]() { receive_loop(); });
                }
            }
        } else if (!running_.exchange(true)) {
            recv_thread_ = std::thread([this]() { receive_loop(); });
        }

        if (lib_.is_loaded() && !cfg_.ui_preview) {
            // Close previous primary worker if any
            {
                std::lock_guard<std::mutex> lk(workers_mu_);
                for (auto& w : workers_) {
                    if (w->td_client_id >= 0) lib_.send(w->td_client_id, json{{"@type", "close"}}.dump());
                }
                workers_.clear();
            }
            std::string werr;
            auto main_w = start_bot_worker(cfg_.bot_token, true, "tdlib_db/main", werr);
            if (main_w) {
                {
                    std::lock_guard<std::mutex> lk(workers_mu_);
                    workers_.push_back(main_w);
                }
                {
                    std::lock_guard<std::mutex> lk(auth_mu_);
                    bot_last_error_.clear();
                }
                connected = true;
                connect_note = "Connected as @" + main_w->username;
                hub_.log("INFO", "Bot login succeeded: @" + main_w->username + " (session saved in tdlib_db/main)");
            } else {
                {
                    std::lock_guard<std::mutex> lk(auth_mu_);
                    bot_last_error_ = werr;
                }
                connect_note = "Credentials saved to " + cfg_.env_path + ", but Telegram bot login failed: " + werr;
                hub_.log("WARN", connect_note);
            }
        } else {
            connect_note = "Credentials saved to " + cfg_.env_path + " (TDLib native library will connect automatically when tdjson.dll is present).";
        }

        save_session_metadata();
        out_result = {
            {"ok", true},
            {"connected", connected},
            {"env_saved", true},
            {"env_path", cfg_.env_path},
            {"session_dir", "tdlib_db/main"},
            {"message", connect_note},
            {"status", auth_status_json()}
        };
        return true;
    }

    bool ensure_userbot_client_started(std::string& err) {
        if (cfg_.api_id <= 0 || cfg_.api_hash.empty()) {
            err = "Please save API_ID and API_HASH first in the Bot & Core tab.";
            return false;
        }
        if (!lib_.is_loaded()) {
            std::string lerr;
            if (!lib_.load(lerr)) {
                err = "TDLib native library not loaded (" + lerr + ")";
                return false;
            }
            tdlib_version_ = lib_.version();
            lib_.execute({{"@type", "setLogVerbosityLevel"}, {"new_verbosity_level", 1}});
        }
        if (!running_.exchange(true)) {
            recv_thread_ = std::thread([this]() { receive_loop(); });
        }
        std::lock_guard<std::mutex> lk(userbot_mu_);
        if (userbot_client_id_ >= 0 && userbot_auth_state_ != "idle" && userbot_auth_state_ != "error") {
            return true;
        }
        std::error_code ec;
        std::filesystem::create_directories("tdlib_db/userbot", ec);
        userbot_client_id_ = lib_.create_client_id();
        userbot_auth_state_ = "connecting";
        userbot_auth_error_.clear();
        lib_.send(userbot_client_id_, json{{"@type", "getOption"}, {"name", "version"}}.dump());
        uint16_t init_ub_port = download_proxy_.is_running() ? download_proxy_.port() : 0;
        if (init_ub_port > 0) {
            lib_.send(userbot_client_id_, json{
                {"@type", "addProxy"},
                {"proxy", {
                    {"@type", "proxy"},
                    {"server", "127.0.0.1"},
                    {"port", static_cast<int>(init_ub_port)},
                    {"type", {{"@type", "proxyTypeSocks5"}, {"username", ""}, {"password", ""}}}
                }},
                {"enable", true}
            }.dump());
            hub_.log("INFO", "Bound new TDLib userbot client #" + std::to_string(userbot_client_id_) +
                             " to local adapter SOCKS5 proxy 127.0.0.1:" + std::to_string(init_ub_port));
        }
        hub_.log("INFO", "Started TDLib userbot auth session (tdlib_db/userbot)");
        return true;
    }

    bool userbot_begin_login(const std::string& phone, std::string& err) {
        std::string ph = trim_copy(phone);
        if (ph.size() < 6) { err = "Enter a valid phone number with country code (e.g. +919876543210)"; return false; }
        if (!ensure_userbot_client_started(err)) return false;

        int cid = -1;
        bool send_now = false;
        {
            std::lock_guard<std::mutex> lk(userbot_mu_);
            userbot_phone_ = ph;
            userbot_pending_phone_ = ph;
            userbot_auth_error_.clear();
            cid = userbot_client_id_;
            send_now = (userbot_auth_state_ == "wait_phone");
        }
        if (send_now && cid >= 0) {
            auto res = send_sync(cid, {
                {"@type", "setAuthenticationPhoneNumber"},
                {"phone_number", ph}
            }, 12000);
            if (res && res->value("@type", "") == "error") {
                err = res->value("message", "setAuthenticationPhoneNumber failed");
                std::lock_guard<std::mutex> lk(userbot_mu_);
                userbot_auth_error_ = err;
                return false;
            }
        }
        // Wait up to 6s for state transition out of connecting/wait_phone
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
        while (std::chrono::steady_clock::now() < deadline) {
            {
                std::lock_guard<std::mutex> lk(userbot_mu_);
                if (userbot_auth_state_ == "wait_code" || userbot_auth_state_ == "wait_password" || userbot_auth_state_ == "ready") {
                    return true;
                }
                if (!userbot_auth_error_.empty()) {
                    err = userbot_auth_error_;
                    return false;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
        return true;
    }

    bool userbot_submit_code(const std::string& code, std::string& err) {
        std::string c = trim_copy(code);
        if (c.empty()) { err = "Verification code is required"; return false; }
        int cid = -1;
        {
            std::lock_guard<std::mutex> lk(userbot_mu_);
            cid = userbot_client_id_;
            userbot_auth_error_.clear();
        }
        if (cid < 0) { err = "Userbot login session is not active"; return false; }
        auto res = send_sync(cid, {{"@type", "checkAuthenticationCode"}, {"code", c}}, 12000);
        if (!res || res->value("@type", "") == "error") {
            err = res ? res->value("message", "Invalid verification code") : "checkAuthenticationCode timed out";
            std::lock_guard<std::mutex> lk(userbot_mu_);
            userbot_auth_error_ = err;
            return false;
        }
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
        while (std::chrono::steady_clock::now() < deadline) {
            {
                std::lock_guard<std::mutex> lk(userbot_mu_);
                if (userbot_auth_state_ == "wait_password" || userbot_auth_state_ == "ready") return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
        return true;
    }

    bool userbot_submit_password(const std::string& password, std::string& err) {
        if (password.empty()) { err = "2FA cloud password is required"; return false; }
        int cid = -1;
        {
            std::lock_guard<std::mutex> lk(userbot_mu_);
            cid = userbot_client_id_;
            userbot_auth_error_.clear();
        }
        if (cid < 0) { err = "Userbot login session is not active"; return false; }
        auto res = send_sync(cid, {{"@type", "checkAuthenticationPassword"}, {"password", password}}, 12000);
        if (!res || res->value("@type", "") == "error") {
            err = res ? res->value("message", "Invalid 2FA password") : "checkAuthenticationPassword timed out";
            std::lock_guard<std::mutex> lk(userbot_mu_);
            userbot_auth_error_ = err;
            return false;
        }
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
        while (std::chrono::steady_clock::now() < deadline) {
            {
                std::lock_guard<std::mutex> lk(userbot_mu_);
                if (userbot_auth_state_ == "ready") return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
        return true;
    }

    bool userbot_logout(std::string& err) {
        int cid = -1;
        {
            std::lock_guard<std::mutex> lk(userbot_mu_);
            cid = userbot_client_id_;
            userbot_auth_state_ = "idle";
            userbot_username_.clear();
            userbot_phone_.clear();
            userbot_pending_phone_.clear();
            userbot_self_id_ = 0;
            userbot_client_id_ = -1;
        }
        if (cid >= 0 && lib_.is_loaded()) {
            lib_.send(cid, json{{"@type", "logOut"}}.dump());
        }
        cfg_.userbot_enabled = false;
        std::string serr;
        cfg_.save_env_file(serr);
        save_session_metadata();
        return true;
    }

    bool is_chat_allowed_for_browser(int64_t chat_id) const {
        auto rs = cfg_.get_runtime();
        int64_t target_norm = normalize_log_channel_id(chat_id);
        int64_t target_pos = to_positive_chat_id(chat_id);
        if (rs.userbot_allowed_chats.empty()) {
            // Strict policy: NEVER expose unselected chats! When allow-list is empty, only LOG_CHANNEL (if set) is allowed.
            if (cfg_.log_channel_id != 0) {
                return chat_id == cfg_.log_channel_id ||
                       target_norm == normalize_log_channel_id(cfg_.log_channel_id) ||
                       target_pos == to_positive_chat_id(cfg_.log_channel_id);
            }
            return false;
        }
        auto match_tok = [&](const std::string& raw_t) -> bool {
            std::string t = trim_copy(raw_t);
            if (t.empty()) return false;
            try {
                int64_t v = std::stoll(t);
                if (v == chat_id) return true;
                if (normalize_log_channel_id(v) == target_norm) return true;
                if (to_positive_chat_id(v) == target_pos) return true;
            } catch (...) {}
            return false;
        };
        std::string cur;
        for (char c : rs.userbot_allowed_chats) {
            if (c == ',' || c == '\n' || c == '\r' || c == ' ') {
                if (match_tok(cur)) return true;
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
        return match_tok(cur);
    }

    json userbot_status_json() const {
        bool ready = (browser_client_id() >= 0) && cfg_.userbot_enabled;
        std::string reason;
        if (!cfg_.userbot_enabled) {
            reason = "Items List disabled (set USERBOT_ENABLED=true in telestreambot.env)";
        } else if (browser_client_id() < 0) {
            reason = "TDLib client not yet connected (configure API_ID, API_HASH, BOT_TOKEN)";
        }
        json allowed = json::array();
        auto rs = cfg_.get_runtime();
        if (!rs.userbot_allowed_chats.empty()) {
            std::string cur;
            for (char c : rs.userbot_allowed_chats) {
                if (c == ',') {
                    std::string t = trim_copy(cur);
                    cur.clear();
                    if (!t.empty()) { try { allowed.push_back(std::stoll(t)); } catch (...) {} }
                } else cur.push_back(c);
            }
            std::string t = trim_copy(cur);
            if (!t.empty()) { try { allowed.push_back(std::stoll(t)); } catch (...) {} }
        }
        return json{
            {"enabled", ready},
            {"reason", reason},
            {"setup_guide", "README_CPP.md"},
            {"mutations_enabled", cfg_.userbot_mutate},
            {"allowed_chats", allowed},
            {"terms_notice", "Use MTProto/TDLib Items List only on accounts/chats you control, avoid spam/automation abuse, and keep USERBOT_ENABLE_MUTATIONS disabled unless required."}
        };
    }

    void register_chat_id_mapping(int64_t td_chat_id) {
        int64_t pos = to_positive_chat_id(td_chat_id);
        std::lock_guard<std::mutex> lk(chat_map_mu_);
        pos_to_td_chat_id_[pos] = td_chat_id;
    }

    int64_t resolve_td_chat_id(int64_t incoming_id) const {
        if (incoming_id < 0) return incoming_id;
        int64_t pos = to_positive_chat_id(incoming_id);
        {
            std::lock_guard<std::mutex> lk(chat_map_mu_);
            auto it = pos_to_td_chat_id_.find(pos);
            if (it != pos_to_td_chat_id_.end()) return it->second;
        }
        return normalize_log_channel_id(pos);
    }

    bool userbot_list_all_account_chats(int limit, json& out_chats, std::string& err) {
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        out_chats = json::array();
        send_sync(cid, {{"@type", "loadChats"}, {"limit", std::clamp(limit, 1, 200)}}, 6000);
        auto chats_res = send_sync(cid, {{"@type", "getChats"}, {"limit", std::clamp(limit, 1, 200)}}, 10000);
        std::vector<int64_t> td_ids;
        if (chats_res && chats_res->contains("chat_ids")) {
            for (const auto& id_val : (*chats_res)["chat_ids"]) {
                td_ids.push_back(id_val.get<int64_t>());
            }
        }
        std::set<int64_t> seen;
        for (int64_t td_chat_id : td_ids) {
            if (!seen.insert(td_chat_id).second) continue;
            auto ch = send_sync(cid, {{"@type", "getChat"}, {"chat_id", td_chat_id}}, 3000);
            if (!ch || ch->value("@type", "") != "chat") continue;
            std::string kind = "chat";
            if (ch->contains("type") && (*ch)["type"].is_object()) {
                std::string t = (*ch)["type"].value("@type", "");
                if (t == "chatTypeSupergroup") kind = (*ch)["type"].value("is_channel", false) ? "channel" : "supergroup";
                else if (t == "chatTypeBasicGroup") kind = "group";
                else if (t == "chatTypePrivate") kind = "private";
            }
            int64_t pos_id = to_positive_chat_id(td_chat_id);
            out_chats.push_back({
                {"td_chat_id", td_chat_id},
                {"chat_id", pos_id},
                {"title", ch->value("title", "Chat " + std::to_string(pos_id))},
                {"kind", kind},
                {"allowed", is_chat_allowed_for_browser(td_chat_id)}
            });
        }
        return true;
    }

    bool userbot_list_channels(int limit, json& out_channels, std::string& err) {
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        out_channels = json::array();

        auto rs = cfg_.get_runtime();
        std::vector<std::string> allowed_tokens;
        if (!rs.userbot_allowed_chats.empty()) {
            std::string cur;
            for (char c : rs.userbot_allowed_chats) {
                if (c == ',' || c == '\n' || c == '\r' || c == ' ') {
                    std::string t = trim_copy(cur); cur.clear();
                    if (!t.empty()) allowed_tokens.push_back(t);
                } else cur.push_back(c);
            }
            std::string t = trim_copy(cur);
            if (!t.empty()) allowed_tokens.push_back(t);
        } else if (cfg_.log_channel_id != 0) {
            allowed_tokens.push_back(std::to_string(cfg_.log_channel_id));
        }

        // Strict filtering: if no allowed chats (and no LOG_CHANNEL) are configured, return empty list instead of dumping all 200+ account chats!
        if (allowed_tokens.empty()) {
            return true;
        }

        // Warm up TDLib's chat list cache once so getChat() can resolve private/group/channel IDs cleanly
        send_sync(cid, {{"@type", "loadChats"}, {"limit", std::clamp(limit, 1, 200)}}, 5000);

        std::set<int64_t> seen_pos;
        for (const auto& tok : allowed_tokens) {
            std::optional<json> ch;
            int64_t resolved_td_id = 0;

            bool is_num = !tok.empty() && (tok[0] == '-' || std::isdigit(static_cast<unsigned char>(tok[0])));
            if (is_num) {
                int64_t raw_id = 0;
                try { raw_id = std::stoll(tok); } catch (...) { continue; }
                if (raw_id == 0) continue;
                std::vector<int64_t> candidates;
                if (raw_id < 0) {
                    candidates.push_back(raw_id);
                } else {
                    candidates.push_back(normalize_log_channel_id(raw_id)); // -100<id> channel/supergroup
                    candidates.push_back(raw_id);                           // private user chat
                    candidates.push_back(-raw_id);                          // basic group
                }
                for (int64_t cand : candidates) {
                    {
                        std::lock_guard<std::mutex> lk(perf_cache_mu_);
                        auto fit = failed_chat_lookups_.find(cand);
                        if (fit != failed_chat_lookups_.end()) {
                            auto age_s = std::chrono::duration_cast<std::chrono::seconds>(
                                std::chrono::steady_clock::now() - fit->second).count();
                            if (age_s < 600) continue;
                            failed_chat_lookups_.erase(fit);
                        }
                    }
                    auto res = send_sync(cid, {{"@type", "getChat"}, {"chat_id", cand}}, 4000);
                    if (res && res->value("@type", "") == "chat") {
                        ch = res;
                        resolved_td_id = cand;
                        break;
                    } else if (res && res->value("@type", "") == "error" && res->value("code", 0) == 400) {
                        std::lock_guard<std::mutex> lk(perf_cache_mu_);
                        failed_chat_lookups_[cand] = std::chrono::steady_clock::now();
                    }
                }
            } else {
                auto pos = tok.find("t.me/");
                std::string uname = (pos != std::string::npos) ? tok.substr(pos + 5) : tok;
                if (!uname.empty() && uname[0] == '@') uname.erase(uname.begin());
                int64_t pub_id = 0;
                std::string pub_title, rerr;
                if (resolve_public_chat(uname, pub_id, pub_title, rerr) && pub_id != 0) {
                    auto res = send_sync(cid, {{"@type", "getChat"}, {"chat_id", pub_id}}, 4000);
                    if (res && res->value("@type", "") == "chat") {
                        ch = res;
                        resolved_td_id = pub_id;
                    }
                }
            }

            if (!ch || resolved_td_id == 0) continue;
            bool is_broadcast = false;
            bool is_megagroup = false;
            std::string chat_type = "private";
            std::string username;
            int member_count = 0;
            int64_t linked_chat_id = 0;
            if (ch->contains("type") && (*ch)["type"].is_object()) {
                std::string t = (*ch)["type"].value("@type", "");
                if (t == "chatTypeSupergroup") {
                    bool is_ch = (*ch)["type"].value("is_channel", false);
                    is_broadcast = is_ch;
                    is_megagroup = !is_ch;
                    chat_type = is_ch ? "channel" : "supergroup";
                    int64_t sg_id = (*ch)["type"].value("supergroup_id", int64_t{0});
                    if (sg_id > 0) {
                        auto sg = send_sync(cid, {{"@type", "getSupergroup"}, {"supergroup_id", sg_id}}, 1500);
                        if (sg && sg->value("@type", "") == "supergroup") {
                            member_count = sg->value("member_count", 0);
                            if (sg->contains("usernames") && (*sg)["usernames"].is_object()) {
                                username = (*sg)["usernames"].value("editable_username", "");
                            }
                        }
                        if (is_ch) {
                            auto sgf = send_sync(cid, {{"@type", "getSupergroupFullInfo"}, {"supergroup_id", sg_id}}, 1500);
                            if (sgf && sgf->value("@type", "") == "supergroupFullInfo") {
                                if (member_count == 0) member_count = sgf->value("member_count", 0);
                                int64_t lcid = sgf->value("linked_chat_id", int64_t{0});
                                if (lcid != 0) linked_chat_id = to_positive_chat_id(lcid);
                            }
                        }
                    }
                } else if (t == "chatTypeBasicGroup") {
                    chat_type = "group";
                    int64_t bg_id = (*ch)["type"].value("basic_group_id", int64_t{0});
                    if (bg_id > 0) {
                        auto bg = send_sync(cid, {{"@type", "getBasicGroup"}, {"basic_group_id", bg_id}}, 1500);
                        if (bg && bg->value("@type", "") == "basicGroup") {
                            member_count = bg->value("member_count", 0);
                        }
                    }
                }
            }
            bool has_photo = ch->contains("photo") && (*ch)["photo"].is_object() && (*ch)["photo"].contains("small");
            int unread_count = ch->value("unread_count", 0);
            bool is_pinned = false;
            if (ch->contains("positions") && (*ch)["positions"].is_array()) {
                for (const auto& pos : (*ch)["positions"]) {
                    if (pos.is_object() && pos.value("is_pinned", false)) { is_pinned = true; break; }
                }
            }
            std::string last_msg_preview;
            int last_msg_date = 0;
            bool last_msg_outgoing = false;
            bool last_msg_read = false;
            int64_t last_read_outbox = ch->value("last_read_outbox_message_id", int64_t{0});
            if (ch->contains("last_message") && (*ch)["last_message"].is_object()) {
                const auto& lm = (*ch)["last_message"];
                last_msg_date = lm.value("date", 0);
                last_msg_outgoing = lm.value("is_outgoing", false);
                int64_t lmid = lm.value("id", int64_t{0});
                last_msg_read = (last_read_outbox > 0 && lmid > 0 && lmid <= last_read_outbox);
                if (lm.contains("content") && lm["content"].is_object()) {
                    const auto& c = lm["content"];
                    std::string ct = c.value("@type", "");
                    if (c.contains("text") && c["text"].is_object()) {
                        last_msg_preview = c["text"].value("text", "");
                    } else if (c.contains("caption") && c["caption"].is_object()) {
                        last_msg_preview = c["caption"].value("text", "");
                    }
                    if (last_msg_preview.empty()) {
                        if (ct == "messagePhoto") last_msg_preview = "Photo";
                        else if (ct == "messageVideo") last_msg_preview = c.contains("video") ? c["video"].value("file_name", "Video") : "Video";
                        else if (ct == "messageDocument") last_msg_preview = c.contains("document") ? c["document"].value("file_name", "Document") : "Document";
                        else if (ct == "messageAudio") last_msg_preview = "Audio";
                        else if (ct == "messageAnimation") last_msg_preview = "GIF";
                        else if (ct == "messageSticker") last_msg_preview = "Sticker";
                    }
                    if (last_msg_preview.size() > 96) last_msg_preview = last_msg_preview.substr(0, 93) + "...";
                }
            }
            int64_t pos_id = to_positive_chat_id(resolved_td_id);
            if (!seen_pos.insert(pos_id).second) continue;
            register_chat_id_mapping(resolved_td_id);
            out_channels.push_back({
                {"chat_id", pos_id},
                {"td_chat_id", resolved_td_id},
                {"title", ch->value("title", "Chat " + std::to_string(pos_id))},
                {"username", username},
                {"broadcast", is_broadcast},
                {"megagroup", is_megagroup},
                {"chat_type", chat_type},
                {"member_count", member_count},
                {"linked_chat_id", linked_chat_id},
                {"has_photo", has_photo},
                {"unread_count", unread_count},
                {"is_pinned", is_pinned},
                {"last_message_preview", last_msg_preview},
                {"last_message_date", last_msg_date},
                {"last_message_outgoing", last_msg_outgoing},
                {"last_message_read", last_msg_read}
            });
        }
        // Apply persisted user drag-priority order directly on the backend so #1 priority loads first!
        {
            auto order = cfg_.get_runtime().channel_order;
            if (!order.empty() && out_channels.size() > 1) {
                std::stable_sort(out_channels.begin(), out_channels.end(), [&](const json& a, const json& b) {
                    auto sa = std::to_string(a.value("chat_id", int64_t{0}));
                    auto sb = std::to_string(b.value("chat_id", int64_t{0}));
                    auto ia = std::find(order.begin(), order.end(), sa);
                    auto ib = std::find(order.begin(), order.end(), sb);
                    size_t ra = (ia == order.end()) ? 99999 : static_cast<size_t>(ia - order.begin());
                    size_t rb = (ib == order.end()) ? 99999 : static_cast<size_t>(ib - order.begin());
                    return ra < rb;
                });
            }
        }
        return true;
    }

    // 1:1 TDLib RichText & RichMessage (PageBlock / pageBlockTable) extractors per official td_api.tl
    static std::string extract_rich_text_plain(const json& rt, int depth = 0) {
        if (depth > 12 || rt.is_null()) return "";
        if (rt.is_string()) return rt.get<std::string>();
        if (!rt.is_object()) return "";
        std::string t = rt.value("@type", "");
        if (t == "richTextPlain") return rt.value("text", "");
        if (t == "richTextCustomEmoji") return rt.value("alternative_text", "");
        if (t == "richTextMathematicalExpression") return rt.value("expression", "");
        if (t == "richTexts" && rt.contains("texts") && rt["texts"].is_array()) {
            std::string out;
            for (const auto& sub : rt["texts"]) out += extract_rich_text_plain(sub, depth + 1);
            return out;
        }
        if (t == "richTextButton" && rt.contains("button") && rt["button"].is_object()) {
            return extract_rich_text_plain(rt["button"].value("text", json()), depth + 1);
        }
        if (rt.contains("text")) return extract_rich_text_plain(rt["text"], depth + 1);
        return "";
    }

    static std::string extract_page_block_plain(const json& blk, int depth = 0) {
        if (depth > 8 || !blk.is_object()) return "";
        std::string bt = blk.value("@type", "");
        if (bt == "pageBlockTable") {
            std::string out;
            if (blk.contains("caption")) {
                std::string cap = extract_rich_text_plain(blk["caption"]);
                if (!cap.empty()) out += cap + "\n";
            }
            if (blk.contains("cells") && blk["cells"].is_array()) {
                for (const auto& row : blk["cells"]) {
                    if (!row.is_array()) continue;
                    std::string rstr;
                    for (const auto& cell : row) {
                        if (!cell.is_object()) continue;
                        std::string ct = cell.contains("text") ? extract_rich_text_plain(cell["text"]) : "";
                        if (!rstr.empty()) rstr += " | ";
                        rstr += ct;
                    }
                    if (!rstr.empty()) out += rstr + "\n";
                }
            }
            return out;
        }
        for (const char* k : {"title", "subtitle", "header", "subheader", "kicker", "text", "footer", "author"}) {
            if (blk.contains(k)) {
                std::string v = extract_rich_text_plain(blk[k]);
                if (!v.empty()) return v;
            }
        }
        if (bt == "pageBlockMathematicalExpression") return blk.value("expression", "");
        if (blk.contains("blocks") && blk["blocks"].is_array()) {
            std::string out;
            for (const auto& sub : blk["blocks"]) {
                std::string s = extract_page_block_plain(sub, depth + 1);
                if (!s.empty()) { if (!out.empty()) out += "\n"; out += s; }
            }
            return out;
        }
        if (bt == "pageBlockList" && blk.contains("items") && blk["items"].is_array()) {
            std::string out;
            for (const auto& it : blk["items"]) {
                if (!it.is_object()) continue;
                std::string lbl = it.value("label", "");
                std::string body;
                if (it.contains("blocks") && it["blocks"].is_array()) {
                    for (const auto& sub : it["blocks"]) {
                        std::string s = extract_page_block_plain(sub, depth + 1);
                        if (!s.empty()) { if (!body.empty()) body += " "; body += s; }
                    }
                }
                if (!lbl.empty() || !body.empty()) {
                    if (!out.empty()) out += "\n";
                    out += (lbl.empty() ? "• " : (lbl + " ")) + body;
                }
            }
            return out;
        }
        return "";
    }

    static std::string extract_rich_message_full_text(const json& rm) {
        if (!rm.is_object() || !rm.contains("blocks") || !rm["blocks"].is_array()) return "";
        std::string out;
        for (const auto& b : rm["blocks"]) {
            std::string s = extract_page_block_plain(b, 0);
            if (!s.empty()) {
                if (!out.empty() && out.back() != '\n') out += "\n";
                out += s;
            }
        }
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
        return out;
    }

    static std::string extract_rich_message_preview(const json& rm, json& out_rich_caption, bool& out_has_table) {
        out_rich_caption = json(nullptr);
        out_has_table = false;
        if (!rm.is_object() || !rm.contains("blocks") || !rm["blocks"].is_array()) return "";
        for (const auto& b : rm["blocks"]) {
            if (!b.is_object()) continue;
            if (b.value("@type", "") == "pageBlockTable") {
                out_has_table = true;
                if (b.contains("caption") && b["caption"].is_object()) {
                    std::string cap = extract_rich_text_plain(b["caption"]);
                    if (!cap.empty()) {
                        out_rich_caption = b["caption"];
                        return cap;
                    }
                }
                if (b.contains("cells") && b["cells"].is_array() && !b["cells"].empty()) {
                    std::string first_row = extract_page_block_plain(b, 0);
                    auto nl = first_row.find('\n');
                    if (nl != std::string::npos) first_row = first_row.substr(0, nl);
                    if (!first_row.empty()) return first_row;
                }
            }
        }
        for (const auto& b : rm["blocks"]) {
            if (!b.is_object()) continue;
            for (const char* k : {"title", "header", "text", "subtitle", "subheader"}) {
                if (b.contains(k) && b[k].is_object()) {
                    std::string s = extract_rich_text_plain(b[k]);
                    if (!s.empty()) { out_rich_caption = b[k]; return s; }
                }
            }
            std::string s = extract_page_block_plain(b, 0);
            if (!s.empty()) {
                auto nl = s.find('\n');
                if (nl != std::string::npos) s = s.substr(0, nl);
                return s;
            }
        }
        return "";
    }

    bool userbot_list_items(int64_t chat_id, const std::string& query, int limit, int64_t offset_id,
                            json& out_items, std::string& err) {
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        int64_t pos_id = to_positive_chat_id(td_chat_id);
        if (!is_chat_allowed_for_browser(td_chat_id)) { err = "chat_id is not in USERBOT_ALLOWED_CHATS"; return false; }
        limit = std::clamp(limit, 1, 100);

        // Check 30s RAM cache for instant repeat channel switches & repeat searches
        std::string cache_key = std::to_string(td_chat_id) + "|" + query + "|" + std::to_string(offset_id) + "|" + std::to_string(limit);
        {
            std::lock_guard<std::mutex> lk(perf_cache_mu_);
            auto it = items_cache_.find(cache_key);
            if (it != items_cache_.end()) {
                auto age_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - it->second.ts).count();
                if (age_ms < 25000) {
                    out_items = it->second.data;
                    return true;
                }
            }
        }

        // Only call getChat once per chat_id instead of on every items/search fetch!
        bool need_get_chat = false;
        {
            std::lock_guard<std::mutex> lk(perf_cache_mu_);
            if (known_chats_.find(td_chat_id) == known_chats_.end()) need_get_chat = true;
        }
        if (need_get_chat) {
            auto gc = send_sync(cid, {{"@type", "getChat"}, {"chat_id", td_chat_id}}, 4000);
            if (gc && gc->value("@type", "") == "chat") {
                std::lock_guard<std::mutex> lk(perf_cache_mu_);
                known_chats_.insert(td_chat_id);
            }
        }

        out_items = json::array();
        std::set<int64_t> seen_msg_ids;
        int64_t cur_from_msg = offset_id > 0 ? (offset_id << 20) : 0;

        // Fast loop: searchChatMessages returns in 1-2 pages max; stop immediately on end-of-results!
        int max_pages = query.empty() ? 4 : 2;
        for (int page = 0; page < max_pages && static_cast<int>(out_items.size()) < limit; ++page) {
            int want = std::max(20, limit - static_cast<int>(out_items.size()));
            json req;
            if (!query.empty()) {
                req = {
                    {"@type", "searchChatMessages"},
                    {"chat_id", td_chat_id},
                    {"query", query},
                    {"from_message_id", cur_from_msg},
                    {"offset", 0},
                    {"limit", want}
                };
            } else {
                req = {
                    {"@type", "getChatHistory"},
                    {"chat_id", td_chat_id},
                    {"from_message_id", cur_from_msg},
                    {"offset", 0},
                    {"limit", want},
                    {"only_local", false}
                };
            }
            auto res = send_sync(cid, req, 12000);
            if (!res || !res->contains("messages")) {
                if (out_items.empty()) {
                    err = res ? res->value("message", "failed to fetch chat history") : "getChatHistory timed out";
                    return false;
                }
                break;
            }
            const auto& msgs = (*res)["messages"];
            if (!msgs.is_array() || msgs.empty()) break;

            int64_t oldest_td_mid = cur_from_msg;
            bool advanced = false;
            for (const auto& m : msgs) {
                if (!m.is_object()) continue;
                int64_t td_mid = m.value("id", int64_t{0});
                if (td_mid <= 0) continue;
                if (oldest_td_mid == 0 || td_mid < oldest_td_mid) {
                    oldest_td_mid = td_mid;
                    advanced = true;
                }
                // v4.30.0 Item 4 Fix: Never expose TDLib local pending/uploading messages in chat feed until server commit!
                if (m.contains("sending_state") && m["sending_state"].is_object()) continue;
                int64_t msg_id = td_mid >> 20;
                if (!seen_msg_ids.insert(msg_id).second) continue;

                int date_unix = m.value("date", 0);
                int edit_date = m.value("edit_date", 0);
                int views = 0;
                int reply_count = 0;
                json reactions_arr = json::array();
                if (m.contains("interaction_info") && m["interaction_info"].is_object()) {
                    const auto& ii = m["interaction_info"];
                    views = ii.value("view_count", 0);
                    if (ii.contains("reply_info") && ii["reply_info"].is_object()) {
                        reply_count = ii["reply_info"].value("reply_count", 0);
                    }
                    if (ii.contains("reactions") && ii["reactions"].is_object() &&
                        ii["reactions"].contains("reactions") && ii["reactions"]["reactions"].is_array()) {
                        for (const auto& rx : ii["reactions"]["reactions"]) {
                            if (!rx.is_object()) continue;
                            int cnt = rx.value("total_count", 0);
                            std::string em;
                            if (rx.contains("type") && rx["type"].is_object() &&
                                rx["type"].value("@type", "") == "reactionTypeEmoji") {
                                em = rx["type"].value("emoji", "");
                            }
                            if (!em.empty() && cnt > 0) {
                                reactions_arr.push_back({{"emoji", em}, {"count", cnt}});
                            }
                        }
                    }
                }
                bool can_comment = m.value("can_get_message_thread", false) || reply_count > 0;
                int64_t reply_to_mid = 0;
                std::string reply_to_quote;
                if (m.contains("reply_to") && m["reply_to"].is_object()) {
                    const auto& rt = m["reply_to"];
                    int64_t rtd = rt.value("message_id", int64_t{0});
                    if (rtd > 0) reply_to_mid = rtd >> 20;
                    if (rt.contains("quote") && rt["quote"].is_object() &&
                        rt["quote"].contains("text") && rt["quote"]["text"].is_object()) {
                        reply_to_quote = rt["quote"]["text"].value("text", "");
                    }
                }
                std::string text;
                json entities = json::array();
                json rich_message_obj = json(nullptr);
                int duration = 0, media_w = 0, media_h = 0, thumb_w = 0, thumb_h = 0;
                if (m.contains("content") && m["content"].is_object()) {
                    const auto& c = m["content"];
                    const json* ft = nullptr;
                    if (c.contains("text") && c["text"].is_object()) ft = &c["text"];
                    else if (c.contains("caption") && c["caption"].is_object()) ft = &c["caption"];
                    else if (c.contains("list") && c["list"].is_object() && c["list"].contains("title") && c["list"]["title"].is_object()) ft = &c["list"]["title"];
                    else if (c.contains("checklist") && c["checklist"].is_object() && c["checklist"].contains("title") && c["checklist"]["title"].is_object()) ft = &c["checklist"]["title"];
                    else if (c.contains("poll") && c["poll"].is_object() && c["poll"].contains("question") && c["poll"]["question"].is_object()) ft = &c["poll"]["question"];
                    if (ft) {
                        text = ft->value("text", "");
                        if (ft->contains("entities") && (*ft)["entities"].is_array()) {
                            for (const auto& e : (*ft)["entities"]) {
                                if (!e.is_object() || !e.contains("type")) continue;
                                std::string et = e["type"].value("@type", "");
                                json ej = {
                                    {"offset", e.value("offset", 0)},
                                    {"length", e.value("length", 0)},
                                    {"type", et}
                                };
                                if (e["type"].contains("url")) ej["url"] = e["type"].value("url", "");
                                entities.push_back(std::move(ej));
                            }
                        }
                    }
                    std::string ct = c.value("@type", "");
                    if (ct == "messageRichMessage" && c.contains("message") && c["message"].is_object()) {
                        rich_message_obj = c["message"];
                        if (text.empty()) text = extract_rich_message_full_text(c["message"]);
                    }
                    auto read_thumb_dims = [&](const json& obj) {
                        if (obj.contains("thumbnail") && obj["thumbnail"].is_object()) {
                            thumb_w = obj["thumbnail"].value("width", 0);
                            thumb_h = obj["thumbnail"].value("height", 0);
                        }
                    };
                    if (ct == "messageVideo" && c.contains("video")) {
                        const auto& v = c["video"];
                        duration = v.value("duration", 0);
                        media_w = v.value("width", 0);
                        media_h = v.value("height", 0);
                        read_thumb_dims(v);
                    } else if (ct == "messageDocument" && c.contains("document")) {
                        read_thumb_dims(c["document"]);
                    } else if (ct == "messageAnimation" && c.contains("animation")) {
                        const auto& a = c["animation"];
                        duration = a.value("duration", 0);
                        media_w = a.value("width", 0);
                        media_h = a.value("height", 0);
                        read_thumb_dims(a);
                    } else if (ct == "messageAudio" && c.contains("audio")) {
                        duration = c["audio"].value("duration", 0);
                    } else if (ct == "messagePhoto" && c.contains("photo") && c["photo"].contains("sizes")) {
                        const auto& sz = c["photo"]["sizes"];
                        if (sz.is_array() && !sz.empty()) {
                            thumb_w = sz.back().value("width", 0);
                            thumb_h = sz.back().value("height", 0);
                            media_w = thumb_w;
                            media_h = thumb_h;
                        }
                    }
                }
                std::string ferr;
                auto fi = extract_file_info(m, ferr);
                // Skip empty/unsupported/service phantom messages that have neither text nor media
                if (trim_copy(text).empty() && !fi.has_value() && rich_message_obj.is_null()) continue;
                json item = {
                    {"message_id", msg_id},
                    {"chat_id", pos_id},
                    {"date_unix", date_unix},
                    {"edit_date", edit_date},
                    {"views", views},
                    {"reply_count", reply_count},
                    {"can_comment", can_comment},
                    {"reactions", reactions_arr},
                    {"reply_to_message_id", reply_to_mid},
                    {"reply_to_preview", reply_to_quote},
                    {"is_outgoing", m.value("is_outgoing", false)},
                    {"is_pinned", m.value("is_pinned", false)},
                    {"media_album_id", m.contains("media_album_id") ? (m["media_album_id"].is_string() ? m["media_album_id"].get<std::string>() : std::to_string(m.value("media_album_id", int64_t{0}))) : "0"},
                    {"text", text},
                    {"entities", entities},
                    {"has_media", fi.has_value()}
                };
                if (!rich_message_obj.is_null()) item["rich_message"] = rich_message_obj;
                if (fi) {
                    item["file_name"] = fi->file_name;
                    item["mime_type"] = fi->mime_type;
                    item["file_size"] = fi->file_size;
                    if (duration > 0) item["duration"] = duration;
                    if (media_w > 0) item["media_width"] = media_w;
                    if (media_h > 0) item["media_height"] = media_h;
                    if (thumb_w > 0) item["thumbnail_width"] = thumb_w;
                    if (thumb_h > 0) item["thumbnail_height"] = thumb_h;
                    item["has_thumbnail"] = (thumb_w > 0 && thumb_h > 0) || (m.contains("content") && m["content"].is_object() && m["content"].value("@type", "") == "messagePhoto");
                    item["stream_url"] = "/api/channel-browser/stream/" + std::to_string(pos_id) + "/" + std::to_string(msg_id) + "/" + fi->file_name;
                    item["download_url"] = "/api/channel-browser/download/" + std::to_string(pos_id) + "/" + std::to_string(msg_id) + "/" + fi->file_name;
                    item["thumbnail_url"] = "/api/channel-browser/thumbnail/" + std::to_string(pos_id) + "/" + std::to_string(msg_id);
                }
                out_items.push_back(std::move(item));
                if (static_cast<int>(out_items.size()) >= limit) break;
            }
            if (!query.empty()) {
                int64_t next_from = res->value("next_from_message_id", int64_t{0});
                if (next_from == 0 || static_cast<int>(msgs.size()) < want) break;
                cur_from_msg = next_from;
            } else {
                if (!advanced || oldest_td_mid == cur_from_msg) break;
                cur_from_msg = oldest_td_mid;
            }
        }
        // v4.45.0 Bug 1 Fix: Resolve reply_to_preview for all replied messages (in-batch first, then cached getMessage fallback)
        if (out_items.is_array() && !out_items.empty()) {
            std::unordered_map<int64_t, std::string> batch_preview;
            for (const auto& it : out_items) {
                int64_t mid = it.value("message_id", int64_t{0});
                if (mid <= 0) continue;
                std::string p = trim_copy(it.value("text", ""));
                if (p.empty()) p = trim_copy(it.value("file_name", ""));
                if (!p.empty()) batch_preview[mid] = p.substr(0, 140);
            }
            std::unordered_map<int64_t, std::string> fetched_preview;
            int remote_lookups = 0;
            for (auto& it : out_items) {
                int64_t rmid = it.value("reply_to_message_id", int64_t{0});
                if (rmid <= 0) continue;
                if (!trim_copy(it.value("reply_to_preview", "")).empty()) continue;
                if (auto bit = batch_preview.find(rmid); bit != batch_preview.end()) {
                    it["reply_to_preview"] = bit->second;
                    continue;
                }
                if (auto fit = fetched_preview.find(rmid); fit != fetched_preview.end()) {
                    it["reply_to_preview"] = fit->second;
                    continue;
                }
                if (remote_lookups < 8) {
                    ++remote_lookups;
                    auto rmsg = send_sync(cid, {{"@type", "getMessage"}, {"chat_id", td_chat_id}, {"message_id", rmid << 20}}, 1500);
                    std::string rp;
                    if (rmsg && rmsg->value("@type", "") == "message" && rmsg->contains("content") && (*rmsg)["content"].is_object()) {
                        const auto& rc = (*rmsg)["content"];
                        if (rc.contains("text") && rc["text"].is_object()) rp = rc["text"].value("text", "");
                        else if (rc.contains("caption") && rc["caption"].is_object()) rp = rc["caption"].value("text", "");
                        if (rp.empty() && rc.contains("document") && rc["document"].is_object()) rp = rc["document"].value("file_name", "");
                        if (rp.empty() && rc.contains("video") && rc["video"].is_object()) rp = rc["video"].value("file_name", "");
                        rp = trim_copy(rp);
                        if (rp.size() > 140) rp.resize(140);
                    }
                    fetched_preview[rmid] = rp;
                    if (!rp.empty()) it["reply_to_preview"] = rp;
                }
            }
        }
        {
            std::lock_guard<std::mutex> lk(perf_cache_mu_);
            if (items_cache_.size() > 128) items_cache_.clear();
            items_cache_[cache_key] = CachedItems{out_items, std::chrono::steady_clock::now()};
        }
        return true;
    }

    // 1:1 Telegram Desktop Markdown/HTML Formatter -> TDLib formattedText with exact UTF-16 textEntity offsets
    // Supports: **bold**, __italic__, <u>underline</u>, ~~strikethrough~~, ||spoiler||, `code`, ```pre```, [label](url), > quote
    static int64_t utf16_len(const std::string& s) {
        int64_t u16 = 0;
        for (size_t i = 0; i < s.size(); ) {
            unsigned char c = static_cast<unsigned char>(s[i]);
            uint32_t cp = 0;
            size_t adv = 1;
            if (c < 0x80) { cp = c; adv = 1; }
            else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) { cp = ((c & 0x1F) << 6) | (s[i+1] & 0x3F); adv = 2; }
            else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) { cp = ((c & 0x0F) << 12) | ((s[i+1] & 0x3F) << 6) | (s[i+2] & 0x3F); adv = 3; }
            else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) { cp = ((c & 0x07) << 18) | ((s[i+1] & 0x3F) << 12) | ((s[i+2] & 0x3F) << 6) | (s[i+3] & 0x3F); adv = 4; }
            u16 += (cp > 0xFFFF) ? 2 : 1;
            i += adv;
        }
        return u16;
    }

    static json build_tdlib_formatted_text(const std::string& raw) {
        std::string plain;
        plain.reserve(raw.size());
        json entities = json::array();
        int64_t u16_pos = 0;

        auto append_plain = [&](const std::string& chunk) {
            plain += chunk;
            u16_pos += utf16_len(chunk);
        };

        size_t i = 0, n = raw.size();
        while (i < n) {
            if ((i == 0 || raw[i - 1] == '\n') && i + 1 < n && raw[i] == '>' && raw[i + 1] == ' ') {
                size_t line_end = raw.find('\n', i);
                if (line_end == std::string::npos) line_end = n;
                std::string inner = raw.substr(i + 2, line_end - (i + 2));
                int64_t off = u16_pos;
                append_plain(inner);
                int64_t len = u16_pos - off;
                if (len > 0) entities.push_back({{"@type", "textEntity"}, {"offset", off}, {"length", len}, {"type", {{"@type", "textEntityTypeBlockQuote"}}}});
                i = line_end;
                continue;
            }
            if (i + 3 <= n && raw.compare(i, 3, "```") == 0) {
                size_t close = raw.find("```", i + 3);
                if (close != std::string::npos) {
                    std::string inner = raw.substr(i + 3, close - (i + 3));
                    std::string lang;
                    size_t nl = inner.find('\n');
                    if (nl != std::string::npos) {
                        std::string first_line = inner.substr(0, nl);
                        bool valid_lang = !first_line.empty() && first_line.size() <= 32;
                        for (char ch : first_line) {
                            if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-' || ch == '+' || ch == '#')) {
                                valid_lang = false;
                                break;
                            }
                        }
                        if (valid_lang) {
                            lang = first_line;
                            inner.erase(0, nl + 1);
                        } else if (nl == 0) {
                            inner.erase(0, 1);
                        }
                    }
                    int64_t off = u16_pos;
                    append_plain(inner);
                    int64_t len = u16_pos - off;
                    if (len > 0) {
                        json etype = lang.empty()
                            ? json{{"@type", "textEntityTypePre"}}
                            : json{{"@type", "textEntityTypePreCode"}, {"language", lang}};
                        entities.push_back({{"@type", "textEntity"}, {"offset", off}, {"length", len}, {"type", etype}});
                    }
                    i = close + 3;
                    continue;
                }
            }
            if (raw[i] == '`') {
                size_t close = raw.find('`', i + 1);
                if (close != std::string::npos && close > i + 1) {
                    std::string inner = raw.substr(i + 1, close - (i + 1));
                    int64_t off = u16_pos;
                    append_plain(inner);
                    int64_t len = u16_pos - off;
                    if (len > 0) entities.push_back({{"@type", "textEntity"}, {"offset", off}, {"length", len}, {"type", {{"@type", "textEntityTypeCode"}}}});
                    i = close + 1;
                    continue;
                }
            }
            if (i + 3 <= n && raw.compare(i, 3, "<u>") == 0) {
                size_t close = raw.find("</u>", i + 3);
                if (close != std::string::npos && close > i + 3) {
                    std::string inner = raw.substr(i + 3, close - (i + 3));
                    int64_t off = u16_pos;
                    append_plain(inner);
                    int64_t len = u16_pos - off;
                    if (len > 0) entities.push_back({{"@type", "textEntity"}, {"offset", off}, {"length", len}, {"type", {{"@type", "textEntityTypeUnderline"}}}});
                    i = close + 4;
                    continue;
                }
            }
            bool matched_2 = false;
            struct Marker { const char* tok; const char* td_type; };
            static constexpr Marker kMarkers[] = {
                {"**", "textEntityTypeBold"},
                {"__", "textEntityTypeItalic"},
                {"~~", "textEntityTypeStrikethrough"},
                {"||", "textEntityTypeSpoiler"}
            };
            for (const auto& mk : kMarkers) {
                if (i + 2 <= n && raw.compare(i, 2, mk.tok) == 0) {
                    size_t close = raw.find(mk.tok, i + 2);
                    if (close != std::string::npos && close > i + 2) {
                        std::string inner = raw.substr(i + 2, close - (i + 2));
                        int64_t off = u16_pos;
                        append_plain(inner);
                        int64_t len = u16_pos - off;
                        if (len > 0) entities.push_back({{"@type", "textEntity"}, {"offset", off}, {"length", len}, {"type", {{"@type", mk.td_type}}}});
                        i = close + 2;
                        matched_2 = true;
                        break;
                    }
                }
            }
            if (matched_2) continue;

            if (raw[i] == '[') {
                size_t rb = raw.find("](", i + 1);
                if (rb != std::string::npos) {
                    size_t rp = raw.find(')', rb + 2);
                    if (rp != std::string::npos && rp > rb + 2) {
                        std::string label = raw.substr(i + 1, rb - (i + 1));
                        std::string url = raw.substr(rb + 2, rp - (rb + 2));
                        if (!label.empty() && (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0 || url.rfind("tg://", 0) == 0)) {
                            int64_t off = u16_pos;
                            append_plain(label);
                            int64_t len = u16_pos - off;
                            entities.push_back({{"@type", "textEntity"}, {"offset", off}, {"length", len}, {"type", {{"@type", "textEntityTypeTextUrl"}, {"url", url}}}});
                            i = rp + 1;
                            continue;
                        }
                    }
                }
            }

            unsigned char c = static_cast<unsigned char>(raw[i]);
            size_t adv = 1;
            if ((c & 0xE0) == 0xC0 && i + 1 < n) adv = 2;
            else if ((c & 0xF0) == 0xE0 && i + 2 < n) adv = 3;
            else if ((c & 0xF8) == 0xF0 && i + 3 < n) adv = 4;
            append_plain(raw.substr(i, adv));
            i += adv;
        }
        return json{{"@type", "formattedText"}, {"text", plain}, {"entities", entities}};
    }

    static json make_formatted_text(const std::string& text, const json& client_entities) {
        if (client_entities.is_array() && !client_entities.empty()) {
            json ents = json::array();
            for (const auto& e : client_entities) {
                if (!e.is_object()) continue;
                int64_t off = e.value("offset", int64_t{-1});
                int64_t len = e.value("length", int64_t{0});
                if (off < 0 || len <= 0) continue;
                std::string et = e.contains("type") && e["type"].is_object()
                    ? e["type"].value("@type", "")
                    : e.value("type", "");
                if (et.empty()) continue;
                json etype = {{"@type", et}};
                if (et == "textEntityTypeTextUrl") {
                    std::string u = e.contains("type") && e["type"].is_object() ? e["type"].value("url", "") : e.value("url", "");
                    if (u.empty()) continue;
                    etype["url"] = u;
                } else if (et == "textEntityTypePreCode") {
                    std::string lang = e.contains("type") && e["type"].is_object() ? e["type"].value("language", "") : e.value("language", "");
                    if (!lang.empty()) etype["language"] = lang;
                }
                ents.push_back({{"@type", "textEntity"}, {"offset", off}, {"length", len}, {"type", etype}});
            }
            return json{{"@type", "formattedText"}, {"text", text}, {"entities", ents}};
        }
        return build_tdlib_formatted_text(text);
    }

    static json parse_draft_json(const json& dm) {
        if (!dm.is_object() || dm.value("@type", "") != "draftMessage") {
            return json{{"has_draft", false}, {"text", ""}, {"entities", json::array()}, {"reply_to_message_id", 0}, {"date", 0}};
        }
        int64_t reply_mid = 0;
        if (dm.contains("reply_to") && dm["reply_to"].is_object()) {
            int64_t rtd = dm["reply_to"].value("message_id", int64_t{0});
            if (rtd > 0) reply_mid = rtd >> 20;
        }
        std::string text;
        json entities = json::array();
        const json* ft = nullptr;
        if (dm.contains("content") && dm["content"].is_object() && dm["content"].contains("text") && dm["content"]["text"].is_object()) {
            ft = &dm["content"]["text"];
        } else if (dm.contains("input_message_text") && dm["input_message_text"].is_object() && dm["input_message_text"].contains("text") && dm["input_message_text"]["text"].is_object()) {
            ft = &dm["input_message_text"]["text"];
        }
        if (ft) {
            text = ft->value("text", "");
            if (ft->contains("entities") && (*ft)["entities"].is_array()) {
                for (const auto& e : (*ft)["entities"]) {
                    if (!e.is_object() || !e.contains("type")) continue;
                    std::string et = e["type"].value("@type", "");
                    json ej = {{"offset", e.value("offset", 0)}, {"length", e.value("length", 0)}, {"type", et}};
                    if (e["type"].contains("url")) ej["url"] = e["type"].value("url", "");
                    if (e["type"].contains("language")) ej["language"] = e["type"].value("language", "");
                    entities.push_back(std::move(ej));
                }
            }
        }
        bool has_d = (!text.empty() || reply_mid > 0);
        return json{
            {"has_draft", has_d},
            {"text", text},
            {"entities", entities},
            {"reply_to_message_id", reply_mid},
            {"date", dm.value("date", 0)}
        };
    }

    bool userbot_get_chat_draft(int64_t chat_id, json& out_draft, std::string& err) {
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        if (!is_chat_allowed_for_browser(td_chat_id)) { err = "chat_id not allowed"; return false; }
        auto gc = send_sync(cid, {{"@type", "getChat"}, {"chat_id", td_chat_id}}, 5000);
        if (!gc || gc->value("@type", "") != "chat") {
            err = gc ? gc->value("message", "getChat failed") : "getChat timed out";
            return false;
        }
        out_draft = gc->contains("draft_message") ? parse_draft_json((*gc)["draft_message"]) : parse_draft_json(json(nullptr));
        out_draft["chat_id"] = to_positive_chat_id(td_chat_id);
        return true;
    }

    bool userbot_set_chat_draft(int64_t chat_id, int64_t reply_to_mid, const std::string& text, const json& entities, std::string& err) {
        if (!cfg_.userbot_mutate) { err = "mutations disabled"; return false; }
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        if (!is_chat_allowed_for_browser(td_chat_id)) { err = "chat_id not allowed"; return false; }
        json req = {
            {"@type", "setChatDraftMessage"},
            {"chat_id", td_chat_id}
        };
        if (trim_copy(text).empty() && reply_to_mid <= 0) {
            req["draft_message"] = nullptr;
        } else {
            int64_t now_s = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            json dm = {
                {"@type", "draftMessage"},
                {"date", static_cast<int32_t>(now_s)},
                {"content", {
                    {"@type", "draftMessageContentText"},
                    {"text", make_formatted_text(text, entities)}
                }}
            };
            if (reply_to_mid > 0) {
                dm["reply_to"] = {{"@type", "inputMessageReplyToMessage"}, {"message_id", reply_to_mid << 20}};
            }
            req["draft_message"] = std::move(dm);
        }
        auto res = send_sync(cid, req, 5000);
        if (!res || res->value("@type", "") == "error") {
            err = res ? res->value("message", "setChatDraftMessage failed") : "setChatDraftMessage timed out";
            return false;
        }
        return true;
    }

    bool userbot_send_message(int64_t chat_id, const std::string& text, int64_t reply_to, std::string& err, const json& entities = json::array()) {
        if (!cfg_.userbot_mutate) { err = "mutations disabled (set USERBOT_ENABLE_MUTATIONS=true)"; return false; }
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        if (!is_chat_allowed_for_browser(td_chat_id)) { err = "chat_id not allowed"; return false; }
        json req = {
            {"@type", "sendMessage"},
            {"chat_id", td_chat_id},
            {"input_message_content", {
                {"@type", "inputMessageText"},
                {"text", make_formatted_text(text, entities)}
            }}
        };
        if (reply_to > 0) {
            req["reply_to"] = {{"@type", "inputMessageReplyToMessage"}, {"message_id", reply_to << 20}};
        }
        auto res = send_sync(cid, req, 10000);
        if (!res || res->value("@type", "") == "error") {
            err = res ? res->value("message", "sendMessage failed") : "sendMessage timed out";
            return false;
        }
        return true;
    }

    bool userbot_edit_message(int64_t chat_id, int64_t msg_id, const std::string& text, std::string& err, const json& entities = json::array()) {
        if (!cfg_.userbot_mutate) { err = "mutations disabled (set USERBOT_ENABLE_MUTATIONS=true)"; return false; }
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        int64_t td_msg_id = msg_id << 20;

        // v4.48.6 Issue #49: Inspect message content type via getMessage so media messages
        // (messageVideo, messageDocument, messagePhoto, messageAudio, messageAnimation, etc.)
        // call TDLib editMessageCaption instead of editMessageText (which fails with HTTP 400
        // "There is no text in the message to edit").
        bool is_media_msg = false;
        auto cur_msg = send_sync(cid, {
            {"@type", "getMessage"},
            {"chat_id", td_chat_id},
            {"message_id", td_msg_id}
        }, 4000);
        if (cur_msg && cur_msg->value("@type", "") == "message" &&
            cur_msg->contains("content") && (*cur_msg)["content"].is_object()) {
            const std::string ctype = (*cur_msg)["content"].value("@type", "");
            if (!ctype.empty() && ctype != "messageText") {
                is_media_msg = true;
            }
        }

        auto make_caption_req = [&]() {
            return json{
                {"@type", "editMessageCaption"},
                {"chat_id", td_chat_id},
                {"message_id", td_msg_id},
                {"caption", make_formatted_text(text, entities)}
            };
        };
        auto make_text_req = [&]() {
            return json{
                {"@type", "editMessageText"},
                {"chat_id", td_chat_id},
                {"message_id", td_msg_id},
                {"input_message_content", {
                    {"@type", "inputMessageText"},
                    {"text", make_formatted_text(text, entities)}
                }}
            };
        };

        auto res = send_sync(cid, is_media_msg ? make_caption_req() : make_text_req(), 10000);
        if (res && res->value("@type", "") == "error") {
            const std::string em = res->value("message", "");
            if (!is_media_msg && em.find("no text in the message") != std::string::npos) {
                res = send_sync(cid, make_caption_req(), 10000);
            } else if (is_media_msg && em.find("no caption") != std::string::npos) {
                res = send_sync(cid, make_text_req(), 10000);
            }
        }
        if (!res || res->value("@type", "") == "error") {
            err = res ? res->value("message", is_media_msg ? "editMessageCaption failed" : "editMessageText failed")
                      : (is_media_msg ? "editMessageCaption timed out" : "editMessageText timed out");
            return false;
        }
        return true;
    }

    // v4.48.0 Issue #11: Replace attachment on an existing message via TDLib editMessageMedia
    bool userbot_edit_message_media(int64_t chat_id, int64_t msg_id, const std::string& local_path,
                                    const std::string& file_name, const std::string& caption,
                                    const json& entities, const std::string& send_mode, std::string& err) {
        if (!cfg_.userbot_mutate) { err = "mutations disabled (set USERBOT_ENABLE_MUTATIONS=true)"; return false; }
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        std::error_code ec;
        std::filesystem::path fp = utf8_to_fs_path(local_path);
        if (!fp.is_absolute()) fp = std::filesystem::absolute(fp, ec);
        if (!std::filesystem::is_regular_file(fp, ec)) {
            err = "Replacement file not found on disk: " + local_path;
            return false;
        }
        int64_t fsz = static_cast<int64_t>(std::filesystem::file_size(fp, ec));
        if (fsz <= 0) { err = "Replacement file is empty (0 bytes)"; return false; }
        std::string sz_err = check_upload_file_size_error(fsz);
        if (!sz_err.empty()) { err = sz_err; return false; }

        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        int64_t td_msg_id = msg_id << 20;
        UploadJob tmp;
        tmp.id = "edit_" + std::to_string(msg_id);
        tmp.file_name = file_name.empty() ? fs_path_to_utf8(fp.filename()) : file_name;
        tmp.local_path = fs_path_to_utf8(fp);
        tmp.caption = caption;
        tmp.caption_entities = entities.is_array() ? entities : json::array();
        tmp.send_mode = (send_mode == "media" || send_mode == "video") ? "media" : "document";
        tmp.total_bytes = fsz;

        auto make_req = [&](bool legacy_unwrapped) {
            return json{
                {"@type", "editMessageMedia"},
                {"chat_id", td_chat_id},
                {"message_id", td_msg_id},
                {"input_message_content", build_tdlib_upload_content(tmp, tmp.local_path, legacy_unwrapped)}
            };
        };
        auto res = send_sync(cid, make_req(false), 60000);
        if (res && res->value("@type", "") == "error") {
            std::string em = res->value("message", "");
            if (em.find("InputFile is not specified") != std::string::npos ||
                em.find("Unexpected type") != std::string::npos ||
                em.find("Failed to parse") != std::string::npos) {
                res = send_sync(cid, make_req(true), 60000);
            }
        }
        if (!res || res->value("@type", "") == "error") {
            int ecode = res ? res->value("code", 0) : 0;
            std::string em = res ? res->value("message", "editMessageMedia failed") : "editMessageMedia timed out";
            err = (ecode > 0 ? ("[Telegram " + std::to_string(ecode) + "] ") : "") + em;
            hub_.log("ERROR", "editMessageMedia failed (msg_id=" + std::to_string(msg_id) + "): " + err);
            return false;
        }
        invalidate_items_cache();
        hub_.log("INFO", "Replaced attachment on message #" + std::to_string(msg_id) + " with " + tmp.file_name);
        hub_.broadcast_event("tg_sync", {{"kind", "updateMessageContent"}, {"chat_id", to_positive_chat_id(td_chat_id)}, {"td_chat_id", td_chat_id}, {"message_id", msg_id}});
        return true;
    }


    bool userbot_get_comments(int64_t chat_id, int64_t message_id, json& out_res, std::string& err) {
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        int64_t td_msg_id = message_id << 20;

        json comments = json::array();
        int64_t thread_chat_id = td_chat_id;
        int64_t thread_root_id = td_msg_id;
        int total_count = 0;

        auto thr = send_sync(cid, {
            {"@type", "getMessageThread"},
            {"chat_id", td_chat_id},
            {"message_id", td_msg_id}
        }, 8000);
        if (thr && thr->value("@type", "") == "messageThreadInfo") {
            thread_chat_id = thr->value("chat_id", td_chat_id);
            thread_root_id = thr->value("message_thread_id", td_msg_id);
            if (thr->contains("reply_info") && (*thr)["reply_info"].is_object()) {
                total_count = (*thr)["reply_info"].value("reply_count", 0);
            }
            auto hist = send_sync(cid, {
                {"@type", "getMessageThreadHistory"},
                {"chat_id", td_chat_id},
                {"message_id", td_msg_id},
                {"from_message_id", 0},
                {"offset", 0},
                {"limit", 50}
            }, 8000);
            if (hist && hist->contains("messages") && (*hist)["messages"].is_array()) {
                int64_t pos_thread_chat = to_positive_chat_id(thread_chat_id);
                for (const auto& m : (*hist)["messages"]) {
                    if (!m.is_object()) continue;
                    int64_t mid = m.value("id", int64_t{0}) >> 20;
                    std::string text, caption, file_name, mime_type, media_kind = "text";
                    int64_t fsize = 0;
                    int width = 0, height = 0, duration = 0;
                    bool has_media = false;
                    if (m.contains("content") && m["content"].is_object()) {
                        const auto& c = m["content"];
                        std::string ctype = c.value("@type", "");
                        if (c.contains("text") && c["text"].is_object()) text = c["text"].value("text", "");
                        if (c.contains("caption") && c["caption"].is_object()) caption = c["caption"].value("text", "");
                        if (ctype == "messageDocument" && c.contains("document") && c["document"].is_object()) {
                            const auto& d = c["document"];
                            has_media = true; media_kind = "document";
                            file_name = d.value("file_name", "");
                            mime_type = d.value("mime_type", "application/octet-stream");
                            if (d.contains("document") && d["document"].is_object()) fsize = d["document"].value("size", int64_t{0});
                        } else if (ctype == "messageVideo" && c.contains("video") && c["video"].is_object()) {
                            const auto& v = c["video"];
                            has_media = true; media_kind = "video";
                            file_name = v.value("file_name", "video.mp4");
                            mime_type = v.value("mime_type", "video/mp4");
                            width = v.value("width", 0); height = v.value("height", 0); duration = v.value("duration", 0);
                            if (v.contains("video") && v["video"].is_object()) fsize = v["video"].value("size", int64_t{0});
                        } else if (ctype == "messageAudio" && c.contains("audio") && c["audio"].is_object()) {
                            const auto& a = c["audio"];
                            has_media = true; media_kind = "audio";
                            file_name = a.value("file_name", "audio.mp3");
                            mime_type = a.value("mime_type", "audio/mpeg");
                            duration = a.value("duration", 0);
                            if (a.contains("audio") && a["audio"].is_object()) fsize = a["audio"].value("size", int64_t{0});
                        } else if (ctype == "messageAnimation" && c.contains("animation") && c["animation"].is_object()) {
                            const auto& a = c["animation"];
                            has_media = true; media_kind = "animation";
                            file_name = a.value("file_name", "animation.mp4");
                            mime_type = a.value("mime_type", "video/mp4");
                            width = a.value("width", 0); height = a.value("height", 0); duration = a.value("duration", 0);
                            if (a.contains("animation") && a["animation"].is_object()) fsize = a["animation"].value("size", int64_t{0});
                        } else if (ctype == "messagePhoto" && c.contains("photo") && c["photo"].is_object()) {
                            has_media = true; media_kind = "photo";
                            file_name = "photo_" + std::to_string(mid) + ".jpg";
                            mime_type = "image/jpeg";
                            if (c["photo"].contains("sizes") && c["photo"]["sizes"].is_array() && !c["photo"]["sizes"].empty()) {
                                const auto& sz = c["photo"]["sizes"].back();
                                width = sz.value("width", 0); height = sz.value("height", 0);
                                if (sz.contains("photo") && sz["photo"].is_object()) fsize = sz["photo"].value("size", int64_t{0});
                            }
                        } else if (ctype == "messageVoiceNote" && c.contains("voice_note") && c["voice_note"].is_object()) {
                            has_media = true; media_kind = "audio";
                            file_name = "voice_" + std::to_string(mid) + ".ogg";
                            mime_type = c["voice_note"].value("mime_type", "audio/ogg");
                            duration = c["voice_note"].value("duration", 0);
                            if (c["voice_note"].contains("voice") && c["voice_note"]["voice"].is_object()) fsize = c["voice_note"]["voice"].value("size", int64_t{0});
                        }
                    }
                    if (text.empty() && !caption.empty()) text = caption;
                    if (trim_copy(text).empty() && !has_media) continue;
                    std::string sender_name = "Member";
                    if (m.contains("sender_id") && m["sender_id"].is_object()) {
                        std::string st = m["sender_id"].value("@type", "");
                        if (st == "messageSenderUser") {
                            int64_t uid = m["sender_id"].value("user_id", int64_t{0});
                            if (uid > 0) {
                                auto u = send_sync(cid, {{"@type", "getUser"}, {"user_id", uid}}, 2500);
                                if (u && u->value("@type", "") == "user") {
                                    std::string fn = u->value("first_name", "");
                                    std::string ln = u->value("last_name", "");
                                    sender_name = trim_copy(fn + (ln.empty() ? "" : (" " + ln)));
                                    if (sender_name.empty()) sender_name = "User #" + std::to_string(uid);
                                }
                            }
                        } else if (st == "messageSenderChat") {
                            int64_t scid = m["sender_id"].value("chat_id", int64_t{0});
                            auto ch = send_sync(cid, {{"@type", "getChat"}, {"chat_id", scid}}, 2500);
                            if (ch && ch->value("@type", "") == "chat") sender_name = ch->value("title", "Channel");
                        }
                    }
                    std::string stream_url = has_media ? ("/api/channel-browser/stream/" + std::to_string(pos_thread_chat) + "/" + std::to_string(mid) + "/" + (file_name.empty() ? "media.bin" : file_name)) : "";
                    std::string download_url = has_media ? (stream_url + "?d=true") : "";
                    std::string thumbnail_url = has_media ? ("/api/channel-browser/thumbnail/" + std::to_string(pos_thread_chat) + "/" + std::to_string(mid)) : "";
                    comments.push_back({
                        {"chat_id", pos_thread_chat},
                        {"td_chat_id", thread_chat_id},
                        {"message_id", mid},
                        {"sender_name", sender_name},
                        {"date", m.value("date", 0)},
                        {"edit_date", m.value("edit_date", 0)},
                        {"text", text},
                        {"caption", caption},
                        {"entities", (m.contains("content") && m["content"].contains("text") && m["content"]["text"].contains("entities"))
                                        ? m["content"]["text"]["entities"]
                                        : ((m.contains("content") && m["content"].contains("caption") && m["content"]["caption"].contains("entities"))
                                            ? m["content"]["caption"]["entities"] : json::array())},
                        {"file_name", file_name},
                        {"mime_type", mime_type},
                        {"media_kind", media_kind},
                        {"has_media", has_media},
                        {"size", fsize},
                        {"width", width},
                        {"height", height},
                        {"duration", duration},
                        {"stream_url", stream_url},
                        {"download_url", download_url},
                        {"thumbnail_url", thumbnail_url}
                    });
                }
            }
        }
        std::reverse(comments.begin(), comments.end());
        out_res = {
            {"ok", true},
            {"chat_id", to_positive_chat_id(td_chat_id)},
            {"message_id", message_id},
            {"thread_chat_id", thread_chat_id},
            {"thread_root_id", thread_root_id >> 20},
            {"total_count", std::max(total_count, static_cast<int>(comments.size()))},
            {"comments", comments}
        };
        return true;
    }

    bool userbot_post_comment(int64_t chat_id, int64_t message_id, const std::string& text, std::string& err, const json& entities = json::array()) {
        if (!cfg_.userbot_mutate) { err = "mutations disabled (set USERBOT_ENABLE_MUTATIONS=true)"; return false; }
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        int64_t td_msg_id = message_id << 20;

        int64_t target_chat = td_chat_id;
        int64_t reply_td_id = td_msg_id;
        auto thr = send_sync(cid, {
            {"@type", "getMessageThread"},
            {"chat_id", td_chat_id},
            {"message_id", td_msg_id}
        }, 6000);
        if (thr && thr->value("@type", "") == "messageThreadInfo") {
            target_chat = thr->value("chat_id", td_chat_id);
            int64_t root_id = thr->value("message_thread_id", int64_t{0});
            if (root_id > 0) reply_td_id = root_id;
        }
        json req = {
            {"@type", "sendMessage"},
            {"chat_id", target_chat},
            {"reply_to", {{"@type", "inputMessageReplyToMessage"}, {"message_id", reply_td_id}}},
            {"input_message_content", {
                {"@type", "inputMessageText"},
                {"text", make_formatted_text(text, entities)}
            }}
        };
        auto res = send_sync(cid, req, 10000);
        if (!res || res->value("@type", "") == "error") {
            err = res ? res->value("message", "sendMessage comment failed") : "comment timed out";
            return false;
        }
        return true;
    }

    bool userbot_react_message(int64_t chat_id, int64_t message_id, const std::string& emoji, std::string& err) {
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        auto res = send_sync(cid, {
            {"@type", "addMessageReaction"},
            {"chat_id", td_chat_id},
            {"message_id", message_id << 20},
            {"reaction_type", {{"@type", "reactionTypeEmoji"}, {"emoji", emoji}}},
            {"is_big", false},
            {"update_recent_reactions", true}
        }, 6000);
        if (!res || res->value("@type", "") == "error") {
            err = res ? res->value("message", "addMessageReaction failed") : "reaction timed out";
            return false;
        }
        return true;
    }

    void invalidate_items_cache() {
        std::lock_guard<std::mutex> lk(perf_cache_mu_);
        items_cache_.clear();
    }

    bool userbot_pin_message(int64_t chat_id, int64_t message_id, std::string& err,
                             bool disable_notification = true, bool only_for_self = false, bool unpin = false) {
        if (!cfg_.userbot_mutate) { err = "mutations disabled (set USERBOT_ENABLE_MUTATIONS=true)"; return false; }
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        json req;
        if (unpin) {
            req = {
                {"@type", "unpinChatMessage"},
                {"chat_id", td_chat_id},
                {"message_id", message_id << 20}
            };
        } else {
            req = {
                {"@type", "pinChatMessage"},
                {"chat_id", td_chat_id},
                {"message_id", message_id << 20},
                {"disable_notification", disable_notification},
                {"only_for_self", only_for_self}
            };
        }
        auto res = send_sync(cid, req, 6000);
        if (!res || res->value("@type", "") == "error") {
            err = res ? res->value("message", unpin ? "unpinChatMessage failed" : "pinChatMessage failed") : "pin timed out";
            return false;
        }
        invalidate_items_cache();
        hub_.broadcast_event("tg_sync", {{"kind", unpin ? "unpin" : "pin"}, {"chat_id", chat_id}, {"message_id", message_id}});
        return true;
    }

    bool userbot_delete_message(int64_t chat_id, int64_t msg_id, std::string& err, bool revoke = true) {
        return userbot_delete_messages(chat_id, {msg_id}, err, revoke);
    }

    bool userbot_delete_messages(int64_t chat_id, const std::vector<int64_t>& msg_ids, std::string& err, bool revoke = true) {
        if (!cfg_.userbot_mutate) { err = "mutations disabled (set USERBOT_ENABLE_MUTATIONS=true)"; return false; }
        if (msg_ids.empty()) { err = "no message_ids provided"; return false; }
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        json ids_arr = json::array();
        for (int64_t mid : msg_ids) ids_arr.push_back(mid << 20);
        json req = {
            {"@type", "deleteMessages"},
            {"chat_id", td_chat_id},
            {"message_ids", ids_arr},
            {"revoke", revoke}
        };
        auto res = send_sync(cid, req, 10000);
        if (!res || res->value("@type", "") == "error") {
            err = res ? res->value("message", "deleteMessages failed") : "deleteMessages timed out";
            return false;
        }
        invalidate_items_cache();
        hub_.broadcast_event("tg_sync", {{"kind", "delete"}, {"chat_id", chat_id}, {"count", msg_ids.size()}});
        return true;
    }

    bool userbot_forward_messages(int64_t from_chat_id, int64_t to_chat_id,
                                  const std::vector<int64_t>& msg_ids, bool send_copy, std::string& err) {
        if (!cfg_.userbot_mutate) { err = "mutations disabled (set USERBOT_ENABLE_MUTATIONS=true)"; return false; }
        if (msg_ids.empty()) { err = "no message_ids provided"; return false; }
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_from = resolve_td_chat_id(from_chat_id);
        int64_t td_to = resolve_td_chat_id(to_chat_id);
        json ids_arr = json::array();
        for (int64_t mid : msg_ids) ids_arr.push_back(mid << 20);
        json req = {
            {"@type", "forwardMessages"},
            {"chat_id", td_to},
            {"from_chat_id", td_from},
            {"message_ids", ids_arr},
            {"send_copy", send_copy},
            {"remove_caption", false}
        };
        auto res = send_sync(cid, req, 12000);
        if (!res || res->value("@type", "") == "error") {
            err = res ? res->value("message", "forwardMessages failed") : "forwardMessages timed out";
            return false;
        }
        invalidate_items_cache();
        hub_.broadcast_event("tg_sync", {{"kind", "forward"}, {"chat_id", to_chat_id}, {"from_chat_id", from_chat_id}});
        return true;
    }

    std::optional<FileInfo> get_chat_message_file_info(int64_t chat_id, int64_t message_id, std::string& err) {
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return std::nullopt; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        int64_t td_msg_id = message_id << 20;
        auto res = send_sync(cid, {
            {"@type", "getMessage"},
            {"chat_id", td_chat_id},
            {"message_id", td_msg_id}
        }, 10000);
        if (!res || res->value("@type", "") != "message") {
            err = res ? res->value("message", "message not found") : "getMessage timed out";
            return std::nullopt;
        }
        return extract_file_info(*res, err);
    }

    bool userbot_download_chat_photo(int64_t chat_id, std::string& out_bytes, std::string& out_mime, std::string& err) {
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        auto ch = send_sync(cid, {{"@type", "getChat"}, {"chat_id", td_chat_id}}, 4000);
        if (!ch || ch->value("@type", "") != "chat" || !ch->contains("photo") || !(*ch)["photo"].is_object()) {
            err = "no chat photo";
            return false;
        }
        const auto& photo = (*ch)["photo"];
        if (!photo.contains("small") || !photo["small"].is_object()) {
            err = "no small chat photo";
            return false;
        }
        int32_t fid = photo["small"].value("id", 0);
        if (fid <= 0) { err = "invalid photo file id"; return false; }
        auto dl = send_sync(cid, {
            {"@type", "downloadFile"},
            {"file_id", fid},
            {"priority", 24},
            {"offset", 0},
            {"limit", 0},
            {"synchronous", true}
        }, 8000);
        if (!dl || !dl->contains("local") || !(*dl)["local"].is_object()) {
            err = "chat photo download failed";
            return false;
        }
        std::string lpath = (*dl)["local"].value("path", "");
        if (lpath.empty() || !std::filesystem::exists(lpath)) {
            err = "chat photo path missing";
            return false;
        }
        std::ifstream ifs(lpath, std::ios::binary);
        if (!ifs) { err = "cannot open chat photo"; return false; }
        out_bytes.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        out_mime = "image/jpeg";
        return !out_bytes.empty();
    }

    // Issue #35: Fetch real total message count for a chat via searchChatMessages(query="", limit=1)
    bool userbot_get_chat_total_count(int64_t chat_id, int64_t& out_total, std::string& err) {
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        if (!is_chat_allowed_for_browser(td_chat_id)) { err = "chat_id is not in USERBOT_ALLOWED_CHATS"; return false; }
        {
            std::lock_guard<std::mutex> lk(perf_cache_mu_);
            auto it = chat_total_count_cache_.find(td_chat_id);
            if (it != chat_total_count_cache_.end()) {
                auto age_s = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - it->second.second).count();
                if (age_s < 30 && it->second.first > 0) {
                    out_total = it->second.first;
                    return true;
                }
            }
        }
        auto res = send_sync(cid, {
            {"@type", "searchChatMessages"},
            {"chat_id", td_chat_id},
            {"query", ""},
            {"from_message_id", 0},
            {"offset", 0},
            {"limit", 1}
        }, 8000);
        if (res && res->contains("total_count")) {
            out_total = res->value("total_count", int64_t{0});
            std::lock_guard<std::mutex> lk(perf_cache_mu_);
            chat_total_count_cache_[td_chat_id] = {out_total, std::chrono::steady_clock::now()};
            return true;
        }
        err = res ? res->value("message", "failed to query chat stats") : "searchChatMessages timed out";
        return false;
    }

    // Issue #35: Bidirectional newer pagination after jumping to pinned/tagged/searched message
    bool userbot_list_items_newer(int64_t chat_id, int64_t from_msg_id, int limit,
                                  json& out_items, std::string& err) {
        return userbot_list_items_around(chat_id, from_msg_id, limit, out_items, err, true);
    }

    // Instant jump around target_msg_id using TDLib getChatHistory(offset < 0) - 1:1 with Telegram Desktop
    bool userbot_list_items_around(int64_t chat_id, int64_t target_msg_id, int limit,
                                   json& out_items, std::string& err, bool newer_only = false) {
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        int64_t pos_id = to_positive_chat_id(td_chat_id);
        if (!is_chat_allowed_for_browser(td_chat_id)) { err = "chat_id is not in USERBOT_ALLOWED_CHATS"; return false; }
        limit = std::clamp(limit, 10, 80);
        int half = std::max(5, limit / 2);
        int64_t target_td_mid = target_msg_id << 20;

        json msgs_arr = json::array();
        auto res = send_sync(cid, {
            {"@type", "getChatHistory"},
            {"chat_id", td_chat_id},
            {"from_message_id", target_td_mid},
            {"offset", newer_only ? -limit : -half},
            {"limit", limit},
            {"only_local", false}
        }, 12000);
        if (res && res->contains("messages") && (*res)["messages"].is_array()) {
            msgs_arr = (*res)["messages"];
        }
        if (newer_only) {
            json filtered = json::array();
            for (const auto& m : msgs_arr) {
                if (m.is_object() && (m.value("id", int64_t{0}) >> 20) > target_msg_id) {
                    filtered.push_back(m);
                }
            }
            msgs_arr = std::move(filtered);
        } else {
            // Guarantee target message itself is present even if getChatHistory window shifted
            bool has_target = false;
            for (const auto& m : msgs_arr) {
                if (m.is_object() && (m.value("id", int64_t{0}) >> 20) == target_msg_id) {
                    has_target = true;
                    break;
                }
            }
            if (!has_target) {
                auto gm = send_sync(cid, {
                    {"@type", "getMessage"},
                    {"chat_id", td_chat_id},
                    {"message_id", target_td_mid}
                }, 6000);
                if (gm && gm->value("@type", "") == "message") {
                    msgs_arr.push_back(*gm);
                }
            }
            // Also fetch older messages right below target if window was thin
            if (msgs_arr.size() < 10) {
                auto older = send_sync(cid, {
                    {"@type", "getChatHistory"},
                    {"chat_id", td_chat_id},
                    {"from_message_id", target_td_mid},
                    {"offset", 0},
                    {"limit", half},
                    {"only_local", false}
                }, 8000);
                if (older && older->contains("messages") && (*older)["messages"].is_array()) {
                    for (const auto& m : (*older)["messages"]) msgs_arr.push_back(m);
                }
            }
        }

        out_items = json::array();
        std::set<int64_t> seen_msg_ids;
        for (const auto& m : msgs_arr) {
            if (!m.is_object()) continue;
            if (m.contains("sending_state") && m["sending_state"].is_object()) continue;
            int64_t td_mid = m.value("id", int64_t{0});
            if (td_mid <= 0) continue;
            int64_t msg_id = td_mid >> 20;
            if (!seen_msg_ids.insert(msg_id).second) continue;

            int date_unix = m.value("date", 0);
            int edit_date = m.value("edit_date", 0);
            int views = 0, reply_count = 0;
            json reactions_arr = json::array();
            if (m.contains("interaction_info") && m["interaction_info"].is_object()) {
                const auto& ii = m["interaction_info"];
                views = ii.value("view_count", 0);
                if (ii.contains("reply_info") && ii["reply_info"].is_object()) {
                    reply_count = ii["reply_info"].value("reply_count", 0);
                }
                if (ii.contains("reactions") && ii["reactions"].is_object() &&
                    ii["reactions"].contains("reactions") && ii["reactions"]["reactions"].is_array()) {
                    for (const auto& rx : ii["reactions"]["reactions"]) {
                        if (!rx.is_object()) continue;
                        int cnt = rx.value("total_count", 0);
                        std::string em;
                        if (rx.contains("type") && rx["type"].is_object() &&
                            rx["type"].value("@type", "") == "reactionTypeEmoji") {
                            em = rx["type"].value("emoji", "");
                        }
                        if (!em.empty() && cnt > 0) reactions_arr.push_back({{"emoji", em}, {"count", cnt}});
                    }
                }
            }
            bool can_comment = m.value("can_get_message_thread", false) || reply_count > 0;
            int64_t reply_to_mid = 0;
            if (m.contains("reply_to") && m["reply_to"].is_object()) {
                int64_t rtd = m["reply_to"].value("message_id", int64_t{0});
                if (rtd > 0) reply_to_mid = rtd >> 20;
            }
            std::string text;
            json entities = json::array();
            json rich_message_obj = json(nullptr);
            int duration = 0, media_w = 0, media_h = 0, thumb_w = 0, thumb_h = 0;
            if (m.contains("content") && m["content"].is_object()) {
                const auto& c = m["content"];
                const json* ft = nullptr;
                if (c.contains("text") && c["text"].is_object()) ft = &c["text"];
                else if (c.contains("caption") && c["caption"].is_object()) ft = &c["caption"];
                else if (c.contains("list") && c["list"].is_object() && c["list"].contains("title") && c["list"]["title"].is_object()) ft = &c["list"]["title"];
                else if (c.contains("checklist") && c["checklist"].is_object() && c["checklist"].contains("title") && c["checklist"]["title"].is_object()) ft = &c["checklist"]["title"];
                else if (c.contains("poll") && c["poll"].is_object() && c["poll"].contains("question") && c["poll"]["question"].is_object()) ft = &c["poll"]["question"];
                if (ft) {
                    text = ft->value("text", "");
                    if (ft->contains("entities") && (*ft)["entities"].is_array()) {
                        for (const auto& e : (*ft)["entities"]) {
                            if (!e.is_object() || !e.contains("type")) continue;
                            json ej = {
                                {"offset", e.value("offset", 0)},
                                {"length", e.value("length", 0)},
                                {"type", e["type"].value("@type", "")}
                            };
                            if (e["type"].contains("url")) ej["url"] = e["type"].value("url", "");
                            entities.push_back(std::move(ej));
                        }
                    }
                }
                std::string ct = c.value("@type", "");
                if (ct == "messageRichMessage" && c.contains("message") && c["message"].is_object()) {
                    rich_message_obj = c["message"];
                    if (text.empty()) text = extract_rich_message_full_text(c["message"]);
                }
                auto read_thumb_dims = [&](const json& obj) {
                    if (obj.contains("thumbnail") && obj["thumbnail"].is_object()) {
                        thumb_w = obj["thumbnail"].value("width", 0);
                        thumb_h = obj["thumbnail"].value("height", 0);
                    }
                };
                if (ct == "messageVideo" && c.contains("video")) {
                    duration = c["video"].value("duration", 0);
                    media_w = c["video"].value("width", 0);
                    media_h = c["video"].value("height", 0);
                    read_thumb_dims(c["video"]);
                } else if (ct == "messageDocument" && c.contains("document")) {
                    read_thumb_dims(c["document"]);
                } else if (ct == "messageAnimation" && c.contains("animation")) {
                    duration = c["animation"].value("duration", 0);
                    media_w = c["animation"].value("width", 0);
                    media_h = c["animation"].value("height", 0);
                    read_thumb_dims(c["animation"]);
                } else if (ct == "messageAudio" && c.contains("audio")) {
                    duration = c["audio"].value("duration", 0);
                } else if (ct == "messagePhoto" && c.contains("photo") && c["photo"].contains("sizes")) {
                    const auto& sz = c["photo"]["sizes"];
                    if (sz.is_array() && !sz.empty()) {
                        thumb_w = sz.back().value("width", 0);
                        thumb_h = sz.back().value("height", 0);
                        media_w = thumb_w;
                        media_h = thumb_h;
                    }
                }
            }
            std::string ferr;
            auto fi = extract_file_info(m, ferr);
            if (trim_copy(text).empty() && !fi.has_value() && rich_message_obj.is_null() && msg_id != target_msg_id) continue;
            json item = {
                {"message_id", msg_id},
                {"chat_id", pos_id},
                {"date_unix", date_unix},
                {"edit_date", edit_date},
                {"views", views},
                {"reply_count", reply_count},
                {"can_comment", can_comment},
                {"reactions", reactions_arr},
                {"reply_to_message_id", reply_to_mid},
                {"is_outgoing", m.value("is_outgoing", false)},
                {"is_pinned", m.value("is_pinned", false)},
                {"media_album_id", m.contains("media_album_id") ? (m["media_album_id"].is_string() ? m["media_album_id"].get<std::string>() : std::to_string(m.value("media_album_id", int64_t{0}))) : "0"},
                {"text", text},
                {"entities", entities},
                {"has_media", fi.has_value()}
            };
            if (!rich_message_obj.is_null()) item["rich_message"] = rich_message_obj;
            if (fi) {
                item["file_name"] = fi->file_name;
                item["mime_type"] = fi->mime_type;
                item["file_size"] = fi->file_size;
                if (duration > 0) item["duration"] = duration;
                if (media_w > 0) item["media_width"] = media_w;
                if (media_h > 0) item["media_height"] = media_h;
                if (thumb_w > 0) item["thumbnail_width"] = thumb_w;
                if (thumb_h > 0) item["thumbnail_height"] = thumb_h;
                item["has_thumbnail"] = (thumb_w > 0 && thumb_h > 0) || (m.contains("content") && m["content"].is_object() && m["content"].value("@type", "") == "messagePhoto");
                item["stream_url"] = "/api/channel-browser/stream/" + std::to_string(pos_id) + "/" + std::to_string(msg_id) + "/" + fi->file_name;
                item["download_url"] = "/api/channel-browser/download/" + std::to_string(pos_id) + "/" + std::to_string(msg_id) + "/" + fi->file_name;
                item["thumbnail_url"] = "/api/channel-browser/thumbnail/" + std::to_string(pos_id) + "/" + std::to_string(msg_id);
            }
            out_items.push_back(std::move(item));
        }
        return true;
    }

    bool userbot_get_pinned_message(int64_t chat_id, json& out_pin, std::string& err) {
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        std::optional<json> pin_msg;

        // 1. Prefer TDLib's getChatPinnedMessage (1:1 with Telegram Desktop's PinnedTracker)
        auto direct = send_sync(cid, {
            {"@type", "getChatPinnedMessage"},
            {"chat_id", td_chat_id}
        }, 4000);
        if (direct && direct->value("@type", "") == "message") {
            pin_msg = direct;
        }

        // 2. Fallback to searchChatMessages(searchMessagesFilterPinned)
        if (!pin_msg) {
            auto res = send_sync(cid, {
                {"@type", "searchChatMessages"},
                {"chat_id", td_chat_id},
                {"query", ""},
                {"from_message_id", 0},
                {"offset", 0},
                {"limit", 1},
                {"filter", {{"@type", "searchMessagesFilterPinned"}}}
            }, 4000);
            if (res && res->contains("messages") && (*res)["messages"].is_array() && !(*res)["messages"].empty()) {
                pin_msg = (*res)["messages"][0];
            }
        }

        if (!pin_msg || !pin_msg->is_object()) {
            out_pin = {{"has_pinned", false}};
            return true;
        }

        // If TDLib returned a messagePinMessage service stub, dereference its target message_id via getMessage
        if (pin_msg->contains("content") && (*pin_msg)["content"].is_object() &&
            (*pin_msg)["content"].value("@type", "") == "messagePinMessage") {
            int64_t target_td_mid = (*pin_msg)["content"].value("message_id", int64_t{0});
            if (target_td_mid > 0) {
                auto deref = send_sync(cid, {
                    {"@type", "getMessage"},
                    {"chat_id", td_chat_id},
                    {"message_id", target_td_mid}
                }, 4000);
                if (deref && deref->value("@type", "") == "message") {
                    pin_msg = deref;
                }
            }
        }

        const auto& m = *pin_msg;
        int64_t mid = m.value("id", int64_t{0}) >> 20;
        std::string preview;
        std::string content_type;
        json entities = json::array();

        auto extract_ft = [&](const json& ft) {
            if (ft.is_string()) {
                std::string t = ft.get<std::string>();
                if (!t.empty()) preview = t;
                return;
            }
            if (!ft.is_object()) return;
            std::string t = ft.value("text", "");
            if (!t.empty()) {
                preview = t;
                if (ft.contains("entities") && ft["entities"].is_array()) {
                    for (const auto& e : ft["entities"]) {
                        if (!e.is_object() || !e.contains("type")) continue;
                        json ej = {
                            {"offset", e.value("offset", 0)},
                            {"length", e.value("length", 0)},
                            {"type", e["type"].value("@type", "")}
                        };
                        if (e["type"].contains("url")) ej["url"] = e["type"].value("url", "");
                        entities.push_back(std::move(ej));
                    }
                }
            }
        };

        json rich_caption = json(nullptr);
        bool has_table = false;
        // Recursive fallback walker for any TDLib MessageContent schema (objects AND arrays: RichMessage blocks, RichText, checklists, etc.)
        std::function<void(const json&, int)> walk_for_text = [&](const json& node, int depth) {
            if (!preview.empty() || depth > 8) return;
            if (node.is_array()) {
                for (const auto& el : node) {
                    walk_for_text(el, depth + 1);
                    if (!preview.empty()) return;
                }
                return;
            }
            if (!node.is_object()) return;
            std::string nt = node.value("@type", "");
            if (nt == "formattedText") {
                extract_ft(node);
                if (!preview.empty()) return;
            }
            if (nt.rfind("richText", 0) == 0) {
                std::string s = extract_rich_text_plain(node);
                if (!s.empty()) { preview = s; return; }
            }
            for (const char* k : {"text", "title", "caption", "question", "file_name"}) {
                if (node.contains(k)) {
                    if (node[k].is_object()) {
                        std::string kt = node[k].value("@type", "");
                        if (kt.rfind("richText", 0) == 0) {
                            std::string s = extract_rich_text_plain(node[k]);
                            if (!s.empty()) preview = s;
                        } else {
                            extract_ft(node[k]);
                        }
                    } else if (node[k].is_string() && !node[k].get<std::string>().empty()) {
                        preview = node[k].get<std::string>();
                    }
                    if (!preview.empty()) return;
                }
            }
            for (auto it = node.begin(); it != node.end(); ++it) {
                if (it.value().is_object() || it.value().is_array()) {
                    walk_for_text(it.value(), depth + 1);
                    if (!preview.empty()) return;
                }
            }
        };

        if (m.contains("content") && m["content"].is_object()) {
            const auto& c = m["content"];
            content_type = c.value("@type", "");
            if (content_type == "messageRichMessage" && c.contains("message") && c["message"].is_object()) {
                preview = extract_rich_message_preview(c["message"], rich_caption, has_table);
            }
            if (preview.empty() && c.contains("text")) extract_ft(c["text"]);
            if (preview.empty() && c.contains("caption")) extract_ft(c["caption"]);
            // TDLib messageChecklist uses "list": { "title": formattedText }
            if (preview.empty() && c.contains("list") && c["list"].is_object()) {
                if (c["list"].contains("title")) extract_ft(c["list"]["title"]);
            }
            if (preview.empty() && c.contains("checklist") && c["checklist"].is_object()) {
                if (c["checklist"].contains("title")) extract_ft(c["checklist"]["title"]);
            }
            if (preview.empty() && c.contains("poll") && c["poll"].is_object()) {
                if (c["poll"].contains("question")) extract_ft(c["poll"]["question"]);
            }
            if (preview.empty() && c.contains("link_preview") && c["link_preview"].is_object()) {
                preview = c["link_preview"].value("title", "");
            }
            if (preview.empty() && c.contains("web_page") && c["web_page"].is_object()) {
                preview = c["web_page"].value("title", "");
            }
            if (preview.empty() && c.contains("document") && c["document"].is_object()) {
                preview = c["document"].value("file_name", "");
            }
            if (preview.empty() && c.contains("video") && c["video"].is_object()) {
                preview = c["video"].value("file_name", "");
            }
            if (preview.empty() && c.contains("audio") && c["audio"].is_object()) {
                preview = c["audio"].value("title", "");
                if (preview.empty()) preview = c["audio"].value("file_name", "");
            }
            if (preview.empty()) {
                walk_for_text(c, 0);
            }
            if (preview.empty()) {
                if (content_type == "messagePhoto") preview = "Photo";
                else if (content_type == "messageVideo") preview = "Video";
                else if (content_type == "messageDocument") preview = "Document";
                else if (content_type == "messageAnimation") preview = "GIF";
                else preview = "Message #" + std::to_string(mid);
            }
        }
        // Collapse newlines to spaces for the single-line pinned banner while keeping first line readable
        for (char& ch : preview) { if (ch == '\r' || ch == '\n') ch = ' '; }
        if (preview.size() > 200) preview = preview.substr(0, 197) + "...";
        out_pin = {
            {"has_pinned", true},
            {"message_id", mid},
            {"chat_id", to_positive_chat_id(td_chat_id)},
            {"content_type", content_type},
            {"text", preview},
            {"has_table", has_table},
            {"rich_caption", rich_caption},
            {"entities", entities},
            {"date_unix", m.value("date", 0)}
        };
        return true;
    }

    bool userbot_download_thumbnail(int64_t chat_id, int64_t message_id,
                                    std::string& out_bytes, std::string& out_mime, std::string& err) {
        std::string tkey = std::to_string(chat_id) + ":" + std::to_string(message_id);
        {
            std::lock_guard<std::mutex> lk(perf_cache_mu_);
            auto it = thumb_cache_.find(tkey);
            if (it != thumb_cache_.end()) {
                out_bytes = it->second.bytes;
                out_mime = it->second.mime;
                return true;
            }
        }
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        auto msg = send_sync(cid, {
            {"@type", "getMessage"},
            {"chat_id", td_chat_id},
            {"message_id", message_id << 20}
        }, 8000);
        if (!msg || msg->value("@type", "") != "message" || !msg->contains("content")) {
            err = "message not found";
            return false;
        }
        const auto& c = (*msg)["content"];
        std::string ct = c.value("@type", "");
        int thumb_file_id = 0;
        out_mime = "image/jpeg";
        auto pick_thumb = [&](const json& obj) {
            if (obj.contains("thumbnail") && obj["thumbnail"].is_object() &&
                obj["thumbnail"].contains("file") && obj["thumbnail"]["file"].is_object()) {
                thumb_file_id = obj["thumbnail"]["file"].value("id", 0);
            }
        };
        if (ct == "messageVideo" && c.contains("video")) pick_thumb(c["video"]);
        else if (ct == "messageDocument" && c.contains("document")) pick_thumb(c["document"]);
        else if (ct == "messageAnimation" && c.contains("animation")) pick_thumb(c["animation"]);
        else if (ct == "messagePhoto" && c.contains("photo") && c["photo"].contains("sizes")) {
            const auto& sz = c["photo"]["sizes"];
            if (sz.is_array() && !sz.empty()) {
                const auto& mid = sz.back();
                if (mid.contains("photo") && mid["photo"].is_object()) {
                    thumb_file_id = mid["photo"].value("id", 0);
                }
            }
        }
        if (thumb_file_id <= 0) { err = "no thumbnail"; return false; }
        auto dl = send_sync(cid, {
            {"@type", "downloadFile"},
            {"file_id", thumb_file_id},
            {"priority", 16},
            {"offset", 0},
            {"limit", 0},
            {"synchronous", true}
        }, 8000);
        if (!dl || !dl->contains("local")) { err = "thumbnail download failed"; return false; }
        std::string lpath = (*dl)["local"].value("path", "");
        if (lpath.empty()) { err = "thumbnail path empty"; return false; }
        std::ifstream ifs(lpath, std::ios::binary);
        if (!ifs) { err = "cannot read thumbnail file"; return false; }
        out_bytes.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        if (out_bytes.size() >= 4 && static_cast<unsigned char>(out_bytes[0]) == 0x89 &&
            out_bytes[1] == 'P' && out_bytes[2] == 'N' && out_bytes[3] == 'G') {
            out_mime = "image/png";
        } else if (out_bytes.size() >= 12 && out_bytes.compare(0, 4, "RIFF") == 0 &&
                   out_bytes.compare(8, 4, "WEBP") == 0) {
            out_mime = "image/webp";
        }
        return !out_bytes.empty();
    }

    // Per-File-Serialized Range Streamer with Non-Blocking Lookahead Prefetch (v4.17.0)
    // Fixes concurrent MP4 Range livelock (header + EOF moov atom fighting over TDLib's single active
    // downloadFile window per file_id) by serializing per-chunk TDLib downloadFile+read under a per-file_id
    // mutex and releasing the lock BEFORE sink() writes to the HTTP socket.
    bool stream_browser_range(int64_t chat_id, int64_t message_id, int64_t start, int64_t end,
                              const std::atomic<bool>& cancelled,
                              const std::function<bool(const char*, size_t)>& sink,
                              std::string& err) {
        int cid = browser_client_id();
        // v4.42.0 Fix: NEVER hijack the shared userbot client's upload proxy while uploads are active!
        // Switching TDLib's active proxy tears down all in-flight upload TCP sockets and reroutes GBs over the download adapter.
        if (cid >= 0 && download_proxy_.is_running() && active_upload_slots_.load(std::memory_order_relaxed) == 0) {
            activate_role_proxy_on_client(cid, "download");
        }
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        auto fi = get_chat_message_file_info(chat_id, message_id, err);
        if (!fi || fi->td_file_id <= 0) return false;

        auto rs = cfg_.get_runtime();
        int64_t chunk_sz = static_cast<int64_t>(normalize_chunk_size_kb(rs.stream_chunk_size_kb)) * 1024;
        int64_t prefetch_mult = std::clamp(rs.stream_prefetch_chunks, 4, 16);
        // v4.37.0 Bandwidth Saturation Fix: Continuous sliding lookahead window (16-64 MB) so TDLib keeps parallel CDN connections saturated on 400 Mbps links
        int64_t lookahead_sz = std::clamp(chunk_sz * std::max<int64_t>(prefetch_mult, 16),
                                          int64_t{16 * 1024 * 1024}, int64_t{64 * 1024 * 1024});

        struct StreamTrackGuard {
            TdEngine* self;
            int fid;
            ~StreamTrackGuard() {
                auto now = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                std::lock_guard<std::mutex> lk(self->stream_cache_mu_);
                auto it = self->stream_cache_map_.find(fid);
                if (it != self->stream_cache_map_.end()) {
                    it->second.active_readers = std::max(0, it->second.active_readers - 1);
                    it->second.last_access_sec = now;
                }
            }
        };
        {
            auto now = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            std::lock_guard<std::mutex> lk(stream_cache_mu_);
            auto& entry = stream_cache_map_[fi->td_file_id];
            entry.file_id = fi->td_file_id;
            entry.file_name = fi->file_name;
            entry.last_access_sec = now;
            entry.active_readers += 1;
        }
        StreamTrackGuard stream_guard{this, fi->td_file_id};

        int64_t pos = start;
        std::string cached_local_path = fi->local_path;
        std::string open_local_path;
        std::ifstream cached_stream;
        auto file_mu = get_file_download_mutex(fi->td_file_id);

        auto read_chunk_bytes = [&](int64_t offset, int64_t count, std::string& out) -> bool {
            out.clear();
            if (!cached_local_path.empty()) {
                if (open_local_path != cached_local_path || !cached_stream.is_open()) {
                    cached_stream.close();
                    cached_stream.clear();
                    cached_stream.open(cached_local_path, std::ios::binary);
                    open_local_path = cached_stream.is_open() ? cached_local_path : "";
                }
                if (cached_stream.is_open()) {
                    cached_stream.clear();
                    cached_stream.seekg(offset);
                    if (cached_stream.good()) {
                        out.resize(static_cast<size_t>(count));
                        cached_stream.read(out.data(), count);
                        auto got = cached_stream.gcount();
                        if (got > 0) {
                            out.resize(static_cast<size_t>(got));
                            return true;
                        }
                    }
                }
            }
            auto rd = send_sync(cid, {
                {"@type", "readFilePart"},
                {"file_id", fi->td_file_id},
                {"offset", offset},
                {"count", count}
            }, 10000, &cancelled);
            if (rd && rd->value("@type", "") == "data" && rd->contains("data")) {
                out = base64_decode(rd->value("data", ""));
                return !out.empty();
            }
            return false;
        };

        auto get_prefix_ready = [&](int64_t offset) -> int64_t {
            auto pfx = send_sync(cid, {
                {"@type", "getFileDownloadedPrefixSize"},
                {"file_id", fi->td_file_id},
                {"offset", offset}
            }, 4000, &cancelled);
            if (pfx && pfx->value("@type", "") == "fileDownloadedPrefixSize") {
                return pfx->contains("size") ? pfx->value("size", int64_t{0}) : pfx->value("count", int64_t{0});
            }
            return 0;
        };

        hub_.io_trace("STREAM", "stream_start", fi->file_name, (end - start + 1),
                      {{"chat_id", chat_id}, {"message_id", message_id}, {"file_id", fi->td_file_id}, {"start", start}, {"end", end}});

        int64_t active_win_end = -1;
        int64_t bytes_sent = 0;
        std::string end_reason = "eof";

        auto ensure_sliding_window = [&](int64_t from_pos, bool force_nudge) {
            if (cancelled.load(std::memory_order_relaxed) || from_pos > end) return;
            int64_t remaining = (end - from_pos) + 1;
            int64_t win = std::min(lookahead_sz, remaining);
            int64_t desired_end = from_pos + win;
            if (!force_nudge && active_win_end >= from_pos + std::min<int64_t>(lookahead_sz / 2, remaining)) {
                return;
            }
            std::lock_guard<std::mutex> file_lk(*file_mu);
            if (cancelled.load(std::memory_order_relaxed)) return;
            auto dl = send_sync(cid, {
                {"@type", "downloadFile"},
                {"file_id", fi->td_file_id},
                {"priority", 32},
                {"offset", from_pos},
                {"limit", win},
                {"synchronous", false}
            }, 4000, &cancelled);
            if (dl && dl->value("@type", "") == "file" && dl->contains("local")) {
                std::string lp = (*dl)["local"].value("path", "");
                if (!lp.empty()) cached_local_path = lp;
            }
            active_win_end = desired_end;
        };

        auto emit_stream_end = [&]() {
            hub_.io_trace("STREAM", "stream_end", fi->file_name, bytes_sent,
                          {{"chat_id", chat_id}, {"message_id", message_id}, {"file_id", fi->td_file_id},
                           {"start", start}, {"end", end}, {"final_pos", pos}, {"reason", end_reason}});
        };

        constexpr int64_t kMinServeBytes = 65536; // Serve immediately once >= 64 KB is ready

        while (pos <= end && !cancelled.load(std::memory_order_relaxed)) {
            int64_t remaining = (end - pos) + 1;
            int64_t lim = std::min(chunk_sz, remaining);
            int64_t min_needed = std::min(kMinServeBytes, remaining);

            // Keep TDLib's large sliding lookahead window continuously fed without ever shrinking it to 1 MB
            ensure_sliding_window(pos, false);

            int64_t ready = get_prefix_ready(pos);
            if (ready < min_needed && !cancelled.load(std::memory_order_relaxed)) {
                // Wait smoothly for the active sliding window to deliver >= 64 KB (up to 35s stall tolerance)
                auto wait_t0 = std::chrono::steady_clock::now();
                auto last_nudge = wait_t0;
                while (ready < min_needed && !cancelled.load(std::memory_order_relaxed)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(40));
                    ready = get_prefix_ready(pos);
                    if (ready >= min_needed) break;
                    auto now_tp = std::chrono::steady_clock::now();
                    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now_tp - wait_t0).count();
                    if (elapsed_ms >= 35000) {
                        end_reason = "stall_timeout";
                        break;
                    }
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(now_tp - last_nudge).count() >= 8000) {
                        ensure_sliding_window(pos, true);
                        last_nudge = now_tp;
                    }
                }
            }

            if (cancelled.load(std::memory_order_relaxed)) {
                end_reason = "cancelled";
                emit_stream_end();
                return false;
            }
            if (ready <= 0) {
                err = "browser stream stalled waiting for TDLib download";
                if (end_reason == "eof") end_reason = "stall_timeout";
                emit_stream_end();
                return false;
            }

            int64_t to_read = std::min(lim, ready);
            std::string chunk_buf;
            bool ok = read_chunk_bytes(pos, to_read, chunk_buf);
            if (!ok || chunk_buf.empty()) {
                // Refresh cached_local_path once via getFile in case TDLib finalized/moved the partial file
                auto gf = send_sync(cid, {{"@type", "getFile"}, {"file_id", fi->td_file_id}}, 4000, &cancelled);
                if (gf && gf->value("@type", "") == "file" && gf->contains("local")) {
                    std::string lp = (*gf)["local"].value("path", "");
                    if (!lp.empty()) cached_local_path = lp;
                }
                ok = read_chunk_bytes(pos, to_read, chunk_buf);
            }
            if (!ok || chunk_buf.empty()) {
                err = "browser stream chunk read failed";
                end_reason = "read_error";
                emit_stream_end();
                return false;
            }

            if (!sink(chunk_buf.data(), chunk_buf.size())) {
                end_reason = "client_closed";
                emit_stream_end();
                return false;
            }
            pos += static_cast<int64_t>(chunk_buf.size());
            bytes_sent += static_cast<int64_t>(chunk_buf.size());
        }
        if (cancelled.load(std::memory_order_relaxed)) end_reason = "cancelled";
        emit_stream_end();
        return true;
    }

    // =========================================================================
    // C++23 FIFO Upload Queue Manager (Live Progress + Cancel + TDLib Upload)
    // =========================================================================
    json single_proxy_json(const LocalAdapterSocks5Proxy& px, const std::string& role) const {
        auto bi = px.bound_interface();
        RoleProxyStatus st;
        {
            std::lock_guard<std::mutex> lk(proxy_status_mu_);
            if (auto it = role_proxy_status_.find(role); it != role_proxy_status_.end()) st = it->second;
        }
        return json{
            {"role", role},
            {"active", px.is_running()},
            {"td_result", st.td_result},
            {"td_error", st.td_error},
            {"proxy_id", st.proxy_id},
            {"port", px.port()},
            {"adapter_id", bi.id},
            {"adapter_name", bi.name},
            {"adapter_ipv4", bi.ipv4},
            {"routed_connections", px.routed_connections()},
            {"active_connections", px.active_connections()},
            {"bytes_tx", px.bytes_tx()},
            {"bytes_rx", px.bytes_rx()},
            {"recent_targets", px.recent_targets()}
        };
    }

    json adapter_proxies_status_json() const {
        return json{
            {"upload", single_proxy_json(upload_proxy_, "upload")},
            {"download", single_proxy_json(download_proxy_, "download")}
        };
    }

    json adapter_proxy_status_json() const {
        if (download_proxy_.is_running()) return single_proxy_json(download_proxy_, "download");
        if (upload_proxy_.is_running()) return single_proxy_json(upload_proxy_, "upload");
        return single_proxy_json(download_proxy_, "download");
    }

    void activate_role_proxy_on_client(int cid, const std::string& role) {
        if (cid < 0 || !lib_.is_loaded()) return;
        int target_pid = 0;
        std::string resolved_role = role;
        {
            std::lock_guard<std::mutex> lk(proxy_status_mu_);
            auto cit = client_role_proxy_ids_.find(cid);
            if (cit != client_role_proxy_ids_.end()) {
                if (auto rit = cit->second.find(role); rit != cit->second.end() && rit->second > 0) {
                    target_pid = rit->second;
                } else if (auto dit = cit->second.find("download"); dit != cit->second.end() && dit->second > 0) {
                    target_pid = dit->second;
                    resolved_role = "download";
                }
            }
        }
        if (target_pid > 0) {
            {
                std::lock_guard<std::mutex> lk(proxy_status_mu_);
                auto ait = active_proxy_id_per_client_.find(cid);
                if (ait != active_proxy_id_per_client_.end() && ait->second == target_pid) {
                    return; // Already active on this proxy — zero-cost no-op (prevents connection resets!)
                }
                active_proxy_id_per_client_[cid] = target_pid;
            }
            send_sync(cid, {{"@type", "enableProxy"}, {"proxy_id", target_pid}}, 4000);
            hub_.io_trace("CONFIG", "tdlib_proxy_switch", resolved_role, 0,
                          {{"client_id", cid}, {"requested_role", role}, {"resolved_role", resolved_role}, {"proxy_id", target_pid}});
        }
    }

    void apply_network_adapter_routing() {
        auto rs = cfg_.get_runtime();
        auto scanned = apply_priority_order(scan_network_interfaces(), rs.net_iface_priority);
        hub_.io_trace("NET", "net_iface_scan", "apply_network_adapter_routing", static_cast<int64_t>(scanned.size()),
                      {{"iface_count", scanned.size()}, {"pref_upload", rs.net_iface_upload},
                       {"pref_download", rs.net_iface_download}});

        auto find_iface = [&](const std::string& pref, const std::string& fallback_pref) -> const NetworkInterfaceInfo* {
            std::string p = pref;
            if (p.empty() || p == "auto") p = fallback_pref;
            if (p.empty() || p == "auto") return nullptr;
            for (const auto& iface : scanned) {
                if ((iface.id == p || iface.name == p) && !iface.ipv4.empty()) return &iface;
            }
            return nullptr;
        };

        const NetworkInterfaceInfo* up_chosen = find_iface(rs.net_iface_upload, "auto");
        const NetworkInterfaceInfo* dl_chosen = find_iface(rs.net_iface_download, "auto");

        auto log_fn = [this](const std::string& lv, const std::string& m) { hub_.log(lv, m); };

        auto start_or_stop = [&](LocalAdapterSocks5Proxy& px, const NetworkInterfaceInfo* chosen, const std::string& role) {
            if (!chosen || chosen->ipv4.empty()) {
                px.stop();
                std::lock_guard<std::mutex> lk(proxy_status_mu_);
                role_proxy_status_[role] = RoleProxyStatus{};
                return;
            }
            px.set_trace_callback([this, role](const std::string& dir, const std::string& ep, int64_t bytes,
                                               const std::string& ad, const std::string& bip,
                                               int64_t txb, int64_t rxb, const std::string& det) {
                hub_.io_trace("PROXY_" + dir, "adapter_proxy", ep, bytes,
                              {{"role", role}, {"adapter", ad}, {"bind_ip", bip},
                               {"tx_bytes", txb}, {"rx_bytes", rxb}, {"detail", det}});
            });
            if (!px.start(*chosen, log_fn)) {
                hub_.log("ERROR", "Failed to start local " + role + " SOCKS5 proxy for '" + chosen->name + "' (" + chosen->ipv4 + ")");
            } else {
                hub_.log("INFO", "Role [" + role + "] SOCKS5 relay active on 127.0.0.1:" + std::to_string(px.port()) +
                                 " -> '" + chosen->name + "' (" + chosen->ipv4 + ")");
            }
        };

        start_or_stop(upload_proxy_, up_chosen, "upload");
        start_or_stop(download_proxy_, dl_chosen, "download");

        // Collect all active TDLib client IDs (userbot + all bot workers)
        std::vector<int> cids;
        {
            std::lock_guard<std::mutex> lk(userbot_mu_);
            if (userbot_client_id_ >= 0) {
                cids.push_back(userbot_client_id_);
            }
        }
        {
            std::lock_guard<std::mutex> lk(clients_mu_);
            for (const auto& kv : clients_by_td_id_) {
                if (kv.first >= 0 && std::find(cids.begin(), cids.end(), kv.first) == cids.end()) {
                    cids.push_back(kv.first);
                }
            }
        }

        const bool any_active = upload_proxy_.is_running() || download_proxy_.is_running();
        if (!any_active) {
            for (int cid : cids) {
                if (lib_.is_loaded()) lib_.send(cid, json{{"@type", "disableProxy"}}.dump());
            }
            {
                std::lock_guard<std::mutex> lk(proxy_status_mu_);
                client_role_proxy_ids_.clear();
                active_proxy_id_per_client_.clear();
            }
            hub_.log("INFO", "Network routing set to OS default (auto); all local adapter SOCKS5 proxies disabled.");
            return;
        }

        auto register_proxy_on_client = [&](int cid, LocalAdapterSocks5Proxy& px, const std::string& role, bool enable_now) -> int {
            if (!px.is_running() || px.port() == 0 || !lib_.is_loaded()) return 0;
            uint16_t pport = px.port();
            // Issue #30: Clean up stale local loopback proxies from previous restarts so TDLib's proxy table never grows unbounded
            if (auto existing = send_sync(cid, {{"@type", "getProxies"}}, 3000);
                existing && existing->contains("proxies") && (*existing)["proxies"].is_array()) {
                for (const auto& ep : (*existing)["proxies"]) {
                    if (!ep.is_object()) continue;
                    int eid = ep.value("id", 0);
                    std::string esrv = ep.value("server", "");
                    int eport = ep.value("port", 0);
                    if (esrv.empty() && ep.contains("proxy") && ep["proxy"].is_object()) {
                        esrv = ep["proxy"].value("server", "");
                        eport = ep["proxy"].value("port", 0);
                    }
                    if (eid > 0 && esrv == "127.0.0.1" && eport != static_cast<int>(pport) && !ep.value("is_enabled", false)) {
                        send_sync(cid, {{"@type", "removeProxy"}, {"proxy_id", eid}}, 2000);
                    }
                }
            }
            auto res = send_sync(cid, {
                {"@type", "addProxy"},
                {"proxy", {
                    {"@type", "proxy"},
                    {"server", "127.0.0.1"},
                    {"port", static_cast<int>(pport)},
                    {"type", {{"@type", "proxyTypeSocks5"}, {"username", ""}, {"password", ""}}}
                }},
                {"enable", enable_now}
            }, 6000);
            if (!res || res->value("@type", "") == "error") {
                res = send_sync(cid, {
                    {"@type", "addProxy"},
                    {"server", "127.0.0.1"},
                    {"port", static_cast<int>(pport)},
                    {"enable", enable_now},
                    {"type", {{"@type", "proxyTypeSocks5"}, {"username", ""}, {"password", ""}}}
                }, 6000);
            }
            std::string td_type = res ? res->value("@type", "") : "timeout";
            std::string td_err  = (res && td_type == "error") ? res->value("message", "") : "";
            int added_id = (res && res->contains("id")) ? res->value("id", 0) : 0;
            if (enable_now && added_id > 0) {
                send_sync(cid, {{"@type", "enableProxy"}, {"proxy_id", added_id}}, 4000);
                { std::lock_guard<std::mutex> lk(proxy_status_mu_); active_proxy_id_per_client_[cid] = added_id; }
            }
            {
                std::lock_guard<std::mutex> lk(proxy_status_mu_);
                role_proxy_status_[role].td_result = td_type;
                role_proxy_status_[role].td_error  = td_err;
                if (added_id > 0) {
                    role_proxy_status_[role].proxy_id = added_id;
                    client_role_proxy_ids_[cid][role] = added_id;
                }
            }
            auto bi = px.bound_interface();
            hub_.io_trace("CONFIG", "tdlib_proxy", bi.name + " (" + bi.ipv4 + ")", 0,
                          {{"client_id", cid}, {"role", role}, {"proxy_port", pport}, {"proxy_id", added_id},
                           {"enabled", enable_now}, {"td_result", td_type}, {"td_error", td_err}});
            return added_id;
        };

        for (int cid : cids) {
            if (!lib_.is_loaded()) continue;
            // Clear stale 127.0.0.1 proxies
            auto cur_proxies = send_sync(cid, {{"@type", "getProxies"}}, 4000);
            if (cur_proxies && cur_proxies->contains("proxies") && (*cur_proxies)["proxies"].is_array()) {
                for (const auto& p : (*cur_proxies)["proxies"]) {
                    int pid = p.value("id", 0);
                    std::string srv = p.value("server", "");
                    if (srv.empty() && p.contains("proxy") && p["proxy"].is_object()) {
                        srv = p["proxy"].value("server", "");
                    }
                    if (pid > 0 && srv == "127.0.0.1") {
                        send_sync(cid, {{"@type", "removeProxy"}, {"proxy_id", pid}}, 3000);
                    }
                }
            }
            {
                std::lock_guard<std::mutex> lk(proxy_status_mu_);
                client_role_proxy_ids_[cid].clear();
                active_proxy_id_per_client_.erase(cid);
            }
            // v4.31.0 Point 6 Fix: Deduplicate TDLib proxy_id by bound IPv4 so roles sharing the same adapter
            // (e.g. upload & general both on Wi-Fi) share ONE warm proxy_id and NEVER tear down MTProto DC sockets!
            std::unordered_map<std::string, int> ipv4_to_pid;
            auto register_or_reuse = [&](LocalAdapterSocks5Proxy& px, const std::string& role, bool enable_now) -> int {
                if (!px.is_running() || px.port() == 0) return 0;
                auto bi = px.bound_interface();
                if (!bi.ipv4.empty()) {
                    auto it = ipv4_to_pid.find(bi.ipv4);
                    if (it != ipv4_to_pid.end() && it->second > 0) {
                        int shared_pid = it->second;
                        {
                            std::lock_guard<std::mutex> lk(proxy_status_mu_);
                            role_proxy_status_[role].proxy_id = shared_pid;
                            role_proxy_status_[role].td_result = "reusedSharedAdapterProxy";
                            client_role_proxy_ids_[cid][role] = shared_pid;
                        }
                        if (enable_now) {
                            send_sync(cid, {{"@type", "enableProxy"}, {"proxy_id", shared_pid}}, 4000);
                            std::lock_guard<std::mutex> lk(proxy_status_mu_);
                            active_proxy_id_per_client_[cid] = shared_pid;
                        }
                        hub_.io_trace("CONFIG", "tdlib_proxy", bi.name + " (" + bi.ipv4 + ")", 0,
                                      {{"client_id", cid}, {"role", role}, {"proxy_port", px.port()}, {"proxy_id", shared_pid},
                                       {"enabled", enable_now}, {"td_result", "reusedSharedAdapterProxy"}, {"td_error", ""}});
                        return shared_pid;
                    }
                }
                int pid = register_proxy_on_client(cid, px, role, enable_now);
                if (pid > 0 && !bi.ipv4.empty()) ipv4_to_pid[bi.ipv4] = pid;
                return pid;
            };
            const bool en_dl = download_proxy_.is_running();
            const bool en_up = (!en_dl && upload_proxy_.is_running());
            if (en_dl) {
                register_or_reuse(download_proxy_, "download", true);
                register_or_reuse(upload_proxy_, "upload", false);
            } else {
                register_or_reuse(upload_proxy_, "upload", en_up);
                register_or_reuse(download_proxy_, "download", false);
            }
        }
    }

    static constexpr int64_t kTelegramStandardMaxBytes = 2000LL * 1024LL * 1024LL; // 2000 MiB
    static constexpr int64_t kTelegramPremiumMaxBytes  = 4000LL * 1024LL * 1024LL; // 4000 MiB

    int64_t telegram_max_upload_bytes() const {
        return userbot_is_premium_.load(std::memory_order_relaxed) ? kTelegramPremiumMaxBytes : kTelegramStandardMaxBytes;
    }

    static std::string format_gib(int64_t bytes) {
        char buf[64];
        double gib = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
        std::snprintf(buf, sizeof(buf), "%.2f GiB", gib);
        return std::string(buf);
    }

    std::string check_upload_file_size_error(int64_t bytes) const {
        const int64_t limit = telegram_max_upload_bytes();
        if (bytes > limit) {
            const bool prem = userbot_is_premium_.load(std::memory_order_relaxed);
            return "File too large (" + format_gib(bytes) + ") — exceeds Telegram's " +
                   (prem ? "4.00 GiB Premium" : "2.00 GiB standard") +
                   " upload limit (Telegram: 400 FILE_TOO_BIG). Split or compress the file below the limit.";
        }
        return "";
    }

    static bool is_permanent_tdlib_error(int code, const std::string& msg) {
        if (code == 400 || code == 403 || code == 413) return true;
        if (msg.find("FILE_TOO_BIG") != std::string::npos ||
            msg.find("File too large") != std::string::npos ||
            msg.find("exceeds Telegram") != std::string::npos ||
            msg.find("FILE_PARTS_INVALID") != std::string::npos ||
            msg.find("CHAT_WRITE_FORBIDDEN") != std::string::npos ||
            msg.find("File not found") != std::string::npos) return true;
        return false;
    }

    bool enqueue_upload(int64_t chat_id, const std::string& file_name, const std::string& local_path,
                        const std::string& caption, const std::string& send_mode, int64_t total_bytes,
                        json& out_job, std::string& err, int64_t reply_to_message_id = 0,
                        int width = 0, int height = 0, int duration = 0,
                        bool is_staged_temp = true, const json& caption_entities = json::array(),
                        const std::string& group_id = "", int group_index = 0, int group_total = 0,
                        bool group_media = false, const std::string& reply_to_caption = "",
                        int64_t edit_message_id = 0, bool preserve_existing_caption = false) {
        if (!cfg_.userbot_mutate) {
            err = "Uploads require USERBOT_ENABLE_MUTATIONS=true";
            return false;
        }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        int64_t pos_id = to_positive_chat_id(td_chat_id);
        if (!is_chat_allowed_for_browser(td_chat_id)) {
            err = "chat_id is not in USERBOT_ALLOWED_CHATS";
            return false;
        }

        if (edit_message_id > 0) {
            std::string sz_err = check_upload_file_size_error(total_bytes);
            if (!sz_err.empty()) { err = sz_err; return false; }
        }
        UploadJob job;
        {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            if (edit_message_id > 0) {
                for (const auto& existing : upload_jobs_) {
                    if (existing.chat_id == pos_id && existing.edit_message_id == edit_message_id &&
                        (existing.status == "queued" || existing.status == "uploading")) {
                        err = "A media replacement for Message #" + std::to_string(edit_message_id) +
                              " is already in progress in the Upload Queue.";
                        return false;
                    }
                }
            }
            uint64_t seq = ++upload_seq_;
            job.seq = seq;
            job.id = "up_" + std::to_string(seq);
            job.chat_id = pos_id;
            job.td_chat_id = td_chat_id;
            job.file_name = file_name.empty() ? "upload.bin" : file_name;
            job.local_path = local_path;
            job.caption = caption;
            job.send_mode = (send_mode == "media" || send_mode == "video") ? "media" : "document";
            job.total_bytes = total_bytes;
            job.width = width;
            job.height = height;
            job.duration = duration;
            job.reply_to_message_id = reply_to_message_id;
            job.edit_message_id = edit_message_id;
            job.preserve_existing_caption = preserve_existing_caption;
            job.is_staged_temp = is_staged_temp;
            job.caption_entities = caption_entities.is_array() ? caption_entities : json::array();
            job.uploaded_bytes = 0;
            job.progress_pct = 0.0;
            job.status = "queued";
            job.group_id = group_id.empty() ? ("grp_" + std::to_string(++upload_group_seq_)) : group_id;
            job.batch_id = job.group_id;
            job.group_index = group_index;
            job.group_total = group_total > 0 ? group_total : 1;
            job.group_media = group_media;
            job.reply_to_caption = (!reply_to_caption.empty()) ? reply_to_caption : (edit_message_id > 0 ? ("Replacing Message #" + std::to_string(edit_message_id)) : "");
            job.created_at = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            upload_jobs_.push_back(job);
            queue_rev_.fetch_add(1, std::memory_order_relaxed);
        }
        out_job = job.to_json();
        hub_.log("INFO", "Queued upload #" + std::to_string(job.seq) + ": " + job.file_name);
        broadcast_upload_sync(true);
        start_upload_worker_if_needed();
        return true;
    }

    // Point 4: Atomic Telegram album/group enqueue (chunked <= 10 per td_api.tl sendMessageAlbum & tdesktop api_sending.cpp)
    bool enqueue_upload_group(int64_t chat_id, const json& items_arr, int64_t reply_to_message_id,
                              json& out_jobs, std::string& err, const std::string& reply_to_caption = "") {
        if (!cfg_.userbot_mutate) {
            err = "Uploads require USERBOT_ENABLE_MUTATIONS=true";
            return false;
        }
        int64_t td_chat_id = resolve_td_chat_id(chat_id);
        int64_t pos_id = to_positive_chat_id(td_chat_id);
        if (!is_chat_allowed_for_browser(td_chat_id)) {
            err = "chat_id is not in USERBOT_ALLOWED_CHATS";
            return false;
        }
        if (!items_arr.is_array() || items_arr.empty()) {
            err = "items array is empty";
            return false;
        }
        struct PendingItem {
            std::string file_path, file_name, caption, send_mode;
            json entities;
            int64_t total_bytes = 0;
            int width = 0, height = 0, duration = 0;
            std::string pre_error;
            bool permanent_fail = false;
        };
        std::vector<PendingItem> valid;
        for (const auto& it : items_arr) {
            if (!it.is_object()) continue;
            std::string fp = it.value("file_path", "");
            if (fp.empty()) continue;
            std::error_code ec;
            std::filesystem::path p = utf8_to_fs_path(fp);
            if (std::filesystem::is_directory(p, ec)) {
                hub_.log("WARN", "Skipping dropped directory in album upload: " + fp);
                continue;
            }
            PendingItem pi;
            pi.file_path = fp;
            pi.file_name = it.value("file_name", "");
            if (pi.file_name.empty()) pi.file_name = fs_path_to_utf8(p.filename());
            pi.caption = it.value("caption", "");
            pi.entities = (it.contains("entities") && it["entities"].is_array()) ? it["entities"] : json::array();
            std::string sm = it.value("send_mode", "document");
            pi.send_mode = (sm == "media" || sm == "video") ? "media" : "document";
            pi.width = it.value("width", 0);
            pi.height = it.value("height", 0);
            pi.duration = it.value("duration", 0);
            if (!std::filesystem::is_regular_file(p, ec)) {
                pi.pre_error = "File not found on disk: " + pi.file_name;
                pi.permanent_fail = true;
            } else {
                pi.total_bytes = static_cast<int64_t>(std::filesystem::file_size(p, ec));
                if (pi.total_bytes <= 0) {
                    pi.pre_error = "File is empty (0 bytes): " + pi.file_name;
                    pi.permanent_fail = true;
                } else {
                    std::string sz_err = check_upload_file_size_error(pi.total_bytes);
                    if (!sz_err.empty()) {
                        pi.pre_error = sz_err;
                        pi.permanent_fail = true;
                    }
                }
            }
            if (!pi.pre_error.empty()) {
                hub_.log("WARN", "Isolated invalid file in batch (" + pi.file_name + "): " + pi.pre_error);
                hub_.broadcast_event("upload_error", {{"file_name", pi.file_name}, {"error", pi.pre_error}, {"permanent", true}});
            }
            valid.push_back(std::move(pi));
        }
        if (valid.empty()) { err = "No valid files in group"; return false; }

        out_jobs = json::array();
        const size_t kMaxAlbum = 10; // Exact Telegram/TDLib limit (td_api.tl:13805, api_sending.cpp:758)
        int64_t now_ts = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            const std::string bid = "batch_" + std::to_string(++upload_batch_seq_);
            for (size_t start = 0; start < valid.size(); start += kMaxAlbum) {
                size_t end = std::min(valid.size(), start + kMaxAlbum);
                size_t chunk_len = end - start;
                // TDLib sendMessageAlbum cannot mix document with photo/video: unify to document if mixed
                bool has_doc = false, has_media = false;
                for (size_t i = start; i < end; ++i) {
                    if (valid[i].send_mode == "media") has_media = true; else has_doc = true;
                }
                bool force_doc = (has_doc && has_media);
                std::string gid = (chunk_len >= 2) ? ("grp_" + std::to_string(++upload_group_seq_)) : ("sgl_" + std::to_string(++upload_group_seq_));
                for (size_t i = start; i < end; ++i) {
                    UploadJob job;
                    uint64_t seq = ++upload_seq_;
                    job.seq = seq;
                    job.batch_id = bid;
                    job.id = "up_" + std::to_string(seq);
                    job.chat_id = pos_id;
                    job.td_chat_id = td_chat_id;
                    job.file_name = valid[i].file_name;
                    job.local_path = valid[i].file_path;
                    job.caption = valid[i].caption;
                    job.send_mode = force_doc ? "document" : valid[i].send_mode;
                    job.total_bytes = valid[i].total_bytes;
                    job.width = valid[i].width;
                    job.height = valid[i].height;
                    job.duration = valid[i].duration;
                    job.reply_to_message_id = reply_to_message_id;
                    job.reply_to_caption = reply_to_caption;
                    job.is_staged_temp = false;
                    job.caption_entities = valid[i].entities;
                    job.group_id = gid;
                    job.group_index = gid.empty() ? 0 : static_cast<int>(i - start);
                    job.group_total = gid.empty() ? 0 : static_cast<int>(chunk_len);
                    job.group_media = !gid.empty();
                    if (!valid[i].pre_error.empty()) {
                        job.status = "failed";
                        job.error = valid[i].pre_error;
                        job.permanent_fail = valid[i].permanent_fail;
                    } else {
                        job.status = "queued";
                    }
                    job.created_at = now_ts;
                    upload_jobs_.push_back(job);
                    out_jobs.push_back(job.to_json());
                }
            }
            queue_rev_.fetch_add(1, std::memory_order_relaxed);
        }
        hub_.log("INFO", "Queued album group (" + std::to_string(valid.size()) + " file(s), reply_to=" + std::to_string(reply_to_message_id) + ")");
        broadcast_upload_sync(true);
        start_upload_worker_if_needed();
        return true;
    }

    json uploads_snapshot_json() const {
        std::lock_guard<std::mutex> lk(uploads_mu_);
        int active_count = 0, queued_count = 0, completed_count = 0, failed_count = 0;
        json jobs_arr = json::array();
        json current = nullptr;
        for (const auto& j : upload_jobs_) {
            if (j.status == "uploading") {
                ++active_count;
                if (current.is_null()) current = j.to_json();
            } else if (j.status == "queued" || j.status == "retrying") {
                ++queued_count;
                if (current.is_null()) current = j.to_json();
            } else if (j.status == "completed") {
                ++completed_count;
            } else if (j.status == "failed" || j.status == "cancelled") {
                ++failed_count;
            }
            jobs_arr.push_back(j.to_json());
        }
        const int total_done = completed_count + static_cast<int>(pruned_completed_uploads_.load(std::memory_order_relaxed));
        // v4.39.0 Live Wire TX Telemetry (catches TDLib ForceUploadActor silent re-uploads when remote_.is_full_alive suppresses updateFile!)
        const uint64_t cur_wire_tx = upload_proxy_.bytes_tx() + ((!upload_proxy_.is_running()) ? download_proxy_.bytes_tx() : 0);
        double wire_tx_bps = 0.0;
        uint64_t wire_batch_tx = 0;
        {
            static std::mutex wire_mu;
            static uint64_t prev_wire_tx = 0;
            static int64_t prev_wire_ms = 0;
            static double ema_wire_bps = 0.0;
            static int64_t last_nonzero_ms = 0;
            static uint64_t batch_base_tx = 0;
            static bool batch_active = false;
            static int64_t last_wire_trace_ms = 0;
            auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            std::lock_guard<std::mutex> wlk(wire_mu);
            if (active_count > 0 && !batch_active) {
                batch_active = true;
                batch_base_tx = cur_wire_tx;
                prev_wire_tx = cur_wire_tx;
                prev_wire_ms = now_ms;
                ema_wire_bps = 0.0;
            } else if (active_count == 0 && queued_count == 0) {
                batch_active = false;
                batch_base_tx = cur_wire_tx;
                ema_wire_bps = 0.0;
            }
            if (prev_wire_ms == 0) {
                prev_wire_tx = cur_wire_tx;
                prev_wire_ms = now_ms;
            } else {
                int64_t dt_ms = now_ms - prev_wire_ms;
                if (dt_ms >= 350) {
                    if (cur_wire_tx > prev_wire_tx) {
                        double inst = 1000.0 * static_cast<double>(cur_wire_tx - prev_wire_tx) / static_cast<double>(dt_ms);
                        ema_wire_bps = (ema_wire_bps > 1.0) ? (0.60 * ema_wire_bps + 0.40 * inst) : inst;
                        last_nonzero_ms = now_ms;
                    } else if ((now_ms - last_nonzero_ms) >= 2500) {
                        ema_wire_bps = 0.0;
                    }
                    prev_wire_tx = cur_wire_tx;
                    prev_wire_ms = now_ms;
                }
            }
            wire_tx_bps = (active_count > 0) ? ema_wire_bps : 0.0;
            wire_batch_tx = (batch_active && cur_wire_tx >= batch_base_tx) ? (cur_wire_tx - batch_base_tx) : 0;
            if (active_count > 0 && wire_tx_bps > 4096.0 && (now_ms - last_wire_trace_ms) >= 5000) {
                last_wire_trace_ms = now_ms;
                hub_.io_trace("PROXY_LIVE_TX", "adapter_proxy", "upload_wire_telemetry", static_cast<int64_t>(wire_batch_tx),
                              {{"wire_tx_bps", static_cast<int64_t>(wire_tx_bps)},
                               {"wire_mbps", std::round((wire_tx_bps * 8.0 / 1000000.0) * 10.0) / 10.0},
                               {"wire_batch_tx_bytes", static_cast<int64_t>(wire_batch_tx)},
                               {"active_count", active_count}});
            }
        }
        return json{
            {"queue_rev", queue_rev_.load(std::memory_order_relaxed)},
            {"cancel_gen", upload_cancel_gen_.load(std::memory_order_relaxed)},
            {"active_count", active_count},
            {"queued_count", queued_count},
            {"completed_count", total_done},
            {"in_queue_completed_count", completed_count},
            {"failed_count", failed_count},
            {"remaining_count", active_count + queued_count},
            {"wire_tx_bps", wire_tx_bps},
            {"wire_batch_tx_bytes", wire_batch_tx},
            {"current", current},
            {"jobs", jobs_arr}
        };
    }

    bool cancel_upload(const std::string& job_id) {
        int cid = browser_client_id();
        bool found = false;
        size_t removed_count = 0;
        std::vector<int> files_to_cancel;
        std::vector<std::pair<int64_t, int64_t>> msgs_to_delete;
        std::vector<std::string> temp_files;
        std::vector<std::pair<std::string, std::string>> hardlinks_to_clean;
        {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            auto it = std::remove_if(upload_jobs_.begin(), upload_jobs_.end(), [&](const UploadJob& j) {
                if (job_id == "all" || j.id == job_id) {
                    if (j.td_file_id > 0) files_to_cancel.push_back(j.td_file_id);
                    if (j.td_message_id > 0 && j.td_chat_id != 0) msgs_to_delete.emplace_back(j.td_chat_id, j.td_message_id);
                    if (j.is_staged_temp && !j.local_path.empty()) temp_files.push_back(j.local_path);
                    if (!j.effective_upload_path.empty() && j.effective_upload_path != j.local_path) {
                        hardlinks_to_clean.emplace_back(j.effective_upload_path, j.local_path);
                    }
                    found = true;
                    ++removed_count;
                    return true;
                }
                return false;
            });
            if (it != upload_jobs_.end()) upload_jobs_.erase(it, upload_jobs_.end());
            if (found) queue_rev_.fetch_add(1, std::memory_order_relaxed);
        }
        if (found) {
            hub_.io_trace("UPLOAD", "upload_cancelled_removed", job_id, static_cast<int64_t>(removed_count),
                          {{"cancelled_files", files_to_cancel.size()}, {"deleted_msgs", msgs_to_delete.size()}});
            hub_.log("INFO", "Cancelled and removed upload job (" + job_id + ", count=" + std::to_string(removed_count) + ").");
            broadcast_upload_sync(true);
        }
        if (!files_to_cancel.empty() || !msgs_to_delete.empty() || !temp_files.empty() || !hardlinks_to_clean.empty()) {
            std::thread([this, cid, files_to_cancel = std::move(files_to_cancel),
                         msgs_to_delete = std::move(msgs_to_delete), temp_files = std::move(temp_files),
                         hardlinks_to_clean = std::move(hardlinks_to_clean)]() {
                if (cid >= 0 && lib_.is_loaded()) {
                    for (int fid : files_to_cancel) {
                        lib_.send(cid, json{{"@type", "cancelPreliminaryUploadFile"}, {"file_id", fid}}.dump());
                        lib_.send(cid, json{{"@type", "cancelDownloadFile"}, {"file_id", fid}, {"only_if_pending", false}}.dump());
                        lib_.send(cid, json{{"@type", "deleteFile"}, {"file_id", fid}}.dump());
                    }
                    for (auto [tcid, tmid] : msgs_to_delete) {
                        lib_.send(cid, json{{"@type", "deleteMessages"}, {"chat_id", tcid}, {"message_ids", json::array({tmid})}, {"revoke", true}}.dump());
                    }
                }
                for (const auto& pth : temp_files) remove_file_with_retry(utf8_to_fs_path(pth));
                for (const auto& hl : hardlinks_to_clean) cleanup_upload_hardlink(hl.first, hl.second);
            }).detach();
        }
        return found;
    }

    bool retry_upload(const std::string& job_id) {
        bool found = false;
        {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            std::string target_gid;
            for (const auto& j : upload_jobs_) {
                if (j.id == job_id && !j.group_id.empty()) { target_gid = j.group_id; break; }
            }
            for (auto& j : upload_jobs_) {
                bool match = (job_id == "all" || j.id == job_id || (!target_gid.empty() && j.group_id == target_gid));
                if (match && (j.status == "retrying" || j.status == "failed")) {
                    std::error_code ec;
                    std::filesystem::path fp = utf8_to_fs_path(j.local_path);
                    std::string re_err;
                    if (!std::filesystem::is_regular_file(fp, ec)) {
                        re_err = "File not found on disk: " + j.file_name;
                    } else {
                        int64_t fsz = static_cast<int64_t>(std::filesystem::file_size(fp, ec));
                        if (fsz <= 0) re_err = "File is empty (0 bytes): " + j.file_name;
                        else re_err = check_upload_file_size_error(fsz);
                    }
                    if (!re_err.empty()) {
                        j.status = "failed";
                        j.permanent_fail = true;
                        j.error = re_err;
                        j.next_retry_at = 0;
                        hub_.broadcast_event("upload_error", {{"job_id", j.id}, {"file_name", j.file_name}, {"error", re_err}, {"permanent", true}});
                        continue;
                    }
                    j.status = "queued";
                    j.permanent_fail = false;
                    j.next_retry_at = 0;
                    j.error.clear();
                    j.uploaded_bytes = 0;
                    j.progress_pct = 0.0;
                    j.td_file_id = 0;
                    j.pre_pipelined = false;
                    found = true;
                }
            }
        }
        if (found) {
            broadcast_upload_sync(true);
            start_upload_worker_if_needed();
        }
        return found;
    }

    // Point 8: Remove a single finished (completed / failed / cancelled) item from the queue list
    bool remove_upload_job(const std::string& job_id) {
        bool removed = false;
        {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            auto it = std::remove_if(upload_jobs_.begin(), upload_jobs_.end(), [&](const UploadJob& j) {
                if (j.id == job_id && (j.status == "completed" || j.status == "failed" || j.status == "cancelled")) {
                    removed = true;
                    return true;
                }
                return false;
            });
            if (it != upload_jobs_.end()) upload_jobs_.erase(it, upload_jobs_.end());
            if (removed) queue_rev_.fetch_add(1, std::memory_order_relaxed);
        }
        if (removed) broadcast_upload_sync(true);
        return removed;
    }

    // Point 2: Group-aware Clear Done — NEVER remove done items of a group still uploading/queued/retrying/failed;
    // ONLY remove single done items, cancelled items, or groups where ALL members are finished!
    void force_clear_all_uploads() {
        upload_cancel_gen_.fetch_add(1);
        queue_rev_.fetch_add(1, std::memory_order_relaxed);
        pruned_completed_uploads_.store(0, std::memory_order_relaxed);
        int cid = browser_client_id();
        std::vector<int> files_to_cancel;
        std::vector<std::pair<int64_t, int64_t>> msgs_to_delete;
        std::vector<std::string> temp_files;
        std::vector<std::pair<std::string, std::string>> hardlinks_to_clean;
        size_t cleared_count = 0;
        {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            cleared_count = upload_jobs_.size();
            for (const auto& j : upload_jobs_) {
                if (j.td_file_id > 0) files_to_cancel.push_back(j.td_file_id);
                if (j.td_message_id > 0 && j.td_chat_id != 0 && j.status != "completed") {
                    msgs_to_delete.push_back({j.td_chat_id, j.td_message_id});
                }
                if (j.is_staged_temp && !j.local_path.empty()) temp_files.push_back(j.local_path);
                if (!j.effective_upload_path.empty() && j.effective_upload_path != j.local_path) {
                    hardlinks_to_clean.emplace_back(j.effective_upload_path, j.local_path);
                }
            }
            upload_jobs_.clear();
        }
        const size_t n_cancel_files = files_to_cancel.size();
        const size_t n_del_msgs = msgs_to_delete.size();
        if (!files_to_cancel.empty() || !msgs_to_delete.empty() || !temp_files.empty() || !hardlinks_to_clean.empty()) {
            std::thread([this, cid, files_to_cancel = std::move(files_to_cancel),
                         msgs_to_delete = std::move(msgs_to_delete), temp_files = std::move(temp_files),
                         hardlinks_to_clean = std::move(hardlinks_to_clean)]() {
                if (cid >= 0 && lib_.is_loaded()) {
                    for (int fid : files_to_cancel) {
                        lib_.send(cid, json{{"@type", "cancelPreliminaryUploadFile"}, {"file_id", fid}}.dump());
                        lib_.send(cid, json{{"@type", "cancelDownloadFile"}, {"file_id", fid}, {"only_if_pending", false}}.dump());
                        lib_.send(cid, json{{"@type", "deleteFile"}, {"file_id", fid}}.dump());
                    }
                    for (const auto& cm : msgs_to_delete) {
                        lib_.send(cid, json{{"@type", "deleteMessages"}, {"chat_id", cm.first}, {"message_ids", json::array({cm.second})}, {"revoke", true}}.dump());
                    }
                }
                for (const auto& tf : temp_files) remove_file_with_retry(utf8_to_fs_path(tf));
                for (const auto& hl : hardlinks_to_clean) cleanup_upload_hardlink(hl.first, hl.second);
            }).detach();
        }
        hub_.io_trace("UPLOAD", "uploads_force_cleared", "all", static_cast<int64_t>(cleared_count),
                      {{"cancelled_files", n_cancel_files}, {"deleted_msgs", n_del_msgs}});
        hub_.log("INFO", "Force-cancelled and cleared entire upload queue (" + std::to_string(cleared_count) + " item(s)).");
        broadcast_upload_sync(true);
    }

    void clear_finished_uploads() {
        {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            std::unordered_set<std::string> active_groups;
            for (const auto& j : upload_jobs_) {
                if (!j.group_id.empty() &&
                    (j.status == "queued" || j.status == "uploading" || j.status == "retrying" || j.status == "failed")) {
                    active_groups.insert(j.group_id);
                }
            }
            int pruned_done = 0;
            upload_jobs_.erase(
                std::remove_if(upload_jobs_.begin(), upload_jobs_.end(),
                               [&](const UploadJob& j) {
                                   if (j.status == "cancelled") return true;
                                   if (j.status == "completed") {
                                       if (j.group_id.empty() || active_groups.find(j.group_id) == active_groups.end()) {
                                           ++pruned_done;
                                           return true;
                                       }
                                   }
                                   return false;
                               }),
                upload_jobs_.end());
            if (pruned_done > 0) {
                pruned_completed_uploads_.fetch_add(pruned_done, std::memory_order_relaxed);
                queue_rev_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        broadcast_upload_sync(true);
    }

    void broadcast_upload_sync(bool force = false) {
        auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        int64_t prev = last_upload_broadcast_ms_.load(std::memory_order_relaxed);
        if (!force && (now_ms - prev) < 120) return;
        last_upload_broadcast_ms_.store(now_ms, std::memory_order_relaxed);
        hub_.broadcast_event("upload_sync", uploads_snapshot_json());
    }

    static void remove_file_with_retry(const std::filesystem::path& p) {
        if (p.empty()) return;
        std::error_code ec;
        for (int i = 0; i < 6; ++i) {
            if (!std::filesystem::exists(p, ec)) return;
            if (std::filesystem::remove(p, ec)) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
    }

    // v4.41.0 Zero-Copy Fresh Upload Hardlink: bypasses TDLib's stale file_db_ remote.full cache
    // with 0 bytes extra disk space and 100% exact original filename so every fresh upload starts
    // cleanly at 0% with real per-file updateFile progress, per-file speed, and per-file ETA!
    std::string create_fresh_upload_hardlink(const std::filesystem::path& orig_fp, const std::string& job_id) {
        std::error_code ec;
        std::filesystem::path parent = orig_fp.parent_path();
        if (parent.empty()) return fs_path_to_utf8(orig_fp);
        static std::atomic<uint64_t> hl_seq{0};
        uint64_t tok = ++hl_seq;
        auto epoch_mod = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count() % 100000;
        std::filesystem::path hl_root = parent / ".tsb_hl";
        std::filesystem::path hl_sub = hl_root / ("u" + std::to_string(epoch_mod) + "_" + std::to_string(tok));
        std::filesystem::create_directories(hl_sub, ec);
        if (ec) return fs_path_to_utf8(orig_fp);
#ifdef _WIN32
        SetFileAttributesW(hl_root.c_str(), FILE_ATTRIBUTE_HIDDEN);
#endif
        std::filesystem::path link_fp = hl_sub / orig_fp.filename();
        std::filesystem::create_hard_link(orig_fp, link_fp, ec);
        if (ec || !std::filesystem::exists(link_fp, ec)) {
            std::error_code ec2;
            std::filesystem::remove(hl_sub, ec2);
            std::filesystem::remove(hl_root, ec2);
            hub_.io_trace("UPLOAD", "hardlink_fallback", fs_path_to_utf8(orig_fp), 0,
                          {{"job_id", job_id}, {"err", ec.message()}});
            return fs_path_to_utf8(orig_fp);
        }
        return fs_path_to_utf8(link_fp);
    }

    static void cleanup_upload_hardlink(const std::string& link_utf8, const std::string& orig_utf8) {
        if (link_utf8.empty() || link_utf8 == orig_utf8) return;
        std::filesystem::path link_fp = utf8_to_fs_path(link_utf8);
        std::filesystem::path hl_sub = link_fp.parent_path();
        std::filesystem::path hl_root = hl_sub.parent_path();
        // Double safety guard: NEVER remove anything outside .tsb_hl!
        if (hl_root.filename() != ".tsb_hl") return;
        remove_file_with_retry(link_fp);
        std::error_code ec;
        std::filesystem::remove(hl_sub, ec);
        std::filesystem::remove(hl_root, ec);
    }

    void sweep_upload_cache_dir() {
        std::error_code ec;
        std::filesystem::path dir("cache/uploads");
        if (!std::filesystem::exists(dir, ec)) return;
        int removed = 0;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (entry.is_regular_file(ec)) {
                std::filesystem::remove(entry.path(), ec);
                ++removed;
            }
        }
        if (removed > 0) {
            hub_.log("INFO", "Startup Upload Cache Sweep: removed " + std::to_string(removed) + " orphaned temp file(s) from cache/uploads");
        }
    }

    void evict_expired_stream_caches() {
        int cid = browser_client_id();
        if (cid < 0 || !lib_.is_loaded()) return;
        auto rs = cfg_.get_runtime();
        int max_sec = std::clamp(rs.stream_max_cache_seconds, 10, 3600);
        int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();

        // Auto-detect adapter DHCP IPv4 changes (e.g. APIPA 169.254.x.x -> 10.x.x.x on Phone USB Tethering)
        {
            static std::atomic<int64_t> last_iface_check_sec{0};
            int64_t prev_chk = last_iface_check_sec.load(std::memory_order_relaxed);
            if ((now - prev_chk) >= 10) {
                last_iface_check_sec.store(now, std::memory_order_relaxed);
                auto scanned = scan_network_interfaces();
                bool need_rebind = false;
                auto check_px = [&](const LocalAdapterSocks5Proxy& px) {
                    if (!px.is_running()) return;
                    auto bi = px.bound_interface();
                    for (const auto& cur : scanned) {
                        if ((cur.id == bi.id || cur.name == bi.name) && !cur.ipv4.empty() && cur.ipv4 != bi.ipv4) {
                            if (cur.ipv4.rfind("169.254.", 0) != 0) {
                                hub_.log("INFO", "Adapter IP Monitor: '" + bi.name + "' IPv4 changed " + bi.ipv4 + " -> " + cur.ipv4 + "; auto-rebinding SOCKS5 relay.");
                                need_rebind = true;
                            }
                            break;
                        }
                    }
                };
                check_px(download_proxy_);
                check_px(upload_proxy_);
                if (need_rebind) {
                    apply_network_adapter_routing();
                }
            }
        }

        std::vector<std::pair<int, std::string>> to_evict;
        bool any_active_stream = false;
        {
            std::lock_guard<std::mutex> lk(stream_cache_mu_);
            for (auto it = stream_cache_map_.begin(); it != stream_cache_map_.end(); ) {
                if (it->second.active_readers > 0) {
                    any_active_stream = true;
                    it->second.last_access_sec = now;
                    ++it;
                } else if ((now - it->second.last_access_sec) >= max_sec) {
                    to_evict.emplace_back(it->first, it->second.file_name);
                    it = stream_cache_map_.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (const auto& [fid, fname] : to_evict) {
            send_sync(cid, {{"@type", "deleteFile"}, {"file_id", fid}}, 4000);
            hub_.log("INFO", "Stream Cache Evictor: deleted expired cache for " + fname + " (file_id=" + std::to_string(fid) + ", max_age=" + std::to_string(max_sec) + "s)");
        }
        // NEVER run TDLib optimizeStorage while any video stream is actively playing (prevents 60s mid-playback eviction stalls!)
        int64_t last_opt = last_storage_opt_sec_.load(std::memory_order_relaxed);
        int opt_iv = std::max(15, max_sec / 2);
        if (!any_active_stream && (now - last_opt) >= opt_iv) {
            last_storage_opt_sec_.store(now, std::memory_order_relaxed);
            send_sync(cid, {
                {"@type", "optimizeStorage"},
                {"size", -1},
                {"ttl", max_sec},
                {"count", -1},
                {"immunity_delay", max_sec},
                {"file_types", json::array({
                    {{"@type", "fileTypeVideo"}},
                    {{"@type", "fileTypeDocument"}},
                    {{"@type", "fileTypeAnimation"}},
                    {{"@type", "fileTypeAudio"}},
                    {{"@type", "fileTypePhoto"}}
                })},
                {"chat_ids", json::array()},
                {"exclude_chat_ids", json::array()},
                {"return_deleted_file_statistics", false},
                {"chat_limit", 50}
            }, 4000);
        }
    }

    static std::string norm_path_key(std::string p) {
        for (char& c : p) {
            if (c == '\\') c = '/';
            else c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return p;
    }

    void handle_upload_file_update(const json& file_obj) {
        if (!file_obj.is_object()) return;
        int fid = file_obj.value("id", 0);
        if (fid <= 0) return;
        std::string lpath = file_obj.contains("local") && file_obj["local"].is_object()
                                ? file_obj["local"].value("path", "") : "";
        std::string nlpath = norm_path_key(lpath);
        int64_t uploaded = 0;
        bool completed = false;
        bool is_up_active = false;
        if (file_obj.contains("remote") && file_obj["remote"].is_object()) {
            uploaded = file_obj["remote"].value("uploaded_size", int64_t{0});
            completed = file_obj["remote"].value("is_uploading_completed", false);
            is_up_active = file_obj["remote"].value("is_uploading_active", false);
        }
        int64_t expected = file_obj.value("size", file_obj.value("expected_size", int64_t{0}));
        bool updated = false, was_done = false, reupload_reset = false;
        int rebound_from_fid = 0;
        std::string matched_job_id;
        int64_t prev_up_bytes = 0;
        {
        std::lock_guard<std::mutex> lk(uploads_mu_);
        // Pass 1: exact td_file_id match (prevents cross-job collision on duplicate file paths)
        UploadJob* target = nullptr;
        for (auto& j : upload_jobs_) {
            if (j.status == "uploading" && j.td_file_id > 0 && j.td_file_id == fid) { target = &j; break; }
        }
        auto path_matches_job = [&](const UploadJob& j) -> bool {
            if (!j.effective_upload_path.empty() && nlpath == norm_path_key(j.effective_upload_path)) return true;
            return nlpath == norm_path_key(j.local_path);
        };
        // Pass 2: fallback to local_path/effective_upload_path for uploading jobs that do not have td_file_id bound yet
        if (!target && !nlpath.empty()) {
            for (auto& j : upload_jobs_) {
                if (j.status == "uploading" && j.td_file_id == 0 && path_matches_job(j)) { target = &j; break; }
            }
        }
        // Pass 3 (v4.38.0 Fix): Rebind td_file_id if TDLib cloned/recreated file_id during sendMessageAlbum or stale remote.id re-upload!
        if (!target && !nlpath.empty() && (is_up_active || uploaded > 0 || completed)) {
            for (auto& j : upload_jobs_) {
                if ((j.status == "uploading" || j.pre_pipelined) && path_matches_job(j)) {
                    rebound_from_fid = j.td_file_id;
                    target = &j;
                    break;
                }
            }
        }
        if (target) {
            matched_job_id = target->id;
            prev_up_bytes = target->uploaded_bytes;
            auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            if (expected > 0) target->total_bytes = expected;

            // v4.39.0 Fix: In TDLib FileManager.cpp:4139, is_uploading_completed stays true during ForceUploadActor
            // re-upload while persistent_file_id is cached; is_uploading_active ALWAYS takes precedence!
            const bool truly_completed = completed && !is_up_active;
            const bool dropped_bytes = (!truly_completed && uploaded < target->uploaded_bytes);
            // v4.42.0 Fix: Only treat as active_from_cached when bytes had previously reached 100% (stale cache)
            // and dropped below total_bytes; NEVER fire false-positive resets on normal 98.5%->99.9% chunk progress!
            const bool active_from_cached = (!truly_completed && is_up_active && target->total_bytes > 0 && prev_up_bytes >= target->total_bytes && uploaded < target->total_bytes);
            if (dropped_bytes || active_from_cached || target->started_at_ms == 0) {
                reupload_reset = (dropped_bytes || active_from_cached);
                target->started_at_ms = now_ms;
                target->last_speed_ms = now_ms;
                target->last_speed_bytes = uploaded;
                target->speed_samples.clear();
                target->speed_samples.emplace_back(now_ms, uploaded);
                if (reupload_reset) {
                    target->speed_bps = 0.0;
                    target->eta_sec = 0.0;
                }
            }
            target->td_file_id = fid;
            target->uploaded_bytes = uploaded;
            if (uploaded < target->last_speed_bytes) {
                target->last_speed_ms = now_ms;
                target->last_speed_bytes = uploaded;
                target->speed_samples.clear();
                target->speed_samples.emplace_back(now_ms, uploaded);
                target->speed_bps = 0.0;
            }
            // v4.47.0 Bug 5 Fix: Smooth 3.5-second sliding-window + gentle EMA per-item speed & ETA (zero sawtooth jitter!)
            if (target->speed_samples.empty() || (now_ms - target->speed_samples.back().first) >= 150) {
                target->speed_samples.emplace_back(now_ms, uploaded);
            } else {
                target->speed_samples.back().second = uploaded;
            }
            while (target->speed_samples.size() > 2 && (now_ms - target->speed_samples.front().first) > 3500) {
                target->speed_samples.pop_front();
            }
            int64_t dt_ms = now_ms - target->last_speed_ms;
            if (dt_ms >= 600 && uploaded > target->last_speed_bytes) {
                const auto& oldest = target->speed_samples.front();
                int64_t win_dt = now_ms - oldest.first;
                int64_t win_db = uploaded - oldest.second;
                double win_bps = (win_dt >= 400 && win_db > 0)
                    ? (1000.0 * static_cast<double>(win_db) / static_cast<double>(win_dt))
                    : (1000.0 * static_cast<double>(uploaded - target->last_speed_bytes) / static_cast<double>(dt_ms));
                target->speed_bps = (target->speed_bps > 1.0) ? (0.82 * target->speed_bps + 0.18 * win_bps) : win_bps;
                target->last_speed_ms = now_ms;
                target->last_speed_bytes = uploaded;
            } else if (target->speed_bps <= 1.0 && (now_ms - target->started_at_ms) >= 400 && uploaded > 0) {
                target->speed_bps = 1000.0 * static_cast<double>(uploaded) / static_cast<double>(now_ms - target->started_at_ms);
                target->last_speed_ms = now_ms;
                target->last_speed_bytes = uploaded;
            }
            if (target->total_bytes > 0) {
                double pct = 100.0 * static_cast<double>(uploaded) / static_cast<double>(target->total_bytes);
                // Keep at <=99% until updateMessageSendSucceeded confirms Telegram server commit!
                target->progress_pct = std::clamp(pct, 0.0, 99.0);
                if (target->speed_bps > 1.0 && target->total_bytes > uploaded) {
                    double raw_eta = static_cast<double>(target->total_bytes - uploaded) / target->speed_bps;
                    target->eta_sec = (target->eta_sec > 0.5) ? (0.80 * target->eta_sec + 0.20 * raw_eta) : raw_eta;
                } else {
                    target->eta_sec = 0.0;
                }
            }
            if (truly_completed) {
                target->uploaded_bytes = target->total_bytes;
                target->progress_pct = 99.0;
                target->speed_bps = 0.0; // v4.43.0 Visual LBBDSA Fix: never double-count finished item speed in group Avg!
                target->eta_sec = 0.0;
            }
            updated = true;
            was_done = truly_completed;
        }
        }
        if (updated) {
            if (rebound_from_fid > 0 && rebound_from_fid != fid) {
                hub_.io_trace("UPLOAD", "tdlib_file_rebound", lpath.empty() ? std::to_string(fid) : lpath, uploaded,
                              {{"job_id", matched_job_id}, {"old_file_id", rebound_from_fid}, {"new_file_id", fid},
                               {"is_uploading_active", is_up_active}, {"completed", was_done}});
            }
            if (reupload_reset) {
                hub_.io_trace("UPLOAD", "tdlib_reupload_reset", lpath.empty() ? std::to_string(fid) : lpath, uploaded,
                              {{"job_id", matched_job_id}, {"td_file_id", fid}, {"prev_uploaded_bytes", prev_up_bytes},
                               {"expected_bytes", expected}, {"is_uploading_active", is_up_active}});
            }
            if (was_done || uploaded > 0 || reupload_reset) {
                static std::mutex trace_prog_mu;
                static std::unordered_map<int, int> last_bucket_by_fid;
                int bucket = was_done ? 100 : (expected > 0 ? static_cast<int>((uploaded * 4) / expected) * 25 : 0);
                if (uploaded > 0 && bucket == 0) bucket = 1;
                bool should_trace = false;
                {
                    std::lock_guard<std::mutex> tlk(trace_prog_mu);
                    if (last_bucket_by_fid.size() > 1024) last_bucket_by_fid.clear();
                    if (reupload_reset) {
                        last_bucket_by_fid.erase(fid);
                        if (rebound_from_fid > 0) last_bucket_by_fid.erase(rebound_from_fid);
                    }
                    int prev = last_bucket_by_fid.count(fid) ? last_bucket_by_fid[fid] : -1;
                    if (bucket > prev) { last_bucket_by_fid[fid] = bucket; should_trace = true; }
                    if (was_done) last_bucket_by_fid.erase(fid);
                }
                if (should_trace) {
                    hub_.io_trace("UPLOAD", "tdlib_file_progress", lpath.empty() ? std::to_string(fid) : lpath, uploaded,
                                  {{"td_file_id", fid}, {"expected_bytes", expected}, {"milestone_pct", bucket},
                                   {"is_uploading_active", is_up_active}, {"completed", was_done}});
                }
            }
            broadcast_upload_sync(was_done || reupload_reset);
        } else if (is_up_active && lpath.find("tsb_vthumb_") == std::string::npos) {
            static std::mutex unmatched_mu;
            static std::unordered_set<int> unmatched_logged;
            bool log_it = false;
            {
                std::lock_guard<std::mutex> ulk(unmatched_mu);
                if (unmatched_logged.size() > 512) unmatched_logged.clear();
                log_it = unmatched_logged.insert(fid).second;
            }
            if (log_it) {
                hub_.io_trace("UPLOAD", "tdlib_file_unmatched", lpath.empty() ? std::to_string(fid) : lpath, uploaded,
                              {{"td_file_id", fid}, {"expected_bytes", expected}, {"is_uploading_active", is_up_active}});
            }
        }
    }

    void handle_upload_send_result(int64_t old_msg_id, bool ok, const std::string& err_msg) {
        if (old_msg_id == 0) return;
        bool matched = false;
        {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            for (auto& j : upload_jobs_) {
                if (j.status == "uploading" && j.td_message_id == old_msg_id) {
                    if (ok) {
                        j.uploaded_bytes = j.total_bytes;
                        j.progress_pct = 100.0;
                        j.status = "completed";
                        hub_.log("INFO", "Upload #" + std::to_string(j.seq) + " (" + j.file_name + ") completed!");
                    } else {
                        j.error = err_msg.empty() ? "TDLib send failed" : err_msg;
                        j.status = "failed_once";
                    }
                    matched = true;
                    break;
                }
            }
        }
        if (matched) {
            broadcast_upload_sync(true);
            // v4.46.0 Issue 4 Fix: Do NOT auto-prune completed items/groups from the Upload Queue!
            // Keep completed 10-file album chunks visible in their Parent Group until the user clicks "Clear Done".
        } else {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            if (early_send_results_.size() > 256) early_send_results_.clear();
            early_send_results_[old_msg_id] = {ok, err_msg};
        }
    }

    void schedule_auto_prune_completed_uploads() {
        uint64_t token = auto_prune_gen_.fetch_add(1, std::memory_order_relaxed) + 1;
        std::thread([this, token]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(2500));
            if (auto_prune_gen_.load(std::memory_order_relaxed) != token) return;
            clear_finished_uploads();
        }).detach();
    }

    static std::string ext_lower_of(const std::string& name) {
        auto dot = name.rfind('.');
        if (dot == std::string::npos) return {};
        return to_lower_copy(name.substr(dot + 1));
    }

    // TDLib 1.8.65+ (including v1.8.71) wraps InputFile inside inputPhoto / inputVideo / inputAudio /
    // inputAnimation / inputDocument (verified directly against td/generate/scheme/td_api.tl).
    // Setting legacy_unwrapped=true emits the pre-1.8.65 unwrapped schema as an automatic compatibility fallback.
    // Issue #24: Zero-dependency pure C++ ISO-BMFF (MP4/M4V/MOV) box parser to extract duration, width, height
    // in <2ms even on multi-gigabyte videos so TDLib sends real streamable playable videos (inputMessageVideo).
    static bool probe_mp4_metadata(const std::string& abs_path, int& out_width, int& out_height, int& out_duration) {
        std::ifstream ifs(utf8_to_fs_path(abs_path), std::ios::binary);
        if (!ifs) return false;
        ifs.seekg(0, std::ios::end);
        int64_t fsize = static_cast<int64_t>(ifs.tellg());
        if (fsize < 16) return false;

        auto read_be32 = [](const unsigned char* p) -> uint32_t {
            return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
        };
        auto read_be64 = [&](const unsigned char* p) -> uint64_t {
            return (uint64_t(read_be32(p)) << 32) | uint64_t(read_be32(p + 4));
        };

        int w = 0, h = 0, dur = 0;
        std::function<void(int64_t, int64_t, int)> scan_boxes = [&](int64_t pos, int64_t end_pos, int depth) {
            if (depth > 5) return;
            while (pos + 8 <= end_pos) {
                ifs.seekg(pos, std::ios::beg);
                unsigned char hdr[16]{};
                if (!ifs.read(reinterpret_cast<char*>(hdr), 8)) break;
                uint64_t sz = read_be32(hdr);
                char type[5] = {char(hdr[4]), char(hdr[5]), char(hdr[6]), char(hdr[7]), 0};
                int64_t hdr_len = 8;
                if (sz == 1) {
                    if (pos + 16 > end_pos || !ifs.read(reinterpret_cast<char*>(hdr + 8), 8)) break;
                    sz = read_be64(hdr + 8);
                    hdr_len = 16;
                } else if (sz == 0) {
                    sz = static_cast<uint64_t>(end_pos - pos);
                }
                if (sz < static_cast<uint64_t>(hdr_len) || pos + static_cast<int64_t>(sz) > end_pos) break;
                int64_t payload_pos = pos + hdr_len;
                int64_t next_pos = pos + static_cast<int64_t>(sz);
                std::string t(type, 4);
                if (t == "moov" || t == "trak") {
                    scan_boxes(payload_pos, next_pos, depth + 1);
                } else if (t == "mvhd" && next_pos - payload_pos >= 24) {
                    unsigned char buf[36]{};
                    ifs.seekg(payload_pos, std::ios::beg);
                    ifs.read(reinterpret_cast<char*>(buf), std::min<int64_t>(36, next_pos - payload_pos));
                    uint8_t ver = buf[0];
                    if (ver == 0) {
                        uint32_t ts = read_be32(buf + 12);
                        uint32_t d = read_be32(buf + 16);
                        if (ts > 0 && d > 0) dur = static_cast<int>(d / ts);
                    } else if (ver == 1 && next_pos - payload_pos >= 36) {
                        uint32_t ts = read_be32(buf + 20);
                        uint64_t d = read_be64(buf + 24);
                        if (ts > 0 && d > 0) dur = static_cast<int>(d / ts);
                    }
                } else if (t == "tkhd" && next_pos - payload_pos >= 84) {
                    unsigned char buf[96]{};
                    int64_t rlen = std::min<int64_t>(96, next_pos - payload_pos);
                    ifs.seekg(payload_pos, std::ios::beg);
                    ifs.read(reinterpret_cast<char*>(buf), rlen);
                    uint8_t ver = buf[0];
                    int64_t wh_off = (ver == 1) ? 88 : 76;
                    if (wh_off + 8 <= rlen) {
                        int tw = static_cast<int>(read_be32(buf + wh_off) >> 16);
                        int th = static_cast<int>(read_be32(buf + wh_off + 4) >> 16);
                        if (tw > w && th > h && tw <= 8192 && th <= 8192) {
                            w = tw;
                            h = th;
                        }
                    }
                }
                pos = next_pos;
            }
        };
        scan_boxes(0, fsize, 0);
        if (w > 0 && h > 0) { out_width = w; out_height = h; }
        if (dur > 0) { out_duration = dur; }
        return (w > 0 && h > 0) || (dur > 0);
    }

    static json build_tdlib_upload_content(const UploadJob& snapshot, const std::string& abs_path, bool legacy_unwrapped = false) {
        const std::string ext = ext_lower_of(snapshot.file_name);
        json file_obj = {{"@type", "inputFileLocal"}, {"path", abs_path}};
        json cap_obj = make_formatted_text(snapshot.caption, snapshot.caption_entities);

        if (snapshot.send_mode == "media") {
            if (ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "webp" || ext == "bmp") {
                if (legacy_unwrapped) {
                    return json{
                        {"@type", "inputMessagePhoto"},
                        {"photo", file_obj},
                        {"width", snapshot.width},
                        {"height", snapshot.height},
                        {"caption", cap_obj}
                    };
                }
                return json{
                    {"@type", "inputMessagePhoto"},
                    {"photo", {{"@type", "inputPhoto"}, {"photo", file_obj}, {"width", snapshot.width}, {"height", snapshot.height}}},
                    {"caption", cap_obj}
                };
            }
            if (ext == "gif") {
                if (legacy_unwrapped) {
                    return json{
                        {"@type", "inputMessageAnimation"},
                        {"animation", file_obj},
                        {"caption", cap_obj}
                    };
                }
                return json{
                    {"@type", "inputMessageAnimation"},
                    {"animation", {{"@type", "inputAnimation"}, {"animation", file_obj}}},
                    {"caption", cap_obj}
                };
            }
            if (ext == "mp4" || ext == "mkv" || ext == "mov" || ext == "webm" || ext == "avi" || ext == "m4v") {
                // Issue #33 & #42: Exact upstream td_api.tl v1.8.71 schema + native Windows Media Foundation inputThumbnail
                json thumb_obj = nullptr;
                if (!snapshot.thumb_path.empty()) {
                    thumb_obj = json{
                        {"@type", "inputThumbnail"},
                        {"thumbnail", {{"@type", "inputFileLocal"}, {"path", snapshot.thumb_path}}},
                        {"width", snapshot.thumb_width > 0 ? snapshot.thumb_width : 320},
                        {"height", snapshot.thumb_height > 0 ? snapshot.thumb_height : 180}
                    };
                }
                if (legacy_unwrapped) {
                    json res = {
                        {"@type", "inputMessageVideo"},
                        {"video", file_obj},
                        {"duration", snapshot.duration},
                        {"width", snapshot.width},
                        {"height", snapshot.height},
                        {"supports_streaming", true},
                        {"caption", cap_obj}
                    };
                    if (!thumb_obj.is_null()) res["thumbnail"] = thumb_obj;
                    return res;
                }
                json inner = {
                    {"@type", "inputVideo"},
                    {"video", file_obj},
                    {"duration", snapshot.duration},
                    {"width", snapshot.width},
                    {"height", snapshot.height},
                    {"supports_streaming", true}
                };
                if (!thumb_obj.is_null()) inner["thumbnail"] = thumb_obj;
                return json{
                    {"@type", "inputMessageVideo"},
                    {"video", inner},
                    {"caption", cap_obj}
                };
            }
            if (ext == "mp3" || ext == "flac" || ext == "ogg" || ext == "wav" || ext == "m4a" || ext == "aac" || ext == "opus") {
                // Issue #33: Exact upstream td_api.tl v1.8.71 schema: inputMessageAudio -> audio:inputAudio
                if (legacy_unwrapped) {
                    return json{
                        {"@type", "inputMessageAudio"},
                        {"audio", file_obj},
                        {"duration", snapshot.duration},
                        {"caption", cap_obj}
                    };
                }
                return json{
                    {"@type", "inputMessageAudio"},
                    {"audio", {
                        {"@type", "inputAudio"},
                        {"audio", file_obj},
                        {"duration", snapshot.duration}
                    }},
                    {"caption", cap_obj}
                };
            }
        }
        // Issue #33: Exact upstream td_api.tl v1.8.71 schema: inputMessageDocument -> document:inputDocument
        if (legacy_unwrapped) {
            return json{
                {"@type", "inputMessageDocument"},
                {"document", file_obj},
                {"caption", cap_obj}
            };
        }
        return json{
            {"@type", "inputMessageDocument"},
            {"document", {
                {"@type", "inputDocument"},
                {"document", file_obj},
                {"disable_content_type_detection", false}
            }},
            {"caption", cap_obj}
        };
    }

    static int64_t normalize_td_reply_id(int64_t reply_mid) {
        if (reply_mid <= 0) return 0;
        // Guard against double-shifting if already a TDLib message_id (>= 2^20)
        return (reply_mid >= (int64_t{1} << 20)) ? reply_mid : (reply_mid << 20);
    }

    void run_single_upload_slot(UploadJob snapshot) {
        auto now_sec = []() {
            return std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
        };
        const std::string cur_id = snapshot.id;
        auto is_permanent_upload_error = [](const std::string& m) -> bool {
            return m.find("InputFile is not specified") != std::string::npos ||
                   m.find("Unexpected type") != std::string::npos ||
                   m.find("Failed to parse") != std::string::npos ||
                   m.find("FILE_TOO_BIG") != std::string::npos ||
                   m.find("FILE_PARTS_INVALID") != std::string::npos ||
                   m.find("MEDIA_INVALID") != std::string::npos ||
                   m.find("MEDIA_EMPTY") != std::string::npos ||
                   m.find("CHAT_WRITE_FORBIDDEN") != std::string::npos ||
                   m.find("MESSAGE_ID_INVALID") != std::string::npos;
        };
        auto schedule_retry_or_fail = [&](const std::string& err_msg) {
            auto rs = cfg_.get_runtime();
            int retry_iv = std::clamp(rs.upload_retry_interval_sec, 3, 600);
            int max_ret = std::clamp(rs.upload_max_retries, 0, 100);
            const bool permanent = is_permanent_upload_error(err_msg);
            {
                std::lock_guard<std::mutex> lk(uploads_mu_);
                for (auto& j : upload_jobs_) {
                    if (j.id == cur_id && j.status == "uploading") {
                        j.retry_count += 1;
                        j.retry_interval_sec = retry_iv;
                        j.error = err_msg;
                        if (permanent || (max_ret > 0 && j.retry_count >= max_ret)) {
                            j.status = "failed";
                            j.next_retry_at = 0;
                            hub_.log("ERROR", "Upload #" + std::to_string(j.seq) + " (" + j.file_name + ") failed" +
                                     (permanent ? " (permanent error, not retrying): " : (" after " + std::to_string(j.retry_count) + " attempts: ")) + err_msg);
                        } else {
                            j.status = "retrying";
                            j.next_retry_at = now_sec() + retry_iv;
                            hub_.log("WARN", "Upload #" + std::to_string(j.seq) + " (" + j.file_name + ") failed (" + err_msg + "); retrying in " + std::to_string(retry_iv) + "s");
                        }
                        break;
                    }
                }
            }
            broadcast_upload_sync(true);
        };

        int cid = browser_client_id();
        if (cid < 0 || !lib_.is_loaded()) {
            schedule_retry_or_fail("TDLib userbot not connected");
            return;
        }
        std::error_code ec;
        std::filesystem::path fpath = utf8_to_fs_path(snapshot.local_path);
        if (!fpath.is_absolute()) fpath = std::filesystem::absolute(fpath, ec);
        std::string orig_abs_path = fs_path_to_utf8(fpath);
        if (!std::filesystem::exists(fpath, ec) || std::filesystem::file_size(fpath, ec) == 0) {
            schedule_retry_or_fail("Local staged file missing or empty: " + orig_abs_path);
            return;
        }
        std::string abs_path = create_fresh_upload_hardlink(fpath, cur_id);
        {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            for (auto& j : upload_jobs_) {
                if (j.id == cur_id) {
                    j.local_path = orig_abs_path;
                    j.effective_upload_path = abs_path;
                }
            }
        }
        if (upload_proxy_.is_running()) activate_role_proxy_on_client(cid, "upload");
        send_sync(cid, {{"@type", "getChat"}, {"chat_id", snapshot.td_chat_id}}, 5000);
        int64_t rtd = normalize_td_reply_id(snapshot.reply_to_message_id);
        if (rtd > 0) {
            // Warm TDLib message cache so reply_to is never silently dropped
            send_sync(cid, {{"@type", "getMessage"}, {"chat_id", snapshot.td_chat_id}, {"message_id", rtd}}, 3000);
        }

        // Issue #24 & #42: Auto-probe video dimensions/duration & extract real JPEG thumbnail via Windows Native Media Foundation + WIC (0 KB external exe)
        std::string cleanup_thumb_path;
        struct ThumbCleanupGuard {
            std::string* p = nullptr;
            ~ThumbCleanupGuard() {
                if (p && !p->empty()) {
                    std::error_code ec;
                    std::filesystem::remove(utf8_to_fs_path(*p), ec);
                }
            }
        } thumb_cleanup_guard{&cleanup_thumb_path};
        {
            const std::string ext_p = ext_lower_of(snapshot.file_name);
            const bool is_vid_ext = (ext_p == "mp4" || ext_p == "m4v" || ext_p == "mov" || ext_p == "mkv" || ext_p == "webm" || ext_p == "avi");
            if (is_vid_ext && snapshot.send_mode == "media") {
                if (snapshot.width <= 0 || snapshot.height <= 0 || snapshot.duration <= 0) {
                    if (ext_p == "mp4" || ext_p == "m4v" || ext_p == "mov") {
                        probe_mp4_metadata(abs_path, snapshot.width, snapshot.height, snapshot.duration);
                    }
                }
                tsb::ExtractedVideoThumb vt;
                if (tsb::extract_video_thumbnail_jpeg(abs_path, vt) && !vt.thumb_path.empty()) {
                    snapshot.thumb_path = vt.thumb_path;
                    snapshot.thumb_width = vt.thumb_width;
                    snapshot.thumb_height = vt.thumb_height;
                    cleanup_thumb_path = vt.thumb_path;
                    if (snapshot.width <= 0 && vt.video_width > 0) snapshot.width = vt.video_width;
                    if (snapshot.height <= 0 && vt.video_height > 0) snapshot.height = vt.video_height;
                    if (snapshot.duration <= 0 && vt.video_duration_sec > 0) snapshot.duration = vt.video_duration_sec;
                    hub_.log("INFO", "Extracted native video thumbnail (" + std::to_string(vt.thumb_width) + "x" +
                                     std::to_string(vt.thumb_height) + ", " + vt.method + ") for " + snapshot.file_name);
                }
            }
        }

        // Issue #21: Route Replace Media through preliminaryUploadFile + Upload Queue tracking + editMessageMedia
        if (snapshot.edit_message_id > 0) {
            std::string ftype = "fileTypeDocument";
            if (snapshot.send_mode == "media") {
                std::string ext = ext_lower_of(snapshot.file_name);
                if (ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "webp" || ext == "bmp")
                    ftype = "fileTypePhoto";
                else
                    ftype = "fileTypeVideo";
            }
            json pre_req = {
                {"@type", "preliminaryUploadFile"},
                {"file", {{"@type", "inputFileLocal"}, {"path", abs_path}}},
                {"file_type", {{"@type", ftype}}},
                {"priority", 32}
            };
            auto pre_res = send_sync(cid, pre_req, 15000);
            const int pfid = (pre_res && pre_res->value("@type", "") == "file") ? pre_res->value("id", 0) : 0;
            if (!pre_res || pre_res->value("@type", "") != "file" || pfid <= 0) {
                int ecode = (pre_res && pre_res->value("@type", "") == "error") ? pre_res->value("code", 0) : 0;
                std::string em = (pre_res && pre_res->value("@type", "") == "error")
                    ? pre_res->value("message", "preliminaryUploadFile failed")
                    : "preliminaryUploadFile timed out";
                std::string full_err = (ecode > 0 ? ("[Telegram " + std::to_string(ecode) + "] ") : "") + em;
                schedule_retry_or_fail(full_err);
                return;
            }
            const bool has_remote = pre_res->contains("remote") && (*pre_res)["remote"].is_object();
            const bool pre_is_active = has_remote && (*pre_res)["remote"].value("is_uploading_active", false);
            const std::string rem_id = has_remote ? (*pre_res)["remote"].value("id", "") : "";
            const bool already_up = has_remote && (*pre_res)["remote"].value("is_uploading_completed", false)
                                    && !pre_is_active && rem_id.size() >= 48;
            {
                std::lock_guard<std::mutex> lk(uploads_mu_);
                for (auto& j : upload_jobs_) {
                    if (j.id == cur_id) {
                        j.td_file_id = pfid;
                        if (already_up) {
                            j.uploaded_bytes = j.total_bytes;
                            j.progress_pct = 99.0;
                        }
                        break;
                    }
                }
            }
            broadcast_upload_sync(true);

            // Wait for preliminaryUploadFile bytes to finish uploading (tracked live by handle_update_file -> 0 tdlib_file_unmatched!)
            const uint64_t my_cancel_gen = upload_cancel_gen_.load();
            bool upload_ok = already_up;
            for (int ticks = 0; ticks < 36000 && !upload_ok; ++ticks) {
                if (!running_.load() || upload_cancel_gen_.load() != my_cancel_gen) {
                    if (pfid > 0 && cid >= 0 && lib_.is_loaded()) {
                        lib_.send(cid, json{{"@type", "cancelPreliminaryUploadFile"}, {"file_id", pfid}}.dump());
                        lib_.send(cid, json{{"@type", "deleteFile"}, {"file_id", pfid}}.dump());
                    }
                    return;
                }
                std::string cur_st;
                double cur_pct = 0.0;
                int64_t cur_up = 0, cur_tot = 0;
                {
                    std::lock_guard<std::mutex> lk(uploads_mu_);
                    for (const auto& j : upload_jobs_) {
                        if (j.id == cur_id) {
                            cur_st = j.status;
                            cur_pct = j.progress_pct;
                            cur_up = j.uploaded_bytes;
                            cur_tot = j.total_bytes;
                            break;
                        }
                    }
                }
                if (cur_st != "uploading") {
                    if (pfid > 0 && cid >= 0 && lib_.is_loaded()) {
                        lib_.send(cid, json{{"@type", "cancelPreliminaryUploadFile"}, {"file_id", pfid}}.dump());
                    }
                    return;
                }
                if (cur_tot > 0 && cur_up >= cur_tot && cur_pct >= 99.0) {
                    upload_ok = true;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (!upload_ok) {
                schedule_retry_or_fail("Replacement file upload timed out");
                return;
            }

            // Now commit editMessageMedia (file bytes are already on Telegram DC -> completes instantaneously!)
            int64_t td_msg_id = snapshot.edit_message_id << 20;
            // Issue #41: NEVER automatically wipe or overwrite an existing message caption on Replace Media!
            if (snapshot.preserve_existing_caption) {
                auto orig_msg = send_sync(cid, {{"@type", "getMessage"}, {"chat_id", snapshot.td_chat_id}, {"message_id", td_msg_id}}, 5000);
                if (orig_msg && orig_msg->value("@type", "") == "message" &&
                    orig_msg->contains("content") && (*orig_msg)["content"].is_object()) {
                    const auto& content = (*orig_msg)["content"];
                    if (content.contains("caption") && content["caption"].is_object()) {
                        snapshot.caption = content["caption"].value("text", "");
                        if (content["caption"].contains("entities") && content["caption"]["entities"].is_array()) {
                            snapshot.caption_entities = content["caption"]["entities"];
                        }
                    }
                }
            }
            auto make_edit_req = [&](bool legacy_unwrapped) {
                return json{
                    {"@type", "editMessageMedia"},
                    {"chat_id", snapshot.td_chat_id},
                    {"message_id", td_msg_id},
                    {"input_message_content", build_tdlib_upload_content(snapshot, abs_path, legacy_unwrapped)}
                };
            };
            auto eres = send_sync(cid, make_edit_req(false), 60000);
            if (eres && eres->value("@type", "") == "error") {
                std::string em = eres->value("message", "");
                if (em.find("InputFile is not specified") != std::string::npos ||
                    em.find("Unexpected type") != std::string::npos ||
                    em.find("Failed to parse") != std::string::npos) {
                    eres = send_sync(cid, make_edit_req(true), 60000);
                }
            }
            if (!eres || eres->value("@type", "") == "error") {
                int ecode = eres ? eres->value("code", 0) : 0;
                std::string em = eres ? eres->value("message", "editMessageMedia failed") : "editMessageMedia timed out";
                std::string full_err = (ecode > 0 ? ("[Telegram " + std::to_string(ecode) + "] ") : "") + em;
                hub_.log("ERROR", "editMessageMedia failed (msg_id=" + std::to_string(snapshot.edit_message_id) + "): " + full_err);
                schedule_retry_or_fail(full_err);
                return;
            }
            {
                std::lock_guard<std::mutex> lk(uploads_mu_);
                for (auto& j : upload_jobs_) {
                    if (j.id == cur_id) {
                        j.uploaded_bytes = j.total_bytes;
                        j.progress_pct = 100.0;
                        j.speed_bps = 0.0;
                        j.eta_sec = 0.0;
                        j.status = "completed";
                        j.error.clear();
                        break;
                    }
                }
            }
            invalidate_items_cache();
            hub_.log("INFO", "Replaced attachment on message #" + std::to_string(snapshot.edit_message_id) + " with " + snapshot.file_name);
            hub_.broadcast_event("tg_sync", {{"kind", "edit_media"}, {"chat_id", snapshot.chat_id}, {"message_id", snapshot.edit_message_id}});
            broadcast_upload_sync(true);
            return;
        }

        auto make_send_req = [&](bool legacy_unwrapped) {
            json req = {
                {"@type", "sendMessage"},
                {"chat_id", snapshot.td_chat_id},
                {"input_message_content", build_tdlib_upload_content(snapshot, abs_path, legacy_unwrapped)}
            };
            if (rtd > 0) {
                req["reply_to"] = {
                    {"@type", "inputMessageReplyToMessage"},
                    {"message_id", rtd}
                };
            }
            return req;
        };
        auto t_send0 = std::chrono::steady_clock::now();
        // v4.37.0 Fix: Send TDLib 1.8.65+/1.8.71 native wrapped schema (legacy_unwrapped=false) FIRST — zero 400 InputFile errors!
        auto res = send_sync(cid, make_send_req(false), 20000);
        if (res && res->value("@type", "") == "error") {
            std::string em = res->value("message", "");
            if (em.find("InputFile is not specified") != std::string::npos ||
                em.find("Unexpected type") != std::string::npos ||
                em.find("Failed to parse") != std::string::npos) {
                res = send_sync(cid, make_send_req(true), 20000);
            }
        }
        auto send_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t_send0).count();
        hub_.io_trace("UPLOAD", "tdlib_send_rpc", snapshot.file_name, snapshot.total_bytes,
                      {{"duration_ms", send_ms}, {"td_type", res ? res->value("@type", "") : "timeout"},
                       {"td_error", (res && res->value("@type", "") == "error") ? res->value("message", "") : ""}});
        if (!res || res->value("@type", "") == "error") {
            schedule_retry_or_fail(res ? res->value("message", "sendMessage failed") : "sendMessage timed out");
            return;
        }
        int64_t tmid = res->value("id", int64_t{0});
        std::string ferr_tmp;
        auto sent_fi = extract_file_info(*res, ferr_tmp);
        int sent_fid = sent_fi ? sent_fi->td_file_id : 0;
        bool already_sent = !res->contains("sending_state");
        {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            for (auto& j : upload_jobs_) {
                if (j.id == cur_id) {
                    j.td_message_id = tmid;
                    if (sent_fid > 0) j.td_file_id = sent_fid;
                    bool early_ok = false;
                    if (tmid != 0) {
                        if (auto eit = early_send_results_.find(tmid); eit != early_send_results_.end()) {
                            early_ok = eit->second.first;
                            early_send_results_.erase(eit);
                        }
                    }
                    if (already_sent || early_ok) {
                        j.uploaded_bytes = j.total_bytes;
                        j.progress_pct = 100.0;
                        j.status = "completed";
                    }
                }
            }
        }
        hub_.io_trace("UPLOAD", "tdlib_send_started", snapshot.file_name, snapshot.total_bytes,
                      {{"td_msg_id", tmid}, {"td_file_id", sent_fid}, {"reply_to", snapshot.reply_to_message_id}, {"reply_td_id", rtd}, {"send_mode", snapshot.send_mode}});
        broadcast_upload_sync(true);

        std::string final_st = "uploading";
        std::string final_err;
        for (int ticks = 0; ticks < 9000; ++ticks) {
            {
                std::lock_guard<std::mutex> lk(uploads_mu_);
                for (const auto& j : upload_jobs_) {
                    if (j.id == cur_id) { final_st = j.status; final_err = j.error; break; }
                }
            }
            if (final_st != "uploading") break;
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        cleanup_upload_hardlink(abs_path, orig_abs_path);
        if (final_st == "completed" || final_st == "cancelled") {
            if (snapshot.is_staged_temp) remove_file_with_retry(fpath);
            if (sent_fid > 0) send_sync(cid, {{"@type", "deleteFile"}, {"file_id", sent_fid}}, 3000);
            broadcast_upload_sync(true);
        } else if (final_st == "failed_once") {
            {
                std::lock_guard<std::mutex> lk(uploads_mu_);
                for (auto& j : upload_jobs_) { if (j.id == cur_id) j.status = "uploading"; }
            }
            schedule_retry_or_fail(final_err.empty() ? "TDLib message send failed" : final_err);
        } else if (final_st == "uploading") {
            schedule_retry_or_fail("Upload progress timed out");
        }
    }

    // Point 4 & 5: Atomic Telegram sendMessageAlbum worker (2-10 grouped items, preserving exact order + reply_to)
    void run_group_upload_slot(std::vector<UploadJob> group_snaps) {
        if (group_snaps.empty()) return;
        if (group_snaps.size() == 1) {
            run_single_upload_slot(group_snaps[0]);
            return;
        }
        auto now_sec = []() {
            return std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
        };
        auto schedule_group_retry_or_fail = [&](const std::vector<std::string>& ids, const std::string& err_msg) {
            auto rs = cfg_.get_runtime();
            int retry_iv = std::clamp(rs.upload_retry_interval_sec, 3, 600);
            int max_ret = std::clamp(rs.upload_max_retries, 0, 100);
            {
                std::lock_guard<std::mutex> lk(uploads_mu_);
                for (const auto& id : ids) {
                    for (auto& j : upload_jobs_) {
                        if (j.id == id && (j.status == "uploading" || j.status == "failed_once")) {
                            j.retry_count += 1;
                            j.retry_interval_sec = retry_iv;
                            j.error = err_msg;
                            if (max_ret > 0 && j.retry_count >= max_ret) {
                                j.status = "failed";
                                j.next_retry_at = 0;
                            } else {
                                j.status = "retrying";
                                j.next_retry_at = now_sec() + retry_iv;
                            }
                            break;
                        }
                    }
                }
            }
            broadcast_upload_sync(true);
        };

        std::vector<std::string> all_ids;
        for (const auto& s : group_snaps) all_ids.push_back(s.id);

        int cid = browser_client_id();
        if (cid < 0 || !lib_.is_loaded()) {
            schedule_group_retry_or_fail(all_ids, "TDLib userbot not connected");
            return;
        }
        std::vector<UploadJob> valid_snaps;
        std::vector<std::string> orig_abs_paths;
        std::vector<std::string> abs_paths;
        for (auto& s : group_snaps) {
            std::error_code ec;
            std::filesystem::path fp = utf8_to_fs_path(s.local_path);
            if (!fp.is_absolute()) fp = std::filesystem::absolute(fp, ec);
            std::string item_err;
            if (!std::filesystem::exists(fp, ec)) {
                item_err = "Local file missing: " + s.file_name;
            } else {
                int64_t fsz = static_cast<int64_t>(std::filesystem::file_size(fp, ec));
                if (fsz <= 0) item_err = "Local file is empty (0 bytes): " + s.file_name;
                else item_err = check_upload_file_size_error(fsz);
            }
            if (!item_err.empty()) {
                {
                    std::lock_guard<std::mutex> lk(uploads_mu_);
                    for (auto& j : upload_jobs_) {
                        if (j.id == s.id) {
                            j.status = "failed";
                            j.permanent_fail = true;
                            j.error = item_err;
                            j.next_retry_at = 0;
                            break;
                        }
                    }
                }
                hub_.log("WARN", "Isolated failed batch item (" + s.file_name + "): " + item_err);
                hub_.broadcast_event("upload_error", {{"job_id", s.id}, {"file_name", s.file_name}, {"error", item_err}, {"permanent", true}});
                broadcast_upload_sync(true);
                continue;
            }
            std::string orig_u8 = fs_path_to_utf8(fp);
            std::string eff_u8;
            if (s.pre_pipelined && !s.effective_upload_path.empty() && std::filesystem::exists(utf8_to_fs_path(s.effective_upload_path), ec)) {
                eff_u8 = s.effective_upload_path;
            } else {
                eff_u8 = create_fresh_upload_hardlink(fp, s.id);
            }
            valid_snaps.push_back(s);
            orig_abs_paths.push_back(orig_u8);
            abs_paths.push_back(eff_u8);
        }
        if (valid_snaps.empty()) return;
        group_snaps = std::move(valid_snaps);
        all_ids.clear();
        for (const auto& s : group_snaps) all_ids.push_back(s.id);
        if (group_snaps.size() == 1) {
            cleanup_upload_hardlink(abs_paths[0], orig_abs_paths[0]);
            run_single_upload_slot(group_snaps[0]);
            return;
        }
        {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            for (size_t i = 0; i < group_snaps.size(); ++i) {
                for (auto& j : upload_jobs_) {
                    if (j.id == group_snaps[i].id) {
                        j.local_path = orig_abs_paths[i];
                        j.effective_upload_path = abs_paths[i];
                        break;
                    }
                }
            }
        }
        if (upload_proxy_.is_running()) activate_role_proxy_on_client(cid, "upload");
        int64_t td_chat_id = group_snaps[0].td_chat_id;
        int64_t reply_mid = group_snaps[0].reply_to_message_id;
        int64_t rtd = normalize_td_reply_id(reply_mid);
        // v4.45.0 Bug 3 Fix: Defer getChat/getMessage warmup until right before sendMessageAlbum so
        // preliminaryUploadFile begins saturating the uplink IMMEDIATELY at t=0ms with zero initiation delay!

        // v4.42.0 Strict Batch-of-N Barrier Upload Scheduler (Zero Preemption, Zero Byte Loss, Zero Scrambling)
        // Upstream TDLib (FileUploadManager.cpp:22 + ResourceManager.cpp:119-128) allocates its 4 MiB in-flight
        // upload budget via give = min(need, unused). Previous 4s cancelPreliminaryUploadFile round-robin rotation
        // caused scrambled stop-and-go uploading and discarded ~1.55 GiB of unacknowledged chunks across 325 resets.
        // Now: stage ALL N (up to 8) files in Batch K immediately with descending FIFO priority (32..25), never
        // preempt/cancel in-flight uploads so TCP/MTProto saturates cleanly, and enforce a strict batch barrier:
        // wait until ALL files in Batch K finish before staging Batch K+1!
        const uint64_t my_cancel_gen = upload_cancel_gen_.load();
        {
            auto rs_grp = cfg_.get_runtime();
            int grp_conc = std::clamp(rs_grp.effective_concurrent_uploads(), 1, 8);
            if (grp_conc >= 1 && group_snaps.size() >= 2) {
                bool pre_aborted = false;
                bool pre_failed = false;

                auto start_one_fifo = [&](size_t idx, int prio, std::vector<size_t>& batch_active) -> bool {
                    const auto& item = group_snaps[idx];
                    std::string ftype = "fileTypeDocument";
                    if (item.send_mode == "media") {
                        std::string ext = ext_lower_of(item.file_name);
                        if (ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "webp" || ext == "bmp")
                            ftype = "fileTypePhoto";
                        else
                            ftype = "fileTypeVideo";
                    }
                    auto t_pre0 = std::chrono::steady_clock::now();
                    json pre_req = {
                        {"@type", "preliminaryUploadFile"},
                        {"file", {{"@type", "inputFileLocal"}, {"path", abs_paths[idx]}}},
                        {"file_type", {{"@type", ftype}}},
                        {"priority", std::clamp(prio, 1, 32)}
                    };
                    auto pre_res = send_sync(cid, pre_req, 15000);
                    auto pre_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t_pre0).count();
                    const int pfid = (pre_res && pre_res->value("@type", "") == "file") ? pre_res->value("id", 0) : 0;
                    if (upload_cancel_gen_.load() != my_cancel_gen) {
                        if (pfid > 0 && cid >= 0 && lib_.is_loaded()) {
                            lib_.send(cid, json{{"@type", "cancelPreliminaryUploadFile"}, {"file_id", pfid}}.dump());
                            lib_.send(cid, json{{"@type", "deleteFile"}, {"file_id", pfid}}.dump());
                        }
                        pre_aborted = true;
                        return false;
                    }
                    const bool has_remote = pre_res && pre_res->contains("remote") && (*pre_res)["remote"].is_object();
                    const int64_t up_sz = has_remote ? (*pre_res)["remote"].value("uploaded_size", int64_t{0}) : 0;
                    const std::string rem_id = has_remote ? (*pre_res)["remote"].value("id", "") : "";
                    const bool pre_is_active = has_remote && (*pre_res)["remote"].value("is_uploading_active", false);
                    const bool already_up = has_remote && (*pre_res)["remote"].value("is_uploading_completed", false)
                                            && !pre_is_active && rem_id.size() >= 48;
                    hub_.io_trace("UPLOAD", "tdlib_pre_upload", item.file_name, item.total_bytes,
                                  {{"fifo_idx", idx}, {"priority", prio}, {"grp_conc", grp_conc}, {"duration_ms", pre_ms},
                                   {"td_file_id", pfid}, {"already_up", already_up}, {"uploaded_size", up_sz},
                                   {"remote_id_len", static_cast<int>(rem_id.size())},
                                   {"active_window", static_cast<int>(batch_active.size()) + (already_up ? 0 : 1)},
                                   {"td_type", pre_res ? pre_res->value("@type", "") : "timeout"},
                                   {"td_error", (pre_res && pre_res->value("@type", "") == "error") ? pre_res->value("message", "") : ""}});
                    if (!pre_res || pre_res->value("@type", "") != "file" || pfid <= 0) {
                        int ecode = (pre_res && pre_res->value("@type", "") == "error") ? pre_res->value("code", 0) : 0;
                        std::string em = (pre_res && pre_res->value("@type", "") == "error")
                            ? pre_res->value("message", "preliminaryUploadFile failed")
                            : "preliminaryUploadFile timed out";
                        std::string full_err = (ecode > 0 ? ("[Telegram " + std::to_string(ecode) + "] ") : "") + em;
                        const bool perm = is_permanent_tdlib_error(ecode, em);
                        {
                            std::lock_guard<std::mutex> lk(uploads_mu_);
                            for (auto& j : upload_jobs_) {
                                if (j.id == item.id) {
                                    j.status = "failed";
                                    j.permanent_fail = perm;
                                    j.error = full_err;
                                    j.next_retry_at = 0;
                                    break;
                                }
                            }
                        }
                        hub_.log("ERROR", "Isolated failed upload item (" + item.file_name + "): " + full_err);
                        hub_.broadcast_event("upload_error", {{"job_id", item.id}, {"file_name", item.file_name}, {"error", full_err}, {"permanent", perm}});
                        broadcast_upload_sync(true);
                        return true;
                    }
                    {
                        std::lock_guard<std::mutex> lk(uploads_mu_);
                        for (auto& j : upload_jobs_) {
                            if (j.id == item.id) {
                                j.td_file_id = pfid;
                                if (already_up) {
                                    j.uploaded_bytes = j.total_bytes;
                                    j.progress_pct = 99.0;
                                } else if (up_sz > j.uploaded_bytes && j.total_bytes > 0) {
                                    j.uploaded_bytes = std::min(up_sz, j.total_bytes);
                                    j.progress_pct = std::min(99.5, (static_cast<double>(j.uploaded_bytes) * 100.0) / static_cast<double>(j.total_bytes));
                                }
                                break;
                            }
                        }
                    }
                    if (already_up) broadcast_upload_sync(true);
                    if (!already_up) batch_active.push_back(idx);
                    return true;
                };

                // v4.47.0 Upload Engineering:
                // 1) Cross-Group Pre-Upload Pipelining (default ON): borrow freed slots while Group K finishes to pre-upload Group K+1 (strict FIFO commit!)
                // 2) Hybrid 4+4 Staggered Mode (default OFF): start base_wave files, launch next base_wave once active files reach >=50% (up to min(8, base_wave*2))
                const bool use_cross_pipeline = rs_grp.upload_cross_group_pipeline;
                const bool use_staggered = rs_grp.upload_staggered_hybrid && grp_conc >= 2;
                const int base_wave = use_staggered ? (grp_conc <= 4 ? grp_conc : std::max(1, grp_conc / 2)) : grp_conc;
                const int max_win_cap = use_staggered ? std::min(8, base_wave * 2) : grp_conc;
                int current_allowed_slots = base_wave;

                std::vector<size_t> active_window;
                std::vector<std::string> cross_pipelined_ids;
                size_t next_idx = 0;
                auto t_win0 = std::chrono::steady_clock::now();

                auto start_cross_group_next = [&]() -> bool {
                    if (!use_cross_pipeline || pre_aborted || pre_failed) return false;
                    UploadJob next_job;
                    bool found = false;
                    {
                        std::lock_guard<std::mutex> lk(uploads_mu_);
                        for (auto& j : upload_jobs_) {
                            if (j.status == "queued" && !j.pre_pipelined && j.td_file_id == 0 &&
                                !j.group_id.empty() && j.group_id != group_snaps[0].group_id) {
                                j.pre_pipelined = true;
                                next_job = j;
                                found = true;
                                break;
                            }
                        }
                    }
                    if (!found) return false;
                    std::error_code ec;
                    std::filesystem::path fp = utf8_to_fs_path(next_job.local_path);
                    if (!fp.is_absolute()) fp = std::filesystem::absolute(fp, ec);
                    if (!std::filesystem::exists(fp, ec) || std::filesystem::file_size(fp, ec) == 0) {
                        std::lock_guard<std::mutex> lk(uploads_mu_);
                        for (auto& j : upload_jobs_) if (j.id == next_job.id) { j.pre_pipelined = false; break; }
                        return false;
                    }
                    std::string eff_u8 = create_fresh_upload_hardlink(fp, next_job.id);
                    std::string ftype = "fileTypeDocument";
                    if (next_job.send_mode == "media") {
                        std::string ext = ext_lower_of(next_job.file_name);
                        ftype = (ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "webp" || ext == "bmp") ? "fileTypePhoto" : "fileTypeVideo";
                    }
                    auto pre_res = send_sync(cid, {
                        {"@type", "preliminaryUploadFile"},
                        {"file", {{"@type", "inputFileLocal"}, {"path", eff_u8}}},
                        {"file_type", {{"@type", ftype}}},
                        {"priority", 32}
                    }, 15000);
                    const int pfid = (pre_res && pre_res->value("@type", "") == "file") ? pre_res->value("id", 0) : 0;
                    if (pfid <= 0) {
                        cleanup_upload_hardlink(eff_u8, fs_path_to_utf8(fp));
                        std::lock_guard<std::mutex> lk(uploads_mu_);
                        for (auto& j : upload_jobs_) if (j.id == next_job.id) { j.pre_pipelined = false; break; }
                        return false;
                    }
                    {
                        std::lock_guard<std::mutex> lk(uploads_mu_);
                        for (auto& j : upload_jobs_) {
                            if (j.id == next_job.id) {
                                j.effective_upload_path = eff_u8;
                                j.td_file_id = pfid;
                                break;
                            }
                        }
                    }
                    cross_pipelined_ids.push_back(next_job.id);
                    hub_.io_trace("UPLOAD", "tdlib_cross_group_pipeline", next_job.file_name, next_job.total_bytes,
                                  {{"borrowed_from_group", group_snaps[0].group_id}, {"target_group", next_job.group_id},
                                   {"td_file_id", pfid}, {"active_in_group_k", active_window.size()},
                                   {"cross_pipelined_count", cross_pipelined_ids.size()}});
                    broadcast_upload_sync(true);
                    return true;
                };

                auto refill_window = [&](bool is_initial) {
                    while (!pre_aborted && !pre_failed &&
                           active_window.size() < static_cast<size_t>(current_allowed_slots) &&
                           next_idx < group_snaps.size()) {
                        if (upload_cancel_gen_.load() != my_cancel_gen) { pre_aborted = true; break; }
                        const size_t idx = next_idx++;
                        bool still_queued = false;
                        bool already_pre_started = false;
                        bool already_pre_done = false;
                        {
                            std::lock_guard<std::mutex> lk(uploads_mu_);
                            for (const auto& j : upload_jobs_) {
                                if (j.id == group_snaps[idx].id && j.status == "uploading") {
                                    still_queued = true;
                                    if (j.td_file_id > 0) {
                                        already_pre_started = true;
                                        already_pre_done = (j.total_bytes > 0 && j.uploaded_bytes >= j.total_bytes);
                                    }
                                    break;
                                }
                            }
                        }
                        if (!still_queued) continue;
                        if (already_pre_started) {
                            if (!already_pre_done) active_window.push_back(idx);
                            hub_.io_trace("UPLOAD", "tdlib_pipeline_hit", group_snaps[idx].file_name,
                                          static_cast<int64_t>(already_pre_done ? 1 : 0),
                                          {{"fifo_idx", idx}, {"already_done", already_pre_done}});
                            continue;
                        }
                        if (!start_one_fifo(idx, 32, active_window)) {
                            if (!pre_aborted) pre_failed = true;
                            break;
                        }
                        if (!is_initial) {
                            hub_.io_trace("UPLOAD", "tdlib_window_refill", group_snaps[idx].file_name,
                                          static_cast<int64_t>(active_window.size()),
                                          {{"fifo_idx", idx}, {"active_window", active_window.size()}, {"grp_conc", max_win_cap}});
                        }
                    }
                    // Cross-Group Pre-Upload Pipelining: if Group K has no more unstarted files and has free slots, pre-upload Group K+1!
                    if (use_cross_pipeline && !pre_aborted && !pre_failed && next_idx >= group_snaps.size()) {
                        while ((active_window.size() + cross_pipelined_ids.size()) < static_cast<size_t>(max_win_cap)) {
                            if (!start_cross_group_next()) break;
                        }
                    }
                };

                refill_window(true);
                hub_.io_trace("UPLOAD", "tdlib_batch_staged", group_snaps[0].group_id,
                              static_cast<int64_t>(active_window.size()),
                              {{"scheduler", use_staggered ? "staggered_hybrid" : "sliding_window"},
                               {"cross_group_pipeline", use_cross_pipeline},
                               {"staged_active", active_window.size()},
                               {"next_idx", next_idx}, {"total_items", group_snaps.size()}, {"grp_conc", max_win_cap}});

                while (!pre_aborted && !pre_failed && (!active_window.empty() || next_idx < group_snaps.size())) {
                    if (upload_cancel_gen_.load() != my_cancel_gen) { pre_aborted = true; break; }
                    std::this_thread::sleep_for(std::chrono::milliseconds(80));
                    std::vector<size_t> still_active;
                    double min_active_pct = 100.0;
                    {
                        std::lock_guard<std::mutex> lk(uploads_mu_);
                        for (size_t aidx : active_window) {
                            const auto& aid = group_snaps[aidx].id;
                            for (const auto& j : upload_jobs_) {
                                if (j.id == aid) {
                                    if (j.status == "uploading" && !(j.progress_pct >= 99.0 && j.uploaded_bytes >= j.total_bytes && j.total_bytes > 0)) {
                                        still_active.push_back(aidx);
                                        if (j.progress_pct < min_active_pct) min_active_pct = j.progress_pct;
                                    }
                                    break;
                                }
                            }
                        }
                    }
                    // Hybrid 4+4 Staggered Mode: once active wave reaches >= 50%, expand window to max_win_cap!
                    if (use_staggered && current_allowed_slots < max_win_cap && (still_active.empty() || min_active_pct >= 50.0)) {
                        current_allowed_slots = max_win_cap;
                        hub_.io_trace("UPLOAD", "tdlib_stagger_wave_open", group_snaps[0].group_id,
                                      static_cast<int64_t>(current_allowed_slots),
                                      {{"min_active_pct", min_active_pct}, {"base_wave", base_wave}, {"max_win_cap", max_win_cap}});
                    }
                    const bool slot_freed = still_active.size() < active_window.size();
                    active_window = std::move(still_active);
                    if (slot_freed || active_window.size() < static_cast<size_t>(current_allowed_slots)) {
                        refill_window(false);
                    }
                }
                auto win_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - t_win0).count();
                hub_.io_trace("UPLOAD", "tdlib_batch_completed", group_snaps[0].group_id,
                              static_cast<int64_t>(group_snaps.size()),
                              {{"scheduler", "sliding_window"}, {"duration_ms", win_ms}, {"aborted", pre_aborted}});
                if (pre_aborted || upload_cancel_gen_.load() != my_cancel_gen) return;
            }
        }

        // Filter out any individual items the user cancelled & removed during pre-upload
        {
            std::vector<UploadJob> surviving_snaps;
            std::vector<std::string> surviving_paths;
            std::vector<std::string> surviving_ids;
            {
                std::lock_guard<std::mutex> lk(uploads_mu_);
                for (size_t i = 0; i < group_snaps.size(); ++i) {
                    for (const auto& j : upload_jobs_) {
                        if (j.id == group_snaps[i].id && j.status == "uploading") {
                            surviving_snaps.push_back(group_snaps[i]);
                            surviving_paths.push_back(abs_paths[i]);
                            surviving_ids.push_back(group_snaps[i].id);
                            break;
                        }
                    }
                }
            }
            if (surviving_snaps.empty()) return;
            if (surviving_snaps.size() == 1) {
                run_single_upload_slot(surviving_snaps[0]);
                return;
            }
            group_snaps = std::move(surviving_snaps);
            abs_paths = std::move(surviving_paths);
            all_ids = std::move(surviving_ids);
        }

        // Warm TDLib chat/reply message cache right before committing the album (zero startup delay during upload)
        send_sync(cid, {{"@type", "getChat"}, {"chat_id", td_chat_id}}, 3000);
        if (rtd > 0) {
            send_sync(cid, {{"@type", "getMessage"}, {"chat_id", td_chat_id}, {"message_id", rtd}}, 2000);
        }

        auto make_album_req = [&](bool legacy_unwrapped) {
            json contents = json::array();
            for (size_t i = 0; i < group_snaps.size(); ++i) {
                contents.push_back(build_tdlib_upload_content(group_snaps[i], abs_paths[i], legacy_unwrapped));
            }
            json req = {
                {"@type", "sendMessageAlbum"},
                {"chat_id", td_chat_id},
                {"input_message_contents", contents}
            };
            if (rtd > 0) {
                req["reply_to"] = {
                    {"@type", "inputMessageReplyToMessage"},
                    {"message_id", rtd}
                };
            }
            return req;
        };

        auto t_alb0 = std::chrono::steady_clock::now();
        // v4.37.0 Fix: Send TDLib 1.8.65+/1.8.71 native wrapped schema (legacy_unwrapped=false) FIRST — zero 400 InputFile errors!
        auto res = send_sync(cid, make_album_req(false), 30000);
        if (res && res->value("@type", "") == "error") {
            std::string em = res->value("message", "");
            if (em.find("InputFile is not specified") != std::string::npos ||
                em.find("Unexpected type") != std::string::npos ||
                em.find("Failed to parse") != std::string::npos) {
                res = send_sync(cid, make_album_req(true), 30000);
            }
        }
        auto alb_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t_alb0).count();
        hub_.io_trace("UPLOAD", "tdlib_album_rpc", group_snaps[0].group_id, static_cast<int64_t>(group_snaps.size()),
                      {{"duration_ms", alb_ms}, {"td_type", res ? res->value("@type", "") : "timeout"},
                       {"td_error", (res && res->value("@type", "") == "error") ? res->value("message", "") : ""}});
        if (!res || res->value("@type", "") == "error" || !res->contains("messages") || !(*res)["messages"].is_array()) {
            schedule_group_retry_or_fail(all_ids, res ? res->value("message", "sendMessageAlbum failed") : "sendMessageAlbum timed out");
            return;
        }

        const auto& msgs = (*res)["messages"];
        std::vector<int> sent_fids(group_snaps.size(), 0);
        auto now_alb_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        auto extract_remote_state = [](const json& m, int64_t& up_sz, bool& up_act, bool& up_done) {
            up_sz = 0; up_act = false; up_done = false;
            if (!m.contains("content") || !m["content"].is_object()) return;
            const auto& c = m["content"];
            const json* fobj = nullptr;
            if (c.contains("document") && c["document"].is_object() && c["document"].contains("document")) fobj = &c["document"]["document"];
            else if (c.contains("video") && c["video"].is_object() && c["video"].contains("video")) fobj = &c["video"]["video"];
            else if (c.contains("audio") && c["audio"].is_object() && c["audio"].contains("audio")) fobj = &c["audio"]["audio"];
            else if (c.contains("animation") && c["animation"].is_object() && c["animation"].contains("animation")) fobj = &c["animation"]["animation"];
            if (fobj && fobj->is_object() && fobj->contains("remote") && (*fobj)["remote"].is_object()) {
                const auto& r = (*fobj)["remote"];
                up_sz = r.value("uploaded_size", int64_t{0});
                up_act = r.value("is_uploading_active", false);
                up_done = r.value("is_uploading_completed", false);
            }
        };
        {
            std::lock_guard<std::mutex> lk(uploads_mu_);
            for (size_t i = 0; i < group_snaps.size() && i < msgs.size(); ++i) {
                const auto& m = msgs[i];
                if (!m.is_object()) continue;
                int64_t tmid = m.value("id", int64_t{0});
                std::string ferr_tmp;
                auto sent_fi = extract_file_info(m, ferr_tmp);
                int sfid = sent_fi ? sent_fi->td_file_id : 0;
                sent_fids[i] = sfid;
                bool already_sent = !m.contains("sending_state");
                int64_t m_up_sz = 0; bool m_up_act = false; bool m_up_done = false;
                extract_remote_state(m, m_up_sz, m_up_act, m_up_done);
                for (auto& j : upload_jobs_) {
                    if (j.id == group_snaps[i].id) {
                        j.td_message_id = tmid;
                        if (sfid > 0) j.td_file_id = sfid;
                        bool early_ok = false;
                        if (tmid != 0) {
                            if (auto eit = early_send_results_.find(tmid); eit != early_send_results_.end()) {
                                early_ok = eit->second.first;
                                early_send_results_.erase(eit);
                            }
                        }
                        if (already_sent || early_ok) {
                            j.uploaded_bytes = j.total_bytes;
                            j.progress_pct = 100.0;
                            j.status = "completed";
                        } else if (!m_up_done && j.total_bytes > 0 && (m_up_act || m_up_sz < j.uploaded_bytes)) {
                            // v4.38.0 Fix: Sync true upload offset immediately if sendMessageAlbum reset a stale remote.id!
                            j.uploaded_bytes = std::min(m_up_sz, j.total_bytes);
                            j.progress_pct = std::clamp(100.0 * static_cast<double>(j.uploaded_bytes) / static_cast<double>(j.total_bytes), 0.0, 99.0);
                            j.started_at_ms = now_alb_ms;
                            j.last_speed_ms = now_alb_ms;
                            j.last_speed_bytes = j.uploaded_bytes;
                            j.speed_bps = 0.0;
                            j.eta_sec = 0.0;
                        }
                        break;
                    }
                }
            }
        }
        hub_.io_trace("UPLOAD", "tdlib_album_started", group_snaps[0].group_id, static_cast<int64_t>(group_snaps.size()),
                      {{"count", group_snaps.size()}, {"reply_to", reply_mid}, {"reply_td_id", rtd}, {"sent_file_ids", sent_fids}});
        broadcast_upload_sync(true);

        // Wait until all members of the album leave "uploading"
        for (int ticks = 0; ticks < 9000; ++ticks) {
            bool any_uploading = false;
            {
                std::lock_guard<std::mutex> lk(uploads_mu_);
                for (const auto& id : all_ids) {
                    for (const auto& j : upload_jobs_) {
                        if (j.id == id && j.status == "uploading") { any_uploading = true; break; }
                    }
                    if (any_uploading) break;
                }
            }
            if (!any_uploading) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }

        // Cleanup completed/cancelled & auto-retry any failed_once members preserving group order
        std::vector<std::string> failed_ids;
        for (size_t i = 0; i < group_snaps.size(); ++i) {
            std::string st;
            {
                std::lock_guard<std::mutex> lk(uploads_mu_);
                for (const auto& j : upload_jobs_) {
                    if (j.id == group_snaps[i].id) { st = j.status; break; }
                }
            }
            cleanup_upload_hardlink(abs_paths[i], group_snaps[i].local_path);
            if (st == "completed" || st == "cancelled") {
                if (group_snaps[i].is_staged_temp) remove_file_with_retry(utf8_to_fs_path(group_snaps[i].local_path));
                if (sent_fids[i] > 0) send_sync(cid, {{"@type", "deleteFile"}, {"file_id", sent_fids[i]}}, 3000);
            } else if (st == "failed_once" || st == "uploading") {
                failed_ids.push_back(group_snaps[i].id);
            }
        }
        if (!failed_ids.empty()) {
            schedule_group_retry_or_fail(failed_ids, "TDLib album item send failed");
        }
        broadcast_upload_sync(true);
    }

    // Point 1: True Concurrent Multi-Slot Upload Dispatcher (1..8 slots, default 4; matches TDLib 4 MiB UploadResourceManager)
    void start_upload_worker_if_needed() {
        if (upload_worker_running_.exchange(true)) return;
        std::thread([this]() {
            auto now_sec = []() {
                return std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
            };
            while (true) {
                auto rs = cfg_.get_runtime();
                int max_slots = std::clamp(rs.effective_concurrent_uploads(), 1, 8);
                int retry_iv = std::clamp(rs.upload_retry_interval_sec, 3, 600);
                int64_t now = now_sec();

                std::vector<UploadJob> single_to_launch;
                std::vector<std::vector<UploadJob>> groups_to_launch;
                bool has_pending_or_retrying = false;

                {
                    std::lock_guard<std::mutex> lk(uploads_mu_);
                    int avail = max_slots - active_upload_slots_.load();
                    std::unordered_set<std::string> seen_groups;

                    // v4.32.0 Point 2 Fix: STRICT FIFO QUEUE ORDER — never scramble across groups or jump ahead!
                    // If an album chunk is currently active, wait for it to finish before launching the next chunk.
                    bool any_group_active = false;
                    for (const auto& j : upload_jobs_) {
                        if (j.status == "uploading" && !j.group_id.empty() && j.group_media && j.group_total >= 2) {
                            any_group_active = true;
                            break;
                        }
                    }
                    for (auto& j : upload_jobs_) {
                        bool is_ready = (j.status == "queued") || (j.status == "retrying" && now >= j.next_retry_at);
                        if (j.status == "retrying" && now < j.next_retry_at) {
                            has_pending_or_retrying = true;
                            continue;
                        }
                        if (!is_ready) continue;
                        has_pending_or_retrying = true;
                        if (avail <= 0) break;

                        if (!j.group_id.empty() && j.group_media && j.group_total >= 2) {
                            // Strictly ONE album chunk at a time so Chunk 1 (Items 1..10) finishes before Chunk 2 (Items 11..15)
                            if (any_group_active || active_upload_slots_.load() > 0 || !groups_to_launch.empty() || !single_to_launch.empty()) {
                                break;
                            }
                            if (seen_groups.count(j.group_id)) continue;
                            seen_groups.insert(j.group_id);
                            std::vector<UploadJob*> members;
                            bool any_active = false;
                            int64_t newest_ts = 0;
                            for (auto& g : upload_jobs_) {
                                if (g.group_id == j.group_id) {
                                    if (g.status == "uploading") any_active = true;
                                    if (g.created_at > newest_ts) newest_ts = g.created_at;
                                    if (g.status == "queued" || (g.status == "retrying" && now >= g.next_retry_at)) {
                                        members.push_back(&g);
                                    }
                                }
                            }
                            if (any_active) break;
                            if (j.group_total > 1 && static_cast<int>(members.size()) < j.group_total && (now - newest_ts) < 3) {
                                break;
                            }
                            std::sort(members.begin(), members.end(), [](const UploadJob* a, const UploadJob* b) {
                                return a->group_index < b->group_index || (a->group_index == b->group_index && a->seq < b->seq);
                            });
                            std::vector<UploadJob> snaps;
                            for (auto* m : members) {
                                m->status = "uploading";
                                m->retry_interval_sec = retry_iv;
                                snaps.push_back(*m);
                            }
                            if (!snaps.empty()) {
                                groups_to_launch.push_back(std::move(snaps));
                                any_group_active = true;
                                break;
                            }
                        } else {
                            // v4.45.0 Smooth Sliding Window: refill any freed slot immediately up to max_slots (8)
                            if (any_group_active || !groups_to_launch.empty()) break;
                            j.status = "uploading";
                            j.retry_interval_sec = retry_iv;
                            single_to_launch.push_back(j);
                            avail -= 1;
                        }
                    }
                }

                for (auto& snap : single_to_launch) {
                    active_upload_slots_.fetch_add(1);
                    std::thread([this, s = std::move(snap)]() {
                        run_single_upload_slot(s);
                        active_upload_slots_.fetch_sub(1);
                    }).detach();
                }
                for (auto& gsnaps : groups_to_launch) {
                    active_upload_slots_.fetch_add(1);
                    std::thread([this, gs = std::move(gsnaps)]() {
                        run_group_upload_slot(gs);
                        active_upload_slots_.fetch_sub(1);
                    }).detach();
                }

                if (single_to_launch.empty() && groups_to_launch.empty()) {
                    if (has_pending_or_retrying || active_upload_slots_.load() > 0) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(50));
                        continue;
                    }
                    // v4.47.0 Bug 3 Fix: Only switch proxy back to "general" if upload and general use DIFFERENT proxies;
                    // otherwise keep TDLib's warm DC4 upload TCP pool alive so the next upload starts in <100ms!
                    {
                        auto r_now = cfg_.get_runtime();
                        if (r_now.net_iface_upload != r_now.net_iface_download && !r_now.net_iface_download.empty() && r_now.net_iface_download != "auto") {
                            activate_role_proxy_on_client(browser_client_id(), "download");
                        }
                    }
                    upload_worker_running_.store(false);
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
            }
        }).detach();
    }

    bool resolve_public_chat(const std::string& username, int64_t& out_chat_id, std::string& out_title, std::string& err) {
        int cid = browser_client_id();
        if (cid < 0) { err = "TDLib client not connected"; return false; }
        std::string u = username;
        if (!u.empty() && u[0] == '@') u.erase(u.begin());
        auto res = send_sync(cid, {{"@type", "searchPublicChat"}, {"username", u}}, 8000);
        if (!res || res->value("@type", "") != "chat") {
            err = res ? res->value("message", "username not found") : "searchPublicChat timed out";
            return false;
        }
        out_chat_id = res->value("id", int64_t{0});
        out_title = res->value("title", u);
        return out_chat_id != 0;
    }

    static std::string base64_decode(std::string_view in) {
        static constexpr int8_t T[256] = {
            -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
            -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
            -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
            -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
            -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
            -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
            -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
            -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
        };
        std::string out;
        out.reserve((in.size() * 3) / 4);
        int val = 0, valb = -8;
        for (unsigned char c : in) {
            int8_t d = T[c];
            if (d == -1) continue;
            val = (val << 6) + d;
            valb += 6;
            if (valb >= 0) {
                out.push_back(static_cast<char>((val >> valb) & 0xFF));
                valb -= 8;
            }
        }
        return out;
    }

private:
    std::shared_ptr<WorkerInstance> start_bot_worker(const std::string& token, bool is_default,
                                                     const std::string& db_dir, std::string& err) {
        std::filesystem::create_directories(db_dir);
        auto w = std::make_shared<WorkerInstance>();
        w->id = next_worker_id_.fetch_add(1, std::memory_order_relaxed);
        w->td_client_id = lib_.create_client_id();
        w->token = token;
        w->is_default = is_default;
        w->db_dir = db_dir;

        {
            std::lock_guard<std::mutex> lk(clients_mu_);
            clients_by_td_id_[w->td_client_id] = w;
        }

        // Trigger TDLib initialization by sending getOption
        lib_.send(w->td_client_id, json{{"@type", "getOption"}, {"name", "version"}}.dump());
        if (download_proxy_.is_running() && download_proxy_.port() > 0) {
            lib_.send(w->td_client_id, json{
                {"@type", "addProxy"},
                {"proxy", {
                    {"@type", "proxy"},
                    {"server", "127.0.0.1"},
                    {"port", static_cast<int>(download_proxy_.port())},
                    {"type", {{"@type", "proxyTypeSocks5"}, {"username", ""}, {"password", ""}}}
                }},
                {"enable", true}
            }.dump());
            hub_.log("INFO", "Bound new TDLib worker client #" + std::to_string(w->td_client_id) +
                             " to local adapter SOCKS5 proxy 127.0.0.1:" + std::to_string(download_proxy_.port()));
        }

        // Wait up to 30s for authorizationStateReady
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (std::chrono::steady_clock::now() < deadline && running_.load()) {
            if (w->ready.load()) {
                auto me = send_sync(w->td_client_id, {{"@type", "getMe"}}, 8000);
                if (me && me->value("@type", "") == "user") {
                    w->self_id = me->value("id", int64_t{0});
                    if (me->contains("usernames") && (*me)["usernames"].contains("editable_username")) {
                        w->username = (*me)["usernames"].value("editable_username", "");
                    }
                }
                return w;
            }
            if (w->auth_failed.load()) {
                err = w->auth_error.empty() ? "bot token authentication failed" : w->auth_error;
                lib_.send(w->td_client_id, json{{"@type", "close"}}.dump());
                return nullptr;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        err = "TDLib bot authorization timed out (30s)";
        lib_.send(w->td_client_id, json{{"@type", "close"}}.dump());
        return nullptr;
    }

    void receive_loop() {
        while (running_.load(std::memory_order_relaxed)) {
            const char* raw = lib_.receive(0.5);
            if (!raw) continue;
            json msg;
            try { msg = json::parse(raw); } catch (...) { continue; }

            if (msg.contains("@extra") && msg["@extra"].is_string()) {
                std::string extra = msg["@extra"].get<std::string>();
                std::lock_guard<std::mutex> lk(pending_mu_);
                auto it = pending_.find(extra);
                if (it != pending_.end()) {
                    it->second.set_value(msg);
                    pending_.erase(it);
                }
            }

            std::string type = msg.value("@type", "");
            int cid = msg.value("@client_id", -1);
            if (type == "updateAuthorizationState" && cid >= 0) {
                handle_auth_update(cid, msg["authorization_state"]);
            } else if (type == "updateFile" && msg.contains("file")) {
                handle_upload_file_update(msg["file"]);
                file_update_cv_.notify_all();
            } else if (type == "updateNewMessage" && cid >= 0 && msg.contains("message")) {
                json m = msg["message"];
                // v4.30.0 Item 4 Fix: Do NOT leak TDLib local pending/uploading messages into chat feed before updateMessageSendSucceeded!
                bool is_pending_send = m.contains("sending_state") && m["sending_state"].is_object();
                if (!is_pending_send) {
                    int64_t ch_id = m.value("chat_id", int64_t{0});
                    int64_t mid = m.value("id", int64_t{0}) >> 20;
                    invalidate_items_cache();
                    hub_.broadcast_event("tg_sync", {{"kind", "new_message"}, {"chat_id", to_positive_chat_id(ch_id)}, {"td_chat_id", ch_id}, {"message_id", mid}});
                    std::thread([this, cid, m = std::move(m)]() {
                        handle_incoming_message(cid, m);
                    }).detach();
                }
            } else if (type == "updateMessageSendSucceeded") {
                int64_t old_mid = msg.value("old_message_id", int64_t{0});
                int64_t new_mid = (msg.contains("message") && msg["message"].is_object()) ? msg["message"].value("id", int64_t{0}) : 0;
                handle_upload_send_result(old_mid, true, "");
                int64_t ch_id = (msg.contains("message") && msg["message"].is_object()) ? msg["message"].value("chat_id", int64_t{0}) : 0;
                hub_.io_trace("EVENT", "tdlib_event", type, 0,
                              {{"client_id", cid}, {"chat_id", ch_id}, {"old_mid", old_mid}, {"new_mid", new_mid}});
                invalidate_items_cache();
                hub_.broadcast_event("tg_sync", {{"kind", type}, {"chat_id", to_positive_chat_id(ch_id)}, {"td_chat_id", ch_id}});
            } else if (type == "updateMessageSendFailed") {
                int64_t old_mid = msg.value("old_message_id", int64_t{0});
                std::string em = (msg.contains("error") && msg["error"].is_object()) ? msg["error"].value("message", "Send failed") : "Send failed";
                int ecode = (msg.contains("error") && msg["error"].is_object()) ? msg["error"].value("code", 0) : 0;
                hub_.io_trace("ERR", "tdlib_event", type, 0,
                              {{"client_id", cid}, {"old_mid", old_mid}, {"code", ecode}, {"message", em}});
                std::string full_em = (ecode > 0 ? ("[Telegram " + std::to_string(ecode) + "] ") : "") + em;
                handle_upload_send_result(old_mid, false, full_em);
                hub_.broadcast_event("upload_error", {{"old_mid", old_mid}, {"code", ecode}, {"error", full_em}, {"permanent", is_permanent_tdlib_error(ecode, em)}});
                hub_.log("ERROR", "TDLib updateMessageSendFailed (old_mid=" + std::to_string(old_mid) + "): " + full_em);
            } else if (type == "updateChatDraftMessage") {
                int64_t ch_id = msg.value("chat_id", int64_t{0});
                json dm = msg.contains("draft_message") ? msg["draft_message"] : json(nullptr);
                hub_.broadcast_event("tg_sync", {
                    {"kind", "draft_updated"},
                    {"chat_id", to_positive_chat_id(ch_id)},
                    {"td_chat_id", ch_id},
                    {"draft", parse_draft_json(dm)}
                });
            } else if (type == "updateMessageContent" || type == "updateMessageEdited" ||
                       type == "updateDeleteMessages" || type == "updateMessageIsPinned") {
                // Issue #39: TDLib emits updateDeleteMessages(from_cache=true, is_permanent=false) when evicting
                // older messages from RAM cache. NEVER wipe visible feed items on non-permanent cache evictions!
                if (type == "updateDeleteMessages") {
                    const bool from_cache = msg.value("from_cache", false);
                    const bool is_permanent = msg.value("is_permanent", true);
                    if (from_cache || !is_permanent) {
                        continue;
                    }
                }
                int64_t ch_id = msg.value("chat_id", int64_t{0});
                if (ch_id == 0 && msg.contains("message") && msg["message"].is_object()) {
                    ch_id = msg["message"].value("chat_id", int64_t{0});
                }
                int64_t mid = 0;
                if (msg.contains("message_id") && msg["message_id"].is_number_integer()) {
                    mid = msg.value("message_id", int64_t{0}) >> 20;
                } else if (msg.contains("message") && msg["message"].is_object()) {
                    mid = msg["message"].value("id", int64_t{0}) >> 20;
                }
                json mids_arr = json::array();
                if (msg.contains("message_ids") && msg["message_ids"].is_array()) {
                    for (const auto& v : msg["message_ids"]) {
                        if (v.is_number_integer()) mids_arr.push_back(v.get<int64_t>() >> 20);
                    }
                }
                invalidate_items_cache();
                json ev_payload = {{"kind", type}, {"chat_id", to_positive_chat_id(ch_id)}, {"td_chat_id", ch_id}};
                if (mid > 0) ev_payload["message_id"] = mid;
                if (!mids_arr.empty()) ev_payload["message_ids"] = mids_arr;
                hub_.broadcast_event("tg_sync", ev_payload);
            } else if (type == "error" && cid >= 0 && !msg.contains("@extra")) {
                std::lock_guard<std::mutex> lk(clients_mu_);
                auto it = clients_by_td_id_.find(cid);
                if (it != clients_by_td_id_.end() && !it->second->ready.load()) {
                    it->second->auth_error = msg.value("message", "TDLib auth error");
                    it->second->auth_failed.store(true);
                }
            }
        }
    }

    void handle_auth_update(int cid, const json& state) {
        // First check if this update belongs to the dedicated Userbot TDLib client
        {
            int ub_cid = -1;
            {
                std::lock_guard<std::mutex> lk(userbot_mu_);
                ub_cid = userbot_client_id_;
            }
            if (cid == ub_cid && ub_cid >= 0) {
                std::string st = state.value("@type", "");
                if (st == "authorizationStateWaitTdlibParameters") {
                    json params = {
                        {"@type", "setTdlibParameters"},
                        {"use_test_dc", false},
                        {"database_directory", "tdlib_db/userbot"},
                        {"files_directory", "tdlib_db/userbot/files"},
                        {"database_encryption_key", ""},
                        {"use_file_database", true},
                        {"use_chat_info_database", true},
                        {"use_message_database", true},
                        {"use_secret_chats", false},
                        {"api_id", cfg_.api_id},
                        {"api_hash", cfg_.api_hash},
                        {"system_language_code", "en"},
                        {"device_model", "TeleStreamBot C++20 Userbot"},
                        {"application_version", kVersionString}
                    };
                    lib_.send(cid, params.dump());
                } else if (st == "authorizationStateWaitPhoneNumber") {
                    std::string pending_ph;
                    {
                        std::lock_guard<std::mutex> lk(userbot_mu_);
                        userbot_auth_state_ = "wait_phone";
                        pending_ph = userbot_pending_phone_;
                        userbot_pending_phone_.clear();
                    }
                    if (!pending_ph.empty()) {
                        lib_.send(cid, json{{"@type", "setAuthenticationPhoneNumber"}, {"phone_number", pending_ph}}.dump());
                    }
                } else if (st == "authorizationStateWaitCode") {
                    std::lock_guard<std::mutex> lk(userbot_mu_);
                    userbot_auth_state_ = "wait_code";
                } else if (st == "authorizationStateWaitPassword") {
                    std::lock_guard<std::mutex> lk(userbot_mu_);
                    userbot_auth_state_ = "wait_password";
                    userbot_password_hint_ = state.value("password_hint", "");
                } else if (st == "authorizationStateReady") {
                    {
                        std::lock_guard<std::mutex> lk(userbot_mu_);
                        userbot_auth_state_ = "ready";
                        userbot_auth_error_.clear();
                    }
                    std::thread([this, cid]() {
                        apply_network_adapter_routing();
                        auto me = send_sync(cid, {{"@type", "getMe"}}, 8000);
                        if (me && me->value("@type", "") == "user") {
                            std::lock_guard<std::mutex> lk(userbot_mu_);
                            userbot_self_id_ = me->value("id", int64_t{0});
                            if (me->contains("usernames") && (*me)["usernames"].contains("editable_username")) {
                                userbot_username_ = (*me)["usernames"].value("editable_username", "");
                            } else {
                                userbot_username_ = me->value("first_name", "User");
                            }
                        }
                        cfg_.userbot_enabled = true;
                        std::string serr;
                        cfg_.save_env_file(serr);
                        save_session_metadata();
                        hub_.log("INFO", "Telegram Userbot account connected! Session saved in tdlib_db/userbot/ and " + cfg_.env_path + " updated.");
                    }).detach();
                } else if (st == "authorizationStateClosed") {
                    std::lock_guard<std::mutex> lk(userbot_mu_);
                    userbot_auth_state_ = "idle";
                    userbot_client_id_ = -1;
                }
                return;
            }
        }

        std::shared_ptr<WorkerInstance> w;
        {
            std::lock_guard<std::mutex> lk(clients_mu_);
            auto it = clients_by_td_id_.find(cid);
            if (it == clients_by_td_id_.end()) return;
            w = it->second;
        }
        std::string st = state.value("@type", "");
        if (st == "authorizationStateWaitTdlibParameters") {
            json params = {
                {"@type", "setTdlibParameters"},
                {"use_test_dc", false},
                {"database_directory", w->db_dir},
                {"files_directory", w->db_dir + "/files"},
                {"database_encryption_key", ""},
                {"use_file_database", true},
                {"use_chat_info_database", true},
                {"use_message_database", false},
                {"use_secret_chats", false},
                {"api_id", cfg_.api_id},
                {"api_hash", cfg_.api_hash},
                {"system_language_code", "en"},
                {"device_model", "TeleStreamBot C++20"},
                {"application_version", kVersionString}
            };
            lib_.send(cid, params.dump());
        } else if (st == "authorizationStateWaitPhoneNumber") {
            lib_.send(cid, json{{"@type", "checkAuthenticationBotToken"}, {"token", w->token}}.dump());
        } else if (st == "authorizationStateReady") {
            w->ready.store(true);
        }
    }

    static std::optional<FileInfo> extract_file_info(const json& msg, std::string& err) {
        if (!msg.contains("content") || !msg["content"].is_object()) {
            err = "message has no media content";
            return std::nullopt;
        }
        const auto& content = msg["content"];
        std::string ctype = content.value("@type", "");
        FileInfo fi;
        if (content.contains("caption") && content["caption"].is_object()) {
            fi.caption = content["caption"].value("text", "");
        }

        auto fill_from_file_obj = [&](const json& fobj) {
            fi.td_file_id = fobj.value("id", 0);
            fi.file_size = fobj.value("size", int64_t{0});
            if (fi.file_size == 0) fi.file_size = fobj.value("expected_size", int64_t{0});
            if (fobj.contains("local") && fobj["local"].is_object()) {
                fi.local_path = fobj["local"].value("path", "");
            }
            if (fobj.contains("remote") && fobj["remote"].is_object()) {
                fi.tg_file_id = static_cast<int64_t>(std::hash<std::string>{}(fobj["remote"].value("unique_id", "")));
            }
        };

        if (ctype == "messageVideo" && content.contains("video")) {
            const auto& v = content["video"];
            fi.file_name = v.value("file_name", "video.mp4");
            fi.mime_type = v.value("mime_type", "video/mp4");
            if (v.contains("video")) fill_from_file_obj(v["video"]);
            return fi;
        }
        if (ctype == "messageDocument" && content.contains("document")) {
            const auto& d = content["document"];
            fi.file_name = d.value("file_name", "file.bin");
            fi.mime_type = d.value("mime_type", "application/octet-stream");
            if (d.contains("document")) fill_from_file_obj(d["document"]);
            return fi;
        }
        if (ctype == "messageAudio" && content.contains("audio")) {
            const auto& a = content["audio"];
            fi.file_name = a.value("file_name", "audio.mp3");
            fi.mime_type = a.value("mime_type", "audio/mpeg");
            if (a.contains("audio")) fill_from_file_obj(a["audio"]);
            return fi;
        }
        if (ctype == "messageAnimation" && content.contains("animation")) {
            const auto& a = content["animation"];
            fi.file_name = a.value("file_name", "animation.mp4");
            fi.mime_type = a.value("mime_type", "video/mp4");
            if (a.contains("animation")) fill_from_file_obj(a["animation"]);
            return fi;
        }
        if (ctype == "messageVoiceNote" && content.contains("voice_note")) {
            const auto& v = content["voice_note"];
            fi.file_name = "voice.ogg";
            fi.mime_type = v.value("mime_type", "audio/ogg");
            if (v.contains("voice")) fill_from_file_obj(v["voice"]);
            return fi;
        }
        if (ctype == "messagePhoto" && content.contains("photo") && content["photo"].contains("sizes")) {
            const auto& sizes = content["photo"]["sizes"];
            if (sizes.is_array() && !sizes.empty()) {
                const auto& best = sizes.back();
                fi.file_name = "photo.jpg";
                fi.mime_type = "image/jpeg";
                if (best.contains("photo")) fill_from_file_obj(best["photo"]);
                return fi;
            }
        }
        err = "unsupported media content type: " + ctype;
        return std::nullopt;
    }

    void handle_incoming_message(int cid, const json& msg) {
        // Only primary bot handles DM commands and auto-forwarding
        if (cid != primary_client_id()) return;
        int64_t chat_id = msg.value("chat_id", int64_t{0});
        if (chat_id <= 0) return; // Private user DMs have positive chat_id in TDLib
        if (msg.value("is_outgoing", false)) return;

        auto send_reply = [&](const std::string& text) {
            send_sync(cid, {
                {"@type", "sendMessage"},
                {"chat_id", chat_id},
                {"reply_to", {{"@type", "inputMessageReplyToMessage"}, {"message_id", msg.value("id", int64_t{0})}}},
                {"input_message_content", {
                    {"@type", "inputMessageText"},
                    {"text", build_tdlib_formatted_text(text)}
                }}
            }, 8000);
        };

        auto is_allowed_user = [&](int64_t uid) -> bool {
            if (cfg_.allowed_users.empty()) return true;
            return std::find(cfg_.allowed_users.begin(), cfg_.allowed_users.end(), uid) != cfg_.allowed_users.end();
        };

        // Check /start command
        if (msg.contains("content") && msg["content"].value("@type", "") == "messageText") {
            std::string txt = trim_copy(msg["content"]["text"].value("text", ""));
            if (txt == "/start" || txt.rfind("/start ", 0) == 0) {
                if (!is_allowed_user(chat_id)) {
                    send_reply("You are not allowed to use this bot.");
                    return;
                }
                send_reply("Hi, send me any file to get a direct streamble link to that file.");
                return;
            }
            return;
        }

        // Check incoming media -> forward to LOG_CHANNEL and reply with Stream/Download links
        std::string ferr;
        auto fi = extract_file_info(msg, ferr);
        if (!fi) return;
        if (!is_allowed_user(chat_id)) {
            send_reply("You are not allowed to use this bot.");
            return;
        }
        if (cfg_.log_channel_id == 0) {
            send_reply("LOG_CHANNEL is not configured on this server.");
            return;
        }
        auto fwd = send_sync(cid, {
            {"@type", "forwardMessages"},
            {"chat_id", cfg_.log_channel_id},
            {"from_chat_id", chat_id},
            {"message_ids", json::array({msg.value("id", int64_t{0})})},
            {"send_copy", false}
        }, 12000);
        if (!fwd || !fwd->contains("messages") || (*fwd)["messages"].empty()) {
            hub_.log("WARN", "Failed to forward incoming DM media to LOG_CHANNEL");
            return;
        }
        int64_t fwd_td_id = (*fwd)["messages"][0].value("id", int64_t{0});
        int64_t fwd_msg_id = fwd_td_id >> 20;
        std::string full_hash = tsb::crypto::pack_file_hash(fi->file_name, fi->file_size, fi->mime_type, fi->tg_file_id);
        std::string short_hash = full_hash.substr(0, std::min<size_t>(cfg_.hash_length, full_hash.size()));
        std::string base = cfg_.host;
        if (!base.empty() && base.back() == '/') base.pop_back();
        std::string stream_url = base + "/stream/" + std::to_string(fwd_msg_id) + "/" + short_hash + "/" + fi->file_name;
        std::string dl_url = stream_url + "?download=1";
        hub_.log("INFO", "Auto-forwarded DM media '" + fi->file_name + "' -> LOG_CHANNEL msg #" + std::to_string(fwd_msg_id));
        send_reply("File: " + fi->file_name + "\n\nStream: " + stream_url + "\nDownload: " + dl_url);
    }

    AppConfig& cfg_;
    ConsoleHub& hub_;
    TdLibrary lib_;
    DynamicRateLimiter rate_limiter_;
    std::string tdlib_version_ = "not-loaded";

    std::atomic<bool> running_{false};
    std::thread init_thread_;
    std::thread recv_thread_;
    std::atomic<uint64_t> next_req_id_{1};
    std::atomic<int> next_worker_id_{1};
    std::atomic<size_t> rr_index_{0};

    mutable std::mutex pending_mu_;
    std::unordered_map<std::string, std::promise<json>> pending_;

    mutable std::mutex clients_mu_;
    std::unordered_map<int, std::shared_ptr<WorkerInstance>> clients_by_td_id_;

    mutable std::mutex workers_mu_;
    std::vector<std::shared_ptr<WorkerInstance>> workers_;

    mutable std::mutex auth_mu_;
    std::string bot_last_error_;

    mutable std::mutex userbot_mu_;
    int userbot_client_id_ = -1;
    std::string userbot_auth_state_ = "idle";
    std::string userbot_phone_;
    std::string userbot_pending_phone_;
    std::string userbot_username_;
    int64_t userbot_self_id_ = 0;
    std::string userbot_password_hint_;
    std::string userbot_auth_error_;

    mutable std::mutex chat_map_mu_;
    std::unordered_map<int64_t, int64_t> pos_to_td_chat_id_;

    mutable std::mutex uploads_mu_;
    std::vector<UploadJob> upload_jobs_;
    std::unordered_map<int64_t, std::pair<bool, std::string>> early_send_results_; // v4.43.0 LBBDSA race-fix
    uint64_t upload_seq_ = 0;
    uint64_t upload_group_seq_ = 0;
    uint64_t upload_batch_seq_ = 0;
    std::atomic<uint64_t> upload_cancel_gen_{0};
    std::atomic<uint64_t> auto_prune_gen_{0};
    std::atomic<int64_t> pruned_completed_uploads_{0};
    std::atomic<uint64_t> queue_rev_{0};
    std::atomic<bool> upload_worker_running_{false};
    std::atomic<int> active_upload_slots_{0};
    LocalAdapterSocks5Proxy upload_proxy_;
    LocalAdapterSocks5Proxy download_proxy_;
    std::atomic<bool> userbot_is_premium_{true};
    struct RoleProxyStatus {
        std::string td_result;
        std::string td_error;
        int proxy_id = 0;
    };
    mutable std::mutex proxy_status_mu_;
    std::unordered_map<std::string, RoleProxyStatus> role_proxy_status_;
    std::unordered_map<int, std::unordered_map<std::string, int>> client_role_proxy_ids_;
    std::unordered_map<int, int> active_proxy_id_per_client_;
    std::mutex file_update_mu_;
    std::condition_variable file_update_cv_;
    struct StreamCacheEntry {
        int file_id = 0;
        std::string file_name;
        int64_t last_access_sec = 0;
        int active_readers = 0;
    };
    mutable std::mutex stream_cache_mu_;
    std::unordered_map<int, StreamCacheEntry> stream_cache_map_;
    std::atomic<int64_t> last_storage_opt_sec_{0};
    std::atomic<int64_t> last_upload_broadcast_ms_{0};
    mutable std::mutex file_dl_map_mu_;
    std::unordered_map<int, std::shared_ptr<std::mutex>> file_dl_mu_map_;

    std::shared_ptr<std::mutex> get_file_download_mutex(int td_file_id) {
        std::lock_guard<std::mutex> lk(file_dl_map_mu_);
        auto& ptr = file_dl_mu_map_[td_file_id];
        if (!ptr) ptr = std::make_shared<std::mutex>();
        return ptr;
    }

    struct CachedItems { json data; std::chrono::steady_clock::time_point ts; };
    struct CachedThumb { std::string bytes; std::string mime; };
    mutable std::mutex perf_cache_mu_;
    std::unordered_set<int64_t> known_chats_;
    std::unordered_map<int64_t, std::chrono::steady_clock::time_point> failed_chat_lookups_;
    std::unordered_map<int64_t, std::pair<int64_t, std::chrono::steady_clock::time_point>> chat_total_count_cache_;
    std::unordered_map<std::string, CachedItems> items_cache_;
    std::unordered_map<std::string, CachedThumb> thumb_cache_;
};

} // namespace tsb
