#include "model_manifest.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace k230adult {

namespace {

std::string trim(std::string s) {
    auto not_space = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    return s;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

ModelTask infer_task_from_name(const std::string& name) {
    const std::string n = lower(name);
    if (n.find("pose") != std::string::npos) return ModelTask::YoloPose;
    if (n.find("yolo11") != std::string::npos) return ModelTask::Yolo11;
    if (n.find("yolov8") != std::string::npos) return ModelTask::YoloV8;
    if (n.find("yolov5") != std::string::npos) return ModelTask::YoloV5;
    if (n.find("mobilenet") != std::string::npos || n.find("resnet") != std::string::npos ||
        n.find("class") != std::string::npos) {
        return ModelTask::Classifier;
    }
    return ModelTask::Yolo11;
}

} // namespace

const std::vector<std::string>& coco80_labels() {
    static const std::vector<std::string> kLabels = {
        "person","bicycle","car","motorcycle","airplane","bus","train","truck","boat","traffic light",
        "fire hydrant","stop sign","parking meter","bench","bird","cat","dog","horse","sheep","cow",
        "elephant","bear","zebra","giraffe","backpack","umbrella","handbag","tie","suitcase","frisbee",
        "skis","snowboard","sports ball","kite","baseball bat","baseball glove","skateboard","surfboard",
        "tennis racket","bottle","wine glass","cup","fork","knife","spoon","bowl","banana","apple",
        "sandwich","orange","broccoli","carrot","hot dog","pizza","donut","cake","chair","couch",
        "potted plant","bed","dining table","toilet","tv","laptop","mouse","remote","keyboard","cell phone",
        "microwave","oven","toaster","sink","refrigerator","book","clock","vase","scissors","teddy bear",
        "hair drier","toothbrush"
    };
    return kLabels;
}

std::string task_to_string(ModelTask t) {
    switch (t) {
        case ModelTask::Yolo11:     return "yolo11";
        case ModelTask::YoloV8:     return "yolov8";
        case ModelTask::YoloV5:     return "yolov5";
        case ModelTask::YoloPose:   return "yolo_pose";
        case ModelTask::Classifier: return "classifier";
        case ModelTask::Generic:    return "generic";
    }
    return "generic";
}

ModelTask parse_task_string(const std::string& s) {
    const std::string v = lower(trim(s));
    if (v == "yolo11") return ModelTask::Yolo11;
    if (v == "yolov8") return ModelTask::YoloV8;
    if (v == "yolov5") return ModelTask::YoloV5;
    if (v == "yolo_pose" || v == "yolo11_pose" || v == "yolov8_pose" || v == "pose") return ModelTask::YoloPose;
    if (v == "classifier" || v == "classify") return ModelTask::Classifier;
    return ModelTask::Generic;
}

bool load_model_manifest(const std::string& path, ModelManifest& out) {
    std::ifstream ifs(path);
    if (!ifs) return false;

    const fs::path mp(path);
    const fs::path base_dir = mp.parent_path();
    out = ModelManifest{};
    out.manifest_path = path;
    out.id = mp.stem().string();
    out.task = infer_task_from_name(out.id);

    std::string line;
    while (std::getline(ifs, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        const std::string key = lower(trim(line.substr(0, eq)));
        const std::string val = trim(line.substr(eq + 1));

        if (key == "model" || key == "kmodel") {
            fs::path p(val);
            out.kmodel_path = p.is_absolute() ? p.string() : (base_dir / p).string();
        } else if (key == "task" || key == "model_type") {
            out.task = parse_task_string(val);
        } else if (key == "input_width" || key == "width") {
            out.input_w = std::max(32, std::stoi(val));
        } else if (key == "input_height" || key == "height") {
            out.input_h = std::max(32, std::stoi(val));
        } else if (key == "pad_value") {
            out.pad_value = static_cast<uint8_t>(std::clamp(std::stoi(val), 0, 255));
        } else if (key == "input_type") {
            out.bgr_input = (lower(val) == "bgr");
        } else if (key == "conf_threshold" || key == "conf") {
            out.conf_threshold = std::stof(val);
        } else if (key == "iou_threshold" || key == "iou") {
            out.iou_threshold = std::stof(val);
        } else if (key == "labels") {
            out.labels.clear();
            if (val.find(',') == std::string::npos && val.size() > 4 &&
                val.substr(val.size() - 4) == ".txt") {
                fs::path lp = fs::path(val).is_absolute() ? fs::path(val) : (base_dir / val);
                std::ifstream lfs(lp);
                std::string lbl;
                while (std::getline(lfs, lbl)) {
                    lbl = trim(lbl);
                    if (!lbl.empty()) out.labels.push_back(lbl);
                }
            } else {
                std::stringstream ss(val);
                std::string item;
                while (std::getline(ss, item, ',')) {
                    item = trim(item);
                    if (!item.empty()) out.labels.push_back(item);
                }
            }
        }
    }

    if (out.kmodel_path.empty()) {
        out.kmodel_path = (base_dir / (out.id + ".kmodel")).string();
    }
    if (out.labels.empty() && out.task != ModelTask::Classifier && out.task != ModelTask::Generic) {
        out.labels = coco80_labels();
    }
    return true;
}

std::vector<ModelManifest> discover_models(const std::string& models_dir) {
    std::vector<ModelManifest> found;
    std::error_code ec;
    if (!fs::exists(models_dir, ec) || !fs::is_directory(models_dir, ec)) {
        return found;
    }

    std::vector<fs::path> entries;
    for (const auto& entry : fs::directory_iterator(models_dir, ec)) {
        if (entry.is_regular_file()) entries.push_back(entry.path());
    }
    std::sort(entries.begin(), entries.end());

    // First pass: explicit manifests (.kcfg / .mud)
    std::vector<std::string> seen_kmodels;
    for (const auto& p : entries) {
        const std::string ext = lower(p.extension().string());
        if (ext == ".kcfg" || ext == ".mud") {
            ModelManifest m;
            if (load_model_manifest(p.string(), m)) {
                seen_kmodels.push_back(m.kmodel_path);
                found.push_back(std::move(m));
            }
        }
    }

    // Second pass: bare `.kmodel` files without manifests
    for (const auto& p : entries) {
        if (lower(p.extension().string()) != ".kmodel") continue;
        const std::string full = p.string();
        if (std::find(seen_kmodels.begin(), seen_kmodels.end(), full) != seen_kmodels.end()) continue;

        ModelManifest m;
        m.id = p.stem().string();
        m.kmodel_path = full;
        m.task = infer_task_from_name(m.id);
        m.input_w = (m.task == ModelTask::Classifier) ? 224 : 640;
        m.input_h = (m.task == ModelTask::Classifier) ? 224 : 640;
        if (m.task != ModelTask::Classifier) m.labels = coco80_labels();
        found.push_back(std::move(m));
    }

    return found;
}

} // namespace k230adult
