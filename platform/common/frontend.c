/* frontend.c - code shared by the calculator front-ends (see frontend.h). */
#include "frontend.h"

#define MAX_DT_US 100000u

e_fx fe_frame_dt(uint32_t frame_us, e_fx no_clock_dt)
{
    if (frame_us == 0u) {
        return no_clock_dt;
    }
    if (frame_us > MAX_DT_US) {
        frame_us = MAX_DT_US;
    }
    /* 4295 / 65536 is 65536 / 1e6 to 8 ppm, and MAX_DT_US * 4295 fits in 32
     * bits. */
    return (e_fx)((frame_us * 4295u) >> 16);
}

char *fe_put_u(char *p, uint32_t v)
{
    char digits[10];
    int n = 0;

    do {
        digits[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0u);
    while (n > 0) {
        *p++ = digits[--n];
    }
    return p;
}

char *fe_put_tenths(char *p, uint32_t v10)
{
    p = fe_put_u(p, v10 / 10u);
    *p++ = '.';
    *p++ = (char)('0' + v10 % 10u);
    return p;
}

char *fe_put_s(char *p, const char *s)
{
    while (*s != '\0') {
        *p++ = *s++;
    }
    return p;
}

char *fe_put_versions(char *p, uint32_t data_version)
{
    p = fe_put_s(p, "data version ");
    p = fe_put_u(p, data_version);
    p = fe_put_s(p, ", engine ");
    return fe_put_u(p, (uint32_t)E_ASSETS_VERSION);
}
