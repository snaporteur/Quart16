/*
 * test_roads.c - the road graph queries of e_roads.h on the small
 * test map (generated small/data.c): a crossing of two 8 m roads, one junction in
 * the middle and four dead ends at the map edges.
 *
 * It also renders the car and pedestrian prefabs next to the player. Set
 * E_TEST_PPM_DIR to a directory to save the frame as prefabs.ppm:
 *     E_TEST_PPM_DIR=/tmp ./build/test_roads
 */
#include "e_test.h"
#include "e_engine.h"
#include "e_roads.h"

/* The generated sample data is not linked into the tests: build it here. */
#include "small/data.c"

#include <math.h>

E_TEST_GAME_STUBS()

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)

static const e_game_data *D = &g_game_data;

/* Is the world point (x, z) on a road cell? */
static int on_road(const e_game_data *d, e_fx x, e_fx z)
{
    int32_t cx = x >> 17, cz = z >> 17; /* 2 m cells */
    const e_chunk *ch;
    if (x < 0 || z < 0 || cx >= d->chunks_w * E_CHUNK_CELLS || cz >= d->chunks_h * E_CHUNK_CELLS)
        return 0;
    ch = &d->chunks[(cz / E_CHUNK_CELLS) * d->chunks_w + cx / E_CHUNK_CELLS];
    return ch->cells[(cz % E_CHUNK_CELLS) * E_CHUNK_CELLS + cx % E_CHUNK_CELLS].ground ==
           DATA_GROUND_ROAD;
}

/*
 * Drives a point along `steps` random lane transitions from lane `lane`: along
 * each lane every 0.25 m, then straight through the end node to the start of
 * the next lane. Returns the number of sampled points off the road (0 is the
 * goal); `*visited` counts the distinct lanes driven.
 */
static int drive(const e_game_data *d, int lane, int steps, uint32_t seed, int *visited)
{
    static unsigned char seen[4096];
    int off = 0, k;
    memset(seen, 0, sizeof(seen));
    *visited = 0;
    for (k = 0; k < steps; k++) {
        e_road_lane_info a, b;
        int next, i;
        e_fx s;
        if (!seen[lane]) {
            seen[lane] = 1;
            (*visited)++;
        }
        e_road_lane_info_get(d, lane, &a);
        for (s = 0; s <= a.length; s += E_FX_ONE / 4) {
            e_fx x, z;
            e_road_lane_point(d, lane, s, &x, &z, NULL);
            off += !on_road(d, x, z);
        }
        seed = seed * 1103515245u + 12345u;
        next = e_road_next_lane(d, lane, seed >> 16);
        if (next < 0 || next >= e_road_lane_count(d)) return off + 1000;
        /* The junction crossing (or the U-turn), 32 samples. */
        e_road_lane_info_get(d, next, &b);
        for (i = 0; i <= 32; i++) {
            e_fx x = a.x1 + (e_fx)(((int64_t)(b.x0 - a.x1) * i) / 32);
            e_fx z = a.z1 + (e_fx)(((int64_t)(b.z0 - a.z1) * i) / 32);
            off += !on_road(d, x, z);
        }
        lane = next;
    }
    return off;
}

/* ------------------------------------------------------------------------- */

E_TEST(graph_is_present)
{
    E_CHECK_EQ_INT(D->version, E_ASSETS_VERSION);
    E_REQUIRE(D->roads != NULL);
    E_CHECK_EQ_INT(e_road_node_count(D), DATA_ROAD_NODE_COUNT);
    E_CHECK_EQ_INT(e_road_lane_count(D), DATA_ROAD_LANE_COUNT);
    E_CHECK_EQ_INT(e_road_node_count(D), 5);
    E_CHECK_EQ_INT(e_road_lane_count(D), 8);
    /* The junction in the middle, 4 exits; the dead ends have 1. */
    E_CHECK_EQ_INT(e_road_node_at(D, 2)->nout, 4);
    E_CHECK(e_road_node_at(D, 2)->flags & E_ROAD_NODE_JUNCTION);
    E_CHECK(e_road_node_at(D, 0)->flags & E_ROAD_NODE_DEAD_END);
    E_CHECK_EQ_INT(E_ROAD_POS_TO_FX(e_road_node_at(D, 2)->x), FX(32));
    /* The prefab and ground macros: one prefab per object file, in
     * alphabetical order. */
    E_CHECK_EQ_INT(DATA_PREFAB_CAR, 5);
    E_CHECK_EQ_INT(DATA_PREFAB_PEDESTRIAN, 9);
    E_CHECK_EQ_INT(DATA_PREFAB_COUNT, 16);
    E_CHECK(DATA_GROUND_SIDEWALK != DATA_GROUND_ROAD);
}

