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
    """Adds TSB_STOP_AFTER_STAGE env var support to prepare.py for 2-stage permanent CI caching."""
    prep = tdesktop_dir / 'Telegram' / 'build' / 'prepare' / 'prepare.py'
    text = prep.read_text(encoding='utf-8')
    marker = '# [TSB_STOP_AFTER_STAGE_HOOK]'
    if marker in text:
        print('[OK] prepare.py stage-stop hook already applied')
        return

    anchor = "            writeCacheKey(stage)"
    if anchor not in text:
        raise RuntimeError('Could not locate writeCacheKey(stage) anchor in prepare.py')

    replacement = (
        "            writeCacheKey(stage)\n"
        f"        {marker}\n"
        "        stopAfter = os.environ.get('TSB_STOP_AFTER_STAGE', '').strip()\n"
        "        if stopAfter and stage['name'] == stopAfter:\n"
        "            print(f'[TSB] Cleanly stopping after stage: {stopAfter}')\n"
        "            return"
    )
    text = text.replace(anchor, replacement, 1)
    prep.write_text(text, encoding='utf-8')
    print('[OK] Patched prepare.py with TSB_STOP_AFTER_STAGE hook')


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
