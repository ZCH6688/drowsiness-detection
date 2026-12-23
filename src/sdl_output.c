#include "sdl_output.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/*
 * The board has the SDL2 runtime installed as an ffplay dependency but not
 * the -dev package. Declare only the small ABI surface used here. The
 * constants below are the stable SDL2 ABI values from SDL_render.h,
 * SDL_pixels.h and SDL_events.h.
 */
typedef struct SDL_Window SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;
typedef struct SDL_Texture SDL_Texture;

typedef int SDL_bool;

typedef struct {
    const char *name;
    uint32_t flags;
    uint32_t num_texture_formats;
    uint32_t texture_formats[16];
    int max_texture_width;
    int max_texture_height;
} sdl_renderer_info_compat_t;

extern int SDL_Init(uint32_t flags);
extern void SDL_Quit(void);
extern const char *SDL_GetError(void);
extern SDL_bool SDL_SetHint(const char *name, const char *value);
extern const char *SDL_GetCurrentVideoDriver(void);
extern SDL_Window *SDL_CreateWindow(const char *title, int x, int y,
                                    int w, int h, uint32_t flags);
extern void SDL_DestroyWindow(SDL_Window *window);
extern SDL_Renderer *SDL_CreateRenderer(SDL_Window *window, int index,
                                        uint32_t flags);
extern void SDL_DestroyRenderer(SDL_Renderer *renderer);
extern SDL_Texture *SDL_CreateTexture(SDL_Renderer *renderer, uint32_t format,
                                      int access, int w, int h);
extern int SDL_GetRendererInfo(SDL_Renderer *renderer,
                               sdl_renderer_info_compat_t *info);
extern void SDL_DestroyTexture(SDL_Texture *texture);
extern int SDL_UpdateTexture(SDL_Texture *texture, const void *rect,
                             const void *pixels, int pitch);
extern int SDL_RenderCopy(SDL_Renderer *renderer, SDL_Texture *texture,
                          const void *srcrect, const void *dstrect);
extern void SDL_RenderPresent(SDL_Renderer *renderer);
extern int SDL_PollEvent(void *event);

#define SDL_INIT_VIDEO                    0x00000020u
#define SDL_WINDOW_SHOWN                  0x00000004u
#define SDL_WINDOWPOS_UNDEFINED           0x1FFF0000u
#define SDL_RENDERER_SOFTWARE             0x00000001u
#define SDL_RENDERER_ACCELERATED          0x00000002u
#define SDL_TEXTUREACCESS_STREAMING       1
#define SDL_PIXELFORMAT_RGB24             0x17101803u

#define SDL_QUIT_EVENT                    0x100u
#define SDL_WINDOWEVENT                   0x200u
#define SDL_WINDOWEVENT_CLOSE             14u
#define SDL_KEYDOWN                       0x300u
#define SDLK_ESCAPE                       27
#define SDLK_q                            113

typedef struct {
    uint32_t type;
    uint32_t timestamp;
    uint32_t windowID;
    uint8_t event;
} sdl_window_event_compat_t;

typedef struct {
    uint32_t type;
    uint32_t timestamp;
    uint32_t windowID;
    uint8_t state;
    uint8_t repeat;
    uint8_t padding2[2];
    int32_t scancode;
    int32_t sym;
    uint16_t mod;
    uint32_t unused;
} sdl_keyboard_event_compat_t;

typedef union {
    uint32_t type;
    sdl_window_event_compat_t window;
    sdl_keyboard_event_compat_t key;
    uint8_t padding[56];
} sdl_event_compat_t;

