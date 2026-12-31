#!/usr/bin/env python3
"""
Somethinggram Persistent Live-Verification Windows VM Control Daemon (Issue #115)
- Polls ShinraBanshouNoRyuushin/Private-Control-Repository (branch: live-vm-session)
  over standard outbound HTTPS every 2.5 seconds using PRIVATE_CONTROL_PAT.
- Applies incremental .patch diffs, runs fast incremental Ninja + lld-link (/GL-)
  rebuilds (~15-45s), executes real Win32 SendInput live verification + PNG/MP4
  capture, and uploads results back to Private-Control-Repository.
- Auto-checkpoints and triggers a seamless workflow_dispatch handoff at 5.5 hours.
- Enforces the Hard Greenlight Gate: full production /GL LTCG release is ONLY
  dispatched upon explicit `greenlight_production` command.
"""
import base64
import datetime
import json
import os
import pathlib
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.request

UA = "Mozilla/5.0 (compatible; Google-Agent; +https://developers.google.com/crawling/docs/crawlers-fetchers/google-agent)"
PCR_OWNER = "ShinraBanshouNoRyuushin"
PCR_REPO = "Private-Control-Repository"
PCR_BRANCH = "live-vm-session"
SG_REPO = "Somethinggram"

HANDOFF_MINUTES = 330  # 5.5 hours -> checkpoint + handoff before 6h GitHub limit
POLL_INTERVAL_SEC = 2.5


def utc_now() -> str:
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


class GitHubClient:
    def __init__(self, token: str):
        self.token = token

    def request(self, method: str, url: str, payload=None):
        data = json.dumps(payload).encode("utf-8") if payload is not None else None
        headers = {
            "Authorization": f"Bearer {self.token}",
            "Accept": "application/vnd.github+json",
            "X-GitHub-Api-Version": "2022-11-28",
            "User-Agent": UA,
        }
        if data is not None:
            headers["Content-Type"] = "application/json"
        req = urllib.request.Request(url, data=data, headers=headers, method=method)
        with urllib.request.urlopen(req, timeout=60) as resp:
            raw = resp.read()
            return json.loads(raw.decode("utf-8")) if raw.strip() else {}

    def get_file_bytes(self, repo: str, path: str, branch: str):
        url = f"https://api.github.com/repos/{PCR_OWNER}/{repo}/contents/{path}?ref={branch}"
        obj = self.request("GET", url)
        content = obj.get("content", "")
        return base64.b64decode(content), obj.get("sha")

    def put_file_bytes(self, repo: str, path: str, data: bytes, branch: str, message: str):
        url = f"https://api.github.com/repos/{PCR_OWNER}/{repo}/contents/{path}"
        sha = None
        try:
            cur = self.request("GET", f"{url}?ref={branch}")
            sha = cur.get("sha")
        except urllib.error.HTTPError as e:
            if e.code != 404:
                raise
        payload = {
            "message": message,
            "content": base64.b64encode(data).decode("ascii"),
            "branch": branch,
        }
        if sha:
            payload["sha"] = sha
        return self.request("PUT", url, payload)

    def put_json(self, repo: str, path: str, obj: dict, branch: str, message: str):
        return self.put_file_bytes(
            repo, path, json.dumps(obj, indent=2).encode("utf-8"), branch, message
        )


def run_shell(cmd, cwd=None, timeout=1800):
    t0 = time.time()
    proc = subprocess.run(
        cmd,
        cwd=cwd,
        shell=isinstance(cmd, str),
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
    )
    elapsed = round(time.time() - t0, 2)
    return proc.returncode, proc.stdout, elapsed


def update_status(gh: GitHubClient, status_obj: dict):
    status_obj["updated_at_utc"] = utc_now()
    status_obj["run_id"] = os.environ.get("GITHUB_RUN_ID", "")
    try:
        gh.put_json(PCR_REPO, "live-vm-session/status.json", status_obj, PCR_BRANCH, f"vm status: {status_obj.get('state')}")
    except Exception as e:
        print(f"[DAEMON WARN] Failed to update status.json: {e}", flush=True)


