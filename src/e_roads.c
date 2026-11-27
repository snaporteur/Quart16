/*
 * e_roads.c - queries on the road graph (see e_roads.h).
 *
 * The lane search works in integer road units (E_ROAD_POS, 1/16 m) and Q14
 * directions. Every intermediate is bounded so that it fits in 32 bits:
 *   - the search radius r is at most E_ROAD_MAX_QUERY (1024 m = 16384 units)
 *     and a lane at most E_ROAD_MAX_LANE_M long (16384 units);
 *   - a lane is only measured once the point is inside its bounding box grown
 *     by r, so the point is at most 32768 units from any point of the lane;
 *   - a projection is then a sum of two products of at most 32768 * 16384
 *     (2^29), and a squared distance a sum of two squares of at most 2^15,
 *     computed in uint32_t.
 */
#include "e_roads.h"
#include "e_math.h"

/* e_fx -> road units (1/16 m), rounding toward minus infinity. */
#define E_ROAD_FX_TO_POS_SHIFT (E_FX_SHIFT - E_ROAD_POS_SHIFT)

E_STATIC_ASSERT((int32_t)E_ROAD_MAX_LANE_M * E_ROAD_POS_ONE <= 16384,
                road_lanes_fit_the_search_arithmetic);

static E_INLINE int32_t e__road_abs(int32_t v) { return v < 0 ? -v : v; }

int e_road_nearest_lane(const e_game_data *d, e_fx x, e_fx z, e_angle heading,
                        e_fx max_dist, e_fx *along)
{
    const e_road_graph *g = d->roads;
    const e_road_lane *best_lane = NULL;
    uint32_t best_d2 = 0;
    int32_t best_dot = 0;
    int best = E_ROAD_NONE;
    int32_t px, pz, r, hx, hz;
    uint32_t r2;
    int i, n;

    if (g == NULL || max_dist < 0) {
        return E_ROAD_NONE;
    }
    if (max_dist > E_ROAD_MAX_QUERY) {
        max_dist = E_ROAD_MAX_QUERY;
    }
    px = x >> E_ROAD_FX_TO_POS_SHIFT;
    pz = z >> E_ROAD_FX_TO_POS_SHIFT;
    r = (max_dist + (1 << E_ROAD_FX_TO_POS_SHIFT) - 1) >> E_ROAD_FX_TO_POS_SHIFT;
    r2 = (uint32_t)r * (uint32_t)r;
    /* Forward vector of the heading, Q14. */
    hx = -(e_sin(heading) >> (E_FX_SHIFT - E_ROAD_DIR_SHIFT));
    hz = -(e_cos(heading) >> (E_FX_SHIFT - E_ROAD_DIR_SHIFT));

    n = (int)g->nlanes;
    for (i = 0; i < n; ++i) {
        const e_road_lane *l = &g->lanes[i];
        int32_t x0 = l->x0, z0 = l->z0, x1 = l->x1, z1 = l->z1;
        int32_t dx = l->dx, dz = l->dz, len = l->length;
        int32_t dot, t, ex, ez;
        int32_t lo, hi;
        uint32_t d2;

        dot = (dx * hx + dz * hz) >> E_ROAD_DIR_SHIFT;
        if (dot < E_ROAD_HEADING_COS_MIN) {
            continue;
        }
        lo = x0 < x1 ? x0 : x1;
        hi = x0 < x1 ? x1 : x0;
        if (px < lo - r || px > hi + r) {
            continue;
        }
        lo = z0 < z1 ? z0 : z1;
        hi = z0 < z1 ? z1 : z0;
        if (pz < lo - r || pz > hi + r) {
            continue;
        }
        /* Closest point of the centre line: project, clamp to the lane. */
        t = ((px - x0) * dx + (pz - z0) * dz) >> E_ROAD_DIR_SHIFT;
        if (t < 0) {
            t = 0;
        } else if (t > len) {
            t = len;
        }
        ex = px - (x0 + ((t * dx) >> E_ROAD_DIR_SHIFT));
        ez = pz - (z0 + ((t * dz) >> E_ROAD_DIR_SHIFT));
        if (e__road_abs(ex) > r || e__road_abs(ez) > r) {
            continue;
        }
        d2 = (uint32_t)(ex * ex) + (uint32_t)(ez * ez);
        if (d2 > r2) {
            continue;
        }
        if (best == E_ROAD_NONE || d2 < best_d2 || (d2 == best_d2 && dot > best_dot)) {
            best = i;
            best_lane = l;
            best_d2 = d2;
            best_dot = dot;
        }
    }

    if (best != E_ROAD_NONE && along != NULL) {
        /* The same projection in full e_fx precision. */
        e_fx len = E_ROAD_POS_TO_FX(best_lane->length);
        e_fx s = e_fxmul(x - E_ROAD_POS_TO_FX(best_lane->x0), E_ROAD_DIR_TO_FX(best_lane->dx)) +
                 e_fxmul(z - E_ROAD_POS_TO_FX(best_lane->z0), E_ROAD_DIR_TO_FX(best_lane->dz));
        *along = e_fxclamp(s, 0, len);
    }
    return best;
}

