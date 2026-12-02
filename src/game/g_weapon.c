/*
 * g_weapon.c - weapons: the pool `weapon` of the data, hitscan with a soft auto-aim,
 * impact markers and the weapon drawn in hand. See g_weapon.h for the model.
 *
 * Cost (per shot): one pass over the characters with integer maths only (a box
 * reject, a squared distance, and a cone test by cross and dot products against
 * sin / cos of the cone: no division, no square root, no atan2 per candidate),
 * then at most G_WPN_LOS_TRIES calls of e_world_raycast on the nearest
 * candidates, or one raycast for a straight shot. The two divisions of
 * e_vec2_normalize are paid once per hit, for the impact marker.
 *
 * RAM: the arms (G_MAX_CHARACTERS x (2 + 2 x G_MAX_WEAPONS) bytes), the impact ring
 * (G_WPN_MAX_IMPACTS x 16 bytes) and a 16-bit tick accumulator.
 *
 * Data: the pool `weapon` (DATA_POOL_WEAPON in data.h) and the profiles it names
 * (DATA_WEAPON_PROFILE_*), the role `impact` (DATA_OBJECT_IMPACT) for a profile
 * without one. A pool without weapons still builds: nobody can hold one.
 */
#include "game.h"
#include "data.h"

#include <string.h>

/* ------------------------------------------------------------------------- */
/* Tuning                                                                    */
/* ------------------------------------------------------------------------- */

/*
 * The weapons, in the order of the pool: weapon w is g_wpn_defs[w - 1]. Rates:
 * 64 / period shots per second. The demo's ranges stay within the draw
 * distance (26 m), so nothing is hit unseen.
 */
#define G_WPN_(PROFILE, field) DATA_WEAPON_PROFILE_##PROFILE##_##field
#define G_WPN_DEF(OBJECT, prefab_id, PROFILE)                                \
    {                                                                        \
        .damage = G_WPN_(PROFILE, DAMAGE),                                   \
        .period = G_WPN_(PROFILE, PERIOD),                                   \
        .max_ammo = G_WPN_(PROFILE, MAX_AMMO),                               \
        .range = G_WPN_(PROFILE, RANGE),                                     \
        .aim_cone = (e_angle)G_WPN_(PROFILE, AIM_CONE),                      \
        .prefab = (prefab_id),                                               \
        .impact = G_WPN_(PROFILE, IMPACT) != E_NO_PREFAB                     \
                      ? G_WPN_(PROFILE, IMPACT)                              \
                      : DATA_OBJECT_IMPACT,                                  \
        .text = G_WPN_(PROFILE, TEXT),                                       \
    },

#if DATA_POOL_WEAPON_COUNT > 0
static const g_weapon_def g_wpn_defs[DATA_POOL_WEAPON_COUNT] = {
    DATA_POOL_WEAPON(G_WPN_DEF)
};
#endif
E_STATIC_ASSERT(DATA_POOL_WEAPON_COUNT <= G_MAX_WEAPONS, at_most_G_MAX_WEAPONS_weapons);

/* How many of the nearest candidates in the cone get a line-of-sight
 * raycast per shot: the nearest one, then the next if a wall hides it. */
#define G_WPN_LOS_TRIES 2

/* A wall impact is drawn this far in front of the wall (towards the
 * shooter), so that the marker is not buried in it. */
#define G_WPN_WALL_GAP E_FX_FRAC(1, 10)

/* A character impact is drawn this far from the target's centre towards the
 * shooter: on the surface of its chest rather than inside its body box. */
#define G_WPN_BODY_GAP G_CHAR_HALF_W

/* The weapon in hand, relative to the character's feet and heading. */
#define G_WPN_HAND_RIGHT   E_FX_FRAC(3, 10)   /* 0.3 m to the right */
#define G_WPN_HAND_FORWARD E_FX_FRAC(1, 4)    /* 0.25 m forward */

/* The weapon prefabs drawn per frame at most: game.c budgets 4 dynamic
 * objects for them in E_MAX_DYNAMIC (the player's is drawn first). */
#define G_WPN_MAX_DRAWN 4

/* fx seconds -> G_WPN_TICK_HZ ticks: dt >> G_WPN_TICK_SHIFT. */
#define G_WPN_TICK_SHIFT 10
E_STATIC_ASSERT((1 << (E_FX_SHIFT - G_WPN_TICK_SHIFT)) == G_WPN_TICK_HZ, g_wpn_tick_shift);

