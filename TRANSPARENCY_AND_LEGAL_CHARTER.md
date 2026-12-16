# Somethinggram — Open-Source Transparency, Attribution & Legal Charter

**Motto:** *Fair, legal, and rightful usage within all applicable laws, Terms & Conditions, and open-source licenses.*

Somethinggram is built on **complete transparency and user trust**. Every user has the right to know exactly what software they are running, what modifications are applied on top of upstream `tdesktop`, why each patch exists, and what legal and technical boundaries the project enforces.

---

## 1. 100% Open-Source Upstream Patching

Somethinggram does **not** ship opaque, closed-source binary patches. Every modification applied to upstream `tdesktop` (`v7.5.3`, commit `2ace1e894515be4cf8c9e9c69347346404effe42`) is publicly auditable in this repository:

- **Patch Applier Script:** [`patches/apply_patches.py`](patches/apply_patches.py) — the exact Python script executed during CI to apply source-level patches cleanly onto upstream `tdesktop`.
- **Machine-Readable Upstream Patch Manifest:** [`patches/UPSTREAM_PATCH_MANIFEST.json`](patches/UPSTREAM_PATCH_MANIFEST.json) — enumerates every patched upstream file (`PATCH-01` through `PATCH-08`), its purpose, and its security invariant.
- **Native Engine Source Code:** [`telestream/`](telestream/) — 100% open-source C++23 implementation of the Somethinggram Engine, native Qt widgets, unified logger, and loopback streaming server.

---

## 2. Application & API Identity

- **Desktop Application:** `Somethinggram` (`Somethinggram.exe`)
- **API Application:** `Somethinggram Core Control`
- **API Identifier:** `SCCAPI` (`SCCAPI_ID` / `SCCAPI_HASH`)
- **Upstream Base:** `tdesktop` (`v7.5.3`) — retained strictly for upstream source and build-cache compatibility (scheduled for full internal cache rebranding to `gdesktop` on the next from-scratch cache rebuild).

---

## 3. Purpose, Boundaries & Terms Compliance

Somethinggram is a **native desktop productivity and media-workflow client** designed for legitimate personal and organizational use:
1. **Zero Unauthorized Access:** Somethinggram operates strictly on the authenticated user's own session using official MTProto endpoints and respects all Telegram server rate limits (`FLOOD_WAIT`) and Terms of Service.
2. **Loopback-Only Streaming Security:** The local media streaming server binds **exclusively** to `127.0.0.1`, enforces per-session CSPRNG tokens (`HTTP 401` without token), and blocks DNS-rebinding (`HTTP 403` on non-loopback `Host` headers).
3. **Hardened Win64 Binaries:** Every release binary is compiled with MSVC Control Flow Guard (`/guard:cf`), Hardware-Enforced Shadow Stack (`/CETCOMPAT`), High-Entropy ASLR (`/HIGHENTROPYVA`, `/DYNAMICBASE`), and Data Execution Prevention (`/NXCOMPAT`), verified automatically in CI via `dumpbin /headers /loadconfig`.
4. **Rightful & Legal Usage Only:** Users are solely responsible for complying with local laws, copyright regulations, and Telegram's Terms of Service. Somethinggram prohibits and does not include scraping, spam automation, credential harvesting, or bypasses of platform access controls.

---

## 4. Open-Source Addendums, Upstream Credits & Collaborations

Somethinggram stands on the shoulders of the open-source community and strictly honors every upstream license:

| Component | License | Upstream Project | Role in Somethinggram |
| :--- | :--- | :--- | :--- |
| **Telegram Desktop (`tdesktop`)** | GPL-3.0 (with OpenSSL exception) | [telegramdesktop/tdesktop](https://github.com/telegramdesktop/tdesktop) | Core cross-platform MTProto desktop client foundation |
| **Qt 6** | LGPL-3.0 / GPL-3.0 | [qt.io](https://www.qt.io/) | Native GUI framework & ANGLE rendering |
| **FFmpeg** | LGPL-2.1+ / GPL-2.0+ | [ffmpeg.org](https://ffmpeg.org/) | Audio/video demuxing & playback codecs |
| **OpenSSL** | Apache-2.0 | [openssl.org](https://www.openssl.org/) | TLS & cryptographic primitives |
| **ANGLE** | BSD-3-Clause | [chromium/angle](https://chromium.googlesource.com/angle/angle) | Hardware-accelerated OpenGL ES to Direct3D 11 translation |
| **nlohmann/json** | MIT | [nlohmann/json](https://github.com/nlohmann/json) | Structured JSON configuration & JSONL telemetry |
| **Mozilla sccache** | Apache-2.0 | [mozilla/sccache](https://github.com/mozilla/sccache) | Reproducible CI compilation caching |
| **7-Zip** | GNU LGPL | [7-zip.org](https://www.7-zip.org/) | Multi-volume CI cache archival |
