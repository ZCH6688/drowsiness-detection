#ifndef V4L2_CAPTURE_H
#define V4L2_CAPTURE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define V4L2_CAPTURE_DEFAULT_DEVICE "/dev/video11"

typedef struct {
    void *start;
    size_t length;
} v4l2_mmap_buffer_t;

typedef struct {
    int fd;
    int width;
    int height;
    unsigned int buffer_count;
    unsigned int num_planes;
    unsigned int bytesperline;
    unsigned int sizeimage;
    size_t frame_size;
    v4l2_mmap_buffer_t *buffers;
    int streaming;
} v4l2_capture_t;

int v4l2_capture_init(v4l2_capture_t *cap,
                      const char *device,
                      int width,
                      int height);

 /*
  * Copies one tightly-packed NV12 frame into dst.
  * Returns: 1 = frame received, 0 = timeout/no frame, -1 = error.
  */
int v4l2_capture_read(v4l2_capture_t *cap,
                      uint8_t *dst,
                      size_t dst_capacity,
                      int timeout_ms,
                      uint64_t *timestamp_ms,
                      unsigned int *sequence);

void v4l2_capture_release(v4l2_capture_t *cap);

#ifdef __cplusplus
}
#endif

#endif
