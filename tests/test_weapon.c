/*
 * test_weapon.c - weapons (g_weapon.c): give and next, the fire
 * rates at several frame rates, ammo, the auto-aim (nearest in the cone, not
 * outside it, beyond the range, behind a wall, dead or in a car), the pistol
 * killing in 4 hits through e_actor_damage, the impact markers, the
 * weapon in the right hand for the four headings, the X button in real
 * frames, and the cost of a shot (host timing, printed).
 *
 * Runs on the small test map (generated small/data.c) with the whole game built
 * in (game_unity.h) and the AI off (e_ai_set_enabled(e, 0)). The map (2 m
 * cells): roads at height 0 along x 28..36 (north-south) and z 28..36
 * (east-west), sidewalks at 0.25 m elsewhere, a 9.25 m building at x 8..16,
 * z 8..16.
 *
 * With data lacking the `pistol`, `rifle` and `impact` prefabs, this
 * file appends three boxes of the same sizes to a copy of the small map's
 * prefab table and defines DATA_PREFAB_PISTOL / _RIFLE / _IMPACT before the
 * game is included, so the drawing path of g_weapon.c is the one tested.
 *
 * Set E_TEST_PPM_DIR to a directory to save frames as PPM (weapon_*.ppm):
 *     E_TEST_PPM_DIR=/tmp ./build/test_weapon
 */
#include "e_test.h"
#include "e_engine.h"

#include "small/data.c"

#ifndef DATA_PREFAB_PISTOL
#define WT_LOCAL_PREFABS 1
#define DATA_PREFAB_PISTOL 9
#define DATA_PREFAB_RIFLE  10
#define DATA_PREFAB_IMPACT 11
#endif

#include "game_unity.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)

#define YAW_NORTH 0
#define YAW_WEST  E_ANGLE_QUARTER
#define YAW_SOUTH E_ANGLE_HALF
#define YAW_EAST  E_ANGLE_3QUARTER

static const double PI = 3.14159265358979323846;

/* ------------------------------------------------------------------------- */
/* Test data: the small map plus box prefabs for the weapons and impacts     */
/* ------------------------------------------------------------------------- */

#ifdef WT_LOCAL_PREFABS
#define WT_NPREFABS 12
static e_vtx16 wt_verts[3][8];
static e_face wt_faces[3][12];
static e_mesh wt_meshes[3];
static e_prefab wt_prefabs[WT_NPREFABS];
#endif
static e_game_data wt_data;

#ifdef WT_LOCAL_PREFABS
/* A box from (x0, y0, z0) to (x1, y1, z1) metres in mesh space, with the
 * face list of the small map's player box (s_mesh4_faces) in material mat. */
static void wt_box(int k, double x0, double y0, double z0, double x1, double y1, double z1,
                   uint8_t mat)
{
    int16_t a = (int16_t)floor(x0 * 256 + 0.5), b = (int16_t)floor(x1 * 256 + 0.5);
    int16_t lo = (int16_t)floor(y0 * 256 + 0.5), hi = (int16_t)floor(y1 * 256 + 0.5);
    int16_t c = (int16_t)floor(z0 * 256 + 0.5), d = (int16_t)floor(z1 * 256 + 0.5);
    e_vtx16 *v = wt_verts[k];
    e_mesh *m = &wt_meshes[k];
    double rx = (x1 - x0) / 2, ry = (y1 - y0) / 2, rz = (z1 - z0) / 2;
    int i;
    /* The vertex order of s_mesh4_verts. */
    v[0].x = a; v[0].y = hi; v[0].z = c;
    v[1].x = a; v[1].y = hi; v[1].z = d;
    v[2].x = b; v[2].y = hi; v[2].z = d;
    v[3].x = b; v[3].y = hi; v[3].z = c;
    v[4].x = a; v[4].y = lo; v[4].z = c;
    v[5].x = b; v[5].y = lo; v[5].z = c;
    v[6].x = b; v[6].y = lo; v[6].z = d;
    v[7].x = a; v[7].y = lo; v[7].z = d;
    for (i = 0; i < 12; i++) {
        wt_faces[k][i] = s_mesh4_faces[i];
        wt_faces[k][i].material = mat;
    }
    m->verts = v;
    m->faces = wt_faces[k];
    m->uvs = NULL;
    m->nverts = 8;
    m->nfaces = 12;
    m->radius = FX(sqrt(rx * rx + ry * ry + rz * rz) + 0.01);
    m->center.x = (int16_t)((a + b) / 2);
    m->center.y = (int16_t)((lo + hi) / 2);
    m->center.z = (int16_t)((c + d) / 2);
    m->bbox_min.x = a; m->bbox_min.y = lo; m->bbox_min.z = c;
    m->bbox_max.x = b; m->bbox_max.y = hi; m->bbox_max.z = d;
}
#endif

