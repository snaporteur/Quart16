/*
 * eadk_sim.c - EADK emulator on raylib, to run main_numworks.c on the Mac.
 *
 * Used twice: by the host build (targets numworks_host_run and _shots: this
 * Mac's CPU, with UBSan) and as the screen and keyboard of the N0120 emulator
 * (platform/numworks/emu/host.c, which sets the clock and the timings itself:
 * EADK_SIM_DT_MS and the report below do not apply there).
 * Host-only code (it uses floats, libc and raylib; it is never built for the
 * calculator). It keeps a 320x240 RGB565 screen like the NumWorks one and
 * checks every rectangle against it like the OS would. One call to
 * eadk_keyboard_scan() is one frame: main_numworks.c scans the keys once per
 * loop, so the screen is shown (and saved) there.
 *
 * Interactive (a 2x window):
 *   arrows = arrows      Enter = OK        Backspace = Back    Esc / H = Home
 *   Left Shift = Shift   Left Ctrl = Alpha X = x,n,t           V = var
 *   E = EXE              T = Toolbox       closing the window = Home
 *
 * Scripted runs, set by environment variables:
 *   EADK_SIM_FRAMES=N     hold Home after N frames, so the app quits on its own
 *                         (forced exit 10 frames later); prints the timings.
 *   EADK_SIM_DT_MS=K      virtual clock: eadk_timing_millis() advances K ms per
 *                         frame (and by the msleep/usleep time), so runs are
 *                         deterministic. Without it the clock is the host's.
 *   EADK_SIM_INPUT=SCRIPT keys to hold, as "count:keys;count:keys;...": hold
 *                         `keys` (names joined by '+', or "none") for `count`
 *                         frames, e.g. "30:none;60:up;20:up+left;40:up".
 *                         Names: left up down right ok back home shift alpha
 *                         xnt var toolbox exe.
 *   EADK_SIM_SHOT=PREFIX  save the screen as PREFIX_<frame>.png ...
 *   EADK_SIM_SHOT_AT=a,b  ... at frames a, b, ... (default: the last one).
 *                         A frame number counts the scans before this one:
 *                         main_numworks.c scans once before its loop, so
 *                         frame N shows N - 1 rendered frames (frame 1 is the
 *                         screen right after e_init).
 *   EADK_SIM_HEADLESS=1   no window at all (no OpenGL): text is drawn as plain
 *                         boxes. Otherwise a scripted run (EADK_SIM_FRAMES set)
 *                         uses a hidden window, so text renders as on screen.
 *
 * Timing printed at exit: host wall time per frame, measured around the whole
 * loop iteration (engine + emulated display). It is the speed of this Mac, not
 * of the calculator.
 */
#include "eadk.h"

#include <raylib.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SIM_ZOOM     2
#define SIM_W        EADK_SCREEN_WIDTH
#define SIM_H        EADK_SCREEN_HEIGHT
#define MAX_STEPS    64
#define MAX_SHOTS    32
#define GLYPH_FIRST  32
#define GLYPH_COUNT  95

/* Device font cells: small 7x14, large 10x18 (Epsilon's fonts). */
typedef struct {
    int w, h, size;
    uint8_t alpha[GLYPH_COUNT][18][10];
} glyphs;

typedef struct {
    int frames;
    eadk_keyboard_state_t keys;
} step;

static uint16_t fb[SIM_W * SIM_H];
static Color rgba[SIM_W * SIM_H];
static Texture2D tex;
static int ready;
static int has_window;      /* an OpenGL context exists (visible or hidden) */
static int visible;         /* interactive window */

static glyphs font_small = { 7, 14, 10, { { { 0 } } } };
static glyphs font_large = { 10, 18, 20, { { { 0 } } } };
static int have_glyphs;

static long max_frames = -1;      /* EADK_SIM_FRAMES, -1 = none */
static long dt_ms = -1;           /* EADK_SIM_DT_MS, -1 = host clock */
static uint64_t virtual_ms;
static step steps[MAX_STEPS];
static int nsteps;
static const char *shot_prefix;
static long shot_at[MAX_SHOTS];
static int nshots;

static long frame;                /* completed frames = scans - 1 */
static long scans;
static double start_s, last_s;
static double sum_s, min_s = 1e9, max_s;
static long timed;

/* ------------------------------------------------------------------------- */

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static Color from565(eadk_color_t c)
{
    Color o;
    o.r = (unsigned char)(((c >> 11) & 0x1F) * 255 / 31);
    o.g = (unsigned char)(((c >> 5) & 0x3F) * 255 / 63);
    o.b = (unsigned char)((c & 0x1F) * 255 / 31);
    o.a = 255;
    return o;
}

