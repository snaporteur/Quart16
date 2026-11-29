/*
 * test_game.c - the gameplay of the demo game on the small test map:
 * input sequences over many frames through e_init / e_update / e_render.
 *
 * Neither the game (game.c, g_*.c) nor data.c is linked into the tests
 * (tests/CMakeLists.txt), so they are built here by inclusion (game_unity.h); that
 * also gives these tests the real g_init and g_update hooks, the static state
 * of game.c through g_get_state() and the player character through g_player().
 * (The movement and the cameras it checks are the engine's, with the demo's
 * values of g_defs.h.)
 *
 * Every simulated frame is rendered into a dummy present and checked: no
 * triangle dropped, the camera above the floor, outside every SOLID column
 * (with E_NEAR of clearance along X and Z), and not too close to the head.
 *
 * Set E_TEST_PPM_DIR to a directory to also save a few frames as PPM images
 * (game_spawn.ppm, game_wall.ppm, game_ramp.ppm, ...):
 *     E_TEST_PPM_DIR=/tmp ./build/test_game
 */
#include "e_test.h"
#include "e_engine.h"

#include "small/data.c"
#include "game_unity.h"

#include <math.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)

#define DT E_FX_FRAC(1, 30)
#define FPS 30

static e_color g_frame[E_SCREEN_W * E_SCREEN_H];

/* Per-frame invariants, accumulated over a test. */
typedef struct sim_log {
    long frames;
    long dropped;          /* frames with tris_dropped != 0 */
    long cam_in_wall;      /* camera (or its near clearance) inside a column */
    long cam_too_close;    /* camera closer than 0.9 m to the head */
    long bad_bands;
    double min_cam_dist;
    unsigned long tris_sum, tris_max, peak; /* tris drawn, heap frame peak */
} sim_log;

static sim_log g_log;
static uint32_t g_prev_held;

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    int *next_y = (int *)user;
    if (y != *next_y || h != E_BAND_H || y + h > E_SCREEN_H) {
        g_log.bad_bands++;
        return;
    }
    memcpy(g_frame + (size_t)y * E_SCREEN_W, pixels, sizeof(e_color) * E_SCREEN_W * (size_t)h);
    *next_y = y + h;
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

/* 1 when the column at (x, z) rises to or above y. */
static int column_at_or_above(const e_world *w, e_fx x, e_fx z, e_fx y)
{
    return e_cell_top(e_world_cell_at_pos(w, x, z)) >= y;
}

static void check_camera(e_engine *e)
{
    const e_world *w = e_engine_world(e);
    const e_camera *cam = e_engine_camera(e);
    const g_state *s = g_get_state();
    const e_actor *pl = g_player();
    e_vec3 p = cam->pos;
    double dx, dy, dz, d;
    int bad = 0;

    bad |= p.y <= e_world_height_at(w, p.x, p.z);
    bad |= column_at_or_above(w, p.x, p.z, p.y);
    bad |= column_at_or_above(w, p.x + E_NEAR, p.z, p.y);
    bad |= column_at_or_above(w, p.x - E_NEAR, p.z, p.y);
    bad |= column_at_or_above(w, p.x, p.z + E_NEAR, p.y);
    bad |= column_at_or_above(w, p.x, p.z - E_NEAR, p.y);
    if (bad) {
        if (g_log.cam_in_wall == 0) {
            fprintf(stderr, "    camera in a wall at (%.3f, %.3f, %.3f), player (%.3f, %.3f, %.3f)\n",
                    TO_D(p.x), TO_D(p.y), TO_D(p.z), TO_D(pl->body.x), TO_D(pl->body.y),
                    TO_D(pl->body.z));
        }
        g_log.cam_in_wall++;
    }
    if (!s->debug) {
        dx = TO_D(p.x - pl->body.x);
        dy = TO_D(p.y - (pl->body.y + G_PLAYER_HEAD));
        dz = TO_D(p.z - pl->body.z);
        d = sqrt(dx * dx + dy * dy + dz * dz);
        if (d < g_log.min_cam_dist) {
            g_log.min_cam_dist = d;
            if (getenv("E_TEST_VERBOSE")) {
                printf("    closest %.2f m: player (%.2f %.2f %.2f) camera (%.2f %.2f %.2f)\n", d,
                       TO_D(pl->body.x), TO_D(pl->body.y), TO_D(pl->body.z), TO_D(p.x), TO_D(p.y),
                       TO_D(p.z));
            }
        }
        if (d < 0.9) g_log.cam_too_close++;
    }
}

