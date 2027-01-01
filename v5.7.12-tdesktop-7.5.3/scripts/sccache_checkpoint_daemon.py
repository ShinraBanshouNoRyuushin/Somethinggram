#!/usr/bin/env python3
"""
sccache_checkpoint_daemon.py — Minute-based live rolling backup & restore for sccache.

Backs up C:\\sccache_dir every N minutes (default: 1 minute) to a dedicated rolling
GitHub Pre-Release (`sccache-checkpoint`) using zero-CPU 7-Zip Store mode (-mx=0,
since sccache entries are already zstd-compressed) and atomic `gh release upload --clobber`.

Modes:
  restore  Restore the latest checkpoint from `sccache-checkpoint` if it holds more
           cached objects than the local sccache directory.
  flush    Take one synchronous snapshot right now and upload it (if >= min_new_files).
  run      Launch a build command while running the minute-based backup daemon in parallel,
           with optional soft-timeout and guaranteed final checkpoint flush on exit.
"""

from __future__ import annotations

import argparse
import datetime
import glob
import json
import os
import re
import shutil
import subprocess
import sys
for _s in (sys.stdout, sys.stderr):
    if hasattr(_s, "reconfigure"):
        try:
            _s.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass
import tempfile
import threading
import time
from typing import Optional, Tuple

IST = datetime.timezone(datetime.timedelta(hours=5, minutes=30))
NINJA_RE = re.compile(r"^\s*\[(\d+)/(\d+)\]\s+")


def fmt_dur(seconds: float) -> str:
    sec = max(0, int(round(seconds)))
    h, rem = divmod(sec, 3600)
    m, s = divmod(rem, 60)
    if h > 0:
        return f"{h:02d}h {m:02d}m {s:02d}s"
    return f"{m:02d}m {s:02d}s"


def fmt_ist(dt: Optional[datetime.datetime] = None) -> str:
    d = dt or datetime.datetime.now(IST)
    return d.astimezone(IST).strftime("%H:%M:%S IST")


def scan_cache_dir(cache_dir: str) -> Tuple[int, int]:
    """Return (file_count, total_bytes) of completed files in cache_dir."""
    if not os.path.isdir(cache_dir):
        return 0, 0
    count = 0
    total = 0
    for root, _, files in os.walk(cache_dir):
        for fn in files:
            # Skip any transient temp files written mid-flight by sccache
            if fn.endswith(".tmp") or fn.startswith(".tmp"):
                continue
            p = os.path.join(root, fn)
            try:
                st = os.stat(p)
                count += 1
                total += st.st_size
            except OSError:
                pass
    return count, total


def pick_best_temp_root() -> Optional[str]:
    """Choose the writable temp root with the most free disk space (prefers RUNNER_TEMP on D: over full C: TEMP)."""
    candidates = []
    for env_key in ("RUNNER_TEMP", "TEMP", "TMP"):
        v = os.environ.get(env_key)
        if v and os.path.isdir(v) and v not in candidates:
            candidates.append(v)
    td = tempfile.gettempdir()
    if td and os.path.isdir(td) and td not in candidates:
        candidates.append(td)
    best_dir = None
    best_free = -1
    for c in candidates:
        try:
            free = shutil.disk_usage(c).free
            if free > best_free:
                best_free = free
                best_dir = c
        except OSError:
            pass
    return best_dir


def find_7z() -> str:
    found = shutil.which("7z")
    if found:
        return found
    win_default = r"C:\Program Files\7-Zip\7z.exe"
    if os.path.isfile(win_default):
        return win_default
    raise FileNotFoundError("7z executable not found in PATH or C:\\Program Files\\7-Zip\\7z.exe")


def get_sccache_stats() -> str:
    exe = shutil.which("sccache")
    if not exe:
        return ""
    try:
        r = subprocess.run([exe, "--show-stats"], capture_output=True, text=True, timeout=15)
        return (r.stdout or "").strip()
    except Exception as exc:
        return f"(stats unavailable: {exc})"


def ensure_release(tag: str, repo: Optional[str]) -> bool:
    cmd = ["gh", "release", "view", tag]
    if repo:
        cmd.extend(["--repo", repo])
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode == 0:
        return True
    create_cmd = [
        "gh", "release", "create", tag,
        "--prerelease",
        "--title", "Rolling sccache MSVC Object Checkpoints",
        "--notes", "Automated minute-based rolling sccache object-file checkpoints for zero-loss resumable CI builds.",
    ]
    if repo:
        create_cmd.extend(["--repo", repo])
    c = subprocess.run(create_cmd, capture_output=True, text=True)
    if c.returncode == 0:
        return True
    # Race condition: another parallel job may have just created it
    r2 = subprocess.run(cmd, capture_output=True, text=True)
    return r2.returncode == 0


