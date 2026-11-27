/*
 * g_character.c - the generic character (task T11): the pool, spawning and
 * removing, the movement shared by every controller (moved here from the T8
 * player code of game.c, unchanged), the player controller and the drawing.
 *
 * Same rules as src/: C99, fixed point only (no float), no heap allocation.
 * File-local names use the g_ch_ prefix (see game.h).
 */
#include "game.h"
#include "data.h"

#include <string.h>

static g_character g_ch_pool[G_MAX_CHARACTERS];

/* ------------------------------------------------------------------------- */
/* Pool                                                                      */
/* ------------------------------------------------------------------------- */

void g_characters_reset(void)
{
    int i;
    memset(g_ch_pool, 0, sizeof(g_ch_pool));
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
        if ((ch->flags & (G_CHAR_ACTIVE | G_CHAR_IN_VEHICLE)) == G_CHAR_ACTIVE) {
            e_draw_prefab(e, ch->prefab, e_v3(ch->body.x, ch->body.y, ch->body.z),
                          ch->heading);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Health and death (M6 contract: the minimal rules; T16 completes them)     */
/* ------------------------------------------------------------------------- */

int g_character_damage(e_engine *e, int victim, int amount, int attacker)
{
    g_character *ch = g_character_get(victim);
    if (!g_character_alive(ch) || amount <= 0) {
        return 0;
    }
    ch->last_attacker = (int8_t)attacker;
    if (amount >= ch->health) {
        g_character_kill(e, victim, attacker);
        return 1;
    }
    ch->health = (uint8_t)(ch->health - amount);
    return 0;
}

void g_character_kill(e_engine *e, int victim, int attacker)
{
    g_character *ch = g_character_get(victim);
    (void)e;
    if (!g_character_alive(ch)) {
        return;
    }
    ch->flags = (uint8_t)(ch->flags | G_CHAR_DEAD);
    ch->health = 0;
    ch->last_attacker = (int8_t)attacker;
    ch->speed = 0;
    ch->dead_time = 0;
    memset(&ch->intent, 0, sizeof(ch->intent));
}