/* One frame: update with `held` (pressed derived from the previous frame),
 * render, check. */
static void step_dt(e_engine *e, uint32_t held, e_fx dt)
{
    e_input in;
    int next_y = 0;
    in.held = held;
    in.pressed = held & ~g_prev_held;
    g_prev_held = held;
    e_update(e, &in, dt);
    e_render(e, present_band, &next_y);
    if (next_y != E_SCREEN_H) g_log.bad_bands++;
    if (e_get_stats(e)->tris_dropped != 0) g_log.dropped++;
    g_log.tris_sum += e_get_stats(e)->tris_drawn;
    if (e_get_stats(e)->tris_drawn > g_log.tris_max) g_log.tris_max = e_get_stats(e)->tris_drawn;
    if (e_get_stats(e)->heap_frame_peak > g_log.peak) g_log.peak = e_get_stats(e)->heap_frame_peak;
    check_camera(e);
    g_log.frames++;
}

static void run(e_engine *e, uint32_t held, int frames)
{
    int i;
    for (i = 0; i < frames; i++) step_dt(e, held, DT);
}

static e_engine *start(void)
{
    e_engine *e = e_init(&g_game_data);
    memset(&g_log, 0, sizeof(g_log));
    g_log.min_cam_dist = 1e9;
    g_prev_held = 0;
    return e;
}

/* The invariants of every frame since start(). */
static void check_log(void)
{
    E_CHECK(g_log.frames > 0);
    E_CHECK_EQ_INT(g_log.dropped, 0);
    E_CHECK_EQ_INT(g_log.cam_in_wall, 0);
    E_CHECK_EQ_INT(g_log.cam_too_close, 0);
    E_CHECK_EQ_INT(g_log.bad_bands, 0);
}

/* Puts the player at (x, z) on the floor, facing yaw, camera behind. */
static void place(e_engine *e, double x, double z, e_angle yaw)
{
    g_place(e, FX(x), FX(z), yaw);
    run(e, 0, 1);
}

#define YAW_NORTH ((e_angle)0)
#define YAW_WEST  E_ANGLE_QUARTER
#define YAW_SOUTH E_ANGLE_HALF
#define YAW_EAST  E_ANGLE_3QUARTER

/* ------------------------------------------------------------------------- */

E_TEST(spawn_on_the_floor_camera_behind)
{
    e_engine *e = start();
    const e_actor *p = g_player();
    const e_camera *cam;
    E_REQUIRE(e != NULL);
    cam = e_engine_camera(e);

    E_CHECK_EQ_INT(p->body.x, g_game_data.spawn_pos[0]);
    E_CHECK_EQ_INT(p->body.z, g_game_data.spawn_pos[2]);
    E_CHECK_EQ_INT(p->body.y, e_world_height_at(e_engine_world(e), p->body.x, p->body.z));
    E_CHECK_EQ_INT(p->heading, g_game_data.spawn_yaw);
    E_CHECK(p->body.half_w == G_PLAYER_HALF_W && p->body.height == G_PLAYER_HEIGHT);

    /* Spawn faces south (+Z): the camera is north of the player, above the
     * head, looking slightly down, along the heading. */
    E_CHECK_EQ_INT(g_game_data.spawn_yaw, YAW_SOUTH);
    E_CHECK_NEAR(TO_D(cam->pos.x), TO_D(p->body.x), 0.01);
    E_CHECK(cam->pos.z < p->body.z - E_FX(3));
    E_CHECK(cam->pos.y > p->body.y + G_PLAYER_HEAD);
    E_CHECK((int16_t)cam->pitch < 0 && (int16_t)cam->pitch > -(int16_t)E_ANGLE_DEG(30));
    E_CHECK(abs((int16_t)(e_angle)(cam->yaw - p->heading)) < E_ANGLE_DEG(1));

    run(e, 0, 10);
    write_ppm("game_spawn.ppm");
    E_CHECK_EQ_INT(e_get_stats(e)->instances_drawn > 0, 1);
    check_log();
}

