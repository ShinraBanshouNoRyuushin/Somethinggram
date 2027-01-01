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
    """Adds TSB_STOP_AFTER_STAGE, live weighted IST ETA + periodic heartbeat, Release-only Qt, and intermediate pruning."""
    prep = tdesktop_dir / 'Telegram' / 'build' / 'prepare' / 'prepare.py'
    text = prep.read_text(encoding='utf-8')
    marker = '# [TSB_STOP_AFTER_STAGE_AND_ETA_HOOK]'
    if marker in text:
        print('[OK] prepare.py stage-stop & ETA hook already applied')
        return

    anchor_done = "        writeCacheKey(stage)"
    anchor_build = "        print('BUILDING:')"
    anchor_skip = (
        "        if checkResult == 'Good':\n"
        "            print('SKIPPING')\n"
        "            continue"
    )
    if anchor_done not in text:
        raise RuntimeError('Could not locate writeCacheKey(stage) anchor in prepare.py')
    if anchor_build not in text:
        raise RuntimeError("Could not locate print('BUILDING:') anchor in prepare.py")

    # Release-only Qt on Windows: avoids dual Debug+RelWithDebInfo disk exhaustion on C:\ (~25 GB saved)
    qt_cfg_old = "release:\n    SET CONFIGURATIONS=-debug-and-release"
    qt_cfg_new = "release:\n    SET CONFIGURATIONS=-release"
    qt_build_old = (
        "    cmake --build . --config Debug\n"
        "    cmake --install . --config Debug\n"
        "    cmake --build .\n"
        "    cmake --install ."
    )
    qt_build_new = (
        "    cmake --build .\n"
        "    cmake --install ."
    )
    if qt_cfg_old in text and qt_build_old in text:
        text = text.replace(qt_cfg_old, qt_cfg_new, 1)
        text = text.replace(qt_build_old, qt_build_new, 1)
        print('[OK] Patched Qt stage in prepare.py to Release-only (-release -force-debug-info)')
    else:
        print('[WARN] Qt Debug-skip anchor not found; keeping upstream Qt config')

    eta_helper = """
# [TSB_ETA_TRACKER_INIT]
import atexit as _tsb_atexit
import datetime as _tsb_dt
import threading as _tsb_threading
import time as _tsb_time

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
_TSB_LOCK = _tsb_threading.Lock()
_TSB_STOP_EVENT = _tsb_threading.Event()
_TSB_HEARTBEAT_THREAD = None
_TSB_DONE_WEIGHT = 0.0
_TSB_BUILT_WEIGHT = 0.0
_TSB_DONE_COUNT = 0
_TSB_STAGE_LAST_TS = _TSB_START_TS
_TSB_ACTIVE_STAGE = None
_TSB_ACTIVE_STAGE_START = _TSB_START_TS
_TSB_ALL_STAGES = []

def _tsb_stage_weight(name):
    if name.startswith('qt_'):
        return 40.0
    return _TSB_STAGE_WEIGHTS.get(name, 2.0)

def _tsb_target_names(all_stages):
    stop_after = os.environ.get('TSB_STOP_AFTER_STAGE', '').strip()
    names = []
    for st in all_stages:
        n = st['name']
        names.append(n)
        if stop_after and n == stop_after:
            break
    return names

def _tsb_fmt_hms(sec):
    m, s = divmod(max(0, int(sec)), 60)
    h, m = divmod(m, 60)
    return f"{h:02d}h {m:02d}m {s:02d}s"

def _tsb_fmt_hm(sec):
    m = max(0, int(sec)) // 60
    h, m = divmod(m, 60)
    return f"{h}h {m:02d}m"

def _tsb_compute_pace(elapsed_sec, active_stage_sec=0.0):
    if _TSB_BUILT_WEIGHT >= 0.5:
        pace = (elapsed_sec / 60.0) / _TSB_BUILT_WEIGHT
    elif active_stage_sec > 0.0 and _TSB_ACTIVE_STAGE:
        pace = max(1.0, (active_stage_sec / 60.0) / max(_tsb_stage_weight(_TSB_ACTIVE_STAGE), 1.0))
    else:
        pace = 1.0
    return max(0.5, min(2.5, pace))

def _tsb_stop_heartbeat():
    global _TSB_ACTIVE_STAGE
    with _TSB_LOCK:
        _TSB_ACTIVE_STAGE = None
    _TSB_STOP_EVENT.set()

_tsb_atexit.register(_tsb_stop_heartbeat)

def _tsb_heartbeat_loop():
    try:
        interval = max(1, int(os.environ.get('TSB_ETA_HEARTBEAT_SEC', '300').strip() or '300'))
    except Exception:
        interval = 300
    while not _TSB_STOP_EVENT.wait(interval):
        with _TSB_LOCK:
            active = _TSB_ACTIVE_STAGE
            if not active:
                continue
            now = _tsb_time.time()
            stage_sec = max(0.0, now - _TSB_ACTIVE_STAGE_START)
            elapsed_sec = max(1.0, now - _TSB_START_TS)
            target_names = _tsb_target_names(_TSB_ALL_STAGES)
            total_weight = sum(_tsb_stage_weight(n) for n in target_names) or 1.0
            active_w = _tsb_stage_weight(active)
            pace = _tsb_compute_pace(elapsed_sec, stage_sec)
            est_active_done = min(active_w * 0.95, (stage_sec / 60.0) / pace)
            effective_done = min(total_weight, _TSB_DONE_WEIGHT + est_active_done)
            pct = min(99.9, (effective_done / total_weight) * 100.0)
            rem_weight = max(0.0, total_weight - effective_done)
            rem_sec = int(rem_weight * pace * 60.0)
            ist = _tsb_dt.timezone(_tsb_dt.timedelta(hours=5, minutes=30))
            eta_ist = _tsb_dt.datetime.fromtimestamp(now + rem_sec, tz=ist).strftime('%H:%M IST')
            done_cnt = _TSB_DONE_COUNT
            total_cnt = len(target_names)
        line = (
            f"[TSB ETA HEARTBEAT] Building {active} ({_tsb_fmt_hms(stage_sec)}) | "
            f"Job Progress: {pct:.1f}% ({done_cnt}/{total_cnt}) | "
            f"Elapsed: {_tsb_fmt_hms(elapsed_sec)} | "
            f"Est. Remaining: ~{_tsb_fmt_hm(rem_sec)} | Projected Finish: {eta_ist}"
        )
        print(line, flush=True)

def _tsb_mark_skipped(stage_name):
    global _TSB_DONE_WEIGHT, _TSB_DONE_COUNT
    with _TSB_LOCK:
        _TSB_DONE_WEIGHT += _tsb_stage_weight(stage_name)
        _TSB_DONE_COUNT += 1

def _tsb_begin_stage(stage_name, all_stages):
    global _TSB_ACTIVE_STAGE, _TSB_ACTIVE_STAGE_START, _TSB_ALL_STAGES, _TSB_HEARTBEAT_THREAD
    with _TSB_LOCK:
        _TSB_ACTIVE_STAGE = stage_name
        _TSB_ACTIVE_STAGE_START = _tsb_time.time()
        _TSB_ALL_STAGES = all_stages
        if _TSB_HEARTBEAT_THREAD is None or not _TSB_HEARTBEAT_THREAD.is_alive():
            _TSB_STOP_EVENT.clear()
            _TSB_HEARTBEAT_THREAD = _tsb_threading.Thread(
                target=_tsb_heartbeat_loop, name='tsb-eta-heartbeat', daemon=True
            )
            _TSB_HEARTBEAT_THREAD.start()

def _tsb_prune_stage_intermediates(stage):
    name = stage.get('name', '')
    if not (name in ('tg_angle', 'tg_owt', 'tde2e') or name.startswith('qt_')):
        return
    stage_dir = os.path.join(stage.get('directory', ''), name)
    if not os.path.isdir(stage_dir):
        return
    exts = ('.obj', '.pch', '.tlog', '.idb', '.ilk')
    if name.startswith('qt_'):
        exts = exts + ('.pdb',)
    freed = 0
    removed = 0
    for root, _, files in os.walk(stage_dir):
        for fn in files:
            if fn.lower().endswith(exts):
                fp = os.path.join(root, fn)
                try:
                    freed += os.path.getsize(fp)
                    os.remove(fp)
                    removed += 1
                except Exception:
                    pass
    if removed:
        print(f"[TSB Prune] Cleared {removed} intermediate files ({freed / (1024**3):.2f} GB) in {name}", flush=True)

def _tsb_emit_eta(stage_name, all_stages):
    global _TSB_DONE_WEIGHT, _TSB_BUILT_WEIGHT, _TSB_DONE_COUNT, _TSB_STAGE_LAST_TS, _TSB_ACTIVE_STAGE
    with _TSB_LOCK:
        now = _tsb_time.time()
        stage_sec = max(0.0, now - _TSB_ACTIVE_STAGE_START)
        _TSB_STAGE_LAST_TS = now
        _TSB_ACTIVE_STAGE = None
        elapsed_sec = max(1.0, now - _TSB_START_TS)

        target_names = _tsb_target_names(all_stages)
        total_weight = sum(_tsb_stage_weight(n) for n in target_names) or 1.0
        w = _tsb_stage_weight(stage_name)
        _TSB_DONE_WEIGHT += w
        _TSB_BUILT_WEIGHT += w
        _TSB_DONE_COUNT += 1
        pct = min(100.0, (_TSB_DONE_WEIGHT / total_weight) * 100.0)
        rem_weight = max(0.0, total_weight - _TSB_DONE_WEIGHT)

        pace = _tsb_compute_pace(elapsed_sec)
        rem_sec = int(rem_weight * pace * 60.0)

        ist = _tsb_dt.timezone(_tsb_dt.timedelta(hours=5, minutes=30))
        eta_ist = _tsb_dt.datetime.fromtimestamp(now + rem_sec, tz=ist).strftime('%H:%M IST')
        el_h, el_m_rem = divmod(int(elapsed_sec), 3600)
        el_m = el_m_rem // 60
        done_cnt = _TSB_DONE_COUNT
        total_cnt = len(target_names)

    line = (
        f"[TSB ETA] Done {stage_name} ({int(stage_sec)}s) | "
        f"Job Progress: {pct:.1f}% ({done_cnt}/{total_cnt}) | "
        f"Elapsed: {_tsb_fmt_hms(elapsed_sec)} | "
        f"Est. Remaining: ~{_tsb_fmt_hm(rem_sec)} | Projected Finish: {eta_ist}"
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
                    f"{el_h:02d}h {el_m:02d}m | ~{_tsb_fmt_hm(rem_sec)} | **{eta_ist}** |\\n"
                )
        except Exception:
            pass
"""

    if anchor_skip in text:
        text = text.replace(
            anchor_skip,
            "        if checkResult == 'Good':\n"
            "            print('SKIPPING')\n"
            "            _tsb_mark_skipped(stage['name'])\n"
            "            continue",
            1,
        )

    text = text.replace(
        anchor_build,
        "        print('BUILDING:')\n"
        "        _tsb_begin_stage(stage['name'], stages)",
        1,
    )

    replacement_done = (
        "        writeCacheKey(stage)\n"
        f"        {marker}\n"
        "        _tsb_prune_stage_intermediates(stage)\n"
        "        _tsb_emit_eta(stage['name'], stages)\n"
        "        stopAfter = os.environ.get('TSB_STOP_AFTER_STAGE', '').strip()\n"
        "        if stopAfter and stage['name'] == stopAfter:\n"
        "            _tsb_stop_heartbeat()\n"
        "            print(f'[TSB] Cleanly stopping after stage: {stopAfter}')\n"
        "            return"
    )
    text = text.replace(anchor_done, replacement_done, 1)
    if 'import os\n' in text:
        text = text.replace('import os\n', 'import os\n' + eta_helper + '\n', 1)
    else:
        text = eta_helper + '\n' + text
    prep.write_text(text, encoding='utf-8')
    print('[OK] Patched prepare.py with Release-only Qt, intermediate pruning, live IST ETA & periodic heartbeat')


def patch_msvc_hardening(tdesktop_dir: pathlib.Path) -> None:
    """Enforces MSVC anti-exploit hardening flags, registers native settings_telestream, & links lib_telestream."""
    cmake_file = tdesktop_dir / 'Telegram' / 'CMakeLists.txt'
    text = cmake_file.read_text(encoding='utf-8')

    # Register native Settings::TeleStream section right alongside settings_advanced
    if 'settings/sections/settings_telestream.cpp' not in text:
        anchor = '    settings/sections/settings_advanced.h\n'
        if anchor not in text:
            raise RuntimeError('Could not locate settings_advanced.h anchor in Telegram/CMakeLists.txt')
        text = text.replace(
            anchor,
            anchor
            + '    settings/sections/settings_telestream.cpp\n'
            + '    settings/sections/settings_telestream.h\n'
            + '    settings/sections/tsb_ui_widgets.cpp\n'
            + '    settings/sections/tsb_ui_widgets.h\n'
            + '    settings/sections/sg_pseudo_session.cpp\n'
            + '    settings/sections/sg_pseudo_session.h\n'
            + '    settings/sections/sg_mpv_player.cpp\n'
            + '    settings/sections/sg_mpv_player.h\n'
            + '    settings/sections/sg_media_player_window.cpp\n'
            + '    settings/sections/sg_media_player_window.h\n',
            1,
        )
        print('[OK] Registered settings/sections/settings_telestream.cpp/.h in Telegram/CMakeLists.txt')

    marker = '# [TSB_MSVC_SECURITY_HARDENING]'
    if marker not in text:
        block = f"""
{marker}
add_subdirectory(SourceFiles/telestream)
target_link_libraries(Telegram PRIVATE lib_telestream)
set_target_properties(Telegram PROPERTIES OUTPUT_NAME "Somethinggram")
if (MSVC)
    target_compile_options(Telegram PRIVATE /GS /guard:cf)
    target_link_options(Telegram PRIVATE /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /GUARD:CF /CETCOMPAT)
    target_include_directories(Telegram PRIVATE "${{CMAKE_CURRENT_SOURCE_DIR}}/SourceFiles/telestream")
endif()
"""
        text = text + block
        print('[OK] Patched Telegram/CMakeLists.txt with MSVC security hardening & lib_telestream')

    cmake_file.write_text(text, encoding='utf-8')


def stage_telestream_module(tdesktop_dir: pathlib.Path) -> None:
    import shutil
    src = ROOT / 'telestream'
    dst = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'telestream'
    if dst.exists():
        shutil.rmtree(dst)
    shutil.copytree(src, dst)

    # Stage native Telegram Settings::TeleStream section into Telegram/SourceFiles/settings/sections/
    sec_dst = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'settings' / 'sections'
    shutil.copy2(src / 'native_ui' / 'settings_telestream.h', sec_dst / 'settings_telestream.h')
    shutil.copy2(src / 'native_ui' / 'settings_telestream.cpp', sec_dst / 'settings_telestream.cpp')
    shutil.copy2(src / 'native_ui' / 'tsb_ui_widgets.h', sec_dst / 'tsb_ui_widgets.h')
    shutil.copy2(src / 'native_ui' / 'tsb_ui_widgets.cpp', sec_dst / 'tsb_ui_widgets.cpp')
    shutil.copy2(src / 'native_ui' / 'sg_pseudo_session.h', sec_dst / 'sg_pseudo_session.h')
    shutil.copy2(src / 'native_ui' / 'sg_pseudo_session.cpp', sec_dst / 'sg_pseudo_session.cpp')
    shutil.copy2(src / 'native_ui' / 'sg_mpv_player.h', sec_dst / 'sg_mpv_player.h')
    shutil.copy2(src / 'native_ui' / 'sg_mpv_player.cpp', sec_dst / 'sg_mpv_player.cpp')
    shutil.copy2(src / 'native_ui' / 'sg_media_player_window.h', sec_dst / 'sg_media_player_window.h')
    shutil.copy2(src / 'native_ui' / 'sg_media_player_window.cpp', sec_dst / 'sg_media_player_window.cpp')

    # Stage custom non-boxed die-cut Somethinggram icons (Explorer/Taskbar .ico + Qt art PNGs + Monochrome Tray SVGs)
    icons_src = src / 'assets' / 'icons'
    art_dst = tdesktop_dir / 'Telegram' / 'Resources' / 'art'
    tray_dst = tdesktop_dir / 'Telegram' / 'Resources' / 'icons'
    if icons_src.exists():
        icon_cnt = 0
        for f in icons_src.iterdir():
            if not f.is_file():
                continue
            if f.suffix == '.svg' and tray_dst.exists():
                shutil.copy2(f, tray_dst / f.name)
                icon_cnt += 1
            elif f.suffix in ('.png', '.ico') and art_dst.exists():
                shutil.copy2(f, art_dst / f.name)
                icon_cnt += 1
        print(f'[OK] Replaced {icon_cnt} upstream Telegram icons with custom non-boxed Somethinggram silhouette icons')
    count = sum(1 for _ in dst.rglob('*') if _.is_file())
    print(f'[OK] Staged telestream/ ({count} files) + native settings_telestream.h/.cpp into tdesktop')


