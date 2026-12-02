/*
 * main.c - desktop front-end (raylib). Development and tests only.
 *
 * Built by the desktop presets or a plain CMake build (see CMakeLists.txt).
 *
 * Rebuilds each frame from the bands that e_render presents, shows it scaled
 * x3, maps the keyboard to E_BTN_*, and feeds the frame time to the engine.
 * Floats are allowed here (and only here among the C files).
 *
 * Usage: tinyengine [--frames N] [--screenshot out.png] [--save PATH]
 *   --frames N         quit after N frames; the time step is then a fixed
 *                      1/60 s instead of the measured one, so the output is
 *                      deterministic
 *   --screenshot PATH  after the last frame (N, or 60 when --frames is not
 *                      given), save the 320x222 engine frame to PATH (the
 *                      extension picks the format, e.g. .png) and quit
 *
 *   --save PATH        where the saved game is kept (default: tinyengine.sav
 *                      next to the executable)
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

/* E_GAME_NAME: the "name" of the game's project file (the window title),
 * defined by the build. */
#ifndef E_GAME_NAME
#  define E_GAME_NAME "tinyengine"
#endif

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

/* The saved game (e_save.h): one file, replaced whole. */
static char save_path[1024] = "tinyengine.sav";

int e_platform_save_write(const void *bytes, uint32_t len)
{
    char tmp[sizeof(save_path) + 4];
    FILE *f;
    int ok;
    snprintf(tmp, sizeof(tmp), "%s.new", save_path);
    f = fopen(tmp, "wb");
    if (f == NULL) return 0;
    ok = fwrite(bytes, 1, len, f) == len;
    ok = (fclose(f) == 0) && ok;
    /* The old file stays until the new one is complete. */
    ok = ok && rename(tmp, save_path) == 0;
    if (!ok) {
        remove(tmp);
        fprintf(stderr, "tinyengine: cannot save to %s\n", save_path);
    }
    return ok;
}

int32_t e_platform_save_read(void *buf, uint32_t max)
{
    FILE *f = fopen(save_path, "rb");
    size_t n;
    if (f == NULL) return -1;
    n = fread(buf, 1, max, f);
    fclose(f);
    return (int32_t)n;
}

/* save_path: the file next to the executable. */
static void default_save_path(const char *argv0)
{
    const char *slash = strrchr(argv0, '/');
    size_t dir = slash != NULL ? (size_t)(slash - argv0) + 1 : 0;
    if (dir + sizeof("tinyengine.sav") > sizeof(save_path)) return;
    memcpy(save_path, argv0, dir);
    memcpy(save_path + dir, "tinyengine.sav", sizeof("tinyengine.sav"));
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

/* frame_rgba as a raylib image; it does not own the pixels. */
static Image frame_image(void)
{
    Image image;

    image.data = frame_rgba;
    image.width = E_SCREEN_W;
    image.height = E_SCREEN_H;
    image.mipmaps = 1;
    image.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    return image;
}

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s [--frames N] [--screenshot out.png] [--save PATH]\n", argv0);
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

    default_save_path(argv[0]);
    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--save") == 0 && i + 1 < argc) {
            const char *path = argv[++i];
            if (strlen(path) >= sizeof(save_path)) {
                usage(argv[0]);
                return 2;
            }
            memcpy(save_path, path, strlen(path) + 1);
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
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
    InitWindow(E_SCREEN_W * WINDOW_SCALE, E_SCREEN_H * WINDOW_SCALE, E_GAME_NAME);
    SetExitKey(KEY_ESCAPE);
    SetTargetFPS(60);

    texture = LoadTextureFromImage(frame_image());
    SetTextureFilter(texture, TEXTURE_FILTER_POINT);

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
        if (ExportImage(frame_image(), screenshot)) {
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
