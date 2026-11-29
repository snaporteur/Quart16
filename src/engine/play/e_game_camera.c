/*
 * e_game_camera.c - the follow camera and the free camera. The behaviour is
 * documented in e_game_camera.h.
 */
#include "e_game_camera.h"
#include "e_play_math.h"

/* ------------------------------------------------------------------------- */
/* Follow camera                                                             */
/* ------------------------------------------------------------------------- */

/* Unit direction from the focus to the camera for an orbit yaw and elevation:
 * behind the heading, `elev` above the horizon. */
static e_vec3 e_cam_orbit_dir(e_angle yaw, e_angle elev)
{
    e_vec3 f = e_yaw_forward(yaw);
    e_fx ce = e_cos(elev), se = e_sin(elev);
    return e_v3(-e_fxmul(f.x, ce), se, -e_fxmul(f.z, ce));
}

/* Free distance from `from` along the unit direction dir, up to len: the
 * raycast hit distance minus the wall margin (may be negative). */
static e_fx e_cam_free_dist(const e_world *w, const e_follow_cam_config *cfg, e_vec3 from,
                            e_vec3 dir, e_fx len)
{
    e_vec3 to = e_vec3_add(from, e_vec3_scale(dir, len));
    e_fx t;
    if (!e_world_raycast(w, from, to, &t)) {
        return len;
    }
    return e_fxmul(t, len) - cfg->wall_margin;
}

/* Keeps the point `r` away from the sides of the neighbouring cells that rise
 * above it (a cell's surface, or a building's volume). Cells are 2 m, so the
 * point stays in its own cell. */
static void e_cam_push_out(const e_world *w, e_fx r, e_vec3 *p)
{
    e_fx y = p->y - r;
    e_fx cell_x0 = p->x & ~(E_CELL_SIZE - 1);
    e_fx cell_z0 = p->z & ~(E_CELL_SIZE - 1);

    if (p->x + r >= cell_x0 + E_CELL_SIZE && e_world_height_at(w, p->x + r, p->z) > y) {
        p->x = cell_x0 + E_CELL_SIZE - r;
    } else if (p->x - r < cell_x0 && e_world_height_at(w, p->x - r, p->z) > y) {
        p->x = cell_x0 + r;
    }
    if (p->z + r >= cell_z0 + E_CELL_SIZE && e_world_height_at(w, p->x, p->z + r) > y) {
        p->z = cell_z0 + E_CELL_SIZE - r;
    } else if (p->z - r < cell_z0 && e_world_height_at(w, p->x, p->z - r) > y) {
        p->z = cell_z0 + r;
    }
}

void e_follow_cam_init(e_follow_cam *f, const e_follow_cam_config *cfg, const e_game_data *scene)
{
    E_ASSERT(cfg->nelevations >= 1 && cfg->nelevations <= E_FOLLOW_CAM_MAX_ELEVATIONS);
    f->yaw = 0;
    f->focus = e_v3(0, 0, 0);
    f->elev = cfg->elevations[0];
    e_follow_cam_set_scene(f, cfg, scene);
    e_follow_cam_cut(f);
}

void e_follow_cam_set_scene(e_follow_cam *f, const e_follow_cam_config *cfg,
                            const e_game_data *scene)
{
    f->full_dist = scene->camera_dist > 0 ? scene->camera_dist : cfg->distance;
    f->dist = f->full_dist;
}

void e_follow_cam_cut(e_follow_cam *f)
{
    f->orbit = 0;
    f->snap = 1;
}