E_TEST(walk_forward_along_the_heading)
{
    e_engine *e = start();
    const e_actor *p = g_player();
    e_fx x0, z0;
    E_REQUIRE(e != NULL);
    x0 = p->body.x;
    z0 = p->body.z;

    run(e, E_BTN_UP, FPS);   /* 1 s south */
    E_CHECK_NEAR(TO_D(p->body.x), TO_D(x0), 0.01);
    E_CHECK_NEAR(TO_D(p->body.z - z0), 4.0 - 4.0 * 4.0 / 24 / 2, 0.15); /* 4 m/s minus the ramp up */
    E_CHECK_EQ_INT(p->speed, G_WALK_SPEED);

    run(e, 0, FPS / 2);      /* stops */
    E_CHECK_EQ_INT(p->speed, 0);

    z0 = p->body.z;
    run(e, E_BTN_DOWN, FPS); /* 1 s back north */
    E_CHECK_NEAR(TO_D(z0 - p->body.z), 3.67, 0.15);
    run(e, 0, FPS / 2);

    z0 = p->body.z;
    run(e, E_BTN_UP | E_BTN_A, FPS); /* run: x1.8 */
    E_CHECK_NEAR(TO_D(p->body.z - z0), 7.2 - 7.2 * 7.2 / 24 / 2, 0.2);
    E_CHECK_NEAR(TO_D(p->body.x), TO_D(x0), 0.01);
    check_log();
}

E_TEST(turning_changes_the_heading)
{
    e_engine *e = start();
    const e_actor *p = g_player();
    const e_camera *cam;
    e_fx x0, z0;
    E_REQUIRE(e != NULL);
    cam = e_engine_camera(e);

    run(e, E_BTN_LEFT, FPS / 2); /* 0.5 s at 180 deg/s: south -> east */
    E_CHECK(abs((int16_t)(e_angle)(p->heading - YAW_EAST)) < E_ANGLE_DEG(2));
    run(e, 0, 2 * FPS);          /* the camera yaw catches up */
    E_CHECK(abs((int16_t)(e_angle)(cam->yaw - p->heading)) < E_ANGLE_DEG(3));
    E_CHECK(cam->pos.x < p->body.x - E_FX(3)); /* behind = west */

    x0 = p->body.x;
    z0 = p->body.z;
    run(e, E_BTN_UP, FPS / 2);
    E_CHECK(p->body.x > x0 + E_FX(1));
    E_CHECK_NEAR(TO_D(p->body.z), TO_D(z0), 0.05);

    run(e, E_BTN_RIGHT, FPS);    /* 180 deg back: east -> west */
    E_CHECK(abs((int16_t)(e_angle)(p->heading - YAW_WEST)) < E_ANGLE_DEG(2));
    check_log();
}

E_TEST(climbs_the_curb)
{
    e_engine *e = start();
    const e_actor *p = g_player();
    E_REQUIRE(e != NULL);

    /* From the road (x 31) east onto the sidewalk (x >= 36, 0.25 m). */
    place(e, 31, 24, YAW_EAST);
    E_CHECK_EQ_INT(p->body.y, 0);
    run(e, E_BTN_UP, 2 * FPS);
    E_CHECK(p->body.x > E_FX(37));
    E_CHECK_EQ_INT(p->body.y, E_FX_FRAC(1, 4));
    E_CHECK(p->body.on_ground);
    /* And back down onto the road. */
    run(e, E_BTN_DOWN, FPS * 3 / 2);
    E_CHECK(p->body.x < E_FX(35));
    E_CHECK_EQ_INT(p->body.y, 0);
    check_log();
}

E_TEST(cannot_walk_through_a_building)
{
    e_engine *e = start();
    const e_actor *p = g_player();
    E_REQUIRE(e != NULL);

    /* Building at cells (22..24, 6..8): x in [44, 50), z in [12, 18). */
    place(e, 40, 15, YAW_EAST);
    run(e, E_BTN_UP | E_BTN_A, 3 * FPS);
    E_CHECK_NEAR(TO_D(p->body.x), 44.0 - 0.25, 0.01);
    E_CHECK_NEAR(TO_D(p->body.z), 15.0, 0.01);
    write_ppm("game_building.ppm");

    /* Walking into it at 30 degrees slides north along the wall: about 2 m to
     * reach it, then 1.65 m along it at sin 30. */
    place(e, 42, 16, (e_angle)(YAW_EAST + E_ANGLE_DEG(30)));
    run(e, E_BTN_UP, FPS);
    E_CHECK_NEAR(TO_D(p->body.x), 44.0 - 0.25, 0.01);
    E_CHECK_NEAR(TO_D(p->body.z), 14.2, 0.15);

    /* Into the south face, from the sidewalk. */
    place(e, 47, 22, YAW_NORTH);
    run(e, E_BTN_UP, 3 * FPS);
    E_CHECK_NEAR(TO_D(p->body.z), 18.0 + 0.25, 0.01);
    check_log();
}

