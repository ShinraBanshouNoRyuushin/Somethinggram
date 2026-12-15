#!/usr/bin/env python3
"""
step_eta.py — Universal 60-second live ETA reporter for GitHub Actions steps.

Wraps any command, streams output live, tracks Ninja [current/total] progress
when present, and emits an ETA heartbeat every 60 seconds (in IST Asia/Kolkata)
as well as on start and completion.
"""

from __future__ import annotations

import argparse
import datetime
import re
import subprocess
import sys
for _s in (sys.stdout, sys.stderr):
    if hasattr(_s, "reconfigure"):
        try:
            _s.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass
import threading
import time
from typing import Optional

IST = datetime.timezone(datetime.timedelta(hours=5, minutes=30))
NINJA_RE = re.compile(r"^\s*\[(\d+)/(\d+)\]\s+")


def fmt_dur(seconds: float) -> str:
    sec = max(0, int(round(seconds)))
    h, rem = divmod(sec, 3600)
    m, s = divmod(rem, 60)
    if h > 0:
        return f"{h:02d}h {m:02d}m {s:02d}s"
    return f"{m:02d}m {s:02d}s"


def fmt_ist(dt: datetime.datetime) -> str:
    return dt.astimezone(IST).strftime("%H:%M:%S IST")


def main() -> int:
    parser = argparse.ArgumentParser(description="Run a command with 60-second ETA heartbeats.")
    parser.add_argument("--step", required=True, help="Human-readable step name")
    parser.add_argument("--est-sec", type=int, default=60, help="Baseline estimated duration in seconds")
    parser.add_argument("--interval-sec", type=int, default=60, help="ETA reporting interval in seconds (default 60)")
    parser.add_argument("cmd", nargs=argparse.REMAINDER, help="Command to execute (prefix with --)")
    args = parser.parse_args()

    cmd = list(args.cmd)
    if cmd and cmd[0] == "--":
        cmd = cmd[1:]
    if not cmd:
        print(f"[ETA | {args.step}] ERROR: No command specified.", flush=True)
        return 2

    start = time.monotonic()
    now = datetime.datetime.now(IST)
    est_done = now + datetime.timedelta(seconds=args.est_sec)
    print(
        f"[ETA | {args.step}] START @ {fmt_ist(now)} | "
        f"Baseline Est: {fmt_dur(args.est_sec)} | Est. Done: ~{fmt_ist(est_done)}",
        flush=True,
    )

    state = {"cur": 0, "tot": 0, "done": False}
    lock = threading.Lock()

    def heartbeat() -> None:
        interval = max(5, args.interval_sec)
        next_tick = start + interval
        while True:
            sleep_for = next_tick - time.monotonic()
            if sleep_for > 0:
                # Sleep in short slices so thread exits promptly when process finishes
                end_wait = time.monotonic() + sleep_for
                while time.monotonic() < end_wait:
                    with lock:
                        if state["done"]:
                            return
                    time.sleep(min(0.5, max(0.05, end_wait - time.monotonic())))
            with lock:
                if state["done"]:
                    return
                cur = state["cur"]
                tot = state["tot"]

            elapsed = time.monotonic() - start
            cur_dt = datetime.datetime.now(IST)
            if tot > 0 and cur > 0:
                pct = (cur / tot) * 100.0
                rate = cur / max(elapsed, 0.001)
                rem = max(0.0, (tot - cur) / max(rate, 1e-6))
                eta_dt = cur_dt + datetime.timedelta(seconds=rem)
                print(
                    f"[ETA | {args.step}] Elapsed: {fmt_dur(elapsed)} | "
                    f"Progress: {cur}/{tot} ({pct:.1f}%) | "
                    f"Est. Remaining: {fmt_dur(rem)} | Est. Done: {fmt_ist(eta_dt)}",
                    flush=True,
                )
            else:
                rem = max(0.0, args.est_sec - elapsed)
                eta_dt = cur_dt + datetime.timedelta(seconds=rem)
                note = f"~{fmt_dur(rem)}" if elapsed < args.est_sec else "over baseline (still running)"
                print(
                    f"[ETA | {args.step}] Elapsed: {fmt_dur(elapsed)} | "
                    f"Est. Remaining: {note} (baseline {fmt_dur(args.est_sec)}) | "
                    f"Est. Done: {fmt_ist(eta_dt)}",
                    flush=True,
                )
            next_tick += interval

    t = threading.Thread(target=heartbeat, daemon=True)
    t.start()

    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
    )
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
    finally:
        rc = proc.wait()
        with lock:
            state["done"] = True
        t.join(timeout=2.0)

    elapsed = time.monotonic() - start
    end_dt = datetime.datetime.now(IST)
    status = "OK" if rc == 0 else f"EXIT {rc}"
    print(
        f"[ETA | {args.step}] DONE ({status}) @ {fmt_ist(end_dt)} | Total Elapsed: {fmt_dur(elapsed)}",
        flush=True,
    )
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
