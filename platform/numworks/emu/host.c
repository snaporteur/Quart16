/*
 * host.c - the Mac side of the NumWorks emulator.
 *
 *   nwemu <plugin> <elf> <app ram bytes>
 *
 * Starts qemu-system-arm with the plugin, then plays the calculator's screen and
 * keyboard through the EADK implementation of sim/eadk_sim.c: the same window,
 * keys and EADK_SIM_* variables (frames, scripted input, screenshots). The clock
 * of the app is the plugin's; EADK_SIM_DT_MS has no effect here.
 *
 * In a window, the frames are held back to the calculator's speed: the app is
 * never shown faster than the device. When the Mac cannot keep up, the game runs
 * in slow motion and the title says so; the fps the app displays stay those of
 * the calculator.
 *
 * Hardware parameters (defaults in timing.c) can be changed with environment
 * variables: NW_CPU_MHZ, NW_FLASH_MBPS, NW_FLASH_LATENCY_NS,
 * NW_RAM_LATENCY_NS, NW_LCD_PIXEL_NS, NW_OS_CALL_NS, NW_CPU_FACTOR (the
 * calibration). QEMU=<path> picks another qemu-system-arm.
 */
#include <eadk.h>

#include <raylib.h>

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "nwemu.h"

#define MAX_PAYLOAD (EADK_SCREEN_WIDTH * EADK_SCREEN_HEIGHT * 2)
#define MAX_LAG_S   0.1     /* beyond it, forget the delay instead of racing */
/* Scripted runs: this many sleeps without a keyboard scan mean the app is stuck
 * on an error screen (main_numworks.c sleeps there for ever). */
#define MAX_IDLE_SLEEPS 100

static int fd_from = -1, fd_to = -1;
static pid_t qemu_pid;

