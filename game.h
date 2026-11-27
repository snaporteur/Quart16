/*
 * game.h - gameplay (task T8): the player box, its controls and the
 * third-person camera.
 *
 * The engine calls g_init and g_update from e_init and e_update (they are also
 * declared in e_engine.h, which is where the engine sees them). Game code uses
 * the g_ prefix and only the public engine API.
 *
 * ---------------------------------------------------------------------------
 * Controls (engine buttons; desktop keys of main.c in brackets, US layout)
 * ---------------------------------------------------------------------------
 * Play mode:
 *   UP / DOWN    [arrows]     walk forward / backward along the heading
 *   LEFT / RIGHT [arrows]     turn left / right (tank controls)
 *   A            [Z]          run (hold, x1.8)
 *   B            [X]          jump (only on the ground)
 *   L / R        [Q / W]      orbit the camera left / right around the player
 *   SELECT       [Backspace]  respawn at the spawn point, camera behind
 *   START        [Enter]      toggle the debug free camera
 * Debug free camera (the player is frozen but still drawn):
 *   UP / DOWN    fly forward / backward along the view direction
 *   LEFT / RIGHT turn the camera
 *   L / R        strafe left / right
 *   A / B        rise / sink
 *   X / Y        [A / S]  pitch up / down
 *   START        back to play mode (the follow camera snaps behind the player)
 *
 * ---------------------------------------------------------------------------
 * State
 * ---------------------------------------------------------------------------
 * The game state is a single static g_state in game.c (no heap use), reset by
 * g_init. g_get_state exposes it for tests and tools; game code outside
 * game.c should treat it as read-only.
 */
#ifndef GAME_H
#define GAME_H

#include "e_engine.h"

/* Player box: 0.5 m square footprint, 1.8 m tall (the player prefab's size). */
#define G_PLAYER_HALF_W   E_FX_FRAC(1, 4)
#define G_PLAYER_HEIGHT   E_FX_FRAC(9, 5)
/* Eye height used as the camera focus, above the feet. */
#define G_PLAYER_HEAD     E_FX_FRAC(8, 5)

#define G_WALK_SPEED      E_FX(4)              /* m/s */
#define G_RUN_FACTOR      E_FX_FRAC(9, 5)      /* x1.8 with A held */
#define G_ACCEL           E_FX(24)             /* m/s^2 towards the wanted speed */
#define G_TURN_RATE       0x8000               /* angle units/s: 180 deg/s */
#define G_JUMP_SPEED      E_FX_FRAC(9, 2)      /* 4.5 m/s, a ~1 m high jump */

/* Follow camera. */
#define G_CAM_DIST        E_FX_FRAC(9, 2)      /* 4.5 m from the head */
#define G_CAM_ELEV        E_ANGLE_DEG(15)      /* above the head, seen from it */
#define G_CAM_MIN_DIST    E_FX(1)              /* never closer to the head */
#define G_CAM_WALL_MARGIN (E_NEAR + E_FX_FRAC(1, 10)) /* gap kept before a hit */
#define G_CAM_FLOOR_GAP   E_FX_FRAC(3, 10)     /* above the floor under it */
#define G_CAM_ORBIT_RATE  0x5555               /* L/R orbit: 120 deg/s */
#define G_CAM_LOOK_UP     E_FX_FRAC(1, 4)      /* look this far above the head */

/* Debug free camera. */
#define G_FLY_SPEED       E_FX(8)
#define G_FLY_TURN_RATE   0x4000               /* 90 deg/s */

typedef struct g_state {
    /* Player. */
    e_body   body;          /* feet at (x, y, z) */
    e_angle  heading;       /* yaw, 0 = north (-Z), counter-clockwise */
    e_fx     speed;         /* signed, m/s along the heading */

    /* Follow camera (smoothed values). */
    e_vec3   cam_focus;     /* lagged head position, the orbit centre */
    e_angle  cam_yaw;       /* lagged heading + orbit offset */
    e_angle  cam_orbit;     /* L/R offset added to the heading */
    e_angle  cam_elev;      /* current elevation of the orbit (signed) */
    e_fx     cam_dist;      /* current distance from the focus */
    uint8_t  cam_snap;      /* 1: next update places the camera without lag */

    /* Debug. */
    uint8_t  debug;         /* 1: free camera */
    uint32_t frames;        /* g_update calls since g_init */
} g_state;

/* Called once at the end of e_init: puts the player at the spawn point. */
void g_init(e_engine *e);

/* Called at every e_update with the same input and time step: moves the
 * player, places the camera and queues the player prefab for e_render. */
void g_update(e_engine *e, const e_input *in, e_fx dt);

/* Puts the player on the floor at (x, z), facing `heading`, standing still,
 * and snaps the camera behind it at the next update (spawn, respawn, tools and
 * tests). A position whose footprint straddles a wall is moved into the cell
 * of its centre, against the wall, instead of standing on top of the wall. */
void g_place(e_engine *e, e_fx x, e_fx z, e_angle heading);

/* The game state (see above). */
g_state *g_get_state(void);

#endif /* GAME_H */