E_TEST(camera_rises_with_a_wall_behind)
{
    e_engine *e = start();
    const g_state *s = g_get_state();
    const e_actor *p = g_player();
    const e_camera *cam;
    E_REQUIRE(e != NULL);
    cam = e_engine_camera(e);

    /* Walk backwards into the west face of the building (x = 44): the camera
     * behind the player would be inside it. */
    place(e, 41, 15, YAW_WEST);
    run(e, E_BTN_DOWN, 3 * FPS);
    E_CHECK_NEAR(TO_D(p->body.x), 44.0 - 0.25, 0.01);
    run(e, 0, FPS);
    E_CHECK(cam->pos.x < E_FX(44));
    E_CHECK(cam->pos.y > p->body.y + G_PLAYER_HEAD + E_FX(1));
    E_CHECK((int16_t)s->cam.elev > (int16_t)G_CAM_ELEV);
    write_ppm("game_wall.ppm");

    /* Walk away: the camera comes back down behind. */
    run(e, E_BTN_UP, 2 * FPS);
    run(e, 0, 3 * FPS);
    E_CHECK(abs((int16_t)(e_angle)(s->cam.elev - G_CAM_ELEV)) < E_ANGLE_DEG(1));
    E_CHECK_NEAR(TO_D(s->cam.dist), TO_D(G_CAM_DIST), 0.05);

    /* Along the wall, the camera turned towards it (orbit 90 deg). */
    place(e, 43.5, 15, YAW_NORTH);
    run(e, E_BTN_L, FPS * 3 / 4); /* 120 deg/s * 0.75 s = 90 deg */
    run(e, 0, 2 * FPS);
    E_CHECK(cam->pos.x < E_FX(44));
    check_log();
}

E_TEST(climbs_the_ramp_and_drops_off)
{
    e_engine *e = start();
    const e_actor *p = g_player();
    e_fx prev, top = E_FX_FRAC(9, 4);
    int i, monotonic = 1;
    E_REQUIRE(e != NULL);

    /* Ramp cells (21..24, 24..25) rise east from 0.25 m to the 2.25 m
     * plateau of cells (24..26, 23..26). */
    place(e, 40, 50, YAW_EAST);
    prev = p->body.y;
    for (i = 0; i < 3 * FPS; i++) {
        run(e, E_BTN_UP, 1);
        if (p->body.y < prev || p->body.y > prev + E_STEP_MAX) monotonic = 0;
        prev = p->body.y;
        if (i == FPS * 3 / 2) write_ppm("game_ramp.ppm");
        if (p->body.x > E_FX(50)) break;
    }
    E_CHECK(monotonic);
    E_CHECK(p->body.x > E_FX(49));
    E_CHECK_EQ_INT(p->body.y, top);
    E_CHECK(p->body.on_ground);
    write_ppm("game_ramp_top.ppm");

    /* Off the east edge of the plateau (x 54): falls back to the sidewalk. */
    run(e, E_BTN_UP, 2 * FPS);
    run(e, 0, FPS);
    E_CHECK(p->body.x > E_FX(54));
    E_CHECK_EQ_INT(p->body.y, E_FX_FRAC(1, 4));
    E_CHECK(p->body.on_ground);

    /* And back down the ramp, walking west. */
    place(e, 50, 49, YAW_WEST);
    run(e, E_BTN_UP, 3 * FPS);
    E_CHECK(p->body.x < E_FX(42));
    E_CHECK_EQ_INT(p->body.y, E_FX_FRAC(1, 4));
    check_log();
}

