/*
 * e_engine.c - engine entry points and the engine state (tasks T0, T2, T7).
 *
 * Everything lives in the engine heap (e_memory.h):
 *   - e_init starts the heap, allocates the engine state and the renderer's
 *     band buffers from the persistent arena, sets up the world and the
 *     default camera, calls g_init, then seals the heap: the rest of it
 *     becomes the frame arena;
 *   - e_render empties the frame arena and runs the pipeline of
 *     e_rendering.h, which takes all its per-frame memory from it.
 * e_init can be called again (tests do): it restarts the heap, so every
 * pointer of the previous engine becomes invalid.
 */
#include "e_engine.h"
#include "e_memory.h"
#include "e_rendering.h"

#include <string.h>

/* Internal engine state. */
struct e_engine {
    const e_game_data *data;
    e_stats    stats;
    e_input    input;       /* input of the last e_update */
    e_fx       time;        /* seconds since e_init, wraps after 9 hours */
    e_camera   camera;
    e_world    world;
    e_renderer renderer;
};

/* Default camera: behind the spawn point, see e_engine_camera. */
#define E_DEFAULT_CAM_TARGET_Y E_FX(1)
#define E_DEFAULT_CAM_DISTANCE E_FX(6)
#define E_DEFAULT_CAM_HEIGHT   E_FX(2)

static void e_engine_heap_stats(e_engine *e)
{
    e_mem_stats ms;
    e_mem_get_stats(&ms);
    e->stats.heap_capacity = (uint32_t)ms.heap_size;
    e->stats.heap_persistent_used = (uint32_t)ms.persistent_used;
    e->stats.heap_persistent_peak = (uint32_t)ms.persistent_used; /* bump only */
    e->stats.heap_frame_used = (uint32_t)ms.frame_used;
    e->stats.heap_frame_peak = (uint32_t)ms.frame_high;
}

/* ------------------------------------------------------------------------- */
/* Lifecycle                                                                 */
/* ------------------------------------------------------------------------- */

e_engine *e_init(const e_game_data *data)
{
    e_engine *e;
    e_vec3 spawn;

    if (data == NULL || data->version != E_ASSETS_VERSION) {
        return NULL;
    }

    e_mem_init();
    e = E_ARENA_NEW(e_mem_persistent(), e_engine, 1);
    if (e == NULL) {
        return NULL;
    }
    memset(e, 0, sizeof(*e));
    e->data = data;
    if (!e_renderer_init(&e->renderer, data, e_mem_persistent())) {
        return NULL;
    }
    e_world_init(&e->world, data);

    spawn = e_v3(data->spawn_pos[0], data->spawn_pos[1] + E_DEFAULT_CAM_TARGET_Y,
                 data->spawn_pos[2]);
    e_camera_follow(&e->camera, spawn, data->spawn_yaw, E_DEFAULT_CAM_DISTANCE,
                    E_DEFAULT_CAM_HEIGHT);
    e_world_update_active(&e->world, e->camera.pos.x, e->camera.pos.z);

    g_init(e);
    e_mem_seal();
    e_engine_heap_stats(e);
    return e;
}

int e_set_scene(e_engine *e, const e_game_data *scene)
{
    const e_game_data *d;
    E_ASSERT(e != NULL);
    d = e->data;
    if (scene == NULL || scene->version != E_ASSETS_VERSION || scene->materials != d->materials ||
        scene->textures != d->textures || scene->meshes != d->meshes ||
        scene->prefabs != d->prefabs || scene->nprefabs != d->nprefabs) {
        return 0;
    }
    e->data = scene;
    e_renderer_set_data(&e->renderer, scene);
    e_world_init(&e->world, scene);
    e_world_update_active(&e->world, scene->spawn_pos[0], scene->spawn_pos[2]);
    return 1;
}

void e_update(e_engine *e, const e_input *in, e_fx dt)
{
    uint32_t t0;

    E_ASSERT(e != NULL && in != NULL);
    t0 = e_platform_time_us();

    e->input = *in;
    e->time += dt;
    g_update(e, in, dt);

    e->stats.stage_us[E_STAGE_UPDATE] = e_platform_time_us() - t0;
}

void e_render(e_engine *e, e_present_fn present, void *user)
{
    e_render_to(e, NULL, present, user);
}

