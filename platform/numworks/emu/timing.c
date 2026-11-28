/*
 * timing.c - N0120 time model (see timing.h).
 */
#include "timing.h"

#include <capstone/capstone.h>

#include <stdlib.h>
#include <string.h>

#define LINE_SHIFT      5u              /* 32-byte cache lines */
#define LINE_BYTES      (1u << LINE_SHIFT)
#define ICACHE_WAYS     2u
#define ICACHE_SETS     (32u * 1024u / LINE_BYTES / ICACHE_WAYS)
#define DCACHE_WAYS     4u
#define DCACHE_SETS     (32u * 1024u / LINE_BYTES / DCACHE_WAYS)

#define LOAD_LATENCY    2u              /* cycles until a loaded register is usable */
#define MUL_LATENCY     2u
#define DIV_CYCLES      7u              /* sdiv/udiv: 2 to 12 on the M7 */
#define WRITEBACK_CYCLES 4u             /* dirty line eviction, mostly buffered */
#define BRANCH_TAKEN    1u              /* predicted taken branch */
#define BRANCH_NEW      3u              /* direct branch seen for the first time */
#define BRANCH_MISS     7u              /* mispredicted */
#define BTAC_SIZE       512u
#define RAS_SIZE        8u

/* How a block ends. */
enum { END_FALL, END_COND, END_JUMP, END_CALL, END_RETURN, END_INDIRECT, END_ICALL };

struct nw_block {
    uint32_t addr, end;         /* [addr, end) */
    uint32_t branch;            /* address of the last instruction */
    uint32_t cycles;            /* core cycles, caches hit */
    uint32_t insns;
    uint8_t kind;               /* END_* */
};

typedef struct {
    uint32_t tag[4];            /* line address + 1, 0 = empty; most recent first */
    uint8_t dirty[4];
} cache_set;

/* Time spent, in cycles. */
enum { T_CORE, T_BRANCH, T_CODE, T_DATA_FLASH, T_DATA_RAM, T_LCD, T_OS, T_SLEEP, T_COUNT };

static const char *const t_names[T_COUNT] = {
    "core (instructions)", "taken and missed branches", "code fetch from flash",
    "data from flash", "data from/to RAM", "screen writes", "OS calls", "sleep"
};

typedef struct {
    uint64_t t[T_COUNT];
    uint64_t insns, i_refs, i_miss, d_refs, d_miss;
} counters;

static nw_hw hw;
static csh cs;
static cache_set icache[ICACHE_SETS];
static cache_set dcache[DCACHE_SETS];
static struct { uint32_t addr, target; uint8_t count; } btac[BTAC_SIZE];
static uint32_t ras[RAS_SIZE];
static unsigned ras_top;
static const nw_block *prev;
static uint32_t flash_next_line = ~0u;

static uint64_t fill_flash, fill_flash_seq, fill_ram, lcd_cycles_x256, os_cycles;

static counters now, frame_start, first_frame;
static uint64_t frames, scans, counted_scan0;
static double min_ms = 1e12, max_ms;

/* ------------------------------------------------------------------------- */
/* Parameters                                                                */
/* ------------------------------------------------------------------------- */

void nw_timing_defaults(nw_hw *p)
{
    /* STM32H725 maximum clock, the N0120's CPU (ST datasheet). What Epsilon
     * really sets while an app runs is not published. */
    p->cpu_mhz = 550.0;
    /* ASSUMPTION: quad SPI at 100 MHz, single data rate = 50 MB/s. */
    p->flash_mbps = 50.0;
    /* ASSUMPTION: command, address and dummy clocks at that rate. */
    p->flash_latency_ns = 200.0;
    /* ASSUMPTION: about 20 CPU cycles for a line from the AXI SRAM. */
    p->ram_latency_ns = 36.0;
    /* ASSUMPTION: 66 ns, the minimum parallel write cycle of an ST7789 panel
     * controller. A full 320x222 frame then takes 4.7 ms. */
    p->lcd_pixel_ns = 66.0;
    /* ASSUMPTION: entering and leaving a system call. */
    p->os_call_ns = 2000.0;
    /* CALIBRATION: without it the model peaks near 97 fps; the owner remembers
     * about 70 fps at most on an N0120 (30 to 60 otherwise, from memory). It
     * covers what is unknown on the CPU side: the clock Epsilon sets, wait
     * states, the optimism of the core model. */
    p->cpu_factor = 1.8;
}

