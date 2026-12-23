#include "v4l2_capture.h"
#include "frame_queue.h"
#include "display_mailbox.h"
#include "opencv_wrapper.h"
#include "inference.h"
#include "fatigue_detect.h"
#include "sdl_output.h"

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CAMERA_DEVICE "/dev/video11"
#define IMAGE_WIDTH  640
#define IMAGE_HEIGHT 640
#define NV12_SIZE    ((size_t)IMAGE_WIDTH * IMAGE_HEIGHT * 3U / 2U)
#define RGB_SIZE     ((size_t)IMAGE_WIDTH * IMAGE_HEIGHT * 3U)
#define MAX_DETECTIONS 100

/*
 * 采集与推理模块只保留最新一帧，避免处理过时帧。
 * 显示模块采用独立的单帧信箱和 SDL2 窗口：新图像会替换尚未被显示的
 * 图像，窗口只呈现最新一帧，不维护会不断积压的播放队列。
 */
typedef struct {
    v4l2_capture_t camera;
    frame_queue_t queue;
    display_mailbox_t display_mailbox;
    inference_context inference;
    sdl_output_t viewer;

    atomic_int stop_requested;
    atomic_int display_enabled;
    atomic_ullong capture_frames;
    atomic_ullong inference_frames;
    atomic_ullong display_frames;
    atomic_ullong display_write_total_us;
    atomic_ullong display_write_max_us;
    atomic_ullong display_age_total_ms;
    atomic_ullong display_age_max_ms;
} app_context_t;

static volatile sig_atomic_t g_signal_stop = 0;

static uint64_t monotonic_us(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;

    return (uint64_t)ts.tv_sec * 1000000ULL +
           (uint64_t)ts.tv_nsec / 1000ULL;
}

static uint64_t monotonic_ms(void)
{
    return monotonic_us() / 1000ULL;
}

static void update_atomic_max(atomic_ullong *value, uint64_t candidate)
{
    unsigned long long old = atomic_load(value);

    while (old < candidate &&
           !atomic_compare_exchange_weak(value, &old,
                                         (unsigned long long)candidate)) {
        /* old is refreshed by the failed compare/exchange. */
    }
}

static void handle_signal(int signo)
{
    (void)signo;
    g_signal_stop = 1;
}

static void *capture_thread_func(void *arg)
{
    app_context_t *app = (app_context_t *)arg;
    uint8_t *capture_buffer = malloc(NV12_SIZE);

    if (!capture_buffer) {
        perror("capture thread malloc");
        atomic_store(&app->stop_requested, 1);
        frame_queue_close(&app->queue);
        return NULL;
    }

    printf("[CAPTURE] thread started\n");

    while (!g_signal_stop && !atomic_load(&app->stop_requested)) {
        uint64_t timestamp_ms = 0;
        unsigned int sequence = 0;
        int ret;

        ret = v4l2_capture_read(&app->camera,
                                capture_buffer,
                                NV12_SIZE,
                                500,
                                &timestamp_ms,
                                &sequence);
        if (ret == 0)
            continue;

        if (ret < 0) {
            fprintf(stderr, "[CAPTURE] camera read failed; stopping pipeline\n");
            atomic_store(&app->stop_requested, 1);
            break;
        }

        atomic_fetch_add(&app->capture_frames, 1);

        {
            video_frame_info_t info;

            memset(&info, 0, sizeof(info));
            info.width = IMAGE_WIDTH;
            info.height = IMAGE_HEIGHT;
            info.format = 0; /* NV12 */
            info.bytesperline = IMAGE_WIDTH;
            info.size = NV12_SIZE;
            info.sequence = sequence;
            info.timestamp_ms = timestamp_ms;

            if (frame_queue_push(&app->queue, capture_buffer, &info) < 0) {
                if (!g_signal_stop && !atomic_load(&app->stop_requested))
                    fprintf(stderr, "[CAPTURE] frame queue push failed\n");
                break;
            }
        }
    }

    free(capture_buffer);
    frame_queue_close(&app->queue);
    printf("[CAPTURE] thread stopped\n");
    return NULL;
}

