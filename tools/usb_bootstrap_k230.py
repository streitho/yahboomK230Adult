#!/data/data/com.termux/files/usr/bin/python3
"""
One-Time USB-C OTG Bootstrapper for Yahboom K230 (CanMV MicroPython Raw REPL over termux-usb).
Uploads `boot_switcher.py`, `pro_kpu_runner.py`, `ota_server.py`, and optional `/sdcard/wifi.json`
to the Yahboom K230 over USB-CDC so all future deployments work over Wi-Fi OTA!

Usage in Termux (with Yahboom K230 plugged in via USB-C OTG):
  DEV=$(termux-usb -l | tr -d '[]"\n ')
  termux-usb -r -E -e "python3 tools/usb_bootstrap_k230.py --ssid YOUR_WIFI --pass YOUR_PASS" "$DEV"
"""
import argparse
import array
import base64
import fcntl
import json
import os
import struct
import sys
import time
from pathlib import Path

USBDEVFS_CONTROL        = 0xC0185500
USBDEVFS_BULK           = 0xC0185502
USBDEVFS_CLAIMINTERFACE = 0x8004550F
USBDEVFS_IOCTL          = 0xC0105512
USBDEVFS_DISCONNECT     = 0x00005516


class TermuxUsbCdc:
    def __init__(self, fd: int, ep_out: int = 0x01, ep_in: int = 0x81):
        self.fd = fd
        self.ep_out = ep_out
        self.ep_in = ep_in
        for ifno in (0, 1):
            try:
                fcntl.ioctl(self.fd, USBDEVFS_IOCTL, struct.pack("<iiQ", ifno, USBDEVFS_DISCONNECT, 0))
            except OSError:
                pass
            try:
                fcntl.ioctl(self.fd, USBDEVFS_CLAIMINTERFACE, struct.pack("<I", ifno))
            except OSError:
                pass
        # Assert DTR=1, RTS=1 for USB-CDC data flow
        self._ctrl(0x21, 0x22, 0x0003, 0, b"")
        self._ctrl(0x21, 0x20, 0x0000, 0, struct.pack("<IBBB", 115200, 0, 0, 8))

    def _ctrl(self, rtype, req, val, idx, data):
        buf = array.array("B", data)
        addr = buf.buffer_info()[0] if len(buf) else 0
        pkt = struct.pack("<BBHHHI4xQ", rtype, req, val, idx, len(buf), 1000, addr)
        try:
            fcntl.ioctl(self.fd, USBDEVFS_CONTROL, pkt)
        except OSError:
            pass

    def write(self, data: bytes):
        view = memoryview(data)
        off = 0
        while off < len(data):
            chunk = view[off : off + 256].tobytes()
            buf = array.array("B", chunk)
            req = bytearray(struct.pack("<III4xQ", self.ep_out, len(chunk), 2000, buf.buffer_info()[0]))
            n = fcntl.ioctl(self.fd, USBDEVFS_BULK, req, True)
            if n <= 0:
                break
            off += n

    def read(self, timeout_ms: int = 200) -> bytes:
        buf = array.array("B", [0] * 1024)
        req = bytearray(struct.pack("<III4xQ", self.ep_in, 1024, timeout_ms, buf.buffer_info()[0]))
        try:
            n = fcntl.ioctl(self.fd, USBDEVFS_BULK, req, True)
            return buf[:n].tobytes() if n > 0 else b""
        except OSError:
            return b""

    def drain(self, wait_s: float = 0.25) -> bytes:
        out = b""
        deadline = time.monotonic() + wait_s
        while time.monotonic() < deadline:
            chunk = self.read(80)
            if chunk:
                out += chunk
                deadline = time.monotonic() + 0.15
        return out

    def raw_exec(self, code: str, timeout: float = 8.0) -> bytes:
        self.write(code.encode("utf-8") + b"\x04")
        out = b""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            chunk = self.read(150)
            if chunk:
                out += chunk
                if b"\x04>" in out:
                    break
        return out


def upload_via_repl(cdc: TermuxUsbCdc, local_bytes: bytes, remote_path: str):
    import hashlib
    local_sha = hashlib.sha256(local_bytes).hexdigest()[:16]
    chk = cdc.raw_exec(
        "import gc, hashlib, ubinascii\n"
        f"try:\n with open({remote_path!r},'rb') as _c:\n  _d = _c.read()\n print('SHA', len(_d), ubinascii.hexlify(hashlib.sha256(_d).digest()).decode()[:16])\n del _d\nexcept Exception:\n print('SHA_MISS')\n"
        "gc.collect()\n"
    ).decode("utf-8", "replace")
    if f"SHA {len(local_bytes)} {local_sha}" in chk:
        print(f"  [SKIP] {remote_path} (already up-to-date, {len(local_bytes)} bytes)", flush=True)
        return
    print(f"[USB] Writing {remote_path} ({len(local_bytes)} bytes)...", flush=True)
    parent = "/".join(remote_path.split("/")[:-1])
    if parent:
        cdc.raw_exec(f"import os\ntry:\n os.mkdir({parent!r})\nexcept OSError:\n pass\n")
    open_resp = cdc.raw_exec(
        "import gc, os, ubinascii\n"
        "try:\n f.close()\nexcept Exception:\n pass\n"
        "gc.collect()\n"
        f"try:\n os.remove({remote_path!r})\nexcept OSError:\n pass\n"
        f"f = open({remote_path!r}, 'wb')\n"
        "print('OPEN_OK')\n"
    )
    if b"OPEN_OK" not in open_resp or b"Traceback" in open_resp:
        raise RuntimeError(f"Open failed for {remote_path}: {open_resp.decode('utf-8', 'replace')}")
    chunk_sz = 240  # 240 raw -> 320 b64 chars, fits in a single 512B USB HS packet
    for i in range(0, len(local_bytes), chunk_sz):
        b64 = base64.b64encode(local_bytes[i : i + chunk_sz]).decode("ascii")
        resp = cdc.raw_exec(f"f.write(ubinascii.a2b_base64({b64!r}))\n")
        if b"Traceback" in resp:
            raise RuntimeError(f"Write failed for {remote_path}@{i}: {resp.decode('utf-8', 'replace')}")
    resp = cdc.raw_exec(f"f.close()\nimport os\nprint('SIZE', os.stat({remote_path!r})[6])\n")
    text = resp.decode("utf-8", "replace")
    if f"SIZE {len(local_bytes)}" not in text:
        raise RuntimeError(f"Size verify failed for {remote_path} (expected {len(local_bytes)}): {text}")
    print(f"  [OK] {remote_path} ({len(local_bytes)} bytes verified)", flush=True)


