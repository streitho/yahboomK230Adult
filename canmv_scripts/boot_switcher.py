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
    from machine import FPIOA, Pin, TOUCH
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
    ("1. PRO CAM: PIC & TTS+MP4", "Top-Right KEY: Short=Photo | Long=TTS+MP4/Audio", "button_media", CYAN),
    ("2. CANMV PYTHON KPU RUNNER", "Live .kmodel + AI2D + UART JSON telemetry", "canmv_kpu", GREEN),
    ("3. WIFI OTA SERVER (:8080)", "Wireless upload of .py / .kmodel / ELF to /sdcard", "ota", (190, 120, 255)),
    ("4. NATIVE C++20 OS / REPL", "Launch /sdcard/app/yahboom_adult_os or clean REPL", "repl", AMBER),
]


EVENT_NONE = 0
EVENT_UP   = 1
EVENT_DOWN = 2
EVENT_MOVE = 3


def _ticks_ms():
    return time.ticks_ms() if hasattr(time, "ticks_ms") else int(time.monotonic() * 1000)


def _ticks_diff(a, b):
    return time.ticks_diff(a, b) if hasattr(time, "ticks_diff") else (a - b)


def _sleep_ms(ms):
    if hasattr(time, "sleep_ms"):
        time.sleep_ms(ms)
    else:
        time.sleep(ms / 1000.0)


class DebouncedTouch:
    """
    Edge-detecting debouncer for CanMV K230 `machine.TOUCH(0)` (FT6336/CST816).
    Prevents 1 finger click from registering as 2+ taps by filtering EVENT_UP/EVENT_MOVE,
    enforcing a release-quiet period, and applying a post-tap cooldown window.
    """

    def __init__(self, tp, cooldown_ms=320, release_quiet_ms=140):
        self.tp = tp
        self.cooldown_ms = cooldown_ms
        self.release_quiet_ms = release_quiet_ms
        self._down_ev = getattr(TOUCH, "EVENT_DOWN", EVENT_DOWN) if ON_K230 else EVENT_DOWN
        self._up_ev = getattr(TOUCH, "EVENT_UP", EVENT_UP) if ON_K230 else EVENT_UP
        self._move_ev = getattr(TOUCH, "EVENT_MOVE", EVENT_MOVE) if ON_K230 else EVENT_MOVE
        self._finger_down = False
        self._has_tapped = False
        self._last_tap_ms = 0
        self._last_contact_ms = 0

    def flush(self, quiet_ms=120):
        """Drain stale queued touch events before listening for input."""
        quiet_start = _ticks_ms()
        deadline = quiet_start + 800
        while _ticks_diff(_ticks_ms(), deadline) < 0:
            pts = self.tp.read(1)
            if pts:
                quiet_start = _ticks_ms()
            elif _ticks_diff(_ticks_ms(), quiet_start) >= quiet_ms:
                break
            _sleep_ms(15)
        self._finger_down = False

    def poll_tap(self, now_ms=None):
        """
        Poll touch controller once. Returns `(x, y)` ONLY ONCE on a clean finger press,
        or `None` during holds, drags, finger release (EVENT_UP), and bounce windows.
        """
        now = _ticks_ms() if now_ms is None else now_ms
        pts = self.tp.read(1)
        if not pts:
            if self._finger_down and _ticks_diff(now, self._last_contact_ms) >= self.release_quiet_ms:
                self._finger_down = False
            return None

        p = pts[0]
        ev = getattr(p, "event", self._down_ev)

        if ev == self._up_ev:
            self._finger_down = False
            return None

        if ev == EVENT_NONE:
            if self._finger_down and _ticks_diff(now, self._last_contact_ms) >= self.release_quiet_ms:
                self._finger_down = False
            return None

        self._last_contact_ms = now

        if self._finger_down:
            return None

        if ev == self._move_ev:
            self._finger_down = True
            return None

        if self._has_tapped and _ticks_diff(now, self._last_tap_ms) < self.cooldown_ms:
            self._finger_down = True
            return None

        self._finger_down = True
        self._has_tapped = True
        self._last_tap_ms = now
        return (p.x, p.y)

    def wait_release(self, timeout_ms=1500):
        """Wait until the finger lifts and residual bounce clears before changing screens."""
        t0 = _ticks_ms()
        quiet_start = None
        while _ticks_diff(_ticks_ms(), t0) < timeout_ms:
            pts = self.tp.read(1)
            if pts:
                ev = getattr(pts[0], "event", self._down_ev)
                if ev == self._up_ev:
                    self._finger_down = False
                    quiet_start = _ticks_ms()
                elif ev != EVENT_NONE:
                    quiet_start = None
            else:
                if quiet_start is None:
                    quiet_start = _ticks_ms()
                elif _ticks_diff(_ticks_ms(), quiet_start) >= self.release_quiet_ms:
                    break
            _sleep_ms(15)
        self._finger_down = False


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


def _make_top_right_key():
    """Standalone Top-Right KEY (GPIO 61, active-LOW) reader with zero ybUtils dependency."""
    try:
        fpioa = FPIOA()
        fpioa.set_function(61, FPIOA.GPIO0 + 61, ie=1, oe=0)
        return Pin(61, Pin.IN, pull=Pin.PULL_UP, drive=7)
    except Exception:
        return None


def run_boot_menu():
    if not ON_K230:
        print("[boot_switcher] Not running on K230 CanMV firmware.")
        return

    key_pin = _make_top_right_key()
    # Hold Top-Right KEY (GPIO 61) during boot to drop straight to clean REPL (safety escape)
    if key_pin is not None and key_pin.value() == 0:
        _sleep_ms(20)
        if key_pin.value() == 0:
            print("[boot_switcher] Top-Right KEY held -> dropping to clean REPL.")
            return

    Display.init(Display.ST7701, width=DISPLAY_W, height=DISPLAY_H, osd_num=2, to_ide=True)
    MediaManager.init()
    tp = TOUCH(0)
    touch = DebouncedTouch(tp)
    canvas = image.Image(DISPLAY_W, DISPLAY_H, image.ARGB8888)
    models = list_kmodels()
    draw_menu(canvas, models)
    Display.show_image(canvas)
    touch.flush()

    selected = None
    while selected is None:
        tap = touch.poll_tap()
        if tap is not None:
            _, ty = tap
            if 72 <= ty < 154:
                selected = "button_media"
            elif 166 <= ty < 248:
                selected = "canmv_kpu"
            elif 260 <= ty < 342:
                selected = "ota"
            elif 354 <= ty < 436:
                selected = "repl"
            if selected is not None:
                touch.wait_release()
        # Pressing Top-Right KEY (GPIO 61; Top-Left is hardware RST) jumps into Camera/TTS/MP4 mode
        if selected is None and key_pin is not None and key_pin.value() == 0:
            while key_pin.value() == 0:
                _sleep_ms(20)
            selected = "button_media"
        _sleep_ms(20)

    try:
        tp.deinit()
    except Exception:
        pass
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
