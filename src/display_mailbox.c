#include "display_mailbox.h"

#include <stdlib.h>
#include <string.h>

int display_mailbox_init(display_mailbox_t *mailbox, size_t frame_size)
{
    if (!mailbox || frame_size == 0)
        return -1;

    memset(mailbox, 0, sizeof(*mailbox));

    if (pthread_mutex_init(&mailbox->mutex, NULL) != 0)
        return -1;

    if (pthread_cond_init(&mailbox->cond, NULL) != 0) {
        pthread_mutex_destroy(&mailbox->mutex);
        return -1;
    }

    mailbox->data = malloc(frame_size);
    if (!mailbox->data) {
        pthread_cond_destroy(&mailbox->cond);
        pthread_mutex_destroy(&mailbox->mutex);
        memset(mailbox, 0, sizeof(*mailbox));
        return -1;
    }

    mailbox->frame_size = frame_size;
    mailbox->initialized = 1;
    return 0;
}

int display_mailbox_publish(display_mailbox_t *mailbox,
                            const uint8_t *frame,
                            size_t frame_size,
                            uint64_t timestamp_ms)
{
    if (!mailbox || !mailbox->initialized || !frame ||
        frame_size != mailbox->frame_size)
        return -1;

    pthread_mutex_lock(&mailbox->mutex);
    if (mailbox->closed) {
        pthread_mutex_unlock(&mailbox->mutex);
        return -1;
    }

    if (mailbox->pending)
        mailbox->overwritten_frames++;

    memcpy(mailbox->data, frame, frame_size);
    mailbox->timestamp_ms = timestamp_ms;
    mailbox->pending = 1;
    pthread_cond_signal(&mailbox->cond);
    pthread_mutex_unlock(&mailbox->mutex);
    return 0;
}

int display_mailbox_take(display_mailbox_t *mailbox,
                         uint8_t *dst,
                         size_t dst_capacity,
                         uint64_t *timestamp_ms)
{
    if (!mailbox || !mailbox->initialized || !dst ||
        dst_capacity < mailbox->frame_size)
        return -1;

    pthread_mutex_lock(&mailbox->mutex);
    while (!mailbox->pending && !mailbox->closed)
        pthread_cond_wait(&mailbox->cond, &mailbox->mutex);

    if (!mailbox->pending && mailbox->closed) {
        pthread_mutex_unlock(&mailbox->mutex);
        return 0;
    }

    memcpy(dst, mailbox->data, mailbox->frame_size);
    if (timestamp_ms)
        *timestamp_ms = mailbox->timestamp_ms;
    mailbox->pending = 0;
    pthread_mutex_unlock(&mailbox->mutex);
    return 1;
}

uint64_t display_mailbox_get_overwritten(display_mailbox_t *mailbox)
{
    uint64_t value;

    if (!mailbox || !mailbox->initialized)
        return 0;

    pthread_mutex_lock(&mailbox->mutex);
    value = mailbox->overwritten_frames;
    pthread_mutex_unlock(&mailbox->mutex);
    return value;
}

void display_mailbox_close(display_mailbox_t *mailbox)
{
    if (!mailbox || !mailbox->initialized)
        return;

    pthread_mutex_lock(&mailbox->mutex);
    mailbox->closed = 1;
    pthread_cond_broadcast(&mailbox->cond);
    pthread_mutex_unlock(&mailbox->mutex);
}

void display_mailbox_release(display_mailbox_t *mailbox)
{
    if (!mailbox || !mailbox->initialized)
        return;

    display_mailbox_close(mailbox);
    free(mailbox->data);
    mailbox->data = NULL;
    pthread_cond_destroy(&mailbox->cond);
    pthread_mutex_destroy(&mailbox->mutex);
    memset(mailbox, 0, sizeof(*mailbox));
}
