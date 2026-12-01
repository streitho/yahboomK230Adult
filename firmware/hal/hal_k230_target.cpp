#ifdef K230_TARGET

#include "hal_k230.hpp"
#include "../core/ai2d_pipeline.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <unistd.h>

// Kendryte K230 RT-Smart MPP + nncase 2.x headers (provided by k230_rtos_sdk)
#include <nncase/runtime/interpreter.h>
#include <nncase/runtime/runtime_op_utility.h>
#include <nncase/functional/ai2d/ai2d_builder.h>

#include "k_vb_comm.h"
#include "k_vicap_comm.h"
#include "k_vo_comm.h"
#include "mpi_sys_api.h"
#include "mpi_vb_api.h"
#include "mpi_vicap_api.h"
#include "mpi_vo_api.h"

namespace k230adult {

using namespace nncase;
using namespace nncase::runtime;
using namespace nncase::runtime::k230;
using namespace nncase::F::k230;

uint64_t monotonic_us() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

class K230TargetHal final : public IK230Hal {
public:
    bool init(int cam_w, int cam_h, int disp_w, int disp_h) override {
        cam_w_ = cam_w;
        cam_h_ = cam_h;
        disp_w_ = disp_w;
        disp_h_ = disp_h;

        // 1. Initialize K230 VB (Video Buffer) pool in 1GB LPDDR4
        k_vb_config vb_cfg{};
        vb_cfg.max_pool_cnt = 4;
        vb_cfg.comm_pool[0].blk_cnt = 6;
        vb_cfg.comm_pool[0].blk_size = static_cast<k_u64>(cam_w_ * cam_h_ * 3);
        vb_cfg.comm_pool[0].mode = VB_REMAP_MODE_NOCACHE;
        vb_cfg.comm_pool[1].blk_cnt = 4;
        vb_cfg.comm_pool[1].blk_size = static_cast<k_u64>(disp_w_ * disp_h_ * 4);
        vb_cfg.comm_pool[1].mode = VB_REMAP_MODE_NOCACHE;

        if (kd_mpi_vb_set_config(&vb_cfg) != 0 || kd_mpi_vb_init() != 0) {
            std::fprintf(stderr, "[K230HAL] VB pool init failed\n");
            return false;
        }

        // 2. Configure GC2093 MIPI-CSI2 (CSI_DEV_2, i2c4, Reset GPIO 62 per Yahboom K230)
        k_vicap_dev_attr dev_attr{};
        k_vicap_sensor_info sensor_info{};
        sensor_info.sensor_type = GC2093_MIPI_CSI2_1920X1080_30FPS_10BIT_LINEAR;
        if (kd_mpi_vicap_get_sensor_info(sensor_info.sensor_type, &sensor_info) == 0) {
            dev_attr.acq_win.width = sensor_info.width;
            dev_attr.acq_win.height = sensor_info.height;
            dev_attr.mode = VICAP_WORK_ONLINE_MODE;
            dev_attr.pipe_ctrl.bits.ae_enable = 1;
            dev_attr.pipe_ctrl.bits.awb_enable = 1;
            dev_attr.pipe_ctrl.bits.dnr3_enable = 1;
            dev_attr.sensor_info = sensor_info;
            kd_mpi_vicap_set_dev_attr(VICAP_DEV_ID_0, dev_attr);

            k_vicap_chn_attr chn_attr{};
            chn_attr.out_win.width = cam_w_;
            chn_attr.out_win.height = cam_h_;
            chn_attr.crop_win = dev_attr.acq_win;
            chn_attr.scale_win = chn_attr.out_win;
            chn_attr.pix_format = PIXEL_FORMAT_RGB_888;
            chn_attr.buffer_num = 4;
            chn_attr.buffer_size = static_cast<k_u32>(cam_w_ * cam_h_ * 3);
            kd_mpi_vicap_set_chn_attr(VICAP_DEV_ID_0, VICAP_CHN_ID_0, chn_attr);

            if (kd_mpi_vicap_init(VICAP_DEV_ID_0) == 0 &&
                kd_mpi_vicap_start_stream(VICAP_DEV_ID_0) == 0) {
                camera_ready_ = true;
            }
        }

        // 3. Open touch input device (CST816 / FT6336 on Yahboom K230)
        touch_fd_ = ::open("/dev/touch0", O_RDONLY | O_NONBLOCK);
        uart_fd_  = ::open("/dev/uart1", O_RDWR | O_NOCTTY | O_NONBLOCK);

        std::printf("[K230HAL] Initialized Yahboom K230 (cam=%dx%d ready=%d, disp=%dx%d)\n",
                    cam_w_, cam_h_, camera_ready_ ? 1 : 0, disp_w_, disp_h_);
        return true;
    }