def patch_tsb_native_hooks(tdesktop_dir: pathlib.Path) -> None:
    """Surgically wires lib_telestream + 100% native Telegram UI/MTProto hooks (6 .cpp files, >99% sccache hit rate)."""
    # 1. Telegram/SourceFiles/main.cpp — RAII headless core engine lifecycle
    main_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'main.cpp'
    mtxt = main_cpp.read_text(encoding='utf-8')
    if 'tsb_bootstrap.hpp' not in mtxt:
        inc_anchor = '#include "core/launcher.h"'
        run_anchor = 'const auto launcher = Core::Launcher::Create(argc, argv);'
        if inc_anchor not in mtxt or run_anchor not in mtxt:
            raise RuntimeError('Could not locate expected anchors in Telegram/SourceFiles/main.cpp')
        mtxt = mtxt.replace(inc_anchor, inc_anchor + '\n#include "telestream/tsb_bootstrap.hpp"', 1)
        mtxt = mtxt.replace(
            run_anchor,
            'TeleStream::Bootstrap::ScopedRuntime tsb_runtime(argc, argv);\n\t' + run_anchor,
            1,
        )
        main_cpp.write_text(mtxt, encoding='utf-8')
        print('[OK] Hooked TeleStream::Bootstrap::ScopedRuntime into main.cpp')

    # 2. Telegram/SourceFiles/core/sandbox.cpp — native Ctrl+Shift+T & --tsb-panel shortcut hook
    sb_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'core' / 'sandbox.cpp'
    stxt = sb_cpp.read_text(encoding='utf-8')
    if 'settings_telestream.h' not in stxt:
        inc_anchor = '#include "core/sandbox.h"'
        start_anchor = '_application->run();'
        if inc_anchor not in stxt or start_anchor not in stxt:
            raise RuntimeError('Could not locate expected anchors in Telegram/SourceFiles/core/sandbox.cpp')
        stxt = stxt.replace(inc_anchor, inc_anchor + '\n#include "settings/sections/settings_telestream.h"', 1)
        stxt = stxt.replace(
            start_anchor,
            start_anchor + '\n\t\t::Settings::AttachTeleStreamShortcuts(this);',
            1,
        )
        sb_cpp.write_text(stxt, encoding='utf-8')
        print('[OK] Hooked Settings::AttachTeleStreamShortcuts into core/sandbox.cpp')

    # 3. Telegram/SourceFiles/settings/sections/settings_main.cpp — native Settings section button
    sm_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'settings' / 'sections' / 'settings_main.cpp'
    smtxt = sm_cpp.read_text(encoding='utf-8')
    if 'settings_telestream.h' not in smtxt:
        inc_anchor = '#include "settings/sections/settings_advanced.h"'
        btn_anchor = """	builder.addSectionButton({
		.title = tr::lng_settings_advanced(),
		.targetSection = AdvancedId(),
		.icon = { &st::menuIconManage },
		.keywords = { u"performance"_q, u"proxy"_q, u"experimental"_q },
	});"""
        if inc_anchor not in smtxt or btn_anchor not in smtxt:
            raise RuntimeError('Could not locate expected anchors in settings/sections/settings_main.cpp')
        smtxt = smtxt.replace(inc_anchor, inc_anchor + '\n#include "settings/sections/settings_telestream.h"', 1)
        smtxt = smtxt.replace(
            btn_anchor,
            btn_anchor
            + """

	builder.addSectionButton({
		.title = rpl::single(u"Somethinggram Engine"_q),
		.targetSection = TeleStreamId(),
		.icon = { &st::menuIconPowerUsage },
		.keywords = { u"telestream"_q, u"tsb"_q, u"upload"_q, u"stream"_q, u"nic"_q, u"mtu"_q, u"console"_q },
	});""",
            1,
        )
        sm_cpp.write_text(smtxt, encoding='utf-8')
        print('[OK] Added native TeleStream Engine section to settings/sections/settings_main.cpp')

    # 4. Telegram/SourceFiles/window/window_main_menu.cpp — native left hamburger drawer item
    mm_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'window' / 'window_main_menu.cpp'
    mmtxt = mm_cpp.read_text(encoding='utf-8')
    if 'settings_telestream.h' not in mmtxt:
        inc_anchor = '#include "settings/sections/settings_advanced.h"'
        menu_anchor = """	addAction(
		tr::lng_menu_settings(),
		{ &st::menuIconSettings }
	)->setClickedCallback([=] {
		controller->showSettings();
	});"""
        if inc_anchor not in mmtxt or menu_anchor not in mmtxt:
            raise RuntimeError('Could not locate expected anchors in window/window_main_menu.cpp')
        mmtxt = mmtxt.replace(
            inc_anchor,
            inc_anchor + '\n#include "settings/sections/settings_telestream.h"\n#include "settings/sections/tsb_ui_widgets.h"\n#include "telestream/tsb_version.hpp"',
            1,
        )
        mmtxt = mmtxt.replace(
            menu_anchor,
            menu_anchor
            + '\n\n\taddAction(\n'
            + '\t\trpl::single(u"Somethinggram Engine"_q),\n'
            + '\t\t{ &st::menuIconPowerUsage }\n'
            + '\t)->setClickedCallback([=] {\n'
            + '\t\tcontroller->showSettings(Settings::TeleStreamId());\n'
            + '\t});',
            1,
        )
        brand_old = (
            '\t_telegram->setMarkedText(tr::link(\n'
            '\t\tu"Telegram Desktop"_q,\n'
            '\t\tu"https://desktop.telegram.org"_q));'
        )
        brand_new = (
            '\t_telegram->setMarkedText(tr::link(\n'
            '\t\tu"Somethinggram"_q,\n'
            '\t\tu"https://github.com/ShinraBanshouNoRyuushin/Somethinggram"_q));'
        )
        if brand_old not in mmtxt:
            raise RuntimeError('Missing _telegram footer brand anchor in window_main_menu.cpp')
        mmtxt = mmtxt.replace(brand_old, brand_new, 1)
        ver_old = (
            '\t_version->setMarkedText(\n'
            '\t\ttr::link(\n'
            '\t\t\tCore::BuildIsCanary\n'
            '\t\t\t\t? currentVersionShortText()\n'
            '\t\t\t\t: tr::lng_settings_current_version(\n'
            '\t\t\t\t\ttr::now,\n'
            '\t\t\t\t\tlt_version,\n'
            '\t\t\t\t\tcurrentVersionShortText()),\n'
            '\t\t\t1) // Link 1.\n'
            '\t\t.append(QChar(\' \'))\n'
            '\t\t.append(QChar(8211))\n'
            '\t\t.append(QChar(\' \'))\n'
            '\t\t.append(tr::link(tr::lng_menu_about(tr::now), 2))); // Link 2.\n'
            '\t_version->setLink(\n'
            '\t\t1,\n'
            '\t\tstd::make_shared<UrlClickHandler>(Core::App().changelogLink()));'
        )
        ver_new = (
            '\t_version->setMarkedText(\n'
            '\t\ttr::link(\n'
            '\t\t\tu"v"_q + QString::fromLatin1(TeleStream::kVersionString) + u" · tdesktop "_q + currentVersionShortText(),\n'
            '\t\t\t1) // Link 1.\n'
            '\t\t.append(QChar(\' \'))\n'
            '\t\t.append(QChar(8211))\n'
            '\t\t.append(QChar(\' \'))\n'
            '\t\t.append(tr::link(tr::lng_menu_about(tr::now), 2))); // Link 2.\n'
        '\t_version->setLink(\n'
            '\t\t1,\n'
            '\t\tstd::make_shared<LambdaClickHandler>([=] {\n'
            '\t\t\tSettings::ShowSomethinggramVersionBox(controller);\n'
            '\t\t}));'
        )
        if ver_old not in mmtxt:
            raise RuntimeError('Missing _version footer anchor in window_main_menu.cpp')
        mmtxt = mmtxt.replace(ver_old, ver_new, 1)
        mm_cpp.write_text(mmtxt, encoding='utf-8')
        print('[OK] Added native TeleStream Engine action to window/window_main_menu.cpp')

    # 5. Telegram/SourceFiles/history/view/history_view_context_menu.cpp — native chat document loopback stream action + v5.7.6 ordered playlist & menu order
    cm_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'history' / 'view' / 'history_view_context_menu.cpp'
    cmtxt = cm_cpp.read_text(encoding='utf-8')
    if 'tsb_runtime.hpp' not in cmtxt:
        inc_anchor = '#include "history/view/history_view_context_menu.h"'
        doc_anchor = '\tconst auto session = &document->session();'
        if inc_anchor not in cmtxt or doc_anchor not in cmtxt:
            raise RuntimeError('Could not locate expected anchors in history/view/history_view_context_menu.cpp')
        cmtxt = cmtxt.replace(
            inc_anchor,
            inc_anchor + '\n#include "settings/sections/tsb_ui_widgets.h"\n#include "settings/sections/sg_media_player_window.h"\n#include "telestream/tsb_runtime.hpp"\n#include "telestream/selection_order_registry.hpp"\n#include <algorithm>',
            1,
        )
        cmtxt = cmtxt.replace(
            doc_anchor,
            doc_anchor
            + """
	const auto sgSortSelected = [](HistoryView::SelectedItems items) {
		auto &reg = TeleStream::SelectionOrderRegistry::instance();
		std::stable_sort(items.begin(), items.end(), [&](const auto &a, const auto &b) {
			const int sa = reg.slotFor(TeleStream::SelectionOrderRegistry::makeKey(a.msgId.peer.value, a.msgId.msg.bare));
			const int sb = reg.slotFor(TeleStream::SelectionOrderRegistry::makeKey(b.msgId.peer.value, b.msgId.msg.bare));
			if (sa > 0 && sb > 0) return sa < sb;
			if (sa > 0) return true;
			if (sb > 0) return false;
			return a.msgId.msg.bare < b.msgId.msg.bare;
		});
		return items;
	};
	const auto sgSelItems = sgSortSelected(list->getSelectedItems());
	menu->addAction(
		u"Play in Player"_q,
		[=] {
			if (sgSelItems.size() > 1) {
				QVector<Settings::MpvPlaylistItem> plItems;
				for (const auto &si : sgSelItems) {
					if (const auto m = session->data().message(si.msgId)) {
						if (const auto media = m->media()) {
							if (const auto doc = media->document()) {
								const auto u = Settings::RegisterCloudStreamUrl(doc, si.msgId);
								if (!u.isEmpty()) {
									const auto safeName = TeleStream::TeleStreamRuntime::sanitizePlaylistDisplayName(
										m->originalText().text.toUtf8().toStdString(),
										doc->filename().toUtf8().toStdString());
									Settings::MpvPlaylistItem entry;
									entry.url = u;
									entry.title = QString::fromUtf8(safeName.data(), int(safeName.size()));
									plItems.push_back(std::move(entry));
								}
							}
						}
					}
				}
				if (!plItems.isEmpty()) {
					Settings::OpenPlaylistEntriesInInternalPlayer(
						plItems,
						0,
						u"Playlist"_q);
					return;
				}
			}
			const auto qurl = Settings::RegisterCloudStreamUrl(document, contextId);
			if (qurl.isEmpty()) {
				controller->showToast(u"Unable to register stream target"_q);
				return;
			}
			const auto histItem = session->data().message(contextId);
			const auto caption = histItem ? histItem->originalText().text.toUtf8().toStdString() : std::string();
			const auto cleanTitle = TeleStream::TeleStreamRuntime::sanitizePlaylistDisplayName(
				caption, document->filename().toUtf8().toStdString());
			const auto title = QString::fromUtf8(cleanTitle.data(), int(cleanTitle.size()));
			Settings::OpenMediaInInternalPlayer(qurl, title);
		}, &st::menuIconVideoChat);
	{
		menu->addAction(
			u"Add to Playlist"_q,
			[=] {
				QVector<Settings::MpvPlaylistItem> plItems;
				if (sgSelItems.size() > 1) {
					for (const auto &si : sgSelItems) {
						if (const auto m = session->data().message(si.msgId)) {
							if (const auto media = m->media()) {
								if (const auto doc = media->document()) {
									const auto u = Settings::RegisterCloudStreamUrl(doc, si.msgId);
									if (!u.isEmpty()) {
										const auto safeName = TeleStream::TeleStreamRuntime::sanitizePlaylistDisplayName(
											m->originalText().text.toUtf8().toStdString(),
											doc->filename().toUtf8().toStdString());
										Settings::MpvPlaylistItem entry;
										entry.url = u;
										entry.title = QString::fromUtf8(safeName.data(), int(safeName.size()));
										plItems.push_back(std::move(entry));
									}
								}
							}
						}
					}
				} else {
					const auto qurl = Settings::RegisterCloudStreamUrl(document, contextId);
					if (!qurl.isEmpty()) {
						const auto histItem = session->data().message(contextId);
						const auto caption = histItem ? histItem->originalText().text.toUtf8().toStdString() : std::string();
						const auto cleanTitle = TeleStream::TeleStreamRuntime::sanitizePlaylistDisplayName(
							caption, document->filename().toUtf8().toStdString());
						Settings::MpvPlaylistItem entry;
						entry.url = qurl;
						entry.title = QString::fromUtf8(cleanTitle.data(), int(cleanTitle.size()));
						plItems.push_back(std::move(entry));
					}
				}
				if (!plItems.isEmpty()) {
					Settings::AppendPlaylistEntriesInInternalPlayer(plItems);
					controller->showToast(QString("Added %1 to Playlist (Total: %2)")
						.arg(plItems.size())
						.arg(Settings::InternalPlayerPlaylistCount()));
				}
			}, &st::menuIconVideoChat);
	}
	menu->addAction(u"Stream via Loopback"_q, [=] {
		const auto qurl = Settings::RegisterCloudStreamUrl(document, contextId);
		if (qurl.isEmpty()) {
			controller->showToast(u"Unable to register stream target"_q);
			return;
		}
		QGuiApplication::clipboard()->setText(qurl);
		controller->showToast(u"Copied 127.0.0.1 Stream URL (zero download required)"_q);
	}, &st::menuIconLink);
	if (!sgSelItems.empty()) {
		menu->addAction(u"Create Livestream Playlist"_q, [=] {
			std::vector<std::pair<std::string, std::string>> entries;
			FullMsgId firstMediaId;
			for (const auto &si : sgSelItems) {
				if (const auto m = session->data().message(si.msgId)) {
					if (const auto media = m->media()) {
						if (const auto doc = media->document()) {
							const auto u = Settings::RegisterCloudStreamUrl(doc, si.msgId);
							if (!u.isEmpty()) {
								const auto safeName = TeleStream::TeleStreamRuntime::sanitizePlaylistDisplayName(
									m->originalText().text.toUtf8().toStdString(),
									doc->filename().toUtf8().toStdString());
								entries.emplace_back(u.toUtf8().toStdString(), safeName);
								if (firstMediaId.msg == 0) firstMediaId = si.msgId;
							}
						}
					}
				}
			}
			if (entries.empty()) {
				controller->showToast(u"No streamable media found in selected messages"_q);
				return;
			}
			const auto pl = TeleStream::TeleStreamRuntime::instance().createLivestreamPlaylistFromUrls(entries);
			const auto qurl = QString::fromUtf8(pl.playlist_url.data(), int(pl.playlist_url.size()));
			const auto qlocal = QString::fromUtf8(pl.local_path.data(), int(pl.local_path.size()));
			QGuiApplication::clipboard()->setText(qurl);
			Settings::ShowLivestreamPlaylistBox(controller, qurl, qlocal, int(pl.item_count), firstMediaId);
		}, &st::menuIconVideoChat);
		menu->addAction(u"Copy Stream Links"_q, [=] {
			QStringList urls;
			for (const auto &si : sgSelItems) {
				if (const auto m = session->data().message(si.msgId)) {
					if (const auto media = m->media()) {
						if (const auto doc = media->document()) {
							const auto u = Settings::RegisterCloudStreamUrl(doc, si.msgId);
							if (!u.isEmpty()) urls.push_back(u);
						}
					}
				}
			}
			if (urls.isEmpty()) {
				controller->showToast(u"No streamable media found in selected messages"_q);
				return;
			}
			QGuiApplication::clipboard()->setText(urls.join(QChar('\\n')));
			controller->showToast(u"Copied %1 Somethinggram stream link(s) (zero download required)"_q.arg(urls.size()));
		}, &st::menuIconLink);
	}""",
            1,
        )
        msg_act_anchor = '\tAddMessageActions(result, request, list);'
        if msg_act_anchor not in cmtxt:
            raise RuntimeError('Missing AddMessageActions anchor in history_view_context_menu.cpp')
        tsb_ctx_extra = (
            msg_act_anchor + '\n'
            '\tconst bool sgDocMenuAdded = (request.item && request.item->media() && request.item->media()->document() && !request.item->media()->document()->loading());\n'
            '\tif (!request.selectedItems.empty() && !sgDocMenuAdded) {\n'
            '\t\tauto selItems = request.selectedItems;\n'
            '\t\tauto &reg = TeleStream::SelectionOrderRegistry::instance();\n'
            '\t\tstd::stable_sort(selItems.begin(), selItems.end(), [&](const auto &a, const auto &b) {\n'
            '\t\t\tconst int sa = reg.slotFor(TeleStream::SelectionOrderRegistry::makeKey(a.msgId.peer.value, a.msgId.msg.bare));\n'
            '\t\t\tconst int sb = reg.slotFor(TeleStream::SelectionOrderRegistry::makeKey(b.msgId.peer.value, b.msgId.msg.bare));\n'
            '\t\t\tif (sa > 0 && sb > 0) return sa < sb;\n'
            '\t\t\tif (sa > 0) return true;\n'
            '\t\t\tif (sb > 0) return false;\n'
            '\t\t\treturn a.msgId.msg.bare < b.msgId.msg.bare;\n'
            '\t\t});\n'
                        '\t\tresult->addAction(u"Create Livestream Playlist"_q, [=] {\n'
            '\t\t\tstd::vector<std::pair<std::string, std::string>> entries;\n'
            '\t\t\tFullMsgId firstMediaId;\n'
            '\t\t\tfor (const auto &si : selItems) {\n'
            '\t\t\t\tif (const auto m = list->controller()->session().data().message(si.msgId)) {\n'
            '\t\t\t\t\tif (const auto media = m->media()) {\n'
            '\t\t\t\t\t\tif (const auto doc = media->document()) {\n'
            '\t\t\t\t\t\t\tconst auto u = Settings::RegisterCloudStreamUrl(doc, si.msgId);\n'
            '\t\t\t\t\t\t\tif (!u.isEmpty()) {\n'
            '\t\t\t\t\t\t\t\tconst auto safeName = TeleStream::TeleStreamRuntime::sanitizePlaylistDisplayName(\n'
            '\t\t\t\t\t\t\t\t\tm->originalText().text.toUtf8().toStdString(),\n'
            '\t\t\t\t\t\t\t\t\tdoc->filename().toUtf8().toStdString());\n'
            '\t\t\t\t\t\t\t\tentries.emplace_back(u.toUtf8().toStdString(), safeName);\n'
            '\t\t\t\t\t\t\t\tif (firstMediaId.msg == 0) firstMediaId = si.msgId;\n'
            '\t\t\t\t\t\t\t}\n'
            '\t\t\t\t\t\t}\n'
            '\t\t\t\t\t}\n'
            '\t\t\t\t}\n'
            '\t\t\t}\n'
            '\t\t\tif (entries.empty()) {\n'
            '\t\t\t\tlist->controller()->showToast(u"No streamable media found in selected messages"_q);\n'
            '\t\t\t\treturn;\n'
            '\t\t\t}\n'
            '\t\t\tconst auto pl = TeleStream::TeleStreamRuntime::instance().createLivestreamPlaylistFromUrls(entries);\n'
            '\t\t\tconst auto qurl = QString::fromUtf8(pl.playlist_url.data(), int(pl.playlist_url.size()));\n'
            '\t\t\tconst auto qlocal = QString::fromUtf8(pl.local_path.data(), int(pl.local_path.size()));\n'
            '\t\t\tQGuiApplication::clipboard()->setText(qurl);\n'
            '\t\t\tSettings::ShowLivestreamPlaylistBox(list->controller(), qurl, qlocal, int(pl.item_count), firstMediaId);\n'
            '\t\t}, &st::menuIconVideoChat);\n'
            '\t\tresult->addAction(u"Copy Stream Links"_q, [=] {\n'
            '\t\t\tQStringList urls;\n'
            '\t\t\tfor (const auto &si : selItems) {\n'
            '\t\t\t\tif (const auto m = list->controller()->session().data().message(si.msgId)) {\n'
            '\t\t\t\t\tif (const auto media = m->media()) {\n'
            '\t\t\t\t\t\tif (const auto doc = media->document()) {\n'
            '\t\t\t\t\t\t\tconst auto u = Settings::RegisterCloudStreamUrl(doc, si.msgId);\n'
            '\t\t\t\t\t\t\tif (!u.isEmpty()) urls.push_back(u);\n'
            '\t\t\t\t\t\t}\n'
            '\t\t\t\t\t}\n'
            '\t\t\t\t}\n'
            '\t\t\t}\n'
            '\t\t\tif (urls.isEmpty()) {\n'
            '\t\t\t\tlist->controller()->showToast(u"No streamable media found in selected messages"_q);\n'
            '\t\t\t\treturn;\n'
            '\t\t\t}\n'
            '\t\t\tQGuiApplication::clipboard()->setText(urls.join(QChar(\'\\n\')));\n'
            '\t\t\tlist->controller()->showToast(u"Copied %1 Somethinggram stream link(s) (zero download required)"_q.arg(urls.size()));\n'
            '\t\t}, &st::menuIconLink);\n'
            '\t}'
        )
        cmtxt = cmtxt.replace(msg_act_anchor, tsb_ctx_extra, 1)
        pin_anchor = (
            '\tif (!pinItem->canPin()) {\n'
            '\t\treturn false;\n'
            '\t}\n'
            '\tconst auto pinItemId = pinItem->fullId();\n'
            '\tconst auto isPinned = pinItem->isPinned();\n'
            '\tmenu->addAction(isPinned ? tr::lng_context_unpin_msg(tr::now) : tr::lng_context_pin_msg(tr::now), crl::guard(controller, [=] {\n'
            '\t\tWindow::ToggleMessagePinned(controller, pinItemId, !isPinned);\n'
            '\t}), isPinned ? &st::menuIconUnpin : &st::menuIconPin);\n'
            '\treturn true;'
        )
        assert pin_anchor in cmtxt, 'Missing AddPinAction anchor in history_view_context_menu.cpp'
        special_pin_lambda = (
            '\tconst auto addSpecialPin = [=](FullMsgId spId) {\n'
            '\t\tmenu->addAction(u"Pin to Sidebar (Special Message)"_q, crl::guard(controller, [=] {\n'
            '\t\t\tif (const auto m = controller->session().data().message(spId)) {\n'
            '\t\t\t\tconst auto txt = Settings::ExtractSpecialMessageText(m);\n'
            '\t\t\t\tQString lbl = txt.simplified().left(48);\n'
            '\t\t\t\tif (lbl.isEmpty()) lbl = m->history()->peer->name();\n'
            '\t\t\t\tTeleStream::TeleStreamRuntime::instance().addSpecialMessage(\n'
            '\t\t\t\t\tlbl.toUtf8().toStdString(), "",\n'
            '\t\t\t\t\tstd::to_string(spId.peer.value), int64_t(spId.msg.bare),\n'
            '\t\t\t\t\tm->history()->peer->name().toUtf8().toStdString(), txt.toUtf8().toStdString());\n'
            '\t\t\t\tcontroller->showToast(u"Pinned message to Special Messages sidebar"_q);\n'
            '\t\t\t}\n'
            '\t\t}), &st::menuIconPin);\n'
            '\t};\n'
            '\tconst auto pinItemId = pinItem->fullId();\n'
            '\tif (!pinItem->canPin()) {\n'
            '\t\taddSpecialPin(pinItemId);\n'
            '\t\treturn true;\n'
            '\t}\n'
            '\tconst auto isPinned = pinItem->isPinned();\n'
            '\tmenu->addAction(isPinned ? tr::lng_context_unpin_msg(tr::now) : tr::lng_context_pin_msg(tr::now), crl::guard(controller, [=] {\n'
            '\t\tWindow::ToggleMessagePinned(controller, pinItemId, !isPinned);\n'
            '\t}), isPinned ? &st::menuIconUnpin : &st::menuIconPin);\n'
            '\taddSpecialPin(pinItemId);\n'
            '\treturn true;'
        )
        cmtxt = cmtxt.replace(pin_anchor, special_pin_lambda, 1)
        cm_cpp.write_text(cmtxt, encoding='utf-8')
        print('[OK] Added full TSB right-click context menu parity to history_view_context_menu.cpp')

    # 5b. Telegram/SourceFiles/history/view/history_view_list_widget.cpp — Legacy C++ TSB Windows Explorer + Genshin Impact Selection Order (#7)
    lw_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'history' / 'view' / 'history_view_list_widget.cpp'
    if lw_cpp.exists():
        lwtxt = lw_cpp.read_text(encoding='utf-8')
        if 'selection_order_registry.hpp' not in lwtxt:
            lw_inc = '#include "history/view/history_view_list_widget.h"'
            assert lw_inc in lwtxt, 'Missing include anchor in history_view_list_widget.cpp'
            lwtxt = lwtxt.replace(
                lw_inc,
                lw_inc + '\n#include "telestream/selection_order_registry.hpp"\n#include "telestream/tsb_runtime.hpp"\n#include <QtGui/QGuiApplication>',
                1,
            )
            add_sel_anchor = (
                '\titerator->second.ephemeral = item->isEphemeral();\n'
                '\treturn true;\n'
                '}'
            )
            assert add_sel_anchor in lwtxt, 'Missing addToSelection anchor in history_view_list_widget.cpp'
            lwtxt = lwtxt.replace(
                add_sel_anchor,
                '\titerator->second.ephemeral = item->isEphemeral();\n'
                '\tTeleStream::SelectionOrderRegistry::instance().select(\n'
                '\t\tTeleStream::SelectionOrderRegistry::makeKey(itemId.peer.value, itemId.msg.bare));\n'
                '\treturn true;\n'
                '}',
                1,
            )
            rem_sel_anchor = (
                'bool ListWidget::removeFromSelection(\n'
                '\t\tSelectedMap &applyTo,\n'
                '\t\tFullMsgId itemId) const {\n'
                '\treturn applyTo.remove(itemId);\n'
                '}'
            )
            assert rem_sel_anchor in lwtxt, 'Missing removeFromSelection anchor in history_view_list_widget.cpp'
            lwtxt = lwtxt.replace(
                rem_sel_anchor,
                'bool ListWidget::removeFromSelection(\n'
                '\t\tSelectedMap &applyTo,\n'
                '\t\tFullMsgId itemId) const {\n'
                '\tconst bool removed = applyTo.remove(itemId);\n'
                '\tif (removed) {\n'
                '\t\tTeleStream::SelectionOrderRegistry::instance().deselect(\n'
                '\t\t\tTeleStream::SelectionOrderRegistry::makeKey(itemId.peer.value, itemId.msg.bare));\n'
                '\t}\n'
                '\treturn removed;\n'
                '}',
                1,
            )
            clr_sel_anchor = (
                'void ListWidget::clearSelected() {\n'
                '\tif (_selected.empty()) {\n'
                '\t\treturn;\n'
                '\t}'
            )
            assert clr_sel_anchor in lwtxt, 'Missing clearSelected anchor in history_view_list_widget.cpp'
            lwtxt = lwtxt.replace(
                clr_sel_anchor,
                'void ListWidget::clearSelected() {\n'
                '\tTeleStream::SelectionOrderRegistry::instance().clear();\n'
                '\tif (_selected.empty()) {\n'
                '\t\treturn;\n'
                '\t}',
                1,
            )
            coll_anchor = (
                '\t\tstd::transform(\n'
                '\t\t\t_selected.begin(),\n'
                '\t\t\t_selected.end(),\n'
                '\t\t\tstd::back_inserter(items),\n'
                '\t\t\ttransformation);\n'
                '\t}\n'
                '\treturn items;'
            )
            assert coll_anchor in lwtxt, 'Missing collectSelectedItems anchor in history_view_list_widget.cpp'
            lwtxt = lwtxt.replace(
                coll_anchor,
                '\t\tstd::transform(\n'
                '\t\t\t_selected.begin(),\n'
                '\t\t\t_selected.end(),\n'
                '\t\t\tstd::back_inserter(items),\n'
                '\t\t\ttransformation);\n'
                '\t\tauto &reg = TeleStream::SelectionOrderRegistry::instance();\n'
                '\t\tstd::stable_sort(items.begin(), items.end(), [&](const auto &a, const auto &b) {\n'
                '\t\t\tconst int sa = reg.slotFor(TeleStream::SelectionOrderRegistry::makeKey(a.msgId.peer.value, a.msgId.msg.bare));\n'
                '\t\t\tconst int sb = reg.slotFor(TeleStream::SelectionOrderRegistry::makeKey(b.msgId.peer.value, b.msgId.msg.bare));\n'
                '\t\t\tif (sa > 0 && sb > 0) return sa < sb;\n'
                '\t\t\tif (sa > 0) return true;\n'
                '\t\t\tif (sb > 0) return false;\n'
                '\t\t\treturn a.msgId.msg.bare < b.msgId.msg.bare;\n'
                '\t\t});\n'
                '\t}\n'
                '\treturn items;',
                1,
            )
            toggle_cond_anchor = (
                '\tauto needItemSelectionToggle = simpleSelectionChange\n'
                '\t\t&& (!activated || toggleByHandler(activated))\n'
                '\t\t&& inSelectionMode().inSelectionMode;'
            )
            assert toggle_cond_anchor in lwtxt, 'Missing needItemSelectionToggle anchor in history_view_list_widget.cpp'
            lwtxt = lwtxt.replace(
                toggle_cond_anchor,
                '\tconst auto sgMods = QGuiApplication::keyboardModifiers();\n'
                '\tconst bool sgExplorerMod = (sgMods.testFlag(Qt::ControlModifier) || sgMods.testFlag(Qt::ShiftModifier)) && !hasSelectRestriction();\n'
                '\tauto needItemSelectionToggle = simpleSelectionChange\n'
                '\t\t&& (!activated || toggleByHandler(activated) || sgExplorerMod)\n'
                '\t\t&& (inSelectionMode().inSelectionMode || sgExplorerMod);',
                1,
            )
            toggle_exec_anchor = (
                '\tif (needItemSelectionToggle) {\n'
                '\t\tif (const auto item = session().data().message(pressState.itemId)) {\n'
                '\t\t\tclearTextSelection();\n'
                '\t\t\tif (pressState.pointState == PointState::GroupPart) {\n'
                '\t\t\t\tchangeSelection(\n'
                '\t\t\t\t\t_selected,\n'
                '\t\t\t\t\t_overItemExact ? _overItemExact : item,\n'
                '\t\t\t\t\tSelectAction::Invert);\n'
                '\t\t\t} else {\n'
                '\t\t\t\tchangeSelectionAsGroup(\n'
                '\t\t\t\t\t_selected,\n'
                '\t\t\t\t\titem,\n'
                '\t\t\t\t\tSelectAction::Invert);\n'
                '\t\t\t}\n'
                '\t\t\tpushSelectedItems();\n'
                '\t\t}\n'
                '\t}'
            )
            assert toggle_exec_anchor in lwtxt, 'Missing needItemSelectionToggle exec anchor in history_view_list_widget.cpp'
            lwtxt = lwtxt.replace(
                toggle_exec_anchor,
                '\tif (needItemSelectionToggle) {\n'
                '\t\tif (const auto item = session().data().message(pressState.itemId)) {\n'
                '\t\t\tclearTextSelection();\n'
                '\t\t\tauto &reg = TeleStream::SelectionOrderRegistry::instance();\n'
                '\t\t\tconst auto targetItem = (pressState.pointState == PointState::GroupPart && _overItemExact) ? _overItemExact : item;\n'
                '\t\t\tconst auto targetId = targetItem->fullId();\n'
                '\t\t\tconst uint64_t targetKey = TeleStream::SelectionOrderRegistry::makeKey(targetId.peer.value, targetId.msg.bare);\n'
                '\t\t\tuint64_t effAnchor = reg.anchor();\n'
                '\t\t\tif (effAnchor == 0 && !_selected.empty()) {\n'
                '\t\t\t\tconst auto firstId = _selected.begin()->first;\n'
                '\t\t\t\teffAnchor = TeleStream::SelectionOrderRegistry::makeKey(firstId.peer.value, firstId.msg.bare);\n'
                '\t\t\t\treg.setAnchor(effAnchor);\n'
                '\t\t\t}\n'
                '\t\t\tif (sgMods.testFlag(Qt::ShiftModifier) && effAnchor != 0) {\n'
                '\t\t\t\tconst int64_t ancMsg = static_cast<int64_t>(effAnchor & 0xFFFFFFFFULL);\n'
                '\t\t\t\tconst int64_t curMsg = targetId.msg.bare;\n'
                '\t\t\t\tconst int64_t step = (curMsg >= ancMsg) ? 1 : -1;\n'
                '\t\t\t\tconst int64_t span = std::min<int64_t>(std::abs(curMsg - ancMsg), 200);\n'
                '\t\t\t\tint rangeAdded = 0;\n'
                '\t\t\t\tfor (int64_t d = 0; d <= span; ++d) {\n'
                '\t\t\t\t\tconst FullMsgId rid(targetId.peer, MsgId(ancMsg + d * step));\n'
                '\t\t\t\t\tif (const auto rm = session().data().message(rid)) {\n'
                '\t\t\t\t\t\tif (_delegate->listIsItemGoodForSelection(rm)) {\n'
                '\t\t\t\t\t\t\tchangeSelection(_selected, rm, SelectAction::Select);\n'
                '\t\t\t\t\t\t\t++rangeAdded;\n'
                '\t\t\t\t\t\t}\n'
                '\t\t\t\t\t}\n'
                '\t\t\t\t}\n'
                '\t\t\t\tTeleStream::TeleStreamRuntime::instance().hub().log_module("DEBUG", "SELECTION", "Shift+Click range [" + std::to_string(ancMsg) + ".." + std::to_string(curMsg) + "] added=" + std::to_string(rangeAdded));\n'
                '\t\t\t} else if (pressState.pointState == PointState::GroupPart) {\n'
                '\t\t\t\tchangeSelection(_selected, targetItem, SelectAction::Invert);\n'
                '\t\t\t\treg.setAnchor(targetKey);\n'
                '\t\t\t\tTeleStream::TeleStreamRuntime::instance().hub().log_module("DEBUG", "SELECTION", "Toggle GroupPart msg=" + std::to_string(targetId.msg.bare) + " ctrl=" + std::string(sgMods.testFlag(Qt::ControlModifier) ? "1" : "0"));\n'
                '\t\t\t} else {\n'
                '\t\t\t\tchangeSelectionAsGroup(_selected, item, SelectAction::Invert);\n'
                '\t\t\t\treg.setAnchor(targetKey);\n'
                '\t\t\t\tTeleStream::TeleStreamRuntime::instance().hub().log_module("DEBUG", "SELECTION", "Toggle Message msg=" + std::to_string(targetId.msg.bare) + " ctrl=" + std::string(sgMods.testFlag(Qt::ControlModifier) ? "1" : "0"));\n'
                '\t\t\t}\n'
                '\t\t\tpushSelectedItems();\n'
                '\t\t\tupdate();\n'
                '\t\t}\n'
                '\t}',
                1,
            )
            drag_upd_anchor = (
                '\tensureDragSelectAction(from, till);\n'
                '\tupdate();\n'
                '}'
            )
            assert drag_upd_anchor in lwtxt, 'Missing ensureDragSelectAction anchor in history_view_list_widget.cpp'
            lwtxt = lwtxt.replace(
                drag_upd_anchor,
                '\tensureDragSelectAction(from, till);\n'
                '\t{\n'
                '\t\tstd::vector<uint64_t> sgDragKeys;\n'
                '\t\tsgDragKeys.reserve(size_t(till - from));\n'
                '\t\tconst auto sgPushView = [&](not_null<Element*> v) {\n'
                '\t\t\tif (v->isHidden()) return;\n'
                '\t\t\tconst auto d = v->data();\n'
                '\t\t\tif (const auto grp = groups.find(d)) {\n'
                '\t\t\t\tfor (const auto &gi : grp->items) {\n'
                '\t\t\t\t\tif (_dragSelected.contains(gi->fullId())) {\n'
                '\t\t\t\t\t\tsgDragKeys.push_back(TeleStream::SelectionOrderRegistry::makeKey(gi->fullId().peer.value, gi->fullId().msg.bare));\n'
                '\t\t\t\t\t}\n'
                '\t\t\t\t}\n'
                '\t\t\t} else if (_dragSelected.contains(d->fullId())) {\n'
                '\t\t\t\tsgDragKeys.push_back(TeleStream::SelectionOrderRegistry::makeKey(d->fullId().peer.value, d->fullId().msg.bare));\n'
                '\t\t\t}\n'
                '\t\t};\n'
                '\t\tif (_dragSelectDirectionUp) {\n'
                '\t\t\tfor (auto it = till; it != from; ) { --it; sgPushView(*it); }\n'
                '\t\t} else {\n'
                '\t\t\tfor (auto it = from; it != till; ++it) { sgPushView(*it); }\n'
                '\t\t}\n'
                '\t\tTeleStream::SelectionOrderRegistry::instance().setDragPreview(\n'
                '\t\t\tsgDragKeys,\n'
                '\t\t\t_dragSelectAction == DragSelectAction::Selecting);\n'
                '\t}\n'
                '\tupdate();\n'
                '}',
                1,
            )
            apply_drag_anchor = (
                'void ListWidget::applyDragSelection() {\n'
                '\tif (!hasSelectRestriction()) {'
            )
            assert apply_drag_anchor in lwtxt, 'Missing ListWidget::applyDragSelection() anchor in history_view_list_widget.cpp'
            lwtxt = lwtxt.replace(
                apply_drag_anchor,
                'void ListWidget::applyDragSelection() {\n'
                '\tif (!hasSelectRestriction()) {\n'
                '\t\tconst bool sgSel = (_dragSelectAction == DragSelectAction::Selecting);\n'
                '\t\tconst auto sgCommitted = TeleStream::SelectionOrderRegistry::instance().commitDragPreview(sgSel);\n'
                '\t\tif (!sgCommitted.empty()) {\n'
                '\t\t\tstd::string sgOrderStr;\n'
                '\t\t\tfor (size_t i = 0; i < sgCommitted.size(); ++i) {\n'
                '\t\t\t\tif (i) sgOrderStr += ", ";\n'
                '\t\t\t\tsgOrderStr += "#" + std::to_string(sgCommitted[i].second) + "=msg" + std::to_string(sgCommitted[i].first & 0xFFFFFFFFULL);\n'
                '\t\t\t}\n'
                '\t\t\tTeleStream::TeleStreamRuntime::instance().hub().log_module("INFO", "SELECTION_RELEASE",\n'
                '\t\t\t\t"applyDragSelection committed " + std::to_string(sgCommitted.size()) + " items in drag order (up=" + std::string(_dragSelectDirectionUp ? "1" : "0") + "): [" + sgOrderStr + "]");\n'
                '\t\t}',
                1,
            )
            drag_clr_anchor = (
                'void ListWidget::clearDragSelection() {\n'
                '\t_dragSelectAction = DragSelectAction::None;'
            )
            assert drag_clr_anchor in lwtxt, 'Missing clearDragSelection anchor in history_view_list_widget.cpp'
            lwtxt = lwtxt.replace(
                drag_clr_anchor,
                'void ListWidget::clearDragSelection() {\n'
                '\tTeleStream::SelectionOrderRegistry::instance().clearDragPreview();\n'
                '\t_dragSelectAction = DragSelectAction::None;',
                1,
            )
            lw_cpp.write_text(lwtxt, encoding='utf-8')
            print('[OK] Wired Windows Explorer + Genshin Impact SelectionOrderRegistry (+ live drag preview #141) into history_view_list_widget.cpp')

    # 5c. Telegram/SourceFiles/history/view/history_view_message.cpp — Carved Selection-Order Number Badge (#8)
    hvm_badge_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'history' / 'view' / 'history_view_message.cpp'
    if hvm_badge_cpp.exists():
        hbtxt = hvm_badge_cpp.read_text(encoding='utf-8')
        if 'selection_order_registry.hpp' not in hbtxt:
            hb_inc = '#include "history/view/history_view_message.h"'
            assert hb_inc in hbtxt, 'Missing include anchor in history_view_message.cpp'
            hbtxt = hbtxt.replace(
                hb_inc,
                hb_inc + '\n#include "telestream/selection_order_registry.hpp"',
                1,
            )
            cb_paint_anchor = (
                '\t\t\t\tif (_selectionRoundCheckbox) {\n'
                '\t\t\t\t\t_selectionRoundCheckbox->paint(\n'
                '\t\t\t\t\t\tp,\n'
                '\t\t\t\t\t\tpos.x(),\n'
                '\t\t\t\t\t\tpos.y(),\n'
                '\t\t\t\t\t\twidth());\n'
                '\t\t\t\t}'
            )
            assert cb_paint_anchor in hbtxt, 'Missing _selectionRoundCheckbox->paint anchor in history_view_message.cpp'
            hbtxt = hbtxt.replace(
                cb_paint_anchor,
                cb_paint_anchor + '\n'
                '\t\t\t\tconst auto sgId = data()->fullId();\n'
                '\t\t\t\tconst int sgSlot = TeleStream::SelectionOrderRegistry::instance().slotFor(\n'
                '\t\t\t\t\tTeleStream::SelectionOrderRegistry::makeKey(sgId.peer.value, sgId.msg.bare));\n'
                '\t\t\t\tif (sgSlot > 0) {\n'
                '\t\t\t\t\tp.save();\n'
                '\t\t\t\t\tauto hqNum = PainterHighQualityEnabler(p);\n'
                '\t\t\t\t\t// v5.7.12: Single native Telegram selection-order pill embedded directly INSIDE message card `g` (zero duplicate at checkbox)\n'
                '\t\t\t\t\tif (g.isValid() && g.width() >= 48 && g.height() >= 24) {\n'
                '\t\t\t\t\t\tconst QString orderTxt = QString("#%1").arg(sgSlot);\n'
                '\t\t\t\t\t\tQFont numFont = st::semiboldFont;\n'
                '\t\t\t\t\t\tnumFont.setPixelSize(sgSlot >= 100 ? 10 : 11);\n'
                '\t\t\t\t\t\tnumFont.setWeight(QFont::Bold);\n'
                '\t\t\t\t\t\tp.setFont(numFont);\n'
                '\t\t\t\t\t\tconst int pillW = std::max(28, QFontMetrics(numFont).horizontalAdvance(orderTxt) + 14);\n'
                '\t\t\t\t\t\tconst int pillH = 20;\n'
                '\t\t\t\t\t\tconst QRectF pillRect(g.right() - pillW - 8.0, g.top() + 6.0, double(pillW), double(pillH));\n'
                '\t\t\t\t\t\tQColor bg = st::activeButtonBg->c;\n'
                '\t\t\t\t\t\tbg.setAlpha(232);\n'
                '\t\t\t\t\t\tp.setPen(QPen(QColor(255, 255, 255, 110), 1.0));\n'
                '\t\t\t\t\t\tp.setBrush(bg);\n'
                '\t\t\t\t\t\tp.drawRoundedRect(pillRect, 10.0, 10.0);\n'
                '\t\t\t\t\t\tp.setPen(st::activeButtonFg->c);\n'
                '\t\t\t\t\t\tp.drawText(pillRect, Qt::AlignCenter, orderTxt);\n'
                '\t\t\t\t\t}\n'
                '\t\t\t\t\tp.restore();\n'
                '\t\t\t\t}',
                1,
            )
            hvm_badge_cpp.write_text(hbtxt, encoding='utf-8')
            print('[OK] Wired carved selection-order badge into history_view_message.cpp')

    # 6. Telegram/SourceFiles/storage/file_upload.cpp — native Batch-of-8 32 MiB Fair-Share MTProto Upload Pipeline
    fu_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'storage' / 'file_upload.cpp'
    futxt = fu_cpp.read_text(encoding='utf-8')
    if 'tsb_runtime.hpp' not in futxt:
        inc_anchor = '#include "storage/file_upload.h"'
        sess_anchor = 'return (count < kMaxSessionsCount)'
        part_anchor = 'if (alreadySent + willProbablyBeSent > kMaxUploadPerSession) {'
        if inc_anchor not in futxt or sess_anchor not in futxt or part_anchor not in futxt:
            raise RuntimeError('Could not locate expected anchors in storage/file_upload.cpp')
        futxt = futxt.replace(
            inc_anchor,
            inc_anchor + '\n#include "telestream/tsb_runtime.hpp"',
            1,
        )
        futxt = futxt.replace(
            sess_anchor,
            'return (count < TeleStream::TeleStreamRuntime::instance().maxConcurrentUploads())',
            1,
        )
        futxt = futxt.replace(
            part_anchor,
            'if (alreadySent + willProbablyBeSent > TeleStream::TeleStreamRuntime::instance().fairSharePerSessionBytes()) {',
            1,
        )
        part_anchor_2 = 'if (alreadySent + willBeSent >= kMaxUploadPerSession) {'
        if part_anchor_2 in futxt:
            futxt = futxt.replace(
                part_anchor_2,
                'if (alreadySent + willBeSent >= TeleStream::TeleStreamRuntime::instance().fairSharePerSessionBytes()) {',
                1,
            )
        # Wire live native MTProto Storage::Uploader progress/start/complete/fail/cancel telemetry into TeleStreamRuntime
        up_start_anchor = '\t_queue.push_back({ itemId, file });'
        if up_start_anchor in futxt:
            futxt = futxt.replace(
                up_start_anchor,
                up_start_anchor
                + '\n\t{\n'
                + '\t\tconst auto tsbKey = (uint64_t(itemId.peer.value) << 32) ^ uint64_t(itemId.msg.bare);\n'
                + '\t\tconst auto tsbRawPath = file->filepath.isEmpty() ? QStringLiteral("telegram_media") : QFileInfo(file->filepath).fileName();\n'
                + '\t\tconst auto tsbName = tsbRawPath.isEmpty() ? std::string("telegram_media") : tsbRawPath.toUtf8().toStdString();\n'
                + '\t\tconst auto tsbSize = uint64_t(std::max<int64>(file->filesize, file->partssize));\n'
                + '\t\tconst auto tsbWeak = base::make_weak(this);\n'
                + '\t\tTeleStream::TeleStreamRuntime::instance().recordTransactionUpload(tsbKey, uint64_t(itemId.peer.value), int64_t(itemId.msg.bare), file->filepath.toUtf8().toStdString(), tsbName, tsbSize);\n'
                + '\t\tTeleStream::TeleStreamRuntime::instance().onNativeUploadStarted(tsbKey, tsbName, tsbSize, [tsbWeak, itemId] {\n'
                + '\t\t\tcrl::on_main(tsbWeak, [tsbWeak, itemId] {\n'
                + '\t\t\t\tif (const auto strong = tsbWeak.get()) {\n'
                + '\t\t\t\t\tstrong->cancel(itemId);\n'
                + '\t\t\t\t\tif (const auto tsbItem = strong->session().data().message(itemId)) {\n'
                + '\t\t\t\t\t\tif (tsbItem->isSending()) { strong->session().api().cancelLocalItem(tsbItem); }\n'
                + '\t\t\t\t\t\ttsbItem->history()->destroyMessage(tsbItem);\n'
                + '\t\t\t\t\t}\n'
                + '\t\t\t\t}\n'
                + '\t\t\t});\n'
                + '\t\t});\n'
                + '\t}',
                1,
            )
        doc_prog_anchor = '\t\t_documentProgress.fire_copy(itemId);'
        if doc_prog_anchor in futxt:
            futxt = futxt.replace(
                doc_prog_anchor,
                '\t\tTeleStream::TeleStreamRuntime::instance().onNativeUploadProgress((uint64_t(itemId.peer.value) << 32) ^ uint64_t(itemId.msg.bare), uint64_t(entry.docSentSize), uint64_t(entry.docSize));\n'
                + doc_prog_anchor,
                1,
            )
        photo_prog_anchor = '\t\t_photoProgress.fire_copy(itemId);'
        if photo_prog_anchor in futxt:
            futxt = futxt.replace(
                photo_prog_anchor,
                '\t\tTeleStream::TeleStreamRuntime::instance().onNativeUploadProgress((uint64_t(itemId.peer.value) << 32) ^ uint64_t(itemId.msg.bare), uint64_t(entry.sentSize), uint64_t(entry.file->partssize));\n'
                + photo_prog_anchor,
                1,
            )
        doc_ready_anchor = '\t\t\t_documentReady.fire(std::move(ready));'
        if doc_ready_anchor in futxt:
            futxt = futxt.replace(
                doc_ready_anchor,
                '\t\t\tTeleStream::TeleStreamRuntime::instance().onNativeUploadCompleted((uint64_t(entry.itemId.peer.value) << 32) ^ uint64_t(entry.itemId.msg.bare));\n'
                + doc_ready_anchor,
                1,
            )
        photo_ready_anchor = '\t\t\t_photoReady.fire(std::move(ready));'
        if photo_ready_anchor in futxt:
            futxt = futxt.replace(
                photo_ready_anchor,
                '\t\t\tTeleStream::TeleStreamRuntime::instance().onNativeUploadCompleted((uint64_t(entry.itemId.peer.value) << 32) ^ uint64_t(entry.itemId.msg.bare));\n'
                + photo_ready_anchor,
                1,
            )
        cancel_anchor = 'void Uploader::cancel(FullMsgId itemId) {\n\tfailed(itemId);'
        if cancel_anchor in futxt:
            futxt = futxt.replace(
                cancel_anchor,
                'void Uploader::cancel(FullMsgId itemId) {\n\tTeleStream::TeleStreamRuntime::instance().onNativeUploadCancelled((uint64_t(itemId.peer.value) << 32) ^ uint64_t(itemId.msg.bare));\n\tfailed(itemId);',
                1,
            )
        fail_anchor = 'void Uploader::partFailed(const MTP::Error &error, mtpRequestId requestId) {\n\tconst auto request = finishRequest(requestId);'
        if fail_anchor in futxt:
            futxt = futxt.replace(
                fail_anchor,
                fail_anchor + '\n\tTeleStream::TeleStreamRuntime::instance().onNativeUploadFailed((uint64_t(request.itemId.peer.value) << 32) ^ uint64_t(request.itemId.msg.bare), error.type().toUtf8().toStdString());',
                1,
            )

        rr_old = (
            'Uploader::Entry *Uploader::chooseEntryForNextRequest() {\n'
            '\tfor (auto i = begin(_queue); i != end(_queue); ++i) {\n'
            '\t\tif (i->preparing) {\n'
            '\t\t\tcontinue;\n'
            '\t\t}\n'
            '\t\tif (i->partsSent < i->parts->size()\n'
            '\t\t\t|| i->docPartsSent < i->docPartsCount) {\n'
            '\t\t\treturn &*i;\n'
            '\t\t}\n'
            '\t}\n'
            '\treturn nullptr;\n'
            '}'
        )
        rr_new = (
            'Uploader::Entry *Uploader::chooseEntryForNextRequest() {\n'
            '\tstatic size_t tsbRrCursor = 0;\n'
            '\tconst auto maxSlots = std::max(1, TeleStream::TeleStreamRuntime::instance().maxConcurrentUploads());\n'
            '\tstd::vector<Entry*> activeBatch;\n'
            '\tactiveBatch.reserve(maxSlots);\n'
            '\tfor (auto i = begin(_queue); i != end(_queue); ++i) {\n'
            '\t\tif (i->preparing) {\n'
            '\t\t\tcontinue;\n'
            '\t\t}\n'
            '\t\tif (i->partsSent < i->parts->size()\n'
            '\t\t\t|| i->docPartsSent < i->docPartsCount) {\n'
            '\t\t\tactiveBatch.push_back(&*i);\n'
            '\t\t\tif (int(activeBatch.size()) >= maxSlots) {\n'
            '\t\t\t\tbreak;\n'
            '\t\t\t}\n'
            '\t\t}\n'
            '\t}\n'
            '\tif (activeBatch.empty()) {\n'
            '\t\treturn nullptr;\n'
            '\t}\n'
            '\tconst auto idx = (tsbRrCursor++) % activeBatch.size();\n'
            '\treturn activeBatch[idx];\n'
            '}'
        )
        if rr_old not in futxt:
            raise RuntimeError('Missing chooseEntryForNextRequest anchor in storage/file_upload.cpp')
        futxt = futxt.replace(rr_old, rr_new, 1)
        fu_cpp.write_text(futxt, encoding='utf-8')
        print('[OK] Wired Batch-of-8 32 MiB Fair-Share + Live Uploader Telemetry into storage/file_upload.cpp')

    # 7. Telegram/SourceFiles/history/view/history_view_top_bar_widget.h & .cpp — native TSB Uploads Pill
    tb_h = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'history' / 'view' / 'history_view_top_bar_widget.h'
    tbhtxt = tb_h.read_text(encoding='utf-8')
    if '_tsbUploadPill' not in tbhtxt:
        fwd_anchor = 'namespace Calls {'
        mem_anchor = '\tobject_ptr<Ui::IconButton> _menuToggle;'
        assert fwd_anchor in tbhtxt and mem_anchor in tbhtxt, 'Missing anchors in history_view_top_bar_widget.h'
        tbhtxt = tbhtxt.replace(
            fwd_anchor,
            'namespace Settings {\nclass TsbUploadPillWidget;\n} // namespace Settings\n\n' + fwd_anchor,
            1,
        )
        tbhtxt = tbhtxt.replace(
            mem_anchor,
            mem_anchor + '\n\tobject_ptr<Settings::TsbUploadPillWidget> _tsbUploadPill = { nullptr };',
            1,
        )
        tb_h.write_text(tbhtxt, encoding='utf-8')
        print('[OK] Added _tsbUploadPill member to history_view_top_bar_widget.h')

    tb_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'history' / 'view' / 'history_view_top_bar_widget.cpp'
    tbctxt = tb_cpp.read_text(encoding='utf-8')
    if 'tsb_ui_widgets.h' not in tbctxt:
        inc_anchor = '#include "history/view/history_view_top_bar_widget.h"'
        ctor_anchor = '\t_menuToggle->setAcceptBoth(true, true);'
        geom_anchor = '\tupdateMembersShowArea();\n}'
        assert inc_anchor in tbctxt and ctor_anchor in tbctxt and geom_anchor in tbctxt, 'Missing anchors in history_view_top_bar_widget.cpp'
        tbctxt = tbctxt.replace(inc_anchor, inc_anchor + '\n#include "settings/sections/tsb_ui_widgets.h"', 1)
        tbctxt = tbctxt.replace(
            ctor_anchor,
            ctor_anchor + '\n\t_tsbUploadPill.create(this, _controller);\n\t_tsbUploadPill->show();',
            1,
        )
        pill_geom = (
            '\tif (_tsbUploadPill) {\n'
            '\t\tconst auto showPill = !_searchMode && !hasSelected && !rootChatsListBar() && (_activeChat.section != Section::ChatsList) && (_activeChat.key.peer() != nullptr) && !_activeChat.key.folder() && (width() >= 480);\n'
            '\t\t_tsbUploadPill->setVisible(showPill);\n'
            '\t\tif (showPill) {\n'
            '\t\t\tconst auto pillTop = otherButtonsTop + std::max(0, (height() - _tsbUploadPill->height()) / 2);\n'
            '\t\t\t_tsbUploadPill->moveToRight(_rightTaken + 4, pillTop);\n'
            '\t\t\t_rightTaken += _tsbUploadPill->width() + 10;\n'
            '\t\t}\n'
            '\t}\n\n'
            + geom_anchor
        )
        tbctxt = tbctxt.replace(geom_anchor, pill_geom, 1)
        tb_cpp.write_text(tbctxt, encoding='utf-8')
        print('[OK] Wired native TSB Uploads Pill into history_view_top_bar_widget.cpp')

    # 8. Telegram/SourceFiles/dialogs/dialogs_widget.h & .cpp — native TSB Search Filter Strip + Special Messages Dock
    dw_h = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'dialogs' / 'dialogs_widget.h'
    dwhtxt = dw_h.read_text(encoding='utf-8')
    if '_tsbSpecialMessagesDock' not in dwhtxt:
        fwd_anchor = 'namespace Dialogs {'
        mem_anchor = '\tobject_ptr<Ui::RpWidget> _searchControls;'
        assert fwd_anchor in dwhtxt and mem_anchor in dwhtxt, 'Missing anchors in dialogs_widget.h'
        dwhtxt = dwhtxt.replace(
            fwd_anchor,
            'namespace Settings {\nclass TsbSearchFilterStrip;\nclass TsbSpecialMessagesDock;\nclass SgFloatingPlayerButton;\n} // namespace Settings\n\n' + fwd_anchor,
            1,
        )
        dwhtxt = dwhtxt.replace(
            mem_anchor,
            mem_anchor
            + '\n\tobject_ptr<Settings::TsbSearchFilterStrip> _tsbSearchFilterStrip = { nullptr };'
            + '\n\tobject_ptr<Settings::TsbSpecialMessagesDock> _tsbSpecialMessagesDock = { nullptr };'
            + '\n\tobject_ptr<Settings::SgFloatingPlayerButton> _sgFloatingPlayerBtn = { nullptr };',
            1,
        )
        dw_h.write_text(dwhtxt, encoding='utf-8')
        print('[OK] Added _tsbSearchFilterStrip & _tsbSpecialMessagesDock to dialogs_widget.h')

    dw_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'dialogs' / 'dialogs_widget.cpp'
    dwctxt = dw_cpp.read_text(encoding='utf-8')
    if 'tsb_ui_widgets.h' not in dwctxt:
        inc_anchor = '#include "dialogs/dialogs_widget.h"'
        search_geom_anchor = (
            '\t_search->setGeometryToLeft(\n'
            '\t\tfilterLeft,\n'
            '\t\tfilterTop,\n'
            '\t\tfilterWidth,\n'
            '\t\t_search->height());'
        )
        bot_anchor = '\tputBottomButton(_loadMoreChats);'
        assert inc_anchor in dwctxt and search_geom_anchor in dwctxt and bot_anchor in dwctxt, 'Missing anchors in dialogs_widget.cpp'
        dwctxt = dwctxt.replace(inc_anchor, inc_anchor + '\n#include "core/core_settings.h"\n#include "settings/sections/tsb_ui_widgets.h"\n#include "telestream/tsb_runtime.hpp"', 1)

        # Inline Aa / All / Filter controls inside the top search bar (same background color as search bar)
        search_geom_inject = (
            '\tif (!_tsbSearchFilterStrip && _layout != Layout::Child && _searchControls) {\n'
            '\t\t_tsbSearchFilterStrip.create(_searchControls.data());\n'
            '\t\t_tsbSearchFilterStrip->setFilterChangedCallback([=] {\n'
            '\t\t\tconst auto st = ::TeleStream::TeleStreamRuntime::instance().searchFilterState();\n'
            '\t\t\tconst auto q = _search ? _search->getLastText() : QString();\n'
            '\t\t\tif (st.scope_filter == "Current Chat") {\n'
            '\t\t\t\tif (const auto h = controller()->activeChatCurrent().history()) {\n'
            '\t\t\t\t\tif (_searchState.inChat != Dialogs::Key(h)) {\n'
            '\t\t\t\t\t\tcontroller()->searchMessages(q, Dialogs::Key(h));\n'
            '\t\t\t\t\t\treturn;\n'
            '\t\t\t\t\t}\n'
            '\t\t\t\t}\n'
            '\t\t\t} else if (_searchState.inChat) {\n'
            '\t\t\t\tcontroller()->searchMessages(q, Dialogs::Key());\n'
            '\t\t\t\treturn;\n'
            '\t\t\t}\n'
            '\t\t\tif (_inner) {\n'
            '\t\t\t\t_inner->reapplyTsbSearchFilters();\n'
            '\t\t\t} else {\n'
            '\t\t\t\tapplySearchUpdate();\n'
            '\t\t\t}\n'
            '\t\t});\n'
            '\t\t_tsbSearchFilterStrip->show();\n'
            '\t}\n'
            '\tauto tsbSearchWidth = filterWidth;\n'
            '\tif (_tsbSearchFilterStrip) {\n'
            '\t\tconst auto showStrip = (narrowRatio < 0.25) && (filterWidth >= 230) && !_subsectionTopBar;\n'
            '\t\t_tsbSearchFilterStrip->setVisible(showStrip);\n'
            '\t\tif (showStrip) {\n'
            '\t\t\tconst auto stripW = _tsbSearchFilterStrip->width();\n'
            '\t\t\ttsbSearchWidth = std::max(90, filterWidth - stripW - 4);\n'
            '\t\t\tconst auto stripY = filterTop + std::max(0, (_search->height() - _tsbSearchFilterStrip->height()) / 2);\n'
            '\t\t\t_tsbSearchFilterStrip->moveToLeft(filterLeft + tsbSearchWidth + 4, stripY);\n'
            '\t\t\t_tsbSearchFilterStrip->raise();\n'
            '\t\t}\n'
            '\t}\n'
            '\t_search->setGeometryToLeft(\n'
            '\t\tfilterLeft,\n'
            '\t\tfilterTop,\n'
            '\t\ttsbSearchWidth,\n'
            '\t\t_search->height());'
        )
        dwctxt = dwctxt.replace(search_geom_anchor, search_geom_inject, 1)

        bot_inject = (
            bot_anchor
            + '\n\tif (!_tsbSpecialMessagesDock && _layout != Layout::Child) {\n'
            + '\t\t_tsbSpecialMessagesDock.create(this, controller());\n'
            + '\t\t_tsbSpecialMessagesDock->show();\n'
            + '\t\tstatic bool tsbResumeScheduled = false;\n'
            + '\t\tif (!tsbResumeScheduled) {\n'
            + '\t\t\ttsbResumeScheduled = true;\n'
            + '\t\t\tconst auto tsbCtrl = controller();\n'
            + '\t\t\tbase::call_delayed(2500, this, [tsbCtrl] { Settings::ResumePendingSomethinggramTransactions(&tsbCtrl->session()); });\n'
            + '\t\t}\n'
            + '\t}\n'
            + '\tif (_tsbSpecialMessagesDock) {\n'
            + '\t\tconst auto showDock = (narrowRatio < 0.25) && (barw >= 210);\n'
            + '\t\t_tsbSpecialMessagesDock->setVisible(showDock);\n'
            + '\t\tif (showDock) {\n'
            + '\t\t\t_tsbSpecialMessagesDock->resize(barw, _tsbSpecialMessagesDock->preferredHeight());\n'
            + '\t\t\tputBottomButton(_tsbSpecialMessagesDock);\n'
            + '\t\t}\n'
            + '\t}\n'
            + '\tif (!_sgFloatingPlayerBtn && _layout != Layout::Child) {\n'
            + '\t\t_sgFloatingPlayerBtn.create(this);\n'
            + '\t\t_sgFloatingPlayerBtn->show();\n'
            + '\t}\n'
            + '\tif (_sgFloatingPlayerBtn) {\n'
            + '\t\tconst auto showPlayerBtn = (narrowRatio < 0.25) && (barw >= 120);\n'
            + '\t\t_sgFloatingPlayerBtn->setVisible(showPlayerBtn);\n'
            + '\t\tif (showPlayerBtn) {\n'
            + '\t\t\tconst int proxySlotH = Core::App().settings().proxy().isEnabled() ? (st::connectingLeft.height() + st::connectingMargin.top() + st::connectingMargin.bottom() + 4) : 8;\n'
            + '\t\t\t_sgFloatingPlayerBtn->moveToLeft(\n'
            + '\t\t\t\tst::connectingMargin.left(),\n'
            + '\t\t\t\tstd::max(0, height() - bottomSkip - proxySlotH - _sgFloatingPlayerBtn->height()));\n'
            + '\t\t\t_sgFloatingPlayerBtn->raise();\n'
            + '\t\t}\n'
            + '\t}'
        )
        dwctxt = dwctxt.replace(bot_anchor, bot_inject, 1)
        dw_cpp.write_text(dwctxt, encoding='utf-8')
        print('[OK] Wired native TSB Search Filter Strip + Special Messages Dock into dialogs_widget.cpp')

    # 8b. Telegram/SourceFiles/dialogs/dialogs_inner_widget.h & .cpp — live Aa & All/Media/Text/Other search filtering + instant re-filter (#97)
    di_h = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'dialogs' / 'dialogs_inner_widget.h'
    dihtxt = di_h.read_text(encoding='utf-8')
    if 'reapplyTsbSearchFilters' not in dihtxt:
        dih_pub = '\tvoid clearSearchResults(bool alsoPeerSearchResults = true);'
        dih_priv = '\tstd::vector<std::unique_ptr<FakeRow>> _searchResults;'
        assert dih_pub in dihtxt and dih_priv in dihtxt, 'Missing anchors in dialogs_inner_widget.h'
        dihtxt = dihtxt.replace(
            dih_pub,
            dih_pub + '\npublic:\n\tvoid reapplyTsbSearchFilters();\nprivate:', 1)
        dihtxt = dihtxt.replace(
            dih_priv,
            dih_priv + '\n\tstd::vector<FullMsgId> _tsbRawSearchMsgIds;\n\tbool _tsbLastSearchToPreview = false;\n\tKey _tsbLastSearchKey;\n\tbool _tsbLastSearchUniquePeers = false;', 1)
        di_h.write_text(dihtxt, encoding='utf-8')
        print('[OK] Added reapplyTsbSearchFilters() to dialogs_inner_widget.h')

    di_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'dialogs' / 'dialogs_inner_widget.cpp'
    dictxt = di_cpp.read_text(encoding='utf-8')
    if 'TSB_SEARCH_FILTER_ENFORCE' not in dictxt:
        di_inc = '#include "dialogs/dialogs_inner_widget.h"'
        di_clear = '\t_searchResults.clear();\n\t_searchedCount = _searchedMigratedCount = 0;'
        di_loop = '\tauto &results = toPreview ? _previewResults : _searchResults;\n\tfor (const auto &item : messages) {'
        assert di_inc in dictxt and di_clear in dictxt and di_loop in dictxt, 'Missing anchors in dialogs_inner_widget.cpp'
        dictxt = dictxt.replace(di_inc, di_inc + '\n#include "data/data_document.h"\n#include "telestream/tsb_runtime.hpp"', 1)
        dictxt = dictxt.replace(
            di_clear,
            di_clear + '\n\t_tsbRawSearchMsgIds.clear();', 1)
        di_filter_code = (
            '\tauto &results = toPreview ? _previewResults : _searchResults;\n'
            '\t// TSB_SEARCH_FILTER_ENFORCE: cache safe FullMsgId search items & enforce live Aa + All/Media/Text/Other filtering\n'
            '\t_tsbLastSearchToPreview = toPreview;\n'
            '\t_tsbLastSearchKey = key;\n'
            '\t_tsbLastSearchUniquePeers = uniquePeers;\n'
            '\tfor (const auto &rawItem : messages) {\n'
            '\t\tconst auto fid = rawItem->fullId();\n'
            '\t\tif (std::find(_tsbRawSearchMsgIds.begin(), _tsbRawSearchMsgIds.end(), fid) == _tsbRawSearchMsgIds.end()) {\n'
            '\t\t\t_tsbRawSearchMsgIds.push_back(fid);\n'
            '\t\t}\n'
            '\t}\n'
            '\tconst auto tsbFilter = ::TeleStream::TeleStreamRuntime::instance().searchFilterState();\n'
            '\tconst auto tsbQueryTrim = _searchState.query.trimmed();\n'
            '\t::TeleStream::TeleStreamRuntime::instance().hub().log_module(\n'
            '\t\t"INFO", "SEARCH",\n'
            '\t\t"Search batch received: query=\'" + tsbQueryTrim.toUtf8().toStdString()\n'
            '\t\t+ "\' incoming=" + std::to_string(messages.size())\n'
            '\t\t+ " cachedIds=" + std::to_string(_tsbRawSearchMsgIds.size())\n'
            '\t\t+ " type=" + tsbFilter.type_filter\n'
            '\t\t+ " case=" + (tsbFilter.case_sensitive ? "Aa" : "any")\n'
            '\t\t+ " scope=" + tsbFilter.scope_filter);\n'
            '\tfor (const auto &item : messages) {\n'
            '\t\tif (tsbFilter.type_filter == "Media") {\n'
            '\t\t\tconst auto m = item->media();\n'
            '\t\t\tif (!m || (!m->photo() && !m->document())) continue;\n'
            '\t\t} else if (tsbFilter.type_filter == "Text") {\n'
            '\t\t\tif (item->media() || item->originalText().text.trimmed().isEmpty()) continue;\n'
            '\t\t} else if (tsbFilter.type_filter == "Other") {\n'
            '\t\t\tconst auto m = item->media();\n'
            '\t\t\tif (!m || m->photo() || m->document()) continue;\n'
            '\t\t}\n'
            '\t\tif (tsbFilter.case_sensitive && !tsbQueryTrim.isEmpty()) {\n'
            '\t\t\tbool matchedCase = item->originalText().text.contains(tsbQueryTrim, Qt::CaseSensitive);\n'
            '\t\t\tif (!matchedCase && item->media()) {\n'
            '\t\t\t\tif (const auto doc = item->media()->document()) {\n'
            '\t\t\t\t\tmatchedCase = doc->filename().contains(tsbQueryTrim, Qt::CaseSensitive);\n'
            '\t\t\t\t}\n'
            '\t\t\t}\n'
            '\t\t\tif (!matchedCase) continue;\n'
            '\t\t}'
        )
        dictxt = dictxt.replace(di_loop, di_filter_code, 1)
        reapply_impl = (
            'void InnerWidget::reapplyTsbSearchFilters() {\n'
            '\tif (_tsbRawSearchMsgIds.empty()) {\n'
            '\t\treturn;\n'
            '\t}\n'
            '\tconst bool toPreview = _tsbLastSearchToPreview;\n'
            '\tconst auto key = _tsbLastSearchKey;\n'
            '\tconst bool uniquePeers = _tsbLastSearchUniquePeers;\n'
            '\tauto &results = toPreview ? _previewResults : _searchResults;\n'
            '\tresults.clear();\n'
            '\tconst auto tsbFilter = ::TeleStream::TeleStreamRuntime::instance().searchFilterState();\n'
            '\tconst auto tsbQueryTrim = _searchState.query.trimmed();\n'
            '\tint skippedDeleted = 0;\n'
            '\tfor (const auto &fid : _tsbRawSearchMsgIds) {\n'
            '\t\tconst auto item = session().data().message(fid);\n'
            '\t\tif (!item) { ++skippedDeleted; continue; }\n'
            '\t\tif (tsbFilter.type_filter == "Media") {\n'
            '\t\t\tconst auto m = item->media();\n'
            '\t\t\tif (!m || (!m->photo() && !m->document())) continue;\n'
            '\t\t} else if (tsbFilter.type_filter == "Text") {\n'
            '\t\t\tif (item->media() || item->originalText().text.trimmed().isEmpty()) continue;\n'
            '\t\t} else if (tsbFilter.type_filter == "Other") {\n'
            '\t\t\tconst auto m = item->media();\n'
            '\t\t\tif (!m || m->photo() || m->document()) continue;\n'
            '\t\t}\n'
            '\t\tif (tsbFilter.case_sensitive && !tsbQueryTrim.isEmpty()) {\n'
            '\t\t\tbool matchedCase = item->originalText().text.contains(tsbQueryTrim, Qt::CaseSensitive);\n'
            '\t\t\tif (!matchedCase && item->media()) {\n'
            '\t\t\t\tif (const auto doc = item->media()->document()) {\n'
            '\t\t\t\t\tmatchedCase = doc->filename().contains(tsbQueryTrim, Qt::CaseSensitive);\n'
            '\t\t\t\t}\n'
            '\t\t\t}\n'
            '\t\t\tif (!matchedCase) continue;\n'
            '\t\t}\n'
            '\t\tconst auto history = item->history();\n'
            '\t\tif (toPreview || !uniquePeers || !hasHistoryInResults(history)) {\n'
            '\t\t\tconst auto index = int(results.size());\n'
            '\t\t\tconst auto repaint = toPreview\n'
            '\t\t\t\t? Fn<void()>([=] { repaintSearchResult(index); })\n'
            '\t\t\t\t: [=] { repaintPreviewResult(index); };\n'
            '\t\t\tresults.push_back(std::make_unique<FakeRow>(key, item, repaint));\n'
            '\t\t\ttrackResultsHistory(history);\n'
            '\t\t}\n'
            '\t}\n'
            '\t::TeleStream::TeleStreamRuntime::instance().hub().log_module(\n'
            '\t\t"INFO", "SEARCH",\n'
            '\t\t"Reapplied search filters: query=\'" + tsbQueryTrim.toUtf8().toStdString()\n'
            '\t\t+ "\' cached=" + std::to_string(_tsbRawSearchMsgIds.size())\n'
            '\t\t+ " shown=" + std::to_string(results.size())\n'
            '\t\t+ " skippedDeleted=" + std::to_string(skippedDeleted)\n'
            '\t\t+ " type=" + tsbFilter.type_filter\n'
            '\t\t+ " case=" + (tsbFilter.case_sensitive ? "Aa" : "any"));\n'
            '\tif (!toPreview) {\n'
            '\t\t_searchedCount = int(results.size());\n'
            '\t} else {\n'
            '\t\t_previewCount = int(results.size());\n'
            '\t}\n'
            '\trefresh();\n'
            '\tupdate();\n'
            '}\n\n'
            'void InnerWidget::peerSearchReceived('
        )
        assert 'void InnerWidget::peerSearchReceived(' in dictxt, 'Missing peerSearchReceived anchor'
        dictxt = dictxt.replace('void InnerWidget::peerSearchReceived(', reapply_impl, 1)
        di_choose = '\t\t_chosenRow.fire_copy(chosen);'
        if di_choose in dictxt and 'TSB_NAV_CHOOSE_ROW_DIAG' not in dictxt:
            di_choose_diag = (
                '\t\t// TSB_NAV_CHOOSE_ROW_DIAG: log every dialog/search row click for [NAV] diagnostics\n'
                '\t\t{\n'
                '\t\t\tconst auto navPeer = chosen.key.peer();\n'
                '\t\t\t::TeleStream::TeleStreamRuntime::instance().hub().log_module(\n'
                '\t\t\t\t"INFO", "NAV",\n'
                '\t\t\t\t"Row clicked: peerId=" + std::to_string(navPeer ? navPeer->id.value : 0)\n'
                '\t\t\t\t+ " peerName=\'" + (navPeer ? navPeer->name().toUtf8().toStdString() : std::string("null"))\n'
                '\t\t\t\t+ "\' isChannel=" + ((navPeer && navPeer->isChannel()) ? "true" : "false")\n'
                '\t\t\t\t+ " msgId=" + std::to_string(chosen.message.fullId.msg.bare)\n'
                '\t\t\t\t+ " msgPeerId=" + std::to_string(chosen.message.fullId.peer.value)\n'
                '\t\t\t\t+ " query=\'" + _searchState.query.trimmed().toUtf8().toStdString() + "\'");\n'
                '\t\t}\n'
                + di_choose
            )
            dictxt = dictxt.replace(di_choose, di_choose_diag, 1)
        di_cpp.write_text(dictxt, encoding='utf-8')
        print('[OK] Wired live Aa + All/Media/Text/Other search filtering & instant reapplyTsbSearchFilters into dialogs_inner_widget.cpp')

    # 9. Telegram/SourceFiles/boxes/about_box.cpp — Somethinggram About Window + Dual Version + GitHub/Releases links
    ab_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'boxes' / 'about_box.cpp'
    abtxt = ab_cpp.read_text(encoding='utf-8')
    if 'TSB_SOMETHINGGRAM_ABOUT_BOX' not in abtxt:
        ab_inc = '#include "boxes/about_box.h"'
        ab_t1 = (
            'rpl::producer<TextWithEntities> Text1() {\n'
            '\treturn tr::lng_about_text1(\n'
            '\t\tlt_api_link,\n'
            '\t\ttr::lng_about_text1_api(tr::url(u"https://core.telegram.org/api"_q)),\n'
            '\t\ttr::marked);\n'
            '}'
        )
        ab_t2 = (
            'rpl::producer<TextWithEntities> Text2() {\n'
            '\treturn tr::lng_about_text2(\n'
            '\t\tlt_gpl_link,\n'
            '\t\trpl::single(tr::link(\n'
            '\t\t\t"GNU GPL",\n'
            '\t\t\t"https://github.com/telegramdesktop/tdesktop/blob/master/LICENSE")),\n'
            '\t\tlt_github_link,\n'
            '\t\trpl::single(tr::link(\n'
            '\t\t\t"GitHub",\n'
            '\t\t\t"https://github.com/telegramdesktop/tdesktop")),\n'
            '\t\ttr::marked);\n'
            '}'
        )
        ab_t3 = (
            'rpl::producer<TextWithEntities> Text3() {\n'
            '\treturn tr::lng_about_text3(\n'
            '\t\tlt_faq_link,\n'
            '\t\ttr::lng_about_text3_faq(tr::url(telegramFaqLink())),\n'
            '\t\ttr::marked);\n'
            '}'
        )
        ab_title = '\tbox->setTitle(u"Telegram Desktop"_q);'
        ab_ver = (
            '\t\t\ttr::lng_about_version(\n'
            '\t\t\t\ttr::now,\n'
            '\t\t\t\tlt_version,\n'
            '\t\t\t\tcurrentVersionText()),'
        )
        ab_chg = '\t\t\tFile::OpenUrl(Core::App().changelogLink());'
        for nm, anc in [('inc', ab_inc), ('t1', ab_t1), ('t2', ab_t2), ('t3', ab_t3), ('title', ab_title), ('ver', ab_ver), ('chg', ab_chg)]:
            if anc not in abtxt:
                raise RuntimeError(f'Missing {nm} anchor in boxes/about_box.cpp')
        abtxt = abtxt.replace(ab_inc, ab_inc + '\n// [TSB_SOMETHINGGRAM_ABOUT_BOX]\n#include "telestream/tsb_version.hpp"', 1)
        abtxt = abtxt.replace(
            ab_t1,
            'rpl::producer<TextWithEntities> Text1() {\n'
            '\treturn rpl::single(TextWithEntities{ u"Hardened native C++23 client built on "_q }\n'
            '\t\t.append(tr::link(u"Telegram API"_q, u"https://core.telegram.org/api"_q))\n'
            '\t\t.append(u" with Batch-of-8 Fair-Share uploads, zero-trust loopback streaming, and centralized TRACE logging."_q));\n'
            '}',
            1,
        )
        abtxt = abtxt.replace(
            ab_t2,
            'rpl::producer<TextWithEntities> Text2() {\n'
            '\treturn rpl::single(TextWithEntities{ u"Licensed under "_q }\n'
            '\t\t.append(tr::link(u"GNU GPL v3"_q, u"https://github.com/ShinraBanshouNoRyuushin/Somethinggram/blob/Master/LICENSE"_q))\n'
            '\t\t.append(u". Source code and issue tracker are available on "_q)\n'
            '\t\t.append(tr::link(u"GitHub"_q, u"https://github.com/ShinraBanshouNoRyuushin/Somethinggram"_q))\n'
            '\t\t.append(u"."_q));\n'
            '}',
            1,
        )
        abtxt = abtxt.replace(
            ab_t3,
            'rpl::producer<TextWithEntities> Text3() {\n'
            '\treturn rpl::single(TextWithEntities{ u"Download verified builds and changelogs from "_q }\n'
            '\t\t.append(tr::link(u"Latest Releases"_q, u"https://github.com/ShinraBanshouNoRyuushin/Somethinggram/releases/latest"_q))\n'
            '\t\t.append(u"."_q));\n'
            '}',
            1,
        )
        abtxt = abtxt.replace(ab_title, '\tbox->setTitle(u"Somethinggram"_q);', 1)
        abtxt = abtxt.replace(
            ab_ver,
            '\t\t\tu"Somethinggram v"_q + QString::fromLatin1(TeleStream::kVersionString) + u" · Telegram "_q + currentVersionText(),',
            1,
        )
        abtxt = abtxt.replace(
            ab_chg,
            '\t\t\tFile::OpenUrl(u"https://github.com/ShinraBanshouNoRyuushin/Somethinggram/releases/latest"_q);',
            1,
        )
        ab_cpp.write_text(abtxt, encoding='utf-8')
        print('[OK] Patched Somethinggram About window & release links in boxes/about_box.cpp')

    # 10. Telegram/SourceFiles/mtproto/mtp_instance.cpp — Device Model = Somethinggram Core Control
    mtp_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'mtproto' / 'mtp_instance.cpp'
    mtptxt = mtp_cpp.read_text(encoding='utf-8')
    if 'Somethinggram Core Control' not in mtptxt:
        dm_old = '\t_deviceModelDefault = std::move(fields.deviceModel);'
        if dm_old not in mtptxt:
            raise RuntimeError('Missing _deviceModelDefault anchor in mtproto/mtp_instance.cpp')
        mtptxt = mtptxt.replace(dm_old, '\t_deviceModelDefault = u"Somethinggram Core Control"_q;', 1)
        mtp_cpp.write_text(mtptxt, encoding='utf-8')
        print('[OK] Set MTProto default device model -> Somethinggram Core Control in mtproto/mtp_instance.cpp')





    # 9. Telegram/SourceFiles/main/main_account.cpp — guard forcedLogOut() during --sg-lbbdsa-pseudo-session
    ma_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'main' / 'main_account.cpp'
    if ma_cpp.exists():
        matxt = ma_cpp.read_text(encoding='utf-8')
        if 'lbbdsaPseudoSessionMode' not in matxt:
            ma_inc = '#include "main/main_account.h"'
            ma_anchor = 'void Account::forcedLogOut() {'
            if ma_inc not in matxt or ma_anchor not in matxt:
                raise RuntimeError('Could not locate expected anchors in Telegram/SourceFiles/main/main_account.cpp')
            matxt = matxt.replace(ma_inc, ma_inc + '\n#include "telestream/tsb_runtime.hpp"', 1)
            matxt = matxt.replace(
                ma_anchor,
                ma_anchor + '\n\tif (::TeleStream::TeleStreamRuntime::instance().lbbdsaPseudoSessionMode()) {\n\t\treturn;\n\t}',
                1,
            )
            ma_cpp.write_text(matxt, encoding='utf-8')
            print('[OK] Hooked --sg-lbbdsa-pseudo-session offline logout guard into main/main_account.cpp')

