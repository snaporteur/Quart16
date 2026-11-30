/*
 * e_roads.h - queries on the road graph of the game data.
 *
 * The road graph (e_road_graph in e_assets.h) is compiled from the nodes and
 * links of the scene's traffic file. It lives in flash; these queries read it in
 * place, keep no state and allocate nothing. All maths is fixed point, with no
 * division in any loop.
 *
 * World units are those of e_assets.h: e_fx metres, X east, Z south, yaw-like
 * headings (0 faces -Z, counter-clockwise seen from above, forward vector
 * (-sin h, -cos h)).
 *
 * ---------------------------------------------------------------------------
 * Following lanes (how an AI driver uses this)
 * ---------------------------------------------------------------------------
 *   1. Once, when the car spawns or loses its way:
 *          lane = e_road_nearest_lane(data, x, y, z, yaw, E_FX(8), &s);
 *   2. On entering a lane, cache its geometry (a few multiplies, then nothing
 *      to look up per frame):
 *          e_road_lane_info_get(data, lane, &info);
 *      Each frame, advance s by speed * dt and steer towards a point a little
 *      ahead, info.x0 + s' * info.dx (s' = s + look-ahead); or call
 *      e_road_lane_point(data, lane, s', &tx, &tz, NULL), which is the same.
 *   3. When s reaches info.length, pick the next lane once:
 *          next = e_road_next_lane(data, lane, random);
 *      or, to go somewhere, e_road_lane_towards(data, lane, node). Then drive
 *      from the end of `lane` (info.x1, info.z1) to the start of `next`, inside
 *      the radius of the end node. e_road_turn says whether it is a left or
 *      right turn, straight on or a U-turn (to slow down before turning).
 * Every function accepts data without a graph (data->roads == NULL): there are
 * then no lanes, and the queries return E_ROAD_NONE.
 */
#ifndef E_ROADS_H
#define E_ROADS_H

#include "e_types.h"
#include "e_assets.h"

/* "No lane" result. */
#define E_ROAD_NONE (-1)

/* e_road_nearest_lane only considers lanes within this many metres of height, so
 * that a bridge is not the road under it. */
#define E_ROAD_LEVEL_M 3

/* e_road_nearest_lane only considers lanes whose direction is within 60
 * degrees of the requested heading: cos 60 = 0.5 in Q14. */
#define E_ROAD_HEADING_COS_MIN (E_ROAD_DIR_ONE / 2)

/* e_road_nearest_lane clamps its search radius to this (it bounds the integer
 * arithmetic). */
#define E_ROAD_MAX_QUERY E_FX(E_ROAD_MAX_LANE_M)

/* Kind of turn from one lane to the next (e_road_turn). */
typedef enum e_road_turn_kind {
    E_ROAD_STRAIGHT = 0,  /* heading change within 45 degrees */
    E_ROAD_LEFT = 1,      /* more, counter-clockwise */
    E_ROAD_RIGHT = 2,     /* more, clockwise */
    E_ROAD_UTURN = 3      /* back on the same road */
} e_road_turn_kind;

/*
 * The geometry of one lane in world units, for a driver to cache on entering
 * the lane (e_road_lane_info_get). Owned by the caller.
 */
typedef struct e_road_lane_info {
    e_fx x0, z0;        /* start point, metres */
    e_fx x1, z1;        /* end point, metres */
    e_fx dx, dz;        /* unit direction of travel (e_fx, |d| = 1) */
    e_fx length;        /* metres */
    e_fx width;         /* lane width, metres (the lane is centred on the line) */
    e_angle heading;    /* direction of travel as a yaw */
    e_fx speed;         /* limit, m/s; 0: none */
    uint16_t to;        /* end node */
} e_road_lane_info;

/* ------------------------------------------------------------------------- */
/* Access to the graph                                                       */
/* ------------------------------------------------------------------------- */

/* Number of lanes of the game's road graph (0 without a graph). */
static E_INLINE int e_road_lane_count(const e_game_data *d)
{
    return d->roads != NULL ? (int)d->roads->nlanes : 0;
}

