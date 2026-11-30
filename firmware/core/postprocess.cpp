#include "postprocess.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace k230adult {

namespace {

float compute_iou(const DetectionBox& a, const DetectionBox& b) {
    const int x1 = std::max(a.x, b.x);
    const int y1 = std::max(a.y, b.y);
    const int x2 = std::min(a.x + a.w, b.x + b.w);
    const int y2 = std::min(a.y + a.h, b.y + b.h);
    const int inter = std::max(0, x2 - x1) * std::max(0, y2 - y1);
    if (inter <= 0) return 0.0f;
    const int uni = a.w * a.h + b.w * b.h - inter;
    return uni > 0 ? static_cast<float>(inter) / static_cast<float>(uni) : 0.0f;
}

std::vector<DetectionBox> apply_nms(std::vector<DetectionBox> boxes, float iou_th) {
    std::sort(boxes.begin(), boxes.end(),
              [](const DetectionBox& a, const DetectionBox& b) { return a.score > b.score; });

    std::vector<DetectionBox> kept;
    std::vector<bool> suppressed(boxes.size(), false);
    for (size_t i = 0; i < boxes.size(); ++i) {
        if (suppressed[i]) continue;
        kept.push_back(boxes[i]);
        if (kept.size() >= 100) break;
        for (size_t j = i + 1; j < boxes.size(); ++j) {
            if (suppressed[j]) continue;
            if (boxes[i].class_id == boxes[j].class_id &&
                compute_iou(boxes[i], boxes[j]) > iou_th) {
                suppressed[j] = true;
            }
        }
    }
    return kept;
}

std::string lookup_label(int cls, const std::vector<std::string>& labels) {
    if (cls >= 0 && static_cast<size_t>(cls) < labels.size()) return labels[cls];
    return "cls_" + std::to_string(cls);
}

} // namespace

