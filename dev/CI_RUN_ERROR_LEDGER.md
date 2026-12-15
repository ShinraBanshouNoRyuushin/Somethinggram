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
