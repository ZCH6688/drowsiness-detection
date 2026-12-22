#ifndef DISPLAY_MAILBOX_H
#define DISPLAY_MAILBOX_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    uint8_t *data;
    size_t frame_size;
    uint64_t overwritten_frames;
    int pending;
    int closed;
    int initialized;
} display_mailbox_t;

/* A one-frame mailbox: a new frame replaces an older frame not yet consumed. */
int display_mailbox_init(display_mailbox_t *mailbox, size_t frame_size);
int display_mailbox_publish(display_mailbox_t *mailbox,
                            const uint8_t *frame,
                            size_t frame_size);
/* Blocks until a frame is available or the mailbox is closed.
 * Returns 1 for a frame, 0 for closed and empty, -1 for an error.
 */
int display_mailbox_take(display_mailbox_t *mailbox,
                         uint8_t *dst,
                         size_t dst_capacity);
uint64_t display_mailbox_get_overwritten(display_mailbox_t *mailbox);
void display_mailbox_close(display_mailbox_t *mailbox);
void display_mailbox_release(display_mailbox_t *mailbox);

#ifdef __cplusplus
}
#endif

#endif