static void *display_thread_func(void *arg)
{
    app_context_t *app = (app_context_t *)arg;
    uint8_t *display_buffer = malloc(RGB_SIZE);

    if (!display_buffer) {
        perror("display thread malloc");
        atomic_store(&app->display_enabled, 0);
        return NULL;
    }

    printf("[DISPLAY] thread started\n");

    if (sdl_output_start(&app->viewer, IMAGE_WIDTH, IMAGE_HEIGHT) < 0) {
        fprintf(stderr, "[DISPLAY] SDL window unavailable; running without display\n");
        atomic_store(&app->display_enabled, 0);
        free(display_buffer);
        printf("[DISPLAY] thread stopped\n");
        return NULL;
    }

    for (;;) {
        int ret;
        uint64_t start_us;
        uint64_t elapsed_us;
        uint64_t frame_timestamp_ms = 0;
        uint64_t age_ms;

        if (sdl_output_should_close(&app->viewer)) {
            printf("[DISPLAY] window close requested; stopping pipeline\n");
            atomic_store(&app->display_enabled, 0);
            atomic_store(&app->stop_requested, 1);
            frame_queue_close(&app->queue);
            break;
        }

        ret = display_mailbox_take(&app->display_mailbox,
                                   display_buffer,
                                   RGB_SIZE,
                                   &frame_timestamp_ms);
        if (ret == 0)
            break;
        if (ret < 0) {
            fprintf(stderr, "[DISPLAY] mailbox read failed\n");
            break;
        }

        /* The close event may have arrived while we were waiting for a frame. */
        if (sdl_output_should_close(&app->viewer)) {
            printf("[DISPLAY] window close requested; stopping pipeline\n");
            atomic_store(&app->display_enabled, 0);
            atomic_store(&app->stop_requested, 1);
            frame_queue_close(&app->queue);
            break;
        }

        start_us = monotonic_us();
        ret = sdl_output_present(&app->viewer, display_buffer, RGB_SIZE);
        elapsed_us = monotonic_us() - start_us;

        if (ret < 0) {
            fprintf(stderr, "[DISPLAY] SDL present failed; display is disabled\n");
            atomic_store(&app->display_enabled, 0);
            break;
        }

        age_ms = monotonic_ms() - frame_timestamp_ms;
        {
            unsigned long long previous_display_frames =
                atomic_fetch_add(&app->display_frames, 1);

            /*
             * The first frame may have waited for SDL window setup.
             * Leave that warm-up frame out of the latency statistics.
             */
            if (previous_display_frames > 0) {
                atomic_fetch_add(&app->display_age_total_ms, age_ms);
                update_atomic_max(&app->display_age_max_ms, age_ms);
            }
        }
        atomic_fetch_add(&app->display_write_total_us, elapsed_us);
        update_atomic_max(&app->display_write_max_us, elapsed_us);
    }

    sdl_output_stop(&app->viewer);
    free(display_buffer);
    printf("[DISPLAY] thread stopped\n");
    return NULL;
}

static void print_periodic_stats(app_context_t *app,
                                 uint64_t *last_report_ms,
                                 uint64_t *last_capture,
                                 uint64_t *last_inference,
                                 uint64_t *last_display)
{
    uint64_t now = monotonic_ms();
    uint64_t capture_total;
    uint64_t inference_total;
    uint64_t display_total;
    uint64_t write_total;
    uint64_t write_avg_us;
    uint64_t write_max_us;
    uint64_t age_total_ms;
    uint64_t age_max_ms;
    uint64_t elapsed_ms;

    if (now - *last_report_ms < 1000ULL)
        return;

    elapsed_ms = now - *last_report_ms;
    capture_total = atomic_load(&app->capture_frames);
    inference_total = atomic_load(&app->inference_frames);
    display_total = atomic_load(&app->display_frames);
    write_total = atomic_load(&app->display_write_total_us);
    write_max_us = atomic_load(&app->display_write_max_us);
    age_total_ms = atomic_load(&app->display_age_total_ms);
    age_max_ms = atomic_load(&app->display_age_max_ms);

    write_avg_us = display_total ? write_total / display_total : 0;

    printf("\n[STATS] capture=%.1f FPS, inference=%.1f FPS, display=%.1f FPS, "
           "display_write_avg=%.2f ms, display_write_max=%.2f ms, "
           "display_age_avg=%.1f ms, display_age_max=%.1f ms, "
           "capture_queue_dropped=%llu, display_overwritten=%llu\n",
           (double)(capture_total - *last_capture) * 1000.0 / elapsed_ms,
           (double)(inference_total - *last_inference) * 1000.0 / elapsed_ms,
           (double)(display_total - *last_display) * 1000.0 / elapsed_ms,
           (double)write_avg_us / 1000.0,
           (double)write_max_us / 1000.0,
           display_total > 1 ?
               (double)age_total_ms / (double)(display_total - 1) : 0.0,
           (double)age_max_ms,
           (unsigned long long)frame_queue_get_dropped(&app->queue),
           (unsigned long long)display_mailbox_get_overwritten(&app->display_mailbox));

    *last_report_ms = now;
    *last_capture = capture_total;
    *last_inference = inference_total;
    *last_display = display_total;
}

