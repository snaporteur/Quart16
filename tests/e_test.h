/*
 * e_test.h - a tiny header-only unit test framework for the host.
 *
 * Every tests/test_*.c file is built into its own executable, linked with
 * tinyengine_core_dbg (the engine built with E_DEBUG, so E_ASSERT is active),
 * and registered with CTest automatically. Include this header once, in that
 * file; it defines main(). Tests may use float and double for reference values.
 *
 *     #include "e_test.h"
 *
 *     E_TEST(fxmul_basics)
 *     {
 *         E_CHECK_EQ_INT(e_fxmul(E_FX(2), E_FX(3)), E_FX(6));
 *         E_CHECK_NEAR(e_fxmul(E_FX_HALF, E_FX_HALF) / 65536.0, 0.25, 1e-6);
 *         E_EXPECT_ASSERT(e_fxdiv(E_FX(1), 0));
 *     }
 *
 * Checks:
 *   E_CHECK(cond)              non-fatal: records a failure and continues
 *   E_CHECK_EQ_INT(a, b)       integers, compared as long long, both printed
 *   E_CHECK_NEAR(a, b, eps)    |a - b| <= eps, as double
 *   E_REQUIRE(cond)            fatal: ends the current test on failure
 *   E_EXPECT_ASSERT(stmt)      stmt must trigger an E_ASSERT (the hook below
 *                              longjmps out of it)
 * An E_ASSERT that fires outside E_EXPECT_ASSERT fails the current test.
 *
 * Run: ./build/test_types [substring]  runs the tests whose name contains it.
 * The exit status is non-zero when a test failed.
 *
 * Test files that call e_init must also provide the game hooks:
 *     E_TEST_GAME_STUBS()
 * (after including e_engine.h) defines no-op g_init and g_update.
 */
#ifndef E_TEST_H
#define E_TEST_H

#include "e_types.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef E_TEST_MAX
#  define E_TEST_MAX 256
#endif

#if defined(__GNUC__) || defined(__clang__)
#  define E_TEST_UNUSED __attribute__((unused))
#  define E_TEST_CONSTRUCTOR __attribute__((constructor))
#else
#  error "e_test.h needs GCC or clang (it registers tests with constructors)"
#endif

typedef void (*e_test_fn)(void);

typedef struct e_test_case {
    const char *name;
    e_test_fn fn;
} e_test_case;

typedef struct e_test_state {
    e_test_case cases[E_TEST_MAX];
    int ncases;
    const char *current;      /* name of the running test */
    int current_failed;
    long checks;              /* checks evaluated, all tests */
    long check_failures;      /* failed checks, all tests */
    jmp_buf abort_jmp;        /* E_REQUIRE / unexpected assert -> end test */
    jmp_buf *assert_jmp;      /* armed by E_EXPECT_ASSERT */
} e_test_state;

static e_test_state e_test_g;

static E_TEST_UNUSED void e_test_register(const char *name, e_test_fn fn)
{
    if (e_test_g.ncases >= E_TEST_MAX) {
        fprintf(stderr, "e_test: too many tests (E_TEST_MAX = %d)\n", E_TEST_MAX);
        exit(2);
    }
    e_test_g.cases[e_test_g.ncases].name = name;
    e_test_g.cases[e_test_g.ncases].fn = fn;
    e_test_g.ncases++;
}

/* Records the outcome of one check; returns cond. */
static E_TEST_UNUSED int e_test_report(int cond, const char *file, int line,
                                       const char *what)
{
    e_test_g.checks++;
    if (!cond) {
        e_test_g.check_failures++;
        e_test_g.current_failed = 1;
        fprintf(stderr, "  %s:%d: [%s] check failed: %s\n", file, line,
                e_test_g.current ? e_test_g.current : "?", what);
    }
    return cond;
}

static E_TEST_UNUSED void e_test_check_eq_int(long long a, long long b, const char *sa,
                                              const char *sb, const char *file, int line)
{
    if (!e_test_report(a == b, file, line, "equality")) {
        fprintf(stderr, "    %s == %lld\n    %s == %lld\n", sa, a, sb, b);
    }
}