static const e_game_data *wt_game_data(void)
{
    wt_data = g_game_data;
#ifdef WT_LOCAL_PREFABS
    {
        int i;
        E_ASSERT(g_game_data.nprefabs == 9);
        for (i = 0; i < 9; i++) wt_prefabs[i] = s_prefabs[i];
        /* As the real ones: pivot at the grip, barrel towards -Z. */
        wt_box(0, -0.04, -0.10, -0.25, 0.04, 0.05, 0.0, 15);   /* pistol, dark grey */
        wt_box(1, -0.04, -0.10, -0.75, 0.04, 0.06, 0.15, 15);  /* rifle */
        wt_box(2, -0.075, -0.075, -0.075, 0.075, 0.075, 0.075, 13); /* impact, centred */
        for (i = 0; i < 3; i++) {
            e_prefab *p = &wt_prefabs[9 + i];
            memset(p, 0, sizeof(*p));
            p->mesh[E_LOD_FULL] = &wt_meshes[i];
            p->lod_dist[0] = E_FX(12);
            p->lod_dist[1] = E_FX(20);
            p->lod_dist[2] = E_FX(26);
            p->impostor_material = (uint8_t)(i == 2 ? 13 : 15);
            p->impostor_texture = E_NO_TEXTURE;
        }
        wt_data.prefabs = wt_prefabs;
        wt_data.nprefabs = WT_NPREFABS;
    }
#endif
    return &wt_data;
}

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------- */

static e_color g_frame[E_SCREEN_W * E_SCREEN_H];
static uint32_t g_prev_held;

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    (void)user;
    memcpy(g_frame + (size_t)y * E_SCREEN_W, pixels, sizeof(e_color) * E_SCREEN_W * (size_t)h);
}

