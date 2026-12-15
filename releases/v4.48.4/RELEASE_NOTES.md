# TeleStream Bot v4.48.4 (Fair-Share 32 MiB Win64)

- **Tag:** `v4.48.4`
- **Published:** `2026-12-13T03:50:26Z`
- **Target Commitish:** `Master`

## TeleStream Bot v4.48.4 (4.48.4-cpp23-tdlib)

- **100% Native Windows Pipeline (ZERO Linux Runners, Zero Cross-Compile):** Unit tests, live Mock-DC LBBDSA verification on real tsb-cpp-.exe, Fair-Share 32 MiB tdjson.dll (patch hash cdf8cc1f06cf), and Win64 release packaging all executed natively on Windows Server 2025.
- **Categorized Rolling 5-Version Build-Cache Sub-Branches:** dev/app-win64-build, dev/tdlib-msvc-obj, and dev/index.
- **Permanent GitHub Release:** Direct unlimited downloads with SHA256SUMS.txt, lbbdsa_verification.log, and ci_verification_ui.png attached.

```
e827bcbd29d8fe563c191ebb2d19e560ee943b661d4a487d7da89f847d1b73ed  TeleStreamBot_v4_48_4_Cpp23_TDLib_Win64.zip
```

### Tracked GitHub Issues
- #44 [OPEN] Fix 5 log-sniffed anomalies from v4.48.4 traces (dedup item sync, OPTIONS 204 status, repeat keydown filter, 600s getChat negative cache, remove general proxy role)
- #43 [OPEN] Fix Upload Queue header button wrapping layout & rename speed labels to Total/Current Network Speed with consistent math
- #42 [OPEN] Native C++23 Windows Media Foundation + WIC video thumbnail extraction (inputThumbnail) with zero external exe bloat
- #41 [OPEN] Preserve existing message caption & entities on Replace Media (never auto-wipe or substitute filename)
- #39 [CLOSED] fix(tdlib,sync): ignore TDLib updateDeleteMessages(from_cache=true / is_permanent=false) so RAM cache eviction never wipes all visible messages from the feed
- #38 [CLOSED] fix(playlist,server): allow read-only /api/channel-browser/stream/ on Local Streaming Server, add 1-click Server Enable + In-App Playlist Player so playlists never 404
- #37 [CLOSED] fix(app): fix whole-app sniffed anomalies (photo lightbox viewer, duplicate /pinned calls, 404 thumbnail pre-skip, stream trace status, negative getChat cache)
- #36 [CLOSED] fix(selection,playlist): implement complete Windows Explorer selection semantics and stop wiping selection on outside clicks, silent refreshes, or additive marquee drags
- #35 [CLOSED] fix(feed,scroll): preserve true total chat message count on search/tag/pin jump, add bidirectional newer pagination, and eliminate random scroll jumps
- #34 [CLOSED] feat(queue,ui): display overall aggregate average network speed and total ETA across all active uploads in Upload Queue header
- #33 [CLOSED] fix(tdlib,upload): restore exact TDLib v1.8.71 wrapped inputVideo/inputDocument/inputAudio schema, stop permanent 400 retry loops & enforce strict schema guard in mock_tdjson
- #32 [CLOSED] fix(queue): prune empty ghost upload groups on item removal and make Clear Done reliably clean finished/empty groups
- #30 [CLOSED] fix(logging,tdlib): clean up SVGAnimatedString trace bug, AudioVolume event spam, TDLib proxy accumulation & loadChats 404 sentinel noise
- #29 [CLOSED] fix(playlist): use sanitized message captions with t.me links stripped as media player display names in playlists
- #28 [CLOSED] fix(playback,gui): fix ERR_NAME_NOT_RESOLVED on tsb.app.internal by adding in-app WebView2 HTML5 media player with Range seeking
- #27 [CLOSED] feat(sync,ui): implement Telegram Desktop-grade real-time live UI updates over Native WebView2 IPC
- #26 [CLOSED] fix(ui,edit): clear residual message caption from compose box when exiting Edit Mode or closing edit pop-up
- #25 [CLOSED] feat(ui,ux): commit/confirm and close Edit/Replace Media pop-up and all TSB modals on Enter key
- #24 [CLOSED] feat(upload,edit): default video uploads & Replace Media to playable inputMessageVideo with streaming metadata & caption preservation
- #22 [CLOSED] feat(ui,search): display mini thumbnail beside message caption in search results when message has thumbnail
- #21 [CLOSED] fix(upload,edit): route Replace Media through Upload Queue with preliminaryUploadFile, Upload adapter & duplicate guard
- #18 [CLOSED] test(lbbdsa): enforce real GUI=1 native Win32 WebView2 launch, 0-port & PrintWindow screenshot gate in CI
- #16 [CLOSED] Fix v4.48.0 native WebView2 unstyled blank UI (NavigateToString blocked /static/styles.css & /static/app.js) + startup WSAStartup ordering
- #14 [CLOSED] Surface Telegram server-side upload error warnings, isolate >4 GiB oversized files so remaining batch items succeed, and fix Retry button
- #13 [CLOSED] Security Overhaul: Remove always-on local HTTP server, hardcode auth inside native app IPC, and add optional on-demand hardened streaming-only local server
