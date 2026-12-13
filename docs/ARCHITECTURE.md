# Telegram-Client-Telestream Architecture (`v5.0.0`)

## Why Official Telegram Desktop (`tdesktop`) + Native MTProto 2.0
`Telegram-Client-Telestream` uses official `telegramdesktop/tdesktop` (`v7.5.3`, pinned by exact commit SHA `2ace1e894515be4cf8c9e9c69347346404effe42`) as its native C++20/Qt6 vessel:

- **First-Party MTProto 2.0 (Not a Secondary Route):** MTProto 2.0 is Telegram's only wire protocol. TDLib is a wrapper library built *on top* of MTProto 2.0. Official Telegram Desktop speaks Telegram's own first-party C++ MTProto 2.0 engine directly—giving Day-0 protocol parity, native encrypted `tdata` storage, native Passcode Lock, embedded `libav*` (FFmpeg), and direct C++ access to `Media::Streaming::LoaderMtproto` and `Storage::Uploader`.
- **Zero-Bloat Overlay Architecture:** Rather than dumping 1M+ upstream lines into this repository, `Master` contains strictly our `telestream/` C++20/Qt6 module, surgical `patches/`, and CI/LBBDSA pipelines. Upstream rebasing is a single pinned-SHA update.
- **Legacy Preservation:** The complete, working `v4.48.6-cpp23-tdlib` (WebView2 + Fair-Share 32 MiB TDLib) codebase remains preserved intact on the [`legacy-webview-tdlib`](https://github.com/ShinraBanshouNoRyuushin/TeleStreamBot/tree/legacy-webview-tdlib) branch.

## Zero-Catch Build Speed Architecture
1. **Two-Stage Permanent Pre-Release Library Cache (`tdesktop-libs-cache`):** Eliminates GitHub's 7-day `actions/cache` eviction and 10 GB cache cap permanently.
2. **Ninja Multi-Config + `sccache`:** Recompiles only changed `telestream/*.cpp` files on incremental runs instead of rebuilding upstream `tdesktop`.
3. **Zero Node 20 Actions:** Uses native `scripts/msvc_env.ps1` + native `sccache` binary + Node-24-native official GitHub actions (`checkout@v7`, `cache@v6`, `upload-artifact@v7`) for `0` CI warnings.