/* G_WPN_IMPACT_TIME in ticks (stored in a uint8_t). */
#define G_WPN_IMPACT_TICKS ((uint8_t)(G_WPN_IMPACT_TIME >> G_WPN_TICK_SHIFT))
E_STATIC_ASSERT((G_WPN_IMPACT_TIME >> G_WPN_TICK_SHIFT) > 0 &&
                (G_WPN_IMPACT_TIME >> G_WPN_TICK_SHIFT) <= 255, g_wpn_impact_ticks);

/* ------------------------------------------------------------------------- */
/* State                                                                     */
/* ------------------------------------------------------------------------- */

/* One impact marker: where, what, and the ticks it stays (0 = free slot). */
typedef struct g_wpn_impact {
    e_vec3   pos;
    uint16_t prefab;
    uint8_t  ttl;
    uint8_t  pad;
} g_wpn_impact;

static g_arms       g_wpn_arms[G_MAX_CHARACTERS];   /* by actor slot */
static g_wpn_impact g_wpn_impacts[G_WPN_MAX_IMPACTS];
static uint8_t      g_wpn_next_impact;   /* ring slot of the next marker */
static uint16_t     g_wpn_tick_acc;      /* dt left over below one tick, fx */

/* ------------------------------------------------------------------------- */
/* Bookkeeping                                                               */
/* ------------------------------------------------------------------------- */

int g_weapon_count(void)
{
    return DATA_POOL_WEAPON_COUNT;
}

const g_weapon_def *g_weapon_get_def(int w)
{
#if DATA_POOL_WEAPON_COUNT > 0
    return (w > G_WPN_NONE && w <= DATA_POOL_WEAPON_COUNT) ? &g_wpn_defs[w - 1] : NULL;
#else
    (void)w;
    return NULL;
#endif
}

int g_weapon_of_prefab(uint16_t prefab)
{
    int w;
    for (w = 1; prefab != E_NO_PREFAB && w <= DATA_POOL_WEAPON_COUNT; w++) {
        if (g_weapon_get_def(w)->prefab == prefab) return w;
    }
    return G_WPN_NONE;
}

void g_weapons_reset(void)
{
    memset(g_wpn_impacts, 0, sizeof(g_wpn_impacts));
    g_wpn_next_impact = 0;
    g_wpn_tick_acc = 0;
}

g_arms *g_weapon_arms(int actor)
{
    return (actor >= 0 && actor < G_MAX_CHARACTERS) ? &g_wpn_arms[actor] : NULL;
}

void g_weapon_on_event(e_engine *e, const e_play_event *ev)
{
    g_arms *a = g_weapon_arms(ev->actor);
    if (a == NULL) {
        return;
    }
    if (ev->kind == E_PLAY_ACTOR_SPAWNED) {
        memset(a, 0, sizeof(*a));
    } else if (ev->kind == E_PLAY_ACTOR_REVIVED) {
        a->fire_cd = 0;
    } else if (ev->kind == E_PLAY_ENTITY_SPAWNED) {
        g_weapon_give(ev->actor, (int)e_logic_key(e, ev->value, DATA_KEY_NPC_SPAWNER_WEAPON),
                      (int)e_logic_key(e, ev->value, DATA_KEY_NPC_SPAWNER_AMMO));
    } else if (ev->kind == E_PLAY_PICKUP_TAKEN) {
        g_weapon_give(ev->actor, (int)e_logic_key(e, ev->value, DATA_KEY_ITEM_PICKUP_WEAPON),
                      (int)e_logic_key(e, ev->value, DATA_KEY_ITEM_PICKUP_AMMO));
    }
}

e_fx g_weapon_reach(e_engine *e, int actor)
{
    const g_arms *a = g_weapon_arms(actor);
    const g_weapon_def *d = a != NULL ? g_weapon_get_def(a->weapon) : NULL;
    (void)e;
    return d != NULL && a->ammo[a->weapon - 1] > 0 ? d->range : 0;
}

/* The character an attacker of the AI fights, or -1 for anyone else. */
static int g_wpn_foe(e_engine *e, int actor)
{
    return e_actor_get(e, actor)->ctrl == E_CTRL_AI &&
                   e_ai_order_kind(e, actor) == E_AI_ORDER_ATTACK
               ? e_ai_order_target(e, actor)
               : -1;
}

