#pragma once

#include "base/flat_map.h"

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
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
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
    uint64_t native_key = 0;
    std::string file_path;
    std::string file_name;
    uint64_t size_bytes = 0;
    uint64_t uploaded_bytes = 0;
    std::string status = "queued"; // queued | active | completed | failed
    std::string error_reason;
    bool has_video_thumb = false;
    double speed_mbps = 0.0;
};

struct UploadSummary {
    size_t active_count = 0;
    size_t queued_count = 0;
    size_t completed_count = 0;
    size_t failed_count = 0;
    double total_speed_mbps = 0.0;
    uint64_t total_remaining_bytes = 0;
    uint64_t revision = 0;
};

struct SpecialMessageEntry {
    std::string title;
    std::string tag;
    std::string chat_id;
    std::string chat_title;
    std::string text;
    int64_t message_id = 0;
};

struct SearchFilterState {
    bool case_sensitive = false;
    std::string type_filter = "All";          // All | Media | Text | Other
    std::string scope_filter = "Current Chat"; // Current Chat | All Chats
};

struct StreamTarget {
    uint64_t id = 0;
    std::string file_path;
    std::string display_name;
    uint64_t total_size = 0;
    std::string mime_type;
    std::function<std::string(uint64_t offset, size_t length)> chunk_fetcher;
    std::string dedup_key;
    int64_t last_access_ms = 0;
};

struct PlaylistResult {
    std::string playlist_url;
    std::string local_path;
    size_t item_count = 0;
};

struct AdapterDirectionTelemetry {
    bool running = false;
    std::string adapter_name = "auto";
    std::string bind_ip;
    uint32_t if_index = 0;
    uint16_t port = 0;
    uint64_t bytes_tx = 0;
    uint64_t bytes_rx = 0;
    uint64_t active_conns = 0;
    uint64_t routed_conns = 0;
};

struct AdapterTelemetrySnapshot {
    AdapterDirectionTelemetry upload;
    AdapterDirectionTelemetry download;
    bool split_nic_active = false;
};

struct TransactionRecord {
    std::string id;
    std::string kind; // "upload" | "download"
    uint64_t peer_id = 0;
    int64_t message_id = 0;
    std::string file_path;
    std::string file_name;
    uint64_t total_bytes = 0;
    uint64_t transferred_bytes = 0;
    std::string status = "active";
    int64_t updated_at_ms = 0;
};

class TeleStreamRuntime {
public:
    static TeleStreamRuntime& instance();

    void start(int argc, char** argv);
    void shutdown();

    bool isRunning() const noexcept { return running_.load(std::memory_order_relaxed); }
    bool showPanelOnStart() const noexcept { return show_panel_on_start_.load(std::memory_order_relaxed); }
    bool lbbdsaUiHarnessMode() const noexcept { return lbbdsa_ui_harness_.load(std::memory_order_relaxed); }
    bool lbbdsaPseudoSessionMode() const noexcept { return lbbdsa_pseudo_session_.load(std::memory_order_relaxed); }
    bool lbbdsaFullAuditMode() const noexcept { return lbbdsa_full_audit_.load(std::memory_order_relaxed); }

    tsb::AppConfig& config() noexcept { return cfg_; }
    tsb::ConsoleHub& hub() noexcept { return hub_; }

    // Loopback-only Zero-Trust HTTP/1.1 Range-Streaming Server (127.0.0.1)
    bool startLoopbackServer();
    void stopLoopbackServer();
    bool isLoopbackServerRunning() const noexcept { return http_running_.load(std::memory_order_relaxed); }
    int loopbackPort() const noexcept { return active_http_port_.load(std::memory_order_relaxed); }
    std::string sessionToken() const;

    // Register local or on-demand cloud Telegram media for Zero-Trust 127.0.0.1 Range streaming (VLC/mpv)
    std::string registerStreamFile(const std::string& abs_path, const std::string& display_name);
    std::string registerCloudStreamTarget(
        const std::string& display_name,
        uint64_t total_size,
        const std::string& mime_type,
        std::function<std::string(uint64_t offset, size_t length)> fetcher);
    std::string createLivestreamPlaylist(const std::vector<std::pair<std::string, std::string>>& items);
    PlaylistResult createLivestreamPlaylistFromUrls(const std::vector<std::pair<std::string, std::string>>& url_and_names);
    size_t streamTargetCount() const;