static void write_ppm(const char *name)
{
    const char *dir = getenv("E_TEST_PPM_DIR");
    char path[1024];
    FILE *f;
    int i;
    if (dir == NULL) return;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "wb");
    if (f == NULL) return;
    fprintf(f, "P6\n%d %d\n255\n", E_SCREEN_W, E_SCREEN_H);
    for (i = 0; i < E_SCREEN_W * E_SCREEN_H; i++) {
        unsigned char rgb[3];
        rgb[0] = E_COLOR_R8(g_frame[i]);
        rgb[1] = E_COLOR_G8(g_frame[i]);
        rgb[2] = E_COLOR_B8(g_frame[i]);
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

/* One full frame with the player's buttons (pressed = newly held). */
static void frame(e_engine *e, uint32_t held, e_fx dt)
{
    e_input in;
    in.held = held;
    in.pressed = held & ~g_prev_held;
    g_prev_held = held;
    e_update(e, &in, dt);
    e_render(e, present_band, NULL);
}

static e_engine *start(void)
{
    e_engine *e;
    g_prev_held = 0;
    e = e_init(wt_game_data());
    e_ai_set_enabled(e, 0);
    arm_player();
    return e;
}

/* The player at (x, z) facing yaw, with weapon w in hand and its rounds. */
static e_actor *shooter_at(e_engine *e, double x, double z, e_angle yaw, int w)
{
    e_actor *pl = g_player();
    g_place(e, FX(x), FX(z), yaw);
    arms_of(pl)->weapon = (uint8_t)w;
    arms_of(pl)->fire_cd = 0;
    return pl;
}

static int target_at(e_engine *e, double x, double z)
{
    int i = e_actor_spawn(e, G_ACTOR_PLAYER, FX(x), FX(z), YAW_SOUTH, E_CTRL_SCRIPT, 0);
    E_ASSERT(i >= 0);
    return i;
}

static int player_index(void)
{
    return g_player_index();
}

static int impacts_shown(void)
{
    int i, n = 0;
    for (i = 0; i < G_WPN_MAX_IMPACTS; i++) n += g_weapon_impact(i, NULL);
    return n;
}

/* ------------------------------------------------------------------------- */
/* Give, next, defs                                                          */
/* ------------------------------------------------------------------------- */

E_TEST(defs_are_sane)
{
    int w;
    E_CHECK(g_weapon_get_def(G_WPN_NONE) == NULL);
    E_CHECK(g_weapon_get_def(G_WPN_COUNT) == NULL);
    E_CHECK(g_weapon_get_def(-1) == NULL);
    for (w = G_WPN_PISTOL; w < G_WPN_COUNT; w++) {
        const g_weapon_def *d = g_weapon_get_def(w);
        E_REQUIRE(d != NULL);
        E_CHECK(d->damage > 0 && d->period > 0);
        E_CHECK(d->range > 0 && d->range <= E_FX(26));
        E_CHECK(d->aim_cone > 0 && d->aim_cone < E_ANGLE_QUARTER);
        E_CHECK(d->max_ammo >= G_WPN_START_RIFLE_AMMO || w == G_WPN_PISTOL);
        E_CHECK(d->impact == DATA_OBJECT_IMPACT && d->text >= 0);
    }
    /* The pool of tests/assets: the pistol, then the rifle, with the numbers the
     * weapons had in C (period in 1/64 s). */
    E_CHECK_EQ_INT(g_weapon_count(), G_WPN_COUNT - 1);
    E_CHECK_EQ_INT(g_weapon_get_def(G_WPN_PISTOL)->prefab, DATA_PREFAB_PISTOL);
    E_CHECK_EQ_INT(g_weapon_get_def(G_WPN_RIFLE)->prefab, DATA_PREFAB_RIFLE);
    E_CHECK_EQ_INT(g_weapon_get_def(G_WPN_PISTOL)->period, 26);
    E_CHECK_EQ_INT(g_weapon_get_def(G_WPN_RIFLE)->period, 8);
    E_CHECK_EQ_INT(g_weapon_get_def(G_WPN_RIFLE)->max_ammo, 300);
    E_CHECK_EQ_INT(g_weapon_get_def(G_WPN_PISTOL)->range, E_FX(20));
    E_CHECK_EQ_INT(g_weapon_get_def(G_WPN_RIFLE)->aim_cone, E_ANGLE_DEG(12));
    E_CHECK_EQ_INT(g_weapon_get_def(G_WPN_PISTOL)->text, DATA_TEXT_WEAPON_PISTOL);
    E_CHECK_EQ_INT(g_weapon_of_prefab(DATA_PREFAB_RIFLE), G_WPN_RIFLE);
    E_CHECK_EQ_INT(g_weapon_of_prefab(DATA_OBJECT_POLICE_WEAPON), G_WPN_PISTOL);
    E_CHECK_EQ_INT(g_weapon_of_prefab(DATA_PREFAB_CAR), G_WPN_NONE);
    E_CHECK_EQ_INT(g_weapon_of_prefab(E_NO_PREFAB), G_WPN_NONE);
    /* 4 pistol hits kill a fresh character, 3 do not. */
    E_CHECK(4 * g_weapon_get_def(G_WPN_PISTOL)->damage >= G_CHAR_MAX_HEALTH);
    E_CHECK(3 * g_weapon_get_def(G_WPN_PISTOL)->damage < G_CHAR_MAX_HEALTH);
}

E_TEST(protagonist_starts_without_a_weapon)
{
    e_engine *e = start();
    E_REQUIRE(e != NULL);
    e = e_init(wt_game_data());
    E_CHECK_EQ_INT(arms_of(g_player())->weapon, G_WPN_NONE);
    E_CHECK_EQ_INT(arms_of(g_player())->ammo[G_WPN_PISTOL - 1], 0);
    E_CHECK_EQ_INT(arms_of(g_player())->ammo[G_WPN_RIFLE - 1], 0);
    E_CHECK_EQ_INT(impacts_shown(), 0);
}

E_TEST(give_and_next)
{
    e_engine *e = start();
    e_actor *ch;
    E_REQUIRE(e != NULL);
    ch = e_actor_get(e, target_at(e, 40, 40));
    E_CHECK_EQ_INT(arms_of(ch)->weapon, G_WPN_NONE);
    E_CHECK_EQ_INT(arms_of(ch)->ammo[0], 0);
    E_CHECK_EQ_INT(arms_of(ch)->ammo[1], 0);

    /* Nothing held: next stays on hands. */
    g_weapon_next(e_actor_index(e, ch));
    E_CHECK_EQ_INT(arms_of(ch)->weapon, G_WPN_NONE);

    /* Invalid gifts do nothing. */
    g_weapon_give(e_actor_index(e, ch), G_WPN_NONE, 10);
    g_weapon_give(e_actor_index(e, ch), G_WPN_COUNT, 10);
    g_weapon_give(e_actor_index(e, ch), G_WPN_PISTOL, 0);
    g_weapon_give(e_actor_index(e, ch), G_WPN_PISTOL, -5);
    g_weapon_give(-1, G_WPN_PISTOL, 5);
    E_CHECK_EQ_INT(arms_of(ch)->weapon, G_WPN_NONE);
    E_CHECK_EQ_INT(arms_of(ch)->ammo[0], 0);

    /* The first weapon goes in hand, the second does not; clamped. */
    g_weapon_give(e_actor_index(e, ch), G_WPN_PISTOL, 10);
    E_CHECK_EQ_INT(arms_of(ch)->weapon, G_WPN_PISTOL);
    E_CHECK_EQ_INT(arms_of(ch)->ammo[0], 10);
    g_weapon_give(e_actor_index(e, ch), G_WPN_RIFLE, 1000);
    E_CHECK_EQ_INT(arms_of(ch)->weapon, G_WPN_PISTOL);
    E_CHECK_EQ_INT(arms_of(ch)->ammo[1], g_weapon_get_def(G_WPN_RIFLE)->max_ammo);
    g_weapon_give(e_actor_index(e, ch), G_WPN_PISTOL, 200);
    E_CHECK_EQ_INT(arms_of(ch)->ammo[0], g_weapon_get_def(G_WPN_PISTOL)->max_ammo);

    /* Cycle: pistol -> rifle -> hands -> pistol. */
    g_weapon_next(e_actor_index(e, ch));
    E_CHECK_EQ_INT(arms_of(ch)->weapon, G_WPN_RIFLE);
    g_weapon_next(e_actor_index(e, ch));
    E_CHECK_EQ_INT(arms_of(ch)->weapon, G_WPN_NONE);
    g_weapon_next(e_actor_index(e, ch));
    E_CHECK_EQ_INT(arms_of(ch)->weapon, G_WPN_PISTOL);

    /* An empty pistol is skipped both ways. */
    arms_of(ch)->ammo[0] = 0;
    arms_of(ch)->weapon = G_WPN_NONE;
    g_weapon_next(e_actor_index(e, ch));
    E_CHECK_EQ_INT(arms_of(ch)->weapon, G_WPN_RIFLE);
    g_weapon_next(e_actor_index(e, ch));
    E_CHECK_EQ_INT(arms_of(ch)->weapon, G_WPN_NONE);
    /* An empty rifle too. */
    arms_of(ch)->ammo[0] = 3;
    arms_of(ch)->ammo[1] = 0;
    arms_of(ch)->weapon = G_WPN_PISTOL;
    g_weapon_next(e_actor_index(e, ch));
    E_CHECK_EQ_INT(arms_of(ch)->weapon, G_WPN_NONE);
    /* Everything empty: hands, whatever is in hand. */
    arms_of(ch)->ammo[0] = 0;
    arms_of(ch)->weapon = G_WPN_PISTOL;
    g_weapon_next(e_actor_index(e, ch));
    E_CHECK_EQ_INT(arms_of(ch)->weapon, G_WPN_NONE);
}

E_TEST(select_cycles_in_frames)
{
    e_engine *e = start();
    E_REQUIRE(e != NULL);
    frame(e, 0, E_FX_FRAC(1, 30));
    frame(e, E_BTN_SELECT, E_FX_FRAC(1, 30));
    E_CHECK_EQ_INT(arms_of(g_player())->weapon, G_WPN_PISTOL);
    frame(e, E_BTN_SELECT, E_FX_FRAC(1, 30));     /* held: one switch only */
    E_CHECK_EQ_INT(arms_of(g_player())->weapon, G_WPN_PISTOL);
    frame(e, 0, E_FX_FRAC(1, 30));
    frame(e, E_BTN_SELECT, E_FX_FRAC(1, 30));
    E_CHECK_EQ_INT(arms_of(g_player())->weapon, G_WPN_RIFLE);
    frame(e, 0, E_FX_FRAC(1, 30));
    frame(e, E_BTN_SELECT, E_FX_FRAC(1, 30));
    E_CHECK_EQ_INT(arms_of(g_player())->weapon, G_WPN_NONE);
}

/* ------------------------------------------------------------------------- */
/* Fire rate and ammo                                                        */
/* ------------------------------------------------------------------------- */

/* Shots of weapon w held for `seconds` at fps frames per second, counted
 * from the ammo, by g_weapon_update alone (the shooter faces open road). */
static int shots_in(int w, int fps, int seconds)
{
    e_engine *e = start();
    e_actor *pl;
    int i, before, n = fps * seconds;
    e_fx dt = E_FX(1) / fps;
    pl = shooter_at(e, 32, 40, YAW_NORTH, w);
    before = arms_of(pl)->ammo[w - 1];
    pl->intent.buttons = G_INTENT_FIRE;
    for (i = 0; i < n; i++) g_weapon_update(e, dt);
    return before - arms_of(pl)->ammo[w - 1];
}

E_TEST(fire_rate_over_one_second)
{
    static const int fps[] = { 64, 30, 24, 20, 15 };
    unsigned k;
    for (k = 0; k < sizeof(fps) / sizeof(fps[0]); k++) {
        int p = shots_in(G_WPN_PISTOL, fps[k], 1), r = shots_in(G_WPN_RIFLE, fps[k], 1);
        if (p != 3 || r != 8) printf("    %d fps: pistol %d, rifle %d shots/s\n", fps[k], p, r);
        E_CHECK_EQ_INT(p, 3);   /* 64 / 26 = 2.46 shots/s: at 0, 0.41, 0.81 s */
        E_CHECK_EQ_INT(r, 8);   /* 64 / 8 = 8 shots/s */
    }
}

E_TEST(fire_rate_holds_over_time)
{
    /* 10 s: the leftover ticks carry over, so the rate does not drift with
     * the frame rate (1 + 640 / 26 = 25 pistol shots, 1 + 640 / 8 = 81 for
     * the rifle, minus the start-up frame). */
    static const int fps[] = { 64, 24, 15 };
    unsigned k;
    for (k = 0; k < sizeof(fps) / sizeof(fps[0]); k++) {
        int p = shots_in(G_WPN_PISTOL, fps[k], 10), r = shots_in(G_WPN_RIFLE, fps[k], 10);
        E_CHECK(p >= 24 && p <= 25);
        E_CHECK(r >= 79 && r <= 80);
    }
}

E_TEST(no_shot_without_ammo_or_weapon)
{
    e_engine *e = start();
    e_actor *pl;
    int i, p;
    E_REQUIRE(e != NULL);
    p = player_index();
    pl = shooter_at(e, 32, 40, YAW_NORTH, G_WPN_PISTOL);

    /* Bare hands. */
    arms_of(pl)->weapon = G_WPN_NONE;
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -2);
    /* Empty pistol: no shot, no impact, the rifle untouched. */
    arms_of(pl)->weapon = G_WPN_PISTOL;
    arms_of(pl)->ammo[0] = 0;
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -2);
    pl->intent.buttons = G_INTENT_FIRE;
    for (i = 0; i < 64; i++) g_weapon_update(e, E_FX_FRAC(1, 32));
    E_CHECK_EQ_INT(arms_of(pl)->ammo[0], 0);
    E_CHECK_EQ_INT(arms_of(pl)->ammo[1], G_WPN_START_RIFLE_AMMO);
    /* The last round goes, then nothing. */
    arms_of(pl)->ammo[0] = 1;
    E_CHECK(g_weapon_fire(e, p) != -2);
    E_CHECK_EQ_INT(arms_of(pl)->ammo[0], 0);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -2);
    /* Invalid shooters. */
    E_CHECK_EQ_INT(g_weapon_fire(e, -1), -2);
    E_CHECK_EQ_INT(g_weapon_fire(e, G_MAX_CHARACTERS), -2);
    E_CHECK_EQ_INT(g_weapon_fire(e, G_MAX_CHARACTERS - 1), -2);  /* free slot */
}