def patch_unified_logging_and_brand(tdesktop_dir: pathlib.Path) -> None:
    """
    1) Unifies 100% of Somethinggram + TeleStream logging into ConsoleHub (single Somethinggram.log, 0 separate TSB/log.txt files).
    2) Renames user-facing 'Telegram' / 'Telegram Desktop' -> 'Somethinggram' across version.h, Telegram.rc, and lang.strings.
    """
    import re as _re

    logs_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'logs.cpp'
    ltxt = logs_cpp.read_text(encoding='utf-8')
    if 'TSB_UNIFIED_CENTRALIZED_LOGGER' not in ltxt:
        inc_anchor = '#include "logs.h"'
        assert inc_anchor in ltxt, 'Missing #include "logs.h" in logs.cpp'
        bridge_block = (
            inc_anchor + '\n'
            '// [TSB_UNIFIED_CENTRALIZED_LOGGER]\n'
            '#include "telestream/tsb_runtime.hpp"\n'
            '#include <QtCore/QtMessageHandler>\n'
            'namespace {\n'
            'void SomethinggramQtLogBridge(QtMsgType type, const QMessageLogContext &ctx, const QString &msg) {\n'
            '    // v5.6.1 (#99, #103): Rate-limit repetitive Win32 precise-timer downgrade & null-QWindow ANGLE fallback noise\n'
            '    static std::atomic<uint64_t> s_preciseTimerSuppressed{0};\n'
            '    if (msg.contains(u"Failed to create a precise timer"_q)) {\n'
            '        const uint64_t n = s_preciseTimerSuppressed.fetch_add(1, std::memory_order_relaxed) + 1;\n'
            '        if (n > 1 && (n % 500) != 0) return;\n'
            '        ::TeleStream::TeleStreamRuntime::instance().hub().log_module("WARN", "QT",\n'
            '            msg.toUtf8().toStdString() + (n > 1 ? (" (suppressed " + std::to_string(n - 1) + " identical Win32 precise-timer warnings)") : ""));\n'
            '        return;\n'
            '    }\n'
            '    if (msg.contains(u"QObject::connect(QWindow"_q) && msg.contains(u"invalid nullptr parameter"_q)) {\n'
            '        return;\n'
            '    }\n'
            '    const char *lv = "INFO";\n'
            '    switch (type) {\n'
            '    case QtDebugMsg: lv = "DEBUG"; break;\n'
            '    case QtInfoMsg: lv = "INFO"; break;\n'
            '    case QtWarningMsg: lv = "WARN"; break;\n'
            '    case QtCriticalMsg: lv = "ERROR"; break;\n'
            '    case QtFatalMsg: lv = "FATAL"; break;\n'
            '    }\n'
            '    std::string mod = (ctx.category && *ctx.category) ? std::string("QT.") + ctx.category : std::string("QT");\n'
            '    ::TeleStream::TeleStreamRuntime::instance().hub().log_module(lv, mod, msg.toUtf8().toStdString());\n'
            '}\n'
            '} // namespace\n'
        )
        ltxt = ltxt.replace(inc_anchor, bridge_block, 1)

        old_open_main = (
            '\tif (!LogsData->openMain()) {\n'
            '\t\tdelete LogsData;\n'
            '\t\tLogsData = nullptr;\n'
            '\t}'
        )
        new_open_main = (
            '\t::TeleStream::TeleStreamRuntime::instance().hub().set_unified_log_dir(cWorkingDir().toUtf8().toStdString());\n'
            '\t::TeleStream::TeleStreamRuntime::instance().setTransactionsDataDir(cWorkingDir().toUtf8().toStdString());\n'
            '\tqInstallMessageHandler(SomethinggramQtLogBridge);'
        )
        assert old_open_main in ltxt, 'Missing openMain anchor in logs.cpp'
        ltxt = ltxt.replace(old_open_main, new_open_main, 1)

        old_early_open = (
            '\t\tcForceWorkingDir(cExeDir());\n'
            '\t\tif (!LogsData->openMain()) {\n'
            '\t\t\tcForceWorkingDir(psAppDataPath());\n'
            '\t\t}'
        )
        if old_early_open in ltxt:
            ltxt = ltxt.replace(old_early_open, '\t\tcForceWorkingDir(cExeDir());', 1)

        old_inst = (
            '\tif (!LogsData->instanceChecked()) {\n'
            '\t\tLogsBeforeSingleInstanceChecked = Logs::full();\n'
            '\n'
            '\t\tdelete LogsData;\n'
            '\t\tLogsData = 0;\n'
            '\t\tLOG(("FATAL: Could not move logging to \'%1\'!").arg(_logsFilePath(LogDataMain)));\n'
            '\t\treturn false;\n'
            '\t}'
        )
        assert old_inst in ltxt, 'Missing instanceChecked anchor in logs.cpp'
        ltxt = ltxt.replace(
            old_inst,
            '\t::TeleStream::TeleStreamRuntime::instance().hub().set_unified_log_dir(cWorkingDir().toUtf8().toStdString());',
            1,
        )

        old_wm = (
            'void writeMain(const QString &v) {\n'
            '\ttime_t t = time(NULL);\n'
            '\tstruct tm tm;\n'
            '\tmylocaltime(&tm, &t);\n'
            '\n'
            '\tconst auto msg = QString("[%1.%2.%3 %4:%5:%6] %7\\n"\n'
            '\t).arg(tm.tm_year + 1900\n'
            '\t).arg(tm.tm_mon + 1, 2, 10, QChar(\'0\')\n'
            '\t).arg(tm.tm_mday, 2, 10, QChar(\'0\')\n'
            '\t).arg(tm.tm_hour, 2, 10, QChar(\'0\')\n'
            '\t).arg(tm.tm_min, 2, 10, QChar(\'0\')\n'
            '\t).arg(tm.tm_sec, 2, 10, QChar(\'0\')\n'
            '\t).arg(v);\n'
            '\t_logsWrite(LogDataMain, msg);\n'
            '\n'
            '\twriteDebug(v);\n'
            '}'
        )
        new_wm = (
            'void writeMain(const QString &v) {\n'
            '\t::TeleStream::TeleStreamRuntime::instance().hub().log_module("INFO", "CORE", v.toUtf8().toStdString());\n'
            '}'
        )
        assert old_wm in ltxt, 'Missing writeMain anchor in logs.cpp'
        ltxt = ltxt.replace(old_wm, new_wm, 1)

        old_wd = (
            'void writeDebug(const QString &v) {\n'
            '\tconst auto msg = QString("%1 %2\\n").arg(_logsEntryStart(), v);\n'
            '\t_logsWrite(LogDataDebug, msg);'
        )
        new_wd = (
            'void writeDebug(const QString &v) {\n'
            '\tif (v.startsWith(u"Window Pos:"_q) || v.startsWith(u"Viewer Pos:"_q) || v.startsWith(u"IV Pos:"_q) || v.startsWith(u"CallPanel Pos:"_q) || v.startsWith(u"Reading: in guard"_q) || v.startsWith(u"Lang Warning:"_q) || v.startsWith(u"MTP Info:"_q) || v.startsWith(u"TCP Info:"_q) || v.startsWith(u"Socket:"_q) || v.startsWith(u"Connection "_q) || v.contains(u"readPacket"_q) || v.contains(u"writePacket"_q) || (v.contains(u"Read "_q) && v.contains(u" bytes"_q)) || (v.contains(u"Sending "_q) && v.contains(u" bytes"_q))) {\n'
            '\t\treturn;\n'
            '\t}\n'
            '\t::TeleStream::TeleStreamRuntime::instance().hub().log_module("DEBUG", "TG_CORE", v.toUtf8().toStdString());'
        )
        assert old_wd in ltxt, 'Missing writeDebug anchor in logs.cpp'
        ltxt = ltxt.replace(old_wd, new_wd, 1)

        old_mtp_write = '\t_logsWrite(LogDataMtp, msg);'
        new_mtp_write = (
            '\tif (!v.contains(u"storage_filePartial"_q) && !v.contains(u"upload_file"_q) && !v.contains(u"upload_getFile"_q) && !v.contains(u"upload_saveFilePart"_q) && !v.contains(u"upload_saveBigFilePart"_q)) {\n'
            '\t\t::TeleStream::TeleStreamRuntime::instance().hub().log_module("TRACE", "MTPROTO", (u"(dc:%1) "_q.arg(expanded) + v.left(240)).toUtf8().toStdString());\n'
            '\t}'
        )
        assert old_mtp_write in ltxt, 'Missing _logsWrite(LogDataMtp, msg) anchor in logs.cpp'
        ltxt = ltxt.replace(old_mtp_write, new_mtp_write, 1)

        old_full = (
            'QString full() {\n'
            '\tif (LogsData) {\n'
            '\t\treturn LogsData->full();\n'
            '\t}'
        )
        new_full = (
            'QString full() {\n'
            '\tconst auto u = ::TeleStream::TeleStreamRuntime::instance().hub().read_unified_log();\n'
            '\tif (!u.empty()) {\n'
            '\t\treturn QString::fromUtf8(u.data(), int(u.size()));\n'
            '\t}\n'
            '\tif (LogsData) {\n'
            '\t\treturn LogsData->full();\n'
            '\t}'
        )
        assert old_full in ltxt, 'Missing full() anchor in logs.cpp'
        ltxt = ltxt.replace(old_full, new_full, 1)

        old_dbg_en = 'bool DebugEnabled() {\n\treturn DebugModeEnabled;\n}'
        new_dbg_en = (
            'bool DebugEnabled() {\n'
            '\tconst auto lv = ::TeleStream::TeleStreamRuntime::instance().hub().get_log_level();\n'
            '\treturn (DebugModeEnabled) || (lv == "TRACE");\n'
            '}'
        )
        if old_dbg_en in ltxt:
            ltxt = ltxt.replace(old_dbg_en, new_dbg_en, 1)
            print('[OK] Enabled Release DEBUG_LOG + MTP_LOG routing into unified Somethinggram.log (respects log_level)')

        logs_cpp.write_text(ltxt, encoding='utf-8')
        print('[OK] Wired Unified Centralized TSB-Style Logger into Telegram/SourceFiles/logs.cpp')

    # Hardcoded "Telegram Desktop" in left hamburger menu footer (window_main_menu.cpp)
    wmm_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'window' / 'window_main_menu.cpp'
    if wmm_cpp.exists():
        wtxt = wmm_cpp.read_text(encoding='utf-8')
        if 'u"Telegram Desktop"_q' in wtxt:
            wtxt = wtxt.replace('u"Telegram Desktop"_q', 'u"Somethinggram"_q')
            wmm_cpp.write_text(wtxt, encoding='utf-8')
            print('[OK] Renamed hardcoded footer u"Telegram Desktop"_q -> u"Somethinggram"_q in window_main_menu.cpp')

    # Runtime cloud langpack post-filter (lang/lang_instance.cpp) so server strings never restore "Telegram Desktop"
    li_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'lang' / 'lang_instance.cpp'
    if li_cpp.exists():
        litxt = li_cpp.read_text(encoding='utf-8')
        if 'TSB_CLOUD_LANGPACK_BRAND_FILTER' not in litxt:
            old_av = (
                'void Instance::applyValue(const QByteArray &key, const QByteArray &value) {\n'
                '\t_nonDefaultValues[key] = value;\n'
                '\tParseKeyValue(key, value, [&]('
            )
            new_av = (
                'void Instance::applyValue(const QByteArray &key, const QByteArray &value) {\n'
                '\t// [TSB_CLOUD_LANGPACK_BRAND_FILTER] Prevent Telegram cloud langpack from overwriting Somethinggram branding\n'
                '\tauto filteredValue = value;\n'
                '\tif (filteredValue.contains("Telegram Desktop")) {\n'
                '\t\tfilteredValue.replace("Telegram Desktop", "Somethinggram");\n'
                '\t}\n'
                '\t_nonDefaultValues[key] = filteredValue;\n'
                '\tParseKeyValue(key, filteredValue, [&]('
            )
            assert old_av in litxt, 'Missing applyValue anchor in lang_instance.cpp'
            litxt = litxt.replace(old_av, new_av, 1)
            li_cpp.write_text(litxt, encoding='utf-8')
            print('[OK] Wired runtime cloud langpack brand filter into lang/lang_instance.cpp')

    ver_h = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'core' / 'version.h'
    vtxt = ver_h.read_text(encoding='utf-8')
    vtxt = vtxt.replace('AppNameOld = "Telegram Win (Unofficial)"_cs;', 'AppNameOld = "Somethinggram Win (Unofficial)"_cs;')
    vtxt = vtxt.replace('AppName = "Telegram Desktop"_cs;', 'AppName = "Somethinggram"_cs;')
    vtxt = vtxt.replace('AppFile = "Telegram"_cs;', 'AppFile = "Somethinggram"_cs;')
    ver_h.write_text(vtxt, encoding='utf-8')
    print('[OK] Renamed AppName/AppFile -> Somethinggram in core/version.h')

    win_rc = tdesktop_dir / 'Telegram' / 'Resources' / 'winrc' / 'Telegram.rc'
    if win_rc.exists():
        rtxt = win_rc.read_text(encoding='utf-8', errors='replace')
        rtxt = rtxt.replace('"Telegram FZ-LLC"', '"Somethinggram"')
        rtxt = rtxt.replace('"Telegram Desktop"', '"Somethinggram"')
        win_rc.write_text(rtxt, encoding='utf-8')
        print('[OK] Renamed Win32 VERSIONINFO -> Somethinggram in Telegram.rc')

    lang_file = tdesktop_dir / 'Telegram' / 'Resources' / 'langs' / 'lang.strings'
    if lang_file.exists():
        lines = lang_file.read_text(encoding='utf-8').splitlines(keepends=True)
        replaced_cnt = 0
        pat = _re.compile(r'^("[^"]+"\s*=\s*")(.*)(";\s*)$')
        out_lines = []
        for ln in lines:
            m = pat.match(ln)
            if m and 'Telegram' in m.group(2):
                val = m.group(2)
                val = val.replace('Telegram Desktop', 'Somethinggram')
                val = _re.sub(r'(?<!//)(?<!@)\bTelegram\b(?!\.org)', 'Somethinggram', val)
                if val != m.group(2):
                    replaced_cnt += 1
                out_lines.append(m.group(1) + val + m.group(3))
            else:
                out_lines.append(ln)
        lang_file.write_text(''.join(out_lines), encoding='utf-8')
        print(f'[OK] Renamed {replaced_cnt} UI strings Telegram -> Somethinggram in lang.strings')


