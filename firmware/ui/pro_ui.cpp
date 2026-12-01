#include "pro_ui.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>

namespace k230adult {

namespace {

constexpr RGB kBgPanel   {10, 15, 24};
constexpr RGB kBorder    {42, 62, 92};
constexpr RGB kCyan      {56, 189, 248};
constexpr RGB kGreen     {34, 197, 94};
constexpr RGB kAmber     {245, 158, 11};
constexpr RGB kText      {226, 232, 240};
constexpr RGB kMuted     {148, 163, 184};

void blend_pixel(FrameRGB888& f, int x, int y, RGB c, uint8_t alpha) {
    if (x < 0 || y < 0 || x >= f.width || y >= f.height) return;
    uint8_t* p = f.data.data() + (static_cast<size_t>(y) * f.width + x) * 3;
    const int inv = 255 - alpha;
    p[0] = static_cast<uint8_t>((c.r * alpha + p[0] * inv) / 255);
    p[1] = static_cast<uint8_t>((c.g * alpha + p[1] * inv) / 255);
    p[2] = static_cast<uint8_t>((c.b * alpha + p[2] * inv) / 255);
}

void fill_rect(FrameRGB888& f, int x, int y, int w, int h, RGB c, uint8_t alpha = 255) {
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(f.width, x + w);
    const int y1 = std::min(f.height, y + h);
    for (int py = y0; py < y1; ++py) {
        for (int px = x0; px < x1; ++px) {
            blend_pixel(f, px, py, c, alpha);
        }
    }
}

void draw_rect_outline(FrameRGB888& f, int x, int y, int w, int h, RGB c, int thick = 2) {
    fill_rect(f, x, y, w, thick, c);
    fill_rect(f, x, y + h - thick, w, thick, c);
    fill_rect(f, x, y, thick, h, c);
    fill_rect(f, x + w - thick, y, thick, h, c);
}

void draw_corner_brackets(FrameRGB888& f, int x, int y, int w, int h, RGB c) {
    const int len = std::max(8, std::min(w, h) / 4);
    const int t = 2;
    // Top-left
    fill_rect(f, x, y, len, t, c);
    fill_rect(f, x, y, t, len, c);
    // Top-right
    fill_rect(f, x + w - len, y, len, t, c);
    fill_rect(f, x + w - t, y, t, len, c);
    // Bottom-left
    fill_rect(f, x, y + h - t, len, t, c);
    fill_rect(f, x, y + h - len, t, len, c);
    // Bottom-right
    fill_rect(f, x + w - len, y + h - t, len, t, c);
    fill_rect(f, x + w - t, y + h - len, t, len, c);
}

// Compact 5x7 uppercase + digit + symbol bitmap glyph table
void get_glyph_5x7(char ch, uint8_t rows[7]) {
    static const uint8_t kBlank[7] = {0,0,0,0,0,0,0};
    std::copy(kBlank, kBlank + 7, rows);
    const char u = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    auto set = [&](uint8_t r0, uint8_t r1, uint8_t r2, uint8_t r3, uint8_t r4, uint8_t r5, uint8_t r6) {
        rows[0]=r0; rows[1]=r1; rows[2]=r2; rows[3]=r3; rows[4]=r4; rows[5]=r5; rows[6]=r6;
    };
    switch (u) {
        case '0': set(0x0E,0x11,0x13,0x15,0x19,0x11,0x0E); break;
        case '1': set(0x04,0x0C,0x04,0x04,0x04,0x04,0x0E); break;
        case '2': set(0x0E,0x11,0x01,0x02,0x04,0x08,0x1F); break;
        case '3': set(0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E); break;
        case '4': set(0x02,0x06,0x0A,0x12,0x1F,0x02,0x02); break;
        case '5': set(0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E); break;
        case '6': set(0x06,0x08,0x10,0x1E,0x11,0x11,0x0E); break;
        case '7': set(0x1F,0x01,0x02,0x04,0x08,0x08,0x08); break;
        case '8': set(0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E); break;
        case '9': set(0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C); break;
        case 'A': set(0x0E,0x11,0x11,0x1F,0x11,0x11,0x11); break;
        case 'B': set(0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E); break;
        case 'C': set(0x0E,0x11,0x10,0x10,0x10,0x11,0x0E); break;
        case 'D': set(0x1C,0x12,0x11,0x11,0x11,0x12,0x1C); break;
        case 'E': set(0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F); break;
        case 'F': set(0x1F,0x10,0x10,0x1E,0x10,0x10,0x10); break;
        case 'G': set(0x0E,0x11,0x10,0x17,0x11,0x11,0x0F); break;
        case 'H': set(0x11,0x11,0x11,0x1F,0x11,0x11,0x11); break;
        case 'I': set(0x0E,0x04,0x04,0x04,0x04,0x04,0x0E); break;
        case 'J': set(0x07,0x02,0x02,0x02,0x12,0x12,0x0C); break;
        case 'K': set(0x11,0x12,0x14,0x18,0x14,0x12,0x11); break;
        case 'L': set(0x10,0x10,0x10,0x10,0x10,0x10,0x1F); break;
        case 'M': set(0x11,0x1B,0x15,0x15,0x11,0x11,0x11); break;
        case 'N': set(0x11,0x19,0x15,0x13,0x11,0x11,0x11); break;
        case 'O': set(0x0E,0x11,0x11,0x11,0x11,0x11,0x0E); break;
        case 'P': set(0x1E,0x11,0x11,0x1E,0x10,0x10,0x10); break;
        case 'Q': set(0x0E,0x11,0x11,0x11,0x15,0x12,0x0D); break;
        case 'R': set(0x1E,0x11,0x11,0x1E,0x14,0x12,0x11); break;
        case 'S': set(0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E); break;
        case 'T': set(0x1F,0x04,0x04,0x04,0x04,0x04,0x04); break;
        case 'U': set(0x11,0x11,0x11,0x11,0x11,0x11,0x0E); break;
        case 'V': set(0x11,0x11,0x11,0x11,0x11,0x0A,0x04); break;
        case 'W': set(0x11,0x11,0x11,0x15,0x15,0x1B,0x11); break;
        case 'X': set(0x11,0x11,0x0A,0x04,0x0A,0x11,0x11); break;
        case 'Y': set(0x11,0x11,0x0A,0x04,0x04,0x04,0x04); break;
        case 'Z': set(0x1F,0x01,0x02,0x04,0x08,0x10,0x1F); break;
        case '.': set(0x00,0x00,0x00,0x00,0x00,0x0C,0x0C); break;
        case ':': set(0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00); break;
        case '-': set(0x00,0x00,0x00,0x1F,0x00,0x00,0x00); break;
        case '_': set(0x00,0x00,0x00,0x00,0x00,0x00,0x1F); break;
        case '/': set(0x01,0x02,0x02,0x04,0x08,0x08,0x10); break;
        case '|': set(0x04,0x04,0x04,0x04,0x04,0x04,0x04); break;
        case '%': set(0x19,0x19,0x02,0x04,0x08,0x13,0x13); break;
        case '[': set(0x0E,0x08,0x08,0x08,0x08,0x08,0x0E); break;
        case ']': set(0x0E,0x02,0x02,0x02,0x02,0x02,0x0E); break;
        default: break;
    }
}

void draw_text(FrameRGB888& f, int x, int y, const std::string& text, RGB c, int scale = 1) {
    int cx = x;
    uint8_t rows[7];
    for (char ch : text) {
        get_glyph_5x7(ch, rows);
        for (int r = 0; r < 7; ++r) {
            for (int col = 0; col < 5; ++col) {
                if (rows[r] & (1 << (4 - col))) {
                    fill_rect(f, cx + col * scale, y + r * scale, scale, scale, c);
                }
            }
        }
        cx += 6 * scale;
    }
}

} // namespace

void render_pro_hud(FrameRGB888& frame,
                    const HudState& state,
                    const std::vector<DetectionBox>& detections,
                    const std::vector<ClassResult>& classes) {
    if (!frame.valid()) return;

    // 1. Draw KPU detection overlays
    for (const auto& d : detections) {
        const RGB box_col = (d.class_id == 0) ? kCyan : ((d.class_id % 2 == 0) ? kGreen : kAmber);
        draw_rect_outline(frame, d.x, d.y, d.w, d.h, box_col, 1);
        draw_corner_brackets(frame, d.x, d.y, d.w, d.h, box_col);

        char badge[64];
        std::snprintf(badge, sizeof(badge), "%s %d%%", d.label.c_str(), static_cast<int>(d.score * 100.0f));
        const int label_w = static_cast<int>(std::string(badge).size()) * 6 + 8;
        const int label_y = std::max(38, d.y - 14);
        fill_rect(frame, d.x, label_y, label_w, 13, kBgPanel, 210);
        draw_text(frame, d.x + 4, label_y + 3, badge, box_col, 1);

        // Keypoints for pose models
        for (const auto& kp : d.keypoints) {
            if (kp.x >= 0 && kp.y >= 0) {
                fill_rect(frame, kp.x - 2, kp.y - 2, 5, 5, kGreen);
            }
        }
    }

    // 2. Top classification readout (when running a classifier)
    if (!classes.empty()) {
        const int panel_h = 16 + static_cast<int>(classes.size()) * 16;
        fill_rect(frame, 10, 44, 240, panel_h, kBgPanel, 210);
        draw_rect_outline(frame, 10, 44, 240, panel_h, kBorder, 1);
        draw_text(frame, 18, 49, "CLASSIFIER TOP-K", kCyan, 1);
        for (size_t i = 0; i < classes.size(); ++i) {
            char line[64];
            std::snprintf(line, sizeof(line), "%zu. %s %4.1f%%",
                          i + 1, classes[i].label.c_str(), classes[i].prob * 100.0f);
            draw_text(frame, 18, 63 + static_cast<int>(i) * 15, line, i == 0 ? kGreen : kText, 1);
        }
    }

    // 3. Top Tactical Telemetry Bar (36px)
    fill_rect(frame, 0, 0, frame.width, 36, kBgPanel, 225);
    fill_rect(frame, 0, 35, frame.width, 1, kBorder);

    draw_text(frame, 10, 7, "YAHBOOM K230 ADULT-OS", kCyan, 1);
    char stats[128];
    std::snprintf(stats, sizeof(stats), "FPS:%4.1f | AI2D:%4.1fMS | KPU:%4.1fMS | OBJ:%zu | DDR:%uMB",
                  state.telemetry.camera_fps,
                  state.telemetry.ai2d_ms,
                  state.telemetry.kpu_infer_ms,
                  detections.size(),
                  state.telemetry.free_ddr_mb);
    draw_text(frame, 10, 21, stats, kText, 1);

    char model_hdr[96];
    std::snprintf(model_hdr, sizeof(model_hdr), "KMODEL:%s [%s]",
                  state.active_model_id.empty() ? "NONE" : state.active_model_id.c_str(),
                  state.active_task.c_str());
    draw_text(frame, frame.width - 250, 7, model_hdr, state.telemetry.kpu_loaded ? kGreen : kAmber, 1);

    // 4. Bottom Touch Toolbar (42px, 4 buttons across 640px)
    const int bar_h = 42;
    const int bar_y = frame.height - bar_h;
    fill_rect(frame, 0, bar_y, frame.width, bar_h, kBgPanel, 230);
    fill_rect(frame, 0, bar_y, frame.width, 1, kBorder);

    const int btn_w = frame.width / 4;
    const char* labels[4] = {
        "NEXT KMODEL",
        state.stream_enabled ? "STREAM: ON" : "STREAM: OFF",
        "SNAPSHOT",
        "CANMV PYTHON"
    };
    const RGB colors[4] = {
        kCyan,
        state.stream_enabled ? kGreen : kMuted,
        kAmber,
        kText
    };
    for (int i = 0; i < 4; ++i) {
        const int bx = i * btn_w + 6;
        const int by = bar_y + 7;
        const int bw = btn_w - 12;
        const int bh = bar_h - 14;
        fill_rect(frame, bx, by, bw, bh, RGB{22, 31, 46}, 235);
        draw_rect_outline(frame, bx, by, bw, bh, colors[i], 1);
        draw_text(frame, bx + 12, by + 10, labels[i], colors[i], 1);
    }
}

HudAction hit_test_hud_touch(int x, int y, int width, int height) {
    if (y < height - 44 || y > height || x < 0 || x >= width) {
        return HudAction::None;
    }
    const int idx = std::clamp(x / std::max(1, width / 4), 0, 3);
    switch (idx) {
        case 0: return HudAction::NextModel;
        case 1: return HudAction::ToggleStream;
        case 2: return HudAction::Snapshot;
        case 3: return HudAction::LaunchCanMV;
        default: return HudAction::None;
    }
}

TouchDebouncer::TouchDebouncer(uint64_t cooldown_us, uint64_t release_timeout_us)
    : cooldown_us_(cooldown_us), release_timeout_us_(release_timeout_us) {}

void TouchDebouncer::reset() {
    finger_down_ = false;
    has_tapped_ = false;
    last_tap_us_ = 0;
    last_contact_us_ = 0;
}

bool TouchDebouncer::accept_tap(const TouchEvent& ev, uint64_t now_us) {
    const bool is_up = (ev.event == TouchEventType::Up);
    if (is_up) {
        finger_down_ = false;
        return false;
    }

    const bool is_contact = ev.pressed ||
                            ev.event == TouchEventType::Down ||
                            ev.event == TouchEventType::Move;
    if (!is_contact) {
        if (finger_down_ && now_us >= last_contact_us_ &&
            (now_us - last_contact_us_) >= release_timeout_us_) {
            finger_down_ = false;
        }
        return false;
    }

    last_contact_us_ = now_us;

    if (finger_down_) {
        // Finger is still held down (or dragging) from the current touch
        return false;
    }

    if (ev.event == TouchEventType::Move) {
        // Mid-drag contact without an initial Down edge; latch without firing a tap
        finger_down_ = true;
        return false;
    }

    if (has_tapped_ && now_us >= last_tap_us_ && (now_us - last_tap_us_) < cooldown_us_) {
        // Suppress capacitive bounce within cooldown window
        finger_down_ = true;
        return false;
    }

    finger_down_ = true;
    has_tapped_ = true;
    last_tap_us_ = now_us;
    return true;
}

bool save_frame_ppm(const FrameRGB888& frame, const std::string& path) {
    if (!frame.valid()) return false;
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    ofs << "P6\n" << frame.width << " " << frame.height << "\n255\n";
    ofs.write(reinterpret_cast<const char*>(frame.data.data()),
              static_cast<std::streamsize>(frame.data.size()));
    return ofs.good();
}

} // namespace k230adult