E_TEST(dead_or_driving_characters_do_not_shoot)
{
    e_engine *e = start();
    int s, v;
    e_actor *ch;
    E_REQUIRE(e != NULL);
    s = target_at(e, 31, 40);
    ch = e_actor_get(e, s);
    g_weapon_give(e_actor_index(e, ch), G_WPN_RIFLE, 50);

    /* In a car: neither g_weapon_fire nor FIRE in g_weapon_update. */
    v = e_vehicle_spawn(e, G_VEHICLE_CAR, FX(33), FX(40), YAW_NORTH, 0);
    E_REQUIRE(v >= 0);
    E_REQUIRE(e_vehicle_try_enter(e, s) == v);
    E_CHECK_EQ_INT(g_weapon_fire(e, s), -2);
    ch->intent.buttons = G_INTENT_FIRE;
    g_weapon_update(e, E_FX_FRAC(1, 4));
    E_CHECK_EQ_INT(arms_of(ch)->ammo[1], 50);
    e_vehicle_exit(e, v);
    E_CHECK(!(ch->flags & E_ACTOR_IN_VEHICLE));
    ch->heading = YAW_SOUTH;
    E_CHECK(g_weapon_fire(e, s) != -2);
    E_CHECK_EQ_INT(arms_of(ch)->ammo[1], 49);

    /* Dead. */
    e_actor_kill(e, s, -1);
    E_CHECK_EQ_INT(g_weapon_fire(e, s), -2);
    ch->intent.buttons = G_INTENT_FIRE;
    g_weapon_update(e, E_FX_FRAC(1, 4));
    E_CHECK_EQ_INT(arms_of(ch)->ammo[1], 49);
}

