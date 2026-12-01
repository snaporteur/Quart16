/*
 * e_camera.c - camera placement, view setup, projection and frustum tests.
 * Conventions in e_camera.h.
 */
#include "e_camera.h"

#include <string.h>

/* Saturation of the projected 28.4 coordinates (e_raster.h range). */
#define E_CAM_XY_MAX ((int64_t)1 << 27)

e_angle e_camera_clamp_pitch(e_angle pitch)
{
    int32_t p = (int16_t)pitch;
    int32_t m = (int32_t)E_CAMERA_PITCH_MAX;
    if (p > m) p = m;
    if (p < -m) p = -m;
    return (e_angle)(uint16_t)p;
}

void e_camera_look_at(e_camera *cam, e_vec3 target)
{
    e_vec3 d = e_vec3_sub(target, cam->pos);
    e_fx horiz;
    if (d.x == 0 && d.z == 0) {
        if (d.y == 0) return;
        cam->pitch = e_camera_clamp_pitch(d.y > 0 ? E_ANGLE_QUARTER : E_ANGLE_3QUARTER);
        return;
    }
    /* fwd = (-sin yaw, ., -cos yaw): yaw = atan2(-dx, -dz). */
    cam->yaw = e_atan2(-d.x, -d.z);
    horiz = e_vec2_length(e_v2(d.x, d.z));
    cam->pitch = e_camera_clamp_pitch(e_atan2(d.y, horiz));
}

void e_camera_follow(e_camera *cam, e_vec3 target, e_angle yaw, e_fx distance,
                     e_fx height)
{
    e_vec3 f = e_yaw_forward(yaw);
    cam->pos = e_v3(target.x - e_fxmul(f.x, distance), target.y + height,
                    target.z - e_fxmul(f.z, distance));
    cam->yaw = yaw;
    e_camera_look_at(cam, target);
}

/* View-space normal (x, y, z) -> unit world-space normal. */
static e_vec3 cam_plane_normal(const e_view *v, e_fx x, e_fx y, e_fx z)
{
    e_vec3 n = e_vec3_normalize(e_v3(x, y, z));
    e_vec3 w;
    w.x = e_fxmul_round(n.x, v->right.x) + e_fxmul_round(n.y, v->up.x) +
          e_fxmul_round(n.z, v->fwd.x);
    w.y = e_fxmul_round(n.x, v->right.y) + e_fxmul_round(n.y, v->up.y) +
          e_fxmul_round(n.z, v->fwd.y);
    w.z = e_fxmul_round(n.x, v->right.z) + e_fxmul_round(n.y, v->up.z) +
          e_fxmul_round(n.z, v->fwd.z);
    return w;
}

void e_view_setup(e_view *v, const e_camera *cam)
{
    e_mat3 r;
    e_angle half = (e_angle)(E_FOV / 2u);
    e_fx tan_half;
    int k;

    memset(v, 0, sizeof(*v));
    v->pos = cam->pos;
    v->yaw = cam->yaw;
    v->pitch = e_camera_clamp_pitch(cam->pitch);

    r = e_mat3_yaw_pitch(v->yaw, v->pitch);
    v->right = e_v3(r.m[0][0], r.m[1][0], r.m[2][0]);
    v->up = e_v3(r.m[0][1], r.m[1][1], r.m[2][1]);
    v->fwd = e_v3(-r.m[0][2], -r.m[1][2], -r.m[2][2]);
    v->right.y = 0; /* exact: no roll */

    v->rot.m[0][0] = v->right.x; v->rot.m[0][1] = v->right.y; v->rot.m[0][2] = v->right.z;
    v->rot.m[1][0] = v->up.x;    v->rot.m[1][1] = v->up.y;    v->rot.m[1][2] = v->up.z;
    v->rot.m[2][0] = v->fwd.x;   v->rot.m[2][1] = v->fwd.y;   v->rot.m[2][2] = v->fwd.z;

    /* focal = (W / 2) / tan(fov / 2): two divisions per frame. */
    tan_half = e_fxdiv(e_sin(half), e_cos(half));
    v->focal = e_fxdiv(E_FX(E_SCREEN_W / 2), tan_half);
    v->cx = E_FX(E_SCREEN_W) / 2;
    v->cy = E_FX(E_SCREEN_H) / 2;
    v->invz_k = E_INVZ_K;

    /* Side planes in view space, from x >= 0, x <= W, y >= 0, y <= H:
     *   f X + cx Z >= 0,  -f X + (W - cx) Z >= 0,
     *   -f Y + cy Z >= 0,  f Y + (H - cy) Z >= 0. */
    v->planes[E_FRUSTUM_LEFT].n = cam_plane_normal(v, v->focal, 0, v->cx);
    v->planes[E_FRUSTUM_RIGHT].n = cam_plane_normal(v, -v->focal, 0, E_FX(E_SCREEN_W) - v->cx);
    v->planes[E_FRUSTUM_TOP].n = cam_plane_normal(v, 0, -v->focal, v->cy);
    v->planes[E_FRUSTUM_BOTTOM].n = cam_plane_normal(v, 0, v->focal, E_FX(E_SCREEN_H) - v->cy);
    for (k = 0; k < 4; k++) v->planes[k].d = 0;
    v->planes[E_FRUSTUM_NEAR].n = v->fwd;
    v->planes[E_FRUSTUM_NEAR].d = E_NEAR;
    v->planes[E_FRUSTUM_FAR].n = e_vec3_neg(v->fwd);
    v->planes[E_FRUSTUM_FAR].d = -E_DRAW_DISTANCE;

    v->floor_cam.right[0] = v->right.x;
    v->floor_cam.right[1] = v->right.y;
    v->floor_cam.right[2] = v->right.z;
    v->floor_cam.up[0] = v->up.x;
    v->floor_cam.up[1] = v->up.y;
    v->floor_cam.up[2] = v->up.z;
    v->floor_cam.fwd[0] = v->fwd.x;
    v->floor_cam.fwd[1] = v->fwd.y;
    v->floor_cam.fwd[2] = v->fwd.z;
    v->floor_cam.pos[0] = v->pos.x;
    v->floor_cam.pos[1] = v->pos.y;
    v->floor_cam.pos[2] = v->pos.z;
    v->floor_cam.focal = v->focal;
    v->floor_cam.cx = v->cx;
    v->floor_cam.cy = v->cy;
    v->floor_cam.invz_k = v->invz_k;
}

