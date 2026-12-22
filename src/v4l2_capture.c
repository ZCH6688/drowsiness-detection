#include "v4l2_capture.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define CAPTURE_BUFFER_COUNT 4

static int xioctl(int fd, unsigned long request, void *arg)
{
    int ret;
    do {
        ret = ioctl(fd, request, arg);
    } while (ret == -1 && errno == EINTR);
    return ret;
}

static uint64_t monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000ULL +
           (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void cleanup_buffers(v4l2_capture_t *cap)
{
    unsigned int i;

    if (!cap || !cap->buffers)
        return;

    for (i = 0; i < cap->buffer_count; ++i) {
        if (cap->buffers[i].start && cap->buffers[i].length)
            munmap(cap->buffers[i].start, cap->buffers[i].length);
    }

    free(cap->buffers);
    cap->buffers = NULL;
    cap->buffer_count = 0;
}

int v4l2_capture_init(v4l2_capture_t *cap,
                      const char *device,
                      int width,
                      int height)
{
    struct v4l2_capability capability;
    struct v4l2_format format;
    struct v4l2_requestbuffers request;
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    unsigned int i;
    size_t expected_size;

    if (!cap || !device || width <= 0 || height <= 0 ||
        (width & 1) || (height & 1)) {
        fprintf(stderr, "V4L2: invalid init arguments\n");
        return -1;
    }

    memset(cap, 0, sizeof(*cap));
    cap->fd = -1;

    cap->fd = open(device, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (cap->fd < 0) {
        perror("V4L2: open");
        return -1;
    }

    memset(&capability, 0, sizeof(capability));
    if (xioctl(cap->fd, VIDIOC_QUERYCAP, &capability) < 0) {
        perror("V4L2: VIDIOC_QUERYCAP");
        goto fail;
    }

    {
        uint32_t caps = capability.capabilities;
        if (caps & V4L2_CAP_DEVICE_CAPS)
            caps = capability.device_caps;

        if (!(caps & V4L2_CAP_STREAMING) ||
            !(caps & V4L2_CAP_VIDEO_CAPTURE_MPLANE)) {
            fprintf(stderr,
                    "V4L2: device does not support multi-planar streaming capture\n");
            goto fail;
        }
    }

    memset(&format, 0, sizeof(format));
    format.type = type;
    format.fmt.pix_mp.width = (uint32_t)width;
    format.fmt.pix_mp.height = (uint32_t)height;
    format.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
    format.fmt.pix_mp.field = V4L2_FIELD_ANY;
    format.fmt.pix_mp.num_planes = 1;

    if (xioctl(cap->fd, VIDIOC_S_FMT, &format) < 0) {
        perror("V4L2: VIDIOC_S_FMT");
        goto fail;
    }

    if (format.fmt.pix_mp.pixelformat != V4L2_PIX_FMT_NV12) {
        fprintf(stderr, "V4L2: camera did not accept NV12 format (fourcc=0x%08x)\n",
                format.fmt.pix_mp.pixelformat);
        goto fail;
    }

    if ((int)format.fmt.pix_mp.width != width ||
        (int)format.fmt.pix_mp.height != height) {
        fprintf(stderr, "V4L2: negotiated resolution is %ux%u, requested %dx%d\n",
                format.fmt.pix_mp.width, format.fmt.pix_mp.height, width, height);
        goto fail;
    }

    /*
     * This implementation intentionally supports the configuration already
     * verified on this board: one contiguous NV12 plane with no row padding.
     * If the driver negotiates multiple planes or a padded stride, stop rather
     * than passing incorrectly laid-out data to the current OpenCV wrapper.
     */
    if (format.fmt.pix_mp.num_planes != 1) {
        fprintf(stderr, "V4L2: expected 1 plane, driver negotiated %u\n",
                format.fmt.pix_mp.num_planes);
        goto fail;
    }

    if (format.fmt.pix_mp.plane_fmt[0].bytesperline != (uint32_t)width) {
        fprintf(stderr,
                "V4L2: unsupported bytesperline=%u (expected %d)\n",
                format.fmt.pix_mp.plane_fmt[0].bytesperline, width);
        goto fail;
    }

    expected_size = (size_t)width * (size_t)height * 3U / 2U;
    if (format.fmt.pix_mp.plane_fmt[0].sizeimage < expected_size) {
        fprintf(stderr, "V4L2: sizeimage=%u is smaller than expected frame size=%zu\n",
                format.fmt.pix_mp.plane_fmt[0].sizeimage, expected_size);
        goto fail;
    }

    cap->width = width;
    cap->height = height;
    cap->num_planes = format.fmt.pix_mp.num_planes;
    cap->bytesperline = format.fmt.pix_mp.plane_fmt[0].bytesperline;
    cap->sizeimage = format.fmt.pix_mp.plane_fmt[0].sizeimage;
    cap->frame_size = expected_size;

    memset(&request, 0, sizeof(request));
    request.count = CAPTURE_BUFFER_COUNT;
    request.type = type;
    request.memory = V4L2_MEMORY_MMAP;

    if (xioctl(cap->fd, VIDIOC_REQBUFS, &request) < 0) {
        perror("V4L2: VIDIOC_REQBUFS");
        goto fail;
    }

    if (request.count < 2) {
        fprintf(stderr, "V4L2: driver allocated fewer than 2 buffers\n");
        goto fail;
    }

    cap->buffer_count = request.count;
    cap->buffers = calloc(cap->buffer_count, sizeof(*cap->buffers));
    if (!cap->buffers) {
        perror("V4L2: calloc buffers");
        goto fail;
    }

    for (i = 0; i < cap->buffer_count; ++i) {
        struct v4l2_buffer buffer;
        struct v4l2_plane planes[VIDEO_MAX_PLANES];

        memset(&buffer, 0, sizeof(buffer));
        memset(planes, 0, sizeof(planes));
        buffer.type = type;
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = i;
        buffer.length = 1;
        buffer.m.planes = planes;

        if (xioctl(cap->fd, VIDIOC_QUERYBUF, &buffer) < 0) {
            perror("V4L2: VIDIOC_QUERYBUF");
            goto fail;
        }

        cap->buffers[i].length = planes[0].length;
        cap->buffers[i].start = mmap(NULL,
                                     planes[0].length,
                                     PROT_READ | PROT_WRITE,
                                     MAP_SHARED,
                                     cap->fd,
                                     planes[0].m.mem_offset);

        if (cap->buffers[i].start == MAP_FAILED) {
            cap->buffers[i].start = NULL;
            perror("V4L2: mmap");
            goto fail;
        }

        memset(&buffer, 0, sizeof(buffer));
        memset(planes, 0, sizeof(planes));
        buffer.type = type;
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = i;
        buffer.length = 1;
        buffer.m.planes = planes;
        planes[0].length = (uint32_t)cap->buffers[i].length;

        if (xioctl(cap->fd, VIDIOC_QBUF, &buffer) < 0) {
            perror("V4L2: VIDIOC_QBUF");
            goto fail;
        }
    }

    if (xioctl(cap->fd, VIDIOC_STREAMON, &type) < 0) {
        perror("V4L2: VIDIOC_STREAMON");
        goto fail;
    }

    cap->streaming = 1;

    printf("V4L2 capture initialized:\n");
    printf("  device       : %s\n", device);
    printf("  resolution   : %dx%d\n", cap->width, cap->height);
    printf("  format       : NV12\n");
    printf("  planes       : %u\n", cap->num_planes);
    printf("  bytesperline : %u\n", cap->bytesperline);
    printf("  sizeimage    : %u\n", cap->sizeimage);
    printf("  frame size   : %zu\n", cap->frame_size);
    printf("  MMAP buffers : %u\n", cap->buffer_count);

    return 0;

fail:
    v4l2_capture_release(cap);
    return -1;
}

int v4l2_capture_read(v4l2_capture_t *cap,
                      uint8_t *dst,
                      size_t dst_capacity,
                      int timeout_ms,
                      uint64_t *timestamp_ms,
                      unsigned int *sequence)
{
    struct pollfd pfd;
    struct v4l2_buffer buffer;
    struct v4l2_plane planes[VIDEO_MAX_PLANES];
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    int poll_ret;
    int result = -1;
    unsigned int index;

    if (!cap || cap->fd < 0 || !cap->streaming || !dst ||
        dst_capacity < cap->frame_size)
        return -1;

    pfd.fd = cap->fd;
    pfd.events = POLLIN | POLLPRI;
    pfd.revents = 0;

    do {
        poll_ret = poll(&pfd, 1, timeout_ms);
    } while (poll_ret < 0 && errno == EINTR);

    if (poll_ret == 0)
        return 0;
    if (poll_ret < 0) {
        perror("V4L2: poll");
        return -1;
    }
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        fprintf(stderr, "V4L2: poll reported device error (revents=0x%x)\n",
                pfd.revents);
        return -1;
    }

    memset(&buffer, 0, sizeof(buffer));
    memset(planes, 0, sizeof(planes));
    buffer.type = type;
    buffer.memory = V4L2_MEMORY_MMAP;
    buffer.length = 1;
    buffer.m.planes = planes;

    if (xioctl(cap->fd, VIDIOC_DQBUF, &buffer) < 0) {
        if (errno == EAGAIN)
            return 0;
        perror("V4L2: VIDIOC_DQBUF");
        return -1;
    }

    index = buffer.index;
    if (index >= cap->buffer_count) {
        fprintf(stderr, "V4L2: invalid buffer index %u\n", index);
        goto requeue;
    }

    {
        size_t data_offset = planes[0].data_offset;
        size_t bytes_used = planes[0].bytesused;

        if (bytes_used < data_offset ||
            bytes_used - data_offset < cap->frame_size ||
            data_offset + cap->frame_size > cap->buffers[index].length) {
            fprintf(stderr,
                    "V4L2: invalid frame size (bytesused=%zu, offset=%zu, need=%zu, mmap=%zu)\n",
                    bytes_used, data_offset, cap->frame_size,
                    cap->buffers[index].length);
            goto requeue;
        }

        memcpy(dst,
               (const uint8_t *)cap->buffers[index].start + data_offset,
               cap->frame_size);
    }

    if (timestamp_ms)
        *timestamp_ms = monotonic_ms();
    if (sequence)
        *sequence = buffer.sequence;

    result = 1;

requeue:
    memset(&buffer, 0, sizeof(buffer));
    memset(planes, 0, sizeof(planes));
    buffer.type = type;
    buffer.memory = V4L2_MEMORY_MMAP;
    buffer.index = index;
    buffer.length = 1;
    buffer.m.planes = planes;
    planes[0].length = (uint32_t)cap->buffers[index].length;

    if (xioctl(cap->fd, VIDIOC_QBUF, &buffer) < 0) {
        perror("V4L2: VIDIOC_QBUF after dequeue");
        return -1;
    }

    return result;
}

void v4l2_capture_release(v4l2_capture_t *cap)
{
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;

    if (!cap)
        return;

    if (cap->fd >= 0 && cap->streaming) {
        if (xioctl(cap->fd, VIDIOC_STREAMOFF, &type) < 0)
            perror("V4L2: VIDIOC_STREAMOFF");
        cap->streaming = 0;
    }

    cleanup_buffers(cap);

    if (cap->fd >= 0) {
        close(cap->fd);
        cap->fd = -1;
    }
}
