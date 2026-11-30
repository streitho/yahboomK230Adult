#include "streamer.hpp"

#include <arpa/inet.h>
#include <cstdio>
#include <cstring>
#include <netinet/in.h>
#include <sstream>
#include <sys/socket.h>
#include <unistd.h>

namespace k230adult {

namespace {

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else out += c;
    }
    return out;
}

void send_all(int fd, const void* data, size_t len) {
    const uint8_t* ptr = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = ::send(fd, ptr + sent, len - sent, 0);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
}

void send_http(int fd, int code, const char* content_type, const std::string& body) {
    const char* status = (code == 200) ? "OK" : (code == 404 ? "Not Found" : "Bad Request");
    std::ostringstream oss;
    oss << "HTTP/1.1 " << code << " " << status << "\r\n"
        << "Access-Control-Allow-Origin: *\r\n"
        << "Content-Type: " << content_type << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Connection: close\r\n\r\n";
    const std::string hdr = oss.str();
    send_all(fd, hdr.data(), hdr.size());
    if (!body.empty()) send_all(fd, body.data(), body.size());
}

} // namespace

VisionHttpServer::~VisionHttpServer() {
    stop();
}

bool VisionHttpServer::start(int http_port,
                             LoadModelCb on_load_model,
                             LaunchCanMvCb on_launch_canmv) {
    stop();
    on_load_model_ = std::move(on_load_model);
    on_launch_canmv_ = std::move(on_launch_canmv);

    server_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd_ < 0) return false;

    int opt = 1;
    ::setsockopt(server_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(static_cast<uint16_t>(http_port));

    if (::bind(server_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(server_fd_);
        server_fd_ = -1;
        return false;
    }

    socklen_t slen = sizeof(addr);
    if (::getsockname(server_fd_, reinterpret_cast<sockaddr*>(&addr), &slen) == 0) {
        bound_port_ = ntohs(addr.sin_port);
    } else {
        bound_port_ = http_port;
    }

    if (::listen(server_fd_, 8) < 0) {
        ::close(server_fd_);
        server_fd_ = -1;
        return false;
    }

    running_.store(true);
    accept_thread_ = std::thread(&VisionHttpServer::accept_loop, this);
    std::printf("[HTTP] Vision control & telemetry server listening on :%d\n", bound_port_);
    return true;
}

void VisionHttpServer::stop() {
    running_.store(false);
    if (server_fd_ >= 0) {
        ::shutdown(server_fd_, SHUT_RDWR);
        ::close(server_fd_);
        server_fd_ = -1;
    }
    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }
}

void VisionHttpServer::publish_state(const SystemTelemetry& telemetry,
                                     const std::vector<ModelManifest>& models,
                                     const std::vector<DetectionBox>& detections,
                                     const std::vector<ClassResult>& classes,
                                     const FrameRGB888& latest_frame) {
    std::lock_guard<std::mutex> lk(data_mu_);
    telemetry_ = telemetry;
    models_ = models;
    detections_ = detections;
    classes_ = classes;
    latest_frame_ = latest_frame;
}

void VisionHttpServer::accept_loop() {
    while (running_.load()) {
        sockaddr_in cli{};
        socklen_t clen = sizeof(cli);
        int cfd = ::accept(server_fd_, reinterpret_cast<sockaddr*>(&cli), &clen);
        if (cfd < 0) {
            if (!running_.load()) break;
            continue;
        }
        handle_client(cfd);
        ::close(cfd);
    }
}