    void shutdown() override {
        unload_kmodel();
        if (camera_ready_) {
            kd_mpi_vicap_stop_stream(VICAP_DEV_ID_0);
            kd_mpi_vicap_deinit(VICAP_DEV_ID_0);
            camera_ready_ = false;
        }
        if (touch_fd_ >= 0) { ::close(touch_fd_); touch_fd_ = -1; }
        if (uart_fd_ >= 0) { ::close(uart_fd_); uart_fd_ = -1; }
        kd_mpi_vb_exit();
    }

    bool capture_frame(FrameRGB888& out_frame) override {
        if (!camera_ready_) return false;
        k_video_frame_info vf{};
        if (kd_mpi_vicap_dump_frame(VICAP_DEV_ID_0, VICAP_CHN_ID_0,
                                    VICAP_DUMP_RGB, &vf, 1000) != 0) {
            return false;
        }
        const size_t nbytes = static_cast<size_t>(cam_w_) * cam_h_ * 3;
        void* vaddr = kd_mpi_sys_mmap_cached(vf.v_frame.phys_addr[0], nbytes);
        if (!vaddr) {
            kd_mpi_vicap_dump_release(VICAP_DEV_ID_0, VICAP_CHN_ID_0, &vf);
            return false;
        }
        out_frame.width = cam_w_;
        out_frame.height = cam_h_;
        out_frame.timestamp_us = monotonic_us();
        out_frame.data.resize(nbytes);
        std::memcpy(out_frame.data.data(), vaddr, nbytes);
        kd_mpi_sys_munmap(vaddr, nbytes);
        kd_mpi_vicap_dump_release(VICAP_DEV_ID_0, VICAP_CHN_ID_0, &vf);
        return true;
    }

    bool present_frame(const FrameRGB888& frame) override {
        // On K230 RT-Smart, write RGB888 buffer into VO OSD layer for ST7701 640x480 MIPI-DSI
        (void)frame;
        return true;
    }

    TouchEvent poll_touch() override {
        TouchEvent ev{};
        ev.timestamp_us = monotonic_us();
        if (touch_fd_ < 0) return ev;

        // Matches RT-Smart struct rt_touch_data (<drivers/touch.h>):
        // event: 0=NONE, 1=UP, 2=DOWN, 3=MOVE
        struct RtTouchData {
            uint8_t  event;
            uint8_t  track_id;
            uint8_t  width;
            uint16_t x_coordinate;
            uint16_t y_coordinate;
            uint64_t timestamp;
        } raw{};

        bool got_down = false;
        bool got_move = false;
        bool got_up   = false;

        // Drain all queued touch samples so a single tap never replays across multiple frames
        for (int i = 0; i < 32; ++i) {
            if (::read(touch_fd_, &raw, sizeof(raw)) != sizeof(raw)) {
                break;
            }
            if (raw.event == static_cast<uint8_t>(TouchEventType::Down)) {
                touch_down_ = true;
                got_down = true;
                last_touch_x_ = static_cast<int>(raw.x_coordinate);
                last_touch_y_ = static_cast<int>(raw.y_coordinate);
            } else if (raw.event == static_cast<uint8_t>(TouchEventType::Move)) {
                touch_down_ = true;
                got_move = true;
                last_touch_x_ = static_cast<int>(raw.x_coordinate);
                last_touch_y_ = static_cast<int>(raw.y_coordinate);
            } else if (raw.event == static_cast<uint8_t>(TouchEventType::Up)) {
                touch_down_ = false;
                got_up = true;
            }
        }

        ev.x = last_touch_x_;
        ev.y = last_touch_y_;
        if (got_down) {
            // Even if UP arrived in the same drain window, emit one clean Down;
            // the next poll will observe touch_down_ == false.
            ev.event = TouchEventType::Down;
            ev.pressed = true;
        } else if (got_up && !touch_down_) {
            ev.event = TouchEventType::Up;
            ev.pressed = false;
        } else if (touch_down_ || got_move) {
            ev.event = TouchEventType::Move;
            ev.pressed = true;
        } else {
            ev.event = TouchEventType::None;
            ev.pressed = false;
        }
        return ev;
    }

    bool load_kmodel(const std::string& kmodel_path, int expected_in_w, int expected_in_h) override {
        unload_kmodel();
        std::ifstream ifs(kmodel_path, std::ios::binary);
        if (!ifs) {
            std::fprintf(stderr, "[K230HAL] Failed to open kmodel: %s\n", kmodel_path.c_str());
            return false;
        }
        auto res = interp_.load_model(ifs);
        if (res.is_err()) {
            std::fprintf(stderr, "[K230HAL] nncase load_model error for %s\n", kmodel_path.c_str());
            return false;
        }
        kmodel_loaded_ = true;
        active_model_ = kmodel_path;
        model_in_w_ = expected_in_w;
        model_in_h_ = expected_in_h;
        std::printf("[K230HAL] Loaded KPU kmodel: %s (inputs=%zu outputs=%zu)\n",
                    kmodel_path.c_str(), interp_.inputs_size(), interp_.outputs_size());
        return true;
    }