def upload_snapshot(
    cache_dir: str,
    prefix: str,
    release_tag: str,
    repo: Optional[str],
    tick_label: str,
    last_uploaded_count: int,
    min_delta: int = 1,
    mirror_repo: Optional[str] = None,
) -> Tuple[bool, int]:
    count, total_bytes = scan_cache_dir(cache_dir)
    if count == 0:
        print(f"[CHECKPOINT {tick_label} @ {fmt_ist()}] Cache dir empty (0 files) — skipping upload.", flush=True)
        return False, last_uploaded_count
    if count - last_uploaded_count < min_delta:
        print(
            f"[CHECKPOINT {tick_label} @ {fmt_ist()}] Unchanged ({count} files, {total_bytes/1048576:.2f} MB; "
            f"delta {count - last_uploaded_count} < {min_delta}) — skipping upload.",
            flush=True,
        )
        return False, last_uploaded_count

    t0 = time.monotonic()
    seven_z = find_7z()
    _temp_root = pick_best_temp_root()
    tmp_dir = tempfile.mkdtemp(prefix="sccache_ckpt_", dir=_temp_root)
    if _temp_root:
        try:
            _free_gb = shutil.disk_usage(_temp_root).free / (1024 ** 3)
            print(f"[CHECKPOINT {tick_label} @ {fmt_ist()}] Staging archive in {_temp_root} ({_free_gb:.2f} GB free)", flush=True)
        except OSError:
            pass
    try:
        archive_base = os.path.join(tmp_dir, f"{prefix}-live.7z")
        # -mx=0 (Store mode): sccache objects are already zstd-compressed, so Store is ~0% CPU and ~2-4s!
        # -v1500m: auto-split below GitHub's 2 GiB release asset cap if cache ever exceeds 1.5 GiB.
        # -ssw: compress files open for writing safely on Windows.
        cmd_7z = [
            seven_z, "a", "-t7z", "-mx=0", "-v1500m", "-ssw", "-y",
            archive_base,
            os.path.join(cache_dir, "*"),
        ]
        r7 = subprocess.run(cmd_7z, capture_output=True, text=True)
        # 7z exit code 0 = OK, 1 = Warning (e.g., transient locked temp file skipped — still valid!)
        if r7.returncode not in (0, 1):
            print(
                f"[CHECKPOINT {tick_label} @ {fmt_ist()}] WARN: 7z failed (rc={r7.returncode}): {r7.stderr[-400:]}",
                flush=True,
            )
            return False, last_uploaded_count

        parts = sorted(glob.glob(f"{archive_base}.*"))
        if not parts:
            print(f"[CHECKPOINT {tick_label} @ {fmt_ist()}] WARN: 7z produced no archive parts.", flush=True)
            return False, last_uploaded_count

        manifest_path = os.path.join(tmp_dir, f"{prefix}-manifest.json")
        manifest = {
            "prefix": prefix,
            "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
            "timestamp_ist": fmt_ist(),
            "run_id": os.environ.get("GITHUB_RUN_ID", "local"),
            "file_count": count,
            "total_bytes": total_bytes,
            "parts": [os.path.basename(p) for p in parts],
            "part_sizes": {os.path.basename(p): os.path.getsize(p) for p in parts},
            "sccache_stats": get_sccache_stats(),
        }
        with open(manifest_path, "w", encoding="utf-8") as f:
            json.dump(manifest, f, indent=2)

        if not ensure_release(release_tag, repo):
            print(f"[CHECKPOINT {tick_label} @ {fmt_ist()}] WARN: Could not access/create release '{release_tag}'.", flush=True)
            return False, last_uploaded_count

        up_cmd = ["gh", "release", "upload", release_tag, "--clobber"]
        if repo:
            up_cmd.extend(["--repo", repo])
        up_cmd.extend(parts)
        up_cmd.append(manifest_path)

        ru = subprocess.run(up_cmd, capture_output=True, text=True)
        dt = time.monotonic() - t0
        if ru.returncode != 0:
            print(
                f"[CHECKPOINT {tick_label} @ {fmt_ist()}] WARN: gh release upload failed (rc={ru.returncode}): {ru.stderr[-400:]}",
                flush=True,
            )
            return False, last_uploaded_count

        # LBBDSA v2.14: Verify uploaded archive assets exist on the Pre-Release with non-zero size
        v_cmd = ["gh", "release", "view", release_tag, "--json", "assets"]
        if repo:
            v_cmd.extend(["--repo", repo])
        rv = subprocess.run(v_cmd, capture_output=True, text=True)
        if rv.returncode == 0:
            try:
                assets = {a["name"]: int(a.get("size", 0)) for a in json.loads(rv.stdout).get("assets", [])}
                for part_path in parts:
                    bn = os.path.basename(part_path)
                    if assets.get(bn, 0) != os.path.getsize(part_path):
                        print(f"[CHECKPOINT {tick_label} @ {fmt_ist()}] WARN: Post-upload size mismatch for {bn}!", flush=True)
                        return False, last_uploaded_count
            except Exception:
                pass

        total_arc_mb = sum(os.path.getsize(p) for p in parts) / 1048576.0
        print(
            f"[CHECKPOINT {tick_label} @ {fmt_ist()}] SAVED & VERIFIED {count} cached objects "
            f"({total_bytes/1048576:.2f} MB raw -> {total_arc_mb:.2f} MB in {len(parts)} part(s)) "
            f"to '{release_tag}' in {dt:.1f}s.",
            flush=True,
        )
        try:
            refresh_master_vault_body(release_tag, repo)
        except Exception as _exc:
            print(f"[CHECKPOINT {tick_label} @ {fmt_ist()}] WARN: refresh_master_vault_body failed: {_exc}", flush=True)

        # 1:1 Bidirectional Master Cache Vault Mirroring (Dev Lab <-> Somethinggram)
        if mirror_repo and mirror_repo != repo:
            try:
                if ensure_release(release_tag, mirror_repo):
                    m_cmd = ["gh", "release", "upload", release_tag, "--clobber", "--repo", mirror_repo]
                    m_cmd.extend(parts)
                    m_cmd.append(manifest_path)
                    rm = subprocess.run(m_cmd, capture_output=True, text=True)
                    if rm.returncode == 0:
                        print(
                            f"[CHECKPOINT {tick_label} @ {fmt_ist()}] MIRRORED 1:1 ({count} objects, {len(parts)} part(s)) -> {mirror_repo}/{release_tag}.",
                            flush=True,
                        )
                        try:
                            refresh_master_vault_body(release_tag, mirror_repo)
                        except Exception as _mexc:
                            print(f"[CHECKPOINT {tick_label} @ {fmt_ist()}] WARN: mirror body refresh failed: {_mexc}", flush=True)
                    else:
                        print(
                            f"[CHECKPOINT {tick_label} @ {fmt_ist()}] WARN: mirror upload to {mirror_repo} failed (rc={rm.returncode}): {rm.stderr[-300:]}",
                            flush=True,
                        )
            except Exception as _merr:
                print(f"[CHECKPOINT {tick_label} @ {fmt_ist()}] WARN: mirror exception for {mirror_repo}: {_merr}", flush=True)
        return True, count
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)