static E_TEST_UNUSED void e_test_check_near(double a, double b, double eps, const char *sa,
                                            const char *sb, const char *file, int line)
{
    double d = a > b ? a - b : b - a;
    if (!e_test_report(d <= eps, file, line, "near")) {
        fprintf(stderr, "    %s == %.9g\n    %s == %.9g\n    |diff| = %.9g > %.9g\n",
                sa, a, sb, b, d, eps);
    }
}

/* Replaces the weak default of e_hooks.c for the test executable. */
void e_assert_fail(const char *expr, const char *file, int line)
{
    if (e_test_g.assert_jmp != NULL) {
        longjmp(*e_test_g.assert_jmp, 1);
    }
    e_test_report(0, file, line, "unexpected E_ASSERT");
    fprintf(stderr, "    E_ASSERT(%s)\n", expr);
    longjmp(e_test_g.abort_jmp, 1);
}

#define E_TEST(name)                                                    \
    static void e_test_fn_##name(void);                                 \
    static E_TEST_CONSTRUCTOR void e_test_reg_##name(void)              \
    {                                                                   \
        e_test_register(#name, e_test_fn_##name);                       \
    }                                                                   \
    static void e_test_fn_##name(void)

#define E_CHECK(cond) \
    ((void)e_test_report(!!(cond), __FILE__, __LINE__, #cond))

#define E_REQUIRE(cond)                                                 \
    do {                                                                \
        if (!e_test_report(!!(cond), __FILE__, __LINE__, #cond)) {      \
            longjmp(e_test_g.abort_jmp, 1);                             \
        }                                                               \
    } while (0)

#define E_CHECK_EQ_INT(a, b) \
    e_test_check_eq_int((long long)(a), (long long)(b), #a, #b, __FILE__, __LINE__)

#define E_CHECK_NEAR(a, b, eps) \
    e_test_check_near((double)(a), (double)(b), (double)(eps), #a, #b, __FILE__, __LINE__)

#define E_EXPECT_ASSERT(stmt)                                           \
    do {                                                                \
        jmp_buf e_test_jmp_;                                            \
        volatile int e_test_fired_ = 0;                                 \
        e_test_g.assert_jmp = &e_test_jmp_;                             \
        if (setjmp(e_test_jmp_) == 0) {                                 \
            stmt;                                                       \
        } else {                                                        \
            e_test_fired_ = 1;                                          \
        }                                                               \
        e_test_g.assert_jmp = NULL;                                     \
        e_test_report(e_test_fired_, __FILE__, __LINE__,                \
                      "E_ASSERT expected in: " #stmt);                  \
    } while (0)

/* No-op game hooks, for test files that call e_init. */
#define E_TEST_GAME_STUBS()                                             \
    void g_init(e_engine *e) { (void)e; }                               \
    void g_update(e_engine *e, const e_input *in, e_fx dt)              \
    {                                                                   \
        (void)e; (void)in; (void)dt;                                    \
    }

int main(int argc, char **argv)
{
    /* volatile: these live across the setjmp below (GCC's -Wclobbered). */
    const char *volatile filter = argc > 1 ? argv[1] : NULL;
    volatile int run = 0, failed = 0, i;

    for (i = 0; i < e_test_g.ncases; ++i) {
        const e_test_case *volatile tc = &e_test_g.cases[i];
        if (filter != NULL && strstr(tc->name, filter) == NULL) {
            continue;
        }
        e_test_g.current = tc->name;
        e_test_g.current_failed = 0;
        e_test_g.assert_jmp = NULL;
        if (setjmp(e_test_g.abort_jmp) == 0) {
            tc->fn();
        }
        run++;
        if (e_test_g.current_failed) {
            failed++;
            printf("[FAIL] %s\n", tc->name);
        } else {
            printf("[ OK ] %s\n", tc->name);
        }
    }
    printf("%d test(s), %d failed, %ld check(s), %ld failed\n", run, failed,
           e_test_g.checks, e_test_g.check_failures);
    if (run == 0) {
        fprintf(stderr, "e_test: no test matched\n");
        return 1;
    }
    return failed != 0;
}

#endif /* E_TEST_H */