void g_weapon_give(int actor, int w, int rounds)
{
    const g_weapon_def *d = g_weapon_get_def(w);
    g_arms *a = g_weapon_arms(actor);
    uint32_t n;
    if (a == NULL || d == NULL || rounds <= 0) {
        return;
    }
    n = (uint32_t)a->ammo[w - 1] + (uint32_t)rounds;
    a->ammo[w - 1] = (uint16_t)(n > d->max_ammo ? d->max_ammo : n);
    if (a->weapon == G_WPN_NONE) {
        a->weapon = (uint8_t)w;
    }
}

void g_weapon_next(int actor)
{
    g_arms *a = g_weapon_arms(actor);
    int i, w;
    if (a == NULL) {
        return;
    }
    w = a->weapon;
    for (i = 0; i <= DATA_POOL_WEAPON_COUNT; i++) {
        w = (w + 1) % (DATA_POOL_WEAPON_COUNT + 1);
        if (w == G_WPN_NONE || a->ammo[w - 1] > 0) {
            break;
        }
    }
    a->weapon = (uint8_t)w;
}

void g_weapon_select(int actor, int w)
{
    g_arms *a = g_weapon_arms(actor);
    if (a == NULL || w < 0 || w > DATA_POOL_WEAPON_COUNT) {
        return;
    }
    if (w == G_WPN_NONE || a->ammo[w - 1] > 0) {
        a->weapon = (uint8_t)w;
    }
}

/* ------------------------------------------------------------------------- */
/* Shots                                                                     */
/* ------------------------------------------------------------------------- */

/* Leaves an impact marker of weapon d at p, replacing the oldest when the ring
 * is full. */
static void g_wpn_add_impact(const g_weapon_def *d, e_vec3 p)
{
    g_wpn_impact *m = &g_wpn_impacts[g_wpn_next_impact];
    m->pos = p;
    m->prefab = d->impact;
    m->ttl = G_WPN_IMPACT_TICKS;
    g_wpn_next_impact = (uint8_t)((g_wpn_next_impact + 1u) % G_WPN_MAX_IMPACTS);
}

/* The chest of a character: G_WPN_MUZZLE_Y above its feet, the point the
 * shots leave from and aim at. */
static e_vec3 g_wpn_chest(const e_actor *ch)
{
    return e_v3(ch->body.x, ch->body.y + G_WPN_MUZZLE_Y, ch->body.z);
}

/*
 * The auto-aim target of character `shooter` (index si) for weapon d, or -1:
 * the nearest living character on foot within d->range whose bearing is
 * within d->aim_cone of the heading, and that the grid does not hide from
 * the muzzle (only `foe` with foe >= 0). One pass keeps the two nearest candidates, then at most
 * G_WPN_LOS_TRIES raycasts.
 */
static int g_wpn_find_target(e_engine *e, int si, const e_actor *shooter,
                             const g_weapon_def *d, int foe)
{
    const e_world *w = e_engine_world(e);
    e_vec3 f3 = e_yaw_forward(shooter->heading);
    int64_t fx = f3.x, fz = f3.z;
    int64_t cs = e_cos(d->aim_cone), sn = e_sin(d->aim_cone);
    int64_t r2 = (int64_t)d->range * d->range;
    int64_t best_d2[G_WPN_LOS_TRIES];
    int best[G_WPN_LOS_TRIES];
    e_vec3 muzzle = g_wpn_chest(shooter);
    int i, k;

    for (k = 0; k < G_WPN_LOS_TRIES; k++) {
        best[k] = -1;
        best_d2[k] = r2 + 1;
    }
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        const e_actor *t = e_actor_get(e, i);
        e_fx dx, dz;
        int64_t d2, dot, cross;
        if (i == si || (foe >= 0 && i != foe) || !e_actor_alive(t) || (t->flags & E_ACTOR_IN_VEHICLE)) {
            continue;
        }
        dx = t->body.x - shooter->body.x;
        dz = t->body.z - shooter->body.z;
        if (dx > d->range || dx < -d->range || dz > d->range || dz < -d->range) {
            continue;       /* also keeps the products below in range */
        }
        d2 = (int64_t)dx * dx + (int64_t)dz * dz;
        if (d2 > r2 || d2 >= best_d2[G_WPN_LOS_TRIES - 1]) {
            continue;
        }
        /* In the cone: in front, and |sin(bearing)| / cos(bearing) <= tan(cone),
         * as |cross| * cos(cone) <= dot * sin(cone). |dx|, |dz| <= 26 m
         * (2^21 fx) and |f| <= 2^16, so the products stay below 2^54. */
        dot = (int64_t)dx * fx + (int64_t)dz * fz;
        cross = (int64_t)dx * fz - (int64_t)dz * fx;
        if (dot <= 0) {
            continue;
        }
        if (cross < 0) {
            cross = -cross;
        }
        if (cross * cs > dot * sn) {
            continue;
        }
        /* Insert into the sorted list of the nearest candidates. */
        for (k = G_WPN_LOS_TRIES - 1; k > 0 && d2 < best_d2[k - 1]; k--) {
            best_d2[k] = best_d2[k - 1];
            best[k] = best[k - 1];
        }
        best_d2[k] = d2;
        best[k] = i;
    }
    for (k = 0; k < G_WPN_LOS_TRIES && best[k] >= 0; k++) {
        if (!e_world_raycast(w, muzzle, g_wpn_chest(e_actor_get(e, best[k])), NULL)) {
            return best[k];
        }
    }
    return -1;
}

