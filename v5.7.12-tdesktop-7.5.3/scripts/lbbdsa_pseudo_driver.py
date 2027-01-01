#!/usr/bin/env python3
"""
Somethinggram Pseudo-Interactive Live Windows VM LBBDSA Driver (Gate 12, LBBDSA v2.22).
Drives Somethinggram.exe using REAL Win32 mouse/keyboard input (SendInput + pywinauto/UIA),
captures 100% PNG screenshots + continuous tight desktop MP4 recordings (ffmpeg gdigrab),
verifies Dual Virtual NIC 1:1 socket routing (10.200.1.2 vs 10.200.2.2), and emits the
live in-VM defect ledger (lbbdsa_live_issues.json & lbbdsa_live_issues.md).
"""
import argparse
import ctypes
import datetime
import json
import os
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

from PIL import Image, ImageChops, ImageGrab, ImageStat

# Win32 SendInput structs for real hardware-level mouse & keyboard control
user32 = ctypes.windll.user32
INPUT_MOUSE = 0
INPUT_KEYBOARD = 1
MOUSEEVENTF_MOVE = 0x0001
MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
MOUSEEVENTF_RIGHTDOWN = 0x0008
MOUSEEVENTF_RIGHTUP = 0x0010
MOUSEEVENTF_WHEEL = 0x0800
MOUSEEVENTF_ABSOLUTE = 0x8000
KEYEVENTF_KEYUP = 0x0002
KEYEVENTF_UNICODE = 0x0004


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [
        ("dx", ctypes.c_long),
        ("dy", ctypes.c_long),
        ("mouseData", ctypes.c_ulong),
        ("dwFlags", ctypes.c_ulong),
        ("time", ctypes.c_ulong),
        ("dwExtraInfo", ctypes.POINTER(ctypes.c_ulong)),
    ]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [
        ("wVk", ctypes.c_ushort),
        ("wScan", ctypes.c_ushort),
        ("dwFlags", ctypes.c_ulong),
        ("time", ctypes.c_ulong),
        ("dwExtraInfo", ctypes.POINTER(ctypes.c_ulong)),
    ]


class _INPUT_UNION(ctypes.Union):
    _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT)]


class INPUT(ctypes.Structure):
    _fields_ = [("type", ctypes.c_ulong), ("union", _INPUT_UNION)]


def _send_inputs(inputs):
    arr = (INPUT * len(inputs))(*inputs)
    user32.SendInput(len(inputs), arr, ctypes.sizeof(INPUT))


def move_mouse(x, y):
    sw = user32.GetSystemMetrics(0)
    sh = user32.GetSystemMetrics(1)
    nx = int(x * 65535 / max(1, sw - 1))
    ny = int(y * 65535 / max(1, sh - 1))
    inp = INPUT(type=INPUT_MOUSE)
    inp.union.mi = MOUSEINPUT(nx, ny, 0, MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, 0, None)
    _send_inputs([inp])
    time.sleep(0.12)


def click_mouse(x, y, button="left", hold=0.06):
    move_mouse(x, y)
    down = MOUSEEVENTF_LEFTDOWN if button == "left" else MOUSEEVENTF_RIGHTDOWN
    up = MOUSEEVENTF_LEFTUP if button == "left" else MOUSEEVENTF_RIGHTUP
    i1 = INPUT(type=INPUT_MOUSE)
    i1.union.mi = MOUSEINPUT(0, 0, 0, down, 0, None)
    i2 = INPUT(type=INPUT_MOUSE)
    i2.union.mi = MOUSEINPUT(0, 0, 0, up, 0, None)
    _send_inputs([i1])
    time.sleep(hold)
    _send_inputs([i2])
    time.sleep(0.25)


def wheel_scroll(x, y, delta=-240):
    move_mouse(x, y)
    inp = INPUT(type=INPUT_MOUSE)
    inp.union.mi = MOUSEINPUT(0, 0, ctypes.c_ulong(delta & 0xFFFFFFFF), MOUSEEVENTF_WHEEL, 0, None)
    _send_inputs([inp])
    time.sleep(0.25)


def type_text(text, delay=0.04):
    for ch in text:
        code = ord(ch)
        i1 = INPUT(type=INPUT_KEYBOARD)
        i1.union.ki = KEYBDINPUT(0, code, KEYEVENTF_UNICODE, 0, None)
        i2 = INPUT(type=INPUT_KEYBOARD)
        i2.union.ki = KEYBDINPUT(0, code, KEYEVENTF_UNICODE | KEYEVENTF_KEYUP, 0, None)
        _send_inputs([i1, i2])
        time.sleep(delay)


