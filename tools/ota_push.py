#!/usr/bin/env python3
"""
Wi-Fi OTA Pusher for yahboomK230Adult (`ota_server.py` on port 8080).
Usage:
  python3 tools/ota_push.py --host 10.124.254.xx status
  python3 tools/ota_push.py --host 10.124.254.xx push canmv_scripts/pro_kpu_runner.py /sdcard/scripts/pro_kpu_runner.py
  python3 tools/ota_push.py --host 10.124.254.xx deploy-all
  python3 tools/ota_push.py --host 10.124.254.xx reboot
"""
import argparse
import json
import urllib.parse
import urllib.request
from pathlib import Path


def req(host: str, path: str, method: str = "GET", body: bytes | None = None):
    url = host.rstrip("/") + path
    r = urllib.request.Request(url, data=body, method=method)
    with urllib.request.urlopen(r, timeout=60) as resp:
        return resp.read().decode("utf-8", "replace")


def upload_file(host: str, local_path: Path, remote_path: str):
    data = local_path.read_bytes()
    q = urllib.parse.quote(remote_path, safe="")
    res = req(host, f"/api/upload?path={q}", method="POST", body=data)
    print(f"[OTA] {local_path} -> {remote_path} ({len(data)} bytes): {res}")


def main():
    p = argparse.ArgumentParser(description="Yahboom K230 Wi-Fi OTA Pusher")
    p.add_argument("--host", required=True, help="K230 IP address or http://ip:8080")
    sub = p.add_subparsers(dest="cmd", required=True)

    sub.add_parser("status", help="Query K230 OTA server status")
    sub.add_parser("reboot", help="Reboot K230 after OTA update")

    p_ls = sub.add_parser("ls", help="List files on K230 /sdcard")
    p_ls.add_argument("dir", nargs="?", default="/sdcard")

    p_push = sub.add_parser("push", help="Upload a local file to a remote K230 path")
    p_push.add_argument("local_file")
    p_push.add_argument("remote_path")

    sub.add_parser("deploy-all", help="Push full yahboomK230Adult CanMV script suite over Wi-Fi OTA")

    args = p.parse_args()
    host = args.host if args.host.startswith("http") else f"http://{args.host}:8080"

    if args.cmd == "status":
        print(json.dumps(json.loads(req(host, "/api/status")), indent=2))
    elif args.cmd == "ls":
        q = urllib.parse.quote(args.dir, safe="")
        print(json.dumps(json.loads(req(host, f"/api/ls?dir={q}")), indent=2))
    elif args.cmd == "push":
        upload_file(host, Path(args.local_file), args.remote_path)
    elif args.cmd == "deploy-all":
        root = Path(__file__).resolve().parent.parent / "canmv_scripts"
        upload_file(host, root / "boot_switcher.py", "/sdcard/main.py")
        upload_file(host, root / "boot_switcher.py", "/sdcard/scripts/boot_switcher.py")
        upload_file(host, root / "button_media_app.py", "/sdcard/scripts/button_media_app.py")
        upload_file(host, root / "pro_kpu_runner.py", "/sdcard/scripts/pro_kpu_runner.py")
        upload_file(host, root / "ota_server.py", "/sdcard/scripts/ota_server.py")
        print("[OTA] All scripts deployed! Run `ota_push.py --host ... reboot` to activate.")
    elif args.cmd == "reboot":
        print(req(host, "/api/reboot", method="POST"))


if __name__ == "__main__":
    main()