void e_render_to(e_engine *e, e_target_fn target, e_present_fn present, void *user)
{
    uint32_t k, total = 0;

    E_ASSERT(e != NULL && present != NULL);
    e_mem_frame_reset();
    e_renderer_frame(&e->renderer, &e->camera, &e->world, e_mem_frame(), target, present,
                     user, &e->stats);
    for (k = 0; k < E_STAGE_COUNT; k++) total += e->stats.stage_us[k];
    e->stats.frame_us = total;
    e->stats.frame++;
    e_engine_heap_stats(e);
}

const e_stats *e_get_stats(const e_engine *e)
{
    E_ASSERT(e != NULL);
    return &e->stats;
}

/* ------------------------------------------------------------------------- */
/* Camera, world and drawing                                                 */
/* ------------------------------------------------------------------------- */

e_camera *e_engine_camera(e_engine *e)
{
    E_ASSERT(e != NULL);
    return &e->camera;
}

e_world *e_engine_world(e_engine *e)
{
    E_ASSERT(e != NULL);
    return &e->world;
}

void e_draw_prefab(e_engine *e, uint16_t prefab, e_vec3 pos, e_angle yaw)
{
    E_ASSERT(e != NULL);
    (void)e_renderer_submit(&e->renderer, prefab, pos, yaw);
}

void e_draw_prefab_rot(e_engine *e, uint16_t prefab, e_vec3 pos, e_angle yaw, e_angle pitch,
                       e_angle roll)
{
    E_ASSERT(e != NULL);
    (void)e_renderer_submit_rot(&e->renderer, prefab, pos, yaw, pitch, roll);
}

/* ------------------------------------------------------------------------- */
/* Limbed characters                                                         */
/* ------------------------------------------------------------------------- */

int e_character_anim(const e_game_data *d, uint16_t prefab, const char *name)
{
    const e_character *ch;
    int k, i;
    if (d == NULL || prefab >= d->nprefabs || name == NULL) return -1;
    ch = d->prefabs[prefab].character;
    if (ch == NULL) return -1;
    for (k = 0; k < ch->nanims; k++) {
        const char *a = ch->anims[k].name;
        for (i = 0; a[i] != 0 && a[i] == name[i]; i++) {
        }
        if (a[i] == name[i]) return k;
    }
    return -1;
}

/* Angle a0 + (a1 - a0) * f the short way round, f in [0, 1] (16.16). */
static e_angle e_lerp_angle(e_angle a0, e_angle a1, e_fx f)
{
    int32_t d = (int16_t)(uint16_t)(a1 - a0);
    return (e_angle)(a0 + (int32_t)(((int64_t)d * f) >> E_FX_SHIFT));
}

/* The [pitch, yaw, roll] of every part at `time` (rest pose for an invalid
 * animation). */
static void e_sample(const e_character *ch, int anim, e_fx time, e_angle *out)
{
    const e_animation *a;
    uint32_t t, t0, t1, dur;
    int k, n = ch->nparts * 3, i;
    e_fx f;
    if (anim < 0 || anim >= ch->nanims) {
        for (i = 0; i < n; i++) out[i] = 0;
        return;
    }
    a = &ch->anims[anim];
    dur = (uint32_t)(((int64_t)a->duration * 1000) >> E_FX_SHIFT);
    if (time < 0) time = 0;
    t = (uint32_t)(((int64_t)time * 1000) >> E_FX_SHIFT);
    if (a->loop && dur > 0) t %= dur;
    else if (t > dur) t = dur;
    for (k = 0; k + 1 < a->nkeys && a->times[k + 1] <= t; k++) {
    }
    t0 = a->times[k];
    if (k + 1 < a->nkeys) {
        t1 = a->times[k + 1];
    } else if (a->loop && dur > t0) {
        t1 = dur; /* towards the first key again */
    } else {
        t1 = t0;
    }
    f = t1 > t0 ? (e_fx)(((int64_t)(t - t0) << E_FX_SHIFT) / (int64_t)(t1 - t0)) : 0;
    {
        const e_angle *p0 = &a->angles[k * n];
        const e_angle *p1 = k + 1 < a->nkeys ? &a->angles[(k + 1) * n] : a->angles;
        for (i = 0; i < n; i++) out[i] = e_lerp_angle(p0[i], p1[i], f);
    }
}

/* The impostor sprite of a character: its direction from the camera
 * (relative to its yaw, rounded to the nearest of ndirs) and the frame of its
 * animation (the last one at or before `time`, else the first frame). */
