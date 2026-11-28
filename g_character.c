/*
 * g_character.c - the generic character (task T11): the pool, spawning and
 * removing, the movement shared by every controller (moved here from the T8
 * player code of game.c, unchanged), the player controller and the drawing.
 *
 * Health and death (T16): g_character_damage / g_character_kill (the rules
 * are in g_character.h), g_character_revive, the dead_time clock
 * (g_characters_tick) and the corpse drawing.
 *
 * Same rules as src/: C99, fixed point only (no float), no heap allocation.
 * File-local names use the g_ch_ prefix (see game.h).
 */
#include "game.h"
#include "data.h"

#include <string.h>

static g_character g_ch_pool[G_MAX_CHARACTERS];

/* g_characters_tick's clock: e_fx seconds, wraps; only its 1/64 s ticks
 * (bits 10 and up) are used, so the fraction of a tick carries over. */
static uint32_t g_ch_clock;

/* ------------------------------------------------------------------------- */
/* Pool                                                                      */
/* ------------------------------------------------------------------------- */

void g_characters_reset(void)
{
    int i;
    memset(g_ch_pool, 0, sizeof(g_ch_pool));
    g_ch_clock = 0;
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        g_ch_pool[i].vehicle = -1;
    }
}

g_character *g_character_get(int index)
{
    if (index < 0 || index >= G_MAX_CHARACTERS) {
        return NULL;
    }
    return &g_ch_pool[index];
}

int g_character_index(const g_character *ch)
{
    E_ASSERT(ch >= g_ch_pool && ch < g_ch_pool + G_MAX_CHARACTERS);
    return (int)(ch - g_ch_pool);
}

int g_character_count(void)
{
    int i, n = 0;
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        n += (g_ch_pool[i].flags & G_CHAR_ACTIVE) != 0;
    }
    return n;
}

int g_character_can_despawn(const g_character *ch)
{
    return (ch->flags & (G_CHAR_ACTIVE | G_CHAR_PERSISTENT)) == G_CHAR_ACTIVE &&
           ch->ctrl != G_CTRL_PLAYER;
}

int g_character_spawn(e_engine *e, e_fx x, e_fx z, e_angle heading, uint8_t ctrl,
                      uint8_t flags)
{
    int i;
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        g_character *ch = &g_ch_pool[i];
        if (ch->flags & G_CHAR_ACTIVE) {
            continue;
        }
        memset(ch, 0, sizeof(*ch));
        if (ctrl == G_CTRL_PLAYER) {
            ctrl = G_CTRL_NONE;  /* g_set_player hands out the controls */
        }
        ch->flags = (uint8_t)(flags | G_CHAR_ACTIVE);
        ch->ctrl = ctrl;
        ch->default_ctrl = ctrl;
        ch->vehicle = -1;
        ch->prefab = DATA_PREFAB_PLAYER;
        ch->health = G_CHAR_MAX_HEALTH;
        ch->last_attacker = -1;
        g_character_place(e, ch, x, z, heading);
        return i;
    }
    return -1;
}

