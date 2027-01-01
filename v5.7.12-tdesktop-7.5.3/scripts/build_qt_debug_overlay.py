#!/usr/bin/env python3
"""
build_qt_debug_overlay.py — Chain Step 2: Build ONLY Qt 6.12.1 -debug delta overlay
starting from the hydrated permanent Release tdesktop-libs-cache, and package ONLY
newly added/updated Debug files into 1800 MiB split volumes
(<CACHE_KEY>-qt-debug-addon.7z.001..N) + multi-volume .sha256 manifest
(staying safely under GitHub Releases' 2 GiB single-asset limit).
"""
import argparse
import glob
import hashlib
import json
import os
import shutil
import subprocess
import sys

for _s in (sys.stdout, sys.stderr):
    if hasattr(_s, "reconfigure"):
        try:
            _s.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass


def snapshot_tree(root: str) -> dict[str, tuple[int, int]]:
    snap: dict[str, tuple[int, int]] = {}
    if not os.path.isdir(root):
        return snap
    for dirpath, _, filenames in os.walk(root):
        for fn in filenames:
            fp = os.path.join(dirpath, fn)
            try:
                st = os.stat(fp)
                rel = os.path.relpath(fp, root).replace("\\", "/")
                snap[rel] = (st.st_size, int(st.st_mtime))
            except OSError:
                pass
    return snap


