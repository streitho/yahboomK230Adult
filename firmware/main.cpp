#include "core/ai2d_pipeline.hpp"
#include "core/model_manifest.hpp"
#include "core/postprocess.hpp"
#include "hal/hal_k230.hpp"
#include "net/streamer.hpp"
#include "ui/pro_ui.hpp"

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {
std::atomic<bool> g_running{true};
void handle_signal(int) { g_running.store(false); }
} // namespace

int main(int argc, char** argv) {
    using namespace k230adult;

    std::string models_dir = DEFAULT_MODELS_DIR;
    std::string explicit_model;
    std::string dump_ppm;
    int http_port = 8080;
    int max_frames = 0; // 0 = run forever

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--models-dir" && i + 1 < argc) models_dir = argv[++i];
        else if (arg == "--model" && i + 1 < argc) explicit_model = argv[++i];
        else if (arg == "--port" && i + 1 < argc) http_port = std::stoi(argv[++i]);
        else if (arg == "--frames" && i + 1 < argc) max_frames = std::stoi(argv[++i]);
        else if (arg == "--dump-ppm" && i + 1 < argc) dump_ppm = argv[++i];
        else if (arg == "--help" || arg == "-h") {
            std::printf("yahboomK230Adult — Native C++20 KPU/AI2D OS (RT-Smart + CanMV Hybrid)\n"
                        "Usage: yahboom_adult_os [--models-dir /sdcard/models] [--model <id>] "
                        "[--port 8080] [--frames N] [--dump-ppm out.ppm]\n");
            return 0;
        }
    }

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    std::unique_ptr<IK230Hal> hal(create_k230_hal());
    if (!hal->init(CAMERA_WIDTH, CAMERA_HEIGHT, DISPLAY_WIDTH, DISPLAY_HEIGHT)) {
        std::fprintf(stderr, "[FATAL] Failed to initialize Yahboom K230 HAL\n");
        return 1;
    }

    std::vector<ModelManifest> models = discover_models(models_dir);
    if (models.empty()) {
        // Fallback simulator model so host/first-boot runs cleanly even before SD models are copied
        ModelManifest sim;
        sim.id = "yolo11n_sim";
        sim.kmodel_path = "sim://yolo11n";
        sim.task = ModelTask::Yolo11;
        sim.input_w = 640;
        sim.input_h = 640;
        sim.labels = coco80_labels();
        models.push_back(std::move(sim));
    }

    size_t active_idx = 0;
    auto load_by_index = [&](size_t idx) -> bool {
        if (idx >= models.size()) return false;
        const auto& m = models[idx];
        if (hal->load_kmodel(m.kmodel_path, m.input_w, m.input_h)) {
            active_idx = idx;
            return true;
        }
        return false;
    };

    if (!explicit_model.empty()) {
        for (size_t i = 0; i < models.size(); ++i) {
            if (models[i].id == explicit_model) { active_idx = i; break; }
        }
    }
    load_by_index(active_idx);

    std::atomic<bool> canmv_requested{false};
    std::string canmv_script;

    VisionHttpServer http;
    http.start(
        http_port,
        [&](const std::string& id) {
            for (size_t i = 0; i < models.size(); ++i) {
                if (models[i].id == id) return load_by_index(i);
            }
            return false;
        },
        [&](const std::string& script) {
            canmv_script = script;
            canmv_requested.store(true);
            return true;
        });

    bool stream_enabled = true;
    int frame_count = 0;
    uint64_t fps_t0 = monotonic_us();
    int fps_frames = 0;
    float measured_fps = 0.0f;

    FrameRGB888 frame;
    std::vector<TensorBuffer> outputs;
    std::vector<DetectionBox> detections;
    std::vector<ClassResult> classes;
    LetterboxTransform xform{};
    TouchDebouncer touch_debouncer;

    while (g_running.load()) {
        if (canmv_requested.exchange(false)) {
            hal->launch_canmv_python(canmv_script);
        }

        if (!hal->capture_frame(frame)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        const auto& active = models[active_idx];
        float ai2d_ms = 0.0f, kpu_ms = 0.0f;
        detections.clear();
        classes.clear();

        if (hal->run_kpu_with_ai2d(frame, active.input_w, active.input_h,
                                   active.pad_value, active.bgr_input,
                                   xform, outputs, ai2d_ms, kpu_ms) &&
            !outputs.empty()) {
            if (active.task == ModelTask::Classifier) {
                classes = decode_classification(outputs[0], 3, true, active.labels);
            } else if (active.task != ModelTask::Generic) {
                detections = decode_yolo_detections(
                    outputs[0], active.task, xform,
                    active.conf_threshold, active.iou_threshold, active.labels);
            }
        }

        ++fps_frames;
        const uint64_t now = monotonic_us();
        if (now - fps_t0 >= 500000ULL) {
            measured_fps = static_cast<float>(fps_frames) * 1e6f / static_cast<float>(now - fps_t0);
            fps_frames = 0;
            fps_t0 = now;
        }

        SystemTelemetry tel = hal->query_telemetry();
        tel.camera_fps = measured_fps > 0.0f ? measured_fps : 30.0f;
        tel.ai2d_ms = ai2d_ms;
        tel.kpu_infer_ms = kpu_ms;

        HudState hud;
        hud.telemetry = tel;
        hud.active_model_id = active.id;
        hud.active_task = task_to_string(active.task);
        hud.stream_enabled = stream_enabled;
        hud.stream_port = http.bound_port();
        hud.num_models = models.size();
        hud.conf_threshold = active.conf_threshold;

        render_pro_hud(frame, hud, detections, classes);
        hal->present_frame(frame);

        if (stream_enabled) {
            http.publish_state(tel, models, detections, classes, frame);
        }

        // Poll capacitive touchscreen on ST7701 640x480 panel (debounced: 1 click = 1 tap)
        const TouchEvent tv = hal->poll_touch();
        if (touch_debouncer.accept_tap(tv, now)) {
            switch (hit_test_hud_touch(tv.x, tv.y, frame.width, frame.height)) {
                case HudAction::NextModel:
                    if (models.size() > 1) load_by_index((active_idx + 1) % models.size());
                    break;
                case HudAction::ToggleStream:
                    stream_enabled = !stream_enabled;
                    break;
                case HudAction::Snapshot: {
                    std::error_code ec;
                    fs::create_directories(DEFAULT_SNAPS_DIR, ec);
                    save_frame_ppm(frame, std::string(DEFAULT_SNAPS_DIR) + "/snap_" + std::to_string(frame_count) + ".ppm");
                    break;
                }
                case HudAction::LaunchCanMV:
                    hal->launch_canmv_python("/sdcard/scripts/boot_switcher.py");
                    break;
                case HudAction::None:
                    break;
            }
        }

        if (!dump_ppm.empty() && frame_count == 2) {
            save_frame_ppm(frame, dump_ppm);
            std::printf("[MAIN] Saved HUD verification frame to %s\n", dump_ppm.c_str());
        }

        ++frame_count;
        if (max_frames > 0 && frame_count >= max_frames) break;
    }

    http.stop();
    hal->shutdown();
    std::printf("[MAIN] yahboomK230Adult exited cleanly after %d frames.\n", frame_count);
    return 0;
}