def list_release_assets(release_tag: str, repo: Optional[str]) -> list:
    cmd = ["gh", "release", "view", release_tag, "--json", "assets"]
    if repo:
        cmd.extend(["-R", repo])
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        return []
    try:
        return json.loads(r.stdout).get("assets", [])
    except Exception:
        return []


def delete_release_assets(release_tag: str, asset_names: list, repo: Optional[str]) -> int:
    deleted = 0
    for name in asset_names:
        cmd = ["gh", "release", "delete-asset", release_tag, name, "--yes"]
        if repo:
            cmd.extend(["-R", repo])
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode == 0:
            deleted += 1
    return deleted


def refresh_master_vault_body(release_tag: str, repo: Optional[str]) -> None:
    assets = sorted(list_release_assets(release_tag, repo), key=lambda x: x.get("name", ""))
    if not assets:
        return
    def fmt_mb(b: int) -> str:
        return f"{b / (1024 * 1024):.2f} MB" if b >= 1024 * 1024 else f"{b / 1024:.1f} KB"
    cat_libs = [a for a in assets if a["name"].startswith("tdesktop-") and not a["name"].startswith("tmp-run-")]
    cat_sccache = [a for a in assets if a["name"].startswith("sccache-") and not a["name"].startswith("tmp-run-")]
    cat_tdlib = [a for a in assets if a["name"].startswith("tdlib-")]
    cat_tmp = [a for a in assets if a["name"].startswith("tmp-run-")]
    def rows(items: list) -> str:
        if not items:
            return "| *(none active)* | — | — |\n"
        return "".join(f"| `{a['name']}` | `{fmt_mb(int(a.get('size', 0)))}` | [Download]({a.get('url', '')}) |\n" for a in items)
    body = (
        f"# Master Cache Vault (Single Repository Pre-Release)\n\n"
        f"All permanent and temporary CI build caches for **Somethinggram** live exclusively inside this single categorized Pre-Release (`{release_tag}`).\n"
        f"Temporary active-run caches (`tmp-run-*`) are uploaded here during CI execution and **automatically pruned** once the latest build for that specific cache completes successfully.\n\n"
        f"<details open>\n<summary><b>1. Permanent Base Libraries (tdesktop-libs &amp; Qt 6.12.1 Debug Overlay) — {len(cat_libs)} assets ({sum(int(a.get('size',0)) for a in cat_libs)/(1024*1024):.2f} MB)</b></summary>\n\n"
        f"| Asset | Size | Direct Link |\n| :--- | :--- | :--- |\n{rows(cat_libs)}</details>\n\n"
        f"<details open>\n<summary><b>2. Permanent Verified sccache Object Checkpoints (Baseline &amp; Somethinggram-Native) — {len(cat_sccache)} assets ({sum(int(a.get('size',0)) for a in cat_sccache)/(1024*1024):.2f} MB)</b></summary>\n\n"
        f"| Asset | Size | Direct Link |\n| :--- | :--- | :--- |\n{rows(cat_sccache)}</details>\n\n"
        f"<details>\n<summary><b>3. Legacy TDLib Fair-Share 32 MiB Build Cache — {len(cat_tdlib)} assets ({sum(int(a.get('size',0)) for a in cat_tdlib)/(1024*1024):.2f} MB)</b></summary>\n\n"
        f"| Asset | Size | Direct Link |\n| :--- | :--- | :--- |\n{rows(cat_tdlib)}</details>\n\n"
        f"<details open>\n<summary><b>4. Temporary Active-Run Caches (Auto-Pruned on Successful Build) — {len(cat_tmp)} assets ({sum(int(a.get('size',0)) for a in cat_tmp)/(1024*1024):.2f} MB)</b></summary>\n\n"
        f"| Asset | Size | Direct Link |\n| :--- | :--- | :--- |\n{rows(cat_tmp)}</details>\n"
    )
    with tempfile.NamedTemporaryFile("w", suffix=".md", delete=False, encoding="utf-8") as tf:
        tf.write(body)
        notes_path = tf.name
    try:
        cmd = ["gh", "release", "edit", release_tag, "--notes-file", notes_path]
        if repo:
            cmd.extend(["-R", repo])
        subprocess.run(cmd, capture_output=True, text=True)
    finally:
        try:
            os.remove(notes_path)
        except Exception:
            pass


