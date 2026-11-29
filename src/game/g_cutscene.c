/*
 * g_cutscene.c - the demo game's side of the cutscenes (g_cutscene.h): freeze
 * the world, draw what stays visible, hand the events to the game and put the
 * player back. The engine does the rest (e_cutscene_step).
 */
#include "game.h"
#include "data.h"

#include <string.h>

/* The cutscene on screen (DATA_CUTSCENE_*). */
static int16_t g_cut_id;
/* g_cutscene_set_intro. */
static uint8_t g_cut_no_intro;

/* ------------------------------------------------------------------------- */
/* The game's reactions: edit these                                          */
/* ------------------------------------------------------------------------- */

/* An event of the running cutscene (or one left when it ended): `event` is a
 * DATA_EVENT_<NAME>. Guard each name with #ifdef: a project only defines the
 * events of its own cutscenes. */
static void g_cut_on_event(e_engine *e, int event)
{
    (void)e;
    (void)event;
#ifdef DATA_EVENT_GIVE_AMMO
    if (event == DATA_EVENT_GIVE_AMMO) {
        g_weapon_give(g_player(), G_WPN_PISTOL, 10);
    }
#endif
}

/* Cutscene `id` is over and the world is back: the place to chain another one
 * (g_cutscene_play) or to start a mission. */
static void g_cut_on_end(e_engine *e, int id)
{
    (void)e;
    (void)id;
}

/* ------------------------------------------------------------------------- */
/* Playing                                                                   */
/* ------------------------------------------------------------------------- */

/* What stays on screen besides the cutscene's actors. */
static void g_cut_draw_world(e_engine *e)
{
    g_characters_draw(e);
    g_vehicle_draw(e);
}

void g_cutscene_set_intro(int enabled)
{
    g_cut_no_intro = (uint8_t)!enabled;
}

void g_cutscene_intro(e_engine *e)
{
#ifdef DATA_INTRO_CUTSCENE
    if (!g_cut_no_intro) (void)g_cutscene_play(e, DATA_INTRO_CUTSCENE);
#else
    (void)e;
#endif
}

int g_cutscene_play(e_engine *e, int id)
{
    g_state *s = g_get_state();
    g_character *p = g_player();

    if ((p->flags & G_CHAR_DEAD) || !e_cutscene_play(e, id)) return 0;
    g_cut_id = (int16_t)id;
    s->cutscene = 1;
    s->debug = 0;
    if (p->flags & G_CHAR_IN_VEHICLE) g_vehicle_exit(e, p->vehicle);
    memset(&p->intent, 0, sizeof(p->intent));
    p->speed = 0;
    g_ai_clear(e);
    g_weapons_reset(); /* the impact markers */
    return 1;
}

int g_cutscene_update(e_engine *e, e_input *in, e_fx dt)
{
    g_state *s = g_get_state();
    g_character *p;
    e_vec3 pos;
    e_angle yaw;
    int running, event;

    if (!s->cutscene) return 0;
    running = e_cutscene_step(e, in, dt);
    if (!running && e_cutscene_player(e, &pos, &yaw)) {
        p = g_player();
        g_character_place(e, p, pos.x, pos.z, yaw);
        p->body.y = pos.y;
    }
    while ((event = e_cutscene_event(e)) >= 0) g_cut_on_event(e, event);
    if (running) {
        g_cut_draw_world(e);
        return 1;
    }

    s->cutscene = 0;
    s->cam_snap = 1;
    s->cam_orbit = 0;
    in->held &= ~(uint32_t)(E_CUTSCENE_BTN_NEXT | E_CUTSCENE_BTN_SKIP);
    in->pressed &= ~(uint32_t)(E_CUTSCENE_BTN_NEXT | E_CUTSCENE_BTN_SKIP);
    g_cut_on_end(e, g_cut_id);
    if (s->cutscene) {
        /* Another one was chained: show its first frame. */
        (void)e_cutscene_step(e, NULL, 0);
        g_cut_draw_world(e);
        return 1;
    }
    return 0;
}