def main():
    p = argparse.ArgumentParser(description="Bootstrap yahboomK230Adult Wi-Fi OTA via USB-C OTG")
    p.add_argument("fd", nargs="?", type=int, help="USB file descriptor passed by termux-usb -E")
    p.add_argument("--ssid", default="", help="Wi-Fi SSID to save to /sdcard/wifi.json")
    p.add_argument("--pass", dest="password", default="", help="Wi-Fi password")
    p.add_argument("--autostart-ota", action="store_true", help="Set /sdcard/main.py to launch Wi-Fi OTA server directly")
    p.add_argument("--autostart-cam", action="store_true", help="Set /sdcard/main.py to launch Top-Right KEY (GPIO 61) Photo/TTS+MP4 camera directly")
    args = p.parse_args()

    fd = args.fd if args.fd is not None else int(os.environ.get("TERMUX_USB_FD", "-1"))
    if fd < 0:
        print("Run via termux-usb: termux-usb -r -E -e 'python3 tools/usb_bootstrap_k230.py' /dev/bus/usb/...", file=sys.stderr)
        sys.exit(1)

    cdc = TermuxUsbCdc(fd)
    # Exit any prior raw REPL, interrupt running script, drain buffer, then enter clean Raw REPL
    cdc.write(b"\x02\r\x03\x03\r\n")
    cdc.drain(0.4)
    cdc.write(b"\x01")
    banner = cdc.drain(0.4)
    print("[USB] Raw REPL banner:", banner[-120:], flush=True)

    # Backup stock Yahboom main.py once (and previous non-AdultOS main.py) with explicit close + gc for FATFS
    cdc.raw_exec(
        "import gc, os\n"
        "files = os.listdir('/sdcard')\n"
        "if 'main_stock_yahboom.py' not in files and 'main.py' in files:\n"
        " with open('/sdcard/main.py','rb') as r:\n"
        "  d = r.read()\n"
        " with open('/sdcard/main_stock_yahboom.py','wb') as w:\n"
        "  w.write(d)\n"
        " del d\n"
        " print('Backed up stock main.py -> /sdcard/main_stock_yahboom.py')\n"
        "elif 'main.py' in files:\n"
        " with open('/sdcard/main.py','rb') as r:\n"
        "  d = r.read()\n"
        " if b'FlowAI' in d:\n"
        "  with open('/sdcard/main_flowai_bak.py','wb') as w:\n"
        "   w.write(d)\n"
        "  print('Backed up FlowAI main.py -> /sdcard/main_flowai_bak.py')\n"
        " del d\n"
        "gc.collect()\n"
    )

    root = Path(__file__).resolve().parent.parent / "canmv_scripts"
    upload_via_repl(cdc, (root / "boot_switcher.py").read_bytes(), "/sdcard/scripts/boot_switcher.py")
    upload_via_repl(cdc, (root / "button_media_app.py").read_bytes(), "/sdcard/scripts/button_media_app.py")
    upload_via_repl(cdc, (root / "pro_kpu_runner.py").read_bytes(), "/sdcard/scripts/pro_kpu_runner.py")
    upload_via_repl(cdc, (root / "ota_server.py").read_bytes(), "/sdcard/scripts/ota_server.py")

    main_src = (root / ("ota_server.py" if args.autostart_ota else "button_media_app.py" if args.autostart_cam else "boot_switcher.py")).read_bytes()
    upload_via_repl(cdc, main_src, "/sdcard/main.py")

    if args.ssid:
        wifi_bytes = json.dumps({"ssid": args.ssid, "password": args.password}, indent=2).encode("utf-8")
        upload_via_repl(cdc, wifi_bytes, "/sdcard/wifi.json")

    verify = cdc.raw_exec(
        "import gc, os\n"
        "for p in ('/sdcard/main.py','/sdcard/scripts/boot_switcher.py','/sdcard/scripts/button_media_app.py','/sdcard/scripts/pro_kpu_runner.py','/sdcard/scripts/ota_server.py'):\n"
        " with open(p, 'r') as _vf:\n"
        "  _src = _vf.read()\n"
        " compile(_src, p, 'exec')\n"
        " del _src\n"
        " print('VERIFIED', p, os.stat(p)[6])\n"
        "gc.collect()\n"
    )
    vtxt = verify.decode("utf-8", "replace")
    print(vtxt)
    if "Traceback" in vtxt or "SyntaxError" in vtxt:
        raise RuntimeError(f"On-device verification failed: {vtxt}")

    # Exit Raw REPL and soft-reboot K230
    cdc.write(b"\x02\r\n")
    time.sleep(0.2)
    cdc.write(b"import machine; machine.reset()\r\n")
    print("[USB] Bootstrap complete! Yahboom K230 rebooting into yahboomK230Adult.")


if __name__ == "__main__":
    main()