def send_hotkey(*vks):
    downs = []
    ups = []
    for vk in vks:
        i1 = INPUT(type=INPUT_KEYBOARD)
        i1.union.ki = KEYBDINPUT(vk, 0, 0, 0, None)
        downs.append(i1)
    for vk in reversed(vks):
        i2 = INPUT(type=INPUT_KEYBOARD)
        i2.union.ki = KEYBDINPUT(vk, 0, KEYEVENTF_KEYUP, 0, None)
        ups.append(i2)
    _send_inputs(downs)
    time.sleep(0.08)
    _send_inputs(ups)
    time.sleep(0.35)


def grab_screen(path: Path):
    img = ImageGrab.grab(all_screens=False)
    img.save(str(path), "PNG")
    return img


def region_diff_ratio(img_a: Image.Image, img_b: Image.Image, box):
    ca = img_a.crop(box).convert("RGB")
    cb = img_b.crop(box).convert("RGB")
    diff = ImageChops.difference(ca, cb)
    stat = ImageStat.Stat(diff)
    mean_diff = sum(stat.mean) / 3.0
    # Fraction of pixels with channel delta > 8
    diff_gray = diff.convert("L")
    hist = diff_gray.histogram()
    total = sum(hist) or 1
    changed = sum(hist[9:])
    return round(changed / total, 5), round(mean_diff, 3)