def upload_artifacts(gh: GitHubClient, cmd_id: str, files: list[tuple[str, pathlib.Path]]):
    uploaded = []
    for rel_name, fp in files:
        if not fp.exists() or not fp.is_file():
            continue
        sz = fp.stat().st_size
        if sz > 18 * 1024 * 1024:
            print(f"[DAEMON WARN] Skipping oversized file {fp.name} ({sz} bytes)", flush=True)
            continue
        try:
            gh.put_file_bytes(
                PCR_REPO,
                f"live-vm-session/results/{cmd_id}/{rel_name}",
                fp.read_bytes(),
                PCR_BRANCH,
                f"live-vm result {cmd_id}: {rel_name}",
            )
            uploaded.append({"name": rel_name, "bytes": sz})
        except Exception as e:
            print(f"[DAEMON WARN] Upload failed for {rel_name}: {e}", flush=True)
    return uploaded


def checkpoint_cache(sg_dir: pathlib.Path):
    cache_dir = os.environ.get("SCCACHE_DIR", r"C:\sccache_dir")
    prefix = os.environ.get("SG_CACHE_PREFIX", "")
    tag = os.environ.get("SG_CACHE_TAG", "master-cache-vault")
    if prefix and pathlib.Path(cache_dir).exists():
        run_shell(
            [
                sys.executable,
                str(sg_dir / "scripts" / "sccache_checkpoint_daemon.py"),
                "promote",
                "--cache-dir", cache_dir,
                "--prefix", prefix,
                "--release-tag", tag,
            ],
            cwd=str(sg_dir),
            timeout=300,
        )


def handle_apply_patch(gh: GitHubClient, cmd: dict, sg_dir: pathlib.Path, td_dir: pathlib.Path, build_dir: pathlib.Path):
    cmd_id = cmd["cmd_id"]
    patch_rel = cmd.get("patch_path", f"live-vm-session/patches/{cmd_id}.patch")
    reapply_upstream = bool(cmd.get("reapply_upstream", True))

    logs = []
    patch_bytes, _ = gh.get_file_bytes(PCR_REPO, patch_rel, PCR_BRANCH)
    patch_file = sg_dir / f".live_patch_{cmd_id}.patch"
    patch_file.write_bytes(patch_bytes)

    rc, out, dt = run_shell(["git", "apply", "--3way", str(patch_file)], cwd=str(sg_dir), timeout=120)
    logs.append(f"=== git apply ({dt}s, rc={rc}) ===\n{out}")
    patch_file.unlink(missing_ok=True)
    if rc != 0:
        return False, "\n".join(logs), []

    if reapply_upstream:
        rc2, out2, dt2 = run_shell(
            [sys.executable, str(sg_dir / "patches" / "apply_patches.py"), "--tdesktop", str(td_dir)],
            cwd=str(sg_dir),
            timeout=180,
        )
        logs.append(f"=== apply_patches.py ({dt2}s, rc={rc2}) ===\n{out2}")
        if rc2 != 0:
            return False, "\n".join(logs), []

    # Incremental Ninja + lld-link (/GL-) fast rebuild
    rc3, out3, dt3 = run_shell(
        ["cmake", "--build", str(build_dir), "--config", "Release", "--target", "Telegram", "--", "-k", "0"],
        cwd=str(td_dir),
        timeout=1200,
    )
    logs.append(f"=== incremental ninja + lld-link ({dt3}s, rc={rc3}) ===\n{out3}")
    log_path = sg_dir / f"build_{cmd_id}.log"
    log_path.write_text("\n".join(logs), encoding="utf-8")
    uploaded = upload_artifacts(gh, cmd_id, [("build.log", log_path)])
    log_path.unlink(missing_ok=True)
    return (rc3 == 0), f"build_rc={rc3} elapsed={dt3}s", uploaded