void e_view_set_far(e_view *v, e_fx distance)
{
    v->planes[E_FRUSTUM_FAR].d = -distance;
}

static E_INLINE int32_t cam_sat_xy(int64_t a)
{
    if (a > E_CAM_XY_MAX) return (int32_t)E_CAM_XY_MAX;
    if (a < -E_CAM_XY_MAX) return (int32_t)-E_CAM_XY_MAX;
    return (int32_t)a;
}

int e_view_project(const e_view *v, e_vec3 p, e_rvert *out)
{
    e_fx rz;
    int64_t qx, qy, sx, sy, iz;
    if (p.z < E_NEAR) return 0;
    rz = e_recip(p.z);                                /* 1/Z, 16.16 */
    qx = ((int64_t)p.x * rz) >> 16;                   /* X/Z, 16.16 */
    qy = ((int64_t)p.y * rz) >> 16;
    sx = (int64_t)v->cx + (((int64_t)v->focal * qx) >> 16); /* pixels, 16.16 */
    sy = (int64_t)v->cy - (((int64_t)v->focal * qy) >> 16);
    out->x = cam_sat_xy(sx >> 12);                    /* 28.4 */
    out->y = cam_sat_xy(sy >> 12);
    iz = ((int64_t)v->invz_k * rz) >> 16;
    out->invz = (uint16_t)(iz < 1 ? 1 : iz > 65535 ? 65535 : iz);
    out->u = 0;
    out->v = 0;
    return 1;
}

int e_view_sphere_visible(const e_view *v, e_vec3 center, e_fx radius)
{
    e_vec3 rel = e_vec3_sub(center, v->pos);
    int k;
    for (k = 0; k < E_FRUSTUM_PLANES; k++) {
        const e_plane *pl = &v->planes[k];
        int64_t dist = e_vec3_dot64(pl->n, rel);           /* 32.32 */
        if (dist < ((int64_t)pl->d - radius) * E_FX_ONE) return 0;
    }
    return 1;
}

int e_view_box_visible(const e_view *v, e_vec3 bmin, e_vec3 bmax)
{
    e_vec3 lo = e_vec3_sub(bmin, v->pos), hi = e_vec3_sub(bmax, v->pos);
    int k;
    for (k = 0; k < E_FRUSTUM_PLANES; k++) {
        const e_plane *pl = &v->planes[k];
        /* The corner farthest along the normal. */
        e_vec3 p = e_v3(pl->n.x >= 0 ? hi.x : lo.x, pl->n.y >= 0 ? hi.y : lo.y,
                        pl->n.z >= 0 ? hi.z : lo.z);
        if (e_vec3_dot64(pl->n, p) < (int64_t)pl->d * E_FX_ONE) return 0;
    }
    return 1;
}
