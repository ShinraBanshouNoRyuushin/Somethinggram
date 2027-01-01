# Somethinggram CI Run Error Ledger

## Run #62 (49526294461, commit 172b06ba6598, 2026-12-15)
- **Error:** `lang_instance.cpp(711): error C3861 / C2065: 'filteredValue': identifier not found`.
- **Root Cause:** `patches/apply_patches.py` used `.replace('ParseKeyValue(key, value, [&](', ..., 1)` which matched `Instance::ParseStrings` (L711) instead of `Instance::applyValue` (L735).
- **Remediation:** Scoped replacement to the unique 3-line `Instance::applyValue` anchor and verified `count == 1` against upstream `lang_instance.cpp`. Also preserved 7,996 cached `.obj` files (`2640.46 MB`) in `master-cache-vault` + `1.45 GB` Actions Cache.

### Run #65 (`49584731116`, Commit `f86460e`, 2026-12-15)
- **Failed Step:** `Compile hardened Release Telegram.exe` (`[GATE 1/2]`)
- **Failed TUs:** `tsb_runtime.cpp.obj`, `tsb_bootstrap.cpp.obj` (0 errors across all 10 patched Qt/Telegram UI/MTProto/Upload/Menu/About/Settings TUs)
- **Root Cause:** `#undef far` / `#undef near` placed after `<windows.h>` in `console_hub.hpp` and right after `<winsock2.h>` in `network_interfaces.hpp` stripped the Win16-legacy empty `far` macro still required by downstream Windows SDK headers (`<winsock2.h>`, `<inaddr.h>`, `<ws2def.h>`, `<windot11.h>`), causing `error C2371: 'far': redefinition`.
- **Fix:** Removed `#undef far` and `#undef near` from all `telestream/` headers (retaining `WIN32_LEAN_AND_MEAN`, `NOMINMAX`, and `#undef small/min/max` strictly AFTER all Windows SDK includes in each header).

### Run #66 (`49591726573`, Commit `8838725`, 2026-12-15)
- **Failed Step:** `Compile hardened Release Telegram.exe` (`[GATE 1/2]`)
- **Failed TUs:** `storage/file_upload.cpp.obj`, `window/window_main_menu.cpp.obj` (`lib_telestream`, `tsb_ui_widgets.cpp`, `settings_telestream.cpp`, `dialogs_widget.cpp`, `history_view_context_menu.cpp`, `logs.cpp`, `mtp_instance.cpp` all compiled with 0 errors)
- **Root Cause:** (1) `Storage::Uploader` uses `base::has_weak_ptr` (not `QObject`), so `QPointer<Uploader>` + `QMetaObject::invokeMethod` failed overload resolution (`C2665`); (2) `window_main_menu.cpp` & `about_box.cpp` referenced `TSB_VERSION_STR` instead of `TeleStream::kVersionString` defined in `telestream/tsb_version.hpp` (`C2065`).
- **Fix:** Switched `file_upload.cpp` cancel callback to idiomatic `base::make_weak(this)` + `crl::on_main(tsbWeak, ...)` and replaced `TSB_VERSION_STR` with `TeleStream::kVersionString` in `patches/apply_patches.py`.

## Run #67 (`49597285246`) — 2026-12-15 (Commit `d6a8807`, 32m 15s, 99.52% sccache hit rate)
- **Stage:** `[GATE 2/2]` — `Compile hardened Release Telegram.exe` (1,048/1,366 objs compiled; 9,223 cached objects preserved in `master-cache-vault`)
- **Errors (1 TU — `telestream/native_ui/tsb_ui_widgets.cpp`):**
  1. `tsb_ui_widgets.cpp(764, 781)`: `error C2039: 'setDeleteOnHide': is not a member of 'Ui::PopupMenu'`. Upstream `desktop-app/lib_ui/ui/widgets/popup_menu.h:101` defines `void deleteOnHide(bool del);` (not `setDeleteOnHide`).
  2. `tsb_ui_widgets.cpp(1002, 1010)`: `error C2672: 'Ui::GenericBox::addRow': no matching overloaded function found` (`std::enable_if_t<false,void>`). `Ui::GenericBox::addRow` requires a `Ui::RpWidget` subclass, rejecting `object_ptr<QWidget>::fromRaw(QLineEdit*)`.