def patch_prepare_for_qt_debug_only(tdesktop_dir: str) -> None:
    prep = os.path.join(tdesktop_dir, "Telegram", "build", "prepare", "prepare.py")
    if not os.path.isfile(prep):
        raise FileNotFoundError(f"Missing {prep}")
    with open(prep, "r", encoding="utf-8") as f:
        text = f.read()

    # Switch Qt configure from -debug-and-release -> -debug only
    old_cfg = "release:\n    SET CONFIGURATIONS=-debug-and-release"
    new_cfg = "release:\n    SET CONFIGURATIONS=-debug"
    if old_cfg not in text:
        raise RuntimeError("Could not locate Qt SET CONFIGURATIONS=-debug-and-release anchor in prepare.py")
    text = text.replace(old_cfg, new_cfg, 1)

    # Build & install ONLY --config Debug (skip Release rebuild since Release is already hydrated)
    old_bld = (
        "    cmake --build . --config Debug\n"
        "    cmake --install . --config Debug\n"
        "    cmake --build .\n"
        "    cmake --install ."
    )
    new_bld = (
        "    cmake --build . --config Debug\n"
        "    cmake --install . --config Debug"
    )
    if old_bld not in text:
        raise RuntimeError("Could not locate Qt cmake --build . --config Debug anchor in prepare.py")
    text = text.replace(old_bld, new_bld, 1)

    with open(prep, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("[OK] Patched prepare.py for Qt 6.12.1 Debug-only overlay build.", flush=True)


def find_qt_dir(libs_dir: str) -> str:
    candidates = sorted(glob.glob(os.path.join(libs_dir, "qt_*")))
    dirs = [c for c in candidates if os.path.isdir(c)]
    if not dirs:
        raise FileNotFoundError(f"No qt_* directory found under {libs_dir}")
    return dirs[0]


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            buf = f.read(4 * 1024 * 1024)
            if not buf:
                break
            h.update(buf)
    return h.hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", choices=["prepare", "package"], required=True)
    ap.add_argument("--tbuild", required=True)
    ap.add_argument("--snapshot-file", required=True)
    ap.add_argument("--cache-key", default="")
    ap.add_argument("--out-dir", default="")
    args = ap.parse_args()

    libs_dir = os.path.join(args.tbuild, "Libraries", "win64")
    tdesktop_dir = os.path.join(args.tbuild, "tdesktop")

    if args.mode == "prepare":
        qt_dir = find_qt_dir(libs_dir)
        qt_name = os.path.basename(qt_dir)
        snap = snapshot_tree(qt_dir)
        with open(args.snapshot_file, "w", encoding="utf-8") as f:
            json.dump({"qt_name": qt_name, "qt_dir": qt_dir, "files": snap}, f)
        print(f"[SNAPSHOT] Recorded {len(snap):,} existing Release files in {qt_name}", flush=True)

        # Remove ONLY the qt cache key so win.bat skips all other 50+ cached libraries
        keys_dir = os.path.join(libs_dir, "cache_keys")
        removed = []
        if os.path.isdir(keys_dir):
            for k in os.listdir(keys_dir):
                if k.startswith("qt_"):
                    os.remove(os.path.join(keys_dir, k))
                    removed.append(k)
        print(f"[CACHE_KEYS] Removed Qt cache key(s): {removed}", flush=True)
        patch_prepare_for_qt_debug_only(tdesktop_dir)
        return 0

    if args.mode == "package":
        with open(args.snapshot_file, "r", encoding="utf-8") as f:
            before_meta = json.load(f)
        qt_name = before_meta["qt_name"]
        qt_dir = before_meta["qt_dir"]
        before_files: dict[str, list[int]] = before_meta["files"]
        after_files = snapshot_tree(qt_dir)

        delta_rel = []
        for rel, (sz, mt) in sorted(after_files.items()):
            prev = before_files.get(rel)
            if prev is None or prev[0] != sz or prev[1] != mt:
                # Skip temporary build dirs inside qt_dir (keep only installed bin/lib/include/plugins/qml/etc. or cmake files)
                low = rel.lower()
                if "/build/" in f"/{low}" or low.startswith("build/") or low.endswith((".obj", ".ilk", ".tlog")):
                    continue
                delta_rel.append(rel)

        print(f"[DELTA] Found {len(delta_rel):,} new/updated Qt Debug overlay files in {qt_name}", flush=True)
        if not delta_rel:
            raise RuntimeError("Zero Qt Debug overlay files produced — aborting package!")

        stage_root = os.path.join(args.out_dir, "stage")
        os.makedirs(stage_root, exist_ok=True)
        total_bytes = 0
        for rel in delta_rel:
            src = os.path.join(qt_dir, rel.replace("/", os.sep))
            dst = os.path.join(stage_root, "Libraries", "win64", qt_name, rel.replace("/", os.sep))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy2(src, dst)
            total_bytes += os.path.getsize(dst)

        print(f"[STAGE] Staged {len(delta_rel):,} files ({total_bytes / 1048576:.2f} MB uncompressed)", flush=True)
        seven_z = shutil.which("7z") or r"C:\Program Files\7-Zip\7z.exe"
        arc_base = f"{args.cache_key}-qt-debug-addon.7z"
        arc_path = os.path.join(args.out_dir, arc_base)

        # Split at 1800 MiB (-v1800m) to stay safely under GitHub Releases' 2 GiB single-asset limit
        subprocess.run(
            [seven_z, "a", "-t7z", "-mx=3", "-mmt=on", "-v1800m", "-y", arc_path, "Libraries"],
            cwd=stage_root,
            check=True,
        )

        volumes = sorted(glob.glob(f"{arc_path}.*"))
        if not volumes:
            raise RuntimeError(f"Expected split volumes {arc_base}.001..N but found none!")

        # Verify integrity across the full multi-volume archive
        subprocess.run([seven_z, "t", volumes[0]], check=True)

        # Compute SHA-256 for every volume
        sha_lines = []
        total_arc_bytes = 0
        for vol in volumes:
            sz = os.path.getsize(vol)
            if sz > 2_000_000_000:
                raise RuntimeError(f"Volume {os.path.basename(vol)} ({sz} B) exceeds 2 GB GitHub Release asset ceiling!")
            digest = sha256_file(vol)
            vname = os.path.basename(vol)
            sha_lines.append(f"{digest}  {vname}\n")
            total_arc_bytes += sz
            print(f"[VOL] {vname}: {sz / 1048576:.2f} MB | SHA-256={digest}", flush=True)

        sha_path = os.path.join(args.out_dir, f"{args.cache_key}-qt-debug-addon.sha256")
        with open(sha_path, "w", encoding="utf-8", newline="\n") as sf:
            sf.writelines(sha_lines)

        shutil.rmtree(stage_root, ignore_errors=True)
        print(
            f"[OK] Built & verified {len(volumes)} split volume(s) "
            f"({total_arc_bytes / 1048576:.2f} MB total) + {os.path.basename(sha_path)}",
            flush=True,
        )
        return 0

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