/* ------------------------------------------------------------------------- */
/* Auto-aim                                                                  */
/* ------------------------------------------------------------------------- */

E_TEST(aim_picks_the_nearest_in_the_cone)
{
    e_engine *e = start();
    int p, far, near;
    E_REQUIRE(e != NULL);
    p = player_index();
    shooter_at(e, 32, 40, YAW_NORTH, G_WPN_PISTOL);
    far = target_at(e, 32, 28);       /* 12 m ahead */
    near = target_at(e, 33.5, 32);    /* 8.1 m, 10.6 deg off the heading */
    E_CHECK_EQ_INT(g_weapon_fire(e, p), near);
    E_CHECK_EQ_INT(e_actor_get(e, near)->health, G_CHAR_MAX_HEALTH - 25);
    E_CHECK_EQ_INT(e_actor_get(e, far)->health, G_CHAR_MAX_HEALTH);
    E_CHECK_EQ_INT(e_actor_get(e, near)->last_attacker, p);
    /* Once it is gone, the far one. */
    e_actor_remove(e, near);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), far);
}

E_TEST(aim_ignores_targets_outside_the_cone)
{
    e_engine *e = start();
    int p, t;
    E_REQUIRE(e != NULL);
    p = player_index();
    shooter_at(e, 32, 40, YAW_NORTH, G_WPN_PISTOL);
    t = target_at(e, 36, 32);         /* 26.6 deg: outside +-20 */
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    E_CHECK_EQ_INT(e_actor_get(e, t)->health, G_CHAR_MAX_HEALTH);
    /* Behind the shooter. */
    e_actor_place(e, e_actor_get(e, t), FX(32), FX(46), YAW_NORTH);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    /* 14 deg: inside the pistol's 20 deg, outside the rifle's 12 deg. */
    e_actor_place(e, e_actor_get(e, t), FX(34), FX(32), YAW_NORTH);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), t);
    arms_of(g_player())->weapon = G_WPN_RIFLE;
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    e_actor_place(e, e_actor_get(e, t), FX(33.5), FX(32), YAW_NORTH);  /* 10.6 deg */
    E_CHECK_EQ_INT(g_weapon_fire(e, p), t);
    /* Turning towards it brings it in. */
    e_actor_place(e, e_actor_get(e, t), FX(36), FX(32), YAW_NORTH);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    g_player()->heading = (e_angle)(0x10000 - E_ANGLE_DEG(20));   /* 20 deg right */
    E_CHECK_EQ_INT(g_weapon_fire(e, p), t);
}

E_TEST(aim_respects_the_range)
{
    e_engine *e = start();
    int p, t;
    E_REQUIRE(e != NULL);
    p = player_index();
    shooter_at(e, 32, 46, YAW_NORTH, G_WPN_PISTOL);
    t = target_at(e, 32, 25);         /* 21 m: beyond the pistol, within the rifle */
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    E_CHECK_EQ_INT(e_actor_get(e, t)->health, G_CHAR_MAX_HEALTH);
    arms_of(g_player())->weapon = G_WPN_RIFLE;
    E_CHECK_EQ_INT(g_weapon_fire(e, p), t);
    e_actor_place(e, e_actor_get(e, t), FX(32), FX(19), YAW_NORTH);   /* 27 m */
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    e_actor_place(e, e_actor_get(e, t), FX(32), FX(27), YAW_NORTH);   /* 19 m */
    arms_of(g_player())->weapon = G_WPN_PISTOL;
    E_CHECK_EQ_INT(g_weapon_fire(e, p), t);
}

E_TEST(aim_ignores_targets_behind_a_wall)
{
    e_engine *e = start();
    int p, hidden, seen;
    E_REQUIRE(e != NULL);
    p = player_index();
    /* Facing the building (x 8..16) from x 20: a target beyond it. */
    shooter_at(e, 20, 12, YAW_WEST, G_WPN_PISTOL);
    hidden = target_at(e, 5, 12);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    E_CHECK_EQ_INT(e_actor_get(e, hidden)->health, G_CHAR_MAX_HEALTH);
    /* One in front of the wall is hit. */
    seen = target_at(e, 18, 12.5);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), seen);
    e_actor_remove(e, seen);

    /* The nearest candidate is hidden, the next one is visible: the next. */
    shooter_at(e, 18, 17, YAW_WEST, G_WPN_PISTOL);
    e_actor_place(e, e_actor_get(e, hidden), FX(6), FX(14), YAW_NORTH); /* 12.4 m, hidden */
    seen = target_at(e, 4, 19);                                            /* 14.1 m */
    E_CHECK(e_world_raycast(e_engine_world(e), g_wpn_chest(g_player()),
                            g_wpn_chest(e_actor_get(e, hidden)), NULL));
    E_CHECK_EQ_INT(g_weapon_fire(e, p), seen);
    E_CHECK_EQ_INT(e_actor_get(e, hidden)->health, G_CHAR_MAX_HEALTH);
}