    // Native MTProto Storage::Uploader tuning (Batch-of-8 32 MiB Fair-Share Upload Pipeline)
    int maxConcurrentUploads() const;
    int fairSharePerSessionBytes() const;
    bool isFairShare32MiBEnabled() const noexcept { return fair_share_32mb_.load(std::memory_order_relaxed); }
    void setFairShare32MiBEnabled(bool enabled) noexcept { fair_share_32mb_.store(enabled, std::memory_order_relaxed); }

    // Split-NIC SOCKS5 Adapter Relays + Active MTProto Proxy Binding (#96)
    using ProxyApplyCallback = std::function<void(bool enabled, uint16_t port, const std::string& iface_name)>;
    void setProxyApplyCallback(ProxyApplyCallback cb);
    bool applyNetworkRouting();
    bool isUploadProxyRunning() const { return upload_proxy_.is_running(); }
    bool isDownloadProxyRunning() const { return download_proxy_.is_running(); }
    uint16_t uploadProxyPort() const { return upload_proxy_.port(); }
    uint16_t downloadProxyPort() const { return download_proxy_.port(); }
    uint16_t activeAdapterProxyPort() const;
    std::string activeAdapterName() const;
    uint16_t uploadAdapterProxyPort() const;
    uint16_t downloadAdapterProxyPort() const;
    std::string uploadAdapterName() const;
    std::string downloadAdapterName() const;
    AdapterTelemetrySnapshot adapterTelemetrySnapshot() const;
    std::pair<int, int> proxyPopupSize() const;
    void setProxyPopupSize(int width, int height);

    // Legacy v4.48.5 Issue #29 Playlist Sanitization (#98) & Token Redaction (#102)
    static std::string urlEncodePathSegment(const std::string& seg);
    static std::string sanitizePlaylistStreamUrl(const std::string& raw_url);
    static std::string sanitizePlaylistDisplayName(const std::string& caption, const std::string& fallback_filename = "");
    static std::string redactUrlToken(const std::string& url);

    // MTU Guard manual trigger
    tsb::MtuApplyResult applyMtuNow();

    // Batch-of-8 Fair-Share Upload Queue Orchestrator
    uint64_t enqueueUploadFile(const std::string& abs_path);
    std::vector<UploadQueueItem> snapshotUploadQueue() const;
    void clearUploadQueue();
    size_t clearCompletedUploads();
    bool cancelUploadItem(uint64_t id);
    bool dismissUploadItem(uint64_t id);
    bool retryUploadItem(uint64_t id);
    size_t retryFailedUploads();
    std::vector<StreamTarget> snapshotStreamTargets() const;
    size_t sweepStagingCache();

    // Stream cache eviction stats
    size_t evictExpiredStreamCaches();

    // Live native MTProto Storage::Uploader bridge (drives Top-Bar Uploads Pill & Upload Queue Dialog)
    void onNativeUploadStarted(
        uint64_t key,
        const std::string& file_name,
        uint64_t total_bytes,
        std::function<void()> cancel_cb = nullptr);
    void onNativeUploadProgress(uint64_t key, uint64_t uploaded_bytes, uint64_t total_bytes);
    void onNativeUploadCompleted(uint64_t key);
    void onNativeUploadFailed(uint64_t key, const std::string& reason);
    void onNativeUploadCancelled(uint64_t key);
    UploadSummary uploadSummary() const;
    uint64_t uploadRevision() const noexcept { return upload_revision_.load(std::memory_order_relaxed); }

    // Persistent Local Upload/Download Transaction Resume Ledger (Crash-Resistant Resume)
    void setTransactionsDataDir(const std::string& working_dir);
    void recordTransactionUpload(
        uint64_t key,
        uint64_t peer_id,
        int64_t msg_id,
        const std::string& file_path,
        const std::string& file_name,
        uint64_t total_bytes);
    void updateTransactionProgress(uint64_t key, uint64_t transferred_bytes, uint64_t total_bytes);
    void removeTransaction(uint64_t key);
    void recordTransactionDownload(
        uint64_t peer_id,
        int64_t msg_id,
        const std::string& file_path,
        const std::string& file_name,
        uint64_t total_bytes);
    void removeTransactionDownload(uint64_t peer_id, int64_t msg_id);
    std::vector<TransactionRecord> loadPendingTransactions() const;
    void flushTransactionsNow();

