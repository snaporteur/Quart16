/*
 * e_cutscene.c - the cutscene player (e_cutscene.h).
 *
 * Every track is sampled from the clock alone, by a linear search (a cutscene
 * has few keys): one division per track and per frame.
 */
#include "e_cutscene.h"
#include "e_engine.h"
#include "e_math.h"
#include "e_text.h"

#include <string.h>

/* An actor's animation clock stops here instead of overflowing. */
#define E_CUT_CLOCK_MAX E_FX(30000)
/* Longest step taken at once (a stalled platform). */
#define E_CUT_DT_MAX    E_FX(60)

void e_cut_reset(e_cutplayer *p)
{
    memset(p, 0, sizeof(*p));
}

int e_cut_play(e_cutplayer *p, const e_cutscene *cut, const e_game_data *data)
{
    if (cut == NULL || p->running || p->ev_next < p->ev_ready || cut->scene != data->scene ||
        cut->duration <= 0 || cut->nactors > E_CUTSCENE_MAX_ACTORS) {
        return 0;
    }
    e_cut_reset(p);
    p->cut = cut;
    p->running = 1;
    return 1;
}

/*
 * Where `t` falls between two keys of a track: the key before it (*k, the
 * first one before the track starts) and the fraction of the way to the next
 * one, 16.16 in [0, 1). `times` points at the t of the first key, the others
 * `stride` bytes apart.
 */
static e_fx e_cut_locate(const e_fx *times, size_t stride, int n, e_fx t, int *k)
{
    const char *base = (const char *)times;
    int i = 0;
    e_fx t0, t1;
    while (i + 1 < n && *(const e_fx *)(const void *)(base + (size_t)(i + 1) * stride) <= t) i++;
    *k = i;
    if (i + 1 >= n) return 0;
    t0 = *(const e_fx *)(const void *)(base + (size_t)i * stride);
    t1 = *(const e_fx *)(const void *)(base + (size_t)(i + 1) * stride);
    if (t <= t0 || t1 <= t0) return 0;
    return e_fxdiv(t - t0, t1 - t0);
}

static E_INLINE e_vec3 e_cut_mix(const e_fx a[3], const e_fx b[3], e_fx f)
{
    return e_v3(a[0] + e_fxmul(b[0] - a[0], f), a[1] + e_fxmul(b[1] - a[1], f),
                a[2] + e_fxmul(b[2] - a[2], f));
}

/* The pose of an actor at time t, and the key it comes from. */
static void e_cut_pose_at(const e_cut_actor *a, e_fx t, e_vec3 *pos, e_angle *yaw, int *key)
{
    const e_cut_pose *k0, *k1;
    int k;
    e_fx f = e_cut_locate(&a->keys[0].t, sizeof(a->keys[0]), a->nkeys, t, &k);
    k0 = &a->keys[k];
    k1 = k + 1 < a->nkeys ? k0 + 1 : k0;
    *pos = e_cut_mix(k0->pos, k1->pos, f);
    /* The shortest way round. */
    *yaw = (e_angle)(k0->yaw +
                     (e_angle)(int32_t)(((int64_t)(int16_t)(e_angle)(k1->yaw - k0->yaw) * f) /
                                        E_FX_ONE));
    *key = k;
}

/* Moves the animation clocks on by dt seconds. */
static void e_cut_tick(e_cutplayer *p, e_fx dt)
{
    int i;
    for (i = 0; i < p->cut->nactors; i++) {
        const e_cut_actor *a = &p->cut->actors[i];
        e_cut_clock *c = &p->clocks[i];
        int k = 0;
        if (a->nkeys == 0) continue;
        while (k + 1 < a->nkeys && a->keys[k + 1].t <= p->time) k++;
        while (k > 0 && a->keys[k - 1].anim == a->keys[k].anim) k--;
        if (c->run != k + 1) {
            c->run = (uint16_t)(k + 1);
            c->time = e_fxmax(0, p->time - a->keys[k].t);
        } else {
            c->time = e_fxmin(c->time + dt, E_CUT_CLOCK_MAX);
        }
    }
}

int e_cut_step(e_cutplayer *p, e_fx dt)
{
    const e_cutscene *cut = p->cut;
    int ends = 0;
    if (!p->running) return 0;
    dt = e_fxclamp(dt, 0, E_CUT_DT_MAX);
    if (!p->waiting) {
        e_fx t = p->time + e_fxmin(dt, cut->duration - p->time);
        while (p->sub_wait < cut->nsubtitles && cut->subtitles[p->sub_wait].duration != 0) {
            p->sub_wait++;
        }
        if (p->sub_wait < cut->nsubtitles && cut->subtitles[p->sub_wait].t <= t) {
            t = e_fxmax(p->time, cut->subtitles[p->sub_wait].t);
            p->waiting = 1;
        } else {
            ends = t >= cut->duration;
        }
        p->time = t;
    }
    while (p->ev_ready < cut->nevents && cut->events[p->ev_ready].t <= p->time) p->ev_ready++;
    e_cut_tick(p, dt);
    if (ends) e_cut_skip(p);
    return p->running;
}