def resolve_best_prefix(prefix: str, release_tag: str, repo: Optional[str]) -> str:
    """Pick whichever of permanent `<prefix>` or `tmp-run-*-<prefix>` holds the most cached objects."""
    assets = list_release_assets(release_tag, repo)
    suffix = f"{prefix}-manifest.json"
    candidates = []
    for a in assets:
        name = a.get("name", "")
        if name == suffix or (name.startswith("tmp-run-") and name.endswith("-" + suffix)):
            candidates.append(name[:-len("-manifest.json")])
    if not candidates:
        return prefix
    if len(candidates) == 1:
        return candidates[0]
    best_pref = prefix
    best_cnt = -1
    with tempfile.TemporaryDirectory(prefix="sccache_pick_", dir=pick_best_temp_root()) as td:
        for cand in candidates:
            cmd = ["gh", "release", "download", release_tag, "--pattern", f"{cand}-manifest.json", "--dir", td, "--clobber"]
            if repo:
                cmd.extend(["-R", repo])
            r = subprocess.run(cmd, capture_output=True, text=True)
            mp = os.path.join(td, f"{cand}-manifest.json")
            if r.returncode == 0 and os.path.isfile(mp):
                try:
                    mdata = json.load(open(mp, encoding="utf-8")); cnt = int(mdata.get("file_count", mdata.get("object_count", 0)))
                    if cnt > best_cnt:
                        best_cnt = cnt
                        best_pref = cand
                except Exception:
                    pass
    print(f"[CHECKPOINT RESTORE @ {fmt_ist()}] Best checkpoint in '{release_tag}': '{best_pref}' ({best_cnt} objects)", flush=True)
    return best_pref


def do_promote(cache_dir: str, prefix: str, release_tag: str, repo: Optional[str], mirror_repo: Optional[str] = None) -> int:
    """Promote verified final cache to permanent `<prefix>` and prune all `tmp-run-*-<prefix>-*` assets (1:1 mirrored)."""
    ok, cnt = upload_snapshot(cache_dir, prefix, release_tag, repo, "PROMOTE-PERMANENT", -1, min_delta=1, mirror_repo=mirror_repo)
    if not ok:
        print(f"[CHECKPOINT PROMOTE @ {fmt_ist()}] WARN: Promote upload did not complete cleanly; preserving temporary run caches.", flush=True)
        return 1
    targets = []
    for r in (repo, mirror_repo):
        if r not in targets and (r is not None or not targets):
            targets.append(r)
    for target_r in targets:
        assets = list_release_assets(release_tag, target_r)
        tmp_to_delete = [
            a["name"] for a in assets
            if a.get("name", "").startswith("tmp-run-") and f"-{prefix}-" in a.get("name", "")
        ]
        pruned = delete_release_assets(release_tag, tmp_to_delete, target_r)
        refresh_master_vault_body(release_tag, target_r)
        print(
            f"[CHECKPOINT PROMOTE @ {fmt_ist()}] Promoted '{prefix}' ({cnt} objects) to permanent slot in '{target_r or 'current-repo'}/{release_tag}' "
            f"and pruned {pruned}/{len(tmp_to_delete)} temporary run cache asset(s).",
            flush=True,
        )
    return 0