static void *inference_thread_func(void *arg)
{
    app_context_t *app = (app_context_t *)arg;
    uint8_t *nv12_buffer = NULL;
    uint8_t *rgb_buffer = NULL;
    detection_t *detections = NULL;
    fatigue_detector_t fatigue_detector;
    uint64_t last_report_ms = monotonic_ms();
    uint64_t last_capture = atomic_load(&app->capture_frames);
    uint64_t last_inference = atomic_load(&app->inference_frames);
    uint64_t last_display = atomic_load(&app->display_frames);

    nv12_buffer = malloc(NV12_SIZE);
    rgb_buffer = malloc(RGB_SIZE);
    detections = calloc(MAX_DETECTIONS, sizeof(*detections));

    if (!nv12_buffer || !rgb_buffer || !detections) {
        fprintf(stderr, "[INFERENCE] buffer allocation failed; stopping pipeline\n");
        atomic_store(&app->stop_requested, 1);
        frame_queue_close(&app->queue);
        goto out;
    }

    fatigue_detect_init(&fatigue_detector);
    printf("[INFERENCE] thread started\n");

    for (;;) {
        video_frame_info_t frame_info;
        int pop_ret;
        int detection_count;
        int convert_ret;
        fatigue_result_t fatigue_result;

        pop_ret = frame_queue_pop(&app->queue,
                                  nv12_buffer,
                                  NV12_SIZE,
                                  &frame_info);
        if (pop_ret == 0)
            break;
        if (pop_ret < 0) {
            fprintf(stderr, "[INFERENCE] frame queue pop failed\n");
            atomic_store(&app->stop_requested, 1);
            frame_queue_close(&app->queue);
            break;
        }

        convert_ret = opencv_nv12_to_rgb(nv12_buffer,
                                         frame_info.width,
                                         frame_info.height,
                                         rgb_buffer);
        if (convert_ret < 0) {
            fprintf(stderr, "[INFERENCE] NV12 to RGB conversion failed\n");
            continue;
        }

        detection_count = inference_run(&app->inference,
                                        rgb_buffer,
                                        RGB_SIZE,
                                        detections,
                                        MAX_DETECTIONS);
        if (detection_count < 0) {
            fprintf(stderr, "[INFERENCE] RKNN inference failed\n");
            continue;
        }

        fatigue_detect_update(&fatigue_detector,
                              detections,
                              detection_count,
                              frame_info.timestamp_ms,
                              &fatigue_result);

        {
            char overlay_text[160];
            snprintf(overlay_text, sizeof(overlay_text),
                     "STATE: %s | eye_closed: %llums | mouth_open: %llums",
                     fatigue_state_name(fatigue_result.state),
                     (unsigned long long)fatigue_result.eye_closed_duration_ms,
                     (unsigned long long)fatigue_result.mouth_open_duration_ms);

            if (opencv_draw_detections_rgb(rgb_buffer,
                                           frame_info.width,
                                           frame_info.height,
                                           detections,
                                           detection_count,
                                           overlay_text) < 0) {
                fprintf(stderr, "[DISPLAY] draw detections failed\n");
            } else if (atomic_load(&app->display_enabled)) {
                /* Copy only the newest completed frame into the display mailbox. */
                if (display_mailbox_publish(&app->display_mailbox,
                                            rgb_buffer,
                                            RGB_SIZE,
                                            frame_info.timestamp_ms) < 0) {
                    atomic_store(&app->display_enabled, 0);
                }
            }
        }

        atomic_fetch_add(&app->inference_frames, 1);
        print_periodic_stats(app,
                             &last_report_ms,
                             &last_capture,
                             &last_inference,
                             &last_display);
    }

out:
    free(nv12_buffer);
    free(rgb_buffer);
    free(detections);
    printf("[INFERENCE] thread stopped\n");
    return NULL;
}