E_TEST(jump_and_fall_back)
{
    e_engine *e = start();
    const e_actor *p = g_player();
    e_fx y0, peak;
    int i, air_jump_ignored = 1;
    E_REQUIRE(e != NULL);

    run(e, 0, 2);
    y0 = p->body.y;
    peak = y0;
    run(e, E_BTN_B, 1);
    E_CHECK(!p->body.on_ground);
    for (i = 0; i < 2 * FPS; i++) {
        e_fx vy = p->body.vy;
        /* B pressed again in the air (the jump lasts ~0.9 s) does nothing. */
        uint32_t held = (i < 20 && i % 4 == 1) ? E_BTN_B : 0;
        int air = !p->body.on_ground;
        run(e, held, 1);
        if (air && held && !p->body.on_ground && p->body.vy > vy) air_jump_ignored = 0;
        if (p->body.y > peak) peak = p->body.y;
    }
    E_CHECK(air_jump_ignored);
    /* v^2 / 2g = 4.5^2 / 19.62 = 1.03 m (Euler steps lose a little). */
    E_CHECK(peak > y0 + E_FX_FRAC(9, 10) && peak < y0 + E_FX_FRAC(6, 5));
    E_CHECK(p->body.on_ground);
    E_CHECK_EQ_INT(p->body.y, y0);

    /* A running jump onto the sidewalk still lands on it. */
    place(e, 33, 24, YAW_EAST);
    run(e, E_BTN_UP | E_BTN_A, FPS / 3);
    run(e, E_BTN_UP | E_BTN_A | E_BTN_B, FPS);
    run(e, 0, FPS);
    E_CHECK(p->body.on_ground);
    E_CHECK_EQ_INT(p->body.y, E_FX_FRAC(1, 4));
    check_log();
}

E_TEST(orbit_with_l_and_r)
{
    e_engine *e = start();
    const g_state *s = g_get_state();
    const e_actor *p = g_player();
    const e_camera *cam;
    E_REQUIRE(e != NULL);
    cam = e_engine_camera(e);

    run(e, E_BTN_R, FPS * 3 / 4); /* -90 deg orbit offset */
    run(e, 0, 2 * FPS);
    E_CHECK(abs((int16_t)(e_angle)(s->cam.orbit + E_ANGLE_QUARTER)) < E_ANGLE_DEG(3));
    E_CHECK(abs((int16_t)(e_angle)(cam->yaw - (e_angle)(p->heading - E_ANGLE_QUARTER))) <
            E_ANGLE_DEG(3));
    /* Heading south with -90 deg: the camera looks west, from the east. */
    E_CHECK(cam->pos.x > p->body.x + E_FX(3));
    check_log();
}

E_TEST(debug_free_camera)
{
    e_engine *e = start();
    const g_state *s = g_get_state();
    const e_actor *p = g_player();
    e_camera *cam;
    e_vec3 p0, c0;
    E_REQUIRE(e != NULL);
    cam = e_engine_camera(e);

    run(e, 0, 2);
    p0 = e_v3(p->body.x, p->body.y, p->body.z);
    run(e, E_BTN_START, 1);
    E_CHECK(s->debug);
    run(e, 0, 1);
    c0 = cam->pos;
    run(e, E_BTN_UP | E_BTN_A, FPS); /* flies, the player stays */
    E_CHECK_EQ_INT(p->body.x, p0.x);
    E_CHECK_EQ_INT(p->body.z, p0.z);
    E_CHECK(TO_D(cam->pos.z - c0.z) > 6.0); /* 8 m/s forward (south), plus up */
    E_CHECK(cam->pos.y > c0.y + E_FX(5)); /* A rises 8 m/s, the view looks down */
    run(e, E_BTN_LEFT, FPS);
    E_CHECK(abs((int16_t)(e_angle)(cam->yaw - (e_angle)(YAW_SOUTH + E_ANGLE_QUARTER))) <
            E_ANGLE_DEG(3));

    run(e, E_BTN_START, 1);
    E_CHECK(!s->debug);
    E_CHECK(cam->pos.z < p->body.z - E_FX(3)); /* behind the player again */
    check_log();
}

E_TEST(respawn_with_select_in_debug_mode)
{
    e_engine *e = start();
    const e_actor *p = g_player();
    E_REQUIRE(e != NULL);
    run(e, E_BTN_UP | E_BTN_LEFT, FPS);
    E_CHECK(p->body.x != g_game_data.spawn_pos[0]);
    run(e, E_BTN_START, 1);   /* SELECT respawns in debug mode */
    run(e, E_BTN_SELECT, 1);
    run(e, E_BTN_START, 1);
    E_CHECK_EQ_INT(p->body.x, g_game_data.spawn_pos[0]);
    E_CHECK_EQ_INT(p->body.z, g_game_data.spawn_pos[2]);
    E_CHECK_EQ_INT(p->heading, g_game_data.spawn_yaw);
    check_log();
}