static void e_draw_impostor(e_engine *e, const e_character *ch, e_vec3 pos, e_angle yaw,
                            int anim, e_fx time)
{
    const e_impostor *im = ch->impostor;
    /* Bearing of the camera seen from the character: (-sin b, -cos b) is the
     * direction towards it, like a yaw. */
    e_angle b = e_atan2(pos.x - e->camera.pos.x, pos.z - e->camera.pos.z);
    uint32_t rel = (uint16_t)(b - yaw);
    uint32_t step = 65536u / im->ndirs;
    uint32_t d = ((rel + step / 2) / step) % im->ndirs, nstored = im->ndirs;
    uint32_t frame = 0, t_ms = 0, k;
    int mirror = 0;
    if (im->flags & E_IMPOSTOR_MIRROR) {
        nstored = im->ndirs / 2 + 1;
        if (d > im->ndirs / 2) {
            d = im->ndirs - d;
            mirror = 1;
        }
    }
    if (anim >= 0 && anim < ch->nanims) {
        const e_animation *a = &ch->anims[anim];
        uint32_t dur = (uint32_t)(((int64_t)a->duration * 1000) >> E_FX_SHIFT);
        t_ms = (uint32_t)(((int64_t)(time < 0 ? 0 : time) * 1000) >> E_FX_SHIFT);
        if (a->loop && dur > 0) t_ms %= dur;
        for (k = 0; k < im->nframes; k++) {
            if (im->frames[k].anim == anim && im->frames[k].t <= t_ms) frame = k;
        }
        if (im->frames[frame].anim != anim) {
            for (k = 0; k < im->nframes && im->frames[k].anim != anim; k++) {
            }
            if (k < im->nframes) frame = k;
        }
    }
    (void)e_renderer_submit_sprite(&e->renderer, im, (uint16_t)(frame * nstored + d), mirror, pos);
}

void e_draw_character(e_engine *e, uint16_t prefab, e_vec3 pos, e_angle yaw, int anim,
                      e_fx time)
{
    const e_game_data *d;
    const e_prefab *pf;
    const e_character *ch;
    e_angle ang[E_CHARACTER_MAX_PARTS * 3];
    e_mat3 rot[E_CHARACTER_MAX_PARTS], base;
    e_vec3 joint[E_CHARACTER_MAX_PARTS];
    e_fx dx, dz;
    int i;

    E_ASSERT(e != NULL);
    d = e->data;
    if (prefab >= d->nprefabs) return;
    pf = &d->prefabs[prefab];
    ch = pf->character;
    dx = e_fxabs(pos.x - e->camera.pos.x);
    dz = e_fxabs(pos.z - e->camera.pos.z);
    if (ch != NULL && ch->impostor != NULL && e_fxmax(dx, dz) >= pf->lod_dist[E_LOD_FULL]) {
        /* Far: the sprite of the direction it is seen from and of the frame
         * of its animation, up to the last LOD distance. */
        if (e_fxmax(dx, dz) < pf->lod_dist[E_LOD_IMPOSTOR]) e_draw_impostor(e, ch, pos, yaw, anim, time);
        return;
    }
    if (ch == NULL || ch->nparts > E_CHARACTER_MAX_PARTS ||
        e_fxmax(dx, dz) >= pf->lod_dist[E_LOD_FULL]) {
        e_draw_prefab(e, prefab, pos, yaw);
        return;
    }
    e_sample(ch, anim, time, ang);
    base = e_mat3_rot_y(yaw);
    for (i = 0; i < ch->nparts; i++) {
        const e_part *p = &ch->parts[i];
        const e_mat3 *pr = p->parent == E_PART_ROOT ? &base : &rot[p->parent];
        e_vec3 pj = p->parent == E_PART_ROOT ? pos : joint[p->parent];
        e_vec3 j = e_v3(E_VTX_TO_FX(p->joint.x), E_VTX_TO_FX(p->joint.y),
                        E_VTX_TO_FX(p->joint.z));
        e_mat3 local = e_mat3_yaw_pitch_roll(ang[i * 3 + 1], ang[i * 3], ang[i * 3 + 2]);
        E_ASSERT(p->parent == E_PART_ROOT || p->parent < i);
        joint[i] = e_vec3_add(pj, e_mat3_mul_vec(pr, j));
        rot[i] = e_mat3_mul(pr, &local);
        (void)e_renderer_submit_mesh(&e->renderer, p->mesh, joint[i], &rot[i]);
    }
}
