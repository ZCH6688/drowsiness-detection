#include "ffplay_output.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static int write_all(int fd, const uint8_t *data, size_t size)
{
    size_t written = 0;

    while (written < size) {
        ssize_t ret = write(fd, data + written, size - written);

        if (ret < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (ret == 0)
            return -1;
        written += (size_t)ret;
    }

    return 0;
}

int ffplay_output_start(ffplay_output_t *output,
                        int width,
                        int height,
                        int fps)
{
    int pipe_fd[2];
    pid_t pid;
    char video_size[64];
    char frame_rate[16];

    if (!output || width <= 0 || height <= 0 || fps <= 0)
        return -1;

    memset(output, 0, sizeof(*output));
    output->pipe_fd = -1;
    output->child_pid = -1;

    if (pipe(pipe_fd) < 0) {
        perror("ffplay: pipe");
        return -1;
    }

    snprintf(video_size, sizeof(video_size), "%dx%d", width, height);
    snprintf(frame_rate, sizeof(frame_rate), "%d", fps);

    pid = fork();
    if (pid < 0) {
        perror("ffplay: fork");
        close(pipe_fd[0]);
        close(pipe_fd[1]);
        return -1;
    }

    if (pid == 0) {
        close(pipe_fd[1]);
        if (dup2(pipe_fd[0], STDIN_FILENO) < 0) {
            perror("ffplay: dup2");
            _exit(127);
        }
        close(pipe_fd[0]);

        execlp("ffplay", "ffplay",
               "-hide_banner",
               "-loglevel", "warning",
               "-fflags", "nobuffer",
               "-flags", "low_delay",
               "-probesize", "32",
               "-analyzeduration", "0",
               "-framedrop",
               "-sync", "video",
               "-f", "rawvideo",
               "-pixel_format", "rgb24",
               "-video_size", video_size,
               "-framerate", frame_rate,
               "-i", "pipe:0",
               NULL);

        perror("execlp ffplay");
        _exit(127);
    }

    close(pipe_fd[0]);
    output->pipe_fd = pipe_fd[1];
    output->child_pid = (int)pid;
    output->width = width;
    output->height = height;
    output->fps = fps;
    output->started = 1;

    printf("[FFPLAY] started: %dx%d RGB24, input clock %d FPS (pid=%d)\n",
           width, height, fps, (int)pid);
    return 0;
}

int ffplay_output_write(ffplay_output_t *output,
                        const uint8_t *rgb_data,
                        size_t data_size)
{
    size_t expected_size;

    if (!output || !output->started || output->pipe_fd < 0 || !rgb_data)
        return -1;

    expected_size = (size_t)output->width *
                    (size_t)output->height * 3U;
    if (data_size != expected_size) {
        fprintf(stderr, "[FFPLAY] invalid RGB frame size: got %zu, expected %zu\n",
                data_size, expected_size);
        return -1;
    }

    if (write_all(output->pipe_fd, rgb_data, data_size) < 0) {
        if (errno == EPIPE)
            fprintf(stderr, "[FFPLAY] viewer closed the pipe\n");
        else
            perror("[FFPLAY] write");
        return -1;
    }

    return 0;
}

void ffplay_output_stop(ffplay_output_t *output)
{
    int status;
    pid_t ret;

    if (!output)
        return;

    if (output->pipe_fd >= 0) {
        close(output->pipe_fd);
        output->pipe_fd = -1;
    }

    if (output->child_pid > 0) {
        do {
            ret = waitpid((pid_t)output->child_pid, &status, 0);
        } while (ret < 0 && errno == EINTR);

        if (ret > 0 && WIFEXITED(status) && WEXITSTATUS(status) != 0)
            fprintf(stderr, "[FFPLAY] exited with status %d\n", WEXITSTATUS(status));
        output->child_pid = -1;
    }

    output->started = 0;
}