/* Number of nodes of the game's road graph (0 without a graph). */
static E_INLINE int e_road_node_count(const e_game_data *d)
{
    return d->roads != NULL ? (int)d->roads->nnodes : 0;
}

/* Lane `lane`, 0 <= lane < e_road_lane_count(d) (asserted in debug). */
static E_INLINE const e_road_lane *e_road_lane_at(const e_game_data *d, int lane)
{
    E_ASSERT(lane >= 0 && lane < e_road_lane_count(d));
    return &d->roads->lanes[lane];
}

/* Node `node`, 0 <= node < e_road_node_count(d) (asserted in debug). */
static E_INLINE const e_road_node *e_road_node_at(const e_game_data *d, int node)
{
    E_ASSERT(node >= 0 && node < e_road_node_count(d));
    return &d->roads->nodes[node];
}

/* Length of a lane, e_fx metres. */
static E_INLINE e_fx e_road_lane_length(const e_game_data *d, int lane)
{
    return E_ROAD_POS_TO_FX(e_road_lane_at(d, lane)->length);
}

/* ------------------------------------------------------------------------- */
/* Queries                                                                   */
/* ------------------------------------------------------------------------- */

/*
 * The lane a car at (x, y, z) facing `heading` should drive: among the lanes whose
 * direction is within 60 degrees of `heading` (E_ROAD_HEADING_COS_MIN), the one
 * whose centre line passes closest to (x, z), at most `max_dist` away (clamped
 * to E_ROAD_MAX_QUERY). On a tie, the better aligned lane wins, then the lower
 * index. Returns the lane, or E_ROAD_NONE when none qualifies.
 * If `along` is not NULL it receives the distance along the lane of the point
 * of its centre line closest to (x, z), in [0, length]: where to start driving
 * it.
 * Cost: the lanes of the chunks in reach (a few integer multiplies each); call
 * it on spawn, not every frame.
 */
int e_road_nearest_lane(const e_game_data *d, e_fx x, e_fx y, e_fx z, e_angle heading,
                        e_fx max_dist, e_fx *along);

/*
 * The point at distance `dist` along a lane (clamped to [0, length]), and the
 * heading there (the lane's heading: lanes are straight). Each output may be
 * NULL. Returns the lane length, e_fx metres. Two multiplies; no lookup beyond
 * the lane.
 */
e_fx e_road_lane_point(const e_game_data *d, int lane, e_fx dist, e_fx *x,
                       e_fx *z, e_angle *heading);

/* Fills `out` with the geometry of a lane, in world units. */
void e_road_lane_info_get(const e_game_data *d, int lane, e_road_lane_info *out);

/* Height of a lane at distance `dist` along it. */
e_fx e_road_lane_height(const e_game_data *d, int lane, e_fx dist);

/* Number of choices e_road_next_lane has at the end of `lane`, >= 1. */
int e_road_exit_count(const e_game_data *d, int lane);

/*
 * The lane to take at the end of `lane`. `choice` picks one of the
 * e_road_exit_count(d, lane) exits, modulo their count, so any random number
 * will do. A U-turn is an exit only where there is no other.
 * Returns E_ROAD_NONE only for an invalid `lane`.
 */
int e_road_next_lane(const e_game_data *d, int lane, unsigned choice);

/* The lane to take at the end of `lane` to reach `node` the soonest (the first
 * exit when `lane` ends there), or E_ROAD_NONE when it does not lead there. One
 * byte read: routes are computed by the compiler. */
int e_road_lane_towards(const e_game_data *d, int lane, int node);

/* The lanes over chunk c (row-major index): *lanes receives the list, the result
 * is their number. */
int e_road_chunk_lanes(const e_game_data *d, int c, const uint16_t **lanes);

/* The kind of turn from lane `from` into lane `to` (e_road_turn_kind). */
e_road_turn_kind e_road_turn(const e_game_data *d, int from, int to);

#endif /* E_ROADS_H */