E_TEST(aim_ignores_dead_and_driving_targets)
{
    e_engine *e = start();
    int p, dead, driver, v;
    E_REQUIRE(e != NULL);
    p = player_index();
    shooter_at(e, 32, 46, YAW_NORTH, G_WPN_PISTOL);
    dead = target_at(e, 32, 42);
    e_actor_kill(e, dead, -1);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);

    v = e_vehicle_spawn(e, G_VEHICLE_CAR, FX(32), FX(36), YAW_NORTH, 0);
    E_REQUIRE(v >= 0);
    driver = target_at(e, 30.5, 36);
    E_REQUIRE(e_vehicle_try_enter(e, driver) == v);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    E_CHECK_EQ_INT(e_actor_get(e, driver)->health, G_CHAR_MAX_HEALTH);
    /* Out of the car, it can be shot again. */
    e_vehicle_exit(e, v);
    g_player()->heading = (e_angle)e_atan2(e_actor_get(e, driver)->body.x - g_player()->body.x,
                                           g_player()->body.z - e_actor_get(e, driver)->body.z);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), driver);
}

E_TEST(shooter_never_hits_itself_and_alerts)
{
    e_engine *e = start();
    int p;
    E_REQUIRE(e != NULL);
    p = player_index();
    shooter_at(e, 32, 40, YAW_NORTH, G_WPN_RIFLE);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    E_CHECK_EQ_INT(g_player()->health, G_CHAR_MAX_HEALTH);
}

E_TEST(pistol_kills_in_four_hits)
{
    e_engine *e = start();
    int p, t, i;
    E_REQUIRE(e != NULL);
    p = player_index();
    shooter_at(e, 32, 40, YAW_NORTH, G_WPN_PISTOL);
    t = target_at(e, 32, 34);
    for (i = 1; i <= 3; i++) {
        E_CHECK_EQ_INT(g_weapon_fire(e, p), t);
        E_CHECK_EQ_INT(e_actor_get(e, t)->health, G_CHAR_MAX_HEALTH - 25 * i);
        E_CHECK(e_actor_alive(e_actor_get(e, t)));
    }
    E_CHECK_EQ_INT(g_weapon_fire(e, p), t);
    E_CHECK(!e_actor_alive(e_actor_get(e, t)));
    E_CHECK_EQ_INT(e_actor_get(e, t)->health, 0);
    E_CHECK_EQ_INT(e_actor_get(e, t)->last_attacker, p);
    /* A corpse is not a target any more. */
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    E_CHECK_EQ_INT(arms_of(g_player())->ammo[0], G_WPN_START_PISTOL_AMMO - 5);
}

E_TEST(rifle_kills_in_five_hits)
{
    e_engine *e = start();
    int p, t, i;
    E_REQUIRE(e != NULL);
    p = player_index();
    shooter_at(e, 32, 40, YAW_NORTH, G_WPN_RIFLE);
    t = target_at(e, 32, 34);
    for (i = 0; i < 4; i++) E_CHECK_EQ_INT(g_weapon_fire(e, p), t);
    E_CHECK(e_actor_alive(e_actor_get(e, t)));
    E_CHECK_EQ_INT(g_weapon_fire(e, p), t);
    E_CHECK(!e_actor_alive(e_actor_get(e, t)));
}

/* ------------------------------------------------------------------------- */
/* Impacts                                                                   */
/* ------------------------------------------------------------------------- */

E_TEST(wall_shot_leaves_an_impact_that_expires)
{
    e_engine *e = start();
    int p, i;
    e_vec3 m;
    E_REQUIRE(e != NULL);
    p = player_index();
    shooter_at(e, 20, 12, YAW_WEST, G_WPN_PISTOL);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    E_CHECK_EQ_INT(impacts_shown(), 1);
    E_REQUIRE(g_weapon_impact(0, &m));
    /* On the east face of the building (x = 16), just in front of it. */
    E_CHECK(TO_D(m.x) > 16.0 && TO_D(m.x) < 16.2);
    E_CHECK_NEAR(TO_D(m.z), 12.0, 0.01);
    E_CHECK_NEAR(TO_D(m.y), TO_D(g_player()->body.y + G_WPN_MUZZLE_Y), 0.001);
    /* Still there just before G_WPN_IMPACT_TIME, gone after it. */
    for (i = 0; i < 7; i++) g_weapon_update(e, E_FX_FRAC(1, 64));
    E_CHECK_EQ_INT(impacts_shown(), 1);
    g_weapon_update(e, E_FX_FRAC(1, 64));
    E_CHECK_EQ_INT(impacts_shown(), 0);
}

E_TEST(miss_at_range_end_leaves_no_impact)
{
    e_engine *e = start();
    int p;
    E_REQUIRE(e != NULL);
    p = player_index();
    shooter_at(e, 32, 46, YAW_NORTH, G_WPN_PISTOL);   /* 20 m of open road */
    E_CHECK(!e_world_raycast(e_engine_world(e), g_wpn_chest(g_player()),
                             e_vec3_add(g_wpn_chest(g_player()), e_v3(0, 0, -E_FX(20))), NULL));
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    E_CHECK_EQ_INT(impacts_shown(), 0);
}

