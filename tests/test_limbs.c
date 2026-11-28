/*
 * test_limbs.c - limbed characters (docs/formats.md 5.5, assets version 9)
 * on the small map: the player object has 6 parts (torso, head, arms, legs)
 * and the animations idle, walk and run.
 *
 * Set E_TEST_PPM_DIR to save the poses as PPM (limbs_*.ppm).
 */
#include "e_test.h"
#include "e_engine.h"

#include "small/data.c"

E_TEST_GAME_STUBS()

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static e_color g_frame[E_SCREEN_W * E_SCREEN_H];
static e_color g_empty[E_SCREEN_W * E_SCREEN_H];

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

/* Draws the player object `n` times in a row at x 28 + 1.2 k, z 30, facing the
 * camera side-on (east), with animation `anim` at times t0 + k * dt, and
 * returns the stats. The camera looks north from 4 m south. */
static const e_stats *pose(int anim, e_fx t0, e_fx dt, int n, e_fx cam_back)
{
    e_engine *e = e_init(&g_game_data);
    e_camera *cam = e_engine_camera(e);
    int k;
    cam->pos = e_v3(E_FX(30), E_FX_FRAC(13, 10), E_FX(34) + cam_back);
    e_camera_look_at(cam, e_v3(E_FX(30), E_FX(1), E_FX(30)));
    for (k = 0; k < n; k++) {
        e_draw_prefab_anim(e, DATA_PREFAB_PLAYER,
                         e_v3(E_FX(28) + k * E_FX_FRAC(6, 5), 0, E_FX(30)), E_ANGLE_3QUARTER,
                         anim, t0 + k * dt);
    }
    e_render(e, present_band, NULL);
    return e_get_stats(e);
}

E_TEST(animations_are_found_by_name)
{
    E_CHECK_EQ_INT(e_character_anim(&g_game_data, DATA_PREFAB_PLAYER, "idle"), DATA_ANIM_PLAYER_IDLE);
    E_CHECK_EQ_INT(e_character_anim(&g_game_data, DATA_PREFAB_PLAYER, "walk"), DATA_ANIM_PLAYER_WALK);
    E_CHECK_EQ_INT(e_character_anim(&g_game_data, DATA_PREFAB_PLAYER, "run"), DATA_ANIM_PLAYER_RUN);
    E_CHECK_EQ_INT(e_character_anim(&g_game_data, DATA_PREFAB_PLAYER, "wal"), -1);
    E_CHECK_EQ_INT(e_character_anim(&g_game_data, DATA_PREFAB_CAR, "walk"), -1);
    E_CHECK(g_game_data.prefabs[DATA_PREFAB_PLAYER].character != NULL);
    E_CHECK_EQ_INT(g_game_data.prefabs[DATA_PREFAB_PLAYER].character->nparts, 6);
    E_CHECK(g_game_data.prefabs[DATA_PREFAB_CAR].character == NULL);
}

E_TEST(near_characters_move_and_far_ones_are_sprites)
{
    /* The map's own instances in view, without the character. */
    const e_stats *s = pose(-1, 0, 0, 0, 0);
    uint32_t base = s->instances_drawn, base_tris;
    s = pose(DATA_ANIM_PLAYER_WALK, 0, 0, 1, 0);
    E_CHECK_EQ_INT(s->instances_drawn, base + 1);
    E_CHECK_EQ_INT(s->tris_dropped, 0);
    /* 15 m away (beyond the full level, 12 m): its sprite, a quad of two
     * triangles. */
    s = pose(-1, 0, 0, 0, E_FX(15));
    base_tris = s->tris_drawn;
    base = s->instances_drawn;
    memcpy(g_empty, g_frame, sizeof(g_empty));
    s = pose(DATA_ANIM_PLAYER_WALK, 0, 0, 1, E_FX(15));
    E_CHECK_EQ_INT(s->instances_drawn, base + 1);
    E_CHECK(s->tris_drawn >= base_tris + 1 && s->tris_drawn <= base_tris + 2);
    E_CHECK(memcmp(g_empty, g_frame, sizeof(g_empty)) != 0);
    write_ppm("limbs_far.ppm");
}

/* A placed instance gets its sprite like a dynamic object; a tilted object,
 * whose sprite would stand upright, is a box instead. */
E_TEST(placed_objects_have_sprites_and_tilted_ones_a_box)
{
    static e_color placed[E_SCREEN_W * E_SCREEN_H];
    static e_instance in;
    static e_chunk chunks[4];
    static e_game_data d;
    uint32_t base_tris = 0, base = 0;
    int k;
    memcpy(chunks, g_game_data.chunks, sizeof(chunks));
    for (k = 0; k < 4; k++) {
        chunks[k].pvs = NULL;
        chunks[k].npvs = 0;
    }
    chunks[0].instances = &in;
    d = g_game_data;
    d.chunks = chunks;
    in.prefab = DATA_PREFAB_PLAYER;
    in.x = 30 * 256;
    in.z = 30 * 256;
    in.yaw = E_ANGLE_3QUARTER;
    /* k: 0 nothing, 1 placed, 2 dynamic, 3 dynamic and tilted. */
    for (k = 0; k < 4; k++) {
        e_engine *e;
        e_camera *cam;
        const e_stats *s;
        chunks[0].ninstances = k == 1;
        e = e_init(&d);
        cam = e_engine_camera(e);
        cam->pos = e_v3(E_FX(30), E_FX_FRAC(13, 10), E_FX(46));
        e_camera_look_at(cam, e_v3(E_FX(30), E_FX(1), E_FX(30)));
        if (k == 2) e_draw_prefab(e, DATA_PREFAB_PLAYER, e_v3(E_FX(30), 0, E_FX(30)), in.yaw);
        if (k == 3)
            e_draw_prefab_rot(e, DATA_PREFAB_PLAYER, e_v3(E_FX(30), 0, E_FX(30)),
                              (e_angle)(in.yaw + E_ANGLE_QUARTER / 2), 0, E_ANGLE_QUARTER / 4);
        e_render(e, present_band, NULL);
        s = e_get_stats(e);
        if (k == 0) {
            base = s->instances_drawn;
            base_tris = s->tris_drawn;
            continue;
        }
        E_CHECK_EQ_INT(s->instances_drawn, base + 1);
        if (k == 1) {
            E_CHECK(s->tris_drawn >= base_tris + 1 && s->tris_drawn <= base_tris + 2);
            memcpy(placed, g_frame, sizeof(placed));
        }
        if (k == 2) E_CHECK(memcmp(placed, g_frame, sizeof(placed)) == 0);
        if (k == 3) E_CHECK(s->tris_drawn > base_tris + 2);
    }
}