static double now_s(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static int read_all(void *p, size_t n)
{
    char *c = p;

    while (n > 0) {
        ssize_t r = read(fd_from, c, n);
        if (r <= 0) {
            return 0;
        }
        c += r;
        n -= (size_t)r;
    }
    return 1;
}

static void write_all(const void *p, size_t n)
{
    const char *c = p;

    while (n > 0) {
        ssize_t w = write(fd_to, c, n);
        if (w <= 0) {
            return;     /* QEMU is gone: the read loop reports it */
        }
        c += w;
        n -= (size_t)w;
    }
}

static void kill_qemu(void)
{
    if (qemu_pid > 0) {
        kill(qemu_pid, SIGKILL);
    }
}

static void start_qemu(const char *plugin, const char *elf, const char *ram)
{
    static const struct { const char *env, *name; } params[] = {
        { "NW_CPU_MHZ", "cpu_mhz" }, { "NW_FLASH_MBPS", "flash_mbps" },
        { "NW_FLASH_LATENCY_NS", "flash_latency_ns" },
        { "NW_RAM_LATENCY_NS", "ram_latency_ns" },
        { "NW_LCD_PIXEL_NS", "lcd_pixel_ns" }, { "NW_OS_CALL_NS", "os_call_ns" },
        { "NW_CPU_FACTOR", "cpu_factor" },
    };
    static char arg[2048];
    const char *qemu = getenv("QEMU");
    int up[2], down[2];     /* plugin -> host, host -> plugin */
    size_t i;
    int n;

    if (qemu == NULL) {
        qemu = "qemu-system-arm";
    }
    if (pipe(up) != 0 || pipe(down) != 0) {
        perror("nwemu: pipe");
        exit(1);
    }
    n = snprintf(arg, sizeof arg, "file=%s,in=%d,out=%d,ram=%s", plugin, down[0], up[1], ram);
    for (i = 0; i < sizeof(params) / sizeof(params[0]); i++) {
        const char *v = getenv(params[i].env);
        if (v != NULL && n > 0 && (size_t)n < sizeof arg) {
            n += snprintf(arg + n, sizeof arg - (size_t)n, ",%s=%s", params[i].name, v);
        }
    }
    if (n < 0 || (size_t)n >= sizeof arg) {
        fprintf(stderr, "nwemu: arguments too long\n");
        exit(1);
    }
    qemu_pid = fork();
    if (qemu_pid < 0) {
        perror("nwemu: fork");
        exit(1);
    }
    if (qemu_pid == 0) {
        close(up[0]);
        close(down[1]);
        execlp(qemu, qemu, "-M", "mps2-an500", "-display", "none", "-monitor", "none",
               "-serial", "none", "-accel", "tcg,thread=single", "-kernel", elf,
               "-plugin", arg, (char *)NULL);
        perror("nwemu: cannot run qemu-system-arm (brew install qemu)");
        _exit(127);
    }
    close(up[1]);
    close(down[0]);
    fd_from = up[0];
    fd_to = down[1];
    atexit(kill_qemu);
}

static eadk_rect_t rect_of(const nw_msg *m)
{
    eadk_rect_t r;

    r.x = (uint16_t)(m->arg[0] & 0xFFFFu);
    r.y = (uint16_t)(m->arg[0] >> 16);
    r.width = (uint16_t)(m->arg[1] & 0xFFFFu);
    r.height = (uint16_t)(m->arg[1] >> 16);
    return r;
}

static eadk_point_t point_of(uint32_t packed)
{
    eadk_point_t p;

    p.x = (uint16_t)(packed & 0xFFFFu);
    p.y = (uint16_t)(packed >> 16);
    return p;
}

/* Holds the frame back until the calculator would have finished it, and shows
 * the speed of the emulation in the title. */
static void pace(uint64_t time_ns)
{
    static double start = -1.0, title_at, title_device;
    static unsigned title_frames;
    double device = (double)time_ns / 1e9;
    double t = now_s();

    if (start < 0.0) {
        start = t - device;
        title_at = t;
        title_device = device;
    }
    if (start + device > t) {
        double wait = start + device - t;
        struct timespec ts;
        ts.tv_sec = (time_t)wait;
        ts.tv_nsec = (long)((wait - (double)ts.tv_sec) * 1e9);
        nanosleep(&ts, NULL);
        t = now_s();
    } else if (t - (start + device) > MAX_LAG_S) {
        start = t - device;
    }
    title_frames++;
    if (t - title_at >= 1.0 && device > title_device && IsWindowReady()) {
        char title[128];
        snprintf(title, sizeof title, "NumWorks N0120: %.1f fps - emulation at %.0f %% speed",
                 (double)title_frames / (device - title_device),
                 100.0 * (device - title_device) / (t - title_at));
        SetWindowTitle(title);
        title_at = t;
        title_device = device;
        title_frames = 0;
    }
}

int main(int argc, char **argv)
{
    static union {
        uint8_t bytes[MAX_PAYLOAD];
        eadk_color_t pixels[MAX_PAYLOAD / 2];
    } payload;
    int interactive = getenv("EADK_SIM_FRAMES") == NULL;
    int exited = 0, status = 0, idle_sleeps = 0;
    nw_msg m;

    if (argc != 4) {
        fprintf(stderr, "usage: %s <plugin> <elf> <app ram bytes>\n", argv[0]);
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    start_qemu(argv[1], argv[2], argv[3]);

    while (!exited && read_all(&m, sizeof m)) {
        if (m.len > MAX_PAYLOAD || (m.len > 0 && !read_all(payload.bytes, m.len))) {
            fprintf(stderr, "nwemu: broken message from the plugin\n");
            return 1;
        }
        switch (m.op) {
        case NW_OP_PUSH_RECT:
            eadk_display_push_rect(rect_of(&m), payload.pixels);
            break;
        case NW_OP_PUSH_UNIFORM:
            eadk_display_push_rect_uniform(rect_of(&m), (eadk_color_t)m.arg[2]);
            break;
        case NW_OP_PULL_RECT: {
            eadk_rect_t r = rect_of(&m);
            eadk_display_pull_rect(r, payload.pixels);
            write_all(payload.bytes, (size_t)r.width * r.height * 2u);
            break;
        }
        case NW_OP_DRAW_STRING:
            payload.bytes[m.len > 0 ? m.len - 1 : 0] = '\0';
            eadk_display_draw_string((const char *)payload.bytes, point_of(m.arg[1]),
                                     m.arg[2] != 0, (eadk_color_t)m.arg[3],
                                     (eadk_color_t)m.arg[4]);
            break;
        case NW_OP_VBLANK:
            eadk_display_wait_for_vblank();
            break;
        case NW_OP_KEYS: {
            uint64_t keys;
            idle_sleeps = 0;
            if (interactive) {
                pace(m.time_ns);
            }
            keys = eadk_keyboard_scan();
            write_all(&keys, sizeof keys);
            break;
        }
        case NW_OP_SLEEP_US:
            /* The app waits, e.g. on an error screen: keep the window alive. */
            if (interactive) {
                eadk_timing_msleep(m.arg[0] / 1000u);
                if (IsWindowReady() && WindowShouldClose()) {
                    return 0;
                }
            } else if (++idle_sleeps >= MAX_IDLE_SLEEPS) {
                fprintf(stderr, "nwemu: the app stopped on an error screen\n");
                return 1;
            }
            break;
        case NW_OP_EXIT:
            exited = 1;
            break;
        default:
            fprintf(stderr, "nwemu: unknown message %u\n", m.op);
            return 1;
        }
    }
    if (waitpid(qemu_pid, &status, 0) == qemu_pid) {
        qemu_pid = 0;
    }
    if (!WIFEXITED(status) || (!exited && WEXITSTATUS(status) == 0)) {
        fprintf(stderr, "nwemu: QEMU stopped unexpectedly\n");
        return 1;
    }
    return WEXITSTATUS(status);
}