static void to_rgba(void)
{
    int i;
    for (i = 0; i < SIM_W * SIM_H; i++) {
        rgba[i] = from565(fb[i]);
    }
}

static eadk_keyboard_state_t parse_keys(const char *s, const char *end)
{
    static const struct { const char *name; eadk_key_t key; } names[] = {
        { "left", eadk_key_left }, { "up", eadk_key_up }, { "down", eadk_key_down },
        { "right", eadk_key_right }, { "ok", eadk_key_ok }, { "back", eadk_key_back },
        { "home", eadk_key_home }, { "shift", eadk_key_shift }, { "alpha", eadk_key_alpha },
        { "xnt", eadk_key_xnt }, { "var", eadk_key_var }, { "toolbox", eadk_key_toolbox },
        { "exe", eadk_key_exe },
    };
    eadk_keyboard_state_t keys = 0;

    while (s < end) {
        const char *plus = memchr(s, '+', (size_t)(end - s));
        size_t n = (size_t)((plus ? plus : end) - s);
        size_t i;
        int found = (n == 4 && strncmp(s, "none", 4) == 0);

        for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
            if (strlen(names[i].name) == n && strncmp(s, names[i].name, n) == 0) {
                keys |= 1ull << names[i].key;
                found = 1;
            }
        }
        if (!found) {
            fprintf(stderr, "eadk_sim: unknown key '%.*s' in EADK_SIM_INPUT\n", (int)n, s);
            exit(2);
        }
        s += n + (plus ? 1 : 0);
    }
    return keys;
}

static void parse_env(void)
{
    const char *v;

    if ((v = getenv("EADK_SIM_FRAMES")) != NULL) max_frames = atol(v);
    if ((v = getenv("EADK_SIM_DT_MS")) != NULL) dt_ms = atol(v);
    shot_prefix = getenv("EADK_SIM_SHOT");
    if ((v = getenv("EADK_SIM_SHOT_AT")) != NULL) {
        while (*v != '\0' && nshots < MAX_SHOTS) {
            shot_at[nshots++] = strtol(v, (char **)&v, 10);
            if (*v == ',') v++;
        }
    }
    if ((v = getenv("EADK_SIM_INPUT")) != NULL) {
        while (*v != '\0' && nsteps < MAX_STEPS) {
            const char *colon = strchr(v, ':');
            const char *semi = strchr(v, ';');
            const char *end = semi ? semi : v + strlen(v);
            if (colon == NULL || colon > end) {
                fprintf(stderr, "eadk_sim: bad EADK_SIM_INPUT near '%s'\n", v);
                exit(2);
            }
            steps[nsteps].frames = atoi(v);
            steps[nsteps].keys = parse_keys(colon + 1, end);
            nsteps++;
            v = semi ? semi + 1 : end;
        }
    }
}

/* Renders the ASCII glyphs of one size into alpha masks (needs OpenGL). */
static void build_glyphs(glyphs *g)
{
    int c, x, y;
    Font font = GetFontDefault();

    for (c = 0; c < GLYPH_COUNT; c++) {
        char s[2] = { (char)(GLYPH_FIRST + c), '\0' };
        Image img = ImageTextEx(font, s, (float)g->size, 1.0f, WHITE);
        Color *px = LoadImageColors(img);
        int ox = (g->w - img.width) / 2;
        int oy = (g->h - img.height) / 2;
        for (y = 0; y < img.height; y++) {
            for (x = 0; x < img.width; x++) {
                int dx = x + ox, dy = y + oy;
                if (dx >= 0 && dx < g->w && dy >= 0 && dy < g->h) {
                    g->alpha[c][dy][dx] = px[y * img.width + x].a;
                }
            }
        }
        UnloadImageColors(px);
        UnloadImage(img);
    }
}

/* The N0120 emulator (platform/numworks/emu) builds this file as its screen and
 * keyboard, with EADK_SIM_NO_REPORT: it reports the calculator's timings. */
#ifndef EADK_SIM_NO_REPORT
static void print_report(void)
{
    if (timed > 0) {
        fprintf(stderr,
                "eadk_sim: %ld frames; host wall time per frame avg %.3f ms, "
                "min %.3f, max %.3f (%.1f fps on this host)\n",
                timed, 1000.0 * sum_s / (double)timed, 1000.0 * min_s, 1000.0 * max_s,
                (double)timed / sum_s);
    }
}
#endif

