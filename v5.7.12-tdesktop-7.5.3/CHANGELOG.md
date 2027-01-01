# Changelog

All notable changes to **Somethinggram** are documented in this file.

## [v5.7.12-tdesktop-7.5.3] - 2027-01-01
### Fixed
- **Player Focus & Zero Flicker**: Replaced redundant `raise()`/`BringWindowToTop()` calls with flicker-free Win32 foreground activation and same-PID 50ms/180ms post-popup guards (`[FOCUS_HWND]`), ensuring the open Player immediately receives focus on playlist append without flickering or stealing focus from external apps.
- **Single In-Card Selection Order Pill**: Eliminated duplicate selection-order badges and embedded a single native Telegram selection-order pill (`#1`, `#2`, …) directly inside the top-right corner of the message card `g` using `PainterHighQualityEnabler` and `st::activeButtonBg`.
- **Right-Click `"Add to Playlist"` Always Available**: Renamed `"Add to Player Playlist"` to `"Add to Playlist"`, removed the non-empty playlist gate, and enabled queueing directly into an empty playlist without auto-playing (with toast confirmation when the player is closed).
- **Network Interruption Recovery, Cached-Fragment Integrity & Up/Down Saturation**: Validated exact expected part byte lengths in `CloudStreamBridge` (eliminating `Invalid NAL unit size` / corrupt cached-fragment playback), expanded per-stream RAM LRU cache to 64 MiB (512 parts), added 3x per-chunk retry with automatic `loader` reset + `refreshFileReference` recovery while preserving cached parts, increased default streaming lookahead prefetch to 16 chunks, saturated uploads to 8 concurrent sessions × 8 MiB (64 MiB pipeline), added `SO_KEEPALIVE` + fast 1-retry in `LocalAdapterSocks5Proxy`, and configured libmpv with `stream-lavf-o` reconnect + 256/128 MiB cache + 60s readahead.
- **Video Area Mouse Click Controls**: Wired `Qt::LeftButton` (single-click Pause/Resume with 210ms double-click debounce, center double-click Fullscreen, left/right 20% double-click or Shift/Ctrl+Click ±10s seek) and `Qt::MiddleButton` (Pause/Resume) in `SgAngleVideoViewport` with `[PLAYER_CLICK]` telemetry.

### Added
- **Floating Player Launcher Button Above Proxy Icon**: Added native Telegram `SgFloatingPlayerButton` (`Ui::AbstractButton` + `PainterHighQualityEnabler` + `rpl` reactive playlist count) directly above the floating Proxy icon in `Dialogs::Widget`. Displays active accent color and numeric playlist count badge when items exist; renders in monochrome/disabled-like styling with hidden badge when empty while remaining 100% clickable to open/focus the Player.
- **Player Settings Manual-Close Default & Two New Persisted Options**: Changed `SgAngleSettingsSheet` default behavior so clicking outside no longer auto-closes the settings sheet (closes only via `✕` or `Esc`). Added two persisted options on Page 0 (`Player`): **Close Player Settings when clicking outside** (Default: Disabled) and **Remember last opened settings section** (Default: Enabled, persisted via `mpv_settings_last_page`).
- **Complete Idle Flush on Last Playing Playlist Item Deletion**: Added `SgMpvPlayer::flushToIdle()` + `idleFlushed` signal, invoked on last-item deletion in `playlistRemove()`, `playlistClear()`, and `stop()`, plus `SgAngleVideoViewport::clearFrameToIdle()`, `SgAngleControlBar::resetToIdle()`, and `_telemetryTimer` idle guard so deleting the last playing item immediately purges stale video frames, metadata, duration, scrubber state, and status bar telemetry back to a clean idle state.
- **Perpetually Decisive Logging Overhaul**: Fixed `ConsoleHub::log_module` so high-volume upstream Telegram noise (`Lang Warning: Unknown key`, `Reading: readInbox`/`readOutbox`, `Download (`, `Upload (`, `RPC Info:`, `Message Info:`, `Session Info:`, `AuthKey Info:`, `MTP Info:`, and `MTPROTO` trace packets) is suppressed even when `TRACE` logging is active (opt-in via `SG_VERBOSE_MTPROTO=1`), and added structured `[SETTINGS]`, `[PLAYLIST]`, `[PLAYER]`, `[PLAYER_UI]`, `[HTTP_RANGE]`, `[CACHE_IO]`, `[FOCUS_HWND]`, `[PLAYER_CLICK]`, and `[PLAYER_LAUNCHER]` diagnostics.
- **Proactive UX Polish (v1.57)**: Added subtle manual-close border pulse + 1.8s `"Manual close only (✕ or Esc)"` feedback pill (`base::Timer`), active section pill in the Options header, crimson hover highlight on the `✕` close button, helpful idle viewport subtitle, and softly dimmed idle seekbar thumb when no media is loaded.

## [v5.7.7-tdesktop-7.5.3] - 2026-12-30

