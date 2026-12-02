/*
 * g_save.c - saving and loading the demo game (g_save.h).
 */
#include "game.h"
#include "e_ui.h"
#include "data.h"

#include <string.h>

/* What is asked for the end of the frame. */
enum { G_SV_NOTHING = 0, G_SV_SAVE = 1, G_SV_LOAD = 2 };

static struct {
    uint8_t asked;
    int8_t  exists;   /* -1: not known yet */
} g_sv;

/* The game's part: the player. Fixed size, native byte order. */
typedef struct g_sv_player {
    e_fx     pos[3];      /* its feet, or its car's floor */
    e_fx     snap[3];     /* the place of the gamestates' snapshot */
    e_angle  yaw;
    e_angle  snap_yaw;
    uint16_t scene;
    uint8_t  health;
    uint8_t  snap_scene;
    g_arms   arms;
} g_sv_player;

/* ------------------------------------------------------------------------- */
/* The game's part                                                           */
/* ------------------------------------------------------------------------- */

static uint32_t g_sv_size(e_engine *e)
{
    (void)e;
    return (uint32_t)sizeof(g_sv_player);
}

static void g_sv_write(e_engine *e, uint8_t *out)
{
    const e_actor *p = g_player();
    const e_body *b = &p->body;
    g_sv_player s;
    int scene;
    memset(&s, 0, sizeof(s));
    if (p->flags & E_ACTOR_IN_VEHICLE) b = &e_vehicle_get(e, p->vehicle)->body;
    s.pos[0] = b->x;
    s.pos[1] = b->y;
    s.pos[2] = b->z;
    s.yaw = p->heading;
    s.scene = e_engine_world(e)->data->scene;
    s.health = p->health;
    s.arms = *g_weapon_arms(g_player_index());
    s.arms.fire_cd = 0;
    g_logic_snapshot(&s.snap[0], &s.snap_yaw, &scene);
    s.snap_scene = (uint8_t)scene;
    memcpy(out, &s, sizeof(s));
}

/* Whether a saved player can be taken in this data. */
static int g_sv_valid(e_engine *e, const g_sv_player *s)
{
    const e_game_data *d = e_engine_world(e)->data;
    int w;
    if (d->scenes != NULL ? s->scene >= d->nscenes : s->scene != d->scene) return 0;
    if (s->health == 0 || s->arms.weapon > g_weapon_count()) return 0;
    for (w = 1; w <= G_MAX_WEAPONS; w++) {
        const g_weapon_def *def = g_weapon_get_def(w);
        if (s->arms.ammo[w - 1] > (def != NULL ? def->max_ammo : 0)) return 0;
    }
    return 1;
}

static int g_sv_read(e_engine *e, const uint8_t *in, uint32_t len, int apply)
{
    const e_game_data *d = e_engine_world(e)->data;
    g_sv_player s;
    e_actor *p;
    if (len != sizeof(s)) return 0;
    memcpy(&s, in, sizeof(s));
    if (!g_sv_valid(e, &s)) return 0;
    if (!apply) return 1;
    /* The scene as a scene change enters it, the logic being the saved one. */
    if (d->scenes != NULL) {
        if (!g_scene_switch(e, s.scene, 0)) return 0;
    } else {
        e_logic_scene_entered(e);
    }
    g_police_reset();
    p = g_player();
    if (p->flags & E_ACTOR_DEAD) e_actor_revive(e, g_player_index());
    p->health = s.health;
    *g_weapon_arms(g_player_index()) = s.arms;
    g_place(e, s.pos[0], s.pos[2], s.yaw);
    g_logic_loaded(s.snap, s.snap_yaw, s.snap_scene);
    return 1;
}

static const e_save_part g_sv_part = { E_SAVE_TAG('G', 'A', 'M', 'E'), g_sv_size, g_sv_write,
                                       g_sv_read };

static const e_save_part *const g_sv_parts[] = { &e_logic_save_part, &e_ui_save_part,
                                                 &g_sv_part };

const e_save_config g_save_config = { g_sv_parts, 3, DATA_HASH };

/* ------------------------------------------------------------------------- */
/* Frame                                                                     */
/* ------------------------------------------------------------------------- */

void g_save_reset(void)
{
    g_sv.asked = G_SV_NOTHING;
    g_sv.exists = -1;
}

void g_save_ask(int load)
{
    g_sv.asked = (uint8_t)(load ? G_SV_LOAD : G_SV_SAVE);
}

int g_save_exists(void)
{
    return g_sv.exists;
}

void g_save_update(e_engine *e)
{
    int asked = g_sv.asked;
    g_sv.asked = G_SV_NOTHING;
    if (asked == G_SV_SAVE) {
        int ok = !(g_player()->flags & E_ACTOR_DEAD) &&
                 e_save_write(e, &g_save_config) == E_SAVE_OK;
        e_logic_fire(e, 0, ok ? DATA_OUT_ON_GAME_SAVED : DATA_OUT_ON_SAVE_FAILED, 0, -1);
        g_sv.exists = -1;
    } else if (asked == G_SV_LOAD) {
        int ok = e_save_load(e, &g_save_config) == E_SAVE_OK;
        e_logic_fire(e, 0, ok ? DATA_OUT_ON_GAME_LOADED : DATA_OUT_ON_LOAD_FAILED, 0, -1);
    }
    if (g_sv.exists < 0) g_sv.exists = (int8_t)(e_save_check(e, &g_save_config) == E_SAVE_OK);
}
