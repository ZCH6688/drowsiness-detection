#ifndef FATIGUE_DETECT_H
#define FATIGUE_DETECT_H

#include <stdint.h>
#include "yolo_postprocess.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FATIGUE_STATE_NORMAL = 0,
    FATIGUE_STATE_EYES_CLOSED,
    FATIGUE_STATE_YAWNING
} fatigue_state_t;

typedef struct {
    uint64_t eye_closed_start_ms;
    uint64_t mouth_open_start_ms;
    uint64_t last_update_ms;
    fatigue_state_t state;
} fatigue_detector_t;

typedef struct {
    fatigue_state_t state;
    int eye_open_count;
    int eye_closed_count;
    int mouth_open_count;
    uint64_t eye_closed_duration_ms;
    uint64_t mouth_open_duration_ms;
} fatigue_result_t;

void fatigue_detect_init(fatigue_detector_t *detector);

void fatigue_detect_update(fatigue_detector_t *detector,
                           const detection_t *detections,
                           int detection_count,
                           uint64_t timestamp_ms,
                           fatigue_result_t *result);

const char *fatigue_state_name(fatigue_state_t state);

#ifdef __cplusplus
}
#endif

#endif
