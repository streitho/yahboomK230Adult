# yahboomK230Adult — Pro C++20 KPU/AI2D OS & Hybrid CanMV Firmware for Yahboom K230

Replaces Yahboom's stock educational launcher on the **Yahboom K230** (Kendryte K230 RV64GC + RVV 1.0, 6 TOPS KPU, 1 GB LPDDR4, 2.4" 640×480 ST7701 MIPI-DSI touch LCD, GC2093 MIPI-CSI2 + AF camera) with a clean, grown-up **C++20 RT-Smart + CanMV MicroPython Hybrid** vision platform.

---

## Architecture

- **Native C++20 Vision Core (`firmware/`)** — Compiles for both real Kendryte K230 (`-DK230_TARGET` with `libmpp` + `libnncase` + `librtsmart_hal`) and native Host Simulator (`make test` on Android/Termux/Linux/macOS):
  - **Hardware HAL** (`firmware/hal/hal_k230_target.cpp`, `hal_host_sim.cpp`) — Drives GC2093 CSI2 (`i2c4`, Reset GPIO 62), ST7701 640×480 MIPI-DSI (`Reset GPIO 22`), capacitive touch, UART1, and 6 TOPS `nncase` KPU.
  - **AI2D Letterbox Pipeline** (`firmware/core/ai2d_pipeline.*`) — Aspect-preserving letterbox resize, padding, and RGB/BGR NCHW conversion.
  - **Dynamic `.kmodel` Discovery & Manifests** (`firmware/core/model_manifest.*`) — Auto-scans `/sdcard/models/` for `.kmodel` + optional `.kcfg`/`.mud` descriptors with runtime hot-swapping.
  - **C++20 Post-Processors** (`firmware/core/postprocess.*`) — YOLO11, YOLOv8, YOLOv5, YOLO-Pose (17 keypoints), and Softmax Classifier with class-aware NMS.
  - **640×480 Pro Tactical HUD** (`firmware/ui/pro_ui.*`) — Dark industrial telemetry bar, corner-bracket detections, and 4 touch toolbar controls (`NEXT KMODEL`, `STREAM`, `SNAPSHOT`, `CANMV PYTHON`).
  - **HTTP Control & Telemetry Server (`port 8080`)** (`firmware/net/streamer.*`) — `/api/status`, `/api/models`, `/api/detections`, `/api/model/load`, `/api/canmv`, and `/frame.ppm`.
- **Hybrid CanMV MicroPython Backend (`canmv_scripts/`)**:
  - `boot_switcher.py` — Clean 640×480 touchscreen boot selector between Native C++20 AdultOS, CanMV Python KPU Runner, and clean REPL.
  - `pro_kpu_runner.py` — CanMV MicroPython KPU + AI2D + UART JSON telemetry runner sharing `/sdcard/models/`.
- **Official `k230_rtos_sdk` Overlay & Cloud Firmware Builder (`sdk_overlay/` + `.github/workflows/`)**:
  - `sdk_overlay/configs/k230_canmv_yahboom_adult_defconfig`
  - `scripts/apply_sdk_overlay.sh`
  - `.github/workflows/build_k230_firmware.yml` — Automated host CI tests + optional one-click full flashable `sysimage-sdcard.img` build.
- **Model Compiler & Remote CLI (`tools/`)**:
  - `tools/onnx_to_kmodel.py` — ONNX → nncase 2.x K230 `.kmodel` (INT8/UINT8/INT16 PTQ) + `.kcfg` generator.
  - `tools/k230_cli.py` — Zero-dependency remote CLI for telemetry, hot-swapping `.kmodel`, snapshots, and CanMV switching.

---

## Quick Start

### 1. Build & Run Host Simulator + Unit Tests Locally
```bash
make -j7 test
./build/yahboom_adult_os --frames 10 --port 8080 --dump-ppm build/hud_preview.ppm
```

### 2. Compile an ONNX Model to K230 `.kmodel` + `.kcfg`
```bash
python3 tools/onnx_to_kmodel.py yolo11n.onnx --task yolo11 --imgsz 640 --quant uint8 --out-dir dist_models
```

### 3. Build Bootable Yahboom K230 SD-Card Image
Either trigger the **Build & Verify yahboomK230Adult Firmware** GitHub Action with `build_full_sdcard_img = true`, or apply locally to a synced `kendryte/k230_rtos_sdk` tree:
```bash
./scripts/apply_sdk_overlay.sh /path/to/k230_rtos_sdk
cd /path/to/k230_rtos_sdk
make dl_toolchain
make k230_canmv_yahboom_adult_defconfig
make -j$(nproc)
```