int nw_timing_set(nw_hw *p, const char *name, const char *value)
{
    static const struct { const char *name; size_t at; } fields[] = {
        { "cpu_mhz", offsetof(nw_hw, cpu_mhz) },
        { "flash_mbps", offsetof(nw_hw, flash_mbps) },
        { "flash_latency_ns", offsetof(nw_hw, flash_latency_ns) },
        { "ram_latency_ns", offsetof(nw_hw, ram_latency_ns) },
        { "lcd_pixel_ns", offsetof(nw_hw, lcd_pixel_ns) },
        { "os_call_ns", offsetof(nw_hw, os_call_ns) },
        { "cpu_factor", offsetof(nw_hw, cpu_factor) },
    };
    size_t i;

    for (i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        if (strcmp(name, fields[i].name) == 0) {
            char *end;
            double v = strtod(value, &end);
            if (end == value || *end != '\0' || !(v > 0.0)) {
                return 0;
            }
            *(double *)((char *)p + fields[i].at) = v;
            return 1;
        }
    }
    return 0;
}

static uint64_t cycles_of(double ns)
{
    return (uint64_t)(ns * hw.cpu_mhz / 1000.0 + 0.5);
}

void nw_timing_init(const nw_hw *p)
{
    double transfer_ns;

    hw = *p;
    transfer_ns = (double)LINE_BYTES * 1000.0 / hw.flash_mbps;
    fill_flash = cycles_of(hw.flash_latency_ns + transfer_ns);
    fill_flash_seq = cycles_of(transfer_ns);
    fill_ram = cycles_of(hw.ram_latency_ns);
    lcd_cycles_x256 = (uint64_t)(hw.lcd_pixel_ns * hw.cpu_mhz / 1000.0 * 256.0 + 0.5);
    os_cycles = cycles_of(hw.os_call_ns);
    if (cs_open(CS_ARCH_ARM, (cs_mode)(CS_MODE_THUMB | CS_MODE_MCLASS), &cs) != CS_ERR_OK) {
        fprintf(stderr, "nwemu: capstone did not open\n");
        exit(70);
    }
    cs_option(cs, CS_OPT_DETAIL, CS_OPT_ON);
}

/* ------------------------------------------------------------------------- */
/* Core: static schedule of one block                                        */
/* ------------------------------------------------------------------------- */

typedef enum { C_ALU, C_LOAD, C_STORE, C_MULTI, C_MUL, C_DIV, C_BRANCH } insn_class;