void e_follow_cam_update(e_follow_cam *f, const e_follow_cam_config *cfg, const e_world *w,
                         e_camera *cam, const e_cam_target *target, e_fx orbit, e_fx dt)
{
    e_vec3 head = target->head;
    e_vec3 dir, pos;
    e_angle want_elev = cfg->elevations[0];
    e_fx best = E_FX_MIN, free_d, min_d, floor_y;
    int snap = f->snap;
    int i;

    /* 1. Lag of the focus and the yaw. */
    orbit = e_fxclamp(orbit, -E_FX_ONE, E_FX_ONE);
    f->orbit = (e_angle)(f->orbit +
                         (e_angle)e_fxmul(orbit, e_play_angle_step(cfg->orbit_rate, dt)));
    if (snap) {
        f->focus = head;
        f->yaw = (e_angle)(target->heading + f->orbit);
    } else {
        e_fx k = e_play_lag(cfg->rate_focus, dt);
        f->focus = e_v3(e_play_towards(f->focus.x, head.x, k),
                        e_play_towards(f->focus.y, head.y, k),
                        e_play_towards(f->focus.z, head.z, k));
        f->yaw = e_play_angle_towards(f->yaw, (e_angle)(target->heading + f->orbit),
                                      e_play_lag(cfg->rate_yaw, dt));
        if (e_world_raycast(w, head, f->focus, NULL)) {
            f->focus = head;
        }
    }

    /* 2. Wanted elevation: the lowest one with enough free space. The focus
     * lags behind the head, so the minimum distance from the focus grows by
     * that lag to stay min_dist from the head. */
    min_d = cfg->min_dist + e_vec3_length(e_vec3_sub(head, f->focus));
    for (i = 0; i < cfg->nelevations; i++) {
        e_fx d = e_cam_free_dist(w, cfg, f->focus,
                                 e_cam_orbit_dir(f->yaw, cfg->elevations[i]), target->dist);
        if (d > best) {
            best = d;
            want_elev = cfg->elevations[i];
        }
        if (d >= min_d) {
            want_elev = cfg->elevations[i];
            break;
        }
    }
    if (snap || (int16_t)want_elev >= (int16_t)f->elev) {
        f->elev = want_elev;
    } else {
        f->elev = e_play_angle_towards(f->elev, want_elev, e_play_lag(cfg->rate_elev, dt));
    }
    dir = e_cam_orbit_dir(f->yaw, f->elev);
    free_d = e_cam_free_dist(w, cfg, f->focus, dir, target->dist);
    if (free_d < min_d && f->elev != want_elev) {
        f->elev = want_elev;
        dir = e_cam_orbit_dir(f->yaw, f->elev);
        free_d = e_cam_free_dist(w, cfg, f->focus, dir, target->dist);
    }
    free_d = e_fxmax(free_d, 0);

    /* 3. Distance: in at once, out with lag. */
    if (snap || free_d < f->dist) {
        f->dist = free_d;
    } else {
        f->dist = e_play_towards(f->dist, free_d, e_play_lag(cfg->rate_dist, dt));
    }

    /* 4. Clearance from walls and floor. A floor far above the focus means
     * the point is over a column the raycast did not stop at: lifting the
     * camera onto it would put it on a roof, looking at the sky. Pull it in
     * towards the focus instead, until the floor under it is reachable. */
    pos = e_vec3_add(f->focus, e_vec3_scale(dir, f->dist));
    e_cam_push_out(w, cfg->clearance, &pos);
    floor_y = e_world_height_at(w, pos.x, pos.z) + cfg->floor_gap;
    while (floor_y > f->focus.y + target->dist && f->dist > 0) {
        f->dist = e_fxmax(f->dist - cfg->pull_step, 0);
        pos = e_vec3_add(f->focus, e_vec3_scale(dir, f->dist));
        e_cam_push_out(w, cfg->clearance, &pos);
        floor_y = e_world_height_at(w, pos.x, pos.z) + cfg->floor_gap;
    }
    pos.y = e_fxmax(pos.y, floor_y);

    /* 5. Look slightly down at the head. */
    cam->pos = pos;
    cam->yaw = f->yaw;
    e_camera_look_at(cam, e_v3(f->focus.x, f->focus.y + cfg->look_up, f->focus.z));
    f->snap = 0;
}

/* ------------------------------------------------------------------------- */
/* Free camera                                                               */
/* ------------------------------------------------------------------------- */

void e_fly_cam_update(e_camera *cam, const e_fly_cam_config *cfg, const e_fly_cam_input *in,
                      e_fx dt)
{
    e_fx move = e_fxclamp(in->move, -E_FX_ONE, E_FX_ONE);
    e_fx strafe = e_fxclamp(in->strafe, -E_FX_ONE, E_FX_ONE);
    e_fx rise = e_fxclamp(in->rise, -E_FX_ONE, E_FX_ONE);
    int32_t angle = e_play_angle_step(cfg->turn_rate, dt);
    e_fx step = e_fxmul(cfg->speed, dt);
    e_fx sy, cy, sp, cp;

    cam->yaw = (e_angle)(cam->yaw +
        (e_angle)e_fxmul(e_fxclamp(in->turn, -E_FX_ONE, E_FX_ONE), angle));
    cam->pitch = e_camera_clamp_pitch((e_angle)(cam->pitch +
        (e_angle)e_fxmul(e_fxclamp(in->pitch, -E_FX_ONE, E_FX_ONE), angle)));

    sy = e_sin(cam->yaw);
    cy = e_cos(cam->yaw);
    sp = e_sin(cam->pitch);
    cp = e_cos(cam->pitch);
    /* forward = (-sin y cos p, sin p, -cos y cos p), right = (cos y, 0, -sin y) */
    cam->pos.x += e_fxmul(move, e_fxmul(-e_fxmul(sy, cp), step)) +
                  e_fxmul(strafe, e_fxmul(cy, step));
    cam->pos.y += e_fxmul(move, e_fxmul(sp, step)) + e_fxmul(rise, step);
    cam->pos.z += e_fxmul(move, e_fxmul(-e_fxmul(cy, cp), step)) -
                  e_fxmul(strafe, e_fxmul(sy, step));
}
