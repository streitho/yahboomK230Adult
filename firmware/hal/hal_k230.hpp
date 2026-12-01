#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace k230adult {

// Yahboom K230 hardware constants (matches k230_canmv_yahboom_defconfig)
constexpr int DISPLAY_WIDTH  = 640;
constexpr int DISPLAY_HEIGHT = 480;
constexpr int CAMERA_WIDTH   = 640;
constexpr int CAMERA_HEIGHT  = 480;
constexpr const char* DEFAULT_MODELS_DIR  = "/sdcard/models";
constexpr const char* DEFAULT_SCRIPTS_DIR = "/sdcard/scripts";
constexpr const char* DEFAULT_SNAPS_DIR   = "/sdcard/captures";

struct FrameRGB888 {
    int width = 0;
    int height = 0;
    uint64_t timestamp_us = 0;
    std::vector<uint8_t> data; // RGB888 tightly packed (width * height * 3)

    bool valid() const {
        return width > 0 && height > 0 &&
               data.size() == static_cast<size_t>(width) * static_cast<size_t>(height) * 3;
    }
};

enum class TouchEventType : uint8_t {
    None = 0, // RT_TOUCH_EVENT_NONE
    Up   = 1, // RT_TOUCH_EVENT_UP
    Down = 2, // RT_TOUCH_EVENT_DOWN
    Move = 3  // RT_TOUCH_EVENT_MOVE
};

struct TouchEvent {
    int x = 0;
    int y = 0;
    bool pressed = false;
    TouchEventType event = TouchEventType::None;
    uint64_t timestamp_us = 0;
};

struct SystemTelemetry {
    std::string board_name = "Yahboom K230 (RV64GC+RVV1.0)";
    std::string runtime_mode = "RT-Smart + CanMV Hybrid";
    float camera_fps = 0.0f;
    float kpu_infer_ms = 0.0f;
    float ai2d_ms = 0.0f;
    uint32_t free_ddr_mb = 0;
    uint32_t total_ddr_mb = 1024;
    float cpu_temp_c = 42.0f;
    bool kpu_loaded = false;
    std::string active_model;
    std::string ip_address = "0.0.0.0";
};

struct TensorBuffer {
    std::string name;
    std::vector<int64_t> shape;
    std::vector<float> data;
};

struct LetterboxTransform {
    int src_w = 0;
    int src_h = 0;
    int dst_w = 0;
    int dst_h = 0;
    float scale = 1.0f;
    int pad_left = 0;
    int pad_top = 0;
    int pad_right = 0;
    int pad_bottom = 0;
};

class IK230Hal {
public:
    virtual ~IK230Hal() = default;

    // Lifecycle
    virtual bool init(int cam_w, int cam_h, int disp_w, int disp_h) = 0;
    virtual void shutdown() = 0;

    // Camera (GC2093 MIPI-CSI2 on i2c4 / Reset GPIO 62)
    virtual bool capture_frame(FrameRGB888& out_frame) = 0;

    // Display (ST7701 640x480 MIPI-DSI / Reset GPIO 22) + Capacitive Touch
    virtual bool present_frame(const FrameRGB888& frame) = 0;
    virtual TouchEvent poll_touch() = 0;

    // KPU (.kmodel) + Hardware AI2D
    virtual bool load_kmodel(const std::string& kmodel_path,
                             int expected_in_w, int expected_in_h) = 0;
    virtual void unload_kmodel() = 0;
    virtual bool run_kpu_with_ai2d(const FrameRGB888& src_rgb,
                                   int in_w, int in_h,
                                   uint8_t pad_val,
                                   bool bgr_input,
                                   LetterboxTransform& out_xform,
                                   std::vector<TensorBuffer>& out_tensors,
                                   float& out_ai2d_ms,
                                   float& out_kpu_ms) = 0;

    // Hardware I/O & Hybrid CanMV MicroPython Handoff
    virtual int uart_write(const std::string& data) = 0;
    virtual std::string uart_read(int max_bytes) = 0;
    virtual SystemTelemetry query_telemetry() = 0;
    virtual bool launch_canmv_python(const std::string& script_path) = 0;
};

// Factory implemented by hal_k230_target.cpp (on K230) or hal_host_sim.cpp (on Host)
IK230Hal* create_k230_hal();

// Utility wall-clock monotonic timestamp in microseconds
uint64_t monotonic_us();

} // namespace k230adult
