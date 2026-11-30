/*
 * e_ai_path.c - the way of a walker from a cell to another (e_ai.h, "Paths"): a
 * breadth-first search over a window of cells around it. There is one search at
 * a time, spread over frames, in one buffer shared by all the walkers; a walker
 * only keeps the first steps of its way, two bits each.
 */
#include "e_ai_internal.h"

#include <string.h>

/* Unit steps of the E_AI_DIR_* directions, in cells (x east, z south). */
static const int8_t e_path_dx[4] = { 0, -1, 0, 1 };
static const int8_t e_path_dz[4] = { -1, 0, 1, 0 };

E_STATIC_ASSERT((E_AI_PATH_SIDE & (E_AI_PATH_SIDE - 1)) == 0, path_side_is_a_power_of_two);
E_STATIC_ASSERT((E_AI_PATH_QUEUE & (E_AI_PATH_QUEUE - 1)) == 0, path_queue_is_a_power_of_two);

int e_ai__passable(const e_world *w, int cx, int cz, int px, int pz, int anywhere)
{
    const e_cell *c = e_world_cell_at(w, cx, cz);
    e_fx top;
    if (c->flags & E_CELL_WALK) {
        return 1;
    }
    /* Off the pavement, any ground leads back to it. */
    if (!anywhere && (e_world_cell_at(w, px, pz)->flags & E_CELL_WALK)) {
        return 0;
    }
    if (c->flags & (E_CELL_SOLID | E_CELL_WATER | E_CELL_STEEP)) {
        return 0;
    }
    top = e_cell_top(c);
    return top <= e_cell_top(e_world_cell_at(w, px, pz)) + E_STEP_MAX &&
           e_world_height_at(w, e_ai_cell_centre(cx), e_ai_cell_centre(cz)) <= top + E_STEP_MAX;
}

int e_ai__path_request(e_engine *e, int actor, int gx, int gz, int anywhere)
{
    struct e_ai *ai = e_ai__module(e);
    e_ai_path *p = &ai->path;
    const e_actor *a = e_actor_get(e, actor);
    const int half = E_AI_PATH_SIDE / 2;
    int cx = e_ai__cell(a->body.x), cz = e_ai__cell(a->body.z), start;
    if (p->owner >= 0) {
        return 0;
    }
    memset(p->seen, 0, sizeof(p->seen));
    p->owner = (int8_t)actor;
    p->anywhere = (uint8_t)(anywhere != 0);
    p->x0 = (int16_t)(cx - half);
    p->z0 = (int16_t)(cz - half);
    /* A goal outside the window: as near to it as the window goes. */
    gx -= p->x0;
    gz -= p->z0;
    p->gx = (uint8_t)(gx < 0 ? 0 : gx >= E_AI_PATH_SIDE ? E_AI_PATH_SIDE - 1 : gx);
    p->gz = (uint8_t)(gz < 0 ? 0 : gz >= E_AI_PATH_SIDE ? E_AI_PATH_SIDE - 1 : gz);
    start = half * E_AI_PATH_SIDE + half;
    p->seen[start >> 3] = (uint8_t)(1u << (start & 7));
    p->queue[0] = (uint16_t)start;
    p->head = 0;
    p->tail = 1;
    p->start = p->best = (uint16_t)start;
    p->best_d = 0xFFFF;
    ai->walkers[actor].path = E_AI_PATH_WAIT;
    return 1;
}

/* The end of the search: the first steps of the way to the best cell go to the
 * walker. */
static void e_path_finish(struct e_ai *ai)
{
    e_ai_path *p = &ai->path;
    e_ai_walker *w = &ai->walkers[p->owner];
    int at = p->best, n = 0, k;
    p->owner = -1;
    while (at != p->start) {
        int d = (p->prev[at >> 2] >> ((at & 3) * 2)) & 3;
        at -= e_path_dz[d] * E_AI_PATH_SIDE + e_path_dx[d];
        n++;
    }
    if (n == 0) {
        w->path = E_AI_PATH_NONE_THERE;
        return;
    }
    w->cx = (int16_t)(p->x0 + E_AI_PATH_SIDE / 2);
    w->cz = (int16_t)(p->z0 + E_AI_PATH_SIDE / 2);
    w->step = 0;
    w->nsteps = (uint8_t)(n < E_AI_PATH_STEPS ? n : E_AI_PATH_STEPS);
    w->path = E_AI_PATH_READY;
    memset(w->steps, 0, sizeof(w->steps));
    /* Backwards from the goal: only the first steps are kept. */
    for (at = p->best, k = n - 1; k >= 0; k--) {
        int d = (p->prev[at >> 2] >> ((at & 3) * 2)) & 3;
        if (k < w->nsteps) {
            w->steps[k >> 2] = (uint8_t)(w->steps[k >> 2] | (d << ((k & 3) * 2)));
        }
        at -= e_path_dz[d] * E_AI_PATH_SIDE + e_path_dx[d];
    }
}

void e_ai__path_update(e_engine *e)
{
    struct e_ai *ai = e_ai__module(e);
    e_ai_path *p = &ai->path;
    const e_world *w = e_engine_world(e);
    int left = E_AI_PATH_CELLS;
    if (p->owner < 0) {
        return;
    }
    if (!e_ai_is_walker(e_actor_get(e, p->owner)) ||
        ai->walkers[p->owner].path != E_AI_PATH_WAIT) {
        p->owner = -1;      /* gone, or it wants something else */
        return;
    }
    while (left-- > 0) {
        int at, x, z, d, dist;
        if (p->head == p->tail) {
            e_path_finish(ai);
            return;
        }
        at = p->queue[p->head++ & (E_AI_PATH_QUEUE - 1)];
        x = at & (E_AI_PATH_SIDE - 1);
        z = at / E_AI_PATH_SIDE;
        dist = (x > p->gx ? x - p->gx : p->gx - x) + (z > p->gz ? z - p->gz : p->gz - z);
        if (dist < p->best_d) {
            p->best_d = (uint16_t)dist;
            p->best = (uint16_t)at;
            if (dist == 0) {
                e_path_finish(ai);
                return;
            }
        }
        for (d = 0; d < 4; d++) {
            int nx = x + e_path_dx[d], nz = z + e_path_dz[d], to;
            if (nx < 0 || nz < 0 || nx >= E_AI_PATH_SIDE || nz >= E_AI_PATH_SIDE) {
                continue;
            }
            to = nz * E_AI_PATH_SIDE + nx;
            if ((p->seen[to >> 3] & (1u << (to & 7))) ||
                !e_ai__passable(w, p->x0 + nx, p->z0 + nz, p->x0 + x, p->z0 + z, p->anywhere)) {
                continue;
            }
            /* A full queue drops the cell: the way may be longer, never wrong. */
            if ((uint16_t)(p->tail - p->head) >= E_AI_PATH_QUEUE) {
                continue;
            }
            p->seen[to >> 3] = (uint8_t)(p->seen[to >> 3] | (1u << (to & 7)));
            p->prev[to >> 2] = (uint8_t)((p->prev[to >> 2] & ~(3u << ((to & 3) * 2))) |
                                         ((unsigned)d << ((to & 3) * 2)));
            p->queue[p->tail++ & (E_AI_PATH_QUEUE - 1)] = (uint16_t)to;
        }
    }
}
