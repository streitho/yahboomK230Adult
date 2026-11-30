#ifndef K230_TARGET

#include "hal_k230.hpp"
#include "../core/ai2d_pipeline.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

namespace k230adult {

uint64_t monotonic_us() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

/**
 * Native Host Simulator HAL (compiles & runs on Android/Termux/Linux/macOS)
 * Emulates GC2093 640x480 sensor, ST7701 touch display, hardware AI2D letterbox,
 * and Kendryte K230 6 TOPS KPU output tensors for local development and CI tests.
 */
class HostSimHal final : public IK230Hal {
public:
    bool init(int cam_w, int cam_h, int disp_w, int disp_h) override {
        cam_w_ = cam_w;
        cam_h_ = cam_h;
        disp_w_ = disp_w;
        disp_h_ = disp_h;
        frame_idx_ = 0;
        std::printf("[HOST_SIM] Yahboom K230 simulator ready (%dx%d cam -> %dx%d ST7701)\n",
                    cam_w_, cam_h_, disp_w_, disp_h_);
        return true;
    }

    void shutdown() override {
        unload_kmodel();
    }

    bool capture_frame(FrameRGB888& out_frame) override {
        out_frame.width = cam_w_;
        out_frame.height = cam_h_;
        out_frame.timestamp_us = monotonic_us();
        out_frame.data.resize(static_cast<size_t>(cam_w_) * cam_h_ * 3);

        // Generate a crisp dark-slate tactical test pattern with moving target box
        const int phase = static_cast<int>((frame_idx_ * 4) % std::max(1, cam_w_ - 140));
        const int obj_x = 40 + phase;
        const int obj_y = cam_h_ / 3 + static_cast<int>(40.0 * std::sin(frame_idx_ * 0.08));

        for (int y = 0; y < cam_h_; ++y) {
            uint8_t* row = out_frame.data.data() + static_cast<size_t>(y) * cam_w_ * 3;
            for (int x = 0; x < cam_w_; ++x) {
                const bool grid = ((x % 40) == 0) || ((y % 40) == 0);
                uint8_t r = grid ? 24 : 14;
                uint8_t g = grid ? 36 : 20;
                uint8_t b = grid ? 52 : 30;

                if (x >= obj_x && x < obj_x + 110 && y >= obj_y && y < obj_y + 130) {
                    r = 45; g = 140; b = 210;
                }
                row[x * 3 + 0] = r;
                row[x * 3 + 1] = g;
                row[x * 3 + 2] = b;
            }
        }
        sim_target_x_ = obj_x;
        sim_target_y_ = obj_y;
        ++frame_idx_;
        return true;
    }

    bool present_frame(const FrameRGB888& frame) override {
        last_presented_ = frame;
        return true;
    }

    TouchEvent poll_touch() override {
        return TouchEvent{};
    }

    bool load_kmodel(const std::string& kmodel_path, int expected_in_w, int expected_in_h) override {
        unload_kmodel();
        // Accept either real file on disk or virtual simulator model tag ("sim://...")
        if (kmodel_path.rfind("sim://", 0) != 0 && !std::filesystem::exists(kmodel_path)) {
            std::fprintf(stderr, "[HOST_SIM] Model not found: %s\n", kmodel_path.c_str());
            return false;
        }
        kmodel_loaded_ = true;
        active_model_ = kmodel_path;
        in_w_ = expected_in_w;
        in_h_ = expected_in_h;
        std::printf("[HOST_SIM] Loaded kmodel: %s (%dx%d)\n", kmodel_path.c_str(), in_w_, in_h_);
        return true;
    }

    void unload_kmodel() override {
        kmodel_loaded_ = false;
        active_model_.clear();
    }