int g_weapon_fire(e_engine *e, int shooter)
{
    const e_actor *ch = e_actor_get(e, shooter);
    g_arms *arms = g_weapon_arms(shooter);
    const g_weapon_def *d;
    e_vec3 muzzle;
    int target, foe;

    if (!e_actor_alive(ch) || (ch->flags & E_ACTOR_IN_VEHICLE)) {
        return -2;
    }
    d = g_weapon_get_def(arms->weapon);
    if (d == NULL || arms->ammo[arms->weapon - 1] == 0) {
        return -2;
    }
    arms->ammo[arms->weapon - 1]--;
    muzzle = g_wpn_chest(ch);
    e_ai_alert(e, ch->body.x, ch->body.z, G_WPN_ALARM_RADIUS);

    if (shooter == g_player_index()) g_police_crime(G_CRIME_SHOT);
    foe = g_wpn_foe(e, shooter);
    target = g_wpn_find_target(e, shooter, ch, d, foe);
    if (target >= 0) {
        const e_actor *t = e_actor_get(e, target);
        /* The marker on the target's chest, on the shooter's side. */
        e_vec2 dir = e_vec2_normalize(e_v2(ch->body.x - t->body.x, ch->body.z - t->body.z));
        e_vec3 p = g_wpn_chest(t);
        p.x += e_fxmul(dir.x, G_WPN_BODY_GAP);
        p.z += e_fxmul(dir.y, G_WPN_BODY_GAP);
        g_wpn_add_impact(d, p);
        (void)e_actor_damage(e, target, foe >= 0 ? d->damage / G_WPN_NPC_DAMAGE : d->damage,
                             shooter);
        return target;
    } else {
        /* Straight shot along the heading, to the first wall or the range. */
        e_vec3 f = e_yaw_forward(ch->heading);
        e_vec3 end = e_v3(muzzle.x + e_fxmul(f.x, d->range), muzzle.y,
                          muzzle.z + e_fxmul(f.z, d->range));
        e_fx t;
        if (e_world_raycast(e_engine_world(e), muzzle, end, &t)) {
            e_fx dist = e_fxmax(e_fxmul(d->range, t) - G_WPN_WALL_GAP, 0);
            g_wpn_add_impact(d, e_v3(muzzle.x + e_fxmul(f.x, dist), muzzle.y,
                                  muzzle.z + e_fxmul(f.z, dist)));
        }
        return -1;
    }
}

int g_weapon_impact(int i, e_vec3 *pos)
{
    if (i < 0 || i >= G_WPN_MAX_IMPACTS || g_wpn_impacts[i].ttl == 0) {
        return 0;
    }
    if (pos != NULL) {
        *pos = g_wpn_impacts[i].pos;
    }
    return 1;
}

