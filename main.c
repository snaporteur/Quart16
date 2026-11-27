/*
 * main.c - desktop front-end (raylib). Development and tests only.
 *
 * Rebuilds each frame from the bands that e_render presents, shows it scaled
 * x3, maps the keyboard to E_BTN_*, and feeds the frame time to the engine.
 * Floats are allowed here (and only here among the C files).
 *
 * Usage: tinyengine [--frames N] [--screenshot out.png]
 *   --frames N         quit after N frames; the time step is then a fixed
 *                      1/60 s instead of the measured one, so the output is
 *                      deterministic
 *   --screenshot PATH  after the last frame (N, or 60 when --frames is not
 *                      given), save the 320x222 engine frame to PATH (the
 *                      extension picks the format, e.g. .png) and quit
 *
 * Keys (raylib names keys after the US layout, so these are physical
 * positions: Z/X/A/S are W/X/Q/S on an AZERTY keyboard):
 *   arrows = D-pad, Z = A, X = B, A = X, S = Y, Q = L, W = R,
 *   Enter = START, Backspace = SELECT, Escape = quit.
 */
#include "e_engine.h"
#include "data.h"

#include "raylib.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WINDOW_SCALE 3
#define DEFAULT_SCREENSHOT_FRAMES 60

/* The frame being rebuilt from the bands, RGBA8. */
static Color frame_rgba[E_SCREEN_W * E_SCREEN_H];

/* ------------------------------------------------------------------------- */
/* Platform hooks                                                            */
/* ------------------------------------------------------------------------- */

void e_assert_fail(const char *expr, const char *file, int line)
{
    fprintf(stderr, "tinyengine: assertion failed: %s (%s:%d)\n", expr, file, line);
    abort();
}

uint32_t e_platform_time_us(void)
{
    return (uint32_t)(unsigned long long)(GetTime() * 1000000.0);
}

/* ------------------------------------------------------------------------- */
/* Present: RGB565 band -> RGBA8 rows of the frame                           */
/* ------------------------------------------------------------------------- */

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    Color *dst = frame_rgba + (size_t)y * E_SCREEN_W;
    int n = E_SCREEN_W * h;
    int i;

    (void)user;
    for (i = 0; i < n; ++i) {
        e_color c = pixels[i];
        dst[i].r = E_COLOR_R8(c);
        dst[i].g = E_COLOR_G8(c);
        dst[i].b = E_COLOR_B8(c);
        dst[i].a = 255;
    }
}

/* ------------------------------------------------------------------------- */
/* Input                                                                     */
/* ------------------------------------------------------------------------- */

static uint32_t read_buttons(void)
{
    static const struct { int key; uint32_t button; } map[] = {
        { KEY_UP, E_BTN_UP },       { KEY_DOWN, E_BTN_DOWN },
        { KEY_LEFT, E_BTN_LEFT },   { KEY_RIGHT, E_BTN_RIGHT },
        { KEY_Z, E_BTN_A },         { KEY_X, E_BTN_B },
        { KEY_A, E_BTN_X },         { KEY_S, E_BTN_Y },
        { KEY_Q, E_BTN_L },         { KEY_W, E_BTN_R },
        { KEY_ENTER, E_BTN_START }, { KEY_BACKSPACE, E_BTN_SELECT },
    };
    uint32_t held = 0;
    size_t i;

    for (i = 0; i < sizeof(map) / sizeof(map[0]); ++i) {
        if (IsKeyDown(map[i].key)) {
            held |= map[i].button;
        }
    }
    return held;
}

/* ------------------------------------------------------------------------- */
/* Main                                                                      */
/* ------------------------------------------------------------------------- */

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s [--frames N] [--screenshot out.png]\n", argv0);
}

int main(int argc, char **argv)
{
    long max_frames = 0;          /* 0 = run until the window closes */
    const char *screenshot = NULL;
    e_engine *engine;
    Texture2D texture;
    uint32_t prev_held = 0;
    long frame = 0;
    int status = 0;
    int i;

    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            max_frames = strtol(argv[++i], NULL, 10);
            if (max_frames <= 0) {
                usage(argv[0]);
                return 2;
            }
        } else if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            screenshot = argv[++i];
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    if (screenshot != NULL && max_frames == 0) {
        max_frames = DEFAULT_SCREENSHOT_FRAMES;
    }

    engine = e_init(&g_game_data);
    if (engine == NULL) {
        fprintf(stderr, "tinyengine: e_init failed (game data version %u, engine expects %u)\n",
                (unsigned)g_game_data.version, (unsigned)E_ASSETS_VERSION);
        return 1;
    }

    SetTraceLogLevel(LOG_WARNING);
    InitWindow(E_SCREEN_W * WINDOW_SCALE, E_SCREEN_H * WINDOW_SCALE, "tinyengine");
    SetExitKey(KEY_ESCAPE);
    SetTargetFPS(60);

    {
        Image image;
        image.data = frame_rgba;
        image.width = E_SCREEN_W;
        image.height = E_SCREEN_H;
        image.mipmaps = 1;
        image.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
        texture = LoadTextureFromImage(image);
        SetTextureFilter(texture, TEXTURE_FILTER_POINT);
    }

    while (!WindowShouldClose()) {
        e_input input;
        e_fx dt;

        input.held = read_buttons();
        input.pressed = input.held & ~prev_held;
        prev_held = input.held;

        if (max_frames > 0) {
            dt = E_FX_FRAC(1, 60);
        } else {
            float seconds = GetFrameTime();
            if (seconds > 0.1f) {
                seconds = 0.1f;       /* after a stall, do not jump ahead */
            }
            dt = (e_fx)(seconds * (float)E_FX_ONE);
        }

        e_update(engine, &input, dt);
        e_render(engine, present_band, NULL);
        UpdateTexture(texture, frame_rgba);

        BeginDrawing();
        ClearBackground(BLACK);
        DrawTextureEx(texture, (Vector2){ 0.0f, 0.0f }, 0.0f, (float)WINDOW_SCALE, WHITE);
        DrawFPS(8, 8);
        EndDrawing();

        ++frame;
        if (max_frames > 0 && frame >= max_frames) {
            break;
        }
    }

    if (screenshot != NULL) {
        Image image;
        image.data = frame_rgba;
        image.width = E_SCREEN_W;
        image.height = E_SCREEN_H;
        image.mipmaps = 1;
        image.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
        if (ExportImage(image, screenshot)) {
            printf("tinyengine: saved frame %ld to %s\n", frame, screenshot);
        } else {
            fprintf(stderr, "tinyengine: could not write %s\n", screenshot);
            status = 1;
        }
    }

    if (max_frames > 0) {
        const e_stats *st = e_get_stats(engine);
        printf("tinyengine: %ld frames, last frame %u us (raster %u us, present %u us)\n",
               frame, (unsigned)st->frame_us, (unsigned)st->stage_us[E_STAGE_RASTER],
               (unsigned)st->stage_us[E_STAGE_PRESENT]);
    }

    UnloadTexture(texture);
    CloseWindow();
    return status;
}
