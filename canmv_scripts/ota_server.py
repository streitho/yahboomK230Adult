"""
yahboomK230Adult — On-Device Wi-Fi OTA & File Upload Server (Port 8080) for Yahboom K230.
Runs natively on CanMV MicroPython so you can push `.py` scripts, `.kmodel`/`.kcfg` models,
and native C++ ELF binaries to `/sdcard/` wirelessly over your phone's hotspot.
"""
import gc
import json
import os
import socket
import time

try:
    import network
    import image
    from media.display import Display
    from media.media import MediaManager
    ON_K230 = True
except ImportError:
    ON_K230 = False

WIFI_CFG_PATH = "/sdcard/wifi.json"
YB_SYS_CFG_PATH = "/sdcard/configs/sys_config.json"
OTA_PORT = 8080
DISPLAY_W = 640
DISPLAY_H = 480


def load_wifi_config():
    try:
        with open(WIFI_CFG_PATH, "r") as f:
            cfg = json.loads(f.read())
            if cfg.get("ssid"):
                return cfg
    except OSError:
        pass
    try:
        with open(YB_SYS_CFG_PATH, "r") as f:
            yb = json.loads(f.read())
            wlan = yb.get("WLAN", {})
            if wlan.get("SSID"):
                return {"ssid": wlan.get("SSID", ""), "password": wlan.get("PASSWORD", "")}
    except OSError:
        pass
    return {"ssid": "", "password": ""}


def ensure_parent_dirs(path):
    parts = [p for p in path.split("/") if p]
    cur = ""
    for p in parts[:-1]:
        cur += "/" + p
        try:
            os.mkdir(cur)
        except OSError:
            pass


def connect_wifi():
    if not ON_K230:
        return "127.0.0.1"
    sta = network.WLAN(network.STA_IF)
    sta.active(True)
    if sta.isconnected():
        return sta.ifconfig()[0]
    cfg = load_wifi_config()
    ssid = cfg.get("ssid", "")
    pwd = cfg.get("password", "")
    if ssid:
        print(f"[OTA] Connecting Wi-Fi SSID={ssid} ...")
        sta.connect(ssid, pwd)
        for _ in range(40):
            if sta.isconnected():
                break
            time.sleep_ms(250)
    return sta.ifconfig()[0] if sta.isconnected() else "0.0.0.0"


def show_ota_screen(ip, last_msg="Waiting for Wi-Fi OTA upload..."):
    if not ON_K230:
        return
    try:
        canvas = image.Image(DISPLAY_W, DISPLAY_H, image.ARGB8888)
        canvas.draw_rectangle(0, 0, DISPLAY_W, DISPLAY_H, color=(11, 15, 23), fill=True)
        canvas.draw_rectangle(0, 0, DISPLAY_W, 56, color=(19, 26, 38), fill=True)
        canvas.draw_string_advanced(20, 14, 24, "yahboomK230Adult | WIFI OTA", color=(56, 189, 248))
        canvas.draw_rectangle(24, 90, DISPLAY_W - 48, 120, color=(19, 26, 38), fill=True)
        canvas.draw_rectangle(24, 90, DISPLAY_W - 48, 120, color=(34, 197, 94), thickness=2)
        canvas.draw_string_advanced(44, 108, 20, f"ENDPOINT: http://{ip}:{OTA_PORT}", color=(34, 197, 94))
        canvas.draw_string_advanced(44, 148, 16, "POST /api/upload?path=/sdcard/...", color=(226, 232, 240))
        canvas.draw_string_advanced(44, 176, 16, f"Free RAM: {gc.mem_free() // 1024} KB", color=(148, 163, 184))
        canvas.draw_string_advanced(24, 240, 18, last_msg[:56], color=(245, 158, 11))
        Display.show_image(canvas)
    except Exception as e:
        print("[OTA] HUD err:", e)


def parse_query(qs):
    out = {}
    for pair in qs.split("&"):
        if "=" in pair:
            k, v = pair.split("=", 1)
            out[k] = v.replace("%2F", "/").replace("%2f", "/")
    return out