int sdl_output_start(sdl_output_t *output, int width, int height)
{
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;

    if (!output || width <= 0 || height <= 0)
        return -1;

    memset(output, 0, sizeof(*output));

    /* Keep our SIGINT/SIGTERM handlers instead of letting SDL consume them. */
    SDL_SetHint("SDL_NO_SIGNAL_HANDLERS", "1");

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "[DISPLAY] SDL_Init failed: %s\n", SDL_GetError());
        return -1;
    }
    output->initialized = 1;

    window = SDL_CreateWindow("Drowsiness Detection",
                              (int)SDL_WINDOWPOS_UNDEFINED,
                              (int)SDL_WINDOWPOS_UNDEFINED,
                              width, height, SDL_WINDOW_SHOWN);
    if (!window) {
        fprintf(stderr, "[DISPLAY] SDL_CreateWindow failed: %s\n", SDL_GetError());
        sdl_output_stop(output);
        return -1;
    }
    output->window = window;

    /*
     * This board renders X11 through llvmpipe (no usable GPU GL driver).
     * The software renderer avoids the failed GLX probes and extra GL
     * staging, and never waits for a display refresh clock.
     */
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer)
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    if (!renderer) {
        fprintf(stderr, "[DISPLAY] SDL_CreateRenderer failed: %s\n", SDL_GetError());
        sdl_output_stop(output);
        return -1;
    }
    output->renderer = renderer;

    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24,
                                SDL_TEXTUREACCESS_STREAMING, width, height);
    if (!texture) {
        fprintf(stderr, "[DISPLAY] SDL_CreateTexture failed: %s\n", SDL_GetError());
        sdl_output_stop(output);
        return -1;
    }
    output->texture = texture;
    output->width = width;
    output->height = height;

    {
        sdl_renderer_info_compat_t info;

        memset(&info, 0, sizeof(info));
        if (SDL_GetRendererInfo(renderer, &info) == 0 && info.name)
            printf("[DISPLAY] SDL window ready: %dx%d RGB24, video driver=%s, renderer=%s\n",
                   width, height,
                   SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "unknown",
                   info.name);
        else
            printf("[DISPLAY] SDL window ready: %dx%d RGB24, video driver=%s\n",
                   width, height,
                   SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "unknown");
    }
    return 0;
}

int sdl_output_should_close(sdl_output_t *output)
{
    sdl_event_compat_t event;

    if (!output || !output->initialized)
        return 1;

    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT_EVENT)
            return 1;
        if (event.type == SDL_WINDOWEVENT &&
            event.window.event == SDL_WINDOWEVENT_CLOSE)
            return 1;
        if (event.type == SDL_KEYDOWN && !event.key.repeat &&
            (event.key.sym == SDLK_ESCAPE || event.key.sym == SDLK_q))
            return 1;
    }

    return 0;
}

int sdl_output_present(sdl_output_t *output,
                       const uint8_t *rgb_data,
                       size_t data_size)
{
    size_t expected_size;

    if (!output || !output->initialized || !output->texture ||
        !output->renderer || !rgb_data)
        return -1;

    expected_size = (size_t)output->width * (size_t)output->height * 3U;
    if (data_size != expected_size)
        return -1;

    if (SDL_UpdateTexture((SDL_Texture *)output->texture, NULL,
                          rgb_data, output->width * 3) != 0) {
        fprintf(stderr, "[DISPLAY] SDL_UpdateTexture failed: %s\n", SDL_GetError());
        return -1;
    }

    if (SDL_RenderCopy((SDL_Renderer *)output->renderer,
                       (SDL_Texture *)output->texture, NULL, NULL) != 0) {
        fprintf(stderr, "[DISPLAY] SDL_RenderCopy failed: %s\n", SDL_GetError());
        return -1;
    }

    SDL_RenderPresent((SDL_Renderer *)output->renderer);
    return 0;
}

void sdl_output_stop(sdl_output_t *output)
{
    if (!output)
        return;

    if (output->texture) {
        SDL_DestroyTexture((SDL_Texture *)output->texture);
        output->texture = NULL;
    }
    if (output->renderer) {
        SDL_DestroyRenderer((SDL_Renderer *)output->renderer);
        output->renderer = NULL;
    }
    if (output->window) {
        SDL_DestroyWindow((SDL_Window *)output->window);
        output->window = NULL;
    }
    if (output->initialized) {
        SDL_Quit();
        output->initialized = 0;
    }
    output->width = 0;
    output->height = 0;
}
