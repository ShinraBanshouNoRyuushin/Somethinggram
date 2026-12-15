# Contributing to Somethinggram

Thank you for your interest in contributing to **Somethinggram**!

## Development & Verification Principles

1. **Test Before Committing (LBBDSA)**: Every change to upload orchestration, queue telemetry, or TDLib integration must pass both the C++23 unit test suite (`make test`) and the Mock-DC Fair-Share 32 MiB verification harness (`tests/mock_tdlib_dc/`).
2. **Keep Git Source-Only**: Do not commit compiled binaries (`tsb-cpp-.exe`, `tdjson.dll`, OpenSSL/zlib DLLs), `.env` files, `tdlib_db/`, or runtime logs. GitHub Actions automatically builds and caches all Win64 binaries.
3. **TDLib Patch Integrity**: Any modification to `tdlib_patch/tdlib_fairshare_32mb_upload.patch` automatically changes its SHA-256 hash and triggers a one-time rebuild of the permanent `tdlib-cache` pre-release on Windows CI.

## Quick Local Check

```bash
make test
make linux
python3 tests/test_github_sync_lbbdsa.py
```

## Pull Request Checklist

- [ ] `make test` passes (`11/11` unit tests).
- [ ] No secrets, `.env` files, or compiled binaries are staged in `git status`.
- [ ] `CHANGELOG.md` is updated for user-facing changes.
