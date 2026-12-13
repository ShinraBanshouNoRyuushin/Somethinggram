# Security & Privacy Policy — Telegram-Client-Telestream

## Defense-in-Depth Security Model
1. **Telegram Native MTProto 2.0 & Encrypted Local Storage:** Preserves 100% of official `telegramdesktop/tdesktop`'s cryptographic stack (2048-bit DH, AES-256-IGE, SHA-256, Perfect Forward Secrecy, Secret Chats, encrypted `tdata`, and Passcode Lock).
2. **Supply-Chain Pinning:** Every CI build verifies the exact pinned commit SHA (`2ace1e894515be4cf8c9e9c69347346404effe42` for `v7.5.3`) before applying a single patch.
3. **MSVC Anti-Exploit Binary Hardening:** Every Release binary is compiled with `/GS`, `/guard:cf`, `/DYNAMICBASE`, `/HIGHENTROPYVA`, `/NXCOMPAT`, and `/CETCOMPAT`—and verified automatically via `dumpbin /headers` in CI.
4. **Zero-Trust Loopback Streaming (`telestream/tsb_security.hpp`):**
   - Strictly binds to `127.0.0.1` (unreachable from LAN/WAN).
   - Enforces a rotated 256-bit CSPRNG per-session capability token on all stream/playlist URLs.
   - Strict read-only HTTP Range & M3U8 routes only (zero auth, session, config, or mutation endpoints).
   - DNS-rebinding `Host` header validation (`127.0.0.1` / `localhost` / `[::1]` only).
5. **Zero Telemetry & Zero Auto-Update Hijack Surface:** Built with `DESKTOP_APP_DISABLE_CRASH_REPORTS=ON` and `DESKTOP_APP_DISABLE_AUTOUPDATE=ON`.
6. **Clean-Room CI Teardown:** Automated Windows VM LBBDSA runs never use real personal sessions and assert `0` lingering processes on teardown.