- **Remediation:**
  1. Replaced both `menu->setDeleteOnHide(true);` calls with verified upstream `menu->deleteOnHide(true);`.
  2. Replaced `QLineEdit` + `object_ptr<QWidget>::fromRaw(...)` with 100% natively Telegram-themed `Ui::InputField` (`#include "ui/widgets/fields/input_field.h"`, `st::defaultInputField`, `getLastText()`).
- **Prevention Rule:** Cross-check every `Ui::*` method name and `GenericBox::addRow` `RpWidget` inheritance constraint directly against `desktop-app/lib_ui` headers before committing.

### Run #70 (`49713588078`, commit `aa67abf52788`, `2026-12-16`)
- **Step**: Step 14 (`Compile hardened Release Telegram.exe`)
- **Error**: `tsb_runtime.cpp(824, 836, 837, 1506): error C2065: 'config_': undeclared identifier` (actual member is `cfg_`). All other modified files compiled cleanly with zero errors.
- **Fix**: Replaced `config_.` with `cfg_.` in `telestream/tsb_runtime.cpp`.

### Run `#73` (`49726480327`) — Commit `076d47e2d327` (`2026-12-16`)
- **Failed Step:** `Compile hardened Release Somethinggram.exe` (`[GATE 1/2]`)
- **Root Cause:** `telestream/tsb_runtime.hpp(243): error C2086: 'std::atomic<bool> TeleStream::TeleStreamRuntime::lbbdsa_ui_harness_': redefinition` — a duplicate member declaration remained after a two-pass scripted edit. Zero other compile errors across all 1,024 compiled objects.
- **Fix:** Deduplicated `std::atomic<bool> lbbdsa_ui_harness_{false};` in `telestream/tsb_runtime.hpp`.
- **Prevention Rule:** Always assert `content.count(member_name) == 1` on newly added class fields before pushing CI.

### Run `#74` (`49729211340`) — Commit `531af56e3e48` (`2026-12-16`)
- **Failed Step:** `Compile hardened Release Somethinggram.exe` (`[GATE 1/2]`)
- **Root Cause:** `settings_telestream.cpp(44): fatal error C1083: Cannot open include file: 'nlohmann/json.hpp': No such file or directory` — `nlohmann::json` is already transitively provided via `telestream/tsb_runtime.hpp` (`third_party/json.hpp`). All other 1,142 targets compiled with 0 errors.
- **Fix:** Removed the redundant `#include <nlohmann/json.hpp>` line from `telestream/native_ui/settings_telestream.cpp`.
- **Prevention Rule:** Never add `#include <nlohmann/json.hpp>` in `Telegram` target TUs; rely on the transitive `third_party/json.hpp` include from `telestream/tsb_runtime.hpp`.

### Run #1 (E2E Audit) — `49739590399` (`lbbdsa_testdc_e2e_audit.yml`, 2026-12-16)
- **Commit:** `6aa0d423cd7d`
- **Root Cause:** `.github/workflows/lbbdsa_testdc_e2e_audit.yml` pinned deprecated Node 20 `actions/checkout@v4`, which emitted a Node 20 deprecation warning AND failed with `fatal: couldn't find remote ref 6aa0d423cd7d...` (exit 128) on Somethinggram's SHA-256 Git object format repository.
- **Fix:** Upgraded to Node 24-native `actions/checkout@v7` (full SHA-256 Git support) + `actions/setup-python@v7`, added 60s IST ETA wrapper on Disk Guard, and added graceful `CloseMainWindow()` before `taskkill` for clean `tdata` flush.
- **Prevention Rule:** Never use `actions/checkout@v4`; always verify and use `actions/checkout@v7` (Node 24 native + SHA-256 compatible) across all workflows.

