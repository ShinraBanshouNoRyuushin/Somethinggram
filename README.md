# Somethinggram (`v5.0.0` Architecture)

> **Native C++20 / Qt6 Telegram Desktop Vessel (`tdesktop v7.5.3`) + Zero-Trust Loopback Streaming, M3U8 Playlists, Fair-Share Parallel Uploads & Pinned Index Sidebar.**

[![Legacy v4.48.6 Release](https://img.shields.io/github/v/release/ShinraBanshouNoRyuushin/Somethinggram?style=for-the-badge&label=Latest%20Stable%20Release)](https://github.com/ShinraBanshouNoRyuushin/Somethinggram/releases/latest)
[![CI & LBBDSA](https://img.shields.io/github/actions/workflow/status/ShinraBanshouNoRyuushin/Somethinggram/ci_build_and_lbbdsa.yml?branch=Master&style=for-the-badge&label=CI%20%2B%20LBBDSA)](https://github.com/ShinraBanshouNoRyuushin/Somethinggram/actions)
[![Upstream Vessel](https://img.shields.io/badge/tdesktop-v7.5.3%20(MTProto%202.0)-26A5E4?style=for-the-badge&logo=telegram)](https://github.com/telegramdesktop/tdesktop/releases/tag/v7.5.3)
[![Security](https://img.shields.io/badge/Hardening-CFG%20%7C%20CET%20%7C%20ASLR%20%7C%20DEP-b60205?style=for-the-badge)](./SECURITY.md)

## Branch Topology
- **`Master` (Default Branch) / `telegram-client-telestream`:** Active next-generation **`Somethinggram`** native C++20/Qt6 architecture built as a clean, pinned-SHA overlay on official `telegramdesktop/tdesktop v7.5.3`.
- **`legacy-webview-tdlib`:** Preserved, complete, working **`Somethinggram v4.48.6-cpp23-tdlib`** (C++23 + Fair-Share 32 MiB TDLib + WebView2) codebase — kept intact while `v5.0.0` matures.

## Key Engineering Guarantees
1. **First-Party Official MTProto 2.0 + Embedded `libav*`:** Native Telegram Desktop UX, live real-time updates, exact first-frame thumbnails, encrypted `tdata`, and embedded FFmpeg with zero WebView2 overhead.
2. **Minimum Possible Build Time:** 2-stage permanent Pre-Release library cache (`tdesktop-libs-cache`) + `Ninja Multi-Config` + `sccache` compiler caching + zero Node 20 CI actions.
3. **Defense-in-Depth Security & Privacy:** Pinned upstream SHA verification, MSVC `/guard:cf /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /CETCOMPAT /GS` verified via `dumpbin /headers`, zero crash telemetry, and strict `127.0.0.1` 256-bit tokenized read-only streaming.

See [`docs/ARCHITECTURE.md`](./docs/ARCHITECTURE.md) and [`SECURITY.md`](./SECURITY.md) for full details.

## Open-Source Transparency, Public Patch Manifest & Legal Charter

> **Motto:** *Fair, legal, and rightful usage within all applicable laws, Terms & Conditions, and open-source licenses.*

Somethinggram is **100% open source** from the upstream patch applier to the native C++23 engine:
- **Upstream Patch Applier:** [`patches/apply_patches.py`](patches/apply_patches.py)
- **Public Upstream Patch Manifest:** [`patches/UPSTREAM_PATCH_MANIFEST.json`](patches/UPSTREAM_PATCH_MANIFEST.json)
- **Transparency, Attribution & Legal Charter:** [`TRANSPARENCY_AND_LEGAL_CHARTER.md`](TRANSPARENCY_AND_LEGAL_CHARTER.md)
- **Canonical Identity:** Application `Somethinggram` (`Somethinggram.exe`) | API Application `Somethinggram Core Control` | API ID `SCCAPI`