static void ensure(void)
{
    const char *headless;

    if (ready) {
        return;
    }
    ready = 1;
    parse_env();
    start_s = now_s();
#ifndef EADK_SIM_NO_REPORT
    atexit(print_report);
#endif

    headless = getenv("EADK_SIM_HEADLESS");
    if (headless != NULL && headless[0] == '1') {
        return;
    }
    SetTraceLogLevel(LOG_WARNING);
    if (max_frames >= 0) {
        SetConfigFlags(FLAG_WINDOW_HIDDEN);
    } else {
        visible = 1;
    }
    InitWindow(SIM_W * SIM_ZOOM, SIM_H * SIM_ZOOM, "NumWorks EADK emulator");
    if (!IsWindowReady()) {
        fprintf(stderr, "eadk_sim: no window, falling back to headless\n");
        visible = 0;
        return;
    }
    has_window = 1;
    {
        Image img;
        img.data = rgba;
        img.width = SIM_W;
        img.height = SIM_H;
        img.mipmaps = 1;
        img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
        tex = LoadTextureFromImage(img);
    }
    build_glyphs(&font_small);
    build_glyphs(&font_large);
    have_glyphs = 1;
}

/* The OS rejects a rectangle outside the screen: stop loudly instead. */
static void check_rect(eadk_rect_t r, const char *who)
{
    if ((uint32_t)r.x + r.width > SIM_W || (uint32_t)r.y + r.height > SIM_H) {
        fprintf(stderr, "eadk_sim: %s: rectangle off screen {%u, %u, %u, %u}\n", who,
                r.x, r.y, r.width, r.height);
        abort();
    }
}

static void save_png(const char *path)
{
    Image img;
    to_rgba();
    img.data = rgba;
    img.width = SIM_W;
    img.height = SIM_H;
    img.mipmaps = 1;
    img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    if (!ExportImage(img, path)) {
        fprintf(stderr, "eadk_sim: could not write %s\n", path);
        exit(3);
    }
    fprintf(stderr, "eadk_sim: frame %ld -> %s\n", frame, path);
}

static void show(void)
{
    if (!visible) {
        return;
    }
    to_rgba();
    UpdateTexture(tex, rgba);
    BeginDrawing();
    ClearBackground(BLACK);
    DrawTextureEx(tex, (Vector2){ 0.0f, 0.0f }, 0.0f, (float)SIM_ZOOM, WHITE);
    EndDrawing();   /* also polls the input events */
}

/* ------------------------------------------------------------------------- */
/* Display                                                                   */
/* ------------------------------------------------------------------------- */

void eadk_display_push_rect(eadk_rect_t r, const eadk_color_t *pixels)
{
    int y;
    ensure();
    check_rect(r, "push_rect");
    for (y = 0; y < r.height; y++) {
        memcpy(&fb[(r.y + y) * SIM_W + r.x], &pixels[y * r.width],
               r.width * sizeof(eadk_color_t));
    }
}

void eadk_display_push_rect_uniform(eadk_rect_t r, eadk_color_t color)
{
    int x, y;
    ensure();
    check_rect(r, "push_rect_uniform");
    for (y = 0; y < r.height; y++) {
        for (x = 0; x < r.width; x++) {
            fb[(r.y + y) * SIM_W + r.x + x] = color;
        }
    }
}

void eadk_display_pull_rect(eadk_rect_t r, eadk_color_t *pixels)
{
    int y;
    ensure();
    check_rect(r, "pull_rect");
    for (y = 0; y < r.height; y++) {
        memcpy(&pixels[y * r.width], &fb[(r.y + y) * SIM_W + r.x],
               r.width * sizeof(eadk_color_t));
    }
}

static eadk_color_t blend565(eadk_color_t bg, eadk_color_t fg, int a)
{
    int r = (((bg >> 11) & 31) * (255 - a) + ((fg >> 11) & 31) * a) / 255;
    int g = (((bg >> 5) & 63) * (255 - a) + ((fg >> 5) & 63) * a) / 255;
    int b = ((bg & 31) * (255 - a) + (fg & 31) * a) / 255;
    return (eadk_color_t)((r << 11) | (g << 5) | b);
}

/* Fixed-width text like Epsilon's fonts; clipped at the screen edges. */
void eadk_display_draw_string(const char *text, eadk_point_t p, bool large,
                              eadk_color_t fg, eadk_color_t bg)
{
    const glyphs *g = large ? &font_large : &font_small;
    int cx = p.x;

    ensure();
    for (; *text != '\0' && cx < SIM_W; text++, cx += g->w) {
        int c = (unsigned char)*text - GLYPH_FIRST;
        int x, y;
        if (c < 0 || c >= GLYPH_COUNT) c = '?' - GLYPH_FIRST;
        for (y = 0; y < g->h && p.y + y < SIM_H; y++) {
            for (x = 0; x < g->w && cx + x < SIM_W; x++) {
                int a;
                if (have_glyphs) {
                    a = g->alpha[c][y][x];
                } else {   /* headless: a box per visible character */
                    a = (c != 0 && x > 0 && x < g->w - 1 && y > 2 && y < g->h - 3) ? 160 : 0;
                }
                fb[(p.y + y) * SIM_W + cx + x] = blend565(bg, fg, a);
            }
        }
    }
}

