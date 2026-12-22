#ifndef INFERENCE_H
#define INFERENCE_H

#include <stdint.h>
#include <stddef.h>
#include "rknn_api.h"
#include "yolo_postprocess.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    rknn_context ctx;
    int initialized;
} inference_context;

int inference_init(inference_context *handle,
                   const char *model_path);

int inference_run(inference_context *handle,
                  const unsigned char *rgb_data,
                  size_t rgb_size,
                  detection_t *detections,
                  int max_detections);

void inference_release(inference_context *handle);

#ifdef __cplusplus
}
#endif

#endif