int g_character_remove(int index)
{
    g_character *ch = g_character_get(index);
    if (ch == NULL || !(ch->flags & G_CHAR_ACTIVE) || ch->ctrl == G_CTRL_PLAYER) {
        return 0;
    }
    if (ch->flags & G_CHAR_IN_VEHICLE) {
        g_vehicle *v = g_vehicle_get(ch->vehicle);
        if (v != NULL && v->driver == index) {
            v->driver = -1;
        }
    }
    memset(ch, 0, sizeof(*ch));
    ch->vehicle = -1;
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Movement                                                                  */
/* ------------------------------------------------------------------------- */

void g_character_place(e_engine *e, g_character *ch, e_fx x, e_fx z, e_angle heading)
{
    const e_world *w = e_engine_world(e);
    const e_fx r = G_CHAR_HALF_W;

    /* A footprint that straddles a wall would stand on top of it (the floor
     * under a box is its highest cell): keep it inside the cell of its centre
     * instead, against the wall. Cells are 2 m, the footprint 0.5 m. */
    if (e_world_floor_under(w, x, z, r) > e_world_height_at(w, x, z) + E_STEP_MAX) {
        e_fx cell_x0 = x & ~(E_CELL_SIZE - 1);
        e_fx cell_z0 = z & ~(E_CELL_SIZE - 1);
        x = g_clamp(x, cell_x0 + r, cell_x0 + E_CELL_SIZE - r);
        z = g_clamp(z, cell_z0 + r, cell_z0 + E_CELL_SIZE - r);
    }
    ch->body.x = x;
    ch->body.z = z;
    ch->body.half_w = r;
    ch->body.height = G_CHAR_HEIGHT;
    ch->body.y = e_world_floor_under(w, x, z, r);
    ch->body.vy = 0;
    ch->body.on_ground = 1;
    ch->heading = heading;
    ch->speed = 0;
}

void g_character_step(e_engine *e, g_character *ch, const g_intent *in, e_fx dt)
{
    const e_world *w = e_engine_world(e);
    e_fx move = g_clamp(in->move, -E_FX_ONE, E_FX_ONE);
    e_fx turn = g_clamp(in->turn, -E_FX_ONE, E_FX_ONE);
    e_vec3 f;

    E_ASSERT(!(ch->flags & G_CHAR_IN_VEHICLE));
    ch->anim_time += dt;
    if (ch->anim_time >= G_CHAR_ANIM_WRAP) ch->anim_time -= G_CHAR_ANIM_WRAP;

    /* Turning works in the air too; it does not change the momentum. The
     * step is scaled after the rate * dt product, so turn = +-1 gives exactly
     * +-step (the T8 player's rounding). */
    ch->heading = (e_angle)(ch->heading +
        (e_angle)e_fxmul(turn, g_angle_step(G_TURN_RATE, dt)));

    if (ch->body.on_ground) {
        e_fx want = e_fxmul(move, G_WALK_SPEED);
        e_fx step = e_fxmul(G_ACCEL, dt);
        if (in->buttons & G_INTENT_RUN) {
            want = e_fxmul(want, G_RUN_FACTOR);
        }
        if (ch->speed < want) {
            ch->speed = e_fxmin(ch->speed + step, want);
        } else {
            ch->speed = e_fxmax(ch->speed - step, want);
        }
        if (in->buttons & G_INTENT_JUMP) {
            ch->body.vy = G_JUMP_SPEED;
        }
    }

    f = e_yaw_forward(ch->heading);
    e_world_move_box(w, &ch->body, e_fxmul(e_fxmul(f.x, ch->speed), dt),
                     e_fxmul(e_fxmul(f.z, ch->speed), dt), dt);
}

/* ------------------------------------------------------------------------- */
/* Player controller                                                         */
/* ------------------------------------------------------------------------- */

/* -E_FX_ONE, 0 or E_FX_ONE from a pair of held buttons. */
static e_fx g_ch_axis(const e_input *in, uint32_t plus, uint32_t minus)
{
    return (((in->held & plus) != 0) - ((in->held & minus) != 0)) * E_FX_ONE;
}

g_intent g_intent_from_input(const e_input *in)
{
    g_intent it;
    memset(&it, 0, sizeof(it));
    it.move = g_ch_axis(in, E_BTN_UP, E_BTN_DOWN);
    it.turn = g_ch_axis(in, E_BTN_LEFT, E_BTN_RIGHT);
    if (in->held & E_BTN_A) {
        it.buttons |= G_INTENT_RUN;
    }
    if (in->pressed & E_BTN_B) {
        it.buttons |= G_INTENT_JUMP;
    }
    if (in->pressed & G_BTN_USE) {
        it.buttons |= G_INTENT_USE;
    }
    if (in->held & G_BTN_FIRE) {
        it.buttons |= G_INTENT_FIRE;
    }
    if (in->pressed & G_BTN_NEXT_WEAPON) {
        it.buttons |= G_INTENT_NEXT_WEAPON;
    }
    return it;
}

/* ------------------------------------------------------------------------- */
/* Drawing                                                                   */
/* ------------------------------------------------------------------------- */

void g_characters_draw(e_engine *e)
{
    int i;
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        const g_character *ch = &g_ch_pool[i];
        if ((ch->flags & (G_CHAR_ACTIVE | G_CHAR_IN_VEHICLE)) != G_CHAR_ACTIVE) {
            continue;
        }
        /* A cutscene's `player` actor stands in for the player. */
        if (g_get_state()->cutscene && i == g_get_state()->player &&
            e_cutscene_player(e, NULL, NULL)) {
            continue;
        }
        if (ch->flags & G_CHAR_DEAD) {
            /* The corpse prefab's pivot is at its feet end, the head towards
             * -Z (forward at heading 0): it lies head first along the
             * heading. */
            e_draw_prefab(e, (uint16_t)DATA_PREFAB_CORPSE,
                          e_v3(ch->body.x, ch->body.y, ch->body.z), ch->heading);
        } else {
            /* A limbed character idles, walks or runs with its speed; any
             * other prefab is drawn whole. */
            e_fx v = e_fxabs(ch->speed);
            const char *name = v >= G_CHAR_ANIM_RUN    ? "run"
                               : v >= G_CHAR_ANIM_WALK ? "walk"
                                                       : "idle";
            int anim = e_character_anim(e_engine_world(e)->data, ch->prefab, name);
            e_draw_prefab_anim(e, ch->prefab, e_v3(ch->body.x, ch->body.y, ch->body.z),
                               ch->heading, anim, ch->anim_time);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Health and death (M6, task T16)                                           */
/* ------------------------------------------------------------------------- */

int g_character_damage(e_engine *e, int victim, int amount, int attacker)
{
    g_character *ch = g_character_get(victim);
    if (!g_character_alive(ch) || amount <= 0 || (ch->flags & G_CHAR_IN_VEHICLE)) {
        return 0;
    }
    if (attacker < -1 || attacker >= G_MAX_CHARACTERS) {
        attacker = -1;
    }
    ch->last_attacker = (int8_t)attacker;
    if (amount >= ch->health) {
        g_character_kill(e, victim, attacker);
        return 1;
    }
    ch->health = (uint8_t)(ch->health - amount);
    return 0;
}

/* 1 when a body lying from (x, z) along `heading` on floor y stays out of
 * walls: the floor under its middle and its head is at most E_STEP_MAX
 * above y. */
static int g_ch_room_to_lie(const e_world *w, e_fx x, e_fx z, e_fx y, e_angle heading)
{
    e_vec3 f = e_yaw_forward(heading);
    e_fx half = G_CHAR_CORPSE_LENGTH / 2;
    e_fx top = y + E_STEP_MAX;
    return e_world_floor_under(w, x + e_fxmul(f.x, half), z + e_fxmul(f.z, half),
                               G_CHAR_HALF_W) <= top &&
           e_world_floor_under(w, x + e_fxmul(f.x, G_CHAR_CORPSE_LENGTH),
                               z + e_fxmul(f.z, G_CHAR_CORPSE_LENGTH), G_CHAR_HALF_W) <= top;
}

/* Turns a corpse so that it lies in free space: its heading, else back,
 * left or right (kept when none is free). */
static void g_ch_lay_down(e_engine *e, g_character *ch)
{
    static const e_angle turns[4] = { 0, E_ANGLE_HALF, E_ANGLE_QUARTER, E_ANGLE_3QUARTER };
    const e_world *w = e_engine_world(e);
    int i;
    for (i = 0; i < 4; i++) {
        e_angle h = (e_angle)(ch->heading + turns[i]);
        if (g_ch_room_to_lie(w, ch->body.x, ch->body.z, ch->body.y, h)) {
            ch->heading = h;
            return;
        }
    }
}

void g_character_kill(e_engine *e, int victim, int attacker)
{
    g_character *ch = g_character_get(victim);
    if (!g_character_alive(ch)) {
        return;
    }
    if (attacker < -1 || attacker >= G_MAX_CHARACTERS) {
        attacker = -1;
    }
    if (ch->flags & G_CHAR_IN_VEHICLE) {
        /* Thrown out dead beside the car, which loses its driver. */
        g_vehicle_exit(e, ch->vehicle);
    }
    ch->flags = (uint8_t)(ch->flags | G_CHAR_DEAD);
    ch->health = 0;
    ch->last_attacker = (int8_t)attacker;
    ch->speed = 0;
    ch->dead_time = 0;
    memset(&ch->intent, 0, sizeof(ch->intent));
    g_ch_lay_down(e, ch);
    g_ai_alert(e, ch->body.x, ch->body.z, G_AI_DEATH_ALARM_RADIUS);
}

void g_character_revive(int index)
{
    g_character *ch = g_character_get(index);
    if (ch == NULL || (ch->flags & (G_CHAR_ACTIVE | G_CHAR_DEAD)) !=
                          (G_CHAR_ACTIVE | G_CHAR_DEAD)) {
        return;
    }
    ch->flags = (uint8_t)(ch->flags & ~G_CHAR_DEAD);
    ch->health = G_CHAR_MAX_HEALTH;
    ch->dead_time = 0;
    ch->last_attacker = -1;
    ch->fire_cd = 0;
    memset(&ch->intent, 0, sizeof(ch->intent));
    memset(&ch->brain, 0, sizeof(ch->brain));
}

void g_characters_tick(e_fx dt)
{
    uint32_t before = G_CHAR_DEAD_TICKS(g_ch_clock);
    uint32_t ticks;
    int i;
    g_ch_clock += (uint32_t)e_fxmax(dt, 0);
    /* Ticks passed this frame (wrap-safe on the 22-bit tick counter). */
    ticks = (G_CHAR_DEAD_TICKS(g_ch_clock) - before) & (UINT32_MAX >> (E_FX_SHIFT - 6));
    if (ticks == 0) {
        return;
    }
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        g_character *ch = &g_ch_pool[i];
        if ((ch->flags & (G_CHAR_ACTIVE | G_CHAR_DEAD)) == (G_CHAR_ACTIVE | G_CHAR_DEAD)) {
            uint32_t t = (uint32_t)ch->dead_time + ticks;
            ch->dead_time = (uint16_t)(t > UINT16_MAX ? UINT16_MAX : t);
        }
    }
}
