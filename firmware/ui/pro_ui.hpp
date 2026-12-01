#pragma once

#include "../core/postprocess.hpp"
#include "../hal/hal_k230.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace k230adult {

struct RGB {
    uint8_t r;
    uint8_t g;
    uint8_t b;
};

enum class HudAction {
    None,
    NextModel,
    ToggleStream,
    Snapshot,
    LaunchCanMV
};

struct HudState {
    SystemTelemetry telemetry;
    std::string active_model_id;
    std::string active_task;
    bool stream_enabled = true;
    int stream_port = 8080;
    size_t num_models = 0;
    float conf_threshold = 0.45f;
};

// Render grown-up dark tactical HUD + detection/classification overlays onto a 640x480 RGB888 frame
void render_pro_hud(FrameRGB888& frame,
                    const HudState& state,
                    const std::vector<DetectionBox>& detections,
                    const std::vector<ClassResult>& classes);

// Map capacitive touch (x, y) on the 640x480 ST7701 display to a bottom toolbar action
HudAction hit_test_hud_touch(int x, int y, int width = DISPLAY_WIDTH, int height = DISPLAY_HEIGHT);

// Edge-detecting touch debouncer preventing 1 finger click from triggering multiple taps
// (filters DOWN+MOVE+UP multi-event streams, frame-rate holds, and capacitive release bounce).
class TouchDebouncer {
public:
    explicit TouchDebouncer(uint64_t cooldown_us = 300000ULL,
                            uint64_t release_timeout_us = 120000ULL);

    bool accept_tap(const TouchEvent& ev, uint64_t now_us);
    void reset();

private:
    uint64_t cooldown_us_;
    uint64_t release_timeout_us_;
    bool finger_down_ = false;
    bool has_tapped_ = false;
    uint64_t last_tap_us_ = 0;
    uint64_t last_contact_us_ = 0;
};

// Save RGB888 frame as binary PPM (P6) for zero-dependency snapshots / CI artifacts
bool save_frame_ppm(const FrameRGB888& frame, const std::string& path);

} // namespace k230adult
