#include "frame_queue.h"

#include <stdlib.h>
#include <string.h>

int frame_queue_init(frame_queue_t *queue, size_t frame_size)
{
    unsigned int i;

    if (!queue || frame_size == 0)
        return -1;

    memset(queue, 0, sizeof(*queue));

    if (pthread_mutex_init(&queue->mutex, NULL) != 0)
        return -1;

    if (pthread_cond_init(&queue->cond, NULL) != 0) {
        pthread_mutex_destroy(&queue->mutex);
        return -1;
    }

    queue->frame_size = frame_size;

    for (i = 0; i < FRAME_QUEUE_CAPACITY; ++i) {
        queue->slots[i].data = malloc(frame_size);
        if (!queue->slots[i].data) {
            while (i > 0)
                free(queue->slots[--i].data);
            pthread_cond_destroy(&queue->cond);
            pthread_mutex_destroy(&queue->mutex);
            memset(queue, 0, sizeof(*queue));
            return -1;
        }
    }

    queue->initialized = 1;
    return 0;
}

int frame_queue_push(frame_queue_t *queue,
                     const uint8_t *frame_data,
                     const video_frame_info_t *info)
{
    unsigned int tail;

    if (!queue || !queue->initialized || !frame_data || !info ||
        info->size != queue->frame_size)
        return -1;

    pthread_mutex_lock(&queue->mutex);

    if (queue->closed) {
        pthread_mutex_unlock(&queue->mutex);
        return -1;
    }

    if (queue->count == FRAME_QUEUE_CAPACITY) {
        queue->head = (queue->head + 1U) % FRAME_QUEUE_CAPACITY;
        queue->count--;
        queue->dropped_frames++;
    }

    tail = (queue->head + queue->count) % FRAME_QUEUE_CAPACITY;
    memcpy(queue->slots[tail].data, frame_data, queue->frame_size);
    queue->slots[tail].info = *info;
    queue->count++;

    pthread_cond_signal(&queue->cond);
    pthread_mutex_unlock(&queue->mutex);
    return 0;
}

int frame_queue_pop(frame_queue_t *queue,
                    uint8_t *dst,
                    size_t dst_capacity,
                    video_frame_info_t *info)
{
    if (!queue || !queue->initialized || !dst || !info ||
        dst_capacity < queue->frame_size)
        return -1;

    pthread_mutex_lock(&queue->mutex);

    while (queue->count == 0 && !queue->closed)
        pthread_cond_wait(&queue->cond, &queue->mutex);

    if (queue->count == 0 && queue->closed) {
        pthread_mutex_unlock(&queue->mutex);
        return 0;
    }

    memcpy(dst, queue->slots[queue->head].data, queue->frame_size);
    *info = queue->slots[queue->head].info;

    queue->head = (queue->head + 1U) % FRAME_QUEUE_CAPACITY;
    queue->count--;

    pthread_mutex_unlock(&queue->mutex);
    return 1;
}

void frame_queue_close(frame_queue_t *queue)
{
    if (!queue || !queue->initialized)
        return;

    pthread_mutex_lock(&queue->mutex);
    queue->closed = 1;
    pthread_cond_broadcast(&queue->cond);
    pthread_mutex_unlock(&queue->mutex);
}

uint64_t frame_queue_get_dropped(frame_queue_t *queue)
{
    uint64_t value = 0;

    if (!queue || !queue->initialized)
        return 0;

    pthread_mutex_lock(&queue->mutex);
    value = queue->dropped_frames;
    pthread_mutex_unlock(&queue->mutex);

    return value;
}

void frame_queue_release(frame_queue_t *queue)
{
    unsigned int i;

    if (!queue || !queue->initialized)
        return;

    frame_queue_close(queue);

    for (i = 0; i < FRAME_QUEUE_CAPACITY; ++i) {
        free(queue->slots[i].data);
        queue->slots[i].data = NULL;
    }

    pthread_cond_destroy(&queue->cond);
    pthread_mutex_destroy(&queue->mutex);
    memset(queue, 0, sizeof(*queue));
}
