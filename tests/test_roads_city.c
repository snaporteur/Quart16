/*
 * test_roads_city.c - the road graph of the city (city/data.c): drives a
 * point along random lane transitions and checks that it never leaves the road
 * cells, and that the lane queries agree with the graph everywhere.
 * test_roads.c covers the queries in detail on the small map.
 */
#include "e_test.h"
#include "e_roads.h"

/* The generated city data is not linked into the tests: build it here. */
#include "city/data.c"

#include <math.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))

static const e_game_data *D = &g_game_data;

static int on_road(e_fx x, e_fx z)
{
    int32_t cx = x >> 17, cz = z >> 17; /* 2 m cells */
    const e_chunk *ch;
    if (x < 0 || z < 0 || cx >= D->chunks_w * E_CHUNK_CELLS || cz >= D->chunks_h * E_CHUNK_CELLS)
        return 0;
    ch = &D->chunks[(cz / E_CHUNK_CELLS) * D->chunks_w + cx / E_CHUNK_CELLS];
    return ch->cells[(cz % E_CHUNK_CELLS) * E_CHUNK_CELLS + cx % E_CHUNK_CELLS].ground ==
           DATA_GROUND_ROAD;
}

/* Drives `steps` random transitions from `lane` (see test_roads.c). Returns
 * the number of samples off the road; counts the distinct lanes and turns. */
static int drive(int lane, int steps, uint32_t seed, int *visited, int turns[4])
{
    static unsigned char seen[DATA_ROAD_LANE_COUNT];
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
        e_road_lane_info_get(D, lane, &a);
        for (s = 0; s <= a.length; s += E_FX_ONE / 4) {
            e_fx x, z;
            e_road_lane_point(D, lane, s, &x, &z, NULL);
            off += !on_road(x, z);
        }
        seed = seed * 1103515245u + 12345u;
        next = e_road_next_lane(D, lane, seed >> 16);
        if (next < 0 || next >= DATA_ROAD_LANE_COUNT) return off + 1000;
        turns[e_road_turn(D, lane, next)]++;
        e_road_lane_info_get(D, next, &b);
        for (i = 0; i <= 64; i++) {
            e_fx x = a.x1 + (e_fx)(((int64_t)(b.x0 - a.x1) * i) / 64);
            e_fx z = a.z1 + (e_fx)(((int64_t)(b.z0 - a.z1) * i) / 64);
            off += !on_road(x, z);
        }
        lane = next;
    }
    return off;
}

E_TEST(city_has_a_graph)
{
    E_REQUIRE(D->roads != NULL);
    E_CHECK_EQ_INT(e_road_lane_count(D), DATA_ROAD_LANE_COUNT);
    E_CHECK_EQ_INT(e_road_node_count(D), DATA_ROAD_NODE_COUNT);
    E_CHECK(DATA_ROAD_LANE_COUNT > 100);
}

E_TEST(random_drives_stay_on_the_road)
{
    uint32_t seed;
    int total_visited = 0;
    for (seed = 1; seed <= 8; seed++) {
        int visited = 0, turns[4] = { 0, 0, 0, 0 };
        int start = (int)((seed * 37u) % DATA_ROAD_LANE_COUNT);
        E_CHECK_EQ_INT(drive(start, 200, seed, &visited, turns), 0);
        /* Junctions get crossed in every way; U-turns only at the dead ends. */
        E_CHECK(turns[E_ROAD_STRAIGHT] > 0 && turns[E_ROAD_LEFT] > 0 && turns[E_ROAD_RIGHT] > 0);
        E_CHECK(turns[E_ROAD_UTURN] < 20);
        if (visited > total_visited) total_visited = visited;
    }
    E_CHECK(total_visited > DATA_ROAD_LANE_COUNT / 3);
}

/* The nearest lane to any point of a lane, facing its way, is that lane. */
E_TEST(nearest_lane_finds_every_lane)
{
    int i;
    for (i = 0; i < DATA_ROAD_LANE_COUNT; i++) {
        e_fx x, z, along = -1;
        e_angle h;
        e_fx len = e_road_lane_point(D, i, 0, NULL, NULL, NULL);
        e_road_lane_point(D, i, len / 2, &x, &z, &h);
        E_CHECK_EQ_INT(e_road_nearest_lane(D, x, 0, z, h, FX(3), &along), i);
        E_CHECK_EQ_INT(along, len / 2);
        /* Facing the other way: its reverse. */
        E_CHECK_EQ_INT(e_road_nearest_lane(D, x, 0, z, (e_angle)(h + 0x8000u), FX(5), NULL),
                       e_road_lane_at(D, i)->reverse);
    }
}

/* Every node has an exit for every lane arriving, and lanes leaving a node
 * start inside its area. */
E_TEST(nodes_have_exits)
{
    int i;
    for (i = 0; i < DATA_ROAD_LANE_COUNT; i++) {
        const e_road_lane *l = e_road_lane_at(D, i);
        const e_road_node *n = e_road_node_at(D, l->from);
        int32_t ex = (int32_t)l->x0 - n->x, ez = (int32_t)l->z0 - n->z;
        E_CHECK(e_road_exit_count(D, i) >= 1);
        E_CHECK(ex >= -(int32_t)n->radius && ex <= n->radius && ez >= -(int32_t)n->radius &&
                ez <= n->radius);
    }
}

/* Following the routes from any lane leads to any node, and no way is longer
 * than the number of nodes. */
E_TEST(routes_lead_everywhere)
{
    int lane, node, longest = 0;
    for (lane = 0; lane < DATA_ROAD_LANE_COUNT; lane++) {
        for (node = 0; node < DATA_ROAD_NODE_COUNT; node++) {
            int at = lane, steps = 0;
            while (e_road_lane_at(D, at)->to != node && steps <= DATA_ROAD_NODE_COUNT) {
                at = e_road_lane_towards(D, at, node);
                E_REQUIRE(at != E_ROAD_NONE);
                steps++;
            }
            E_CHECK(e_road_lane_at(D, at)->to == node);
            if (steps > longest) longest = steps;
        }
    }
    printf("  longest way: %d junctions\n", longest);
    E_CHECK_EQ_INT(e_road_lane_towards(D, 0, DATA_ROAD_NODE_COUNT), E_ROAD_NONE);
}
