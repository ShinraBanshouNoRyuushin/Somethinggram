#pragma once

#include "base/flat_map.h"
#include "base/flat_set.h"
#include "third_party/json.hpp"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace tsb {

using json = nlohmann::json;

inline constexpr const char* kVersionString = "5.7.7";
inline constexpr const char* kRuntimeSettingsFile = "telestreambot.settings.json";

inline std::string trim_copy(std::string s) {
    auto is_ws = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!s.empty() && is_ws(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && is_ws(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

inline std::string to_lower_copy(std::string s) {
    for (auto& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

inline std::string strip_quotes(std::string s) {
    s = trim_copy(std::move(s));
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

inline std::vector<std::string> normalize_worker_tokens(const std::vector<std::string>& raw,
                                                        const std::string& primary_token) {
    std::string primary = trim_copy(primary_token);
    std::vector<std::string> out;
    base::flat_set<std::string> seen;

    for (const auto& entry : raw) {
        std::string cur;
        auto flush = [&]() {
            std::string tok = trim_copy(cur);
            cur.clear();
            if (tok.empty() || tok[0] == '#') return;
            auto eq = tok.find('=');
            if (eq != std::string::npos && eq > 0) {
                std::string lhs = to_lower_copy(trim_copy(tok.substr(0, eq)));
                if (lhs.rfind("multi_token", 0) == 0) {
                    tok = trim_copy(tok.substr(eq + 1));
                }
            }
            tok = strip_quotes(tok);
            if (tok.empty() || tok == primary) return;
            if (seen.insert(tok).second) {
                out.push_back(tok);
            }
        };
        for (char c : entry) {
            if (c == '\n' || c == '\r' || c == ',' || c == ';') {
                flush();
            } else {
                cur.push_back(c);
            }
        }
        flush();
    }
    return out;
}

inline std::string normalize_allowed_chats_csv(const std::string& raw) {
    std::vector<std::string> out;
    base::flat_set<std::string> seen;
    std::string cur;
    auto flush = [&]() {
        std::string t = trim_copy(cur);
        cur.clear();
        if (t.empty()) return;
        if (seen.insert(t).second) out.push_back(t);
    };
    for (char c : raw) {
        if (c == ',' || c == '\n' || c == '\r' || c == '\t' || c == ' ') flush();
        else cur.push_back(c);
    }
    flush();
    std::string joined;
    for (size_t i = 0; i < out.size(); ++i) {
        if (i > 0) joined.push_back(',');
        joined += out[i];
    }
    return joined;
}

inline int normalize_chunk_size_kb(int kb) {
    if (kb > 0 && kb <= 256) return 256;
    if (kb > 256 && kb <= 512) return 512;
    return 1024;
}

// Exact Go TSB normalizeChatID parity: strips leading '-' and '100' prefix
// so Channel Browser frontend (which checks selectedChatID > 0) always gets positive IDs.
inline int64_t to_positive_chat_id(int64_t id) {
    if (id < 0) id = -id;
    std::string s = std::to_string(id);
    if (s.rfind("100", 0) == 0 && s.size() > 3) {
        try { return std::stoll(s.substr(3)); } catch (...) {}
    }
    return id;
}

inline int64_t normalize_log_channel_id(int64_t raw_id) {
    if (raw_id == 0) return 0;
    // TDLib expects full -100<channel_id> for supergroups/channels.
    if (raw_id < 0) {
        std::string s = std::to_string(-raw_id);
        if (s.rfind("100", 0) == 0) return raw_id;
        return -std::stoll("100" + s);
    }
    std::string s = std::to_string(raw_id);
    if (s.rfind("100", 0) == 0) return -raw_id;
    return -std::stoll("100" + s);
}

struct RuntimeSettings {
    std::string userbot_rate_mode = "rps";
    int userbot_absolute_interval_ms = 0;
    double userbot_rate_rps = 0.7;
    int userbot_burst = 2;
    int userbot_upload_workers = 0;
    int userbot_upload_sessions = 0;
    int userbot_upload_threads = 8;
    int userbot_upload_connections = 8;
    std::string userbot_allowed_chats;
    std::string channel_multi_upload_mode = "queue";
    std::string startup_page = "dashboard";

    std::vector<std::string> worker_bot_tokens;
    double bot_rate_rps = 10.0;
    int bot_rate_burst = 10;
    int stream_prefetch_chunks = 16;
    int stream_max_cache_seconds = 60;
    int stream_chunk_size_kb = 1024;
    bool stream_adaptive_fallback = true;

    // v4.7.0: Upload Auto-Retry, UI Defaults, Channel Order & Network Interface Routing
    int upload_retry_interval_sec = 15;
    int upload_max_retries = 0; // 0 = retry indefinitely in-order until succeeded or cancelled
    int max_concurrent_uploads = 8; // 1..8 parallel upload slots (full upload link saturation)
    bool upload_cross_group_pipeline = true; // v4.47.0: Borrow freed slots from finishing Album K to pre-upload Album K+1 (strict FIFO commit)
    bool upload_staggered_hybrid = false;    // v4.47.0: Hybrid 4+4 Staggered mode (launch next wave at 50%, disabled by default)
    std::string default_send_mode = "document";
    std::string default_view_mode = "details-thumbs";
    std::string default_sort_by = "date-desc";
    std::string default_group_by = "date";
    std::vector<std::string> channel_order;
    std::vector<std::string> net_iface_priority;
    std::string net_iface_upload = "auto";
    std::string net_iface_download = "auto";
    bool local_server_enabled = true;        // v4.48.5 Issue #45: Hardened loopback-only read-only Streaming Media Server ON by default (127.0.0.1 only; zero auth/token/config/WS exposure)
    bool mtu_auto_fix_enabled = false;       // Smart MTU guard for download adapter (only applies if MTU != target)
    bool offline_gui_test_mode = false;      // v5.6.1 #94: No-Login Offline GUI & Feature Test Mode (Pseudo-Session)
    bool mpv_internal_player_enabled = true; // v5.7.0: Embedded libmpv internal media player
    std::string mpv_vo = "gpu";              // v5.7.4: libmpv video output (gpu+d3d11 default for Win32 child HWND stability; gpu-next|gpu|d3d11)
    std::string mpv_hwdec = "d3d11va";  // v5.7.7 (#132): zero-copy D3D11VA default with auto-safe fallback
    std::string mpv_ui_style = "mpc-hc"; // v5.7.7 (#130): "mpc-hc" (1:1 classic chrome) | "mpv" (1:1 floating OSC HUD)
    bool mpv_hdr_tonemap = true;             // v5.7.0: libplacebo HDR10/HLG-to-SDR tone-mapping
    std::string mpv_shader_preset = "none";  // v5.7.0: GLSL preset (none|deband|anime4k-fast|anime4k-hq)
    bool mpv_auto_advance = true;            // v5.7.0: Auto-advance playlist queue
    bool mpv_remember_position = true;       // v5.7.0: Persist sanitized resume positions
    bool mpv_autoplay_on_playlist = true;    // v5.7.6: Auto-play on playlist creation or new file addition
    std::string mpv_fullscreen_mode = "borderless";   // v5.7.6: "borderless" | "exclusive"
    std::string mpv_double_click_action = "fullscreen"; // v5.7.6: "fullscreen" | "maximize" | "play_pause"
    bool mpv_hide_cursor_fullscreen = true;  // v5.7.6: Auto-hide pointer in exclusive/borderless fullscreen
    int mpv_cursor_hide_delay_ms = 1200;     // v5.7.6: Cursor auto-hide delay in ms (0..10000)
    bool mpv_fullscreen_show_controls_on_move = true; // v5.7.6: Reveal transport controls on pointer move in fullscreen
    bool mpv_fullscreen_simple_controls = false;      // v5.7.8 (#134): Opt-in simplified floating OSC in fullscreen (disabled by default)
    bool mpv_seekbar_thumbnails = true;      // v5.7.6: Live seekbar hover thumbnail preview
    bool mpv_fast_seek_keyframes = true;     // v5.7.6: Keyframe-snapped fast seek to eliminate seek lag
    bool mpv_fullscreen_instant_hide_overlays = true; // v5.7.9 (#142): Hide fullscreen overlays immediately (0ms) when cursor leaves
    bool mpv_options_always_on_top = false;           // v5.7.9 (#148): Keep Player Options window always on top (default: disabled)
    bool mpv_settings_close_on_outside_click = false; // v5.7.12: Close Player Settings when clicking outside (default: disabled)
    bool mpv_settings_remember_last_page = true;      // v5.7.12: Restore last opened Player Settings section on open (default: enabled)
    int mpv_settings_last_page = 0;                   // v5.7.12: Persisted last opened Player Settings section index (0..19)
    bool mpv_playlist_delete_select_prev = true;      // v5.7.10 (#164): Select previous item when deleting playlist item (default: enabled)
    bool mpv_detailed_stats_status_bar = true;        // v5.7.9 (#155): Show MPC-HC live bitrate/codec/FPS telemetry in status bar
    bool mpv_detailed_stats_extended = false;         // v5.7.9 (#155): Show extended telemetry (hwdec, pixfmt, drops, cache, A/V sync)
    int mpv_playlist_width = 300;                     // v5.7.9 (#156): Draggable playlist drawer width (160..640 px)
    int mpv_control_bar_height = 108;                 // v5.7.10 (#157): Draggable playback control bar height (min locked 108..168 px)
    std::map<std::string, std::string> mpv_custom_options; // v5.7.6: User-modified libmpv options (100% MPV option parity)
    std::string mpv_playlist_readd_mode = "append";        // v5.7.11 (#173): "append" (MPC-HC/VLC duplicate append) | "move_to_end"
    std::string mpv_after_playback = "do_nothing";         // v5.7.11 (#167): "do_nothing" | "play_next" | "exit"
    std::string mpv_view_preset = "normal";                // v5.7.11 (#167): "minimal" | "compact" | "normal"
    bool mpv_show_caption_menu = true;                     // v5.7.11 (#167): MPC-HC View -> Caption&Menu
    bool mpv_show_seekbar = true;                          // v5.7.11 (#167): MPC-HC View -> Seek Bar
    bool mpv_show_controls = true;                         // v5.7.11 (#167): MPC-HC View -> Controls
    bool mpv_show_status_bar = true;                       // v5.7.11 (#167): MPC-HC View -> Status
    int mpv_color_brightness = 0;                          // v5.7.11 (#167): -100..100
    int mpv_color_contrast = 0;                            // v5.7.11 (#167): -100..100
    int mpv_color_saturation = 0;                          // v5.7.11 (#167): -100..100
    int mpv_color_gamma = 0;                               // v5.7.11 (#167): -100..100
    int mpv_color_hue = 0;                                 // v5.7.11 (#167): -100..100
    int mtu_target_value = 1500;             // Default 1500 for full gigabit/400Mbps throughput (user-configurable 576-1500)
    int mtu_check_interval_sec = 30;         // Check interval when enabled
    std::string log_level = "TRACE"; // Default ALWAYS TRACE (TRACE|DEBUG|INFO|WARN|ERROR)
    json special_messages = json::array(); // Box 8 Section C: pinned sidebar special messages
    int special_pane_height = 0;           // v5.4.0: persisted vertical height of Special Messages dock (0 = auto)
    bool special_pane_chat_bg = false;     // v5.7.4: optional chat wallpaper behind Special Messages dock (default disabled)
    int proxy_popup_width = 0;             // v5.7.4: persisted width of resizable Proxy Settings popup (0 = default)
    int proxy_popup_height = 0;            // v5.7.4: persisted height of resizable Proxy Settings popup (0 = default)
    std::string theme_accent = "#e11d48";  // Optional UI accent color
    std::string chat_bg_url = "";          // Optional chat background/wallpaper URL or preset
    json ui_state = json{
        {"filter_all", true},
        {"filter_media", true},
        {"filter_text", true},
        {"filter_other", true},
        {"active_tab", "dashboard"},
        {"selected_channel", ""},
        {"case_sensitive", false},
        {"search_query", ""},
        {"win_x", -1},
        {"win_y", -1},
        {"win_w", 1280},
        {"win_h", 820},
        {"win_maximized", false}
    };

    void normalize(const std::string& primary_bot_token) {
        userbot_rate_mode = to_lower_copy(trim_copy(userbot_rate_mode));
        if (userbot_rate_mode != "absolute") userbot_rate_mode = "rps";
        userbot_absolute_interval_ms = std::max(0, userbot_absolute_interval_ms);
        userbot_rate_rps = std::max(0.0, userbot_rate_rps);
        userbot_burst = std::max(0, userbot_burst);
        userbot_upload_workers = std::clamp(userbot_upload_workers, 0, 128);
        userbot_upload_sessions = std::clamp(userbot_upload_sessions, 0, 24);
        userbot_upload_threads = std::clamp(userbot_upload_threads, 0, 128);
        userbot_upload_connections = std::clamp(userbot_upload_connections, 0, 24);
        userbot_allowed_chats = normalize_allowed_chats_csv(userbot_allowed_chats);

        std::string um = to_lower_copy(trim_copy(channel_multi_upload_mode));
        if (um == "parallel8" || um == "parallel-8") {
            channel_multi_upload_mode = "parallel8";
        } else if (um == "parallel7" || um == "parallel-7") {
            channel_multi_upload_mode = "parallel7";
        } else if (um == "parallel6" || um == "parallel-6") {
            channel_multi_upload_mode = "parallel6";
        } else if (um == "parallel5" || um == "parallel-5") {
            channel_multi_upload_mode = "parallel5";
        } else if (um == "parallel4" || um == "parallel-4") {
            channel_multi_upload_mode = "parallel4";
        } else if (um == "parallel3" || um == "parallel-3") {
            channel_multi_upload_mode = "parallel3";
        } else if (um == "parallel2" || um == "parallel-2" || um == "dual" || um == "simultaneous") {
            channel_multi_upload_mode = "parallel2";
        } else {
            channel_multi_upload_mode = "queue";
        }

        worker_bot_tokens = normalize_worker_tokens(worker_bot_tokens, primary_bot_token);
        bot_rate_rps = std::clamp(bot_rate_rps, 0.0, 200.0);
        bot_rate_burst = std::clamp(bot_rate_burst, 1, 200);
        stream_prefetch_chunks = std::clamp(stream_prefetch_chunks, 1, 32);
        stream_max_cache_seconds = std::clamp(stream_max_cache_seconds, 10, 3600);
        stream_chunk_size_kb = normalize_chunk_size_kb(stream_chunk_size_kb);
        upload_retry_interval_sec = std::clamp(upload_retry_interval_sec, 3, 600);
        upload_max_retries = std::clamp(upload_max_retries, 0, 100);
        max_concurrent_uploads = std::clamp(max_concurrent_uploads, 1, 8);
        if (special_pane_height > 0) {
            special_pane_height = std::clamp(special_pane_height, 84, 1200);
        } else {
            special_pane_height = 0;
        }
        proxy_popup_width = (proxy_popup_width > 0) ? std::clamp(proxy_popup_width, 360, 1280) : 0;
        proxy_popup_height = (proxy_popup_height > 0) ? std::clamp(proxy_popup_height, 420, 980) : 0;
        if (default_send_mode != "media") default_send_mode = "document";
        if (net_iface_upload.empty()) net_iface_upload = "auto";
        if (net_iface_download.empty()) net_iface_download = "auto";
        {
            std::string lv = to_lower_copy(trim_copy(log_level));
            if (lv == "debug") log_level = "DEBUG";
            else if (lv == "info") log_level = "INFO";
            else if (lv == "warn" || lv == "warning") log_level = "WARN";
            else if (lv == "error") log_level = "ERROR";
            else log_level = "TRACE";
        }
        {
            std::string sp = to_lower_copy(trim_copy(startup_page));
            if (sp == "channel" || sp == "channels" || sp == "items" || sp == "items-list") startup_page = "channel";
            else if (sp == "settings") startup_page = "settings";
            else if (sp == "last" || sp == "remember") startup_page = "last";
            else startup_page = "dashboard";
        }
        if (!ui_state.is_object()) ui_state = json::object();
    }

    int effective_concurrent_uploads() const {
        if (channel_multi_upload_mode == "parallel8") return 8;
        if (channel_multi_upload_mode == "parallel7") return 7;
        if (channel_multi_upload_mode == "parallel6") return 6;
        if (channel_multi_upload_mode == "parallel5") return 5;
        if (channel_multi_upload_mode == "parallel4") return 4;
        if (channel_multi_upload_mode == "parallel3") return 3;
        if (channel_multi_upload_mode == "parallel2") return 2;
        if (channel_multi_upload_mode == "queue") return 1;
        return std::clamp(max_concurrent_uploads, 1, 8);
    }

    json to_json() const {
        return json{
            {"userbot_rate_mode", userbot_rate_mode},
            {"userbot_absolute_interval_ms", userbot_absolute_interval_ms},
            {"userbot_rate_rps", userbot_rate_rps},
            {"userbot_burst", userbot_burst},
            {"userbot_upload_workers", userbot_upload_workers},
            {"userbot_upload_sessions", userbot_upload_sessions},
            {"userbot_upload_threads", userbot_upload_threads},
            {"userbot_upload_connections", userbot_upload_connections},
            {"userbot_allowed_chats", userbot_allowed_chats},
            {"channel_multi_upload_mode", channel_multi_upload_mode},
            {"startup_page", startup_page},
            {"worker_bot_tokens", worker_bot_tokens},
            {"bot_rate_rps", bot_rate_rps},
            {"bot_rate_burst", bot_rate_burst},
            {"stream_prefetch_chunks", stream_prefetch_chunks},
            {"stream_max_cache_seconds", stream_max_cache_seconds},
            {"stream_chunk_size_kb", stream_chunk_size_kb},
            {"stream_adaptive_fallback", stream_adaptive_fallback},
            {"upload_retry_interval_sec", upload_retry_interval_sec},
            {"upload_max_retries", upload_max_retries},
            {"max_concurrent_uploads", max_concurrent_uploads},
            {"upload_cross_group_pipeline", upload_cross_group_pipeline},
            {"upload_staggered_hybrid", upload_staggered_hybrid},
            {"default_send_mode", default_send_mode},
            {"default_view_mode", default_view_mode},
            {"default_sort_by", default_sort_by},
            {"default_group_by", default_group_by},
            {"channel_order", channel_order},
            {"net_iface_priority", net_iface_priority},
            {"net_iface_upload", net_iface_upload},
            {"net_iface_download", net_iface_download},
            {"local_server_enabled", local_server_enabled},
            {"mtu_auto_fix_enabled", mtu_auto_fix_enabled},
            {"offline_gui_test_mode", offline_gui_test_mode},
            {"mpv_internal_player_enabled", mpv_internal_player_enabled},
            {"mpv_vo", mpv_vo},
            {"mpv_hwdec", mpv_hwdec},
            {"mpv_ui_style", mpv_ui_style},
            {"mpv_hdr_tonemap", mpv_hdr_tonemap},
            {"mpv_shader_preset", mpv_shader_preset},
            {"mpv_auto_advance", mpv_auto_advance},
            {"mpv_remember_position", mpv_remember_position},
            {"mpv_autoplay_on_playlist", mpv_autoplay_on_playlist},
            {"mpv_fullscreen_mode", mpv_fullscreen_mode},
            {"mpv_double_click_action", mpv_double_click_action},
            {"mpv_hide_cursor_fullscreen", mpv_hide_cursor_fullscreen},
            {"mpv_cursor_hide_delay_ms", mpv_cursor_hide_delay_ms},
            {"mpv_fullscreen_show_controls_on_move", mpv_fullscreen_show_controls_on_move},
            {"mpv_fullscreen_simple_controls", mpv_fullscreen_simple_controls},
            {"mpv_seekbar_thumbnails", mpv_seekbar_thumbnails},
            {"mpv_fast_seek_keyframes", mpv_fast_seek_keyframes},
            {"mpv_fullscreen_instant_hide_overlays", mpv_fullscreen_instant_hide_overlays},
            {"mpv_options_always_on_top", mpv_options_always_on_top},
            {"mpv_settings_close_on_outside_click", mpv_settings_close_on_outside_click},
            {"mpv_settings_remember_last_page", mpv_settings_remember_last_page},
            {"mpv_settings_last_page", mpv_settings_last_page},
            {"mpv_playlist_delete_select_prev", mpv_playlist_delete_select_prev},
            {"mpv_detailed_stats_status_bar", mpv_detailed_stats_status_bar},
            {"mpv_detailed_stats_extended", mpv_detailed_stats_extended},
            {"mpv_playlist_width", mpv_playlist_width},
            {"mpv_control_bar_height", mpv_control_bar_height},
            {"mpv_custom_options", mpv_custom_options},
            {"mpv_playlist_readd_mode", mpv_playlist_readd_mode},
            {"mpv_after_playback", mpv_after_playback},
            {"mpv_view_preset", mpv_view_preset},
            {"mpv_show_caption_menu", mpv_show_caption_menu},
            {"mpv_show_seekbar", mpv_show_seekbar},
            {"mpv_show_controls", mpv_show_controls},
            {"mpv_show_status_bar", mpv_show_status_bar},
            {"mpv_color_brightness", mpv_color_brightness},
            {"mpv_color_contrast", mpv_color_contrast},
            {"mpv_color_saturation", mpv_color_saturation},
            {"mpv_color_gamma", mpv_color_gamma},
            {"mpv_color_hue", mpv_color_hue},
            {"mtu_target_value", mtu_target_value},
            {"mtu_check_interval_sec", mtu_check_interval_sec},
            {"log_level", log_level},
            {"special_messages", special_messages},
            {"special_pane_height", special_pane_height},
            {"special_pane_chat_bg", special_pane_chat_bg},
            {"proxy_popup_width", proxy_popup_width},
            {"proxy_popup_height", proxy_popup_height},
            {"theme_accent", theme_accent},
            {"chat_bg_url", chat_bg_url},
            {"ui_state", ui_state},
        };
    }

    static RuntimeSettings from_json_overlay(const json& j, RuntimeSettings base) {
        if (!j.is_object()) return base;
        if (j.contains("userbot_rate_mode") && j["userbot_rate_mode"].is_string())
            base.userbot_rate_mode = j["userbot_rate_mode"].get<std::string>();
        if (j.contains("userbot_absolute_interval_ms") && j["userbot_absolute_interval_ms"].is_number())
            base.userbot_absolute_interval_ms = j["userbot_absolute_interval_ms"].get<int>();
        if (j.contains("userbot_rate_rps") && j["userbot_rate_rps"].is_number())
            base.userbot_rate_rps = j["userbot_rate_rps"].get<double>();
        if (j.contains("userbot_burst") && j["userbot_burst"].is_number())
            base.userbot_burst = j["userbot_burst"].get<int>();
        if (j.contains("userbot_upload_workers") && j["userbot_upload_workers"].is_number())
            base.userbot_upload_workers = j["userbot_upload_workers"].get<int>();
        if (j.contains("userbot_upload_sessions") && j["userbot_upload_sessions"].is_number())
            base.userbot_upload_sessions = j["userbot_upload_sessions"].get<int>();
        if (j.contains("userbot_upload_threads") && j["userbot_upload_threads"].is_number())
            base.userbot_upload_threads = j["userbot_upload_threads"].get<int>();
        if (j.contains("userbot_upload_connections") && j["userbot_upload_connections"].is_number())
            base.userbot_upload_connections = j["userbot_upload_connections"].get<int>();
        if (j.contains("userbot_allowed_chats") && j["userbot_allowed_chats"].is_string())
            base.userbot_allowed_chats = j["userbot_allowed_chats"].get<std::string>();
        const bool has_mode_key = j.contains("channel_multi_upload_mode") && j["channel_multi_upload_mode"].is_string();
        const bool has_conc_key = j.contains("max_concurrent_uploads") && j["max_concurrent_uploads"].is_number();
        if (has_mode_key)
            base.channel_multi_upload_mode = j["channel_multi_upload_mode"].get<std::string>();
        if (j.contains("startup_page") && j["startup_page"].is_string())
            base.startup_page = j["startup_page"].get<std::string>();
        if (j.contains("worker_bot_tokens") && j["worker_bot_tokens"].is_array()) {
            std::vector<std::string> toks;
            for (const auto& el : j["worker_bot_tokens"]) {
                if (el.is_string()) toks.push_back(el.get<std::string>());
            }
            base.worker_bot_tokens = std::move(toks);
        }
        if (j.contains("bot_rate_rps") && j["bot_rate_rps"].is_number())
            base.bot_rate_rps = j["bot_rate_rps"].get<double>();
        if (j.contains("bot_rate_burst") && j["bot_rate_burst"].is_number())
            base.bot_rate_burst = j["bot_rate_burst"].get<int>();
        if (j.contains("stream_prefetch_chunks") && j["stream_prefetch_chunks"].is_number())
            base.stream_prefetch_chunks = j["stream_prefetch_chunks"].get<int>();
        if (j.contains("stream_max_cache_seconds") && j["stream_max_cache_seconds"].is_number())
            base.stream_max_cache_seconds = j["stream_max_cache_seconds"].get<int>();
        if (j.contains("stream_chunk_size_kb") && j["stream_chunk_size_kb"].is_number())
            base.stream_chunk_size_kb = j["stream_chunk_size_kb"].get<int>();
        if (j.contains("stream_adaptive_fallback") && j["stream_adaptive_fallback"].is_boolean())
            base.stream_adaptive_fallback = j["stream_adaptive_fallback"].get<bool>();
        if (j.contains("upload_retry_interval_sec") && j["upload_retry_interval_sec"].is_number())
            base.upload_retry_interval_sec = j["upload_retry_interval_sec"].get<int>();
        if (j.contains("upload_max_retries") && j["upload_max_retries"].is_number())
            base.upload_max_retries = j["upload_max_retries"].get<int>();
        if (j.contains("max_concurrent_uploads") && j["max_concurrent_uploads"].is_number())
            base.max_concurrent_uploads = std::clamp(j["max_concurrent_uploads"].get<int>(), 1, 8);
        if (j.contains("upload_cross_group_pipeline") && j["upload_cross_group_pipeline"].is_boolean())
            base.upload_cross_group_pipeline = j["upload_cross_group_pipeline"].get<bool>();
        if (j.contains("upload_staggered_hybrid") && j["upload_staggered_hybrid"].is_boolean())
            base.upload_staggered_hybrid = j["upload_staggered_hybrid"].get<bool>();
        if (j.contains("default_send_mode") && j["default_send_mode"].is_string())
            base.default_send_mode = j["default_send_mode"].get<std::string>();
        if (j.contains("default_view_mode") && j["default_view_mode"].is_string())
            base.default_view_mode = j["default_view_mode"].get<std::string>();
        if (j.contains("default_sort_by") && j["default_sort_by"].is_string())
            base.default_sort_by = j["default_sort_by"].get<std::string>();
        if (j.contains("default_group_by") && j["default_group_by"].is_string())
            base.default_group_by = j["default_group_by"].get<std::string>();
        if (j.contains("channel_order") && j["channel_order"].is_array()) {
            base.channel_order.clear();
            for (const auto& el : j["channel_order"]) if (el.is_string()) base.channel_order.push_back(el.get<std::string>());
        }
        if (j.contains("net_iface_priority") && j["net_iface_priority"].is_array()) {
            base.net_iface_priority.clear();
            for (const auto& el : j["net_iface_priority"]) if (el.is_string()) base.net_iface_priority.push_back(el.get<std::string>());
        }
        if (j.contains("net_iface_upload") && j["net_iface_upload"].is_string())
            base.net_iface_upload = j["net_iface_upload"].get<std::string>();
        if (j.contains("net_iface_download") && j["net_iface_download"].is_string())
            base.net_iface_download = j["net_iface_download"].get<std::string>();
        if (j.contains("local_server_enabled") && j["local_server_enabled"].is_boolean())
            base.local_server_enabled = j["local_server_enabled"].get<bool>();
        if (j.contains("mtu_auto_fix_enabled") && j["mtu_auto_fix_enabled"].is_boolean())
            base.mtu_auto_fix_enabled = j["mtu_auto_fix_enabled"].get<bool>();
        if (j.contains("offline_gui_test_mode") && j["offline_gui_test_mode"].is_boolean())
            base.offline_gui_test_mode = j["offline_gui_test_mode"].get<bool>();
        if (j.contains("mpv_internal_player_enabled") && j["mpv_internal_player_enabled"].is_boolean())
            base.mpv_internal_player_enabled = j["mpv_internal_player_enabled"].get<bool>();
        if (j.contains("mpv_vo") && j["mpv_vo"].is_string())
            base.mpv_vo = j["mpv_vo"].get<std::string>();
        if (j.contains("mpv_hwdec") && j["mpv_hwdec"].is_string())
            base.mpv_hwdec = j["mpv_hwdec"].get<std::string>();
        if (j.contains("mpv_ui_style") && j["mpv_ui_style"].is_string())
            base.mpv_ui_style = j["mpv_ui_style"].get<std::string>();
        if (j.contains("mpv_hdr_tonemap") && j["mpv_hdr_tonemap"].is_boolean())
            base.mpv_hdr_tonemap = j["mpv_hdr_tonemap"].get<bool>();
        if (j.contains("mpv_shader_preset") && j["mpv_shader_preset"].is_string())
            base.mpv_shader_preset = j["mpv_shader_preset"].get<std::string>();
        if (j.contains("mpv_auto_advance") && j["mpv_auto_advance"].is_boolean())
            base.mpv_auto_advance = j["mpv_auto_advance"].get<bool>();
        if (j.contains("mpv_remember_position") && j["mpv_remember_position"].is_boolean())
            base.mpv_remember_position = j["mpv_remember_position"].get<bool>();
        if (j.contains("mpv_autoplay_on_playlist") && j["mpv_autoplay_on_playlist"].is_boolean())
            base.mpv_autoplay_on_playlist = j["mpv_autoplay_on_playlist"].get<bool>();
        if (j.contains("mpv_fullscreen_mode") && j["mpv_fullscreen_mode"].is_string())
            base.mpv_fullscreen_mode = j["mpv_fullscreen_mode"].get<std::string>();
        if (j.contains("mpv_double_click_action") && j["mpv_double_click_action"].is_string())
            base.mpv_double_click_action = j["mpv_double_click_action"].get<std::string>();
        if (j.contains("mpv_hide_cursor_fullscreen") && j["mpv_hide_cursor_fullscreen"].is_boolean())
            base.mpv_hide_cursor_fullscreen = j["mpv_hide_cursor_fullscreen"].get<bool>();
        if (j.contains("mpv_cursor_hide_delay_ms") && j["mpv_cursor_hide_delay_ms"].is_number())
            base.mpv_cursor_hide_delay_ms = j["mpv_cursor_hide_delay_ms"].get<int>();
        if (j.contains("mpv_fullscreen_show_controls_on_move") && j["mpv_fullscreen_show_controls_on_move"].is_boolean())
            base.mpv_fullscreen_show_controls_on_move = j["mpv_fullscreen_show_controls_on_move"].get<bool>();
        if (j.contains("mpv_fullscreen_simple_controls") && j["mpv_fullscreen_simple_controls"].is_boolean())
            base.mpv_fullscreen_simple_controls = j["mpv_fullscreen_simple_controls"].get<bool>();
        if (j.contains("mpv_seekbar_thumbnails") && j["mpv_seekbar_thumbnails"].is_boolean())
            base.mpv_seekbar_thumbnails = j["mpv_seekbar_thumbnails"].get<bool>();
        if (j.contains("mpv_fast_seek_keyframes") && j["mpv_fast_seek_keyframes"].is_boolean())
            base.mpv_fast_seek_keyframes = j["mpv_fast_seek_keyframes"].get<bool>();
        if (j.contains("mpv_fullscreen_instant_hide_overlays") && j["mpv_fullscreen_instant_hide_overlays"].is_boolean())
            base.mpv_fullscreen_instant_hide_overlays = j["mpv_fullscreen_instant_hide_overlays"].get<bool>();
        if (j.contains("mpv_options_always_on_top") && j["mpv_options_always_on_top"].is_boolean())
            base.mpv_options_always_on_top = j["mpv_options_always_on_top"].get<bool>();
        if (j.contains("mpv_settings_close_on_outside_click") && j["mpv_settings_close_on_outside_click"].is_boolean())
            base.mpv_settings_close_on_outside_click = j["mpv_settings_close_on_outside_click"].get<bool>();
        if (j.contains("mpv_settings_remember_last_page") && j["mpv_settings_remember_last_page"].is_boolean())
            base.mpv_settings_remember_last_page = j["mpv_settings_remember_last_page"].get<bool>();
        if (j.contains("mpv_settings_last_page") && j["mpv_settings_last_page"].is_number())
            base.mpv_settings_last_page = std::clamp(j["mpv_settings_last_page"].get<int>(), 0, 19);
        if (j.contains("mpv_playlist_delete_select_prev") && j["mpv_playlist_delete_select_prev"].is_boolean())
            base.mpv_playlist_delete_select_prev = j["mpv_playlist_delete_select_prev"].get<bool>();
        if (j.contains("mpv_detailed_stats_status_bar") && j["mpv_detailed_stats_status_bar"].is_boolean())
            base.mpv_detailed_stats_status_bar = j["mpv_detailed_stats_status_bar"].get<bool>();
        if (j.contains("mpv_detailed_stats_extended") && j["mpv_detailed_stats_extended"].is_boolean())
            base.mpv_detailed_stats_extended = j["mpv_detailed_stats_extended"].get<bool>();
        if (j.contains("mpv_playlist_width") && j["mpv_playlist_width"].is_number())
            base.mpv_playlist_width = std::clamp(j["mpv_playlist_width"].get<int>(), 160, 640);
        if (j.contains("mpv_control_bar_height") && j["mpv_control_bar_height"].is_number())
            base.mpv_control_bar_height = std::clamp(j["mpv_control_bar_height"].get<int>(), 56, 180);
        if (j.contains("mpv_custom_options") && j["mpv_custom_options"].is_object()) {
            base.mpv_custom_options.clear();
            for (auto it = j["mpv_custom_options"].begin(); it != j["mpv_custom_options"].end(); ++it) {
                if (it.value().is_string()) {
                    base.mpv_custom_options[it.key()] = it.value().get<std::string>();
                }
            }
        }
        if (j.contains("mpv_playlist_readd_mode") && j["mpv_playlist_readd_mode"].is_string())
            base.mpv_playlist_readd_mode = j["mpv_playlist_readd_mode"].get<std::string>();
        if (j.contains("mpv_after_playback") && j["mpv_after_playback"].is_string())
            base.mpv_after_playback = j["mpv_after_playback"].get<std::string>();
        if (j.contains("mpv_view_preset") && j["mpv_view_preset"].is_string())
            base.mpv_view_preset = j["mpv_view_preset"].get<std::string>();
        if (j.contains("mpv_show_caption_menu") && j["mpv_show_caption_menu"].is_boolean())
            base.mpv_show_caption_menu = j["mpv_show_caption_menu"].get<bool>();
        if (j.contains("mpv_show_seekbar") && j["mpv_show_seekbar"].is_boolean())
            base.mpv_show_seekbar = j["mpv_show_seekbar"].get<bool>();
        if (j.contains("mpv_show_controls") && j["mpv_show_controls"].is_boolean())
            base.mpv_show_controls = j["mpv_show_controls"].get<bool>();
        if (j.contains("mpv_show_status_bar") && j["mpv_show_status_bar"].is_boolean())
            base.mpv_show_status_bar = j["mpv_show_status_bar"].get<bool>();
        if (j.contains("mpv_color_brightness") && j["mpv_color_brightness"].is_number())
            base.mpv_color_brightness = std::clamp(j["mpv_color_brightness"].get<int>(), -100, 100);
        if (j.contains("mpv_color_contrast") && j["mpv_color_contrast"].is_number())
            base.mpv_color_contrast = std::clamp(j["mpv_color_contrast"].get<int>(), -100, 100);
        if (j.contains("mpv_color_saturation") && j["mpv_color_saturation"].is_number())
            base.mpv_color_saturation = std::clamp(j["mpv_color_saturation"].get<int>(), -100, 100);
        if (j.contains("mpv_color_gamma") && j["mpv_color_gamma"].is_number())
            base.mpv_color_gamma = std::clamp(j["mpv_color_gamma"].get<int>(), -100, 100);
        if (j.contains("mpv_color_hue") && j["mpv_color_hue"].is_number())
            base.mpv_color_hue = std::clamp(j["mpv_color_hue"].get<int>(), -100, 100);
        if (j.contains("mtu_target_value") && j["mtu_target_value"].is_number())
            base.mtu_target_value = std::clamp(j["mtu_target_value"].get<int>(), 576, 1500);
        if (j.contains("mtu_check_interval_sec") && j["mtu_check_interval_sec"].is_number())
            base.mtu_check_interval_sec = std::clamp(j["mtu_check_interval_sec"].get<int>(), 5, 600);
        if (j.contains("log_level") && j["log_level"].is_string())
            base.log_level = j["log_level"].get<std::string>();
        if (j.contains("special_messages") && j["special_messages"].is_array()) {
            base.special_messages = j["special_messages"];
        }
        if (j.contains("special_pane_height") && j["special_pane_height"].is_number()) {
            base.special_pane_height = j["special_pane_height"].get<int>();
        }
        if (j.contains("special_pane_chat_bg") && j["special_pane_chat_bg"].is_boolean()) {
            base.special_pane_chat_bg = j["special_pane_chat_bg"].get<bool>();
        }
        if (j.contains("proxy_popup_width") && j["proxy_popup_width"].is_number()) {
            base.proxy_popup_width = j["proxy_popup_width"].get<int>();
        }
        if (j.contains("proxy_popup_height") && j["proxy_popup_height"].is_number()) {
            base.proxy_popup_height = j["proxy_popup_height"].get<int>();
        }
        if (j.contains("theme_accent") && j["theme_accent"].is_string()) {
            base.theme_accent = j["theme_accent"].get<std::string>();
        }
        if (j.contains("chat_bg_url") && j["chat_bg_url"].is_string()) {
            base.chat_bg_url = j["chat_bg_url"].get<std::string>();
        }
        if (j.contains("ui_state") && j["ui_state"].is_object()) {
            if (!base.ui_state.is_object()) base.ui_state = json::object();
            for (auto& [k, v] : j["ui_state"].items()) base.ui_state[k] = v;
        }
        base.normalize("");
        if (has_mode_key && !has_conc_key) {
            base.max_concurrent_uploads = base.effective_concurrent_uploads();
        } else if (has_conc_key && !has_mode_key) {
            base.channel_multi_upload_mode = (base.max_concurrent_uploads <= 1)
                ? "queue"
                : ("parallel" + std::to_string(std::clamp(base.max_concurrent_uploads, 2, 8)));
        } else if (has_mode_key && has_conc_key) {
            // v4.35.0 Fix: Resolve legacy settings JSON where channel_multi_upload_mode was left as "queue"
            // while max_concurrent_uploads was explicitly configured to 2..8.
            if (base.channel_multi_upload_mode == "queue" && base.max_concurrent_uploads >= 2) {
                base.channel_multi_upload_mode = "parallel" + std::to_string(std::clamp(base.max_concurrent_uploads, 2, 8));
            } else {
                base.max_concurrent_uploads = base.effective_concurrent_uploads();
            }
        }
        return base;
    }
};

struct AppConfig {
    int32_t api_id = 0;
    std::string api_hash;
    std::string bot_token;
    int64_t log_channel_id = 0;
    bool userbot_enabled = false;
    bool userbot_mutate = false;
    bool dev = false;
    int port = 8080;
    std::string host;
    int hash_length = 6;
    int gui = 1;
    int web_playback = 0;
    bool ui_preview = false;
    std::vector<int64_t> allowed_users;
    std::string settings_path = kRuntimeSettingsFile;
    std::string env_path = "telestreambot.env";

    bool has_login_info() const {
        return api_id > 0 && !api_hash.empty() && !bot_token.empty();
    }

    bool save_env_file(std::string& err) const {
        try {
            // Preserve any existing comments/unknown keys while updating managed keys
            std::vector<std::string> lines;
            base::flat_map<std::string, size_t> key_line;
            {
                std::ifstream ifs(env_path);
                if (ifs) {
                    std::string line;
                    while (std::getline(ifs, line)) {
                        std::string t = trim_copy(line);
                        if (!t.empty() && t[0] != '#') {
                            auto eq = t.find('=');
                            if (eq != std::string::npos) {
                                key_line[trim_copy(t.substr(0, eq))] = lines.size();
                            }
                        }
                        lines.push_back(line);
                    }
                }
            }

            if (lines.empty()) {
                lines.push_back("# TeleStream Bot (C++20 + TDLib) Environment Configuration");
                lines.push_back("# Auto-saved by TeleStream Bot Account Connect & Login");
            }

            auto set_kv = [&](const std::string& k, const std::string& v) {
                std::string entry = k + "=" + v;
                auto it = key_line.find(k);
                if (it != key_line.end()) {
                    lines[it->second] = entry;
                } else {
                    key_line[k] = lines.size();
                    lines.push_back(entry);
                }
            };

            set_kv("API_ID", std::to_string(api_id));
            set_kv("API_HASH", api_hash);
            set_kv("BOT_TOKEN", bot_token);
            if (log_channel_id != 0) set_kv("LOG_CHANNEL", std::to_string(log_channel_id));
            if (!allowed_users.empty()) {
                std::string au;
                for (size_t i = 0; i < allowed_users.size(); ++i) {
                    if (i > 0) au += ",";
                    au += std::to_string(allowed_users[i]);
                }
                set_kv("ALLOWED_USERS", au);
            }
            set_kv("PORT", std::to_string(port));
            if (!host.empty()) set_kv("HOST", host);
            set_kv("HASH_LENGTH", std::to_string(hash_length));
            set_kv("GUI", std::to_string(gui));
            set_kv("WEB_PLAYBACK", std::to_string(web_playback));
            set_kv("USERBOT_ENABLED", userbot_enabled ? "true" : "false");
            set_kv("USERBOT_ENABLE_MUTATIONS", userbot_mutate ? "true" : "false");
            set_kv("USERBOT_ALLOWED_CHATS", get_runtime().userbot_allowed_chats);

            std::string tmp_path = env_path + ".tmp";
            {
                std::ofstream ofs(tmp_path, std::ios::out | std::ios::trunc);
                if (!ofs) {
                    err = "failed to open " + tmp_path + " for writing";
                    return false;
                }
                for (const auto& l : lines) ofs << l << "\n";
                ofs.flush();
                if (!ofs.good()) {
                    err = "failed flushing " + tmp_path;
                    return false;
                }
            }
            std::error_code ec;
            std::filesystem::rename(tmp_path, env_path, ec);
            if (ec) {
                // Fallback direct write on Windows if rename collides
                std::ofstream ofs(env_path, std::ios::out | std::ios::trunc);
                if (!ofs) {
                    err = "failed to write " + env_path;
                    return false;
                }
                for (const auto& l : lines) ofs << l << "\n";
                ofs.flush();
                std::filesystem::remove(tmp_path, ec);
            }
            return true;
        } catch (const std::exception& e) {
            err = e.what();
            return false;
        }
    }

    mutable std::mutex settings_mu;
    RuntimeSettings runtime;

    RuntimeSettings get_runtime() const {
        std::lock_guard<std::mutex> lk(settings_mu);
        return runtime;
    }

    bool save_runtime(RuntimeSettings next, RuntimeSettings& out_saved, std::string& err) {
        next.normalize(bot_token);
        std::lock_guard<std::mutex> lk(settings_mu);
        try {
            std::ofstream ofs(settings_path, std::ios::binary | std::ios::trunc);
            if (!ofs) {
                err = "failed to open settings file for writing: " + settings_path;
                return false;
            }
            ofs << next.to_json().dump(2) << "\n";
            runtime = next;
            out_saved = runtime;
            return true;
        } catch (const std::exception& e) {
            err = e.what();
            return false;
        }
    }

    void load_from_env_and_file(const std::string& env_file = "telestreambot.env") {
        env_path = env_file;
        base::flat_map<std::string, std::string> env_map;
        std::vector<std::string> multi_tokens;

        std::ifstream ifs(env_path);
        if (ifs) {
            std::string line;
            while (std::getline(ifs, line)) {
                line = trim_copy(line);
                if (line.empty() || line[0] == '#') continue;
                auto eq = line.find('=');
                if (eq == std::string::npos) continue;
                std::string k = trim_copy(line.substr(0, eq));
                std::string v = strip_quotes(line.substr(eq + 1));
                env_map[k] = v;
                if (k.rfind("MULTI_TOKEN", 0) == 0 && !v.empty()) {
                    multi_tokens.push_back(v);
                }
            }
        }

        auto get_str = [&](const char* key, const std::string& def = "") -> std::string {
#ifdef _WIN32
            char* ev_buf = nullptr;
            size_t ev_len = 0;
            if (_dupenv_s(&ev_buf, &ev_len, key) == 0 && ev_buf != nullptr) {
                std::string ev_val = trim_copy(ev_buf);
                std::free(ev_buf);
                if (!ev_val.empty()) return ev_val;
            }
#else
            if (const char* ev = std::getenv(key); ev && *ev) return trim_copy(ev);
#endif
            auto it = env_map.find(key);
            if (it != env_map.end() && !it->second.empty()) return it->second;
            return def;
        };
        auto get_int = [&](const char* key, int def) -> int {
            std::string s = get_str(key);
            if (s.empty()) return def;
            try { return std::stoi(s); } catch (...) { return def; }
        };
        auto get_i64 = [&](const char* key, int64_t def) -> int64_t {
            std::string s = get_str(key);
            if (s.empty()) return def;
            try { return std::stoll(s); } catch (...) { return def; }
        };
        auto get_dbl = [&](const char* key, double def) -> double {
            std::string s = get_str(key);
            if (s.empty()) return def;
            try { return std::stod(s); } catch (...) { return def; }
        };
        auto get_bool = [&](const char* key, bool def) -> bool {
            std::string s = to_lower_copy(get_str(key));
            if (s.empty()) return def;
            return s == "1" || s == "true" || s == "yes" || s == "on";
        };

        api_id = get_int("API_ID", 0);
        api_hash = get_str("API_HASH");
        bot_token = get_str("BOT_TOKEN");
        log_channel_id = normalize_log_channel_id(get_i64("LOG_CHANNEL", 0));
        userbot_enabled = get_bool("USERBOT_ENABLED", false);
        userbot_mutate = get_bool("USERBOT_ENABLE_MUTATIONS", false);
        dev = get_bool("DEV", false);
        port = get_int("PORT", 8080);
        host = get_str("HOST");
        if (host.empty()) host = "http://127.0.0.1:" + std::to_string(port);
        hash_length = std::clamp(get_int("HASH_LENGTH", 6), 5, 32);
#ifdef _WIN32
        gui = get_int("GUI", 1);
#else
        gui = get_int("GUI", 0);
#endif
        {
            allowed_users.clear();
            std::string au = get_str("ALLOWED_USERS", "");
            std::string cur;
            auto flush_u = [&]() {
                std::string t = trim_copy(cur);
                cur.clear();
                if (t.empty()) return;
                try { allowed_users.push_back(std::stoll(t)); } catch (...) {}
            };
            for (char c : au) {
                if (c == ',' || c == ' ' || c == ';' || c == '\n' || c == '\r') flush_u();
                else cur.push_back(c);
            }
            flush_u();
        }
        web_playback = get_int("WEB_PLAYBACK", 0);

        RuntimeSettings rs;
        rs.userbot_rate_mode = get_str("USERBOT_RATE_MODE", "rps");
        rs.userbot_absolute_interval_ms = get_int("USERBOT_ABSOLUTE_INTERVAL_MS", 0);
        rs.userbot_rate_rps = get_dbl("USERBOT_RATE_RPS", 0.7);
        rs.userbot_burst = get_int("USERBOT_BURST", 2);
        rs.userbot_upload_workers = get_int("USERBOT_UPLOAD_WORKERS", 0);
        rs.userbot_upload_sessions = get_int("USERBOT_UPLOAD_SESSIONS", 0);
        rs.userbot_upload_threads = get_int("USERBOT_UPLOAD_THREADS", 8);
        rs.userbot_upload_connections = get_int("USERBOT_UPLOAD_CONNECTIONS", 8);
        rs.userbot_allowed_chats = get_str("USERBOT_ALLOWED_CHATS", "");
        rs.worker_bot_tokens = normalize_worker_tokens(multi_tokens, bot_token);
        rs.bot_rate_rps = get_dbl("BOT_RATE_RPS", 10.0);
        rs.bot_rate_burst = get_int("BOT_RATE_BURST", 10);
        rs.stream_prefetch_chunks = get_int("STREAM_PREFETCH_CHUNKS", 16);
        rs.stream_max_cache_seconds = get_int("STREAM_MAX_CACHE_SECONDS", 60);
        rs.stream_chunk_size_kb = get_int("STREAM_CHUNK_SIZE_KB", 1024);
        rs.stream_adaptive_fallback = get_bool("STREAM_ADAPTIVE_FALLBACK", true);

        // Overlay persisted telestreambot.settings.json if present
        std::ifstream sfs(settings_path);
        if (sfs) {
            try {
                json j = json::parse(sfs);
                auto env_tokens = rs.worker_bot_tokens;
                auto env_allowed = rs.userbot_allowed_chats;
                rs = RuntimeSettings::from_json_overlay(j, rs);
                if (rs.userbot_allowed_chats.empty() && !env_allowed.empty()) {
                    rs.userbot_allowed_chats = env_allowed;
                }
                if (j.contains("worker_bot_tokens")) {
                    rs.worker_bot_tokens.insert(rs.worker_bot_tokens.end(), env_tokens.begin(), env_tokens.end());
                }
            } catch (...) {
            }
        }
        rs.normalize(bot_token);
        std::lock_guard<std::mutex> lk(settings_mu);
        runtime = std::move(rs);
    }
};

} // namespace tsb

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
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

namespace tsb {

// UTF-8 safe std::filesystem::path conversion on Windows (MinGW std::filesystem::path(std::string) uses ANSI CP!)
inline std::filesystem::path utf8_to_fs_path(const std::string& u8) {
#ifdef _WIN32
    if (u8.empty()) return std::filesystem::path();
    int wlen = MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), nullptr, 0);
    if (wlen <= 0) return std::filesystem::path(u8);
    std::wstring ws(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), ws.data(), wlen);
    return std::filesystem::path(ws);
#else
    return std::filesystem::path(u8);
#endif
}

inline std::string fs_path_to_utf8(const std::filesystem::path& p) {
#ifdef _WIN32
    std::wstring ws = p.wstring();
    if (ws.empty()) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return p.string();
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), len, nullptr, nullptr);
    return out;
#else
    return p.string();
#endif
}

} // namespace tsb