def handle_run_verify(gh: GitHubClient, cmd: dict, sg_dir: pathlib.Path, exe_path: pathlib.Path):
    cmd_id = cmd["cmd_id"]
    out_dir = sg_dir / f"live_verify_{cmd_id}"
    if out_dir.exists():
        shutil.rmtree(out_dir, ignore_errors=True)
    out_dir.mkdir(parents=True, exist_ok=True)

    mode = cmd.get("mode", "after_fix")
    driver_cmd = [
        sys.executable,
        str(sg_dir / "scripts" / "lbbdsa_pseudo_driver.py"),
        "--exe", str(exe_path),
        "--workdir", str(exe_path.parent),
        "--outdir", str(out_dir),
        "--mode", mode,
    ]
    if cmd.get("extra_args"):
        driver_cmd.extend(cmd["extra_args"])

    rc, out, dt = run_shell(driver_cmd, cwd=str(sg_dir), timeout=420)
    (out_dir / "driver_stdout.log").write_text(out, encoding="utf-8")

    # Collect all PNGs, MP4s, JSON/MD defect ledgers, and Somethinggram logs
    to_upload = []
    for fp in sorted(out_dir.rglob("*")):
        if fp.is_file() and fp.suffix.lower() in (".png", ".mp4", ".json", ".md", ".log"):
            rel = fp.relative_to(out_dir).as_posix()
            to_upload.append((rel, fp))

    uploaded = upload_artifacts(gh, cmd_id, to_upload)
    shutil.rmtree(out_dir, ignore_errors=True)
    return (rc == 0), f"verify_rc={rc} elapsed={dt}s files={len(uploaded)}", uploaded


def handle_run_cmd(gh: GitHubClient, cmd: dict, sg_dir: pathlib.Path):
    cmd_id = cmd["cmd_id"]
    shell_cmd = cmd.get("command", "")
    rc, out, dt = run_shell(shell_cmd, cwd=str(sg_dir), timeout=int(cmd.get("timeout", 300)))
    log_path = sg_dir / f"cmd_{cmd_id}.log"
    log_path.write_text(out, encoding="utf-8")
    uploaded = upload_artifacts(gh, cmd_id, [("cmd.log", log_path)])
    log_path.unlink(missing_ok=True)
    return (rc == 0), f"cmd_rc={rc} elapsed={dt}s", uploaded


def trigger_workflow(gh: GitHubClient, workflow_file: str, ref: str = "Master", inputs: dict = None):
    url = f"https://api.github.com/repos/{PCR_OWNER}/{SG_REPO}/actions/workflows/{workflow_file}/dispatches"
    payload = {"ref": ref}
    if inputs:
        payload["inputs"] = inputs
    gh.request("POST", url, payload)