std::vector<DetectionBox> decode_yolo_detections(
    const TensorBuffer& tensor,
    ModelTask task,
    const LetterboxTransform& xform,
    float conf_threshold,
    float iou_threshold,
    const std::vector<std::string>& labels) {

    if (tensor.shape.size() < 2 || tensor.data.empty()) return {};

    const int d1 = static_cast<int>(tensor.shape.size() == 3 ? tensor.shape[1] : tensor.shape[0]);
    const int d2 = static_cast<int>(tensor.shape.size() == 3 ? tensor.shape[2] : tensor.shape[1]);
    const bool is_pose = (task == ModelTask::YoloPose);
    const bool is_v5   = (task == ModelTask::YoloV5);
    const int expected_ch = is_pose ? 56 : (4 + static_cast<int>(labels.size()));
    const bool channel_first = !is_v5 && ((d1 == expected_ch) || (d1 < d2 && d1 <= 512));

    const float inv_scale = xform.scale > 1e-6f ? (1.0f / xform.scale) : 1.0f;
    std::vector<DetectionBox> candidates;

    if (channel_first) {
        const int num_ch = d1;
        const int num_boxes = d2;
        const int num_cls = is_pose ? 1 : (num_ch - 4);
        if (num_cls <= 0) return {};

        for (int i = 0; i < num_boxes; ++i) {
            int best_cls = 0;
            float best_score = -1.0f;
            if (is_pose) {
                best_score = tensor.data[static_cast<size_t>(4 * num_boxes + i)];
            } else {
                for (int c = 0; c < num_cls; ++c) {
                    const float s = tensor.data[static_cast<size_t>((4 + c) * num_boxes + i)];
                    if (s > best_score) {
                        best_score = s;
                        best_cls = c;
                    }
                }
            }
            if (best_score < conf_threshold) continue;

            float cx = tensor.data[static_cast<size_t>(0 * num_boxes + i)];
            float cy = tensor.data[static_cast<size_t>(1 * num_boxes + i)];
            float bw = tensor.data[static_cast<size_t>(2 * num_boxes + i)];
            float bh = tensor.data[static_cast<size_t>(3 * num_boxes + i)];
            if (bw <= 1.5f && bh <= 1.5f && cx <= 1.5f && cy <= 1.5f) {
                cx *= xform.dst_w; cy *= xform.dst_h;
                bw *= xform.dst_w; bh *= xform.dst_h;
            }

            const int x1 = std::clamp(static_cast<int>(std::lround((cx - bw * 0.5f - xform.pad_left) * inv_scale)),
                                      0, std::max(0, xform.src_w - 1));
            const int y1 = std::clamp(static_cast<int>(std::lround((cy - bh * 0.5f - xform.pad_top) * inv_scale)),
                                      0, std::max(0, xform.src_h - 1));
            const int x2 = std::clamp(static_cast<int>(std::lround((cx + bw * 0.5f - xform.pad_left) * inv_scale)),
                                      x1 + 1, xform.src_w);
            const int y2 = std::clamp(static_cast<int>(std::lround((cy + bh * 0.5f - xform.pad_top) * inv_scale)),
                                      y1 + 1, xform.src_h);

            DetectionBox box;
            box.x = x1;
            box.y = y1;
            box.w = x2 - x1;
            box.h = y2 - y1;
            box.class_id = best_cls;
            box.score = best_score;
            box.label = lookup_label(best_cls, labels);

            if (is_pose && num_ch >= 56) {
                box.keypoints.resize(17);
                for (int k = 0; k < 17; ++k) {
                    const float kx = tensor.data[static_cast<size_t>((5 + k * 3 + 0) * num_boxes + i)];
                    const float ky = tensor.data[static_cast<size_t>((5 + k * 3 + 1) * num_boxes + i)];
                    const float kc = tensor.data[static_cast<size_t>((5 + k * 3 + 2) * num_boxes + i)];
                    box.keypoints[k].conf = kc;
                    if (kc >= 0.3f) {
                        box.keypoints[k].x = std::clamp(
                            static_cast<int>(std::lround((kx - xform.pad_left) * inv_scale)), 0, xform.src_w - 1);
                        box.keypoints[k].y = std::clamp(
                            static_cast<int>(std::lround((ky - xform.pad_top) * inv_scale)), 0, xform.src_h - 1);
                    }
                }
            }
            candidates.push_back(std::move(box));
        }
    } else {
        // [1, N, stride] layout (YOLOv5 or transposed YOLOv8/11)
        const int num_boxes = d1;
        const int stride = d2;
        const bool has_obj = is_v5 || stride == 85;
        const int cls_off = has_obj ? 5 : 4;
        const int num_cls = stride - cls_off;
        if (num_cls <= 0) return {};

        for (int i = 0; i < num_boxes; ++i) {
            const size_t base = static_cast<size_t>(i) * stride;
            const float obj = has_obj ? tensor.data[base + 4] : 1.0f;
            if (obj < conf_threshold) continue;

            int best_cls = 0;
            float best_score = -1.0f;
            for (int c = 0; c < num_cls; ++c) {
                const float s = tensor.data[base + cls_off + c] * obj;
                if (s > best_score) {
                    best_score = s;
                    best_cls = c;
                }
            }
            if (best_score < conf_threshold) continue;

            float cx = tensor.data[base + 0];
            float cy = tensor.data[base + 1];
            float bw = tensor.data[base + 2];
            float bh = tensor.data[base + 3];
            if (bw <= 1.5f && bh <= 1.5f && cx <= 1.5f && cy <= 1.5f) {
                cx *= xform.dst_w; cy *= xform.dst_h;
                bw *= xform.dst_w; bh *= xform.dst_h;
            }
            const int x1 = std::clamp(static_cast<int>(std::lround((cx - bw * 0.5f - xform.pad_left) * inv_scale)),
                                      0, std::max(0, xform.src_w - 1));
            const int y1 = std::clamp(static_cast<int>(std::lround((cy - bh * 0.5f - xform.pad_top) * inv_scale)),
                                      0, std::max(0, xform.src_h - 1));
            const int x2 = std::clamp(static_cast<int>(std::lround((cx + bw * 0.5f - xform.pad_left) * inv_scale)),
                                      x1 + 1, xform.src_w);
            const int y2 = std::clamp(static_cast<int>(std::lround((cy + bh * 0.5f - xform.pad_top) * inv_scale)),
                                      y1 + 1, xform.src_h);

            DetectionBox box;
            box.x = x1; box.y = y1; box.w = x2 - x1; box.h = y2 - y1;
            box.class_id = best_cls;
            box.score = best_score;
            box.label = lookup_label(best_cls, labels);
            candidates.push_back(std::move(box));
        }
    }

    return apply_nms(std::move(candidates), iou_threshold);
}

std::vector<ClassResult> decode_classification(
    const TensorBuffer& tensor,
    int top_k,
    bool apply_softmax,
    const std::vector<std::string>& labels) {

    if (tensor.data.empty()) return {};
    std::vector<float> probs = tensor.data;
    if (apply_softmax) {
        const float max_v = *std::max_element(probs.begin(), probs.end());
        float sum = 0.0f;
        for (float& v : probs) {
            v = std::exp(v - max_v);
            sum += v;
        }
        if (sum > 0.0f) {
            for (float& v : probs) v /= sum;
        }
    }

    std::vector<int> idx(probs.size());
    std::iota(idx.begin(), idx.end(), 0);
    const size_t k = std::min(static_cast<size_t>(std::max(1, top_k)), idx.size());
    std::partial_sort(idx.begin(), idx.begin() + k, idx.end(),
                      [&](int a, int b) { return probs[a] > probs[b]; });

    std::vector<ClassResult> out;
    out.reserve(k);
    for (size_t i = 0; i < k; ++i) {
        const int c = idx[i];
        out.push_back(ClassResult{c, probs[c], lookup_label(c, labels)});
    }
    return out;
}

} // namespace k230adult
