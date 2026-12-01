#include "core/ai2d_pipeline.hpp"
#include "core/model_manifest.hpp"
#include "core/postprocess.hpp"
#include "hal/hal_k230.hpp"
#include "net/streamer.hpp"
#include "ui/pro_ui.hpp"

#include <arpa/inet.h>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sys/socket.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace k230adult;

static void test_ai2d_letterbox() {
    FrameRGB888 src;
    src.width = 640;
    src.height = 480;
    src.data.assign(640 * 480 * 3, 200);

    LetterboxTransform xf{};
    std::vector<uint8_t> nchw;
    ai2d_letterbox_rgb_to_nchw_u8(src, 640, 640, 114, false, xf, nchw);

    assert(std::fabs(xf.scale - 1.0f) < 1e-4f);
    assert(xf.pad_left == 0 && xf.pad_right == 0);
    assert(xf.pad_top == 80 && xf.pad_bottom == 80);
    assert(nchw.size() == 3 * 640 * 640);
    // Top padded row must equal pad_val (114)
    assert(nchw[0] == 114);
    // Active interior pixel must equal 200
    assert(nchw[85 * 640 + 100] == 200);
    std::printf("[PASS] test_ai2d_letterbox\n");
}

static void test_yolo_and_classifier_postprocess() {
    LetterboxTransform xf = compute_letterbox(640, 480, 640, 640);
    TensorBuffer t;
    t.shape = {1, 84, 3};
    t.data.assign(84 * 3, 0.01f);

    // Box 0 & Box 1 overlap (same class -> NMS should keep only Box 0)
    t.data[0 * 3 + 0] = 320.0f; t.data[1 * 3 + 0] = 320.0f;
    t.data[2 * 3 + 0] = 100.0f; t.data[3 * 3 + 0] = 100.0f;
    t.data[(4 + 2) * 3 + 0] = 0.91f; // car

    t.data[0 * 3 + 1] = 322.0f; t.data[1 * 3 + 1] = 321.0f;
    t.data[2 * 3 + 1] = 98.0f;  t.data[3 * 3 + 1] = 99.0f;
    t.data[(4 + 2) * 3 + 1] = 0.72f; // car duplicate

    // Box 2 different class
    t.data[0 * 3 + 2] = 100.0f; t.data[1 * 3 + 2] = 200.0f;
    t.data[2 * 3 + 2] = 60.0f;  t.data[3 * 3 + 2] = 80.0f;
    t.data[(4 + 0) * 3 + 2] = 0.85f; // person

    auto dets = decode_yolo_detections(t, ModelTask::Yolo11, xf, 0.45f, 0.45f, coco80_labels());
    assert(dets.size() == 2);
    assert(dets[0].label == "car" && dets[0].score > 0.90f);
    assert(dets[1].label == "person" && dets[1].score > 0.84f);

    // Classifier softmax test
    TensorBuffer ct;
    ct.shape = {1, 3};
    ct.data = {1.0f, 3.0f, 0.5f};
    auto cls = decode_classification(ct, 2, true, {"cat", "dog", "bird"});
    assert(cls.size() == 2);
    assert(cls[0].label == "dog" && cls[0].prob > 0.80f);
    std::printf("[PASS] test_yolo_and_classifier_postprocess\n");
}

static void test_manifest_discovery() {
    const fs::path tmp = fs::temp_directory_path() / "k230adult_test_models";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    {
        std::ofstream(tmp / "yolo11n.kmodel") << "MOCK_KMODEL";
        std::ofstream(tmp / "yolo11n.kcfg")
            << "[basic]\nmodel = yolo11n.kmodel\n[extra]\ntask = yolo11\ninput_width = 320\ninput_height = 320\n";
        std::ofstream(tmp / "mobilenetv2.kmodel") << "MOCK_KMODEL2";
    }
    auto models = discover_models(tmp.string());
    assert(models.size() == 2);
    bool found_yolo = false, found_cls = false;
    for (const auto& m : models) {
        if (m.id == "yolo11n") {
            found_yolo = (m.task == ModelTask::Yolo11 && m.input_w == 320);
        }
        if (m.id == "mobilenetv2") {
            found_cls = (m.task == ModelTask::Classifier && m.input_w == 224);
        }
    }
    assert(found_yolo && found_cls);
    fs::remove_all(tmp);
    std::printf("[PASS] test_manifest_discovery\n");
}