### Run `49749401367` (`2026-12-16 13:52 IST`, Commit `6cc0672`, `bug_fix_only: true`)
- **Failed Gate / Step:** `[GATE 1/2]` (`Compile hardened Release Somethinggram.exe`)
- **Exact Error:** `sg_pseudo_session.cpp(808): error C2027: use of undefined type 'Main::SessionSettings'` / `error C2338: can't delete an incomplete type` (default argument `std::unique_ptr<Main::SessionSettings> settings = nullptr` in `Main::Account::createSession`), plus `warning C4189` on unused `rt` at line 654.
- **Fix:** Added `#include "main/main_session_settings.h"` and removed unused outer `rt` in `telestream/native_ui/sg_pseudo_session.cpp`.
- **Prevention:** Whenever calling an upstream method with a `std::unique_ptr<T> = nullptr` default argument, verify `T`'s full header is included in the caller `.cpp`.

### Run #78 (`49757049109`, `2026-12-16 15:04 IST`, Commit `24950b2b1728`, `bug_fix_only: false`)
- **Failed Gate / Step:** Step #18 (`Security Mitigation Audit & Clean-Room LBBDSA Launch Gate`, Phase 2B `--sg-lbbdsa-pseudo-session`). Full Win64 compile/link, `sccache` promotion, PE hardening (`High Entropy VA`/`Dynamic base`/`NX`/`CFG`/`CET`), core telemetry (`/api/health`, `/api/status`, `/api/feature-parity`, Zero-Trust `401`/`403`), and Option 1 post-login harness all PASSED.
- **Exact Error:** `Somethinggram.exe (--sg-lbbdsa-pseudo-session) exited prematurely with code -1073741819` (`0xC0000005` `STATUS_ACCESS_VIOLATION` at `scripts/lbbdsa_gate.ps1:222`).
- **Root Cause & Findings:** (1) `StartLbbdsaPseudoSession` called `account.createSession(selfUser)` with default null `SessionSettings` and called `data.chatsFilters().set(...)` without calling upstream `intro_step.cpp`'s `chatsFilters().setPreloaded({}, false)` to initialize `FilterId(0)` ("All Chats") first; (2) `seedMsg` used `NewMessageType::Existing` instead of `NewMessageType::Last` (skipping `History::addNewItem`); (3) `sg_pseudo_session.cpp` lacked flushed step breadcrumbs / Windows SEH crash address logging and Step #19 artifact upload lacked `if: always()`.
- **Fix:** Aligned `StartLbbdsaPseudoSession` 1:1 with upstream `intro_step.cpp` (`Main::SessionSettings` with `setDialogsFiltersEnabled(true)` + `chatsFilters().setPreloaded({}, false)` before `set()`), switched `seedMsg` to `NewMessageType::Last`, added flushed `lbbdsa_pseudo_trace.log` breadcrumbs + `SetUnhandledExceptionFilter` crash RVA logger (`WIN32_LEAN_AND_MEAN`/`NOMINMAX`/`#undef small/min/max`), added trace/log tail dump on failure in `lbbdsa_gate.ps1`, and set `if: always()` on Step #19 evidence upload.
- **Prevention:** Always mirror upstream `intro_step.cpp`'s `SessionSettings` + `setPreloaded` initialization sequence when constructing synthetic sessions, and always keep `if: always()` + flushed breadcrumb/SEH traces on LBBDSA gates so any crash immediately reports exact step + RVA.

### Run #80 (`49769650167`) — `2026-12-16` — Step #16 `promote` `7z` Disk Full on `C:` + Step #19 Skipped-LBBDSA Upload Warning
- **Commit:** `3bab43a4d8f8` (`Master`)
- **Failure:** Steps `#1`–`#15` (including full Win64 compile/link and Actions Cache `sccache` save) all succeeded, but Step `#16` (`Promote Verified sccache & Prune Temporary Run Caches`) failed with `7z failed (rc=2): System ERROR: There is not enough space on the disk.` because `tempfile.mkdtemp()` defaulted to `TEMP` on `C:` (`C:\Users\runneradmin\AppData\Local\Temp`) instead of `RUNNER_TEMP` (`D:\a\_temp`). Step `#19` (`Upload LBBDSA Evidence Artifact`) also emitted a warning annotation because `if: always()` ran even when Step `#18` was skipped.
- **Root Cause & Fix:** Added `pick_best_temp_root()` in `scripts/sccache_checkpoint_daemon.py` to select the writable temp directory (`RUNNER_TEMP` on `D:` vs. `TEMP`/`TMP`) with maximum free disk space for `upload_snapshot`, `do_restore`, and `resolve_best_prefix`, and gated Step `#19` in `.github/workflows/ci_build_and_lbbdsa.yml` with `id: lbbdsa` + `steps.lbbdsa.outcome != 'skipped'`.
- **Prevention Rule:** Never stage multi-GB `.7z` cache archives in default `C:` `TEMP` on Windows runners—always select the temp root with maximum free disk space (`RUNNER_TEMP` on `D:`), and gate `if: always()` artifact uploads on `steps.<producer>.outcome != 'skipped'`.

