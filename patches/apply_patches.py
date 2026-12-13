#!/usr/bin/env python3
"""
Applies verified, surgical Telegram-Client-Telestream hooks onto pinned upstream
telegramdesktop/tdesktop without bloating this repository.
"""
import argparse
import json
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def verify_upstream_commit(tdesktop_dir: pathlib.Path, expected_sha: str) -> None:
    actual = subprocess.check_output(
        ['git', 'rev-parse', 'HEAD'], cwd=tdesktop_dir, text=True
    ).strip()
    if actual != expected_sha:
        raise RuntimeError(
            f'Supply-chain check failed: expected tdesktop commit {expected_sha}, got {actual}'
        )
    print(f'[OK] Verified pinned upstream tdesktop commit: {actual}')


def patch_prepare_stop_stage(tdesktop_dir: pathlib.Path) -> None:
    """Adds TSB_STOP_AFTER_STAGE env var support and live weighted IST ETA reporting to prepare.py."""
    prep = tdesktop_dir / 'Telegram' / 'build' / 'prepare' / 'prepare.py'
    text = prep.read_text(encoding='utf-8')
    marker = '# [TSB_STOP_AFTER_STAGE_AND_ETA_HOOK]'
    if marker in text:
        print('[OK] prepare.py stage-stop & ETA hook already applied')
        return

    anchor = "        writeCacheKey(stage)"
    if anchor not in text:
        raise RuntimeError('Could not locate writeCacheKey(stage) anchor in prepare.py')

    eta_helper = """
# [TSB_ETA_TRACKER_INIT]
import time as _tsb_time
import datetime as _tsb_dt

_TSB_START_TS = _tsb_time.time()
_TSB_STAGE_WEIGHTS = {
    'patches': 1.5, 'msys64': 2.0, 'python': 0.5, 'NuGet': 0.2, 'jom': 0.2,
    'gyp': 0.5, 'rust': 1.0, 'lzma': 0.5, 'xz': 0.5, 'zlib': 0.5, 'mozjpeg': 1.5,
    'openssl3': 6.0, 'opus': 1.5, 'rnnoise': 1.0, 'libiconv': 2.0,
    'gas-preprocessor': 0.2, 'dav1d': 2.0, 'openh264': 2.0, 'libavif': 2.0,
    'libwebp': 2.0, 'libjxl': 5.0, 'libvpx': 6.0, 'liblcms2': 1.0,
    'nv-codec-headers': 0.2, 'regex': 0.5, 'ffmpeg': 18.0, 'libheif': 3.0,
    'openal-soft': 2.0, 'breakpad': 2.0, 'crashpad': 4.0, 'qt6_windows7': 0.5,
    'tg_angle': 12.0, 'tg_owt': 35.0, 'tde2e': 6.0, 'tlottie': 1.0,
    'wallet-engine': 1.0, 'tinyasr': 1.0, 'tinylid': 1.0, 'tmath': 1.0,
    'tmarkdown': 1.0, 'tdesktop_rust': 8.0,
}
_TSB_DONE_WEIGHT = 0.0
_TSB_DONE_COUNT = 0
_TSB_STAGE_LAST_TS = _TSB_START_TS

def _tsb_stage_weight(name):
    if name.startswith('qt_'):
        return 75.0
    return _TSB_STAGE_WEIGHTS.get(name, 2.0)

def _tsb_emit_eta(stage_name, all_stages):
    global _TSB_DONE_WEIGHT, _TSB_DONE_COUNT, _TSB_STAGE_LAST_TS
    now = _tsb_time.time()
    stage_sec = max(0.0, now - _TSB_STAGE_LAST_TS)
    _TSB_STAGE_LAST_TS = now
    elapsed_sec = max(1.0, now - _TSB_START_TS)

    stop_after = os.environ.get('TSB_STOP_AFTER_STAGE', '').strip()
    target_names = []
    for st in all_stages:
        n = st['name']
        target_names.append(n)
        if stop_after and n == stop_after:
            break

    total_weight = sum(_tsb_stage_weight(n) for n in target_names) or 1.0
    _TSB_DONE_WEIGHT += _tsb_stage_weight(stage_name)
    _TSB_DONE_COUNT += 1
    pct = min(100.0, (_TSB_DONE_WEIGHT / total_weight) * 100.0)
    rem_weight = max(0.0, total_weight - _TSB_DONE_WEIGHT)

    pace = (elapsed_sec / 60.0) / max(_TSB_DONE_WEIGHT, 0.5)
    pace = max(0.5, min(2.5, pace))
    rem_sec = int(rem_weight * pace * 60.0)

    ist = _tsb_dt.timezone(_tsb_dt.timedelta(hours=5, minutes=30))
    eta_ist = _tsb_dt.datetime.fromtimestamp(now + rem_sec, tz=ist).strftime('%H:%M IST')
    el_m, el_s = divmod(int(elapsed_sec), 60)
    el_h, el_m = divmod(el_m, 60)
    rm_m = rem_sec // 60
    rm_h, rm_m = divmod(rm_m, 60)
    line = (
        f"[TSB ETA] Done {stage_name} ({int(stage_sec)}s) | "
        f"Job Progress: {pct:.1f}% ({_TSB_DONE_COUNT}/{len(target_names)}) | "
        f"Elapsed: {el_h:02d}h {el_m:02d}m {el_s:02d}s | "
        f"Est. Remaining: ~{rm_h}h {rm_m:02d}m | Projected Finish: {eta_ist}"
    )
    print(line, flush=True)

    summary_path = os.environ.get('GITHUB_STEP_SUMMARY', '').strip()
    if summary_path:
        try:
            write_hdr = (not os.path.exists(summary_path)) or os.path.getsize(summary_path) == 0
            with open(summary_path, 'a', encoding='utf-8') as sf:
                if write_hdr:
                    sf.write('### Live Stage Progress & ETA (IST)\\n\\n')
                    sf.write('| Stage | Duration | Job Progress | Elapsed | Est. Remaining | Projected Finish |\\n')
                    sf.write('| :--- | ---: | ---: | ---: | ---: | ---: |\\n')
                sf.write(
                    f"| `{stage_name}` | {int(stage_sec)}s | {pct:.1f}% | "
                    f"{el_h:02d}h {el_m:02d}m | ~{rm_h}h {rm_m:02d}m | **{eta_ist}** |\\n"
                )
        except Exception:
            pass
"""

    replacement = (
        "        writeCacheKey(stage)\n"
        f"        {marker}\n"
        "        _tsb_emit_eta(stage['name'], stages)\n"
        "        stopAfter = os.environ.get('TSB_STOP_AFTER_STAGE', '').strip()\n"
        "        if stopAfter and stage['name'] == stopAfter:\n"
        "            print(f'[TSB] Cleanly stopping after stage: {stopAfter}')\n"
        "            return"
    )
    text = text.replace(anchor, replacement, 1)
    if 'import os\n' in text:
        text = text.replace('import os\n', 'import os\n' + eta_helper + '\n', 1)
    else:
        text = eta_helper + '\n' + text
    prep.write_text(text, encoding='utf-8')
    print('[OK] Patched prepare.py with TSB_STOP_AFTER_STAGE & live IST ETA hook')