def send_http(conn, status, ctype, body):
    if isinstance(body, str):
        body = body.encode("utf-8")
    hdr = (
        "HTTP/1.1 " + str(status) + "\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Content-Type: " + str(ctype) + "\r\n"
        "Content-Length: " + str(len(body)) + "\r\n"
        "Connection: close\r\n\r\n"
    ).encode("utf-8")
    conn.sendall(hdr)
    if body:
        conn.sendall(body)


def run_ota_server(port=OTA_PORT):
    if ON_K230:
        Display.init(Display.ST7701, width=DISPLAY_W, height=DISPLAY_H, osd_num=2, to_ide=True)
        MediaManager.init()

    ip = connect_wifi()
    print(f"[OTA] Ready on http://{ip}:{port}")
    show_ota_screen(ip, "OTA server active — push files with ota_push.py")

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", port))
    srv.listen(4)

    try:
        while True:
            conn, addr = srv.accept()
            conn.settimeout(15)
            try:
                raw = b""
                while b"\r\n\r\n" not in raw:
                    chunk = conn.recv(1024)
                    if not chunk:
                        break
                    raw += chunk
                    if len(raw) > 8192:
                        break
                if b"\r\n\r\n" not in raw:
                    conn.close()
                    continue

                hdr_bytes, rest = raw.split(b"\r\n\r\n", 1)
                lines = hdr_bytes.decode("utf-8", "ignore").split("\r\n")
                parts = lines[0].split(" ")
                method = parts[0] if len(parts) > 0 else "GET"
                target = parts[1] if len(parts) > 1 else "/"
                path = target.split("?", 1)[0]
                qs = target.split("?", 1)[1] if "?" in target else ""
                query = parse_query(qs)

                clen = 0
                for l in lines[1:]:
                    if l.lower().startswith("content-length:"):
                        clen = int(l.split(":", 1)[1].strip())

                if method == "GET" and path == "/api/status":
                    info = {
                        "device": "Yahboom K230",
                        "os": "yahboomK230Adult",
                        "ip": ip,
                        "port": port,
                        "free_ram_kb": gc.mem_free() // 1024 if hasattr(gc, "mem_free") else 0,
                    }
                    send_http(conn, "200 OK", "application/json", json.dumps(info))

                elif method == "GET" and path == "/api/ls":
                    d = query.get("dir", "/sdcard")
                    try:
                        files = sorted(os.listdir(d))
                    except OSError:
                        files = []
                    send_http(conn, "200 OK", "application/json", json.dumps({"dir": d, "files": files}))

                elif method == "POST" and path == "/api/upload":
                    dst = query.get("path", "/sdcard/uploaded.bin")
                    ensure_parent_dirs(dst)
                    written = 0
                    with open(dst, "wb") as f:
                        if rest:
                            f.write(rest)
                            written += len(rest)
                        while written < clen:
                            chunk = conn.recv(min(4096, clen - written))
                            if not chunk:
                                break
                            f.write(chunk)
                            written += len(chunk)
                    msg = f"Uploaded {dst} ({written} B)"
                    print("[OTA]", msg)
                    show_ota_screen(ip, msg)
                    send_http(conn, "200 OK", "application/json", json.dumps({"ok": True, "path": dst, "bytes": written}))

                elif method == "POST" and path == "/api/reboot":
                    send_http(conn, "200 OK", "application/json", '{"ok":true,"rebooting":true}')
                    conn.close()
                    time.sleep_ms(300)
                    import machine
                    machine.reset()

                elif method == "GET" and path == "/":
                    html = (
                        "<html><body style='background:#0b0f17;color:#e2e8f0;font-family:monospace;padding:20px'>"
                        "<h2>Yahboom K230 AdultOS — Wi-Fi OTA</h2>"
                        + f"<p>IP: {ip}:{port}</p>"
                        + "<p>Use <code>python3 tools/ota_push.py --host " + ip + " push ...</code></p>"
                        + "</body></html>"
                    )
                    send_http(conn, "200 OK", "text/html", html)
                else:
                    send_http(conn, "404 Not Found", "application/json", '{"error":"not_found"}')
            except Exception as e:
                print("[OTA] client err:", e)
            finally:
                try:
                    conn.close()
                except Exception:
                    pass
                gc.collect()
    finally:
        srv.close()
        if ON_K230:
            Display.deinit()
            MediaManager.deinit()


if __name__ == "__main__":
    run_ota_server()