### Run #81 (`49778154502`) — `2026-12-16` — Phase 2B `Assertion Failed! "folderKnown()" history.cpp:2381`
- **Commit:** `51f791262043` (`Master`)
- **Failure:** Steps `#1`–`#17` (including full Win64 compile/link, `D:\a\_temp` `219.84 GB free` `sccache` promotion, and `1920x1080` max resolution) + PE hardening + Core API + Zero-Trust `401`/`403` + Option 1 harness all passed (`0` warning annotations). Step `#18` Phase 2B (`--sg-lbbdsa-pseudo-session`) exited with `0xC0000005` (`rva=0x761985`, `last_step=populate:after_messages_seeded`), pinpointed in `somethinggram_log_*.log` as `Assertion Failed! "folderKnown()" history.cpp:2381`.
- **Root Cause & Fix:** Upstream `History::setUnreadCount()` (`history.cpp:2381`) asserts `Expects(folderKnown())` and `History::shouldBeInChatList()` (`history.cpp:3485`) returns `false` when `!folderKnown()`. Added `h->clearFolder()` before `h->updateChatListExistence()` and `setUnreadCount()` in `telestream/native_ui/sg_pseudo_session.cpp` so `_folder = nullptr` (`folderKnown() == true`) is established for all 6 seeded peers.
- **Prevention Rule:** Always call `h->clearFolder()` (or `h->setFolder(...)`) on synthetic `History*` peers before calling `updateChatListExistence()` or `setUnreadCount()`.

### Run #82 (`49785995710`, commit `65d92fb8bdb1`, 2026-12-16 12:03 UTC)
- **Failed Step:** Step #18 (`Security Mitigation Audit & Clean-Room LBBDSA Launch Gate`, Phase 2B `--sg-lbbdsa-pseudo-session --sg-lbbdsa-full-audit`). Steps #1–#17 and Step #19 (`lbbdsa-phase0-evidence`, 0 warnings) passed.
- **Root Cause:** `PopulatePseudoSessionData` succeeded 100% (all 6 peers, 16 messages, 2 folders, Special Messages Dock, Upload Queue, Crash-Resume Ledger, and `showPeerHistory`), and Steps 1–2 captured `pseudo_01_main_window_split_pane.png` and `pseudo_02_search_filter_strip_cycled.png`. However, background `MTP::Instance` RPCs sent to real Telegram DCs returned `401 AUTH_KEY_UNREGISTERED`, invoking `Main::Account::_mtp->setGlobalFailHandler(...)` (`main_account.cpp:468–472` -> `Account::logOut()` -> `destroySession(DestroyReason::LoggedOut)`), which slid the Intro screen over `MainWidget` and destroyed `Window::SessionController` before Step 3 dereferenced `controller` (`0xC0000005`, `rva=0x41A80FD`, `last_step=audit:step2_done`).
- **Permanent Fix:** Call `account.mtp().clearGlobalHandlers()` in `StartLbbdsaPseudoSession()` (`telestream/native_ui/sg_pseudo_session.cpp`, verified against upstream `tdesktop v7.5.3` `mtproto/mtp_instance.h:114` & `mtp_instance.cpp:1746`) before `account.createSession(...)` to prevent real-DC `401 AUTH_KEY_UNREGISTERED` logout/reset in offline pseudo-session mode, and re-resolve `window->sessionController()` with null-guards inside every audit `QTimer::singleShot` callback.