E_TEST(hit_leaves_an_impact_on_the_chest)
{
    e_engine *e = start();
    int p, t;
    e_vec3 m;
    E_REQUIRE(e != NULL);
    p = player_index();
    shooter_at(e, 32, 40, YAW_NORTH, G_WPN_PISTOL);
    t = target_at(e, 32, 34);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), t);
    E_REQUIRE(g_weapon_impact(0, &m));
    E_CHECK_NEAR(TO_D(m.x), 32.0, 0.01);
    E_CHECK_NEAR(TO_D(m.z), 34.0 + TO_D(G_CHAR_HALF_W), 0.01);  /* the side facing the shooter */
    E_CHECK_NEAR(TO_D(m.y), TO_D(e_actor_get(e, t)->body.y + G_WPN_MUZZLE_Y), 0.001);
}

E_TEST(impact_ring_replaces_the_oldest)
{
    e_engine *e = start();
    int p, i;
    e_vec3 m;
    E_REQUIRE(e != NULL);
    p = player_index();
    for (i = 0; i < G_WPN_MAX_IMPACTS + 1; i++) {
        shooter_at(e, 20, 9 + i, YAW_WEST, G_WPN_RIFLE);
        E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    }
    E_CHECK_EQ_INT(impacts_shown(), G_WPN_MAX_IMPACTS);
    /* Slot 0 holds the 5th shot (z = 13), not the first (z = 9). */
    E_REQUIRE(g_weapon_impact(0, &m));
    E_CHECK_NEAR(TO_D(m.z), 9.0 + G_WPN_MAX_IMPACTS, 0.01);
    g_weapons_reset();
    E_CHECK_EQ_INT(impacts_shown(), 0);
}

/* ------------------------------------------------------------------------- */
/* Weapon in hand                                                            */
/* ------------------------------------------------------------------------- */

E_TEST(weapon_in_the_right_hand_for_four_headings)
{
    static const e_angle yaws[4] = { YAW_NORTH, YAW_WEST, YAW_SOUTH, YAW_EAST };
    /* The expected right-hand side, world axes: east, north, west, south. */
    static const int right_x[4] = { 1, 0, -1, 0 };
    static const int right_z[4] = { 0, -1, 0, 1 };
    e_engine *e = start();
    int k;
    E_REQUIRE(e != NULL);
    for (k = 0; k < 4; k++) {
        e_actor *pl = shooter_at(e, 32, 40, yaws[k], G_WPN_PISTOL);
        e_vec3 h = g_weapon_hand_pos(pl);
        double dx = TO_D(h.x - pl->body.x), dz = TO_D(h.z - pl->body.z);
        double a = (double)yaws[k] * 2.0 * PI / 65536.0;
        double fx = -sin(a), fz = -cos(a);
        double side = dx * right_x[k] + dz * right_z[k];
        double fwd = dx * fx + dz * fz;
        E_CHECK_NEAR(side, 0.3, 0.002);
        E_CHECK_NEAR(fwd, 0.25, 0.002);
        E_CHECK_NEAR(TO_D(h.y - pl->body.y), TO_D(G_WPN_MUZZLE_Y), 0.001);
        /* Seen from above, the hand is clockwise of the heading: the Y
         * component of forward x hand (right-handed, X east, Y up, Z south)
         * is negative, as headings grow counter-clockwise (positive about Y). */
        E_CHECK(fz * dx - fx * dz < -0.25);
    }
}

E_TEST(weapons_and_impacts_are_drawn)
{
    e_engine *e = start();
    const e_stats *st;
    uint32_t base;
    int p;
    E_REQUIRE(e != NULL);
    p = player_index();
    shooter_at(e, 20, 12, YAW_WEST, G_WPN_NONE);
    frame(e, 0, E_FX_FRAC(1, 30));
    st = e_get_stats(e);
    base = st->instances_drawn;
    arms_of(g_player())->weapon = G_WPN_PISTOL;
    frame(e, 0, E_FX_FRAC(1, 30));
    E_CHECK(e_get_stats(e)->instances_drawn >= base + 1);
    E_CHECK_EQ_INT(g_weapon_fire(e, p), -1);
    frame(e, 0, E_FX_FRAC(1, 64));
    E_CHECK(e_get_stats(e)->instances_drawn >= base + 2);
    /* A dead player draws no weapon. */
    e_actor_kill(e, p, -1);
    g_weapons_reset();
    frame(e, 0, E_FX_FRAC(1, 30));
    E_CHECK(e_get_stats(e)->instances_drawn <= base + 1);   /* corpse only */
}

/* ------------------------------------------------------------------------- */
/* Real frames                                                               */
/* ------------------------------------------------------------------------- */

