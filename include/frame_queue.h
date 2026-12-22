#ifndef FRAME_QUEUE_H
#define FRAME_QUEUE_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FRAME_QUEUE_CAPACITY 2

typedef struct {
    int width;
    int height;
    int format;
    int bytesperline;
    size_t size;
    unsigned int sequence;
    uint64_t timestamp_ms;
} video_frame_info_t;

typedef struct {
    uint8_t *data;
    video_frame_info_t info;
} frame_queue_slot_t;

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    frame_queue_slot_t slots[FRAME_QUEUE_CAPACITY];
    size_t frame_size;
    unsigned int head;
    unsigned int count;
    uint64_t dropped_frames;
    int closed;
    int initialized;
} frame_queue_t;

int frame_queue_init(frame_queue_t *queue, size_t frame_size);

/* Copies frame_data into the queue. If full, the oldest queued frame is dropped. */
int frame_queue_push(frame_queue_t *queue,
                     const uint8_t *frame_data,
                     const video_frame_info_t *info);

/*
 * Waits for a frame and copies it to dst.
 * Returns: 1 = frame copied, 0 = queue closed and empty, -1 = error.
 */
int frame_queue_pop(frame_queue_t *queue,
                    uint8_t *dst,
                    size_t dst_capacity,
                    video_frame_info_t *info);

void frame_queue_close(frame_queue_t *queue);
uint64_t frame_queue_get_dropped(frame_queue_t *queue);
void frame_queue_release(frame_queue_t *queue);

#ifdef __cplusplus
}
#endif

#endif