E_TEST(no_graph_means_no_lane)
{
    e_game_data d = g_game_data;
    d.roads = NULL;
    E_CHECK_EQ_INT(e_road_lane_count(&d), 0);
    E_CHECK_EQ_INT(e_road_nearest_lane(&d, FX(31), 0, FX(24), 0x8000u, FX(8), NULL), E_ROAD_NONE);
    E_CHECK_EQ_INT(e_road_next_lane(&d, 0, 0), E_ROAD_NONE);
}

E_TEST(nearest_lane)
{
    e_fx along = -1;
    int l;
    /* At the spawn point (31, 24) facing south: the southbound lane, which runs
     * 2 m west of the centre line (x = 30 m) from the north dead end (z = 4). */
    l = e_road_nearest_lane(D, FX(31), 0, FX(24), 0x8000u, FX(8), &along);
    E_REQUIRE(l >= 0);
    E_CHECK_EQ_INT(e_road_lane_at(D, l)->heading, 0x8000u);
    E_CHECK_EQ_INT(E_ROAD_POS_TO_FX(e_road_lane_at(D, l)->x0), FX(30));
    E_CHECK_EQ_INT(along, FX(20));
    /* Facing north: the northbound lane on the east side, 4 m from its start. */
    l = e_road_nearest_lane(D, FX(31), 0, FX(24), 0, FX(8), &along);
    E_REQUIRE(l >= 0);
    E_CHECK_EQ_INT(e_road_lane_at(D, l)->heading, 0);
    E_CHECK_EQ_INT(E_ROAD_POS_TO_FX(e_road_lane_at(D, l)->x0), FX(34));
    E_CHECK_EQ_INT(along, FX(4));
    /* 30 degrees off still finds the southbound lane; 70 degrees does not. */
    l = e_road_nearest_lane(D, FX(31), 0, FX(24), (e_angle)(0x8000u + E_ANGLE_DEG(30)), FX(8), NULL);
    E_REQUIRE(l >= 0);
    E_CHECK_EQ_INT(e_road_lane_at(D, l)->heading, 0x8000u);
    l = e_road_nearest_lane(D, FX(31), 0, FX(24), (e_angle)(0x8000u + E_ANGLE_DEG(70)), FX(8), NULL);
    E_CHECK(l < 0 || e_road_lane_at(D, l)->heading != 0x8000u);
    /* Facing east from there: the eastbound lanes are 10.4 m away or more. */
    E_CHECK_EQ_INT(e_road_nearest_lane(D, FX(31), 0, FX(24), 0xC000u, FX(8), NULL), E_ROAD_NONE);
    l = e_road_nearest_lane(D, FX(31), 0, FX(24), 0xC000u, FX(12), &along);
    E_REQUIRE(l >= 0);
    E_CHECK_EQ_INT(e_road_lane_at(D, l)->heading, 0xC000u);
    E_CHECK_EQ_INT(along, FX(24)); /* the end of the western branch, at x = 28 */
    /* Far off the map: nothing; a huge radius is clamped, not overflowed. */
    E_CHECK_EQ_INT(e_road_nearest_lane(D, FX(-500), 0, FX(-500), 0, FX(8), NULL), E_ROAD_NONE);
    E_CHECK(e_road_nearest_lane(D, FX(-500), 0, FX(-500), 0x8000u, FX(30000), NULL) >= 0);
    E_CHECK_EQ_INT(e_road_nearest_lane(D, FX(31), 0, FX(24), 0x8000u, -1, NULL), E_ROAD_NONE);
}