static void test_hud_and_http_server() {
    FrameRGB888 f;
    f.width = DISPLAY_WIDTH;
    f.height = DISPLAY_HEIGHT;
    f.data.assign(DISPLAY_WIDTH * DISPLAY_HEIGHT * 3, 15);

    HudState hud;
    hud.active_model_id = "yolo11n";
    hud.active_task = "yolo11";
    hud.telemetry.camera_fps = 30.0f;
    hud.telemetry.kpu_loaded = true;
    hud.telemetry.free_ddr_mb = 780;

    std::vector<DetectionBox> dets{{120, 100, 140, 160, 0, 0.93f, "person", {}}};
    render_pro_hud(f, hud, dets, {});
    assert(hit_test_hud_touch(40, 460) == HudAction::NextModel);
    assert(hit_test_hud_touch(580, 460) == HudAction::LaunchCanMV);

    VisionHttpServer srv;
    assert(srv.start(0, [](const std::string&) { return true; }, [](const std::string&) { return true; }));
    srv.publish_state(hud.telemetry, {}, dets, {}, f);

    // Localhost HTTP GET /api/status smoke test
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(srv.bound_port()));
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    assert(::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    const std::string req = "GET /api/status HTTP/1.1\r\nHost: localhost\r\n\r\n";
    ::send(fd, req.data(), req.size(), 0);
    std::string resp;
    char buf[1024];
    for (;;) {
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        resp.append(buf, static_cast<size_t>(n));
    }
    ::close(fd);
    assert(!resp.empty());
    assert(resp.find("200 OK") != std::string::npos);
    assert(resp.find("\"detections\":1") != std::string::npos);
    srv.stop();
    std::printf("[PASS] test_hud_and_http_server\n");
}

static void test_touch_debouncer() {
    TouchDebouncer db(300000ULL, 120000ULL);
    auto mk = [](TouchEventType t, bool pressed) {
        TouchEvent e;
        e.x = 50;
        e.y = 460;
        e.event = t;
        e.pressed = pressed;
        return e;
    };

    // 1. Orphan UP or MOVE must never trigger a tap
    assert(!db.accept_tap(mk(TouchEventType::Up, false), 100000ULL));
    assert(!db.accept_tap(mk(TouchEventType::Move, true), 130000ULL));
    assert(!db.accept_tap(mk(TouchEventType::Up, false), 160000ULL));

    // 2. Normal 1-finger click (DOWN -> MOVE -> MOVE -> UP) must fire exactly once
    assert(db.accept_tap(mk(TouchEventType::Down, true), 500000ULL));
    assert(!db.accept_tap(mk(TouchEventType::Move, true), 533000ULL));
    assert(!db.accept_tap(mk(TouchEventType::Move, true), 566000ULL));
    assert(!db.accept_tap(mk(TouchEventType::Up, false), 600000ULL));

    // 3. Capacitive bounce 50ms after lift (still within 300ms cooldown) must be ignored
    assert(!db.accept_tap(mk(TouchEventType::Down, true), 650000ULL));
    assert(!db.accept_tap(mk(TouchEventType::Up, false), 680000ULL));

    // 4. Genuine second tap after release + cooldown (>300ms from 500ms) must fire once
    assert(db.accept_tap(mk(TouchEventType::Down, true), 900000ULL));
    // Brief I2C dropout (30ms < 120ms release timeout) followed by continued contact must not re-fire
    assert(!db.accept_tap(mk(TouchEventType::None, false), 930000ULL));
    assert(!db.accept_tap(mk(TouchEventType::Down, true), 960000ULL));
    assert(!db.accept_tap(mk(TouchEventType::Up, false), 1000000ULL));

    std::printf("[PASS] test_touch_debouncer\n");
}

int main() {
    test_ai2d_letterbox();
    test_yolo_and_classifier_postprocess();
    test_manifest_discovery();
    test_hud_and_http_server();
    test_touch_debouncer();
    std::printf("ALL yahboomK230Adult CORE TESTS PASSED!\n");
    return 0;
}