def do_restore(cache_dir: str, prefix: str, release_tag: str, repo: Optional[str], fallback_prefix: Optional[str] = None, mirror_repo: Optional[str] = None) -> int:
    os.makedirs(cache_dir, exist_ok=True)
    local_count, local_bytes = scan_cache_dir(cache_dir)
    prefix = resolve_best_prefix(prefix, release_tag, repo)
    tmp_dir = tempfile.mkdtemp(prefix="sccache_restore_", dir=pick_best_temp_root())
    try:
        dl_manifest = ["gh", "release", "download", release_tag, "--pattern", f"{prefix}-manifest.json", "--dir", tmp_dir]
        if repo:
            dl_manifest.extend(["--repo", repo])
        rm = subprocess.run(dl_manifest, capture_output=True, text=True)
        manifest_path = os.path.join(tmp_dir, f"{prefix}-manifest.json")
        if rm.returncode != 0 or not os.path.isfile(manifest_path):
            print(
                f"[CHECKPOINT RESTORE @ {fmt_ist()}] No prior '{prefix}' checkpoint in '{release_tag}' "
                f"(local cache has {local_count} files, {local_bytes/1048576:.2f} MB).",
                flush=True,
            )
            if mirror_repo and mirror_repo != repo:
                print(
                    f"[CHECKPOINT RESTORE @ {fmt_ist()}] Checking mirror/master vault '{mirror_repo}/{release_tag}' for '{prefix}'...",
                    flush=True,
                )
                return do_restore(cache_dir, prefix, release_tag, mirror_repo, fallback_prefix=fallback_prefix, mirror_repo=None)
            if fallback_prefix and fallback_prefix != prefix:
                print(
                    f"[CHECKPOINT RESTORE @ {fmt_ist()}] Bootstrapping from clean baseline fallback prefix '{fallback_prefix}'...",
                    flush=True,
                )
                return do_restore(cache_dir, fallback_prefix, release_tag, repo, fallback_prefix=None, mirror_repo=mirror_repo)
            return 0

        with open(manifest_path, "r", encoding="utf-8") as f:
            manifest = json.load(f)

        remote_count = int(manifest.get("file_count", 0))
        remote_bytes = int(manifest.get("total_bytes", 0))
        print(
            f"[CHECKPOINT RESTORE @ {fmt_ist()}] Remote checkpoint: {remote_count} files "
            f"({remote_bytes/1048576:.2f} MB, saved {manifest.get('timestamp_ist', '?')}) | "
            f"Local cache: {local_count} files ({local_bytes/1048576:.2f} MB).",
            flush=True,
        )
        if remote_count <= local_count and local_count > 0:
            print("[CHECKPOINT RESTORE] Local cache is already >= remote checkpoint — keeping local cache.", flush=True)
            return 0

        t0 = time.monotonic()
        dl_parts = ["gh", "release", "download", release_tag, "--pattern", f"{prefix}-live.7z.*", "--dir", tmp_dir]
        if repo:
            dl_parts.extend(["--repo", repo])
        rp = subprocess.run(dl_parts, capture_output=True, text=True)
        if rp.returncode != 0:
            print(f"[CHECKPOINT RESTORE] WARN: Failed downloading checkpoint parts: {rp.stderr[-400:]}", flush=True)
            return 0

        first_part = os.path.join(tmp_dir, f"{prefix}-live.7z.001")
        if not os.path.isfile(first_part):
            print("[CHECKPOINT RESTORE] WARN: First archive part .001 missing.", flush=True)
            return 0

        seven_z = find_7z()
        rx = subprocess.run([seven_z, "x", "-y", f"-o{cache_dir}", first_part], capture_output=True, text=True)
        if rx.returncode != 0:
            print(f"[CHECKPOINT RESTORE] WARN: 7z extract failed (rc={rx.returncode}): {rx.stderr[-400:]}", flush=True)
            return 0

        new_count, new_bytes = scan_cache_dir(cache_dir)
        print(
            f"[CHECKPOINT RESTORE @ {fmt_ist()}] RESTORED {new_count} cached objects "
            f"({new_bytes/1048576:.2f} MB) into {cache_dir} in {time.monotonic() - t0:.1f}s.",
            flush=True,
        )
        return 0
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


