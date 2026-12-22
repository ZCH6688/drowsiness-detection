#include "fatigue_detect.h"

#include <string.h>

#define EYES_CLOSED_ALARM_MS 1500ULL
#define MOUTH_OPEN_ALARM_MS  1200ULL
#define MAX_FRAME_GAP_MS      300ULL

void fatigue_detect_init(fatigue_detector_t *detector)
{
    if (!detector)
        return;

    memset(detector, 0, sizeof(*detector));
    detector->state = FATIGUE_STATE_NORMAL;
}

void fatigue_detect_update(fatigue_detector_t *detector,
                           const detection_t *detections,
                           int detection_count,
                           uint64_t timestamp_ms,
                           fatigue_result_t *result)
{
    int i;
    int eye_open = 0;
    int eye_closed = 0;
    int mouth_open = 0;
    uint64_t eye_duration = 0;
    uint64_t mouth_duration = 0;
    fatigue_state_t new_state = FATIGUE_STATE_NORMAL;

    if (!detector || !result)
        return;

    memset(result, 0, sizeof(*result));

    if (detector->last_update_ms != 0 &&
        timestamp_ms > detector->last_update_ms &&
        timestamp_ms - detector->last_update_ms > MAX_FRAME_GAP_MS) {
        detector->eye_closed_start_ms = 0;
        detector->mouth_open_start_ms = 0;
    }

    detector->last_update_ms = timestamp_ms;

    for (i = 0; detections && i < detection_count; ++i) {
        switch (detections[i].class_id) {
        case 0: /* eye_open */
            eye_open++;
            break;
        case 1: /* eye_closed */
            eye_closed++;
            break;
        case 2: /* mouth_open */
            mouth_open++;
            break;
        default:
            break;
        }
    }

    /*
     * Conservative first version:
     * count a closed-eye episode only when at least two closed-eye boxes
     * are present and no eye_open box is detected in this frame.
     * This is a temporal rule, not a medically validated fatigue detector.
     */
    if (eye_closed >= 2 && eye_open == 0) {
        if (detector->eye_closed_start_ms == 0)
            detector->eye_closed_start_ms = timestamp_ms;

        if (timestamp_ms >= detector->eye_closed_start_ms)
            eye_duration = timestamp_ms - detector->eye_closed_start_ms;
    } else {
        detector->eye_closed_start_ms = 0;
    }

    if (mouth_open >= 1) {
        if (detector->mouth_open_start_ms == 0)
            detector->mouth_open_start_ms = timestamp_ms;

        if (timestamp_ms >= detector->mouth_open_start_ms)
            mouth_duration = timestamp_ms - detector->mouth_open_start_ms;
    } else {
        detector->mouth_open_start_ms = 0;
    }

    if (eye_duration >= EYES_CLOSED_ALARM_MS)
        new_state = FATIGUE_STATE_EYES_CLOSED;
    else if (mouth_duration >= MOUTH_OPEN_ALARM_MS)
        new_state = FATIGUE_STATE_YAWNING;

    detector->state = new_state;

    result->state = new_state;
    result->eye_open_count = eye_open;
    result->eye_closed_count = eye_closed;
    result->mouth_open_count = mouth_open;
    result->eye_closed_duration_ms = eye_duration;
    result->mouth_open_duration_ms = mouth_duration;
}

const char *fatigue_state_name(fatigue_state_t state)
{
    switch (state) {
    case FATIGUE_STATE_EYES_CLOSED:
        return "EYES_CLOSED";
    case FATIGUE_STATE_YAWNING:
        return "MOUTH_OPEN_SUSTAINED";
    case FATIGUE_STATE_NORMAL:
    default:
        return "NORMAL";
    }
}
