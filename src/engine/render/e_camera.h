/*
 * e_camera.h - the camera: position, yaw and pitch (no roll), the view basis,
 * the projection and the frustum tests.
 *
 * The game owns an e_camera (e_engine_camera() in e_engine.h) and moves it,
 * directly or with the follow and free cameras of e_game_camera.h; every frame
 * the renderer turns it into an e_view with e_view_setup.
 *
 * ---------------------------------------------------------------------------
 * Conventions
 * ---------------------------------------------------------------------------
 * World axes as in e_assets.h: right-handed, Y up, X east, Z south.
 *
 * Heading: yaw 0 looks north (-Z); a positive yaw turns counter-clockwise seen
 *   from above, like the instance yaw of e_assets.h (yaw 90 degrees looks west,
 *   -X). The heading of yaw is e_yaw_forward(yaw) = (-sin yaw, 0, -cos yaw), so
 *   a model whose front faces -Z, rotated by yaw, faces the same way.
 *
 * Pitch: an e_angle read as a signed value (int16_t): positive looks up,
 *   negative looks down, clamped to +-E_CAMERA_PITCH_MAX by e_view_setup.
 *
 * View space: X right, Y up, Z forward (the depth). For the camera basis
 *   R = Ry(yaw) * Rx(pitch) (e_mat3_yaw_pitch):
 *     right = R (1, 0, 0),  up = R (0, 1, 0),  fwd = R (0, 0, -1)
 *   and a world point P has view coordinates
 *     X = (P - pos).right,  Y = (P - pos).up,  Z = (P - pos).fwd.
 *   right.y == 0 always (no roll), which the floor rasterizer relies on.
 *
 * Projection (the e_raster.h contract), in pixels with continuous coordinates
 *   (the centre of pixel (i, j) is (i + 0.5, j + 0.5)):
 *     x = cx + focal * X / Z,   y = cy - focal * Y / Z,   invz = E_INVZ_K / Z
 *   with cx = E_SCREEN_W / 2, cy = E_SCREEN_H / 2 and focal from the
 *   horizontal field of view E_FOV: focal = (E_SCREEN_W / 2) / tan(E_FOV / 2)
 *   (277.1 px for 60 degrees). Screen x and y are then stored in 28.4.
 *
 * Frustum: six planes, each stored as a world-space unit normal n pointing
 *   inside and an offset d: a point P is inside when (P - pos).n >= d. The four
 *   side planes go through the camera (d = 0); near is Z >= E_NEAR and far is
 *   Z <= E_DRAW_DISTANCE (e_view_set_far moves it). Tests take camera-relative maths only, so they stay
 *   precise anywhere on the map.
 */
#ifndef E_CAMERA_H
#define E_CAMERA_H

#include "e_types.h"
#include "e_config.h"
#include "e_math.h"
#include "e_raster.h"

/* Largest |pitch|: 80 degrees. Keeps up.y = cos(pitch) away from 0 (the floor
 * rasterizer and the fog rows divide by it once per frame). */
#define E_CAMERA_PITCH_MAX E_ANGLE_DEG(80)

/* K of invz = K / Z (Z in metres). With E_NEAR = 0.25 m the near plane maps
 * to 65532 and 32 m, beyond the far plane, to 511. */
#define E_INVZ_K 16383

E_STATIC_ASSERT((int64_t)E_INVZ_K * E_FX_ONE / E_NEAR <= 65535, invz_k_fits_at_the_near_plane);
E_STATIC_ASSERT((int64_t)E_INVZ_K * E_FX_ONE / E_FAR_DISTANCE >= 16, invz_k_is_precise_at_the_far_plane);

/* The camera the game moves. pitch is a signed angle, see above. */
typedef struct e_camera {
    e_vec3  pos;     /* metres, world space */
    e_angle yaw;     /* heading, 0 = north (-Z), counter-clockwise from above */
    e_angle pitch;   /* (int16_t)pitch > 0 looks up */
} e_camera;

/* A frustum plane: inside when (P - view pos).n >= d. */
typedef struct e_plane {
    e_vec3 n;        /* unit normal, world space, pointing inside */
    e_fx   d;
} e_plane;

enum {
    E_FRUSTUM_LEFT = 0,
    E_FRUSTUM_RIGHT = 1,
    E_FRUSTUM_TOP = 2,
    E_FRUSTUM_BOTTOM = 3,
    E_FRUSTUM_NEAR = 4,
    E_FRUSTUM_FAR = 5,
    E_FRUSTUM_PLANES = 6
};

/* Everything a frame needs from the camera, made by e_view_setup. */
typedef struct e_view {
    e_vec3  pos;                 /* camera position, world */
    e_angle yaw, pitch;          /* pitch after clamping */
    e_mat3  rot;                 /* world -> view: rows right, up, fwd */
    e_vec3  right, up, fwd;      /* the basis, world space */
    e_fx    focal;               /* pixels */
    e_fx    cx, cy;              /* projection centre, pixels */
    int32_t invz_k;              /* E_INVZ_K */
    e_plane planes[E_FRUSTUM_PLANES];
    e_floor_cam floor_cam;       /* the same camera for e_raster_floor_setup */
} e_view;

/* Heading vector of a yaw: (-sin yaw, 0, -cos yaw). */
static E_INLINE e_vec3 e_yaw_forward(e_angle yaw)
{
    return e_v3(-e_sin(yaw), 0, -e_cos(yaw));
}

/* Clamps a signed pitch to +-E_CAMERA_PITCH_MAX. */
e_angle e_camera_clamp_pitch(e_angle pitch);

/* Turns the camera towards target (yaw and pitch; the position is kept).
 * Nothing changes when target is the camera position. */
void e_camera_look_at(e_camera *cam, e_vec3 target);

/* Third-person placement: puts the camera `distance` metres behind target
 * along the heading `yaw` and `height` metres above it, then looks at target. */
void e_camera_follow(e_camera *cam, e_vec3 target, e_angle yaw, e_fx distance,
                     e_fx height);

/* Builds the view of a camera: basis, projection constants, frustum planes. */
void e_view_setup(e_view *v, const e_camera *cam);

/* Moves the far plane of a view (E_DRAW_DISTANCE after e_view_setup) to the
 * depth `distance`: e_world_draw_distance. */
void e_view_set_far(e_view *v, e_fx distance);

/* World point -> view space (X right, Y up, Z forward), camera-relative. The
 * point must be within ~18 km of the camera. */
static E_INLINE e_vec3 e_view_from_world(const e_view *v, e_vec3 p)
{
    return e_mat3_mul_vec(&v->rot, e_vec3_sub(p, v->pos));
}

/* Projects a view-space point with Z >= E_NEAR to a screen vertex: x, y in
 * 28.4 (saturated to +-2^27), invz = invz_k / Z clamped to [1, 65535], u and v
 * cleared. Returns 0 and leaves *out untouched when Z < E_NEAR. One
 * reciprocal, no division. */
int e_view_project(const e_view *v, e_vec3 p, e_rvert *out);

/* Frustum tests in world space. They are conservative: 0 means certainly
 * outside, 1 means inside or crossing (or too close to call). */
int e_view_sphere_visible(const e_view *v, e_vec3 center, e_fx radius);
int e_view_box_visible(const e_view *v, e_vec3 bmin, e_vec3 bmax);

#endif /* E_CAMERA_H */