void VisionHttpServer::handle_client(int client_fd) {
    char buf[4096];
    ssize_t n = ::recv(client_fd, buf, sizeof(buf) - 1, 0);
    if (n <= 0) return;
    buf[n] = '\0';

    std::string req(buf, static_cast<size_t>(n));
    const size_t eol = req.find("\r\n");
    const std::string line = (eol == std::string::npos) ? req : req.substr(0, eol);

    std::istringstream iss(line);
    std::string method, path;
    iss >> method >> path;

    std::string body;
    const size_t hdr_end = req.find("\r\n\r\n");
    if (hdr_end != std::string::npos) {
        body = req.substr(hdr_end + 4);
    }

    if (method == "GET" && path == "/api/status") {
        send_http(client_fd, 200, "application/json", build_status_json());
    } else if (method == "GET" && path == "/api/models") {
        send_http(client_fd, 200, "application/json", build_models_json());
    } else if (method == "GET" && path == "/api/detections") {
        send_http(client_fd, 200, "application/json", build_detections_json());
    } else if (method == "GET" && path == "/frame.ppm") {
        std::string ppm;
        {
            std::lock_guard<std::mutex> lk(data_mu_);
            if (latest_frame_.valid()) {
                std::ostringstream hdr;
                hdr << "P6\n" << latest_frame_.width << " " << latest_frame_.height << "\n255\n";
                ppm = hdr.str();
                ppm.append(reinterpret_cast<const char*>(latest_frame_.data.data()), latest_frame_.data.size());
            }
        }
        if (ppm.empty()) {
            send_http(client_fd, 404, "text/plain", "No frame available");
        } else {
            send_http(client_fd, 200, "image/x-portable-pixmap", ppm);
        }
    } else if (method == "POST" && path == "/api/model/load") {
        const bool ok = on_load_model_ ? on_load_model_(body) : false;
        send_http(client_fd, ok ? 200 : 400, "application/json",
                  ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"load failed\"}");
    } else if (method == "POST" && path == "/api/canmv") {
        const bool ok = on_launch_canmv_ ? on_launch_canmv_(body) : false;
        send_http(client_fd, ok ? 200 : 400, "application/json",
                  ok ? "{\"ok\":true}" : "{\"ok\":false}");
    } else if (method == "GET" && (path == "/" || path == "/index.html")) {
        const std::string html =
            "<!doctype html><html><head><title>Yahboom K230 AdultOS</title>"
            "<style>body{background:#0b0f17;color:#e2e8f0;font-family:monospace;padding:16px}"
            "pre{background:#131a26;padding:12px;border-radius:8px;border:1px solid #253249}</style>"
            "</head><body><h2>Yahboom K230 AdultOS — C++20 KPU/AI2D + CanMV Hybrid</h2>"
            "<pre id='s'>Loading...</pre><pre id='d'></pre>"
            "<script>async function tick(){document.getElementById('s').textContent="
            "JSON.stringify(await (await fetch('/api/status')).json(),null,2);"
            "document.getElementById('d').textContent="
            "JSON.stringify(await (await fetch('/api/detections')).json(),null,2);}"
            "setInterval(tick,500);tick();</script></body></html>";
        send_http(client_fd, 200, "text/html; charset=utf-8", html);
    } else {
        send_http(client_fd, 404, "application/json", "{\"error\":\"not_found\"}");
    }
}

std::string VisionHttpServer::build_status_json() {
    std::lock_guard<std::mutex> lk(data_mu_);
    std::ostringstream oss;
    oss << "{"
        << "\"board\":\"" << json_escape(telemetry_.board_name) << "\","
        << "\"mode\":\"" << json_escape(telemetry_.runtime_mode) << "\","
        << "\"fps\":" << telemetry_.camera_fps << ","
        << "\"ai2d_ms\":" << telemetry_.ai2d_ms << ","
        << "\"kpu_ms\":" << telemetry_.kpu_infer_ms << ","
        << "\"free_ddr_mb\":" << telemetry_.free_ddr_mb << ","
        << "\"total_ddr_mb\":" << telemetry_.total_ddr_mb << ","
        << "\"kpu_loaded\":" << (telemetry_.kpu_loaded ? "true" : "false") << ","
        << "\"active_model\":\"" << json_escape(telemetry_.active_model) << "\","
        << "\"detections\":" << detections_.size()
        << "}";
    return oss.str();
}

std::string VisionHttpServer::build_models_json() {
    std::lock_guard<std::mutex> lk(data_mu_);
    std::ostringstream oss;
    oss << "{\"models\":[";
    for (size_t i = 0; i < models_.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "{\"id\":\"" << json_escape(models_[i].id)
            << "\",\"task\":\"" << task_to_string(models_[i].task)
            << "\",\"input\":[" << models_[i].input_w << "," << models_[i].input_h << "]}";
    }
    oss << "]}";
    return oss.str();
}

std::string VisionHttpServer::build_detections_json() {
    std::lock_guard<std::mutex> lk(data_mu_);
    std::ostringstream oss;
    oss << "{\"detections\":[";
    for (size_t i = 0; i < detections_.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& d = detections_[i];
        oss << "{\"x\":" << d.x << ",\"y\":" << d.y << ",\"w\":" << d.w << ",\"h\":" << d.h
            << ",\"class_id\":" << d.class_id << ",\"label\":\"" << json_escape(d.label)
            << "\",\"score\":" << d.score << "}";
    }
    oss << "],\"classes\":[";
    for (size_t i = 0; i < classes_.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "{\"class_id\":" << classes_[i].class_id
            << ",\"label\":\"" << json_escape(classes_[i].label)
            << "\",\"prob\":" << classes_[i].prob << "}";
    }
    oss << "]}";
    return oss.str();
}

} // namespace k230adult