/* A long walk around the city: every frame keeps the invariants. */
E_TEST(city_tour_keeps_the_camera_out_of_walls)
{
    static const struct { uint32_t held; int frames; } script[] = {
        { E_BTN_UP | E_BTN_A, 60 },          /* south down the avenue */
        { E_BTN_LEFT, 15 },                  /* east */
        { E_BTN_UP | E_BTN_A, 90 },          /* along the cross street */
        { E_BTN_LEFT, 15 },                  /* north */
        { E_BTN_UP, 120 },                   /* between the buildings */
        { E_BTN_UP | E_BTN_L, 60 },
        { E_BTN_RIGHT | E_BTN_UP, 40 },
        { E_BTN_UP | E_BTN_B, 30 },
        { E_BTN_DOWN, 90 },
        { E_BTN_R, 90 },
        { E_BTN_LEFT | E_BTN_UP | E_BTN_A, 120 },
        { E_BTN_UP | E_BTN_A, 150 },
        { E_BTN_RIGHT, 20 },
        { E_BTN_UP | E_BTN_A, 150 },
        { E_BTN_DOWN | E_BTN_L, 120 },
        { E_BTN_UP | E_BTN_A | E_BTN_B, 200 },
    };
    e_engine *e = start();
    const g_state *s = g_get_state();
    unsigned k;
    E_REQUIRE(e != NULL);

    for (k = 0; k < E_ARRAY_COUNT(script); k++) run(e, script[k].held, script[k].frames);

    /* Hug each building of the map, walking backwards around it with the
     * camera behind (and so towards the walls). */
    {
        static const double spots[][2] = {
            { 7, 17 }, { 17, 12 }, { 3, 12 }, { 43, 12 }, { 51, 19 }, { 13, 43 },
            { 3, 53 }, { 15, 51 }, { 22.5, 57 }, { 53, 56 }, { 63, 58 }, { 56, 63 },
            { 1, 1 }, { 63, 1 }, { 1, 63 }, { 63, 63 },
        };
        static const e_angle yaws[] = { YAW_NORTH, YAW_EAST, YAW_SOUTH, YAW_WEST };
        unsigned i, j;
        for (i = 0; i < E_ARRAY_COUNT(spots); i++) {
            for (j = 0; j < E_ARRAY_COUNT(yaws); j++) {
                place(e, spots[i][0], spots[i][1], yaws[j]);
                run(e, E_BTN_DOWN, FPS);
                run(e, E_BTN_LEFT, FPS / 2);
                run(e, E_BTN_DOWN | E_BTN_RIGHT, FPS / 2);
                run(e, E_BTN_L, FPS / 2);
            }
        }
    }
    printf("  tour: %ld frames, closest camera %.2f m from the head; tris drawn mean %.0f max %lu; "
           "heap persistent %u + frame peak %lu\n",
           g_log.frames, g_log.min_cam_dist, (double)g_log.tris_sum / (double)g_log.frames,
           g_log.tris_max, e_get_stats(e)->heap_persistent_used, g_log.peak);
    E_CHECK(s->frames > 3000);
    check_log();
}

/* The lag gives about the same camera for different frame rates. */
E_TEST(camera_lag_is_frame_rate_independent)
{
    e_vec3 p[2];
    int r;
    for (r = 0; r < 2; r++) {
        int fps = r == 0 ? 60 : 15, i;
        e_engine *e = start();
        E_REQUIRE(e != NULL);
        for (i = 0; i < fps; i++) step_dt(e, E_BTN_UP | E_BTN_LEFT, E_FX_FRAC(1, fps));
        for (i = 0; i < fps / 4; i++) step_dt(e, E_BTN_UP, E_FX_FRAC(1, fps));
        p[r] = e_vec3_sub(e_engine_camera(e)->pos,
                          e_v3(g_player()->body.x, g_player()->body.y, g_player()->body.z));
        check_log();
    }
    E_CHECK_NEAR(TO_D(p[0].x), TO_D(p[1].x), 0.4);
    E_CHECK_NEAR(TO_D(p[0].y), TO_D(p[1].y), 0.2);
    E_CHECK_NEAR(TO_D(p[0].z), TO_D(p[1].z), 0.4);
}