e_fx e_road_lane_point(const e_game_data *d, int lane, e_fx dist, e_fx *x,
                       e_fx *z, e_angle *heading)
{
    const e_road_lane *l = e_road_lane_at(d, lane);
    e_fx len = E_ROAD_POS_TO_FX(l->length);

    dist = e_fxclamp(dist, 0, len);
    if (x != NULL) {
        *x = E_ROAD_POS_TO_FX(l->x0) + e_fxmul(dist, E_ROAD_DIR_TO_FX(l->dx));
    }
    if (z != NULL) {
        *z = E_ROAD_POS_TO_FX(l->z0) + e_fxmul(dist, E_ROAD_DIR_TO_FX(l->dz));
    }
    if (heading != NULL) {
        *heading = l->heading;
    }
    return len;
}

void e_road_lane_info_get(const e_game_data *d, int lane, e_road_lane_info *out)
{
    const e_road_lane *l = e_road_lane_at(d, lane);

    out->x0 = E_ROAD_POS_TO_FX(l->x0);
    out->z0 = E_ROAD_POS_TO_FX(l->z0);
    out->x1 = E_ROAD_POS_TO_FX(l->x1);
    out->z1 = E_ROAD_POS_TO_FX(l->z1);
    out->dx = E_ROAD_DIR_TO_FX(l->dx);
    out->dz = E_ROAD_DIR_TO_FX(l->dz);
    out->length = E_ROAD_POS_TO_FX(l->length);
    out->width = E_ROAD_POS_TO_FX(l->width);
    out->heading = l->heading;
    out->to = l->to;
}

int e_road_exit_count(const e_game_data *d, int lane)
{
    const e_road_node *n = e_road_node_at(d, (int)e_road_lane_at(d, lane)->to);
    return n->nout > 1 ? (int)n->nout - 1 : 1;
}

int e_road_next_lane(const e_game_data *d, int lane, unsigned choice)
{
    const e_road_lane *l;
    const e_road_node *n;
    unsigned e;

    if (lane < 0 || lane >= e_road_lane_count(d)) {
        return E_ROAD_NONE;
    }
    l = &d->roads->lanes[lane];
    n = e_road_node_at(d, (int)l->to);
    if (n->nout <= 1) {
        /* Dead end: the only lane leaving the node is the way back. */
        E_ASSERT(n->first_lane == l->reverse);
        return (int)n->first_lane;
    }
    /* The node's lanes are contiguous and hold l->reverse: skip it. One
     * division per lane change, not in a loop. */
    E_ASSERT(l->reverse >= n->first_lane && l->reverse < n->first_lane + n->nout);
    e = n->first_lane + choice % (unsigned)(n->nout - 1u);
    if (e >= l->reverse) {
        ++e;
    }
    return (int)e;
}

e_road_turn_kind e_road_turn(const e_game_data *d, int from, int to)
{
    e_angle delta = (e_angle)(e_road_lane_at(d, to)->heading - e_road_lane_at(d, from)->heading);

    if (delta < 0x2000u || delta >= 0xE000u) {
        return E_ROAD_STRAIGHT;
    }
    if (delta < 0x6000u) {
        return E_ROAD_LEFT;     /* counter-clockwise seen from above */
    }
    if (delta < 0xA000u) {
        return E_ROAD_UTURN;
    }
    return E_ROAD_RIGHT;
}