def render_progress_bar(pct: float, width: int = 20) -> str:
    pct_clamped = max(0.0, min(100.0, pct))
    filled = int(round((pct_clamped / 100.0) * width))
    return "[" + ("#" * filled) + ("-" * (width - filled)) + "]"


def probe_linker_status() -> Tuple[str, float]:
    """Return (live link.exe PID + RAM string, total_ram_mb) on Windows, or ('', 0.0) if inactive."""
    if os.name != "nt":
        return "", 0.0
    try:
        r = subprocess.run(
            ["tasklist", "/FI", "IMAGENAME eq link.exe", "/FO", "CSV", "/NH"],
            capture_output=True, text=True, timeout=5,
        )
        parts = []
        total_mb = 0.0
        for raw in (r.stdout or "").splitlines():
            raw = raw.strip()
            if not raw or "link.exe" not in raw.lower():
                continue
            cols = [c.strip().strip('"') for c in raw.split('","')]
            if len(cols) >= 5:
                pid = cols[1]
                mem_digits = re.sub(r"[^0-9]", "", cols[4])
                mem_mb = (int(mem_digits) / 1024.0) if mem_digits else 0.0
                total_mb += mem_mb
                parts.append(f"link.exe PID={pid} RAM={mem_mb:,.0f} MB")
        return " | ".join(parts), total_mb
    except Exception:
        return "", 0.0