### Fixed
- **Multi-File Playback Foreground Focus (#126)**: Added `bringToForegroundWin32()` using `AllowSetForegroundWindow(ASFW_ANY)`, `AttachThreadInput`, `SetWindowPos(HWND_TOPMOST -> HWND_NOTOPMOST)`, and `SetForegroundWindow` with `0ms`/`120ms` follow-up timers so launching single or multi-file playback always raises and focuses the media player window above Somethinggram.
- **Fullscreen Collapse on Mouse Movement (#127)**: Eliminated layout-bar `show()` calls inside `handleVideoMouseMove()` during fullscreen. Fullscreen now keeps `_videoSurface` edge-to-edge and reveals only a frameless translucent floating MPV OSC overlay (`_fsOscOverlay`) without altering window layout or fullscreen flags.
- **Carved Selection-Order Badge (#128)**: Upgraded selection-order badge painting in `history_view_message.cpp` to a carved metallic-enamel beveled ring with specular highlight and engraved drop-shadow numeral across selected messages.
- **Windows Explorer `Ctrl+Click` / `Shift+Click` Selection (#129)**: Added automatic selection anchor fallback from `_selected` when `reg.anchor() == 0` so `Shift+Click` contiguous range selection and `Ctrl+Click` individual toggles work reliably, with `[SELECTION]` diagnostics.
- **1:1 MPC-HC Classic Chrome & Switchable 1:1 MPV Floating OSC HUD (#130)**: Removed the non-authentic 40 px custom `_topBar` and noisy bottom text-pill buttons, delivering authentic 1:1 MPC-HC Classic Chrome (menu bar + full-bleed video + classic seekbar/icon transport + status bar) plus a switchable `View -> Player UI Style -> MPV Floating OSC HUD` mode; removed deprecated `stream-lavf-o` libmpv option.
- **Win32 Exit Crash `0xC0000005` (#131)**: Connected `QCoreApplication::aboutToQuit` to `SgMediaPlayerWindow::shutdownForQuit()`, cleanly stopping timers, destroying floating overlays, removing the native Win32 mouse event filter, and shutting down `libmpv` before `QApplication` tears down HWNDs.
- **Zero-Copy D3D11VA Hardware Decoding (#132)**: Defaulted `mpv_hwdec` to `d3d11va` with `hwdec-codecs=all` and clean stream-stop abort guard before loading a new URL.

### Added
- **Deepest-Level Diagnostic Logging & Win32 SEH Crash Minidumps (#133)**: Added dynamic `dbghelp.dll` symbolized stack backtrace + `MiniDumpWriteDump` (`.dmp`) capture in `ConsoleHub::win32_unhandled_exception_filter`, structured `[WIN32_FOCUS]`, `[FULLSCREEN]`, `[SELECTION]`, and `[MPV_DEEP]` log categories, and synced `CHANGELOG.md` through `v5.7.7`.

## [v5.7.6-tdesktop-7.5.3] - 2026-12-29

### Added
- Instant borderless & exclusive fullscreen modes, seekbar thumbnail previews, fast keyframe seek, and 100% MPV option parity dialog (`O`).
- Auto-play on playlist creation, mouse wheel seek/volume, and Win32 click-through native mouse filter over embedded `libmpv` HWND.

## [v5.7.0 – v5.7.5-tdesktop-7.5.3] - 2026-12-20 to 2026-12-28

### Added
- Native C++23 Somethinggram fork based on Telegram Desktop `v7.5.3` with embedded `libmpv-2.dll` internal media player (`gpu` + `d3d11`), M3U/M3U8 livestream playlist dock, Selection-Order Registry (`1..N`), Special Messages resizable dock, and unified async logger (`logs/somethinggram_log_*.log`).
- Offline Post-Auth Pseudo-Session DC Mimicry (`--sg-lbbdsa-pseudo-session`) and Pseudo-Interactive Live Windows VM LBBDSA verification.

## [v4.45.0 – v5.6.1] - 2026-12-05 to 2026-12-19

### Added
- Cross-group pipelined Fair-Share 32 MiB MTProto uploads, hardened loopback-only (`127.0.0.1`) streaming media server, smart MTU auto-fix guard, resizable Proxy Settings popup, and centralized logging consolidation.

## [v4.44.0] - 2026-12-04

### Added
- **Option A — Fair-Share 32 MiB TDLib Upload Patch (`tdlib_patch/tdlib_fairshare_32mb_upload.patch`)**: Expands TDLib's upload resource budget from `4 MiB` greedy single-file allocation to `32 MiB` Fair-Share equal-split across 8 simultaneous uploads.
- **Isolated Mock-DC LBBDSA Verification Harness (`tests/mock_tdlib_dc/`)**: Deterministic Linux test harness simulating a 200 Mbps Telegram Data Center uplink to verify 8/8 simultaneous upload fairness (`1.02×` spread, `197.3 Mbps` aggregate) and strict Batch-of-8 barriers.
- **100% Cloud GitHub Actions CI/CD (`.github/workflows/ci_build_and_release.yml`)**:
  - Automated C++23 unit tests (`11/11`) + live Mock-DC LBBDSA verification + headless UI screenshot capture + strict anti-spam process-tree teardown.
  - Permanent unlimited TDLib build cache (`tdlib-cache` rolling pre-release keyed by patch SHA-256).
  - Automated Win64 MinGW-w64 cross-compilation and Permanent GitHub Release publication with `SHA256SUMS.txt`.
- **Unified Single-Script GitHub Sync & Auto-Updater (`tsb_github_sync.py`)**: Zero-dependency Python 3 CLI for repo binding, versioned publishing, CI status inspection, and SHA-256-verified hot updates.

### Fixed
- **Album Completion Race (`early_send_results_`)**: Eliminated race condition when all files in an album finish uploading simultaneously under Fair-Share scheduling.
- **Stale `speed_bps` Double-Counting**: Cleared per-item wire speed immediately upon `truly_completed` so group aggregate throughput and ETA remain exact.
- **Batch-of-8 Queue Isolation**: Enforced strict batch barrier so queued items `9..N` remain cleanly at `0 B` until the active batch of 8 finishes.