E_TEST(lane_points)
{
    int l = e_road_nearest_lane(D, FX(31), 0, FX(24), 0x8000u, FX(8), NULL);
    e_fx x, z, len;
    e_angle h = 0;
    e_road_lane_info info;
    E_REQUIRE(l >= 0);
    len = e_road_lane_point(D, l, FX(10), &x, &z, &h);
    E_CHECK_EQ_INT(len, FX(24));
    E_CHECK_EQ_INT(x, FX(30));
    E_CHECK_EQ_INT(z, FX(14));
    E_CHECK_EQ_INT(h, 0x8000u);
    /* Clamped to the lane. */
    e_road_lane_point(D, l, FX(100), &x, &z, NULL);
    E_CHECK_EQ_INT(z, FX(28));
    e_road_lane_point(D, l, -FX(5), NULL, &z, NULL);
    E_CHECK_EQ_INT(z, FX(4));
    /* The cached geometry agrees. */
    e_road_lane_info_get(D, l, &info);
    E_CHECK_EQ_INT(info.x0, FX(30));
    E_CHECK_EQ_INT(info.z0, FX(4));
    E_CHECK_EQ_INT(info.x1, FX(30));
    E_CHECK_EQ_INT(info.z1, FX(28));
    E_CHECK_EQ_INT(info.dx, 0);
    E_CHECK_EQ_INT(info.dz, E_FX_ONE);
    E_CHECK_EQ_INT(info.length, FX(24));
    E_CHECK_EQ_INT(info.width, FX(4));
    E_CHECK_EQ_INT(info.heading, 0x8000u);
    E_CHECK_EQ_INT(info.to, 2);
    E_CHECK_EQ_INT(e_road_lane_length(D, l), FX(24));
}

E_TEST(next_lane)
{
    int south = e_road_nearest_lane(D, FX(31), 0, FX(24), 0x8000u, FX(8), NULL);
    int north = e_road_nearest_lane(D, FX(33), 0, FX(24), 0, FX(8), NULL);
    int seen[8] = { 0 };
    unsigned c;
    E_REQUIRE(south >= 0 && north >= 0);
    E_CHECK_EQ_INT(e_road_lane_at(D, south)->reverse, north);
    /* At the junction: three exits, never the U-turn; choice is modulo 3. */
    E_CHECK_EQ_INT(e_road_exit_count(D, south), 3);
    for (c = 0; c < 3; c++) {
        int n = e_road_next_lane(D, south, c);
        E_REQUIRE(n >= 0 && n < 8);
        E_CHECK(n != north);
        E_CHECK_EQ_INT(e_road_lane_at(D, n)->from, e_road_lane_at(D, south)->to);
        seen[n]++;
        E_CHECK_EQ_INT(e_road_next_lane(D, south, c + 3), n);
    }
    {
        int distinct = 0, i;
        for (i = 0; i < 8; i++) distinct += seen[i] == 1;
        E_CHECK_EQ_INT(distinct, 3);
    }
    /* Turns, seen from a car driving south: east is a left turn, west a right. */
    for (c = 0; c < 3; c++) {
        int n = e_road_next_lane(D, south, c);
        e_angle h = e_road_lane_at(D, n)->heading;
        e_road_turn_kind t = e_road_turn(D, south, n);
        if (h == 0x8000u) E_CHECK_EQ_INT(t, E_ROAD_STRAIGHT);
        else if (h == 0xC000u) E_CHECK_EQ_INT(t, E_ROAD_LEFT);
        else if (h == 0x4000u) E_CHECK_EQ_INT(t, E_ROAD_RIGHT);
        else E_CHECK(0);
    }
    E_CHECK_EQ_INT(e_road_turn(D, south, north), E_ROAD_UTURN);
    /* At the north dead end the northbound lane turns back south. */
    E_CHECK_EQ_INT(e_road_exit_count(D, north), 1);
    E_CHECK_EQ_INT(e_road_next_lane(D, north, 0), south);
    E_CHECK_EQ_INT(e_road_next_lane(D, north, 12345), south);
    E_CHECK_EQ_INT(e_road_next_lane(D, -1, 0), E_ROAD_NONE);
    E_CHECK_EQ_INT(e_road_next_lane(D, 8, 0), E_ROAD_NONE);
}

E_TEST(every_lane_and_node_is_consistent)
{
    int i, n = e_road_lane_count(D);
    for (i = 0; i < n; i++) {
        const e_road_lane *l = e_road_lane_at(D, i);
        const e_road_lane *r = e_road_lane_at(D, l->reverse);
        const e_road_node *from = e_road_node_at(D, l->from);
        E_CHECK_EQ_INT(r->reverse, i);
        E_CHECK(i >= from->first_lane && i < from->first_lane + from->nout);
        E_CHECK(on_road(D, E_ROAD_POS_TO_FX(l->x0), E_ROAD_POS_TO_FX(l->z0)));
        E_CHECK(on_road(D, E_ROAD_POS_TO_FX(l->x1), E_ROAD_POS_TO_FX(l->z1)));
    }
}