void e_cut_advance(e_cutplayer *p)
{
    if (p->running && p->waiting) {
        p->waiting = 0;
        p->sub_wait++;
    }
}

void e_cut_skip(e_cutplayer *p)
{
    if (!p->running) return;
    p->time = p->cut->duration;
    p->ev_ready = p->cut->nevents;
    p->running = 0;
    p->waiting = 0;
}

int e_cut_take_event(e_cutplayer *p)
{
    if (p->ev_next >= p->ev_ready) return -1;
    return p->cut->events[p->ev_next++].id;
}

void e_cut_camera_apply(const e_cutplayer *p, e_camera *cam)
{
    const e_cutscene *cut = p->cut;
    const e_cut_camera *k0, *k1;
    int k;
    e_fx f;
    if (cut == NULL || cut->ncamera == 0) return;
    f = e_cut_locate(&cut->camera[0].t, sizeof(cut->camera[0]), cut->ncamera, p->time, &k);
    k0 = &cut->camera[k];
    k1 = k + 1 < cut->ncamera ? k0 + 1 : k0;
    if (k1->ease == E_CUT_JUMP) {
        f = 0;
    } else if (k1->ease == E_CUT_SMOOTH) {
        f = e_fxmul(e_fxmul(f, f), E_FX(3) - 2 * f);
    }
    cam->pos = e_cut_mix(k0->pos, k1->pos, f);
    e_camera_look_at(cam, e_cut_mix(k0->target, k1->target, f));
}

int e_cut_player(const e_cutplayer *p, e_vec3 *pos, e_angle *yaw)
{
    int i, key;
    if (p->cut == NULL) return 0;
    for (i = 0; i < p->cut->nactors; i++) {
        const e_cut_actor *a = &p->cut->actors[i];
        e_vec3 at;
        e_angle facing;
        if (!(a->flags & E_CUT_ACTOR_PLAYER) || a->nkeys == 0) continue;
        e_cut_pose_at(a, p->time, &at, &facing, &key);
        if (pos != NULL) *pos = at;
        if (yaw != NULL) *yaw = facing;
        return 1;
    }
    return 0;
}

/* The subtitle on screen, or NULL. */
static const e_cut_subtitle *e_cut_line(const e_cutplayer *p)
{
    const e_cutscene *cut = p->cut;
    int i;
    if (p->waiting) return &cut->subtitles[p->sub_wait];
    for (i = 0; i < cut->nsubtitles; i++) {
        const e_cut_subtitle *s = &cut->subtitles[i];
        if (s->duration > 0 && s->t <= p->time && p->time - s->t < s->duration) return s;
    }
    return NULL;
}

/* The subtitle's box at the bottom of the screen, its text, and the mark that
 * asks for a press. */
static void e_cut_draw_line(const e_cutplayer *p, e_renderer *r, const e_cut_subtitle *s)
{
    const e_font *font = r->data->font;
    const char *c;
    int lines = 1, line_h, h, x, y, row;
    if (font == NULL || s->text == NULL) return;
    for (c = s->text; *c != '\0'; c++) lines += *c == '\n';
    if (s->speaker != NULL) lines++;
    line_h = font->h + 1;
    h = lines * line_h - 1 + 2 * E_SUBTITLE_PAD;
    x = E_SUBTITLE_MARGIN;
    y = E_SCREEN_H - E_SUBTITLE_MARGIN - h;
    e_overlay_rect(&r->overlay, x, y, E_SCREEN_W - 2 * E_SUBTITLE_MARGIN, h, E_SUBTITLE_BG);
    row = y + E_SUBTITLE_PAD;
    if (s->speaker != NULL) {
        e_overlay_text(&r->overlay, font, x + E_SUBTITLE_PAD, row, s->speaker,
                       E_SUBTITLE_SPEAKER_FG);
        row += line_h;
    }
    e_overlay_text(&r->overlay, font, x + E_SUBTITLE_PAD, row, s->text, E_SUBTITLE_FG);
    if (p->waiting) {
        /* A small triangle pointing down, in the bottom right corner. */
        int mx = E_SCREEN_W - E_SUBTITLE_MARGIN - E_SUBTITLE_PAD - 5;
        int my = y + h - E_SUBTITLE_PAD - 3, k;
        for (k = 0; k < 3; k++) {
            e_overlay_rect(&r->overlay, mx + k, my + k, 5 - 2 * k, 1, E_SUBTITLE_FG);
        }
    }
}

void e_cut_draw(const e_cutplayer *p, e_renderer *r)
{
    const e_cut_subtitle *s;
    int i;
    if (!p->running) return;
    for (i = 0; i < p->cut->nactors; i++) {
        const e_cut_actor *a = &p->cut->actors[i];
        e_vec3 pos;
        e_angle yaw;
        int key;
        if (a->nkeys == 0) continue;
        e_cut_pose_at(a, p->time, &pos, &yaw, &key);
        (void)e_renderer_submit_anim(r, a->prefab, pos, yaw, a->keys[key].anim,
                                     p->clocks[i].time);
    }
    s = e_cut_line(p);
    if (s != NULL) e_cut_draw_line(p, r, s);
}