E_TEST(holding_x_shoots_in_frames)
{
    e_engine *e = start();
    int i, t;
    E_REQUIRE(e != NULL);
    g_place(e, FX(32), FX(40), YAW_NORTH);
    t = target_at(e, 32, 33);
    frame(e, 0, E_FX_FRAC(1, 30));
    /* Hands: X does nothing. */
    for (i = 0; i < 10; i++) frame(e, E_BTN_X, E_FX_FRAC(1, 30));
    E_CHECK_EQ_INT(arms_of(g_player())->ammo[0], G_WPN_START_PISTOL_AMMO);
    frame(e, 0, E_FX_FRAC(1, 30));
    frame(e, E_BTN_SELECT, E_FX_FRAC(1, 30));
    E_CHECK_EQ_INT(arms_of(g_player())->weapon, G_WPN_PISTOL);
    frame(e, 0, E_FX_FRAC(1, 30));
    for (i = 0; i < 30; i++) frame(e, E_BTN_X, E_FX_FRAC(1, 30));   /* 1 s */
    E_CHECK_EQ_INT(arms_of(g_player())->ammo[0], G_WPN_START_PISTOL_AMMO - 3);
    E_CHECK_EQ_INT(e_actor_get(e, t)->health, G_CHAR_MAX_HEALTH - 75);
    for (i = 0; i < 30; i++) frame(e, 0, E_FX_FRAC(1, 30));
    E_CHECK_EQ_INT(arms_of(g_player())->ammo[0], G_WPN_START_PISTOL_AMMO - 3);
    for (i = 0; i < 12; i++) frame(e, E_BTN_X, E_FX_FRAC(1, 30));
    E_CHECK(!e_actor_alive(e_actor_get(e, t)));
}

/* Frames for the visual check (E_TEST_PPM_DIR). */
E_TEST(frames_for_the_visual_check)
{
    e_engine *e = start();
    int i, t;
    E_REQUIRE(e != NULL);

    /* Pistol, facing the building with an impact on its wall. */
    g_place(e, FX(21), FX(13), (e_angle)(YAW_WEST + E_ANGLE_DEG(10)));
    arms_of(g_player())->weapon = G_WPN_PISTOL;
    for (i = 0; i < 20; i++) frame(e, 0, E_FX_FRAC(1, 30));
    E_CHECK_EQ_INT(g_weapon_fire(e, player_index()), -1);
    frame(e, 0, E_FX_FRAC(1, 64));
    write_ppm("weapon_pistol_wall.ppm");

    /* Rifle, a target on the road hit in the chest. */
    g_place(e, FX(30), FX(42), YAW_NORTH);
    arms_of(g_player())->weapon = G_WPN_RIFLE;
    g_weapons_reset();
    t = target_at(e, 31, 36);
    for (i = 0; i < 20; i++) frame(e, 0, E_FX_FRAC(1, 30));
    E_CHECK_EQ_INT(g_weapon_fire(e, player_index()), t);
    frame(e, 0, E_FX_FRAC(1, 64));
    write_ppm("weapon_rifle_target.ppm");

    /* Rifle seen from the side (orbit), firing at the wall. */
    e_actor_remove(e, t);
    g_weapons_reset();
    g_place(e, FX(20), FX(12), YAW_WEST);
    for (i = 0; i < 20; i++) frame(e, E_BTN_R, E_FX_FRAC(1, 30));
    for (i = 0; i < 4; i++) frame(e, E_BTN_X, E_FX_FRAC(1, 30));
    frame(e, E_BTN_X, E_FX_FRAC(1, 64));
    write_ppm("weapon_rifle_side.ppm");
}

/* ------------------------------------------------------------------------- */
/* Cost (host timing, informative)                                           */
/* ------------------------------------------------------------------------- */

static double now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
}

E_TEST(cost_of_a_shot_host)
{
    e_engine *e = start();
    int p, i, n = 20000;
    double t0, hit_us, wall_us, upd_us, upd_fire_us;
    E_REQUIRE(e != NULL);
    p = player_index();
    /* 11 other characters: a worst case for the target search. */
    shooter_at(e, 32, 46, YAW_NORTH, G_WPN_RIFLE);
    for (i = 0; i < G_MAX_CHARACTERS - 1; i++) {
        int t = target_at(e, 30 + (i % 4), 36 - 2 * (i / 4));
        e_actor_get(e, t)->health = 255;   /* outlive the bench */
    }
    E_REQUIRE(e_actor_count(e) == G_MAX_CHARACTERS);

    t0 = now_us();
    for (i = 0; i < n; i++) {
        int r;
        arms_of(g_player())->ammo[1] = 300;
        r = g_weapon_fire(e, p);
        if (r < 0) break;
        e_actor_get(e, r)->health = 255;
    }
    hit_us = (now_us() - t0) / n;
    E_CHECK_EQ_INT(i, n);

    /* Straight shots into the wall, 12 characters outside the cone. */
    shooter_at(e, 20, 12, YAW_WEST, G_WPN_RIFLE);
    t0 = now_us();
    for (i = 0; i < n; i++) {
        arms_of(g_player())->ammo[1] = 300;
        (void)g_weapon_fire(e, p);
    }
    wall_us = (now_us() - t0) / n;

    g_player()->intent.buttons = 0;
    t0 = now_us();
    for (i = 0; i < n; i++) g_weapon_update(e, E_FX_FRAC(1, 24));
    upd_us = (now_us() - t0) / n;

    g_player()->intent.buttons = G_INTENT_FIRE;
    t0 = now_us();
    for (i = 0; i < n; i++) {
        arms_of(g_player())->ammo[1] = 300;
        g_weapon_update(e, E_FX_FRAC(1, 24));
    }
    upd_fire_us = (now_us() - t0) / n;

    printf("    host: shot with a hit (12 chars) %.3f us, wall shot %.3f us, "
           "g_weapon_update idle %.3f us, firing rifle %.3f us/frame\n",
           hit_us, wall_us, upd_us, upd_fire_us);
    printf("    RAM: impacts %u B + next %u B + tick acc %u B\n",
           (unsigned)sizeof(g_wpn_impacts), (unsigned)sizeof(g_wpn_next_impact),
           (unsigned)sizeof(g_wpn_tick_acc));
}