/* From afar, the sprite of the side the camera sees: turning a character
 * changes its sprite. (East and west match: the idle character is
 * symmetric, west being the mirrored sprite of east.) */
E_TEST(impostors_turn_with_the_view)
{
    static e_color front[E_SCREEN_W * E_SCREEN_H], side[E_SCREEN_W * E_SCREEN_H];
    e_engine *e;
    e_camera *cam;
    int k;
    for (k = 0; k < 3; k++) {
        e = e_init(&g_game_data);
        cam = e_engine_camera(e);
        cam->pos = e_v3(E_FX(30), E_FX_FRAC(13, 10), E_FX(46));
        e_camera_look_at(cam, e_v3(E_FX(30), E_FX(1), E_FX(30)));
        /* faces the camera (south), then turned east, then west */
        e_draw_prefab_anim(e, DATA_PREFAB_PLAYER, e_v3(E_FX(30), 0, E_FX(30)),
                         k == 0 ? E_ANGLE_HALF : k == 1 ? E_ANGLE_3QUARTER : E_ANGLE_QUARTER,
                         DATA_ANIM_PLAYER_IDLE, 0);
        e_render(e, present_band, NULL);
        if (k == 0) memcpy(front, g_frame, sizeof(front));
        if (k == 1) memcpy(side, g_frame, sizeof(side));
    }
    E_CHECK(memcmp(front, side, sizeof(front)) != 0);
    E_CHECK(memcmp(side, g_frame, sizeof(side)) == 0);
    /* For the eye: a row of walkers 12.5 m away (sprites) next to one at 11 m
     * (parts), turned every 45 degrees. */
    e = e_init(&g_game_data);
    cam = e_engine_camera(e);
    cam->pos = e_v3(E_FX(30), E_FX_FRAC(13, 10), E_FX(43));
    e_camera_look_at(cam, e_v3(E_FX(30), E_FX(1), E_FX(30)));
    for (k = 0; k < 8; k++) {
        e_draw_prefab_anim(e, DATA_PREFAB_PLAYER,
                         e_v3(E_FX(25) + k * E_FX_FRAC(13, 10), 0, E_FX_FRAC(61, 2)),
                         (e_angle)(k * 8192), DATA_ANIM_PLAYER_WALK, E_FX_FRAC(1, 4));
    }
    e_draw_prefab_anim(e, DATA_PREFAB_PLAYER, e_v3(E_FX(36), 0, E_FX(32)), E_ANGLE_3QUARTER,
                     DATA_ANIM_PLAYER_WALK, E_FX_FRAC(1, 4));
    e_render(e, present_band, NULL);
    write_ppm("limbs_impostors.ppm");
}

/* Pixels of g_frame that differ from `other`. */
static int differing(const e_color *other)
{
    int i, n = 0;
    for (i = 0; i < E_SCREEN_W * E_SCREEN_H; i++) n += g_frame[i] != other[i];
    return n;
}

E_TEST(walking_moves_the_limbs)
{
    static e_color rest[E_SCREEN_W * E_SCREEN_H];
    int idle, walk;
    (void)pose(-1, 0, 0, 1, 0);
    memcpy(rest, g_frame, sizeof(rest));
    /* idle at t = 0 is the rest pose, drawn part by part instead of as the
     * full mesh (a few edge pixels may differ); walk at t = 0 is a stride. */
    (void)pose(DATA_ANIM_PLAYER_IDLE, 0, 0, 1, 0);
    idle = differing(rest);
    (void)pose(DATA_ANIM_PLAYER_WALK, 0, 0, 1, 0);
    walk = differing(rest);
    printf("  pixels away from the rest mesh: idle %d, walk %d\n", idle, walk);
    E_CHECK(idle < 100);
    E_CHECK(walk > 4 * idle + 200);
    /* A whole loop later, the same pose. */
    {
        static e_color a[E_SCREEN_W * E_SCREEN_H];
        (void)pose(DATA_ANIM_PLAYER_WALK, E_FX_FRAC(1, 10), 0, 1, 0);
        memcpy(a, g_frame, sizeof(a));
        (void)pose(DATA_ANIM_PLAYER_WALK, E_FX_FRAC(1, 10) + E_FX_FRAC(4, 5), 0, 1, 0);
        E_CHECK(memcmp(a, g_frame, sizeof(a)) == 0);
    }
    /* A row of walkers through one stride, and of runners, for the eye. */
    (void)pose(DATA_ANIM_PLAYER_WALK, 0, E_FX_FRAC(1, 10), 5, E_FX(1));
    write_ppm("limbs_walk.ppm");
    (void)pose(DATA_ANIM_PLAYER_RUN, 0, E_FX_FRAC(1, 16), 5, E_FX(1));
    write_ppm("limbs_run.ppm");
}
