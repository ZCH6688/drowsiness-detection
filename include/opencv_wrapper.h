#ifndef OPENCV_WRAPPER_H
#define OPENCV_WRAPPER_H

#include <stdint.h>
#include "yolo_postprocess.h"

#ifdef __cplusplus
extern "C" {
#endif

int opencv_nv12_to_rgb(const uint8_t *nv12_data,
                       int width,
                       int height,
                       uint8_t *rgb_data);

/* Draws detections and the current state directly into the RGB buffer. */
int opencv_draw_detections_rgb(uint8_t *rgb_data,
                               int width,
                               int height,
                               const detection_t *detections,
                               int count,
                               const char *state_text);

/* Optional snapshot helper retained for debugging. */
int opencv_draw_detections(const uint8_t *rgb_data,
                           int width,
                           int height,
                           const detection_t *detections,
                           int count,
                           const char *filename);

#ifdef __cplusplus
}
#endif

#endif