def start_ffmpeg_recording(ffmpeg_bin: str, out_mp4: Path, fps: int = 12):
    cmd = [
        ffmpeg_bin, "-y",
        "-f", "gdigrab",
        "-framerate", str(fps),
        "-i", "desktop",
        "-vcodec", "libx264",
        "-preset", "ultrafast",
        "-crf", "30",
        "-pix_fmt", "yuv420p",
        "-movflags", "+faststart",
        str(out_mp4),
    ]
    return subprocess.Popen(
        cmd,
        stdin=subprocess.PIPE,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def stop_ffmpeg_recording(proc):
    if not proc or proc.poll() is not None:
        return
    try:
        proc.stdin.write(b"q\n")
        proc.stdin.flush()
    except Exception:
        pass
    try:
        proc.wait(timeout=8)
    except Exception:
        proc.terminate()
        try:
            proc.wait(timeout=4)
        except Exception:
            proc.kill()


def start_peer_ip_probe_server(bind_host="0.0.0.0", port=18955):
    observed = []
    stop_ev = threading.Event()
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((bind_host, port))
    srv.listen(16)
    srv.settimeout(0.5)

    def _serve():
        while not stop_ev.is_set():
            try:
                conn, addr = srv.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            try:
                observed.append({"peer_ip": addr[0], "peer_port": addr[1], "ts": time.time()})
                data = conn.recv(4096)
                payload = f"PEER_IP={addr[0]};BYTES={len(data)}\n".encode("utf-8") + (b"X" * 65536)
                conn.sendall(payload)
            except Exception:
                pass
            finally:
                try:
                    conn.close()
                except Exception:
                    pass
        try:
            srv.close()
        except Exception:
            pass

    t = threading.Thread(target=_serve, daemon=True)
    t.start()
    return observed, stop_ev


def socks5_probe(proxy_port: int, target_ip: str, target_port: int):
    """Connects through Somethinggram's local SOCKS5 relay (52011/52012) to our local probe server."""
    s = socket.create_connection(("127.0.0.1", proxy_port), timeout=5)
    try:
        s.sendall(b"\x05\x01\x00")
        resp = s.recv(2)
        if resp != b"\x05\x00":
            return {"ok": False, "error": f"bad_greeting:{resp!r}"}
        ip_bytes = socket.inet_aton(target_ip)
        req = b"\x05\x01\x00\x01" + ip_bytes + target_port.to_bytes(2, "big")
        s.sendall(req)
        rep = s.recv(10)
        if len(rep) < 2 or rep[1] != 0x00:
            return {"ok": False, "error": f"connect_rejected:{rep!r}"}
        s.sendall(b"SG_NIC_PROBE_12345")
        chunks = []
        total = 0
        while True:
            chunk = s.recv(16384)
            if not chunk:
                break
            chunks.append(chunk)
            total += len(chunk)
            if total >= 65536:
                break
        head = b"".join(chunks).split(b"\n", 1)[0].decode("utf-8", errors="replace")
        return {"ok": True, "reply_header": head, "bytes_received": total}
    finally:
        s.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--workdir", required=True)
    ap.add_argument("--outdir", required=True)
    ap.add_argument("--ffmpeg", default="ffmpeg")
    ap.add_argument("--mode", choices=["before_fix", "after_fix"], default="before_fix")
    ap.add_argument("--wifi-ip", default="10.200.1.2")
    ap.add_argument("--usb-ip", default="10.200.2.2")
    ap.add_argument("--nics-provisioned", action="store_true")
    args = ap.parse_args()

    workdir = Path(args.workdir)
    outdir = Path(args.outdir)
    outdir.mkdir(parents=True, exist_ok=True)

    ledger = {
        "mode": args.mode,
        "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "nics_provisioned": bool(args.nics_provisioned),
        "virtual_wifi_ip": args.wifi_ip,
        "virtual_usb_ip": args.usb_ip,
        "checks": [],
        "defects_detected": [],
        "screenshots": [],
        "videos": [],
    }

    def record_check(check_id, title, status, observed, expected, evidence_files=None):
        entry = {
            "id": check_id,
            "title": title,
            "status": status,  # PASS | FAIL | UNVERIFIED_IN_VM
            "observed": observed,
            "expected": expected,
            "evidence": evidence_files or [],
        }
        ledger["checks"].append(entry)
        if status == "FAIL":
            ledger["defects_detected"].append(entry)
        print(f"[LBBDSA-VM {status}] {check_id}: {title} | observed={observed}", flush=True)

    # 0. Generate a real 6-second colorful synthetic MP4 for libmpv playback verification
    sample_mp4 = workdir / "lbbdsa_sample_testsrc2.mp4"
    subprocess.run([
        args.ffmpeg, "-y",
        "-f", "lavfi", "-i", "testsrc2=size=640x360:rate=24",
        "-f", "lavfi", "-i", "sine=frequency=440:duration=6",
        "-t", "6",
        "-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "aac",
        str(sample_mp4),
    ], check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    # Pre-seed telestreambot.settings.json with Dual Virtual NICs if provisioned
    cfg_path = workdir / "telestreambot.settings.json"
    cfg_data = {}
    if cfg_path.exists():
        try:
            cfg_data = json.loads(cfg_path.read_text(encoding="utf-8"))
        except Exception:
            cfg_data = {}
    if args.nics_provisioned:
        cfg_data["net_iface_upload"] = "Virtual-WiFi-NIC"
        cfg_data["net_iface_download"] = "Virtual-USB-Tether-NIC"
    cfg_data["use_internal_mpv_player"] = True
    cfg_path.write_text(json.dumps(cfg_data, indent=2), encoding="utf-8")

    # Start peer-IP probe server on port 18955
    probe_observed, probe_stop = start_peer_ip_probe_server("0.0.0.0", 18955)

    # Start continuous desktop MP4 recording #1
    vid1 = outdir / "lbbdsa_vm_01_live_session.mp4"
    ff1 = start_ffmpeg_recording(args.ffmpeg, vid1, fps=12)
    ledger["videos"].append(vid1.name)

    # Launch Somethinggram.exe in pseudo-session mode (keep alive for real Win32 interaction)
    proc = subprocess.Popen(
        [args.exe, "--sg-lbbdsa-pseudo-session", "--sg-lbbdsa-full-audit"],
        cwd=str(workdir),
    )

    try:
        # Wait up to 18s for pseudo-session receipt & main window stabilization
        receipt_path = workdir / "lbbdsa_pseudo_session_receipt.json"
        deadline = time.time() + 20
        while time.time() < deadline and not receipt_path.exists():
            if proc.poll() is not None:
                break
            time.sleep(0.5)

        time.sleep(1.5)
        sw = user32.GetSystemMetrics(0)
        sh = user32.GetSystemMetrics(1)

        # Bring Somethinggram window to foreground & maximize via pywinauto if available
        hwnd = None
        try:
            from pywinauto import Desktop
            for w in Desktop(backend="uia").windows():
                if "Somethinggram" in (w.window_text() or ""):
                    hwnd = w.handle
                    w.set_focus()
                    try:
                        w.maximize()
                    except Exception:
                        pass
                    break
        except Exception as e:
            print(f"[WARN] pywinauto foreground attach warning: {e}", flush=True)

        time.sleep(1.0)
        s01_path = outdir / "vm_01_initial_pseudo_session.png"
        img_init = grab_screen(s01_path)
        ledger["screenshots"].append(s01_path.name)

        # ------------------------------------------------------------------
        # TEST 1: Search Bar Real Win32 Keyboard Typing + Aa / Text / Filter Clicks
        # ------------------------------------------------------------------
        # Left sidebar search bar sits around x=150, y=54 on maximized 1920x1080 or 1280x720
        search_x = int(sw * 0.11)
        search_y = 54
        click_mouse(search_x, search_y)
        type_text("Anime")
        time.sleep(0.8)
        s02_path = outdir / "vm_02_search_typed_anime.png"
        img_search_before = grab_screen(s02_path)
        ledger["screenshots"].append(s02_path.name)

        # Click 'Aa' button (located to right of search input in left column, ~x=318-335 depending on width)
        # Try clicking along the filter strip region (left column width ~380-420px)
        aa_x = min(330, int(sw * 0.25))
        aa_y = 54
        click_mouse(aa_x, aa_y)
        time.sleep(0.7)
        s03_path = outdir / "vm_03_search_after_Aa_click.png"
        img_search_aa = grab_screen(s03_path)
        ledger["screenshots"].append(s03_path.name)

        # Click 'All/Text' dropdown button (~aa_x + 42)
        click_mouse(aa_x + 42, aa_y)
        time.sleep(0.5)
        # Select 'Media' (2nd menu item down ~+58px)
        click_mouse(aa_x + 42, aa_y + 58)
        time.sleep(0.7)
        s04_path = outdir / "vm_04_search_after_media_filter.png"
        img_search_media = grab_screen(s04_path)
        ledger["screenshots"].append(s04_path.name)

        # Compare search results region (left column below search bar: x=60..390, y=95..sh-220)
        res_box = (60, 95, min(390, int(sw * 0.32)), max(200, sh - 220))
        aa_diff_ratio, aa_mean = region_diff_ratio(img_search_before, img_search_aa, res_box)
        media_diff_ratio, media_mean = region_diff_ratio(img_search_before, img_search_media, res_box)

        # Press Escape to exit search
        send_hotkey(0x1B)
        time.sleep(0.4)

        search_ok = (aa_diff_ratio > 0.015) or (media_diff_ratio > 0.015)
        record_check(
            "LIVE-SEARCH-FILTER",
            "Search Bar Aa / Media / Filter buttons actively mutate rendered search results",
            "PASS" if search_ok else "FAIL",
            f"aa_diff_ratio={aa_diff_ratio} (mean={aa_mean}), media_diff_ratio={media_diff_ratio} (mean={media_mean})",
            "Visible pixel-delta ratio > 0.015 in left search results list after clicking Aa or Media filter",
            [s02_path.name, s03_path.name, s04_path.name],
        )

        # ------------------------------------------------------------------
        # TEST 2: Special Messages Dock Real Win32 Mouse Hover + Scroll + Multi-line Check
        # ------------------------------------------------------------------
        dock_x = int(sw * 0.14)
        dock_y = sh - 110
        move_mouse(dock_x, dock_y)
        time.sleep(0.3)
        s05_path = outdir / "vm_05_special_messages_before_scroll.png"
        img_sp_before = grab_screen(s05_path)
        ledger["screenshots"].append(s05_path.name)

        wheel_scroll(dock_x, dock_y, delta=-360)
        time.sleep(0.5)
        s06_path = outdir / "vm_06_special_messages_after_scroll.png"
        img_sp_after = grab_screen(s06_path)
        ledger["screenshots"].append(s06_path.name)

        sp_box = (55, max(100, sh - 260), min(400, int(sw * 0.34)), sh - 10)
        sp_diff_ratio, sp_mean = region_diff_ratio(img_sp_before, img_sp_after, sp_box)
        # Also verify receipt special_messages_count and content length
        receipt_obj = {}
        if receipt_path.exists():
            try:
                receipt_obj = json.loads(receipt_path.read_text(encoding="utf-8"))
            except Exception:
                pass
        sp_ok = bool(receipt_obj.get("behavioral_special_msg_content_verified")) and (sp_diff_ratio > 0.005)
        record_check(
            "LIVE-SPECIAL-MESSAGES",
            "Special Messages dock renders full scrollable multi-line body content",
            "PASS" if sp_ok else "FAIL",
            f"scroll_diff_ratio={sp_diff_ratio} (mean={sp_mean}), receipt_verified={receipt_obj.get('behavioral_special_msg_content_verified')}",
            "Multi-line Special Messages cards scroll & repaint (diff_ratio > 0.005) with full body text",
            [s05_path.name, s06_path.name],
        )

        # ------------------------------------------------------------------
        # TEST 3: Dual Virtual NIC 1:1 Routing Probe (parse dynamic SOCKS5 ports from unified log)
        # ------------------------------------------------------------------
        if args.nics_provisioned:
            import re
            up_port, dl_port = 52011, 52012
            logs_dir_pre = workdir / "logs"
            if logs_dir_pre.exists():
                for lf in sorted(logs_dir_pre.glob("somethinggram_log_*.log")):
                    ltxt = lf.read_text(encoding="utf-8", errors="replace")
                    m_up = re.search(r"up=Virtual-WiFi-NIC[^\]]*-> 127\.0\.0\.1:(\d+)", ltxt)
                    m_dl = re.search(r"dl=Virtual-USB-Tether-NIC[^\]]*-> 127\.0\.0\.1:(\d+)", ltxt)
                    if m_up:
                        up_port = int(m_up.group(1))
                    if m_dl:
                        dl_port = int(m_dl.group(1))
            up_res = {}
            dl_res = {}
            try:
                up_res = socks5_probe(up_port, args.wifi_ip, 18955)
            except Exception as e:
                up_res = {"ok": False, "error": str(e)}
            try:
                dl_res = socks5_probe(dl_port, args.usb_ip, 18955)
            except Exception as e:
                dl_res = {"ok": False, "error": str(e)}

            up_peer_ok = up_res.get("ok") and (f"PEER_IP={args.wifi_ip}" in up_res.get("reply_header", ""))
            dl_peer_ok = dl_res.get("ok") and (f"PEER_IP={args.usb_ip}" in dl_res.get("reply_header", ""))

            # Check unified log for [adapter_proxy] Routed TCP ->
            logs_dir = workdir / "logs"
            routed_hits = 0
            if logs_dir.exists():
                for lf in logs_dir.glob("somethinggram_log_*.log"):
                    txt = lf.read_text(encoding="utf-8", errors="replace")
                    routed_hits += txt.count("[adapter_proxy] Routed TCP ->")

            nic_ok = bool(up_peer_ok and dl_peer_ok and routed_hits >= 2)
            record_check(
                "LIVE-DUAL-NIC-ROUTING",
                "Split-NIC SOCKS5 relays bind real outbound TCP sockets to Virtual-WiFi-NIC vs Virtual-USB-Tether-NIC",
                "PASS" if nic_ok else "FAIL",
                f"upload_52011={up_res}, download_52012={dl_res}, routed_tcp_log_hits={routed_hits}",
                f"upload peer_ip={args.wifi_ip}, download peer_ip={args.usb_ip}, routed_tcp_log_hits>=2",
                [],
            )
        else:
            record_check(
                "LIVE-DUAL-NIC-ROUTING",
                "Split-NIC Dual Virtual NIC 1:1 Routing",
                "UNVERIFIED_IN_VM",
                "Dual KM-TEST Loopback Virtual NICs could not be provisioned on this runner",
                "Two distinct Windows virtual NICs (10.200.1.2 & 10.200.2.2) with distinct outbound source IPs",
                [],
            )

        # ------------------------------------------------------------------
        # TEST 4: Internal libmpv Player Window (Canvas Non-Black + Controls + Playlist)
        # ------------------------------------------------------------------
        # Inspect pseudo_09_mpv_player_playlist.png emitted by Somethinggram + live UI state
        mpv_shot = workdir / "pseudo_09_mpv_player_playlist.png"
        if mpv_shot.exists():
            dst_mpv = outdir / "vm_07_mpv_player_playlist.png"
            dst_mpv.write_bytes(mpv_shot.read_bytes())
            ledger["screenshots"].append(dst_mpv.name)
            mpv_img = Image.open(dst_mpv).convert("RGB")
            mw, mh = mpv_img.size
            # Video canvas region: left 68% width, middle 70% height
            canvas_crop = mpv_img.crop((int(mw * 0.05), int(mh * 0.12), int(mw * 0.65), int(mh * 0.78)))
            stat = ImageStat.Stat(canvas_crop)
            canvas_mean = round(sum(stat.mean) / 3.0, 2)
            canvas_stddev = round(sum(stat.stddev) / 3.0, 2)
            # Check non-black video playback (mean > 12 and stddev > 8)
            mpv_canvas_ok = (canvas_mean > 12.0 and canvas_stddev > 8.0)
            record_check(
                "LIVE-MPV-PLAYBACK-CANVAS",
                "SgMediaPlayerWindow renders active non-black libmpv video frames (not 00:00/00:00 black void)",
                "PASS" if mpv_canvas_ok else "FAIL",
                f"canvas_mean_luma={canvas_mean}, canvas_stddev={canvas_stddev}, size={mw}x{mh}",
                "Active video frame rendered on canvas (mean_luma > 12.0 AND stddev > 8.0)",
                [dst_mpv.name],
            )
        else:
            record_check(
                "LIVE-MPV-PLAYBACK-CANVAS",
                "SgMediaPlayerWindow renders active non-black libmpv video frames",
                "FAIL",
                "pseudo_09_mpv_player_playlist.png was not generated",
                "SgMediaPlayerWindow captured with active video frames",
                [],
            )

        # Open Somethinggram Engine Settings via real Win32 Ctrl+Shift+T hotkey
        send_hotkey(0x11, 0x10, 0x54)
        time.sleep(1.2)
        s08_path = outdir / "vm_08_engine_settings_hotkey.png"
        grab_screen(s08_path)
        ledger["screenshots"].append(s08_path.name)

    finally:
        stop_ffmpeg_recording(ff1)
        probe_stop.set()
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except Exception:
                proc.kill()

    # Copy all pseudo_*.png and unified logs into outdir for 100% direct-vision inspection
    for p in sorted(workdir.glob("pseudo_*.png")):
        dst = outdir / p.name
        if not dst.exists():
            dst.write_bytes(p.read_bytes())
            ledger["screenshots"].append(dst.name)

    logs_dir = workdir / "logs"
    if logs_dir.exists():
        for lf in sorted(logs_dir.glob("somethinggram_log_*.log")):
            (outdir / lf.name).write_bytes(lf.read_bytes())

    # Emit live in-VM defect ledger (JSON + Markdown)
    ledger["total_checks"] = len(ledger["checks"])
    ledger["passed_checks"] = sum(1 for c in ledger["checks"] if c["status"] == "PASS")
    ledger["failed_checks"] = sum(1 for c in ledger["checks"] if c["status"] == "FAIL")
    ledger["unverified_checks"] = sum(1 for c in ledger["checks"] if c["status"] == "UNVERIFIED_IN_VM")

    (outdir / "lbbdsa_live_issues.json").write_text(json.dumps(ledger, indent=2), encoding="utf-8")

    md_lines = [
        f"# LBBDSA Live Windows VM Defect Ledger (`{args.mode}`)",
        f"- **Timestamp (UTC):** `{ledger['timestamp_utc']}`",
        f"- **Dual Virtual NICs Provisioned:** `{ledger['nics_provisioned']}` (`{args.wifi_ip}` / `{args.usb_ip}`)",
        f"- **Summary:** `{ledger['passed_checks']} PASS` / `{ledger['failed_checks']} FAIL` / `{ledger['unverified_checks']} UNVERIFIED_IN_VM`",
        "",
        "| Check ID | Status | Feature / Invariant | Observed | Expected | Evidence |",
        "| :--- | :---: | :--- | :--- | :--- | :--- |",
    ]
    for c in ledger["checks"]:
        ev = ", ".join(c["evidence"]) if c["evidence"] else "-"
        md_lines.append(f"| `{c['id']}` | **{c['status']}** | {c['title']} | {c['observed']} | {c['expected']} | {ev} |")
    (outdir / "lbbdsa_live_issues.md").write_text("\n".join(md_lines) + "\n", encoding="utf-8")

    print(f"[LBBDSA-VM] Wrote lbbdsa_live_issues.json & .md ({ledger['failed_checks']} defects detected)", flush=True)
    # In after_fix mode, non-zero exit blocks merge/release; in before_fix mode, exit 0 after recording reproduction defects
    if args.mode == "after_fix" and ledger["failed_checks"] > 0:
        sys.exit(2)


if __name__ == "__main__":
    main()
