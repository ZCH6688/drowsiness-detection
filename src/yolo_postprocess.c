#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "yolo_postprocess.h"

#define CONF_THRESHOLD 0.25f
#define NMS_THRESHOLD  0.45f

#define IMAGE_WIDTH  640.0f
#define IMAGE_HEIGHT 640.0f

typedef struct {
    detection_t det;
    int suppressed;
} candidate_t;

/* 按置信度从高到低排序 */
static int compare_confidence(const void *a, const void *b)
{
    const candidate_t *da = (const candidate_t *)a;
    const candidate_t *db = (const candidate_t *)b;

    if (da->det.confidence < db->det.confidence)
        return 1;

    if (da->det.confidence > db->det.confidence)
        return -1;

    return 0;
}

/* 限制坐标范围 */
static float clamp(float value, float min, float max)
{
    if (value < min)
        return min;

    if (value > max)
        return max;

    return value;
}

/* 计算两个检测框的 IoU */
static float calculate_iou(const detection_t *a,
                           const detection_t *b)
{
    float xx1 = a->x1 > b->x1 ? a->x1 : b->x1;
    float yy1 = a->y1 > b->y1 ? a->y1 : b->y1;

    float xx2 = a->x2 < b->x2 ? a->x2 : b->x2;
    float yy2 = a->y2 < b->y2 ? a->y2 : b->y2;

    float w = xx2 - xx1;
    float h = yy2 - yy1;

    if (w <= 0 || h <= 0)
        return 0.0f;

    float intersection = w * h;

    float area_a = (a->x2 - a->x1) *
                   (a->y2 - a->y1);

    float area_b = (b->x2 - b->x1) *
                   (b->y2 - b->y1);

    float union_area = area_a + area_b - intersection;

    if (union_area <= 0)
        return 0.0f;

    return intersection / union_area;
}

/* YOLO 后处理入口 */
int yolo_postprocess(const float *output,
                    size_t output_count,
                    detection_t *detections,
                    int max_detections)
{
    if (output == NULL ||
        detections == NULL ||
        max_detections <= 0)
        return -1;

    if (output_count !=
        YOLO_OUTPUT_CHANNELS * YOLO_CANDIDATE_COUNT) {
        printf("YOLO output size error: %zu\n", output_count);
        return -1;
    }

    candidate_t *candidates =
        calloc(YOLO_CANDIDATE_COUNT, sizeof(candidate_t));

    if (candidates == NULL)
        return -1;

    int candidate_count = 0;

    /*
     * 第一阶段：
     * 遍历 8400 个候选框，进行置信度过滤。
     */
    for (int i = 0; i < YOLO_CANDIDATE_COUNT; i++) {

        float x = output[0 * YOLO_CANDIDATE_COUNT + i];
        float y = output[1 * YOLO_CANDIDATE_COUNT + i];
        float w = output[2 * YOLO_CANDIDATE_COUNT + i];
        float h = output[3 * YOLO_CANDIDATE_COUNT + i];

        float max_score = -1.0f;
        int class_id = -1;

        /* 找出三个类别中分数最高的类别 */
        for (int c = 0; c < YOLO_CLASS_COUNT; c++) {

            float score =
                output[(4 + c) * YOLO_CANDIDATE_COUNT + i];

            if (score > max_score) {
                max_score = score;
                class_id = c;
            }
        }

        /* 过滤低置信度候选框 */
        if (max_score < CONF_THRESHOLD)
            continue;

        if (w <= 0 || h <= 0)
            continue;

        detection_t *det =
            &candidates[candidate_count].det;

        /* xywh 转换为 xyxy */
        det->x1 = x - w / 2.0f;
        det->y1 = y - h / 2.0f;
        det->x2 = x + w / 2.0f;
        det->y2 = y + h / 2.0f;

        /* 限制在 640x640 图像范围内 */
        det->x1 = clamp(det->x1, 0.0f, IMAGE_WIDTH);
        det->y1 = clamp(det->y1, 0.0f, IMAGE_HEIGHT);
        det->x2 = clamp(det->x2, 0.0f, IMAGE_WIDTH);
        det->y2 = clamp(det->y2, 0.0f, IMAGE_HEIGHT);

        if (det->x2 <= det->x1 || det->y2 <= det->y1)
            continue;

        det->confidence = max_score;
        det->class_id = class_id;

        candidate_count++;
    }

    printf("Candidates after confidence filtering: %d\n",
           candidate_count);

    /*
     * 第二阶段：
     * 按置信度从高到低排序。
     */
    qsort(candidates,
          candidate_count,
          sizeof(candidate_t),
          compare_confidence);

    /*
     * 第三阶段：
     * 执行 NMS，去掉重复检测框。
     *
     * 这里采用分类别 NMS：
     * 不同类别之间不会互相抑制。
     */
    int detection_count = 0;

    for (int i = 0; i < candidate_count; i++) {

        if (candidates[i].suppressed)
            continue;

        /* 保存当前最高分检测框 */
        detections[detection_count++] = candidates[i].det;

        if (detection_count >= max_detections)
            break;

        /* 抑制同类别且重叠过大的低分检测框 */
        for (int j = i + 1; j < candidate_count; j++) {

            if (candidates[j].suppressed)
                continue;

            if (candidates[i].det.class_id !=
                candidates[j].det.class_id)
                continue;

            float iou = calculate_iou(
                &candidates[i].det,
                &candidates[j].det
            );

            if (iou > NMS_THRESHOLD)
                candidates[j].suppressed = 1;
        }
    }

    free(candidates);

    return detection_count;
}