int main(int argc, char **argv)
{
    app_context_t app;
    pthread_t capture_thread;
    pthread_t inference_thread;
    pthread_t display_thread;
    int capture_created = 0;
    int inference_created = 0;
    int display_created = 0;
    int queue_initialized = 0;
    int mailbox_initialized = 0;
    int inference_initialized = 0;
    const char *model_path = "../model/drowsy_v4.rknn";
    const char *device = CAMERA_DEVICE;
    int exit_code = EXIT_FAILURE;

    if (argc >= 2)
        model_path = argv[1];
    if (argc >= 3)
        device = argv[2];

    memset(&app, 0, sizeof(app));
    app.camera.fd = -1;
    atomic_init(&app.stop_requested, 0);
    atomic_init(&app.display_enabled, 0);
    atomic_init(&app.capture_frames, 0);
    atomic_init(&app.inference_frames, 0);
    atomic_init(&app.display_frames, 0);
    atomic_init(&app.display_write_total_us, 0);
    atomic_init(&app.display_write_max_us, 0);
    atomic_init(&app.display_age_total_ms, 0);
    atomic_init(&app.display_age_max_ms, 0);

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);
    signal(SIGPIPE, SIG_IGN);

    printf("========================================\n");
    printf(" Driver Drowsiness Detection\n");
    printf(" V4L2 + RKNN + low-latency SDL display\n");
    printf("========================================\n");
    printf("Model : %s\n", model_path);
    printf("Camera: %s\n", device);

    if (display_mailbox_init(&app.display_mailbox, RGB_SIZE) == 0) {
        mailbox_initialized = 1;
        atomic_store(&app.display_enabled, 1);
    } else {
        fprintf(stderr, "[DISPLAY] mailbox init failed; running without display\n");
    }

    if (v4l2_capture_init(&app.camera,
                          device,
                          IMAGE_WIDTH,
                          IMAGE_HEIGHT) < 0)
        goto cleanup;

    if (frame_queue_init(&app.queue, NV12_SIZE) < 0) {
        fprintf(stderr, "frame queue initialization failed\n");
        goto cleanup;
    }
    queue_initialized = 1;

    if (inference_init(&app.inference, model_path) < 0) {
        fprintf(stderr, "RKNN initialization failed\n");
        goto cleanup;
    }
    inference_initialized = 1;

    if (atomic_load(&app.display_enabled)) {
        if (pthread_create(&display_thread, NULL,
                           display_thread_func, &app) == 0) {
            display_created = 1;
        } else {
            fprintf(stderr, "[DISPLAY] thread creation failed; running without display\n");
            atomic_store(&app.display_enabled, 0);
            display_mailbox_close(&app.display_mailbox);
        }
    }

    if (pthread_create(&inference_thread, NULL,
                       inference_thread_func, &app) != 0) {
        fprintf(stderr, "pthread_create inference failed\n");
        frame_queue_close(&app.queue);
        goto shutdown_threads;
    }
    inference_created = 1;

    if (pthread_create(&capture_thread, NULL,
                       capture_thread_func, &app) != 0) {
        fprintf(stderr, "pthread_create capture failed\n");
        atomic_store(&app.stop_requested, 1);
        frame_queue_close(&app.queue);
    } else {
        capture_created = 1;
        printf("System running. Press Ctrl+C to stop.\n");
    }

    if (capture_created) {
        pthread_join(capture_thread, NULL);
        capture_created = 0;
    }
    frame_queue_close(&app.queue);

    if (inference_created) {
        pthread_join(inference_thread, NULL);
        inference_created = 0;
    }

    exit_code = atomic_load(&app.stop_requested) ? EXIT_FAILURE : EXIT_SUCCESS;

shutdown_threads:
    if (capture_created) {
        atomic_store(&app.stop_requested, 1);
        pthread_join(capture_thread, NULL);
        capture_created = 0;
    }
    if (inference_created) {
        frame_queue_close(&app.queue);
        pthread_join(inference_thread, NULL);
        inference_created = 0;
    }
    if (mailbox_initialized)
        display_mailbox_close(&app.display_mailbox);
    if (display_created) {
        pthread_join(display_thread, NULL);
        display_created = 0;
    }

cleanup:
    atomic_store(&app.display_enabled, 0);
    if (mailbox_initialized)
        display_mailbox_release(&app.display_mailbox);
    if (inference_initialized)
        inference_release(&app.inference);
    if (queue_initialized)
        frame_queue_release(&app.queue);
    v4l2_capture_release(&app.camera);
    printf("Application exited.\n");
    return exit_code;
}