def patch_v573_split_nic_and_diagnostics(tdesktop_dir: pathlib.Path) -> None:
    """v5.7.3 (#112, #113, #114): Per-direction Split-NIC MTProto routing + [NAV]/[RPC] diagnostics."""
    # 1. mtproto/session_private.cpp — True Per-Direction Split-NIC MTProto Routing (#112)
    sp_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'mtproto' / 'session_private.cpp'
    if sp_cpp.exists():
        sptxt = sp_cpp.read_text(encoding='utf-8')
        if 'TSB_SPLIT_NIC_MTPROTO_ROUTING' not in sptxt:
            sp_inc = '#include "mtproto/session_private.h"'
            sp_create = (
                'AbstractConnection::Create(\n'
                '\t\t\t_instance,\n'
                '\t\t\tprotocol,\n'
                '\t\t\tthread(),\n'
                '\t\t\tprotocolSecret,\n'
                '\t\t\t_options->proxy)'
            )
            assert sp_inc in sptxt and sp_create in sptxt, 'Missing AbstractConnection::Create anchor in mtproto/session_private.cpp'
            if True:
                sptxt = sptxt.replace(
                    sp_inc,
                    sp_inc + '\n#include "mtproto/facade.h"\n#include "telestream/tsb_runtime.hpp"',
                    1)
                replacement = (
                    'AbstractConnection::Create(\n'
                    '\t\t_instance,\n'
                    '\t\tprotocol,\n'
                    '\t\tthread(),\n'
                    '\t\tprotocolSecret,\n'
                    '\t\t[&]() -> MTP::ProxyData {\n'
                    '\t\t\t// TSB_SPLIT_NIC_MTPROTO_ROUTING: route upload vs download DCs through dedicated Split-NIC SOCKS5 relays\n'
                    '\t\t\tauto &rt = ::TeleStream::TeleStreamRuntime::instance();\n'
                    '\t\t\tif (MTP::isUploadDcId(_shiftedDcId)) {\n'
                    '\t\t\t\tif (const uint16_t upPort = rt.uploadAdapterProxyPort(); upPort != 0) {\n'
                    '\t\t\t\t\tMTP::ProxyData p;\n'
                    '\t\t\t\t\tp.type = MTP::ProxyData::Type::Socks5;\n'
                    '\t\t\t\t\tp.host = u"127.0.0.1"_q;\n'
                    '\t\t\t\t\tp.port = static_cast<uint32>(upPort);\n'
                    '\t\t\t\t\trt.hub().log_module("INFO", "ADAPTER",\n'
                    '\t\t\t\t\t\t"MTProto UPLOAD session shiftedDcId=" + std::to_string(_shiftedDcId)\n'
                    '\t\t\t\t\t\t+ " -> 127.0.0.1:" + std::to_string(upPort) + " (" + rt.uploadAdapterName() + ")");\n'
                    '\t\t\t\t\treturn p;\n'
                    '\t\t\t\t}\n'
                    '\t\t\t} else if (MTP::isDownloadDcId(_shiftedDcId) || MTP::isMediaClusterDcId(_shiftedDcId)) {\n'
                    '\t\t\t\tif (const uint16_t dlPort = rt.downloadAdapterProxyPort(); dlPort != 0) {\n'
                    '\t\t\t\t\tMTP::ProxyData p;\n'
                    '\t\t\t\t\tp.type = MTP::ProxyData::Type::Socks5;\n'
                    '\t\t\t\t\tp.host = u"127.0.0.1"_q;\n'
                    '\t\t\t\t\tp.port = static_cast<uint32>(dlPort);\n'
                    '\t\t\t\t\trt.hub().log_module("INFO", "ADAPTER",\n'
                    '\t\t\t\t\t\t"MTProto DOWNLOAD session shiftedDcId=" + std::to_string(_shiftedDcId)\n'
                    '\t\t\t\t\t\t+ " -> 127.0.0.1:" + std::to_string(dlPort) + " (" + rt.downloadAdapterName() + ")");\n'
                    '\t\t\t\t\treturn p;\n'
                    '\t\t\t\t}\n'
                    '\t\t\t}\n'
                    '\t\t\trt.hub().log_module("DEBUG", "ADAPTER",\n'
                    '\t\t\t\t"MTProto GENERIC session shiftedDcId=" + std::to_string(_shiftedDcId)\n'
                    '\t\t\t\t+ " -> proxy=" + _options->proxy.host.toUtf8().toStdString()\n'
                    '\t\t\t\t+ ":" + std::to_string(_options->proxy.port));\n'
                    '\t\t\treturn _options->proxy;\n'
                    '\t\t}())'
                )
                sptxt = sptxt.replace(sp_create, replacement, 1)
                sp_cpp.write_text(sptxt, encoding='utf-8')
                print('[OK] Wired per-direction Split-NIC MTProto routing into mtproto/session_private.cpp')
            else:
                print('[WARN] Could not find AbstractConnection::Create anchor in mtproto/session_private.cpp')

    # 2. history/history_widget.cpp — Fix #113 ("Message does not exist") + deep [NAV] diagnostics (#114)
    hw_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'history' / 'history_widget.cpp'
    if hw_cpp.exists():
        hwtxt = hw_cpp.read_text(encoding='utf-8')
        if 'TSB_NAV_MSG_NOT_FOUND_FIX' not in hwtxt:
            hw_inc = '#include "history/history_widget.h"'
            hw_block = (
                '\t\tconst auto item = getItemFromHistoryOrMigrated(_showAtMsgId);\n'
                '\t\tconst auto itemTop = _list->itemTop(item);\n'
                '\t\tif (itemTop < 0) {\n'
                '\t\t\tif (_showAtMsgParams.silentMissingMessage) {\n'
                '\t\t\t\tconst auto id = _showAtMsgId;\n'
                '\t\t\t\tif (const auto view = closestLoadedView(id)) {\n'
                '\t\t\t\t\treturn itemTopForHighlight(view);\n'
                '\t\t\t\t}\n'
                '\t\t\t} else {\n'
                '\t\t\t\tcontroller()->showToast(\n'
                '\t\t\t\t\ttr::lng_message_not_found(tr::now));\n'
                '\t\t\t}\n'
                '\t\t\tsetMsgId(ShowAtUnreadMsgId);\n'
                '\t\t\treturn countInitialScrollTop();\n'
                '\t\t}'
            )
            assert hw_inc in hwtxt and hw_block in hwtxt, 'Missing countInitialScrollTop anchor in history/history_widget.cpp'
            if '#include "telestream/tsb_runtime.hpp"' not in hwtxt:
                hwtxt = hwtxt.replace(hw_inc, hw_inc + '\n#include "telestream/tsb_runtime.hpp"', 1)
            new_hw_block = (
                '\t\t// TSB_NAV_MSG_NOT_FOUND_FIX: resolve grouped album leaders & closestLoadedView cleanly so searched messages never show false "Message does not exist"\n'
                '\t\tconst auto item = getItemFromHistoryOrMigrated(_showAtMsgId);\n'
                '\t\tconst auto itemTop = _list->itemTop(item);\n'
                '\t\tif (itemTop < 0) {\n'
                '\t\t\t// 1) Check if target item belongs to a grouped media album whose leader IS rendered in _list\n'
                '\t\t\tif (item) {\n'
                '\t\t\t\tif (const auto group = session().data().groups().find(item)) {\n'
                '\t\t\t\t\tif (!group->items.empty()) {\n'
                '\t\t\t\t\t\tconst auto leader = group->items.front();\n'
                '\t\t\t\t\t\tif (const auto leaderView = leader->mainView()) {\n'
                '\t\t\t\t\t\t\tif (_list->itemTop(leaderView) >= 0) {\n'
                '\t\t\t\t\t\t\t\t::TeleStream::TeleStreamRuntime::instance().hub().log_module(\n'
                '\t\t\t\t\t\t\t\t\t"INFO", "NAV",\n'
                '\t\t\t\t\t\t\t\t\t"Resolved grouped message via album leader: peerId=" + std::to_string(_peer ? _peer->id.value : 0)\n'
                '\t\t\t\t\t\t\t\t\t+ " targetMsgId=" + std::to_string(_showAtMsgId.bare)\n'
                '\t\t\t\t\t\t\t\t\t+ " leaderMsgId=" + std::to_string(leader->id.bare));\n'
                '\t\t\t\t\t\t\t\treturn itemTopForHighlight(leaderView);\n'
                '\t\t\t\t\t\t\t}\n'
                '\t\t\t\t\t\t}\n'
                '\t\t\t\t\t}\n'
                '\t\t\t\t}\n'
                '\t\t\t}\n'
                '\t\t\t// 2) Always fall back to closestLoadedView in the loaded slice without firing spurious lng_message_not_found toast\n'
                '\t\t\tif (const auto view = closestLoadedView(_showAtMsgId)) {\n'
                '\t\t\t\t::TeleStream::TeleStreamRuntime::instance().hub().log_module(\n'
                '\t\t\t\t\t"INFO", "NAV",\n'
                '\t\t\t\t\t"Resolved missing itemTop via closestLoadedView: peerId=" + std::to_string(_peer ? _peer->id.value : 0)\n'
                '\t\t\t\t\t+ " peerName=\'" + (_peer ? _peer->name().toUtf8().toStdString() : std::string("null"))\n'
                '\t\t\t\t\t+ "\' targetMsgId=" + std::to_string(_showAtMsgId.bare)\n'
                '\t\t\t\t\t+ " resolvedMsgId=" + std::to_string(view->data()->id.bare)\n'
                '\t\t\t\t\t+ " itemInCache=" + (item ? "true" : "false"));\n'
                '\t\t\t\treturn itemTopForHighlight(view);\n'
                '\t\t\t}\n'
                '\t\t\t// 3) Neither album leader nor loaded slice view exists: log full diagnostics & jump cleanly without broken toast\n'
                '\t\t\t::TeleStream::TeleStreamRuntime::instance().hub().log_module(\n'
                '\t\t\t\t"WARN", "NAV",\n'
                '\t\t\t\t"Target message not rendered in slice (suppressed false toast): peerId=" + std::to_string(_peer ? _peer->id.value : 0)\n'
                '\t\t\t\t+ " peerName=\'" + (_peer ? _peer->name().toUtf8().toStdString() : std::string("null"))\n'
                '\t\t\t\t+ "\' isChannel=" + ((_peer && _peer->isChannel()) ? "true" : "false")\n'
                '\t\t\t\t+ " hasMigrated=" + (_migrated ? "true" : "false")\n'
                '\t\t\t\t+ " showAtMsgId=" + std::to_string(_showAtMsgId.bare)\n'
                '\t\t\t\t+ " itemInCache=" + (item ? "true" : "false")\n'
                '\t\t\t\t+ " blocks=" + std::to_string(_history ? _history->blocks.size() : 0));\n'
                '\t\t\tsetMsgId(ShowAtUnreadMsgId);\n'
                '\t\t\treturn countInitialScrollTop();\n'
                '\t\t}'
            )
            hwtxt = hwtxt.replace(hw_block, new_hw_block, 1)
            hw_cpp.write_text(hwtxt, encoding='utf-8')
            print('[OK] Wired Fix #113 (group leader + closestLoadedView + [NAV] diagnostics) into history/history_widget.cpp')

    # 3. mtproto/mtp_instance.cpp — [RPC] structured error diagnostics (#114)
    mtp_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'mtproto' / 'mtp_instance.cpp'
    if mtp_cpp.exists():
        mtxt = mtp_cpp.read_text(encoding='utf-8')
        if 'TSB_RPC_ERROR_DIAG' not in mtxt:
            m_inc = '#include "mtproto/mtp_instance.h"'
            m_log = '\tLOG(("RPC Error: request %1 got fail with code %2, error %3%4").arg('
            assert m_inc in mtxt and m_log in mtxt, 'Missing RPC Error anchor in mtproto/mtp_instance.cpp'
            if True:
                if '#include "telestream/tsb_runtime.hpp"' not in mtxt:
                    mtxt = mtxt.replace(m_inc, m_inc + '\n#include "telestream/tsb_runtime.hpp"', 1)
                rpc_diag = (
                    '\t// TSB_RPC_ERROR_DIAG: mirror structured RPC errors with DC & description to Somethinggram [RPC] log channel\n'
                    '\t::TeleStream::TeleStreamRuntime::instance().hub().log_module(\n'
                    '\t\t"WARN", "RPC",\n'
                    '\t\t"RPC Error reqId=" + std::to_string(response.requestId)\n'
                    '\t\t+ " dc=" + std::to_string(queryRequestByDc(response.requestId).value_or(0))\n'
                    '\t\t+ " code=" + std::to_string(error.code())\n'
                    '\t\t+ " type=" + error.type().toUtf8().toStdString()\n'
                    '\t\t+ " desc=\'" + error.description().toUtf8().toStdString() + "\'"\n'
                    '\t\t+ " hasFail=" + (onFail ? "true" : "false"));\n'
                    + m_log
                )
                mtxt = mtxt.replace(m_log, rpc_diag, 1)
                sc_anc = 'void Instance::Private::onStateChange(ShiftedDcId dcWithShift, int32 state) {'
                if sc_anc in mtxt:
                    mtxt = mtxt.replace(
                        sc_anc,
                        sc_anc + '\n\t::TeleStream::TeleStreamRuntime::instance().hub().log_module("DEBUG", "MTPROTO", "DC state change shiftedDcId=" + std::to_string(dcWithShift) + " state=" + std::to_string(state));',
                        1,
                    )
                mtp_cpp.write_text(mtxt, encoding='utf-8')
                print('[OK] Wired [RPC] structured diagnostics into mtproto/mtp_instance.cpp')

    # 4. history/view/history_view_message.cpp — allow RichPage tables to reflow to full width
    #    when UnlimitedMessageWidth is active (scoped to Special Messages dock only)
    hvm_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'history' / 'view' / 'history_view_message.cpp'
    if hvm_cpp.exists():
        htxt = hvm_cpp.read_text(encoding='utf-8')
        if 'SG_RICHPAGE_UNLIMITED_WIDTH' not in htxt:
            old_geom = (
                '\taccumulate_min(contentWidth, maxWidth());\n'
                '\taccumulate_min(contentWidth, int(_bubbleWidthLimit));\n'
                '\tif (mediaWidth < contentWidth) {\n'
                '\t\tconst auto textualWidth = bubbleTextualWidth();\n'
                '\t\tif (mediaWidth < textualWidth\n'
                '\t\t\t&& (!media || !media->enforceBubbleWidth())) {\n'
                '\t\t\taccumulate_min(contentWidth, textualWidth);\n'
                '\t\t} else {\n'
                '\t\t\tcontentWidth = mediaWidth;\n'
                '\t\t}\n'
                '\t} else if (!mediaDisplayed) {\n'
                '\t\tconst auto appearing = Get<TextAppearing>();\n'
                '\t\tconst auto use = (appearing && appearing->use)\n'
                '\t\t\t? appearing->shownWidth\n'
                '\t\t\t: textRealWidth();\n'
                '\t\tif (use > 0) {\n'
                '\t\t\tconst auto shrunk = std::max(\n'
                '\t\t\t\tuse + st::msgPadding.left() + st::msgPadding.right(),\n'
                '\t\t\t\tint(_nonTextMaxWidth));\n'
                '\t\t\taccumulate_min(contentWidth, shrunk);\n'
                '\t\t}\n'
                '\t}'
            )
            new_geom = (
                '\t// SG_RICHPAGE_UNLIMITED_WIDTH: honor full available width for RichPage bubbles when UnlimitedMessageWidth is active\n'
                '\tconst auto sgUnlimited = (_bubbleWidthLimit == 0x3FFFFFF);\n'
                '\tif (!sgUnlimited) {\n'
                '\t\taccumulate_min(contentWidth, maxWidth());\n'
                '\t}\n'
                '\taccumulate_min(contentWidth, int(_bubbleWidthLimit));\n'
                '\tif (mediaWidth < contentWidth) {\n'
                '\t\tconst auto textualWidth = bubbleTextualWidth();\n'
                '\t\tif (mediaWidth < textualWidth\n'
                '\t\t\t&& (!media || !media->enforceBubbleWidth())) {\n'
                '\t\t\tif (!sgUnlimited) {\n'
                '\t\t\t\taccumulate_min(contentWidth, textualWidth);\n'
                '\t\t\t}\n'
                '\t\t} else {\n'
                '\t\t\tcontentWidth = mediaWidth;\n'
                '\t\t}\n'
                '\t} else if (!mediaDisplayed && !(sgUnlimited && hasRichPage())) {\n'
                '\t\tconst auto appearing = Get<TextAppearing>();\n'
                '\t\tconst auto use = (appearing && appearing->use)\n'
                '\t\t\t? appearing->shownWidth\n'
                '\t\t\t: textRealWidth();\n'
                '\t\tif (use > 0) {\n'
                '\t\t\tconst auto shrunk = std::max(\n'
                '\t\t\t\tuse + st::msgPadding.left() + st::msgPadding.right(),\n'
                '\t\t\t\tint(_nonTextMaxWidth));\n'
                '\t\t\taccumulate_min(contentWidth, shrunk);\n'
                '\t\t}\n'
                '\t}'
            )
            old_resize = (
                '\taccumulate_min(contentWidth, maxWidth());\n'
                '\t_bubbleWidthLimit = (UnlimitedMessageWidth.value() && !mediaDisplayed)\n'
                '\t\t? 0x3FFFFFF\n'
                '\t\t: std::max({\n'
                '\t\t\tst::msgMaxWidth,\n'
                '\t\t\tmonospaceMaxWidth(),\n'
                '\t\t\tmediaDisplayed ? media->bubbleWidthLimit() : 0,\n'
                '\t\t});\n'
                '\taccumulate_min(contentWidth, int(_bubbleWidthLimit));'
            )
            new_resize = (
                '\tconst auto sgUnlimited = (UnlimitedMessageWidth.value() && !mediaDisplayed);\n'
                '\tif (!sgUnlimited) {\n'
                '\t\taccumulate_min(contentWidth, maxWidth());\n'
                '\t}\n'
                '\t_bubbleWidthLimit = sgUnlimited\n'
                '\t\t? 0x3FFFFFF\n'
                '\t\t: std::max({\n'
                '\t\t\tst::msgMaxWidth,\n'
                '\t\t\tmonospaceMaxWidth(),\n'
                '\t\t\tmediaDisplayed ? media->bubbleWidthLimit() : 0,\n'
                '\t\t});\n'
                '\taccumulate_min(contentWidth, int(_bubbleWidthLimit));'
            )
            old_probe = (
                '\tif (!mediaDisplayed && bubble && hasVisibleText()) {\n'
                '\t\tconst auto probeTextWidth = bubbleTextWidth(contentWidth);\n'
                '\t\t[[maybe_unused]] const auto probe = textHeightFor(probeTextWidth);\n'
                '\t\tif (hasRichPage() || !Get<TextAppearing>()) {'
            )
            new_probe = (
                '\tif (!mediaDisplayed && bubble && hasVisibleText()) {\n'
                '\t\tconst auto probeTextWidth = bubbleTextWidth(contentWidth);\n'
                '\t\t[[maybe_unused]] const auto probe = textHeightFor(probeTextWidth);\n'
                '\t\tif (!(sgUnlimited && hasRichPage()) && (hasRichPage() || !Get<TextAppearing>())) {'
            )
            assert old_geom in htxt and old_resize in htxt and old_probe in htxt, 'Missing RichPage width anchors in history_view_message.cpp'
            htxt = htxt.replace(old_geom, new_geom, 1).replace(old_resize, new_resize, 1).replace(old_probe, new_probe, 1)
            hvm_cpp.write_text(htxt, encoding='utf-8')
            print('[OK] Wired SG_RICHPAGE_UNLIMITED_WIDTH reflow into history/view/history_view_message.cpp')


    # 5. boxes/connection_box.cpp — Routed NIC System label + Upload/Download adapter selectors + Live Speed Graph (#112)
    cb_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'boxes' / 'connection_box.cpp'
    if cb_cpp.exists():
        cbtxt = cb_cpp.read_text(encoding='utf-8')
        if 'TSB_PROXIES_BOX_ROUTED_NIC' not in cbtxt:
            cb_inc = '#include "boxes/connection_box.h"'
            cb_radio = (
                '\tinner->add(\n'
                '\t\tobject_ptr<Ui::Radioenum<ProxyData::Settings>>(\n'
                '\t\t\tinner,\n'
                '\t\t\t_proxySettings,\n'
                '\t\t\tProxyData::Settings::Enabled,\n'
                '\t\t\ttr::lng_proxy_use_custom(tr::now)),\n'
                '\t\tst::proxyUsePadding);'
            )
            cb_about = '\t_about = inner->add('
            assert cb_inc in cbtxt and cb_radio in cbtxt and cb_about in cbtxt, 'Missing anchors in boxes/connection_box.cpp'
            cbtxt = cbtxt.replace(
                cb_inc,
                cb_inc + '\n// [TSB_PROXIES_BOX_ROUTED_NIC]\n#include "settings/sections/settings_telestream.h"',
                1,
            )
            cb_radio_new = (
                '\tconst auto tsbRoutedRadio = inner->add(\n'
                '\t\tobject_ptr<Ui::Radioenum<ProxyData::Settings>>(\n'
                '\t\t\tinner,\n'
                '\t\t\t_proxySettings,\n'
                '\t\t\tProxyData::Settings::Enabled,\n'
                '\t\t\tSettings::IsSomethinggramSplitNicActive()\n'
                '\t\t\t\t? u"Use Routed NIC System (Split-NIC Active)"_q\n'
                '\t\t\t\t: tr::lng_proxy_use_custom(tr::now)),\n'
                '\t\tst::proxyUsePadding);'
            )
            cbtxt = cbtxt.replace(cb_radio, cb_radio_new, 1)
            cb_about_new = (
                '\tSettings::AddSomethinggramRoutedNicSection(inner, uiShow(), [=] {\n'
                '\t\tif (tsbRoutedRadio) {\n'
                '\t\t\ttsbRoutedRadio->setText(\n'
                '\t\t\t\tSettings::IsSomethinggramSplitNicActive()\n'
                '\t\t\t\t\t? u"Use Routed NIC System (Split-NIC Active)"_q\n'
                '\t\t\t\t\t: tr::lng_proxy_use_custom(tr::now));\n'
                '\t\t}\n'
                '\t});\n'
                + cb_about
            )
            cbtxt = cbtxt.replace(cb_about, cb_about_new, 1)
            cb_dims = (
                '\tinner->resizeToWidth(st::boxWideWidth);\n'
                '\n'
                '\tinner->heightValue(\n'
                '\t) | rpl::map([=](int height) {\n'
                '\t\treturn std::min(\n'
                '\t\t\tstd::max(height, _about->y()\n'
                '\t\t\t\t+ _about->height()\n'
                '\t\t\t\t+ 3 * rowHeight()),\n'
                '\t\t\tst::boxMaxListHeight);\n'
                '\t}) | rpl::distinct_until_changed(\n'
                '\t) | rpl::on_next([=](int height) {\n'
                '\t\tsetDimensions(st::boxWideWidth, height);\n'
                '\t}, inner->lifetime());'
            )
            assert cb_dims in cbtxt, 'Missing setDimensions anchor in boxes/connection_box.cpp'
            cbtxt = cbtxt.replace(
                cb_dims,
                '\tSettings::SetupSomethinggramResizableProxiesBox(this, inner, _about, rowHeight(), [=](int w, int h) { setDimensions(w, h); });',
                1,
            )
            cb_cpp.write_text(cbtxt, encoding='utf-8')
            print('[OK] Wired Routed NIC System label, adapter selectors, live speed graph & resizable persistence into boxes/connection_box.cpp')

    # 6. Telegram/SourceFiles/window/window_session_controller.cpp — Intercept upstream video playback into internal libmpv player (#108)
    wsc_cpp = tdesktop_dir / 'Telegram' / 'SourceFiles' / 'window' / 'window_session_controller.cpp'
    if wsc_cpp.exists():
        wsctxt = wsc_cpp.read_text(encoding='utf-8')
        if 'TSB_MPV_INTERCEPT' not in wsctxt:
            wsc_inc = '#include "window/window_session_controller.h"'
            wsc_anchor = '\t} else if (showInMediaView) {'
            assert wsc_inc in wsctxt and wsc_anchor in wsctxt, 'Missing anchors in window/window_session_controller.cpp'
            wsctxt = wsctxt.replace(
                wsc_inc,
                wsc_inc + '\n// [TSB_MPV_INTERCEPT]\n#include "settings/sections/sg_media_player_window.h"\n#include "settings/sections/tsb_ui_widgets.h"\n#include "telestream/tsb_runtime.hpp"',
                1,
            )
            wsc_inject = (
                wsc_anchor + '\n'
                '\t\t// [TSB_MPV_INTERCEPT] Route videos to Somethinggram internal libmpv player when enabled\n'
                '\t\tif (document->isVideoFile()\n'
                '\t\t\t&& !document->isGifv()\n'
                '\t\t\t&& !document->isVideoMessage()\n'
                '\t\t\t&& !document->isTheme()\n'
                '\t\t\t&& TeleStream::TeleStreamRuntime::instance().config().get_runtime().mpv_internal_player_enabled\n'
                '\t\t\t&& Settings::SgMpvPlayer::probeLibraryAvailable()) {\n'
                '\t\t\tconst auto localPath = document->filepath();\n'
                '\t\t\tconst auto streamUrl = !localPath.isEmpty()\n'
                '\t\t\t\t? localPath\n'
                '\t\t\t\t: Settings::RegisterCloudStreamUrl(document, message.id);\n'
                '\t\t\tif (!streamUrl.isEmpty()) {\n'
                '\t\t\t\tconst auto histItem = session().data().message(message.id);\n'
                '\t\t\t\tconst auto caption = histItem ? histItem->originalText().text.toUtf8().toStdString() : std::string();\n'
                '\t\t\t\tconst auto cleanTitle = TeleStream::TeleStreamRuntime::sanitizePlaylistDisplayName(\n'
                '\t\t\t\t\tcaption, document->filename().toUtf8().toStdString());\n'
                '\t\t\t\tconst auto title = cleanTitle.empty()\n'
                '\t\t\t\t\t? u"Telegram Video"_q\n'
                '\t\t\t\t\t: QString::fromUtf8(cleanTitle.data(), int(cleanTitle.size()));\n'
                '\t\t\t\tTeleStream::TeleStreamRuntime::instance().hub().log_module(\n'
                '\t\t\t\t\t"INFO", "MPV", "Intercepted video playback -> internal libmpv player: " + title.toUtf8().toStdString());\n'
                '\t\t\t\tSettings::OpenMediaInInternalPlayer(streamUrl, title);\n'
                '\t\t\t\tif (opened) { opened(); }\n'
                '\t\t\t\treturn;\n'
                '\t\t\t}\n'
                '\t\t}'
            )
            wsctxt = wsctxt.replace(wsc_anchor, wsc_inject, 1)
            wsc_cpp.write_text(wsctxt, encoding='utf-8')
            print('[OK] Wired TSB_MPV_INTERCEPT into window/window_session_controller.cpp')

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
    patch_tsb_native_hooks(td)
    patch_v573_split_nic_and_diagnostics(td)
    patch_unified_logging_and_brand(td)
    return 0


if __name__ == '__main__':
    sys.exit(main())
