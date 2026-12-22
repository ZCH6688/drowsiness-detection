#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "inference.h"

#define INPUT_WIDTH  640
#define INPUT_HEIGHT 640
#define INPUT_CHANNELS 3

static unsigned char *load_model(const char *filename,
                                 size_t *model_size)
{
    FILE *fp = fopen(filename, "rb");

    if (fp == NULL) {
        perror("fopen model");
        return NULL;
    }

    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);

    if (size <= 0) {
        fclose(fp);
        return NULL;
    }

    rewind(fp);

    unsigned char *buffer = (unsigned char *)malloc(size);

    if (buffer == NULL) {
        fclose(fp);
        return NULL;
    }

    if (fread(buffer, 1, size, fp) != (size_t)size) {
        free(buffer);
        fclose(fp);
        return NULL;
    }

    fclose(fp);

    *model_size = (size_t)size;

    return buffer;
}

int inference_init(inference_context *handle,
                   const char *model_path)
{
    if (handle == NULL || model_path == NULL)
        return -1;

    memset(handle, 0, sizeof(*handle));

    size_t model_size = 0;

    unsigned char *model_data =
        load_model(model_path, &model_size);

    if (model_data == NULL) {
        printf("Load model failed!\n");
        return -1;
    }

    printf("Model size: %zu bytes\n", model_size);

    int ret = rknn_init(&handle->ctx,
                        model_data,
                        model_size,
                        0,
                        NULL);

    free(model_data);

    if (ret < 0) {
        printf("rknn_init failed: %d\n", ret);
        return -1;
    }

    handle->initialized = 1;

    printf("RKNN initialization success!\n");

    return 0;
}

int inference_run(inference_context *handle,
                  const unsigned char *rgb_data,
                  size_t rgb_size,
                  detection_t *detections,
                  int max_detections)
{
    if (handle == NULL ||
        !handle->initialized ||
        rgb_data == NULL ||
        detections == NULL ||
        max_detections <= 0)
        return -1;

    const size_t expected_size =
        INPUT_WIDTH * INPUT_HEIGHT * INPUT_CHANNELS;

    if (rgb_size != expected_size) {
        printf("RGB size error: %zu, expected: %zu\n",
               rgb_size, expected_size);
        return -1;
    }

    // 1. 设置模型输入
    rknn_input input;
    memset(&input, 0, sizeof(input));

    input.index = 0;
    input.buf = (void *)rgb_data;
    input.size = (uint32_t)rgb_size;
    input.pass_through = 0;
    input.type = RKNN_TENSOR_UINT8;
    input.fmt = RKNN_TENSOR_NHWC;

    int ret = rknn_inputs_set(handle->ctx, 1, &input);

    if (ret < 0) {
        printf("rknn_inputs_set failed: %d\n", ret);
        return -1;
    }

    // 2. 执行 NPU 推理
    struct timespec start, end;

    clock_gettime(CLOCK_MONOTONIC, &start);

    ret = rknn_run(handle->ctx, NULL);

    clock_gettime(CLOCK_MONOTONIC, &end);

    if (ret < 0) {
        printf("rknn_run failed: %d\n", ret);
        return -1;
    }

    double elapsed_ms =
        (end.tv_sec - start.tv_sec) * 1000.0 +
        (end.tv_nsec - start.tv_nsec) / 1000000.0;

    printf("Inference time: %.3f ms\n", elapsed_ms);

    // 3. 获取模型输出
    rknn_output output;
    memset(&output, 0, sizeof(output));

    output.index = 0;
    output.want_float = 1;
    output.is_prealloc = 0;

    ret = rknn_outputs_get(handle->ctx, 1, &output, NULL);

    if (ret < 0) {
        printf("rknn_outputs_get failed: %d\n", ret);
        return -1;
    }

    printf("\n========== RKNN Output ==========\n");
    printf("Output size: %u bytes\n", output.size);

    float *out_data = (float *)output.buf;

    size_t float_count = output.size / sizeof(float);

    printf("Float count: %zu\n", float_count);

    // 4. YOLO 后处理
    int detection_count = yolo_postprocess(
        out_data,
        float_count,
        detections,
        max_detections
    );

    // 5. 释放 RKNN 输出
    rknn_outputs_release(handle->ctx, 1, &output);

    if (detection_count < 0) {
        printf("YOLO postprocess failed!\n");
        return -1;
    }

    printf("Detection count: %d\n", detection_count);

    return detection_count;
}



void inference_release(inference_context *handle)
{
    if (handle == NULL || !handle->initialized)
        return;

    rknn_destroy(handle->ctx);

    handle->initialized = 0;

    printf("RKNN context released.\n");
}