def main() -> int:
    token = os.environ.get("PRIVATE_CONTROL_PAT", "").strip()
    if not token:
        print("[DAEMON FATAL] PRIVATE_CONTROL_PAT env var is missing!", flush=True)
        return 1

    sg_dir = pathlib.Path(os.environ.get("SG_WORKSPACE", os.getcwd())).resolve()
    td_dir = pathlib.Path(os.environ.get("TDESKTOP_DIR", r"C:\tdesktop")).resolve()
    build_dir = pathlib.Path(os.environ.get("SG_BUILD_DIR", str(td_dir / "out" / "Release"))).resolve()
    exe_path = pathlib.Path(os.environ.get("SG_EXE_PATH", str(build_dir / "Somethinggram.exe"))).resolve()
    if not exe_path.exists():
        alt = build_dir / "Telegram.exe"
        if alt.exists():
            exe_path = alt

    gh = GitHubClient(token)
    start_time = time.time()
    last_cmd_id = None

    # Record initial cmd_id so we don't re-run stale init commands
    try:
        raw, _ = gh.get_file_bytes(PCR_REPO, "live-vm-session/cmd.json", PCR_BRANCH)
        init_cmd = json.loads(raw.decode("utf-8"))
        if init_cmd.get("action") == "idle":
            last_cmd_id = init_cmd.get("cmd_id")
    except Exception:
        pass

    update_status(gh, {
        "state": "ready",
        "message": "Persistent Live-Verification Windows VM online and polling Private-Control-Repository.",
        "exe_exists": exe_path.exists(),
        "exe_path": str(exe_path),
        "last_cmd_id": last_cmd_id,
    })
    print(f"[DAEMON] Ready. Polling {PCR_OWNER}/{PCR_REPO}@{PCR_BRANCH} every {POLL_INTERVAL_SEC}s.", flush=True)

    while True:
        elapsed_min = (time.time() - start_time) / 60.0
        if elapsed_min >= HANDOFF_MINUTES:
            print(f"[DAEMON] Reached {elapsed_min:.1f}m (>= {HANDOFF_MINUTES}m). Checkpointing & triggering seamless handoff.", flush=True)
            update_status(gh, {"state": "handoff_in_progress", "elapsed_minutes": round(elapsed_min, 1)})
            checkpoint_cache(sg_dir)
            try:
                trigger_workflow(gh, "live_verification_vm.yml", "Master", {"handoff_reason": "5.5h_auto_handoff"})
            except Exception as e:
                print(f"[DAEMON WARN] Handoff dispatch failed: {e}", flush=True)
            update_status(gh, {"state": "handed_off", "elapsed_minutes": round(elapsed_min, 1)})
            return 0

        try:
            raw, _ = gh.get_file_bytes(PCR_REPO, "live-vm-session/cmd.json", PCR_BRANCH)
            cmd = json.loads(raw.decode("utf-8"))
        except Exception as e:
            print(f"[DAEMON WARN] Poll error: {e}", flush=True)
            time.sleep(POLL_INTERVAL_SEC * 2)
            continue

        cmd_id = cmd.get("cmd_id")
        action = cmd.get("action", "idle")
        if not cmd_id or cmd_id == last_cmd_id or action == "idle":
            time.sleep(POLL_INTERVAL_SEC)
            continue

        last_cmd_id = cmd_id
        print(f"[DAEMON] Executing cmd_id={cmd_id} action={action}", flush=True)
        update_status(gh, {"state": "running", "cmd_id": cmd_id, "action": action})

        try:
            if action == "apply_patch":
                ok, detail, uploaded = handle_apply_patch(gh, cmd, sg_dir, td_dir, build_dir)
                update_status(gh, {"state": "ready", "last_cmd_id": cmd_id, "last_action": action, "ok": ok, "detail": detail, "uploaded": uploaded})
            elif action == "run_verify":
                ok, detail, uploaded = handle_run_verify(gh, cmd, sg_dir, exe_path)
                update_status(gh, {"state": "ready", "last_cmd_id": cmd_id, "last_action": action, "ok": ok, "detail": detail, "uploaded": uploaded})
            elif action == "run_cmd":
                ok, detail, uploaded = handle_run_cmd(gh, cmd, sg_dir)
                update_status(gh, {"state": "ready", "last_cmd_id": cmd_id, "last_action": action, "ok": ok, "detail": detail, "uploaded": uploaded})
            elif action == "greenlight_production":
                print("[DAEMON] GREENLIGHT CONFIRMED! Checkpointing warm cache and dispatching full production build.", flush=True)
                checkpoint_cache(sg_dir)
                trigger_workflow(gh, "ci_build_and_lbbdsa.yml", "Master", {"publish_release": "true"})
                update_status(gh, {"state": "greenlight_dispatched", "last_cmd_id": cmd_id, "ok": True})
                return 0
            elif action == "shutdown":
                print("[DAEMON] Shutdown requested. Checkpointing warm cache and exiting cleanly.", flush=True)
                checkpoint_cache(sg_dir)
                update_status(gh, {"state": "shutdown_complete", "last_cmd_id": cmd_id, "ok": True})
                return 0
            else:
                update_status(gh, {"state": "ready", "last_cmd_id": cmd_id, "ok": False, "detail": f"Unknown action: {action}"})
        except Exception as e:
            print(f"[DAEMON ERROR] cmd_id={cmd_id} failed: {e}", flush=True)
            update_status(gh, {"state": "ready", "last_cmd_id": cmd_id, "last_action": action, "ok": False, "detail": str(e)})

        time.sleep(POLL_INTERVAL_SEC)


if __name__ == "__main__":
    sys.exit(main())