### Run #83 (`49794056464`, commit `85d14a0ce3a3`, 2026-12-16 12:29 UTC)
- **Failed Step:** Step #14 (`Compile hardened Release Somethinggram.exe`, object `[1145/1146] sg_pseudo_session.cpp.obj`).
- **Root Cause:** `sg_pseudo_session.cpp(604)` passed a `std::string` directly to `PseudoTrace(const char *)` (`error C2664`), while `account.mtp().clearGlobalHandlers()` and all `window->sessionController()` guards compiled cleanly.
- **Permanent Fix:** Pass `clMsg.c_str()` to `PseudoTrace(const char *)`.

### Run #84 (`49797266118`, commit `4fb6398527ab`, 2026-12-16 13:07 UTC)
- **Failed Step:** Step #18 (`scripts/lbbdsa_gate.ps1:278`). Steps #01–#17, PE hardening, Option 1 harness, Phase 2B 8/8 Pseudo-Session GUI stages (`peers=6, msgs=15, folders=2, special=4`), HTTP 206 Range-Streaming SHA-256 verification (`262144 B`), and Step #19 evidence upload all passed (0 warnings).
- **Root Causes (1 Programmatic + 2 Direct-Vision LBBDSA Findings):**
  1. *Programmatic (`lbbdsa_gate.ps1:276`):* PowerShell `Invoke-WebRequest` returned `Content` as `byte[]` for `audio/x-mpegurl` (`.m3u8`), causing `$plResp.Content -notmatch "#EXTM3U"` to fail even though HTTP `200` succeeded.
  2. *Visual (`pseudo_01..08_*.png` left chat list):* `Dialogs::LoadingSkeleton` (`dialogs_loading_skeleton.cpp:260`) stayed visible over the 6 live chats because `ApiWrap::_initialDialogs` remained `InitialDialogs::Waiting`.
  3. *Visual (`pseudo_01`, `pseudo_08` center history pane):* Calling `History::addNewMessage(..., NewMessageType::Last)` without `addOlderSlice` left `_loadedAtBottom` unset for multi-message seeding so `HistoryBlock` bubbles were not rendered.
- **Permanent Fix:** Decode `byte[]` via `[System.Text.Encoding]::UTF8.GetString(...)` in `scripts/lbbdsa_gate.ps1`; populate each peer via `History::addOlderSlice(newestToOldest)` + `addOlderSlice({})` + `addNewerSlice({})` and set `session->api().initialDialogs()` to `ApiWrap::InitialDialogs::FirstPage` in `telestream/native_ui/sg_pseudo_session.cpp`.
| 49947896977 | `a95f098` | Step #7 Validate overlay (`lbbdsa_gate.ps1:249`) | PowerShell AST syntax error: leading `-or` on continuation line in `if (...)` | Replaced multi-line leading `-or` with single-line `$behChecksOk` boolean expression |
| 49954046871 | `22fd68c` | Step #14 Compile (`GATE 1/2 -k 0`) | (1) `settings_telestream.cpp(901-902)`: `set_runtime`/`save` not members of `tsb::AppConfig`; (2) `sg_pseudo_session.cpp(885-887)`: `ctx` missing from inner lambda capture list | Replaced with `save_runtime(next, savedRt, saveErr)` and added `ctx` to inner `QTimer::singleShot` capture list; split fast bug-fix loop into dedicated `ci_fast_bugfix_gate.yml` |
| 49959746002 | `7c191ce` | Step #8 Stage 1/2 (`ci_fast_bugfix_gate.yml`) | `sg_pseudo_session.cpp(838,885,887)`: Step 6 inner lambda captured `ctx` not in outer lambda (`C3493`/`C2326`) while Step 8 inner lambda lacked `ctx` capture (`C3493`/`C2327`); all other project TUs compiled cleanly (1.92 GB warm `sccache` saved) | Removed unused `ctx` from Step 6 inner lambda (L838) and added `ctx` to Step 8 inner lambda (L868) |
| 50008685385 | `f72bcf7` | Step #10 Stage 1 (`ci_fast_bugfix_gate.yml`) | `sg_media_player_window.cpp(4)`: `fatal error C1083: Cannot open include file: 'styles/style_core.h'` (19/20 Stage-1 targets incl. `sg_mpv_player.cpp.obj` compiled cleanly; `98.37%` `sccache` hit rate; Step 12 skipped upload cleanly under `<50 misses`) | Replaced invalid `#include "styles/style_core.h"` with verified `#include "styles/palette.h"` + `#include "styles/style_layers.h"` and explicit `<QtGui/QAction>`/`<QtGui/QFont>` |
| 50087972251 | `9c8d198` | Step #2 Checkout & Step #6 Upload (`lbbdsa_pseudo_interactive_vm.yml`) | `actions/checkout@v4` failed with exit code 128 on SHA-256 Git repo (`couldn't find remote ref 9c8d198...`) + Node 20 deprecation warning; `actions/upload-artifact@v4` failed with empty `${{ env.SG_OUTDIR }}` when Step #5 was skipped | Upgraded workflow to `actions/checkout@v7`, `actions/setup-python@v7`, `actions/upload-artifact@v7` with static `path: lbbdsa_vm_evidence/`, `permissions:` (`actions: read`, `checks: read`), and `ci_win_disk_guard.ps1` |

