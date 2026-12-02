/*
 * e_hooks.c - default implementations of the platform hooks.
 *
 * The engine calls a few functions that the platform may provide (declared in
 * e_types.h and e_engine.h). The defaults here are weak, so a front-end or a
 * test replaces them just by defining the same function in one of its own
 * object files. Define E_NO_DEFAULT_HOOKS to leave them out entirely (needed on
 * a compiler without weak symbols, where the platform must define them all).
 *
 * The game hooks g_init / g_update have no default on purpose: a missing game
 * must be a link error, not a silent no-op.
 */
#include "e_engine.h"

#if !defined(E_NO_DEFAULT_HOOKS)

E_WEAK void e_assert_fail(const char *expr, const char *file, int line)
{
    /* No I/O in the engine: the default can only stop. A platform that can
     * print should define its own e_assert_fail. */
    E_UNUSED(expr);
    E_UNUSED(file);
    E_UNUSED(line);
#if E_GNUC
    __builtin_trap();
#else
    for (;;) {
    }
#endif
}

E_WEAK uint32_t e_platform_time_us(void)
{
    return 0;
}

E_WEAK int e_platform_save_write(const void *bytes, uint32_t len)
{
    E_UNUSED(bytes);
    E_UNUSED(len);
    return 0;
}

E_WEAK int32_t e_platform_save_read(void *buf, uint32_t max)
{
    E_UNUSED(buf);
    E_UNUSED(max);
    return -1;
}

#endif /* !E_NO_DEFAULT_HOOKS */
