#ifndef YOLO_POSTPROCESS_H
#define YOLO_POSTPROCESS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define YOLO_CLASS_COUNT 3
#define YOLO_OUTPUT_CHANNELS 7
#define YOLO_CANDIDATE_COUNT 8400

typedef struct {
    float x1;
    float y1;
    float x2;
    float y2;

    float confidence;
    int class_id;
} detection_t;

int yolo_postprocess(const float *output,
                    size_t output_count,
                    detection_t *detections,
                    int max_detections);

#ifdef __cplusplus
}
#endif

#endif