### Hub Run `52999425513` (2026-12-31, Commit `4197947`, `v5.7.11-tdesktop-7.5.3`)
- **Failed Step:** `[Somethinggram Win64] Fast Build with Periodic 1:1 Mirrored sccache Checkpointing` (1019/1024 sccache hits, 0 other compile errors across all 8 modified files)
- **Root Cause:** `telestream/adapter_proxy.hpp(540): error C2065: 'INVALID_SOCK': undeclared identifier` (class member constant is `kInvalidSock`).
- **Fix:** Replaced `INVALID_SOCK` with `kInvalidSock` in `telestream/adapter_proxy.hpp:540`.
- **Prevention:** Cross-check class-scoped socket constants (`kInvalidSock`) before committing Win32/POSIX socket code.

### Hub Run `53002064964` (`v5.7.11-tdesktop-7.5.3` @ `ebdb140`, 2026-12-31 22:37:42 IST)
- **Status:** `failure` at `[1115/1376]` (`sg_media_player_window.cpp.obj`; `sccache_misses=26`, `0` errors across all other 1,117 objects).
- **Exact Errors:**
  1. `sg_media_player_window.cpp(214): error C2039: 'handleVideoPointerMove': is not a member of 'Settings::SgMediaPlayerWindow'`
  2. `sg_media_player_window.cpp(249): error C2660: 'Settings::SgMediaPlayerWindow::handleVideoWheel': function does not take 1 arguments`
- **Fix Applied:** Wired `SgAngleVideoViewport::mouseMoveEvent` to `_owner->handleVideoMouseMove(_owner->mapFromGlobal(e->globalPosition().toPoint()))` and `SgAngleVideoViewport::wheelEvent` to `_owner->handleVideoWheel(e->angleDelta().y(), shiftHeld, ctrlHeld)`.
| 53094455703 | `fb6e358` | Step #14 Fast Build (`tsb_runtime.cpp.obj`) | `tsb_runtime.cpp(1915,1925,1943): error C2110: '+': cannot add two pointers` / `C2660` (`uint64_t sid` added directly to `const char*` literal in `HTTP_RANGE` `hub_.log_module` calls; `1019/1024` sccache hits, all other TUs passed) | Wrapped `sid` in `std::to_string(sid)` across all 3 `HTTP_RANGE` `log_module` calls in `telestream/tsb_runtime.cpp` |
| 53096427357 | `ea5528b` | Step #14 Fast Build (`sg_mpv_player.cpp.obj`) | `sg_mpv_player.cpp(2556): error C3861: 'setPropertyBool': identifier not found` (`SgMpvPlayer` exposes `setPropertyStr`, not `setPropertyBool`; `sg_media_player_window.cpp`, `tsb_ui_widgets.cpp`, `tsb_runtime.cpp`, `sg_pseudo_session.cpp` all compiled cleanly) | Replaced `setPropertyBool("pause", true)` with `setPropertyStr("pause", u"yes"_q)` in `telestream/native_ui/sg_mpv_player.cpp:2556` |
