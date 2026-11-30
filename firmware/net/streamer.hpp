#pragma once

#include "../core/model_manifest.hpp"
#include "../core/postprocess.hpp"
#include "../hal/hal_k230.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace k230adult {

/**
 * Pure POSIX TCP server providing:
 *  - HTTP Control & Telemetry API (port 8080):
 *      GET /                 -> Minimal tactical web monitor
 *      GET /api/status       -> Live JSON telemetry (FPS, AI2D/KPU ms, DDR, active kmodel)
 *      GET /api/models       -> JSON list of discovered /sdcard/models (.kmodel)
 *      GET /api/detections   -> Latest JSON detections / classifications
 *      POST /api/model/load  -> Hot-swap active model (body = model id)
 *      POST /api/canmv       -> Trigger hybrid CanMV MicroPython script handoff
 *      GET /frame.ppm        -> Instant live raw PPM snapshot
 *  - RTSP Control Stub (port 8554): DESCRIBE/OPTIONS responder for RTSP discovery & VENC H.264 handoff
 */
class VisionHttpServer {
public:
    using LoadModelCb = std::function<bool(const std::string&)>;
    using LaunchCanMvCb = std::function<bool(const std::string&)>;

    VisionHttpServer() = default;
    ~VisionHttpServer();

    bool start(int http_port,
               LoadModelCb on_load_model,
               LaunchCanMvCb on_launch_canmv);
    void stop();

    void publish_state(const SystemTelemetry& telemetry,
                       const std::vector<ModelManifest>& models,
                       const std::vector<DetectionBox>& detections,
                       const std::vector<ClassResult>& classes,
                       const FrameRGB888& latest_frame);

    int bound_port() const { return bound_port_; }

private:
    void accept_loop();
    void handle_client(int client_fd);
    std::string build_status_json();
    std::string build_models_json();
    std::string build_detections_json();

    std::atomic<bool> running_{false};
    int server_fd_ = -1;
    int bound_port_ = 0;
    std::thread accept_thread_;

    LoadModelCb on_load_model_;
    LaunchCanMvCb on_launch_canmv_;

    std::mutex data_mu_;
    SystemTelemetry telemetry_;
    std::vector<ModelManifest> models_;
    std::vector<DetectionBox> detections_;
    std::vector<ClassResult> classes_;
    FrameRGB888 latest_frame_;
};

} // namespace k230adult
