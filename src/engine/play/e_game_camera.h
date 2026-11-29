/*
 * e_game_camera.h - the cameras a game moves every frame: a third-person follow
 * camera that stays out of walls, and a free flying camera (debug view, photo
 * mode).
 *
 * Both write an e_camera (e_camera.h), normally the engine's
 * (e_engine_camera). They keep their state in structs the caller owns and read
 * their tuning from const configuration structs: nothing here is global, and
 * neither needs the other gameplay modules.
 *
 * Units: e_fx metres and seconds; e_angle with 65536 = one turn, 0 = north
 * (-Z), counter-clockwise seen from above.
 *
 * ---------------------------------------------------------------------------
 * Using the follow camera
 * ---------------------------------------------------------------------------
 *     static e_follow_cam cam;                    in the game's state
 *
 *     e_follow_cam_init(&cam, &cfg, data);        once, in g_init
 *     every frame, after everything has moved:
 *         e_cam_target t = { head, heading, cam.full_dist };
 *         e_follow_cam_update(&cam, &cfg, e_engine_world(e), e_engine_camera(e),
 *                             &t, orbit, dt);
 *     e_follow_cam_cut(&cam);                     after a teleport
 *     e_follow_cam_set_scene(&cam, &cfg, scene);  after e_set_scene
 *
 * A game that uses the engine's actors gets the target from
 * e_play_camera_target (e_play.h), on foot as well as driving.
 *
 * ---------------------------------------------------------------------------
 * The follow camera (e_follow_cam_update)
 * ---------------------------------------------------------------------------
 * It orbits a focus point near the target's head, `dist` metres away, behind
 * the target's heading by `yaw` and above it by the elevation angle `elev`.
 * The full distance is the target's. Every update:
 *   1. Lag. The focus eases towards the head and `yaw` towards heading + orbit
 *      offset, each by the factor k = r dt / (1 + r dt) (an implicit Euler step
 *      of an exponential decay of rate r: stable for any dt and close to
 *      frame-rate independent). If the eased focus is not in clear view of the
 *      head (a raycast hits), it snaps back to the head.
 *   2. Elevation. Raycasts from the focus test the orbit directions of the
 *      configured elevations, lowest first; the first one with at least
 *      min_dist of free space (plus the focus lag, so that the camera stays
 *      that far from the head) is the wanted elevation (when none has, the one
 *      with the most free space). The camera rises to it at once and eases back
 *      down later; if the eased elevation itself has less than that much free
 *      space it snaps to the wanted one. With a wall right behind the target
 *      the camera thus rises over it instead of entering the wall.
 *   3. Distance. Along the chosen direction the free distance is the raycast
 *      hit distance minus wall_margin, capped at the full distance. The camera
 *      distance snaps in to it at once and eases back out, so it never goes
 *      past a wall.
 *   4. Clearance. The position is pushed `clearance` away from the sides of
 *      neighbouring cells whose top is above it (so the near plane does not cut
 *      into a wall the ray grazed) and kept floor_gap above the floor under it,
 *      unless that floor is more than the full distance above the focus: then
 *      the camera is pulled in towards the focus until it is not (it never
 *      climbs onto a roof the ray missed).
 *   5. It looks at look_up above the focus: slightly down at the head.
 * Cost: up to nelevations + 2 raycasts per frame.
 */
#ifndef E_GAME_CAMERA_H
#define E_GAME_CAMERA_H

#include "e_types.h"
#include "e_config.h"
#include "e_math.h"
#include "e_assets.h"
#include "e_camera.h"
#include "e_world.h"

/* ------------------------------------------------------------------------- */
/* Follow camera                                                             */
/* ------------------------------------------------------------------------- */