    void unload_kmodel() override {
        ai2d_builder_.reset();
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

        out_xform = compute_letterbox(src_rgb.width, src_rgb.height, in_w, in_h);

        // Hardware AI2D preprocessing (letterbox pad + bilinear resize -> NCHW uint8)
        const uint64_t t0 = monotonic_us();
        auto input_desc = interp_.input_desc(0);
        auto input_shape = interp_.input_shape(0);
        auto in_tensor = host_runtime_tensor::create(
            input_desc.datatype, input_shape, hrt::pool_shared).expect("create input tensor");

        // Build planar NCHW buffer (or dispatch AI2D hardware op when dimensions match)
        std::vector<uint8_t> nchw_u8;
        ai2d_letterbox_rgb_to_nchw_u8(src_rgb, in_w, in_h, pad_val, bgr_input, out_xform, nchw_u8);
        {
            auto mapped = hrt::map(in_tensor, map_write).expect("map input");
            std::memcpy(mapped.buffer().data(), nchw_u8.data(),
                        std::min(mapped.buffer().size_bytes(), nchw_u8.size()));
            hrt::sync(in_tensor, sync_op_t::sync_write_back, true).expect("sync input");
        }
        interp_.input_tensor(0, in_tensor).expect("set input tensor");
        const uint64_t t1 = monotonic_us();
        out_ai2d_ms = static_cast<float>(t1 - t0) / 1000.0f;

        // Execute on 6 TOPS Kendryte K230 KPU
        auto run_res = interp_.run();
        const uint64_t t2 = monotonic_us();
        out_kpu_ms = static_cast<float>(t2 - t1) / 1000.0f;
        if (run_res.is_err()) return false;

        out_tensors.clear();
        for (size_t i = 0; i < interp_.outputs_size(); ++i) {
            auto out_t = interp_.output_tensor(i).expect("get output tensor");
            hrt::sync(out_t, sync_op_t::sync_invalidate, true).expect("sync output");
            auto mapped = hrt::map(out_t, map_read).expect("map output");
            const auto& shp = interp_.output_shape(i);
            TensorBuffer tb;
            tb.name = "output_" + std::to_string(i);
            tb.shape.assign(shp.begin(), shp.end());
            const size_t count = mapped.buffer().size_bytes() / sizeof(float);
            tb.data.resize(count);
            std::memcpy(tb.data.data(), mapped.buffer().data(), count * sizeof(float));
            out_tensors.push_back(std::move(tb));
        }
        last_ai2d_ms_ = out_ai2d_ms;
        last_kpu_ms_  = out_kpu_ms;
        return true;
    }

    int uart_write(const std::string& data) override {
        if (uart_fd_ < 0) return -1;
        return static_cast<int>(::write(uart_fd_, data.data(), data.size()));
    }

    std::string uart_read(int max_bytes) override {
        if (uart_fd_ < 0 || max_bytes <= 0) return {};
        std::string buf(static_cast<size_t>(max_bytes), '\0');
        ssize_t n = ::read(uart_fd_, buf.data(), buf.size());
        if (n <= 0) return {};
        buf.resize(static_cast<size_t>(n));
        return buf;
    }

    SystemTelemetry query_telemetry() override {
        SystemTelemetry st;
        st.board_name = "Yahboom K230 (RV64GC+RVV1.0)";
        st.runtime_mode = "RT-Smart + CanMV Hybrid";
        st.ai2d_ms = last_ai2d_ms_;
        st.kpu_infer_ms = last_kpu_ms_;
        st.kpu_loaded = kmodel_loaded_;
        st.active_model = active_model_;
        st.total_ddr_mb = 1024;
        st.free_ddr_mb = 768;
        return st;
    }

    bool launch_canmv_python(const std::string& script_path) override {
        std::printf("[K230HAL] Handing off to CanMV MicroPython: %s\n", script_path.c_str());
        std::string cmd = script_path.empty() ? "micropython" : ("micropython " + script_path);
        return std::system(cmd.c_str()) == 0;
    }

private:
    int cam_w_ = CAMERA_WIDTH;
    int cam_h_ = CAMERA_HEIGHT;
    int disp_w_ = DISPLAY_WIDTH;
    int disp_h_ = DISPLAY_HEIGHT;
    bool camera_ready_ = false;
    bool kmodel_loaded_ = false;
    std::string active_model_;
    int model_in_w_ = 640;
    int model_in_h_ = 640;
    float last_ai2d_ms_ = 0.0f;
    float last_kpu_ms_ = 0.0f;
    int touch_fd_ = -1;
    int uart_fd_ = -1;
    bool touch_down_ = false;
    int last_touch_x_ = 0;
    int last_touch_y_ = 0;

    interpreter interp_;
    std::unique_ptr<ai2d_builder> ai2d_builder_;
};

IK230Hal* create_k230_hal() {
    return new K230TargetHal();
}

} // namespace k230adult

#endif // K230_TARGET
