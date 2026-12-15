#pragma once

#include "config.hpp"
#include "console_hub.hpp"
#include "crypto_utils.hpp"
#include "network_interfaces.hpp"
#include "adapter_proxy.hpp"
#include "video_thumb_extractor.hpp"
#include "tsb_security.hpp"
#include "tsb_version.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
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

namespace TeleStream {

struct UploadQueueItem {
    uint64_t id = 0;
    std::string file_path;
    std::string file_name;
    uint64_t size_bytes = 0;
    uint64_t uploaded_bytes = 0;
    std::string status = "queued"; // queued | active | completed | failed
    bool has_video_thumb = false;
    double speed_mbps = 0.0;
};

struct StreamTarget {
    uint64_t id = 0;
    std::string file_path;
    std::string display_name;
};

class TeleStreamRuntime {
public:
    static TeleStreamRuntime& instance();

    void start(int argc, char** argv);
    void shutdown();

    bool isRunning() const noexcept { return running_.load(std::memory_order_relaxed); }
    bool showPanelOnStart() const noexcept { return show_panel_on_start_.load(std::memory_order_relaxed); }

    tsb::AppConfig& config() noexcept { return cfg_; }
    tsb::ConsoleHub& hub() noexcept { return hub_; }

    // Loopback-only Zero-Trust HTTP/1.1 Range-Streaming Server (127.0.0.1)
    bool startLoopbackServer();
    void stopLoopbackServer();
    bool isLoopbackServerRunning() const noexcept { return http_running_.load(std::memory_order_relaxed); }
    int loopbackPort() const noexcept { return active_http_port_.load(std::memory_order_relaxed); }
    std::string sessionToken() const;

    // Register a local/downloaded Telegram media file for Zero-Trust 127.0.0.1 Range streaming (VLC/mpv)
    std::string registerStreamFile(const std::string& abs_path, const std::string& display_name);
    size_t streamTargetCount() const;

    // Native MTProto Storage::Uploader tuning (Batch-of-8 32 MiB Fair-Share Upload Pipeline)
    int maxConcurrentUploads() const;
    int fairSharePerSessionBytes() const;
    bool isFairShare32MiBEnabled() const noexcept { return fair_share_32mb_.load(std::memory_order_relaxed); }
    void setFairShare32MiBEnabled(bool enabled) noexcept { fair_share_32mb_.store(enabled, std::memory_order_relaxed); }

    // Split-NIC SOCKS5 Adapter Relays
    bool applyNetworkRouting();
    bool isUploadProxyRunning() const { return upload_proxy_.is_running(); }
    bool isDownloadProxyRunning() const { return download_proxy_.is_running(); }
    uint16_t uploadProxyPort() const { return upload_proxy_.port(); }
    uint16_t downloadProxyPort() const { return download_proxy_.port(); }

    // MTU Guard manual trigger
    tsb::MtuApplyResult applyMtuNow();

    // Batch-of-8 Fair-Share Upload Queue Orchestrator
    uint64_t enqueueUploadFile(const std::string& abs_path);
    std::vector<UploadQueueItem> snapshotUploadQueue() const;
    void clearUploadQueue();
    size_t retryFailedUploads();
    std::vector<StreamTarget> snapshotStreamTargets() const;
    size_t sweepStagingCache();

    // Stream cache eviction stats
    size_t evictExpiredStreamCaches();

    // Recent console lines for native Telegram TeleStream Console Box
    std::vector<std::string> recentLogLines(size_t max_lines = 200) const;

private:
    TeleStreamRuntime() = default;
    ~TeleStreamRuntime();
    TeleStreamRuntime(const TeleStreamRuntime&) = delete;
    TeleStreamRuntime& operator=(const TeleStreamRuntime&) = delete;

    static std::string generateCsprngTokenHex(size_t num_bytes);
    static bool constantTimeEquals(const std::string& a, const std::string& b) noexcept;
    void httpAcceptLoop();
    void handleHttpClient(uintptr_t client_sock);
    void mtuGuardLoop();
    void cacheEvictLoop();

    tsb::ConsoleHub hub_;
    tsb::AppConfig cfg_;
    tsb::LocalAdapterSocks5Proxy upload_proxy_;
    tsb::LocalAdapterSocks5Proxy download_proxy_;

    std::atomic<bool> running_{false};
    std::atomic<bool> show_panel_on_start_{false};
    std::atomic<bool> stop_workers_{false};
    std::atomic<bool> fair_share_32mb_{true};

    // Loopback HTTP server state
    std::atomic<bool> http_running_{false};
    std::atomic<int> active_http_port_{0};
    std::atomic<uintptr_t> http_listen_sock_{static_cast<uintptr_t>(~0ULL)};
    std::thread http_thread_;
    mutable std::mutex token_mu_;
    std::string session_token_;

    // Registered media stream targets for /stream/<id>?token=...
    mutable std::mutex stream_mu_;
    uint64_t next_stream_id_{1};
    std::unordered_map<uint64_t, StreamTarget> stream_targets_;

    // Background worker threads
    std::thread mtu_thread_;
    std::thread evict_thread_;

    // Upload queue state
    mutable std::mutex queue_mu_;
    uint64_t next_upload_id_{1};
    std::vector<UploadQueueItem> upload_queue_;

    // Ring buffer mirror for native Telegram Console Box
    mutable std::mutex log_ring_mu_;
    std::vector<std::string> log_ring_;
};

} // namespace TeleStream
