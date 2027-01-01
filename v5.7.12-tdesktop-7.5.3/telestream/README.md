# `telestream/` — Isolated Native C++20/Qt6 Extension Module

All custom `Telegram-Client-Telestream` functionality lives strictly inside this directory and is linked into pinned upstream `telegramdesktop/tdesktop` (`v7.5.3`) via minimal, auditable hook points in `patches/`.

## Module Roadmap
- `tsb_security.hpp` — Compile-time zero-trust loopback & capability-token invariants (Phase 0).
- `tsb_http_server.*` — Always-on `127.0.0.1` tokenized read-only HTTP Range media server backed directly by `tdesktop`'s native `Media::Streaming::LoaderMtproto` + sanitized caption M3U8 playlist generator (Phase 1).
- `tsb_playlist_hook.*` — Hooks into `HistoryWidget` multi-selection bar & context menu (Phase 1).
- `tsb_replace_media.*` — Caption-preserving Replace Media action via `Api::EditMedia` (Phase 1).
- `tsb_uploader.*` — Fair-Share parallel multi-file uploader tuning on `Storage::Uploader` + native Qt6 Total/Per-Item Network Speed Queue HUD (Phase 1).
- `tsb_special_messages.*` — Native Qt6 dockable Special Messages / Pinned Index Table sidebar with clickable `#Identifier` in-chat search jumps (Phase 1).
