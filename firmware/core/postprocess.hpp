#pragma once

#include "../hal/hal_k230.hpp"
#include "model_manifest.hpp"
#include <string>
#include <vector>

namespace k230adult {

struct Keypoint2D {
    int x = -1;
    int y = -1;
    float conf = 0.0f;
};

struct DetectionBox {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    int class_id = 0;
    float score = 0.0f;
    std::string label;
    std::vector<Keypoint2D> keypoints;
};

struct ClassResult {
    int class_id = 0;
    float prob = 0.0f;
    std::string label;
};

std::vector<DetectionBox> decode_yolo_detections(
    const TensorBuffer& tensor,
    ModelTask task,
    const LetterboxTransform& xform,
    float conf_threshold,
    float iou_threshold,
    const std::vector<std::string>& labels);

std::vector<ClassResult> decode_classification(
    const TensorBuffer& tensor,
    int top_k,
    bool apply_softmax,
    const std::vector<std::string>& labels);

} // namespace k230adult