E_TEST(random_drive_stays_on_the_road)
{
    int visited = 0;
    int l = e_road_nearest_lane(D, FX(31), 0, FX(24), 0x8000u, FX(8), NULL);
    E_REQUIRE(l >= 0);
    E_CHECK_EQ_INT(drive(D, l, 200, 1u, &visited), 0);
    E_CHECK_EQ_INT(visited, 8); /* every lane of the crossing */
}

/* ------------------------------------------------------------------------- */
/* The car and pedestrian prefabs                                            */
/* ------------------------------------------------------------------------- */

static e_color g_frame[E_SCREEN_W * E_SCREEN_H];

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

/* Counts the pixels of the frame that are mostly blue (the car body). */
static int blue_pixels(void)
{
    int i, n = 0;
    for (i = 0; i < E_SCREEN_W * E_SCREEN_H; i++) {
        int r = E_COLOR_R8(g_frame[i]), g = E_COLOR_G8(g_frame[i]), b = E_COLOR_B8(g_frame[i]);
        n += b > 120 && b > r + 60 && b > g + 30;
    }
    return n;
}

E_TEST(car_and_pedestrian_prefabs)
{
    const e_prefab *car = &D->prefabs[DATA_PREFAB_CAR];
    const e_prefab *ped = &D->prefabs[DATA_PREFAB_PEDESTRIAN];
    const e_prefab *player = &D->prefabs[DATA_PREFAB_PLAYER];
    const e_mesh *m = car->mesh[E_LOD_FULL];
    e_engine *e;
    e_camera *cam;
    int blue;

    /* The car: < 30 triangles, 1.8 x 1.4 x 4.2 m, centred, on the ground. */
    E_CHECK(m->nfaces < 30);
    E_CHECK_NEAR(m->bbox_max.x - m->bbox_min.x, 1.8 * 256, 2); /* 8.8, each side rounded */
    E_CHECK_NEAR(m->bbox_max.y - m->bbox_min.y, 1.4 * 256, 2);
    E_CHECK_NEAR(m->bbox_max.z - m->bbox_min.z, 4.2 * 256, 2);
    E_CHECK_EQ_INT(m->bbox_min.y, 0);
    /* Its front (the windscreen, the face of another material) points to -Z. */
    {
        int i, front = 0;
        uint8_t body = m->faces[0].material;
        for (i = 0; i < m->nfaces; i++) {
            if (m->faces[i].material != body) {
                E_CHECK(m->faces[i].n[2] < -64 && m->faces[i].n[1] > 0);
                front++;
            }
        }
        E_CHECK_EQ_INT(front, 2);
    }
    /* The pedestrian is the player's box. */
    E_CHECK_EQ_INT(ped->mesh[E_LOD_FULL]->nfaces, player->mesh[E_LOD_FULL]->nfaces);
    E_CHECK_EQ_INT(ped->mesh[E_LOD_FULL]->bbox_max.y, player->mesh[E_LOD_FULL]->bbox_max.y);

    /* A frame: cars facing north, east and south-west on the crossing, the
     * player and a pedestrian between them, seen from the south-east. */
    e = e_init(D);
    E_REQUIRE(e != NULL);
    cam = e_engine_camera(e);
    cam->pos = e_v3(FX(40), FX(4), FX(42));
    e_camera_look_at(cam, e_v3(FX(32), FX(0.8), FX(32)));
    e_draw_prefab(e, DATA_PREFAB_CAR, e_v3(FX(30), 0, FX(30)), 0);
    e_draw_prefab(e, DATA_PREFAB_CAR, e_v3(FX(34), 0, FX(35)), 0xC000u);
    e_draw_prefab(e, DATA_PREFAB_CAR, e_v3(FX(36), 0, FX(29)), 0xA000u);
    e_draw_prefab(e, DATA_PLAYER_PREFAB, e_v3(FX(33), 0, FX(31)), 0x8000u);
    e_draw_prefab(e, DATA_PREFAB_PEDESTRIAN, e_v3(FX(32), 0, FX(32)), 0x2000u);
    e_render(e, present_band, NULL);
    write_ppm("prefabs.ppm");
    blue = blue_pixels();
    E_CHECK(blue > 2000);
}