static int starts(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

static insn_class classify(const cs_insn *in)
{
    const char *m = in->mnemonic;

    switch (in->id) {
    case ARM_INS_B: case ARM_INS_BL: case ARM_INS_BLX: case ARM_INS_BX:
    case ARM_INS_CBZ: case ARM_INS_CBNZ: case ARM_INS_TBB: case ARM_INS_TBH:
        return C_BRANCH;
    default:
        break;
    }
    if (starts(m, "ldm") || starts(m, "stm") || starts(m, "push") || starts(m, "pop") ||
        starts(m, "vldm") || starts(m, "vstm") || starts(m, "vpush") || starts(m, "vpop")) {
        return C_MULTI;
    }
    if (starts(m, "ldr") || starts(m, "vldr")) return C_LOAD;
    if (starts(m, "str") || starts(m, "vstr")) return C_STORE;
    if (starts(m, "sdiv") || starts(m, "udiv")) return C_DIV;
    if (starts(m, "mul") || starts(m, "mla") || starts(m, "mls") || starts(m, "smul") ||
        starts(m, "smla") || starts(m, "smls") || starts(m, "smm") || starts(m, "umul") ||
        starts(m, "umla") || starts(m, "umaal")) {
        return C_MUL;
    }
    return C_ALU;
}

static int writes_pc(const cs_insn *in)
{
    const cs_arm *a = &in->detail->arm;
    int i;

    for (i = 0; i < a->op_count; i++) {
        if (a->operands[i].type == ARM_OP_REG && a->operands[i].reg == ARM_REG_PC &&
            (i == 0 || starts(in->mnemonic, "pop") || starts(in->mnemonic, "ldm"))) {
            return 1;
        }
    }
    return 0;
}

static uint8_t end_kind(const cs_insn *in, insn_class cls)
{
    const cs_arm *a = &in->detail->arm;

    switch (in->id) {
    case ARM_INS_B:
        return (a->cc == ARM_CC_AL || a->cc == ARM_CC_INVALID) ? END_JUMP : END_COND;
    case ARM_INS_CBZ: case ARM_INS_CBNZ:
        return END_COND;
    case ARM_INS_BL:
        return END_CALL;
    case ARM_INS_BLX:
        return (a->op_count > 0 && a->operands[0].type == ARM_OP_REG) ? END_ICALL : END_CALL;
    case ARM_INS_BX:
        return (a->op_count > 0 && a->operands[0].reg == ARM_REG_LR) ? END_RETURN
                                                                     : END_INDIRECT;
    case ARM_INS_TBB: case ARM_INS_TBH:
        return END_INDIRECT;
    default:
        break;
    }
    if (writes_pc(in)) {
        return (cls == C_MULTI) ? END_RETURN : END_INDIRECT;
    }
    return END_FALL;
}

typedef struct {
    uint32_t cycle;                     /* current issue cycle */
    uint32_t issued;                    /* instructions issued in it */
    int used_mem, used_mul;
    uint32_t ready[ARM_REG_ENDING];     /* cycle from which a register is usable */
} pipe_state;

static void next_cycle(pipe_state *p, uint32_t cycle)
{
    p->cycle = cycle;
    p->issued = 0;
    p->used_mem = 0;
    p->used_mul = 0;
}

static void issue(pipe_state *p, const cs_insn *in, insn_class cls)
{
    const cs_arm *a = &in->detail->arm;
    cs_regs rd, wr;
    uint8_t nrd = 0, nwr = 0, i;
    uint32_t at = p->cycle;
    uint32_t result;
    int mem = (cls == C_LOAD || cls == C_STORE || cls == C_MULTI);

    if (cs_regs_access(cs, in, rd, &nrd, wr, &nwr) != CS_ERR_OK) {
        nrd = nwr = 0;
    }
    for (i = 0; i < nrd; i++) {
        /* A conditional branch pairs with the compare that sets its flags. */
        if (rd[i] == ARM_REG_PC || (cls == C_BRANCH && rd[i] == ARM_REG_CPSR)) {
            continue;
        }
        if (rd[i] < ARM_REG_ENDING && p->ready[rd[i]] > at) {
            at = p->ready[rd[i]];
        }
    }
    if (at > p->cycle) {
        next_cycle(p, at);
    }
    if (p->issued == 2 || (mem && p->used_mem) || (cls == C_MUL && p->used_mul) ||
        ((cls == C_MULTI || cls == C_DIV) && p->issued != 0)) {
        next_cycle(p, p->cycle + 1);
    }
    p->issued++;
    p->used_mem |= mem;
    p->used_mul |= (cls == C_MUL);

    result = p->cycle + 1;
    if (cls == C_MUL) result = p->cycle + MUL_LATENCY;
    for (i = 0; i < nwr; i++) {
        if (wr[i] < ARM_REG_ENDING) {
            p->ready[wr[i]] = result;
        }
    }
    if (cls == C_LOAD) {
        /* The destination registers; a written-back base is ready earlier. */
        for (i = 0; i < a->op_count && a->operands[i].type == ARM_OP_REG; i++) {
            p->ready[a->operands[i].reg] = p->cycle + LOAD_LATENCY;
        }
    }
    if (cls == C_DIV) {
        for (i = 0; i < nwr; i++) {
            if (wr[i] < ARM_REG_ENDING) p->ready[wr[i]] = p->cycle + DIV_CYCLES;
        }
        next_cycle(p, p->cycle + DIV_CYCLES - 1);
        p->issued = 2;
    }
    if (cls == C_MULTI) {
        /* Two words per cycle on the 64-bit bus. */
        uint32_t regs = a->op_count;
        uint32_t busy;
        if (!starts(in->mnemonic, "push") && !starts(in->mnemonic, "pop") &&
            !starts(in->mnemonic, "vpush") && !starts(in->mnemonic, "vpop") && regs > 0) {
            regs--;     /* the first operand is the base */
        }
        busy = (regs + 1) / 2;
        if (busy < 1) busy = 1;
        for (i = 0; i < nwr; i++) {
            if (wr[i] < ARM_REG_ENDING) p->ready[wr[i]] = p->cycle + busy;
        }
        next_cycle(p, p->cycle + busy - 1);
        p->issued = 2;
    }
}

nw_block *nw_timing_translate(const nw_insn *insns, size_t n)
{
    nw_block *b = calloc(1, sizeof(*b));
    cs_insn *in = cs_malloc(cs);
    pipe_state p;
    size_t k;

    if (b == NULL || in == NULL || n == 0) {
        fprintf(stderr, "nwemu: cannot translate a block\n");
        exit(70);
    }
    memset(&p, 0, sizeof p);
    b->addr = insns[0].addr;
    b->branch = insns[n - 1].addr;
    b->end = insns[n - 1].addr + insns[n - 1].size;
    b->insns = (uint32_t)n;
    b->kind = END_FALL;
    for (k = 0; k < n; k++) {
        const uint8_t *code = insns[k].bytes;
        size_t size = insns[k].size;
        uint64_t addr = insns[k].addr;
        if (cs_disasm_iter(cs, &code, &size, &addr, in)) {
            insn_class cls = classify(in);
            issue(&p, in, cls);
            if (k == n - 1) {
                b->kind = end_kind(in, cls);
            }
        } else {                      /* unknown to capstone: one cycle */
            next_cycle(&p, p.cycle + 1);
        }
    }
    b->cycles = p.cycle + (p.issued != 0);
    cs_free(in, 1);
    return b;
}

/* ------------------------------------------------------------------------- */
/* Caches and memories                                                       */
/* ------------------------------------------------------------------------- */

/* Looks `line` up, most recent first. Returns 1 on a hit; on a miss, installs
 * it and sets *evicted_dirty when the line it replaces was written. */
static int cache_access(cache_set *s, unsigned ways, uint32_t line, int store,
                        int *evicted_dirty)
{
    uint32_t tag = line + 1u;
    uint8_t dirty = (uint8_t)store;
    unsigned i, at = ways - 1;
    int hit = 0;

    for (i = 0; i < ways; i++) {
        if (s->tag[i] == tag) {
            at = i;
            hit = 1;
            dirty |= s->dirty[i];
            break;
        }
    }
    *evicted_dirty = !hit && s->tag[at] != 0u && s->dirty[at];
    for (i = at; i > 0; i--) {
        s->tag[i] = s->tag[i - 1];
        s->dirty[i] = s->dirty[i - 1];
    }
    s->tag[0] = tag;
    s->dirty[0] = dirty;
    return hit;
}

/* Cycles to fill one line from the external flash. A line that follows the last
 * one read continues the same transfer (the controller reads ahead). */
static uint64_t flash_fill(uint32_t line)
{
    uint64_t c = (line == flash_next_line) ? fill_flash_seq : fill_flash;

    flash_next_line = line + 1u;
    return c;
}

static void branch_to(const nw_block *p, uint32_t target)
{
    unsigned at = (p->branch >> 1) % BTAC_SIZE;
    int known = btac[at].addr == p->branch;
    int taken = target != p->end;
    uint64_t cost = 0;

    switch (p->kind) {
    case END_FALL:
        cost = taken ? BRANCH_MISS : 0;
        break;
    case END_COND: {
        unsigned count = known ? btac[at].count : 1u;
        int predicted = count >= 2u;
        cost = (predicted != taken) ? BRANCH_MISS : (taken ? BRANCH_TAKEN : 0);
        if (taken && count < 3u) count++;
        if (!taken && count > 0u) count--;
        btac[at].addr = p->branch;
        btac[at].count = (uint8_t)count;
        break;
    }
    case END_JUMP:
    case END_CALL:
        cost = known ? BRANCH_TAKEN : BRANCH_NEW;
        btac[at].addr = p->branch;
        break;
    case END_RETURN:
        if (taken) {
            ras_top = (ras_top + RAS_SIZE - 1u) % RAS_SIZE;
            cost = (ras[ras_top] == target) ? BRANCH_TAKEN : BRANCH_MISS;
        }
        break;
    case END_INDIRECT:
    case END_ICALL:
        cost = (known && btac[at].target == target) ? BRANCH_TAKEN : BRANCH_MISS;
        btac[at].addr = p->branch;
        btac[at].target = target;
        break;
    }
    if (p->kind == END_CALL || p->kind == END_ICALL) {
        ras[ras_top] = p->end;
        ras_top = (ras_top + 1u) % RAS_SIZE;
    }
    now.t[T_BRANCH] += cost;
}

void nw_timing_exec(nw_block *b)
{
    uint32_t line;
    uint32_t last = (b->end - 1u) >> LINE_SHIFT;

    if (prev != NULL) {
        branch_to(prev, b->addr);
    }
    prev = b;
    now.t[T_CORE] += b->cycles;
    now.insns += b->insns;
    for (line = b->addr >> LINE_SHIFT; line <= last; line++) {
        int dirty;
        now.i_refs++;
        if (!cache_access(&icache[line % ICACHE_SETS], ICACHE_WAYS, line, 0, &dirty)) {
            now.i_miss++;
            now.t[T_CODE] += flash_fill(line);
        }
    }
}

void nw_timing_data(uint32_t addr, unsigned size, int store, int flash)
{
    uint32_t line = addr >> LINE_SHIFT;
    uint32_t last = (addr + size - 1u) >> LINE_SHIFT;

    for (; line <= last; line++) {
        int dirty;
        now.d_refs++;
        if (!cache_access(&dcache[line % DCACHE_SETS], DCACHE_WAYS, line, store, &dirty)) {
            now.d_miss++;
            if (flash) {
                now.t[T_DATA_FLASH] += flash_fill(line);
            } else {
                now.t[T_DATA_RAM] += fill_ram;
            }
            if (dirty) {   /* only RAM lines are written */
                now.t[T_DATA_RAM] += WRITEBACK_CYCLES;
            }
        }
    }
}

void nw_timing_os_call(uint64_t pixels)
{
    now.t[T_OS] += os_cycles;
    now.t[T_LCD] += (pixels * lcd_cycles_x256) >> 8;
}

void nw_timing_sleep_ns(uint64_t ns)
{
    now.t[T_SLEEP] += cycles_of((double)ns);
}

/* Cycles of one kind: the CPU's own work and memory stalls (the kinds before
 * T_LCD) carry the calibration factor. */
static double bucket_cycles(const counters *c, int i)
{
    return (double)c->t[i] * (i < T_LCD ? hw.cpu_factor : 1.0);
}

static double total_cycles(const counters *c)
{
    double sum = 0.0;
    int i;

    for (i = 0; i < T_COUNT; i++) {
        sum += bucket_cycles(c, i);
    }
    return sum;
}

uint64_t nw_timing_ns(void)
{
    return (uint64_t)(total_cycles(&now) * 1000.0 / hw.cpu_mhz);
}

/* ------------------------------------------------------------------------- */
/* Frames and report                                                         */
/* ------------------------------------------------------------------------- */

void nw_timing_frame(uint64_t first)
{
    scans++;
    if (scans > first) {
        double ms = (total_cycles(&now) - total_cycles(&frame_start)) /
                    (hw.cpu_mhz * 1000.0);
        if (ms < min_ms) min_ms = ms;
        if (ms > max_ms) max_ms = ms;
        frames = scans - counted_scan0;
    } else {
        first_frame = now;
        counted_scan0 = scans;
    }
    frame_start = now;
}

void nw_timing_report(FILE *out)
{
    double per, total_ms, cpu_cycles;
    double total;
    int i;

    fprintf(out,
            "nwemu: NumWorks N0120 model: CPU %.0f MHz, flash %.0f MB/s + %.0f ns, "
            "RAM line %.0f ns, screen %.0f ns/pixel, CPU time x%.2f (calibration)\n",
            hw.cpu_mhz, hw.flash_mbps, hw.flash_latency_ns, hw.ram_latency_ns,
            hw.lcd_pixel_ns, hw.cpu_factor);
    if (frames == 0) {
        fprintf(out, "nwemu: no complete frame\n");
        return;
    }
    per = 1.0 / (double)frames;
    total = total_cycles(&frame_start) - total_cycles(&first_frame);
    total_ms = total / (hw.cpu_mhz * 1000.0) * per;
    fprintf(out,
            "nwemu: %llu frames, %.2f ms per frame = %.1f fps on the calculator "
            "(best %.2f ms, worst %.2f ms)\n",
            (unsigned long long)frames, total_ms, 1000.0 / total_ms, min_ms, max_ms);
    for (i = 0; i < T_COUNT; i++) {
        double c = bucket_cycles(&frame_start, i) - bucket_cycles(&first_frame, i);
        if (c > 0.0) {
            fprintf(out, "nwemu:   %-26s %7.2f ms  %5.1f %%\n", t_names[i],
                    c / (hw.cpu_mhz * 1000.0) * per, 100.0 * c / total);
        }
    }
    /* The model's own cycles, before the calibration factor. */
    cpu_cycles = 0.0;
    for (i = 0; i < T_LCD; i++) {
        cpu_cycles += (double)(frame_start.t[i] - first_frame.t[i]);
    }
    {
        double insns = (double)(frame_start.insns - first_frame.insns);
        double ir = (double)(frame_start.i_refs - first_frame.i_refs);
        double im = (double)(frame_start.i_miss - first_frame.i_miss);
        double dr = (double)(frame_start.d_refs - first_frame.d_refs);
        double dm = (double)(frame_start.d_miss - first_frame.d_miss);
        fprintf(out,
                "nwemu: %.2f M instructions per frame, %.2f per modelled cycle; cache misses: "
                "code %.2f %%, data %.2f %%\n",
                insns * per / 1e6, insns / cpu_cycles, ir > 0 ? 100.0 * im / ir : 0.0,
                dr > 0 ? 100.0 * dm / dr : 0.0);
    }
}
