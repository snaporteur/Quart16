/*
 * plugin.c - QEMU TCG plugin of the NumWorks emulator.
 *
 * It watches the guest run: every block and data access of the device code goes
 * to the time model (timing.c), and every EADK call of guest.c is served here:
 * the clock is the model's, the screen and the keys are the host's (host.c,
 * over two pipes). It also stops the run on what the calculator would not
 * allow: a write to flash, or an access beyond the external-app RAM.
 *
 * Arguments (host.c passes them): in=<fd>, out=<fd>, ram=<bytes>, and any
 * parameter of nw_timing_set(), e.g. cpu_mhz=550.
 */
#include <qemu-plugin.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "nwemu.h"
#include "timing.h"

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

#define SCREEN_W 320u
#define SCREEN_H 240u
/* The first complete frame ends at the third keyboard scan: the app scans once
 * before its loop, then once at the start of each iteration. */
#define FIRST_SCAN 2u

static int fd_in = -1, fd_out = -1;
static uint32_t ram_length;
static uint32_t stack_low = NW_STACK_TOP;
static uint32_t random_state = 0x2545F491u;
static double host_start;

static double host_s(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void finish(int code)
{
    double host = host_s() - host_start;

    nw_timing_report(stderr);
    if (host > 0.0) {
        fprintf(stderr, "nwemu: app stack %u bytes; emulation speed %.0f %% of real time\n",
                (unsigned)(NW_STACK_TOP - stack_low),
                100.0 * (double)nw_timing_ns() / 1e9 / host);
    }
    fflush(stderr);
    _exit(code);
}

static void fail(const char *what, uint64_t value)
{
    fprintf(stderr, "nwemu: %s (0x%llx)\n", what, (unsigned long long)value);
    finish(70);
}

static void write_all(const void *p, size_t n)
{
    const char *c = p;

    while (n > 0) {
        ssize_t w = write(fd_out, c, n);
        if (w <= 0) {
            finish(1);          /* the host is gone */
        }
        c += w;
        n -= (size_t)w;
    }
}

static void read_all(void *p, size_t n)
{
    char *c = p;

    while (n > 0) {
        ssize_t r = read(fd_in, c, n);
        if (r <= 0) {
            finish(1);
        }
        c += r;
        n -= (size_t)r;
    }
}

static void send(const nw_mailbox *m, const void *payload, size_t len)
{
    nw_msg msg;

    memset(&msg, 0, sizeof msg);
    msg.op = m->op;
    msg.len = (uint32_t)len;
    memcpy(msg.arg, m->arg, sizeof msg.arg);
    msg.time_ns = nw_timing_ns();
    write_all(&msg, sizeof msg);
    if (len > 0) {
        write_all(payload, len);
    }
}

static void guest_read(uint32_t addr, GByteArray *buf, size_t len)
{
    if (!qemu_plugin_read_memory_vaddr(addr, buf, len)) {
        fail("an EADK call got a bad pointer", addr);
    }
}

static void guest_write(uint32_t addr, const void *p, size_t len)
{
    GByteArray *buf = g_byte_array_new();

    g_byte_array_append(buf, p, (guint)len);
    if (!qemu_plugin_write_memory_vaddr(addr, buf)) {
        fail("an EADK call got a bad pointer", addr);
    }
    g_byte_array_free(buf, TRUE);
}

static void result(uint64_t v)
{
    uint32_t ret[2];

    ret[0] = (uint32_t)v;
    ret[1] = (uint32_t)(v >> 32);
    guest_write(NW_MAILBOX + offsetof(nw_mailbox, ret), ret, sizeof ret);
}

/* Pixels of a {x|y<<16, w|h<<16} rectangle, checked against the screen. */
static uint32_t rect_pixels(const nw_mailbox *m)
{
    uint32_t x = m->arg[0] & 0xFFFFu, y = m->arg[0] >> 16;
    uint32_t w = m->arg[1] & 0xFFFFu, h = m->arg[1] >> 16;

    if (x + w > SCREEN_W || y + h > SCREEN_H) {
        fail("rectangle off screen", ((uint64_t)m->arg[0] << 32) | m->arg[1]);
    }
    return w * h;
}

static void eadk_call(void)
{
    static GByteArray *buf;
    GByteArray *box = g_byte_array_new();
    nw_mailbox m;

    if (buf == NULL) {
        buf = g_byte_array_new();
    }
    guest_read(NW_MAILBOX, box, sizeof m);
    memcpy(&m, box->data, sizeof m);
    g_byte_array_free(box, TRUE);

    switch (m.op) {
    case NW_OP_PUSH_RECT: {
        uint32_t px = rect_pixels(&m);
        nw_timing_os_call(px);
        if (px > 0) {
            guest_read(m.arg[2], buf, px * 2u);
        }
        send(&m, buf->data, px * 2u);
        break;
    }
    case NW_OP_PUSH_UNIFORM:
        nw_timing_os_call(rect_pixels(&m));
        send(&m, NULL, 0);
        break;
    case NW_OP_PULL_RECT: {
        uint32_t px = rect_pixels(&m);
        nw_timing_os_call(px);
        send(&m, NULL, 0);
        if (px > 0) {
            g_byte_array_set_size(buf, px * 2u);
            read_all(buf->data, px * 2u);
            guest_write(m.arg[2], buf->data, px * 2u);
        }
        break;
    }
    case NW_OP_DRAW_STRING: {
        char text[128];
        size_t n = 0;
        uint32_t cell = m.arg[2] ? 10u * 18u : 7u * 14u;   /* Epsilon's fonts */
        while (n < sizeof text - 1) {
            guest_read(m.arg[0] + (uint32_t)n, buf, 1);
            text[n] = (char)buf->data[0];
            if (text[n] == '\0') break;
            n++;
        }
        text[n] = '\0';
        nw_timing_os_call((uint64_t)n * cell);
        send(&m, text, n + 1);
        break;
    }
    case NW_OP_VBLANK: {
        uint64_t period = 16666667u;                      /* 60 Hz */
        nw_timing_os_call(0);
        nw_timing_sleep_ns(period - nw_timing_ns() % period);
        send(&m, NULL, 0);
        break;
    }
    case NW_OP_KEYS: {
        uint64_t keys;
        nw_timing_os_call(0);
        nw_timing_frame(FIRST_SCAN);
        send(&m, NULL, 0);
        read_all(&keys, sizeof keys);
        result(keys);
        break;
    }
    case NW_OP_MILLIS:
        nw_timing_os_call(0);
        result(nw_timing_ns() / 1000000u);
        break;
    case NW_OP_SLEEP_US:
        nw_timing_os_call(0);
        nw_timing_sleep_ns((uint64_t)m.arg[0] * 1000u);
        send(&m, NULL, 0);
        break;
    case NW_OP_RANDOM:
        nw_timing_os_call(0);
        random_state ^= random_state << 13;
        random_state ^= random_state >> 17;
        random_state ^= random_state << 5;
        result(random_state);
        break;
    case NW_OP_EXIT:
        send(&m, NULL, 0);
        finish((int)(m.arg[0] & 0xFFu));
        break;
    case NW_OP_FAULT:
        fprintf(stderr, "nwemu: CPU fault at pc 0x%08x, CFSR 0x%08x, address 0x%08x\n",
                m.arg[0], m.arg[1], m.arg[2]);
        finish(70);
        break;
    default:
        fail("unknown EADK call", m.op);
    }
}

/* A store of the OS code: the one to mailbox.op is a call. */
static void os_store(unsigned int cpu, qemu_plugin_meminfo_t info, uint64_t addr,
                     void *udata)
{
    (void)cpu;
    (void)info;
    (void)udata;
    if (addr == NW_MAILBOX + offsetof(nw_mailbox, op)) {
        eadk_call();
    }
}

/* A load or store of the device code. */
static void app_access(unsigned int cpu, qemu_plugin_meminfo_t info, uint64_t addr,
                       void *udata)
{
    unsigned size = 1u << qemu_plugin_mem_size_shift(info);
    int store = qemu_plugin_mem_is_store(info);

    (void)cpu;
    if (addr < NW_OS_END) {
        if (store) {
            fprintf(stderr, "nwemu: write to flash by the instruction at 0x%08x\n",
                    (uint32_t)(uintptr_t)udata);
            fail("write to read-only memory", addr);
        }
        nw_timing_data((uint32_t)addr, size, 0, 1);
    } else if (addr >= NW_RAM_BASE && addr < NW_STACK_TOP) {
        if (addr >= NW_STACK_BASE) {
            if (addr < stack_low) stack_low = (uint32_t)addr;
        } else if (addr + size > NW_RAM_BASE + (uint64_t)ram_length) {
            fprintf(stderr, "nwemu: instruction at 0x%08x\n", (uint32_t)(uintptr_t)udata);
            fail("access beyond the app RAM, or stack overflow", addr);
        }
        nw_timing_data((uint32_t)addr, size, store, 0);
    }
}

static void block_exec(unsigned int cpu, void *udata)
{
    (void)cpu;
    nw_timing_exec(udata);
}

static void translate(struct qemu_plugin_tb *tb, void *userdata)
{
    size_t n = qemu_plugin_tb_n_insns(tb);
    uint64_t start = qemu_plugin_tb_vaddr(tb);
    nw_insn *insns;
    size_t i;

    (void)userdata;
    if (start >= NW_OS_BASE && start < NW_OS_END) {
        for (i = 0; i < n; i++) {
            qemu_plugin_register_vcpu_mem_cb(qemu_plugin_tb_get_insn(tb, i), os_store,
                                             QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_W, NULL);
        }
        return;
    }
    insns = g_new0(nw_insn, n);
    for (i = 0; i < n; i++) {
        struct qemu_plugin_insn *in = qemu_plugin_tb_get_insn(tb, i);
        insns[i].addr = (uint32_t)qemu_plugin_insn_vaddr(in);
        insns[i].size = (uint8_t)qemu_plugin_insn_size(in);
        qemu_plugin_insn_data(in, insns[i].bytes, sizeof insns[i].bytes);
        qemu_plugin_register_vcpu_mem_cb(in, app_access, QEMU_PLUGIN_CB_NO_REGS,
                                         QEMU_PLUGIN_MEM_RW,
                                         (void *)(uintptr_t)insns[i].addr);
    }
    qemu_plugin_register_vcpu_tb_exec_cb(tb, block_exec, QEMU_PLUGIN_CB_NO_REGS,
                                         nw_timing_translate(insns, n));
    g_free(insns);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info,
                                           int argc, char **argv)
{
    nw_hw hw;
    int i;

    (void)info;
    nw_timing_defaults(&hw);
    for (i = 0; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (eq == NULL) {
            fprintf(stderr, "nwemu: bad plugin argument '%s'\n", argv[i]);
            return -1;
        }
        *eq = '\0';
        if (strcmp(argv[i], "in") == 0) {
            fd_in = atoi(eq + 1);
        } else if (strcmp(argv[i], "out") == 0) {
            fd_out = atoi(eq + 1);
        } else if (strcmp(argv[i], "ram") == 0) {
            ram_length = (uint32_t)strtoul(eq + 1, NULL, 0);
        } else if (!nw_timing_set(&hw, argv[i], eq + 1)) {
            fprintf(stderr, "nwemu: bad hardware parameter %s=%s\n", argv[i], eq + 1);
            return -1;
        }
    }
    if (fd_in < 0 || fd_out < 0 || ram_length == 0) {
        fprintf(stderr, "nwemu: start the plugin through the nwemu program\n");
        return -1;
    }
    nw_timing_init(&hw);
    host_start = host_s();
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate, NULL);
    return 0;
}