/* Tuning of a follow camera: a const struct of the game's, read in place. */
typedef struct e_follow_cam_config {
    e_fx    distance;    /* full distance from the focus, > 0, in a scene that
                            does not set its own (e_game_data.camera_dist) */
    /* Elevations tried, as angles above the horizon, in increasing order below a
     * quarter turn. The first one is the resting elevation. */
    e_angle elevations[E_FOLLOW_CAM_MAX_ELEVATIONS];
    uint8_t nelevations; /* 1 .. E_FOLLOW_CAM_MAX_ELEVATIONS */
    e_fx    min_dist;    /* never closer to the head, when there is room */
    e_fx    wall_margin; /* gap kept before a wall the ray hits, >= E_NEAR */
    e_fx    floor_gap;   /* height kept above the floor under the camera */
    e_fx    clearance;   /* gap kept from the sides of walls, < E_CELL_SIZE / 2 */
    e_fx    pull_step;   /* step of the pull towards the focus under a roof, > 0 */
    e_fx    look_up;     /* look this far above the focus */
    int32_t orbit_rate;  /* angle units per second at orbit = 1 */
    /* Lag rates, 1/s: how fast the camera catches up (larger is stiffer). */
    e_fx    rate_focus;  /* the focus towards the head */
    e_fx    rate_yaw;    /* the yaw towards the heading */
    e_fx    rate_elev;   /* the elevation back down */
    e_fx    rate_dist;   /* the distance back out */
} e_follow_cam_config;

/* The state of one follow camera, owned by the game. Written by the
 * e_follow_cam_* functions; a game may read it, and set `snap`. */
typedef struct e_follow_cam {
    uint8_t snap;        /* 1: the next update places the camera without lag */
    e_angle yaw;         /* lagged heading + orbit offset */
    e_angle orbit;       /* offset added to the heading (e_follow_cam_update's
                            orbit input accumulates here) */
    e_angle elev;        /* current elevation of the orbit */
    e_vec3  focus;       /* lagged head position, the orbit centre */
    e_fx    dist;        /* current distance from the focus */
    e_fx    full_dist;   /* the full distance in this scene: its camera_dist,
                            else the configuration's */
} e_follow_cam;

/* What the follow camera orbits in one update. */
typedef struct e_cam_target {
    e_vec3  head;        /* the point the focus eases towards */
    e_angle heading;     /* the camera sits behind it (plus the orbit offset) */
    e_fx    dist;        /* full distance from the focus */
} e_cam_target;

/* Starts a follow camera in `scene`: resting elevation, the scene's full
 * distance, no orbit offset, and a cut at the first update. */
void e_follow_cam_init(e_follow_cam *f, const e_follow_cam_config *cfg,
                       const e_game_data *scene);

/* Takes the full distance of another scene (after e_set_scene); pair it with
 * e_follow_cam_cut when the target moved there. */
void e_follow_cam_set_scene(e_follow_cam *f, const e_follow_cam_config *cfg,
                            const e_game_data *scene);

/* Cuts to the target: the next update places the camera behind it without lag,
 * with no orbit offset (a teleport, a change of target). */
void e_follow_cam_cut(e_follow_cam *f);

/*
 * One frame of the follow camera (see above): moves the state and writes the
 * position, yaw and pitch of `cam`. orbit, in [-1, 1], turns the camera around
 * the target (+ = counter-clockwise seen from above) at orbit_rate; dt in
 * seconds, >= 0 (0 with a cut places the camera at once). `w` is the world the
 * walls are read from.
 */
void e_follow_cam_update(e_follow_cam *f, const e_follow_cam_config *cfg, const e_world *w,
                         e_camera *cam, const e_cam_target *target, e_fx orbit, e_fx dt);

/* ------------------------------------------------------------------------- */
/* Free camera                                                               */
/* ------------------------------------------------------------------------- */

/* Tuning of the free camera. */
typedef struct e_fly_cam_config {
    e_fx    speed;       /* metres per second at an axis of 1 */
    int32_t turn_rate;   /* angle units per second at an axis of 1 */
} e_fly_cam_config;

/* The controls of one frame, each in [-1, 1] (0 = idle). */
typedef struct e_fly_cam_input {
    e_fx move;           /* + forward along the view direction */
    e_fx strafe;         /* + right */
    e_fx rise;           /* + up, along the world's Y */
    e_fx turn;           /* + turn left (counter-clockwise) */
    e_fx pitch;          /* + look up */
} e_fly_cam_input;

/* Turns then moves `cam` by dt seconds of the controls `in`. It flies through
 * walls; the pitch stays within E_CAMERA_PITCH_MAX. No state of its own. */
void e_fly_cam_update(e_camera *cam, const e_fly_cam_config *cfg, const e_fly_cam_input *in,
                      e_fx dt);

#endif /* E_GAME_CAMERA_H */