def patch_msvc_hardening(tdesktop_dir: pathlib.Path) -> None:
    """Enforces MSVC anti-exploit hardening flags (/guard:cf, /DYNAMICBASE, /HIGHENTROPYVA, /NXCOMPAT, /CETCOMPAT, /GS)."""
    cmake_file = tdesktop_dir / 'Telegram' / 'CMakeLists.txt'
    text = cmake_file.read_text(encoding='utf-8')
    marker = '# [TSB_MSVC_SECURITY_HARDENING]'
    if marker in text:
        print('[OK] Telegram/CMakeLists.txt MSVC security hardening already applied')
        return

    block = f"""
{marker}
if (MSVC)
    target_compile_options(Telegram PRIVATE /GS /guard:cf)
    target_link_options(Telegram PRIVATE /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /GUARD:CF /CETCOMPAT)
    target_include_directories(Telegram PRIVATE "${{CMAKE_CURRENT_SOURCE_DIR}}/SourceFiles/telestream")
endif()
"""
    cmake_file.write_text(text + block, encoding='utf-8')
    print('[OK] Patched Telegram/CMakeLists.txt with MSVC security hardening & telestream include path')


def stage_telestream_module(tdesktop_dir: pathlib.Path) -> None:
    src = ROOT / 'telestream'
    dst = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'telestream'
    dst.mkdir(parents=True, exist_ok=True)
    for item in src.iterdir():
        if item.is_file():
            (dst / item.name).write_bytes(item.read_bytes())
    print(f'[OK] Staged telestream/ headers into {dst}')


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--tdesktop', required=True, help='Path to cloned tdesktop directory')
    args = parser.parse_args()

    meta = json.loads((ROOT / 'upstream.json').read_text(encoding='utf-8'))
    td = pathlib.Path(args.tdesktop).resolve()
    verify_upstream_commit(td, meta['upstream_commit'])
    patch_prepare_stop_stage(td)
    patch_msvc_hardening(td)
    stage_telestream_module(td)
    return 0


if __name__ == '__main__':
    sys.exit(main())
