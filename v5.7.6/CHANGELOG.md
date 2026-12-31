# Changelog

All notable changes to **Somethinggram** are documented in this file.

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
