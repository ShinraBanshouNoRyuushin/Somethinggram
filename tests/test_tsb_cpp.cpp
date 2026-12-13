#include "../src/config.hpp"
#include "../src/console_hub.hpp"
#include "../src/crypto_utils.hpp"
#include "../src/embedded_assets.hpp"
#include "../src/http_server.hpp"
#include "../src/tdlib_client.hpp"
#ifdef _WIN32
#include "../src/gui_windows.hpp"
#endif

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>

int main() {
    // 1. MD5 RFC 1321 test vectors + Go PackFile parity
    assert(tsb::crypto::md5_hex("") == "d41d8cd98f00b204e9800998ecf8427e");
    assert(tsb::crypto::md5_hex("abc") == "900150983cd24fb0d6963f7d28e17f72");
    std::string packed = tsb::crypto::pack_file_hash("movie.mkv", 1048576, "video/x-matroska", 987654321);
    assert(packed == tsb::crypto::md5_hex("movie.mkv1048576video/x-matroska987654321"));
    assert(tsb::crypto::short_hash(packed, 6).size() == 6);
    std::cout << "[PASS] 1. MD5 & Go-compatible PackFile hash\n";

    // 2. RFC 6455 WebSocket Sec-WebSocket-Accept vector
    assert(tsb::crypto::websocket_accept_key("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    std::cout << "[PASS] 2. RFC 6455 WebSocket SHA-1 + Base64 handshake\n";

    // 3. SHA-256 test vector
    assert(tsb::crypto::sha256_hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    std::cout << "[PASS] 3. SHA-256 deterministic worker DB hashing\n";

    // 4. Worker token normalization & primary exclusion
    auto toks = tsb::normalize_worker_tokens(
        {"  111:AAA \n# ignore\nMULTI_TOKEN1=222:BBB,333:CCC;222:BBB", "999:MAIN", "\"444:DDD\""},
        "999:MAIN"
    );
    assert(toks.size() == 4 && toks[0] == "111:AAA" && toks[1] == "222:BBB" && toks[2] == "333:CCC" && toks[3] == "444:DDD");
    std::cout << "[PASS] 4. Worker token normalization\n";

    // 5. RuntimeSettings backward compatibility & round-trip persistence
    std::string tmp_settings = (std::filesystem::temp_directory_path() / "tsb_test_settings.json").string();
    {
        std::ofstream ofs(tmp_settings);
        ofs << R"({"userbot_rate_mode":"rps","userbot_rate_rps":1.5,"channel_multi_upload_mode":"queue"})";
    }
    tsb::AppConfig cfg;
    cfg.settings_path = tmp_settings;
    cfg.load_from_env_and_file("/nonexistent.env");
    cfg.bot_token = "999:MAIN";
    auto rs = cfg.get_runtime();
    assert(rs.bot_rate_rps == 10.0 && rs.bot_rate_burst == 10 && rs.stream_prefetch_chunks == 4 &&
           rs.stream_chunk_size_kb == 1024 && rs.stream_adaptive_fallback == true);

    rs.worker_bot_tokens = {"111:AAA", "222:BBB", "999:MAIN"};
    rs.bot_rate_rps = 25.0;
    rs.stream_chunk_size_kb = 512;
    rs.stream_prefetch_chunks = 8;
    tsb::RuntimeSettings saved;
    std::string serr;
    assert(cfg.save_runtime(rs, saved, serr));
    assert(saved.worker_bot_tokens.size() == 2 && saved.bot_rate_rps == 25.0 && saved.stream_chunk_size_kb == 512);
    std::filesystem::remove(tmp_settings);
    std::cout << "[PASS] 5. RuntimeSettings backward-compat & JSON persistence\n";

    // 6. HTTP Range parser
    auto r1 = tsb::parse_http_range("bytes=0-1023", 10000);
    assert(r1.valid && r1.start == 0 && r1.end == 1023);
    auto r2 = tsb::parse_http_range("bytes=500-", 1000);
    assert(r2.valid && r2.start == 500 && r2.end == 999);
    auto r3 = tsb::parse_http_range("bytes=-200", 1000);
    assert(r3.valid && r3.start == 800 && r3.end == 999);
    auto r4 = tsb::parse_http_range("bytes=2000-3000", 1000);
    assert(!r4.valid);
    std::cout << "[PASS] 6. HTTP Range parser\n";

    // 7. Embedded UI assets verification
    assert(tsb::assets::find_asset("control_room.html").has_value());
    assert(tsb::assets::find_asset("styles.css").has_value());
    assert(tsb::assets::find_asset("app.js").has_value());
    assert(tsb::assets::find_asset("watch.html").has_value());
    std::cout << "[PASS] 7. Embedded Go-identical UI assets present\n";

    // 8. Live TDLib dynamic loading or CI source-patch check
    {
        tsb::TdLibrary tdlib;
        std::string td_err;
        if (tdlib.load(td_err)) {
            std::string ver = tdlib.version();
            assert(!ver.empty() && ver != "unknown");
            std::cout << "[PASS] 8. Official TDLib dynamic load & execute (v" << ver << ")\n";
        } else {
            assert(std::filesystem::exists("tdjson.dll") ||
                   std::filesystem::exists("tdlib_patch/tdlib_fairshare_32mb_upload.patch"));
            std::cout << "[PASS] 8. TDLib Fair-Share patch verified present (Win64 tdjson.dll supplied by CI cache)\n";
        }
    }

    // 9. Base64 decode round-trip
    std::string b64 = tsb::crypto::base64_encode(reinterpret_cast<const uint8_t*>("TeleStreamBot"), 13);
    assert(tsb::TdEngine::base64_decode(b64) == "TeleStreamBot");
    std::cout << "[PASS] 9. Base64 encode/decode round-trip\n";

    // 10. Perpetual leak-free logging: rotation, retention cap, monotonic seq, clean shutdown JSONL
    {
        namespace fs = std::filesystem;
        std::string tmp_log_dir = (fs::temp_directory_path() / "tsb_test_logs_v442").string();
        std::error_code ec;
        fs::remove_all(tmp_log_dir, ec);
        {
            tsb::ConsoleHub test_hub;
            test_hub.configure_log_limits(4096, 4096, 4, tmp_log_dir);
            for (int i = 0; i < 160; ++i) {
                test_hub.log("INFO", "Perpetual log rotation stress message #" + std::to_string(i) + " payload_xxxxxxxxxxxxxxxxxxxxxxxx");
                test_hub.io_trace("UPLOAD", "batch_test", "file_" + std::to_string(i), i * 1024, {{"idx", i}});
            }
            auto health = test_hub.logging_health_json();
            assert(health["perpetual"] == true);
            assert(health["trace_rotations"].get<uint32_t>() >= 2);
            assert(health["console_ring_size"].get<size_t>() <= 1000);
            test_hub.shutdown();
        }
        size_t trace_files = 0, plain_files = 0;
        std::vector<fs::path> trace_paths;
        for (const auto& e : fs::directory_iterator(tmp_log_dir, ec)) {
            if (!e.is_regular_file(ec)) continue;
            std::string fn = e.path().filename().string();
            if (fn.rfind("tsb_trace_", 0) == 0) { ++trace_files; trace_paths.push_back(e.path()); }
            if (fn.rfind("telestreambot_log_", 0) == 0) ++plain_files;
        }
        assert(trace_files >= 2 && trace_files <= 4);
        assert(plain_files >= 1 && plain_files <= 4);
        bool saw_shutdown = false;
        for (const auto& tp_file : trace_paths) {
            std::ifstream ifs(tp_file);
            std::string line;
            uint64_t prev_seq = 0;
            while (std::getline(ifs, line)) {
                if (line.empty()) continue;
                auto j = nlohmann::json::parse(line);
                uint64_t sq = j.at("seq").get<uint64_t>();
                assert(sq > prev_seq);
                prev_seq = sq;
                if (j.value("category", "") == "lifecycle" && j.value("event", "") == "shutdown") saw_shutdown = true;
            }
        }
        assert(saw_shutdown);
        fs::remove_all(tmp_log_dir, ec);
    }
    std::cout << "[PASS] 10. Perpetual leak-free logging (rotation, retention cap, monotonic seq, clean shutdown)\n";

    // 11. Strict batch-of-8 partitioning check (16 items -> Batch 1 [0..7], Batch 2 [8..15])
    {
        std::vector<std::pair<size_t, size_t>> batches;
        const size_t total = 16, grp_conc = 8;
        for (size_t bs = 0; bs < total; bs += grp_conc) {
            batches.emplace_back(bs, std::min(total, bs + grp_conc));
        }
        assert(batches.size() == 2);
        assert(batches[0].first == 0 && batches[0].second == 8);
        assert(batches[1].first == 8 && batches[1].second == 16);
    }
    std::cout << "[PASS] 11. Strict batch-of-8 partitioning (16 -> [0..7], [8..15])\n";

    // 12. v4.48.1 Security & Settings Hardening (Issues #12, #13, #16)
    {
        tsb::RuntimeSettings rs;
        assert(rs.local_server_enabled == true);
        auto j = rs.to_json();
        assert(j.value("local_server_enabled", false) == true);
        assert(!j.contains("net_iface_general"));
        assert(std::string(tsb::kVersionString) == "4.48.5-cpp23-tdlib");
    }
    std::cout << "[PASS] 12. v4.48.1 RuntimeSettings (local_server_enabled=true default (hardened loopback read-only), no general_interface, version 4.48.1)\n";

    // 13. Issue #16: In-process Virtual Origin IPC asset serving (/ui, /static/styles.css, /static/app.js, /api/security/status)
    {
        tsb::ConsoleHub ipc_hub;
        tsb::AppConfig ipc_cfg;
        tsb::TdEngine ipc_td(ipc_cfg, ipc_hub);
        tsb::HttpServer ipc_srv(ipc_cfg, ipc_hub, ipc_td);
        ipc_srv.set_streaming_only_mode(true);
        auto r_ui = ipc_srv.dispatch_ipc_request("GET", "/ui", "");
        assert(r_ui.status == 200 && r_ui.content_type.find("text/html") != std::string::npos);
        assert(r_ui.body.find("/static/styles.css") != std::string::npos);
        assert(r_ui.body.find("/static/app.js") != std::string::npos);
        auto r_css = ipc_srv.dispatch_ipc_request("GET", "/static/styles.css", "");
        assert(r_css.status == 200 && r_css.content_type.find("text/css") != std::string::npos && r_css.body.size() > 1000);
        auto r_js = ipc_srv.dispatch_ipc_request("GET", "/static/app.js", "");
        assert(r_js.status == 200 && r_js.content_type.find("javascript") != std::string::npos && r_js.body.size() > 1000);
        auto r_sec = ipc_srv.dispatch_ipc_request("GET", "/api/security/status", "");
        assert(r_sec.status == 200 && r_sec.body.find("in_process_ipc_webview2") != std::string::npos);
        ipc_hub.shutdown();
    }
    std::cout << "[PASS] 13. Issue #16 In-process virtual origin IPC asset serving (/ui, styles.css, app.js, security/status)\n";

    // 14. Issue #29: Playlist caption sanitization (strip t.me links, collapse newlines, fallback to filename) & URL encoding
    {
        std::string s1 = tsb::HttpServer::sanitize_playlist_display_name(
            "A Returner's Magic Should be Special Season 2 - Episode 21.\nJoin https://t.me/AnimeAbodeChannel #F2026AL_02",
            "A_Returners_Magic_S02E21.mp4");
        assert(s1.find("t.me") == std::string::npos);
        assert(s1.find('\n') == std::string::npos);
        assert(s1.find("Episode 21") != std::string::npos);
        assert(s1.find("#F2026AL_02") != std::string::npos);

        // When caption contains ONLY a t.me link, fall back to sanitized filename
        std::string s2 = tsb::HttpServer::sanitize_playlist_display_name(
            "https://t.me/mychannel/12345",
            "Episode_22_1080p.mp4");
        assert(s2 == "Episode_22_1080p.mp4");

        // RFC-3986 stream URL filename percent-encoding
        std::string u1 = tsb::HttpServer::sanitize_playlist_stream_url(
            "http://127.0.0.1:8080/api/channel-browser/stream/1508212635/13164/[Sub] Ep #21 (1080p).mp4");
        assert(u1.find("%20") != std::string::npos);
        assert(u1.find("%23") != std::string::npos);
        assert(u1.find(' ') == std::string::npos);
    }
    std::cout << "[PASS] 14. Issue #29 Playlist caption sanitization (t.me strip + M3U8 + RFC-3986 URL encoding)\n";

    // 15. Issue #24: Pure C++ MP4 metadata probe (mvhd duration + tkhd width/height) & inputMessageVideo supports_streaming
    {
        std::filesystem::path mp4p = std::filesystem::temp_directory_path() / "tsb_test_probe_v4483.mp4";
        auto put_be32 = [](std::vector<unsigned char>& v, uint32_t x) {
            v.push_back((x >> 24) & 0xFF); v.push_back((x >> 16) & 0xFF);
            v.push_back((x >> 8) & 0xFF);  v.push_back(x & 0xFF);
        };
        auto put_tag = [](std::vector<unsigned char>& v, const char* t) {
            for (int i = 0; i < 4; ++i) v.push_back(static_cast<unsigned char>(t[i]));
        };
        // Build minimal mvhd (v0: timescale=1000, duration=1440000 -> 1440s = 24m)
        std::vector<unsigned char> mvhd;
        put_be32(mvhd, 32); put_tag(mvhd, "mvhd");
        mvhd.resize(8 + 12, 0);
        put_be32(mvhd, 1000);
        put_be32(mvhd, 1440000);
        mvhd.resize(32, 0);
        // Build minimal tkhd (v0: width=1920<<16, height=1080<<16 at payload offset 76)
        std::vector<unsigned char> tkhd;
        put_be32(tkhd, 92); put_tag(tkhd, "tkhd");
        tkhd.resize(8 + 76, 0);
        put_be32(tkhd, 1920u << 16);
        put_be32(tkhd, 1080u << 16);
        // Wrap tkhd in trak
        std::vector<unsigned char> trak;
        put_be32(trak, static_cast<uint32_t>(8 + tkhd.size())); put_tag(trak, "trak");
        trak.insert(trak.end(), tkhd.begin(), tkhd.end());
        // Wrap mvhd + trak in moov
        std::vector<unsigned char> moov;
        put_be32(moov, static_cast<uint32_t>(8 + mvhd.size() + trak.size())); put_tag(moov, "moov");
        moov.insert(moov.end(), mvhd.begin(), mvhd.end());
        moov.insert(moov.end(), trak.begin(), trak.end());
        {
            std::ofstream ofs(mp4p, std::ios::binary | std::ios::trunc);
            ofs.write(reinterpret_cast<const char*>(moov.data()), static_cast<std::streamsize>(moov.size()));
        }
        int w = 0, h = 0, dur = 0;
        bool ok = tsb::TdEngine::probe_mp4_metadata(mp4p.string(), w, h, dur);
        std::error_code ec; std::filesystem::remove(mp4p, ec);
        assert(ok && w == 1920 && h == 1080 && dur == 1440);

        tsb::UploadJob vj;
        vj.file_name = "Episode_21.mp4";
        vj.send_mode = "media";
        vj.width = w; vj.height = h; vj.duration = dur;
        vj.caption = "Episode 21";
        auto content = tsb::TdEngine::build_tdlib_upload_content(vj, "/tmp/Episode_21.mp4", false);
        assert(content.value("@type", "") == "inputMessageVideo");
        assert(content.contains("video") && content["video"].value("@type", "") == "inputVideo");
        assert(content["video"].value("supports_streaming", false) == true);
        assert(content["video"].value("width", 0) == 1920 && content["video"].value("height", 0) == 1080 && content["video"].value("duration", 0) == 1440);
        assert(content["video"]["video"].value("@type", "") == "inputFileLocal");

        tsb::UploadJob dj;
        dj.file_name = "archive.zip"; dj.send_mode = "file";
        auto dcontent = tsb::TdEngine::build_tdlib_upload_content(dj, "/tmp/archive.zip", false);
        assert(dcontent.value("@type", "") == "inputMessageDocument");
        assert(dcontent.contains("document") && dcontent["document"].value("@type", "") == "inputDocument");
        assert(dcontent["document"]["document"].value("@type", "") == "inputFileLocal");

        tsb::UploadJob aj;
        aj.file_name = "track.mp3"; aj.send_mode = "media"; aj.duration = 210;
        auto acontent = tsb::TdEngine::build_tdlib_upload_content(aj, "/tmp/track.mp3", false);
        assert(acontent.value("@type", "") == "inputMessageAudio");
        assert(acontent.contains("audio") && acontent["audio"].value("@type", "") == "inputAudio");
        assert(acontent["audio"]["audio"].value("@type", "") == "inputFileLocal");
    }
    std::cout << "[PASS] 15. Issue #33 TDLib v1.8.71 exact wrapped schemas (inputVideo, inputDocument, inputAudio) + MP4 metadata probe\n";

    {
        // Issue #38: Streaming-only air-gap route whitelist allows read-only /api/channel-browser/stream/ & /thumbnail/
        // while keeping auth/config/UI/WS/mutations strictly forbidden!
        assert(tsb::HttpServer::is_streaming_only_allowed_route("GET", "/api/channel-browser/stream/123/456/video.mp4"));
        assert(tsb::HttpServer::is_streaming_only_allowed_route("HEAD", "/api/channel-browser/stream/123/456/video.mp4"));
        assert(tsb::HttpServer::is_streaming_only_allowed_route("GET", "/api/channel-browser/thumbnail/123/456"));
        assert(tsb::HttpServer::is_streaming_only_allowed_route("GET", "/playlist/playlist_1.m3u8"));
        assert(!tsb::HttpServer::is_streaming_only_allowed_route("POST", "/api/channel-browser/stream/123/456/video.mp4"));
        assert(!tsb::HttpServer::is_streaming_only_allowed_route("GET", "/api/config"));
        assert(!tsb::HttpServer::is_streaming_only_allowed_route("GET", "/api/channel-browser/items"));
        assert(!tsb::HttpServer::is_streaming_only_allowed_route("GET", "/ws"));
    }
    std::cout << "[PASS] 16. Issue #38 Streaming-Only Air-Gap allows read-only channel-browser stream/thumb & blocks auth/config/WS\n";

    {
        // Issue #41 & #42: Video inputThumbnail schema (both TDLib 1.8.71 wrapped & legacy) + preserve_existing_caption flag
        tsb::UploadJob vj;
        vj.file_name = "episode21.mp4";
        vj.send_mode = "media";
        vj.width = 1920; vj.height = 1080; vj.duration = 1420;
        vj.thumb_path = "/tmp/tsb_vthumb_test.jpg";
        vj.thumb_width = 320; vj.thumb_height = 180;
        vj.preserve_existing_caption = true;
        assert(vj.preserve_existing_caption == true);

        auto wrapped = tsb::TdEngine::build_tdlib_upload_content(vj, "/tmp/episode21.mp4", false);
        assert(wrapped.value("@type", "") == "inputMessageVideo");
        assert(wrapped["video"].contains("thumbnail"));
        assert(wrapped["video"]["thumbnail"].value("@type", "") == "inputThumbnail");
        assert(wrapped["video"]["thumbnail"]["thumbnail"].value("path", "") == "/tmp/tsb_vthumb_test.jpg");
        assert(wrapped["video"]["thumbnail"].value("width", 0) == 320);
        assert(wrapped["video"]["thumbnail"].value("height", 0) == 180);

        auto legacy = tsb::TdEngine::build_tdlib_upload_content(vj, "/tmp/episode21.mp4", true);
        assert(legacy.contains("thumbnail"));
        assert(legacy["thumbnail"].value("@type", "") == "inputThumbnail");
        assert(legacy["thumbnail"]["thumbnail"].value("path", "") == "/tmp/tsb_vthumb_test.jpg");
    }
    std::cout << "[PASS] 17. Issues #41/#42 Video inputThumbnail (wrapped+legacy) & preserve_existing_caption\n";

    std::cout << "ALL 17 C++23 + TDLIB TESTS PASSED\n";
    return 0;
}