void g_weapon_update(e_engine *e, e_fx dt)
{
    uint32_t acc;
    int ticks, i;

    /* Whole ticks of this frame; the remainder carries to the next one, so
     * the rates are exact on average at any frame rate. */
    acc = (uint32_t)g_wpn_tick_acc + (uint32_t)(dt > 0 ? dt : 0);
    ticks = (int)(acc >> G_WPN_TICK_SHIFT);
    g_wpn_tick_acc = (uint16_t)(acc & ((1u << G_WPN_TICK_SHIFT) - 1u));
    if (ticks > 255) {
        ticks = 255;
    }

    /* Age the markers first: a shot of this frame stays for its full time. */
    for (i = 0; i < G_WPN_MAX_IMPACTS; i++) {
        g_wpn_impact *m = &g_wpn_impacts[i];
        m->ttl = (uint8_t)(m->ttl > ticks ? m->ttl - ticks : 0);
    }

    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        const e_actor *ch = e_actor_get(e, i);
        g_arms *arms = &g_wpn_arms[i];
        const g_weapon_def *d;
        int over, period;
        if (!e_actor_alive(ch) || (ch->flags & E_ACTOR_IN_VEHICLE)) {
            continue;
        }
        if (arms->fire_cd > ticks) {
            arms->fire_cd = (uint8_t)(arms->fire_cd - ticks);
            continue;
        }
        /* Ready. When the cooldown ran out during this frame, the ticks past
         * its end count towards the next one, so that the rate is exact on
         * average at any frame rate (at most one shot per frame). A
         * character that was already ready shoots now, with no credit. */
        over = arms->fire_cd > 0 ? ticks - arms->fire_cd : 0;
        arms->fire_cd = 0;
        if (!(ch->intent.buttons & G_INTENT_FIRE)) {
            continue;
        }
        d = g_weapon_get_def(arms->weapon);
        if (d == NULL || g_weapon_fire(e, i) == -2) {
            continue;
        }
        period = g_wpn_foe(e, i) >= 0 ? d->period * G_WPN_NPC_PERIOD : d->period;
        arms->fire_cd = (uint8_t)(period > over ? period - over : 1);
    }
}

/* ------------------------------------------------------------------------- */
/* Drawing                                                                   */
/* ------------------------------------------------------------------------- */

e_vec3 g_weapon_hand_pos(const e_actor *ch)
{
    /* forward = (-sin h, -cos h), right = forward turned a quarter clockwise
     * seen from above = (cos h, -sin h) (heading 0: forward -Z, right +X;
     * heading 90 deg: forward -X, right -Z). */
    e_fx s = e_sin(ch->heading), c = e_cos(ch->heading);
    return e_v3(ch->body.x + e_fxmul(c, G_WPN_HAND_RIGHT) - e_fxmul(s, G_WPN_HAND_FORWARD),
                ch->body.y + G_WPN_MUZZLE_Y,
                ch->body.z - e_fxmul(s, G_WPN_HAND_RIGHT) - e_fxmul(c, G_WPN_HAND_FORWARD));
}

/* Queues the weapon in the right hand of character `i`, if it has one it can
 * show and the data has its prefab. */
static void g_wpn_draw_in_hand(e_engine *e, int i)
{
    const e_actor *ch = e_actor_get(e, i);
    const g_weapon_def *d = g_weapon_get_def(g_weapon_arms(i)->weapon);
    if (d == NULL || d->prefab == E_NO_PREFAB || !e_actor_alive(ch) ||
        (ch->flags & E_ACTOR_IN_VEHICLE)) {
        return;
    }
    e_draw_prefab(e, d->prefab, g_weapon_hand_pos(ch), ch->heading);
}

void g_weapon_draw(e_engine *e)
{
    int i, drawn = 0;
    int player = e_actors_player(e);

    /* The player's weapon first, so it is never the one the budget drops. */
    if (e_actor_alive(e_actor_get(e, player)) && g_weapon_arms(player)->weapon != G_WPN_NONE) {
        g_wpn_draw_in_hand(e, player);
        drawn++;
    }
    for (i = 0; i < G_MAX_CHARACTERS && drawn < G_WPN_MAX_DRAWN; i++) {
        const e_actor *ch = e_actor_get(e, i);
        if (i != player && e_actor_alive(ch) && g_weapon_arms(i)->weapon != G_WPN_NONE &&
            !(ch->flags & E_ACTOR_IN_VEHICLE)) {
            g_wpn_draw_in_hand(e, i);
            drawn++;
        }
    }
    for (i = 0; i < G_WPN_MAX_IMPACTS; i++) {
        if (g_wpn_impacts[i].ttl > 0 && g_wpn_impacts[i].prefab != E_NO_PREFAB) {
            e_draw_prefab(e, g_wpn_impacts[i].prefab, g_wpn_impacts[i].pos, 0);
        }
    }
}
