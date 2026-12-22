#include "v4l2_capture.h"
#include "frame_queue.h"
#include "opencv_wrapper.h"
#include "inference.h"
#include "fatigue_detect.h"
#include "ffplay_output.h"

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

typedef struct {
    v4l2_capture_t camera;
    frame_queue_t queue;
    inference_context inference;
    ffplay_output_t viewer;
    atomic_int stop_requested;
} app_context_t;

static volatile sig_atomic_t g_signal_stop = 0;

static uint64_t monotonic_ms(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;

    return (uint64_t)ts.tv_sec * 1000ULL +
           (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void handle_signal(int signo)
{
    (void)signo;
    g_signal_stop = 1;
}

static void *capture_thread_func(void *arg)
{
    app_context_t *app = (app_context_t *)arg;
    uint8_t *capture_buffer = NULL;

    capture_buffer = malloc(NV12_SIZE);
    if (!capture_buffer) {
        perror("capture thread malloc");
        atomic_store(&app->stop_requested, 1);
        frame_queue_close(&app->queue);
        return NULL;
    }

    printf("[CAPTURE] thread started\n");

    while (!g_signal_stop &&
           !atomic_load(&app->stop_requested)) {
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
            fprintf(stderr, "[CAPTURE] camera read failed\n");
            atomic_store(&app->stop_requested, 1);
            break;
        }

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
                if (!g_signal_stop)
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

static void print_detections(const detection_t *detections, int count)
{
    static const char *class_names[] = {
        "eye_open", "eye_closed", "mouth_open"
    };
    int i;

    for (i = 0; i < count; ++i) {
        int id = detections[i].class_id;
        const char *name = (id >= 0 && id < 3) ?
                           class_names[id] : "unknown";

        printf("  %-10s conf=%.3f box=[%.1f, %.1f, %.1f, %.1f]\n",
               name,
               detections[i].confidence,
               detections[i].x1,
               detections[i].y1,
               detections[i].x2,
               detections[i].y2);
    }
}

static void *inference_thread_func(void *arg)
{
    app_context_t *app = (app_context_t *)arg;
    uint8_t *nv12_buffer = NULL;
    uint8_t *rgb_buffer = NULL;
    detection_t *detections = NULL;
    fatigue_detector_t fatigue_detector;
    uint64_t processed_frames = 0;
    uint64_t last_report_ms = monotonic_ms();

    nv12_buffer = malloc(NV12_SIZE);
    rgb_buffer = malloc(RGB_SIZE);
    detections = calloc(MAX_DETECTIONS, sizeof(*detections));

    if (!nv12_buffer || !rgb_buffer || !detections) {
        fprintf(stderr, "[INFERENCE] buffer allocation failed\n");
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

        processed_frames++;

        printf("\n[FRAME] seq=%u processed=%llu detections=%d state=%s\n",
               frame_info.sequence,
               (unsigned long long)processed_frames,
               detection_count,
               fatigue_state_name(fatigue_result.state));

        print_detections(detections, detection_count);

        if (fatigue_result.eye_closed_duration_ms > 0 ||
            fatigue_result.mouth_open_duration_ms > 0) {
            printf("  eye_closed_duration=%llu ms, mouth_open_duration=%llu ms\n",
                   (unsigned long long)fatigue_result.eye_closed_duration_ms,
                   (unsigned long long)fatigue_result.mouth_open_duration_ms);
        }

        /* Draw on the RGB frame only after inference has consumed the input. */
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
            } else if (app->viewer.started &&
                       ffplay_output_write(&app->viewer,
                                           rgb_buffer,
                                           RGB_SIZE) < 0) {
                fprintf(stderr, "[DISPLAY] ffplay output disabled; inference continues\n");
                ffplay_output_stop(&app->viewer);
            }
        }

        {
            uint64_t now = monotonic_ms();
            if (now - last_report_ms >= 5000ULL) {
                printf("[STATS] processed=%llu queue_dropped=%llu\n",
                       (unsigned long long)processed_frames,
                       (unsigned long long)frame_queue_get_dropped(&app->queue));
                last_report_ms = now;
            }
        }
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
    int capture_thread_created = 0;
    int inference_thread_created = 0;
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

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);
    /* If ffplay is closed independently, write() should return EPIPE, not kill us. */
    signal(SIGPIPE, SIG_IGN);

    printf("========================================\n");
    printf(" Driver Drowsiness Detection\n");
    printf(" Dual-thread V4L2 + RKNN pipeline\n");
    printf("========================================\n");
    printf("Model : %s\n", model_path);
    printf("Camera: %s\n", device);

    /* Start ffplay before opening camera/RKNN resources, so the child does not inherit them. */
    if (ffplay_output_start(&app.viewer, IMAGE_WIDTH, IMAGE_HEIGHT, 15) < 0)
        fprintf(stderr, "[FFPLAY] could not start viewer; continuing without display\n");

    if (v4l2_capture_init(&app.camera,
                         device,
                         IMAGE_WIDTH,
                         IMAGE_HEIGHT) < 0) {
        goto cleanup;
    }

    if (frame_queue_init(&app.queue, NV12_SIZE) < 0) {
        fprintf(stderr, "frame queue initialization failed\n");
        goto cleanup;
    }

    if (inference_init(&app.inference, model_path) < 0) {
        fprintf(stderr, "RKNN initialization failed\n");
        goto cleanup_queue;
    }

    if (pthread_create(&inference_thread, NULL,
                       inference_thread_func, &app) != 0) {
        perror("pthread_create inference");
        goto cleanup_inference;
    }
    inference_thread_created = 1;

    if (pthread_create(&capture_thread, NULL,
                       capture_thread_func, &app) != 0) {
        perror("pthread_create capture");
        atomic_store(&app.stop_requested, 1);
        frame_queue_close(&app.queue);
        goto join_threads;
    }
    capture_thread_created = 1;

    printf("System running. Press Ctrl+C to stop.\n");

    pthread_join(capture_thread, NULL);
    capture_thread_created = 0;

    /* Capture thread closes the queue; inference drains remaining frames. */
    pthread_join(inference_thread, NULL);
    inference_thread_created = 0;

    exit_code = EXIT_SUCCESS;

join_threads:
    if (capture_thread_created) {
        g_signal_stop = 1;
        pthread_join(capture_thread, NULL);
    }
    if (inference_thread_created) {
        frame_queue_close(&app.queue);
        pthread_join(inference_thread, NULL);
    }

cleanup_inference:
    inference_release(&app.inference);

cleanup_queue:
    frame_queue_release(&app.queue);

cleanup:
    ffplay_output_stop(&app.viewer);
    v4l2_capture_release(&app.camera);
    printf("Application exited.\n");
    return exit_code;
}
