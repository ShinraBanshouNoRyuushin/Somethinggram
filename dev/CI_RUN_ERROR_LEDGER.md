# Somethinggram CI Run Error Ledger

## Run #62 (49526294461, commit 172b06ba6598, 2026-12-15)
- **Error:** `lang_instance.cpp(711): error C3861 / C2065: 'filteredValue': identifier not found`.
- **Root Cause:** `patches/apply_patches.py` used `.replace('ParseKeyValue(key, value, [&](', ..., 1)` which matched `Instance::ParseStrings` (L711) instead of `Instance::applyValue` (L735).
- **Remediation:** Scoped replacement to the unique 3-line `Instance::applyValue` anchor and verified `count == 1` against upstream `lang_instance.cpp`. Also preserved 7,996 cached `.obj` files (`2640.46 MB`) in `master-cache-vault` + `1.45 GB` Actions Cache.
