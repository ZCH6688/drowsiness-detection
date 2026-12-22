#ifndef FFPLAY_OUTPUT_H
#define FFPLAY_OUTPUT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int pipe_fd;
    int child_pid;
    int width;
    int height;
    int fps;
    int started;
} ffplay_output_t;

/* Starts ffplay and connects its stdin to an RGB24 raw-video pipe. */
int ffplay_output_start(ffplay_output_t *output,
                        int width,
                        int height,
                        int fps);

/* Writes one tightly packed RGB24 frame. Returns 0 on success, -1 on failure. */
int ffplay_output_write(ffplay_output_t *output,
                        const uint8_t *rgb_data,
                        size_t data_size);

void ffplay_output_stop(ffplay_output_t *output);

#ifdef __cplusplus
}
#endif

#endif