bool eadk_display_wait_for_vblank(void)
{
    ensure();
    show();
    return true;
}

/* ------------------------------------------------------------------------- */
/* Keyboard: one scan = one frame                                            */
/* ------------------------------------------------------------------------- */

static eadk_keyboard_state_t script_keys(long f)
{
    int i;
    long at = 0;
    for (i = 0; i < nsteps; i++) {
        at += steps[i].frames;
        if (f < at) {
            return steps[i].keys;
        }
    }
    return 0;
}

static eadk_keyboard_state_t window_keys(void)
{
    static const struct { int ray; eadk_key_t key; } map[] = {
        { KEY_LEFT, eadk_key_left }, { KEY_UP, eadk_key_up }, { KEY_DOWN, eadk_key_down },
        { KEY_RIGHT, eadk_key_right }, { KEY_ENTER, eadk_key_ok },
        { KEY_BACKSPACE, eadk_key_back }, { KEY_ESCAPE, eadk_key_home },
        { KEY_H, eadk_key_home }, { KEY_LEFT_SHIFT, eadk_key_shift },
        { KEY_LEFT_CONTROL, eadk_key_alpha }, { KEY_X, eadk_key_xnt },
        { KEY_V, eadk_key_var }, { KEY_E, eadk_key_exe }, { KEY_T, eadk_key_toolbox },
    };
    eadk_keyboard_state_t s = 0;
    size_t i;

    if (WindowShouldClose()) {
        s |= 1ull << eadk_key_home;
    }
    for (i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (IsKeyDown(map[i].ray)) {
            s |= 1ull << map[i].key;
        }
    }
    return s;
}

eadk_keyboard_state_t eadk_keyboard_scan(void)
{
    double t;
    int i;

    ensure();
    t = now_s();
    if (scans > 1) {   /* skip the first frame (e_init, warm-up) */
        double d = t - last_s;
        sum_s += d;
        if (d < min_s) min_s = d;
        if (d > max_s) max_s = d;
        timed++;
    }
    last_s = t;
    frame = scans;   /* loop iterations completed before this scan */
    scans++;
    if (dt_ms >= 0 && frame > 0) {
        virtual_ms += (uint64_t)dt_ms;
    }

    show();
    if (shot_prefix != NULL) {
        int want = (nshots == 0) ? (frame == max_frames) : 0;
        for (i = 0; i < nshots; i++) {
            if (shot_at[i] == frame) want = 1;
        }
        if (want) {
            char path[1024];
            snprintf(path, sizeof path, "%s_%04ld.png", shot_prefix, frame);
            save_png(path);
        }
    }

    if (max_frames >= 0) {
        if (frame >= max_frames + 10) {
            fprintf(stderr, "eadk_sim: the app did not quit on Home, exiting\n");
            exit(0);
        }
        if (frame >= max_frames) {
            return 1ull << eadk_key_home;
        }
    }
    if (visible) {
        return window_keys() | script_keys(frame);
    }
    return script_keys(frame);
}

/* ------------------------------------------------------------------------- */
/* Timing and misc                                                           */
/* ------------------------------------------------------------------------- */

void eadk_timing_usleep(uint32_t us)
{
    ensure();
    if (dt_ms >= 0) {
        virtual_ms += us / 1000u;
        return;
    }
    {
        struct timespec ts;
        ts.tv_sec = us / 1000000u;
        ts.tv_nsec = (long)(us % 1000000u) * 1000L;
        nanosleep(&ts, NULL);
    }
}

void eadk_timing_msleep(uint32_t ms)
{
    eadk_timing_usleep(ms * 1000u);
    if (visible) {
        show();   /* keep the window alive while the app waits (error screens) */
    }
}

uint64_t eadk_timing_millis(void)
{
    ensure();
    if (dt_ms >= 0) {
        return virtual_ms;
    }
    return (uint64_t)((now_s() - start_s) * 1000.0);
}

bool eadk_usb_is_plugged(void)
{
    return false;
}

uint32_t eadk_random(void)
{
    return (uint32_t)rand();
}