    // Docked Special Messages persistence (telestreambot.settings.json special_messages + special_pane_height)
    std::vector<SpecialMessageEntry> snapshotSpecialMessages() const;
    bool addSpecialMessage(
        const std::string& title,
        const std::string& tag,
        const std::string& chat_id = "",
        int64_t message_id = 0,
        const std::string& chat_title = "",
        const std::string& full_text = "");
    bool removeSpecialMessage(size_t index);
    bool updateSpecialMessageText(size_t index, const std::string& full_text, const std::string& chat_title = "");
    uint64_t specialMessagesRevision() const noexcept { return special_revision_.load(std::memory_order_relaxed); }
    int specialPaneHeight() const;
    void setSpecialPaneHeight(int height);

    // Top-left Search & Filter bar state (Aa, All/Media/Text/Other, Current Chat/All Chats)
    SearchFilterState searchFilterState() const;
    void setSearchFilterState(const SearchFilterState& st);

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
    void loadTransactionsFromDiskLocked();

    tsb::ConsoleHub hub_;
    tsb::AppConfig cfg_;
    tsb::LocalAdapterSocks5Proxy upload_proxy_;
    tsb::LocalAdapterSocks5Proxy download_proxy_;
    mutable std::mutex proxy_cb_mu_;
    ProxyApplyCallback proxy_apply_cb_;
    std::string active_adapter_name_ = "auto";
    uint16_t active_adapter_port_ = 0;
    std::string upload_adapter_name_ = "auto";
    uint16_t upload_adapter_port_ = 0;
    std::string download_adapter_name_ = "auto";
    uint16_t download_adapter_port_ = 0;

    std::atomic<bool> running_{false};
    std::atomic<bool> show_panel_on_start_{false};
    std::atomic<bool> lbbdsa_ui_harness_{false};
    std::atomic<bool> lbbdsa_pseudo_session_{false};
    std::atomic<bool> lbbdsa_full_audit_{false};
    std::atomic<bool> stop_workers_{false};
    std::atomic<bool> fair_share_32mb_{true};

    // Loopback HTTP server state
    std::atomic<bool> http_running_{false};
    std::atomic<int> active_http_port_{0};
    std::atomic<uintptr_t> http_listen_sock_{static_cast<uintptr_t>(~0ULL)};
    std::thread http_thread_;
    mutable std::mutex token_mu_;
    std::string session_token_;

    // Registered media stream targets for /stream/<id>/<name>?token=...
    mutable std::mutex stream_mu_;
    uint64_t next_stream_id_{1};
    base::flat_map<uint64_t, StreamTarget> stream_targets_;

    // Persistent Transaction Resume Ledger
    mutable std::mutex tx_mu_;
    std::string tx_file_path_ = "somethinggram_transactions.json";
    base::flat_map<std::string, TransactionRecord> active_transactions_;
    std::vector<TransactionRecord> loaded_pending_transactions_;
    std::atomic<bool> tx_dirty_{false};

    // Background worker threads
    std::thread mtu_thread_;
    std::thread evict_thread_;

    // Upload queue state
    mutable std::mutex queue_mu_;
    uint64_t next_upload_id_{1};
    std::vector<UploadQueueItem> upload_queue_;
    base::flat_map<uint64_t, uint64_t> native_upload_key_to_id_;
    base::flat_map<uint64_t, std::function<void()>> native_upload_cancel_cb_; // id -> cancel callback
    base::flat_map<uint64_t, std::pair<uint64_t, int64_t>> native_upload_speed_track_; // id -> (last_bytes, last_ms)
    std::atomic<uint64_t> upload_revision_{1};
    std::atomic<uint64_t> special_revision_{1};
    mutable std::mutex filter_mu_;
    SearchFilterState search_filter_;

    // Ring buffer mirror for native Telegram Console Box
    mutable std::mutex log_ring_mu_;
    std::vector<std::string> log_ring_;
};

} // namespace TeleStream
