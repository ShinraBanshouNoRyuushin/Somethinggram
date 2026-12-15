# TeleStream Bot v4.48.0 (Fair-Share 32 MiB Win64)

- **Tag:** `v4.48.0`
- **Published:** `2026-12-11T14:43:00Z`
- **Target Commitish:** `Master`

## TeleStream Bot v4.48.0 (4.48.0-cpp23-tdlib)

- **100% Native Windows Pipeline (ZERO Linux Runners, Zero Cross-Compile):** Unit tests, live Mock-DC LBBDSA verification on real tsb-cpp-.exe, Fair-Share 32 MiB tdjson.dll (patch hash cdf8cc1f06cf), and Win64 release packaging all executed natively on Windows Server 2025.
- **Categorized Rolling 5-Version Build-Cache Sub-Branches:** dev/app-win64-build, dev/tdlib-msvc-obj, and dev/index.
- **Permanent GitHub Release:** Direct unlimited downloads with SHA256SUMS.txt, lbbdsa_verification.log, and ci_verification_ui.png attached.

```
6dd12d5786caa68cc14f364be24c96cca6b37c7f81b4c6109adf423664a936ef  TeleStreamBot_v4_48_0_Cpp23_TDLib_Win64.zip
```

### Tracked GitHub Issues
- #14 [CLOSED] Surface Telegram server-side upload error warnings, isolate >4 GiB oversized files so remaining batch items succeed, and fix Retry button
- #13 [CLOSED] Security Overhaul: Remove always-on local HTTP server, hardcode auth inside native app IPC, and add optional on-demand hardened streaming-only local server
- #12 [CLOSED] Remove 'General / Control Adapter' option from Settings and keep only Upload and Download adapters
- #11 [CLOSED] Uploading a file in message Edit Mode sends a new upload instead of replacing the edited message's attachment
- #10 [CLOSED] Copied message captions include extra leading and trailing newlines when pasted
- #9 [CLOSED] [LBBDSA Internal Anomalies] mock_tdjson.cpp Priority-28 Starvation, hero-banner.svg Unclipped Corners & v4.46.0 Proxy-Teardown Gap
- #7 [CLOSED] v4.47.0: Smooth Speed Telemetry, Instant Upload Initiation, Cross-Group Pipelining & Hybrid 4+4 Stagger, Rich-Text Copy/Paste, Scroll-to-Bottom Fix, 10x500MB LBBDSA & GitHub Page Polish
- #5 [CLOSED] v4.46.0: Upload Queue UX polish (collapsible groups, accurate QUEUED/UPLOADED states, manual Clear Done), remove Grouped Album box & flagship GitHub README
- #3 [CLOSED] v4.45.0: Fix reply quotes, drag-select bar, sliding-window 8-slot uploads, Telegram rich-text paste & double-send
- #1 [CLOSED] Consolidate build-cache folders into single `dev` branch & run full-feature Windows LBBDSA
