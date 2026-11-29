/*
 * e_anim.c - limbed characters and sprite impostors (e_anim.h).
 */
#include "e_anim.h"
#include "e_engine.h"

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

/* Seconds (16.16) as whole milliseconds, the unit of the key and frame times;
 * 0 for a negative time. */
static E_INLINE uint32_t e_anim_ms(e_fx seconds)
{
    return (uint32_t)(((int64_t)(seconds < 0 ? 0 : seconds) * 1000) >> E_FX_SHIFT);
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
    dur = e_anim_ms(a->duration);
    t = e_anim_ms(time);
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

void e_anim_pose(const e_character *ch, int anim, e_fx time, e_vec3 pos, e_angle yaw,
                 e_mat3 *rot, e_vec3 *joint)
{
    e_angle ang[E_CHARACTER_MAX_PARTS * 3];
    e_mat3 base = e_mat3_rot_y(yaw);
    int i;
    E_ASSERT(ch->nparts <= E_CHARACTER_MAX_PARTS);
    e_sample(ch, anim, time, ang);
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
    }
}

uint16_t e_anim_sprite_cell(const e_impostor *im, const e_character *ch, int anim, e_fx time,
                            e_vec3 pos, e_angle yaw, e_vec3 eye, int *mirror)
{
    /* Bearing of the eye seen from the object: (-sin b, -cos b) is the
     * direction towards it, like a yaw. */
    e_angle b = e_atan2(pos.x - eye.x, pos.z - eye.z);
    uint32_t rel = (uint16_t)(b - yaw);
    uint32_t step = 65536u / im->ndirs;
    uint32_t d = ((rel + step / 2) / step) % im->ndirs, nstored = im->ndirs;
    uint32_t frame = 0, t_ms = 0, k;

    *mirror = 0;
    if (im->flags & E_IMPOSTOR_MIRROR) {
        nstored = im->ndirs / 2u + 1u;
        if (d > im->ndirs / 2u) {
            d = im->ndirs - d;
            *mirror = 1;
        }
    }
    if (ch != NULL && anim >= 0 && anim < ch->nanims) {
        const e_animation *a = &ch->anims[anim];
        uint32_t dur = e_anim_ms(a->duration);
        t_ms = e_anim_ms(time);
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
    return (uint16_t)(frame * nstored + d);
}