def do_run(args: argparse.Namespace) -> int:
    active_prefix = f"tmp-run-{args.run_id}-{args.prefix}" if getattr(args, "run_id", None) else args.prefix
    cmd = list(args.cmd)
    if cmd and cmd[0] == "--":
        cmd = cmd[1:]
    if not cmd:
        print("[CHECKPOINT RUN] ERROR: No build command supplied after --", flush=True)
        return 2

    start = time.monotonic()
    interval_sec = max(60, int(args.interval_minutes * 60))
    eta_sec = max(10, int(args.eta_interval_sec))
    soft_budget_sec = int(args.soft_timeout_minutes * 60) if args.soft_timeout_minutes > 0 else 0

    init_count, init_bytes = scan_cache_dir(args.cache_dir)
    print(
        f"[CHECKPOINT RUN | {args.step} @ {fmt_ist()}] Starting build with live checkpoint backup every "
        f"{args.interval_minutes} min + ETA every {eta_sec}s | Initial cache: {init_count} files "
        f"({init_bytes/1048576:.2f} MB).",
        flush=True,
    )

    state = {
        "cur": 0,
        "tot": 0,
        "done": False,
        "last_uploaded": init_count,
        "ticks_saved": 0,
        "soft_timed_out": False,
        "phase": "OBJ",
        "link_target": "",
        "link_start": 0.0,
        "link_peak_ram_mb": 0.0,
    }
    lock = threading.Lock()
    upload_lock = threading.Lock()

    def eta_thread() -> None:
        next_tick = start + eta_sec
        while True:
            while time.monotonic() < next_tick:
                with lock:
                    if state["done"]:
                        return
                time.sleep(0.5)
            with lock:
                if state["done"]:
                    return
                cur = state["cur"]
                tot = state["tot"]
                ticks = state["ticks_saved"]
                phase = state["phase"]
                link_target = state["link_target"]
                link_start = state["link_start"]
            elapsed = time.monotonic() - start
            c_cnt, c_bytes = scan_cache_dir(args.cache_dir)
            now_dt = datetime.datetime.now(IST)
            linker_info, link_ram_mb = probe_linker_status()
            is_linking = (phase == "LINKING") or bool(linker_info)
            pct = (cur / tot) * 100.0 if (tot > 0 and cur > 0) else 0.0
            bar = render_progress_bar(pct)
            if is_linking:
                with lock:
                    if state["link_start"] <= 0.0:
                        state["link_start"] = time.monotonic()
                    link_start = state["link_start"]
                    if link_ram_mb > state["link_peak_ram_mb"]:
                        state["link_peak_ram_mb"] = link_ram_mb
                    peak_ram = state["link_peak_ram_mb"]
                link_dur = max(0.0, time.monotonic() - link_start)
                link_est = max(60.0, float(getattr(args, "link_est_sec", 1020)))
                # Empirical Win64 LTCG sub-phase detection from link.exe working set curve
                if peak_ram >= 8000.0 and link_ram_mb > 0.0 and link_ram_mb <= (peak_ram * 0.85):
                    l_phase = "Pass 2: PE/PDB Emit"
                    link_pct = min(99.0, max(85.0, (link_dur / link_est) * 100.0))
                elif peak_ram >= 6000.0 or link_dur >= 90.0:
                    l_phase = "LTCG Codegen"
                    link_pct = min(94.0, (link_dur / link_est) * 100.0)
                else:
                    l_phase = "Pass 1: Loading OBJs"
                    link_pct = min(25.0, (link_dur / link_est) * 100.0)
                link_bar = render_progress_bar(link_pct)
                link_rem = max(0.0, link_est - link_dur)
                eta_dt = now_dt + datetime.timedelta(seconds=link_rem)
                eta_str = f"{fmt_dur(link_rem)} (~{fmt_ist(eta_dt)})" if link_dur < link_est else f"over {fmt_dur(link_est)} baseline (~{fmt_ist(now_dt)})"
                tgt = link_target or "Somethinggram.exe"
                if tgt.lower() == "telegram.exe":
                    tgt = "Somethinggram.exe"
                l_str = f" | {linker_info} (Peak {peak_ram:,.0f} MB)" if linker_info else " | link.exe active"
                print(
                    f"[LINKING | {tgt}] {link_bar} {link_pct:.1f}% [{l_phase}] | "
                    f"Link Elapsed: {fmt_dur(link_dur)} | Link ETA: {eta_str}{l_str} | "
                    f"Total Elapsed: {fmt_dur(elapsed)} | Cache: {c_cnt} objs ({c_bytes/1048576:.1f} MB, {ticks} backup(s))",
                    flush=True,
                )
            elif tot > 0 and cur > 0:
                rem = max(0.0, (tot - cur) * (elapsed / cur))
                eta_dt = now_dt + datetime.timedelta(seconds=rem)
                print(
                    f"[PROGRESS | OBJ] {bar} {pct:.1f}% ({cur}/{tot}) | "
                    f"Elapsed: {fmt_dur(elapsed)} | ETA: {fmt_dur(rem)} (~{fmt_ist(eta_dt)}) | "
                    f"Cache: {c_cnt} objs ({c_bytes/1048576:.1f} MB, {ticks} backup(s))",
                    flush=True,
                )
            else:
                rem = max(0.0, args.est_sec - elapsed)
                eta_dt = now_dt + datetime.timedelta(seconds=rem)
                note = f"~{fmt_dur(rem)}" if elapsed < args.est_sec else "over baseline (still running)"
                print(
                    f"[PROGRESS | INIT] {bar} Elapsed: {fmt_dur(elapsed)} | Est. Remaining: {note} | "
                    f"Est. Done: {fmt_ist(eta_dt)} | Cache: {c_cnt} objs ({c_bytes/1048576:.1f} MB, {ticks} backup(s))",
                    flush=True,
                )
            next_tick += eta_sec

    def backup_thread() -> None:
        tick_num = 0
        next_backup = start + interval_sec
        while True:
            while time.monotonic() < next_backup:
                with lock:
                    if state["done"]:
                        return
                time.sleep(1.0)
            with lock:
                if state["done"]:
                    return
                prev = state["last_uploaded"]
            tick_num += 1
            with upload_lock:
                ok, new_cnt = upload_snapshot(
                    cache_dir=args.cache_dir,
                    prefix=active_prefix,
                    release_tag=args.release_tag,
                    repo=args.repo,
                    tick_label=f"TICK #{tick_num} ({args.interval_minutes}m)",
                    last_uploaded_count=prev,
                    min_delta=1,
                    mirror_repo=None if args.mirror_on_final_only else args.mirror_repo,
                )
            with lock:
                state["last_uploaded"] = new_cnt
                if ok:
                    state["ticks_saved"] += 1
            while next_backup <= time.monotonic():
                next_backup += interval_sec

    t_eta = threading.Thread(target=eta_thread, daemon=True)
    t_bkp = threading.Thread(target=backup_thread, daemon=True)
    t_eta.start()
    t_bkp.start()

    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
    )

    def watchdog() -> None:
        if soft_budget_sec <= 0:
            return
        while True:
            with lock:
                if state["done"]:
                    return
            if time.monotonic() - start >= soft_budget_sec:
                print(
                    f"[CHECKPOINT RUN @ {fmt_ist()}] Soft build budget ({args.soft_timeout_minutes}m) reached — "
                    f"terminating build cleanly to flush final checkpoint.",
                    flush=True,
                )
                with lock:
                    state["soft_timed_out"] = True
                try:
                    if os.name == "nt":
                        subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)], capture_output=True)
                    else:
                        proc.terminate()
                except Exception:
                    pass
                return
            time.sleep(2.0)

    t_wd = threading.Thread(target=watchdog, daemon=True)
    t_wd.start()

    assert proc.stdout is not None
    try:
        for line in proc.stdout:
            sys.stdout.write(line)
            sys.stdout.flush()
            m = NINJA_RE.match(line)
            if m:
                with lock:
                    state["cur"] = int(m.group(1))
                    state["tot"] = int(m.group(2))
                    if "Linking CXX executable" in line or "Linking C executable" in line:
                        tgt_name = line.strip().split()[-1].split("\\")[-1].split("/")[-1]
                        if state["phase"] != "LINKING" or state["link_target"] != tgt_name:
                            state["phase"] = "LINKING"
                            state["link_target"] = tgt_name
                            state["link_start"] = time.monotonic()
                    elif "Building CXX object" in line or "Building C object" in line:
                        state["phase"] = "OBJ"
    finally:
        rc = proc.wait()
        with lock:
            state["done"] = True
            prev_up = state["last_uploaded"]
            timed_out = state["soft_timed_out"]
            ticks_saved = state["ticks_saved"]
        t_eta.join(timeout=3.0)
        t_bkp.join(timeout=5.0)

    # Always perform final synchronous checkpoint flush on exit (success, failure, or soft-timeout)
    with upload_lock:
        ok_final, final_cnt = upload_snapshot(
            cache_dir=args.cache_dir,
            prefix=active_prefix,
            release_tag=args.release_tag,
            repo=args.repo,
            tick_label="FINAL-FLUSH",
            last_uploaded_count=prev_up,
            min_delta=1,
            mirror_repo=args.mirror_repo,
        )

    total_backups = ticks_saved + (1 if ok_final else 0)
    print(
        f"[CHECKPOINT RUN | {args.step} @ {fmt_ist()}] Finished (rc={rc}, soft_timeout={timed_out}) "
        f"in {fmt_dur(time.monotonic() - start)} | Live mid-build backups: {ticks_saved} | "
        f"Total backups uploaded: {total_backups} | Final cached objs: {final_cnt}.",
        flush=True,
    )
    if timed_out:
        return 124
    return rc


