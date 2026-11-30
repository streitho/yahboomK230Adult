#!/usr/bin/env python3
"""
yahboomK230Adult Remote CLI (zero external dependencies).
Talks to the K230 HTTP Control & Telemetry API (port 8080) over Wi-Fi.
"""
import argparse
import json
import urllib.request
from pathlib import Path


def request(host: str, path: str, method: str = "GET", body: bytes | None = None):
    url = host.rstrip("/") + path
    req = urllib.request.Request(url, data=body, method=method)
    with urllib.request.urlopen(req, timeout=15) as resp:
        return resp.read()


def main():
    p = argparse.ArgumentParser(description="yahboomK230Adult Remote CLI")
    p.add_argument("--host", default="http://127.0.0.1:8080", help="K230 IP/URL (default http://127.0.0.1:8080)")
    sub = p.add_subparsers(dest="cmd", required=True)

    sub.add_parser("status", help="Show K230 CPU/KPU/AI2D/DDR telemetry")
    sub.add_parser("models", help="List discovered /sdcard/models/*.kmodel")
    sub.add_parser("detections", help="Fetch latest JSON detections")

    p_load = sub.add_parser("load", help="Hot-swap active .kmodel by ID")
    p_load.add_argument("model_id")

    p_snap = sub.add_parser("snap", help="Download live 640x480 HUD frame (.ppm)")
    p_snap.add_argument("-o", "--out", default="k230_frame.ppm")

    p_py = sub.add_parser("canmv", help="Switch board into hybrid CanMV MicroPython script")
    p_py.add_argument("script", nargs="?", default="/sdcard/scripts/boot_switcher.py")

    args = p.parse_args()
    host = args.host if args.host.startswith("http") else f"http://{args.host}:8080"

    if args.cmd in ("status", "models", "detections"):
        raw = request(host, f"/api/{args.cmd}").decode("utf-8")
        print(json.dumps(json.loads(raw), indent=2))
    elif args.cmd == "load":
        raw = request(host, "/api/model/load", method="POST", body=args.model_id.encode("utf-8")).decode("utf-8")
        print(raw)
    elif args.cmd == "snap":
        data = request(host, "/frame.ppm")
        Path(args.out).write_bytes(data)
        print(f"Saved {args.out} ({len(data)} bytes)")
    elif args.cmd == "canmv":
        raw = request(host, "/api/canmv", method="POST", body=args.script.encode("utf-8")).decode("utf-8")
        print(raw)


if __name__ == "__main__":
    main()
