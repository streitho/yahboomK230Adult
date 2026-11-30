#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace k230adult {

enum class ModelTask {
    Yolo11,
    YoloV8,
    YoloV5,
    YoloPose,
    Classifier,
    Generic
};

struct ModelManifest {
    std::string id;
    std::string kmodel_path;
    std::string manifest_path;
    ModelTask task = ModelTask::Yolo11;
    int input_w = 640;
    int input_h = 640;
    uint8_t pad_value = 114;
    bool bgr_input = false;
    float conf_threshold = 0.45f;
    float iou_threshold = 0.45f;
    std::vector<std::string> labels;
};

std::string task_to_string(ModelTask t);
ModelTask parse_task_string(const std::string& s);

// Parse INI-style `.mud` or key=value `.kcfg` manifest alongside a `.kmodel`
bool load_model_manifest(const std::string& path, ModelManifest& out_manifest);

// Scan `/sdcard/models/` (or custom dir) for all `.kmodel` + optional manifests
std::vector<ModelManifest> discover_models(const std::string& models_dir);

const std::vector<std::string>& coco80_labels();

} // namespace k230adult