def main() -> int:
    parser = argparse.ArgumentParser(description="Minute-based rolling sccache checkpoint manager.")
    sub = parser.add_subparsers(dest="mode", required=True)

    for name in ("restore", "flush", "run", "promote"):
        sp = sub.add_parser(name)
        sp.add_argument("--cache-dir", required=True, help="Path to sccache directory (e.g. C:\\sccache_dir)")
        sp.add_argument("--prefix", required=True, help="Checkpoint asset prefix (e.g. sccache-fi-<key>)")
        sp.add_argument("--release-tag", default="master-cache-vault", help="GitHub Pre-Release tag")
        sp.add_argument("--repo", default=None, help="Optional owner/repo override")
        sp.add_argument("--mirror-repo", default=None, help="Optional second owner/repo to keep master-cache-vault 100% 1:1 mirrored")
        if name == "restore":
            sp.add_argument("--fallback-prefix", default=None, help="Optional baseline prefix to bootstrap from if primary is absent")
        if name == "run":
            sp.add_argument("--step", required=True, help="Step label for ETA logs")
            sp.add_argument("--interval-minutes", type=float, default=15.0, help="Backup interval in minutes (default 15)")
            sp.add_argument("--mirror-on-final-only", action="store_true", help="Skip mid-build cross-repo mirror uploads; mirror 1:1 on FINAL-FLUSH/promote only")
            sp.add_argument("--eta-interval-sec", type=int, default=60, help="ETA heartbeat interval in seconds (default 60)")
            sp.add_argument("--est-sec", type=int, default=600, help="Baseline ETA in seconds")
            sp.add_argument("--link-est-sec", type=int, default=1020, help="Empirical Win64 LTCG linker baseline in seconds (default 1020 = 17m)")
            sp.add_argument("--soft-timeout-minutes", type=int, default=300, help="Graceful soft-timeout in minutes (0=off)")
            sp.add_argument("--run-id", default=None, help="Active GitHub run_id for temporary run-scoped cache naming")
            sp.add_argument("cmd", nargs=argparse.REMAINDER, help="Build command after --")

    args = parser.parse_args()
    if args.mode == "restore":
        return do_restore(args.cache_dir, args.prefix, args.release_tag, args.repo, args.fallback_prefix, mirror_repo=args.mirror_repo)
    if args.mode == "flush":
        upload_snapshot(args.cache_dir, args.prefix, args.release_tag, args.repo, "MANUAL-FLUSH", -1, min_delta=1, mirror_repo=args.mirror_repo)
        refresh_master_vault_body(args.release_tag, args.repo)
        return 0
    if args.mode == "promote":
        return do_promote(args.cache_dir, args.prefix, args.release_tag, args.repo, mirror_repo=args.mirror_repo)
    return do_run(args)


if __name__ == "__main__":
    raise SystemExit(main())
