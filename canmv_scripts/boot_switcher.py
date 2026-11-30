"""
yahboomK230Adult — Hybrid RT-Smart + CanMV MicroPython Pro Boot Switcher.

Replaces Yahboom's stock educational launcher on `/sdcard/main.py` with a clean
dark 640x480 developer menu for the Yahboom K230 (ST7701 MIPI-DSI + touch):
  1. Launch Native C++20 AdultOS (`/sdcard/app/yahboom_adult_os`) — full speed KPU+AI2D+HTTP
  2. Launch CanMV Pro KPU Vision Runner (`pro_kpu_runner.py`)
  3. Drop straight to clean MicroPython REPL / CanMV IDE mode
"""
import gc
import os
import sys
import time

try:
    import image
    from media.display import Display
    from media.media import MediaManager
    from machine import TOUCH
    ON_K230 = True
except ImportError:
    ON_K230 = False

DISPLAY_W = 640
DISPLAY_H = 480
NATIVE_ELF = "/sdcard/app/yahboom_adult_os"

BG = (11, 15, 23)
PANEL = (19, 26, 38)
BORDER = (42, 62, 92)
CYAN = (56, 189, 248)
GREEN = (34, 197, 94)
AMBER = (245, 158, 11)
TEXT = (226, 232, 240)

MENU_ITEMS = [
    ("1. PRO CAM: PIC & TTS+MP4", "Left Btn: Short=Photo SD | Long=TTS + MP4/Audio", "button_media", CYAN),
    ("2. CANMV PYTHON KPU RUNNER", "Live .kmodel + AI2D + UART JSON telemetry", "canmv_kpu", GREEN),
    ("3. WIFI OTA SERVER (:8080)", "Wireless upload of .py / .kmodel / ELF to /sdcard", "ota", (190, 120, 255)),
    ("4. NATIVE C++20 OS / REPL", "Launch /sdcard/app/yahboom_adult_os or clean REPL", "repl", AMBER),
]


def list_kmodels():
    found = []
    for d in ("/sdcard/models", "/sdcard/kmodel"):
        try:
            for f in sorted(os.listdir(d)):
                if f.endswith(".kmodel"):
                    found.append(f"{d}/{f}")
        except OSError:
            pass
    return found


def draw_menu(canvas, models):
    canvas.clear()
    canvas.draw_rectangle(0, 0, DISPLAY_W, DISPLAY_H, color=BG, fill=True)
    canvas.draw_rectangle(0, 0, DISPLAY_W, 56, color=PANEL, fill=True)
    canvas.draw_line(0, 56, DISPLAY_W, 56, color=BORDER, thickness=2)
    canvas.draw_string_advanced(18, 12, 24, "yahboomK230Adult  |  PRO BOOT", color=CYAN)
    canvas.draw_string_advanced(
        420, 20, 14, f"kmodels: {len(models)}  free: {gc.mem_free() // 1024}KB", color=TEXT
    )

    y = 72
    for title, subtitle, _, accent in MENU_ITEMS:
        canvas.draw_rectangle(24, y, DISPLAY_W - 48, 82, color=PANEL, fill=True)
        canvas.draw_rectangle(24, y, DISPLAY_W - 48, 82, color=accent, thickness=2)
        canvas.draw_string_advanced(42, y + 14, 20, title, color=accent)
        canvas.draw_string_advanced(42, y + 46, 14, subtitle, color=TEXT)
        y += 94

    canvas.draw_string_advanced(
        24, DISPLAY_H - 30, 14,
        "Hardware: K230 RV64GC+RVV1.0 | GC2093 CSI2 | ST7701 640x480",
        color=(148, 163, 184),
    )


def run_boot_menu():
    if not ON_K230:
        print("[boot_switcher] Not running on K230 CanMV firmware.")
        return

    # Hold hardware key during boot to drop straight to clean REPL (safety escape)
    try:
        from ybUtils.YbKey import YbKey
        if YbKey().is_pressed():
            time.sleep_ms(20)
            if YbKey().is_pressed():
                print("[boot_switcher] Hardware key held -> dropping to clean REPL.")
                return
    except Exception:
        pass

    Display.init(Display.ST7701, width=DISPLAY_W, height=DISPLAY_H, osd_num=2, to_ide=True)
    MediaManager.init()
    tp = TOUCH(0)
    canvas = image.Image(DISPLAY_W, DISPLAY_H, image.ARGB8888)
    models = list_kmodels()
    draw_menu(canvas, models)
    Display.show_image(canvas)

    selected = None
    while selected is None:
        pts = tp.read(1)
        if pts:
            p = pts[0]
            ty = p.y
            if 72 <= ty < 154:
                selected = "button_media"
            elif 166 <= ty < 248:
                selected = "canmv_kpu"
            elif 260 <= ty < 342:
                selected = "ota"
            elif 354 <= ty < 436:
                selected = "repl"
        # Pressing Left Button (GPIO 61) from boot menu jumps straight into Camera/TTS/MP4 mode
        try:
            from ybUtils.YbKey import YbKey
            if YbKey().is_pressed():
                selected = "button_media"
        except Exception:
            pass
        time.sleep_ms(30)

    Display.deinit()
    MediaManager.deinit()
    gc.collect()

    if selected == "button_media":
        sys.path.insert(0, "/sdcard/scripts")
        import button_media_app
        button_media_app.main()
    elif selected == "canmv_kpu":
        sys.path.insert(0, "/sdcard/scripts")
        import pro_kpu_runner
        pro_kpu_runner.main()
    elif selected == "ota":
        sys.path.insert(0, "/sdcard/scripts")
        import ota_server
        ota_server.run_ota_server()
    else:
        print("[boot_switcher] Clean CanMV MicroPython REPL ready (or run /sdcard/app/yahboom_adult_os).")


if __name__ == "__main__":
    run_boot_menu()
