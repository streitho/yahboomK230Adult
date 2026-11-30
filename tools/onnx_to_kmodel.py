#!/usr/bin/env python3
"""
ONNX -> Kendryte K230 `.kmodel` compiler + `.kcfg` manifest generator (nncase 2.x).
Produces INT8/FP16 `.kmodel` files ready to drop into `/sdcard/models/` on Yahboom K230.
"""
import argparse
import glob
import os
import sys
from pathlib import Path


def write_kcfg(out_dir: Path, stem: str, kmodel_name: str, task: str, imgsz: int, labels_path: str = ""):
    kcfg = out_dir / f"{stem}.kcfg"
    lines = [
        "[basic]",
        f"model = {kmodel_name}",
        "",
        "[extra]",
        f"task = {task}",
        f"input_width = {imgsz}",
        f"input_height = {imgsz}",
        "input_type = rgb",
        "pad_value = 114",
        "conf_threshold = 0.45",
        "iou_threshold = 0.45",
    ]
    if labels_path:
        lines.append(f"labels = {labels_path}")
    kcfg.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"[OK] Wrote manifest: {kcfg}")


def compile_kmodel(onnx_path: Path, out_kmodel: Path, imgsz: int, quant: str, calib_dir: str):
    try:
        import nncase
        import numpy as np
    except ImportError:
        print(
            "Error: `nncase` (2.x) + `nncase-kpu` are required to compile .kmodel binaries.\n"
            "Install on x86_64 Linux: pip install nncase nncase-kpu onnx",
            file=sys.stderr,
        )
        sys.exit(1)

    compile_opts = nncase.CompileOptions()
    compile_opts.target = "k230"
    compile_opts.preprocess = True
    compile_opts.swapRB = False
    compile_opts.input_shape = [1, 3, imgsz, imgsz]
    compile_opts.input_type = "uint8"
    compile_opts.input_range = [0, 255]
    compile_opts.mean = [0.0, 0.0, 0.0]
    compile_opts.std = [255.0, 255.0, 255.0]
    compile_opts.input_layout = "NCHW"
    compile_opts.output_layout = "NCHW"
    compile_opts.quant_type = quant  # "uint8" | "int8" | "int16"

    compiler = nncase.Compiler(compile_opts)
    import_opts = nncase.ImportOptions()
    compiler.import_onnx(onnx_path.read_bytes(), import_opts)

    if quant in ("uint8", "int8", "int16"):
        ptq_opts = nncase.PTQTensorOptions()
        samples = []
        if calib_dir and os.path.isdir(calib_dir):
            from PIL import Image
            for p in sorted(glob.glob(os.path.join(calib_dir, "*")))[:32]:
                try:
                    im = Image.open(p).convert("RGB").resize((imgsz, imgsz))
                    arr = np.transpose(np.asarray(im, dtype=np.uint8), (2, 0, 1))[None, ...]
                    samples.append([arr])
                except Exception:
                    pass
        if not samples:
            print("[WARN] No --calib-dir images found; using 8 synthetic calibration frames.")
            rng = np.random.default_rng(42)
            samples = [[rng.integers(0, 256, size=(1, 3, imgsz, imgsz), dtype=np.uint8)] for _ in range(8)]
        ptq_opts.samples_count = len(samples)
        ptq_opts.set_tensor_data(samples)
        compiler.use_ptq(ptq_opts)

    compiler.compile()
    out_kmodel.write_bytes(compiler.gencode_tobytes())
    print(f"[OK] Compiled K230 kmodel: {out_kmodel} ({out_kmodel.stat().st_size / 1e6:.2f} MB)")


def main():
    p = argparse.ArgumentParser(description="Compile ONNX -> Yahboom K230 .kmodel + .kcfg manifest")
    p.add_argument("onnx", help="Input .onnx model path")
    p.add_argument("--task", default="yolo11", choices=["yolo11", "yolov8", "yolov5", "yolo_pose", "classifier", "generic"])
    p.add_argument("--imgsz", type=int, default=640)
    p.add_argument("--quant", default="uint8", choices=["uint8", "int8", "int16", "float32"])
    p.add_argument("--calib-dir", default="", help="Folder of calibration images for INT8 PTQ")
    p.add_argument("--labels", default="", help="Optional labels.txt filename")
    p.add_argument("--out-dir", default="./dist_models")
    p.add_argument("--manifest-only", action="store_true", help="Only generate .kcfg manifest without invoking nncase")
    args = p.parse_args()

    src = Path(args.onnx)
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    out_kmodel = out_dir / f"{src.stem}.kmodel"

    if not args.manifest_only:
        if not src.exists():
            print(f"Error: ONNX file not found: {src}", file=sys.stderr)
            sys.exit(1)
        compile_kmodel(src, out_kmodel, args.imgsz, args.quant, args.calib_dir)

    write_kcfg(out_dir, src.stem, out_kmodel.name, args.task, args.imgsz, args.labels)


if __name__ == "__main__":
    main()