    bool run_kpu_with_ai2d(const FrameRGB888& src_rgb,
                           int in_w, int in_h,
                           uint8_t pad_val,
                           bool bgr_input,
                           LetterboxTransform& out_xform,
                           std::vector<TensorBuffer>& out_tensors,
                           float& out_ai2d_ms,
                           float& out_kpu_ms) override {
        if (!kmodel_loaded_ || !src_rgb.valid()) return false;

        const uint64_t t0 = monotonic_us();
        std::vector<uint8_t> nchw_u8;
        ai2d_letterbox_rgb_to_nchw_u8(src_rgb, in_w, in_h, pad_val, bgr_input, out_xform, nchw_u8);
        const uint64_t t1 = monotonic_us();
        out_ai2d_ms = static_cast<float>(t1 - t0) / 1000.0f;

        // Emit a valid YOLO11-format [1, 84, 4] tensor tracking the synthetic target
        const int num_classes = 80;
        const int num_boxes = 4;
        TensorBuffer tb;
        tb.name = "output0";
        tb.shape = {1, 4 + num_classes, num_boxes};
        tb.data.assign(static_cast<size_t>((4 + num_classes) * num_boxes), 0.01f);

        const float cx = (static_cast<float>(sim_target_x_ + 55) * out_xform.scale) + out_xform.pad_left;
        const float cy = (static_cast<float>(sim_target_y_ + 65) * out_xform.scale) + out_xform.pad_top;
        const float bw = 110.0f * out_xform.scale;
        const float bh = 130.0f * out_xform.scale;

        tb.data[0 * num_boxes + 0] = cx;
        tb.data[1 * num_boxes + 0] = cy;
        tb.data[2 * num_boxes + 0] = bw;
        tb.data[3 * num_boxes + 0] = bh;
        tb.data[(4 + 0) * num_boxes + 0] = 0.92f; // class 0 ("person")

        const uint64_t t2 = monotonic_us();
        out_kpu_ms = std::max(0.4f, static_cast<float>(t2 - t1) / 1000.0f);
        last_ai2d_ms_ = out_ai2d_ms;
        last_kpu_ms_  = out_kpu_ms;
        out_tensors.clear();
        out_tensors.push_back(std::move(tb));
        return true;
    }

    int uart_write(const std::string& data) override {
        uart_tx_log_ += data;
        return static_cast<int>(data.size());
    }

    std::string uart_read(int) override { return {}; }

    SystemTelemetry query_telemetry() override {
        SystemTelemetry st;
        st.board_name = "Yahboom K230 [HOST SIM]";
        st.runtime_mode = "Host Sim (RT-Smart + CanMV Hybrid)";
        st.ai2d_ms = last_ai2d_ms_;
        st.kpu_infer_ms = last_kpu_ms_;
        st.kpu_loaded = kmodel_loaded_;
        st.active_model = active_model_;
        st.free_ddr_mb = 812;
        st.total_ddr_mb = 1024;
        st.cpu_temp_c = 41.5f;
        st.ip_address = "127.0.0.1";
        return st;
    }

    bool launch_canmv_python(const std::string& script_path) override {
        std::printf("[HOST_SIM] CanMV MicroPython handoff requested: %s\n", script_path.c_str());
        return true;
    }

private:
    int cam_w_ = CAMERA_WIDTH;
    int cam_h_ = CAMERA_HEIGHT;
    int disp_w_ = DISPLAY_WIDTH;
    int disp_h_ = DISPLAY_HEIGHT;
    uint64_t frame_idx_ = 0;
    int sim_target_x_ = 100;
    int sim_target_y_ = 140;
    bool kmodel_loaded_ = false;
    std::string active_model_;
    int in_w_ = 640;
    int in_h_ = 640;
    float last_ai2d_ms_ = 0.0f;
    float last_kpu_ms_ = 0.0f;
    std::string uart_tx_log_;
    FrameRGB888 last_presented_;
};

IK230Hal* create_k230_hal() {
    return new HostSimHal();
}

} // namespace k230adult

#endif // !K230_TARGET
