"""
yahboomK230Adult — Hybrid CanMV MicroPython Pro KPU + AI2D Runner.
Shares `/sdcard/models/` and `.kcfg`/`.mud` manifests with the native C++20 AdultOS ELF.
Targets Yahboom K230: GC2093 CSI2 -> AI2D -> 6 TOPS KPU -> ST7701 640x480 + UART JSON.
"""
import gc
import json
import os
import time

try:
    import nncase_runtime as nn
    import ulab.numpy as np
    from media.display import Display
    from media.media import MediaManager
    from media.sensor import Sensor
    from machine import FPIOA, UART
    ON_K230 = True
except ImportError:
    ON_K230 = False

MODELS_DIRS = ("/sdcard/models", "/sdcard/kmodel")
DISPLAY_W = 640
DISPLAY_H = 480


def load_manifest(kmodel_path):
    cfg = {
        "model": kmodel_path,
        "task": "yolo11",
        "input_width": 640,
        "input_height": 640,
        "conf_threshold": 0.45,
        "iou_threshold": 0.45,
    }
    stem = kmodel_path[:-7] if kmodel_path.endswith(".kmodel") else kmodel_path
    for ext in (".kcfg", ".mud"):
        p = stem + ext
        try:
            with open(p, "r") as f:
                for raw in f:
                    line = raw.strip()
                    if not line or line.startswith("#") or line.startswith("[") or "=" not in line:
                        continue
                    k, v = [x.strip() for x in line.split("=", 1)]
                    kl = k.lower()
                    if kl in ("input_width", "width"):
                        cfg["input_width"] = int(v)
                    elif kl in ("input_height", "height"):
                        cfg["input_height"] = int(v)
                    elif kl in ("conf_threshold", "conf"):
                        cfg["conf_threshold"] = float(v)
                    elif kl in ("iou_threshold", "iou"):
                        cfg["iou_threshold"] = float(v)
                    elif kl in ("task", "model_type"):
                        cfg["task"] = v.lower()
            break
        except OSError:
            pass
    return cfg


def init_uart1():
    fpioa = FPIOA()
    fpioa.set_function(3, FPIOA.UART1_TXD)
    fpioa.set_function(4, FPIOA.UART1_RXD)
    return UART(UART.UART1, baudrate=115200, bits=UART.EIGHTBITS, parity=UART.PARITY_NONE, stop=UART.STOPBITS_ONE)


def main(kmodel_name=None):
    if not ON_K230:
        print("[pro_kpu_runner] Requires Kendryte K230 CanMV runtime.")
        return

    kmodels = []
    for d in MODELS_DIRS:
        try:
            for f in sorted(os.listdir(d)):
                if f.endswith(".kmodel"):
                    kmodels.append(f"{d}/{f}")
        except OSError:
            pass
    if not kmodels:
        raise RuntimeError(f"No .kmodel files found in {MODELS_DIRS}")

    kmodel_path = kmodels[0]
    if kmodel_name:
        for p in kmodels:
            if p.endswith("/" + kmodel_name) or p == kmodel_name:
                kmodel_path = p
                break
    else:
        for pref in ("yolov8n_320.kmodel", "yolov8n_224.kmodel", "person_detect_yolov5n.kmodel"):
            for p in kmodels:
                if p.endswith("/" + pref):
                    kmodel_path = p
                    break
            if kmodel_path.endswith("/" + pref):
                break
    chosen = kmodel_path.split("/")[-1]
    cfg = load_manifest(kmodel_path)
    if "320" in chosen:
        cfg["input_width"] = 320
        cfg["input_height"] = 320
    elif "224" in chosen:
        cfg["input_width"] = 224
        cfg["input_height"] = 224
    in_w, in_h = cfg["input_width"], cfg["input_height"]

    kpu = nn.kpu()
    kpu.load_kmodel(kmodel_path)
    ai2d = nn.ai2d()
    ai2d.set_dtype(nn.ai2d_format.NCHW_FMT, nn.ai2d_format.NCHW_FMT, np.uint8, np.uint8)
    ai2d.set_resize_param(True, nn.interp_method.tf_bilinear, nn.interp_mode.half_pixel)
    ai2d_builder = ai2d.build([1, 3, DISPLAY_H, DISPLAY_W], [1, 3, in_h, in_w])

    sensor = Sensor(id=2)  # GC2093 on CSI2 for Yahboom K230
    sensor.reset()
    sensor.set_framesize(width=DISPLAY_W, height=DISPLAY_H, chn=0)
    sensor.set_pixformat(Sensor.RGB888, chn=0)
    sensor.set_framesize(width=DISPLAY_W, height=DISPLAY_H, chn=1)
    sensor.set_pixformat(Sensor.RGBP888, chn=1)

    Display.init(Display.ST7701, width=DISPLAY_W, height=DISPLAY_H, osd_num=2, to_ide=True)
    MediaManager.init()
    sensor.run()
    uart = init_uart1()
    clock = time.clock()

    print(f"[pro_kpu_runner] Running {chosen} ({in_w}x{in_h}) on K230 KPU + AI2D")
    try:
        while True:
            clock.tick()
            disp_img = sensor.snapshot(chn=0)
            rgbp_img = sensor.snapshot(chn=1)

            t0 = time.ticks_ms()
            in_tensor = nn.from_numpy(rgbp_img.to_numpy_ref())
            ai2d_out = ai2d_builder.run(in_tensor)
            kpu.set_input_tensor(0, ai2d_out)
            kpu.run()
            infer_ms = time.ticks_diff(time.ticks_ms(), t0)

            out0 = kpu.get_output_tensor(0).to_numpy()
            fps = clock.fps()
            disp_img.draw_string_advanced(
                10, 8, 18,
                f"ADULT-PY | {chosen} | {fps:4.1f} FPS | {infer_ms}ms | out={out0.shape}",
                color=(56, 189, 248),
            )
            Display.show_image(disp_img)
            uart.write(json.dumps({"model": chosen, "fps": round(fps, 1), "ms": infer_ms}) + "\n")
            gc.collect()
    finally:
        sensor.stop()
        Display.deinit()
        MediaManager.deinit()


if __name__ == "__main__":
    main()
