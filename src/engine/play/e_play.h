/*
 * e_play.h - the living world: the frame order that moves the actors, the
 * vehicles and the AI together, the notifications of what happens to them, and
 * the camera targets. Start here to build a game on the gameplay modules.
 *
 * ---------------------------------------------------------------------------
 * The modules (each optional beyond what it needs)
 * ---------------------------------------------------------------------------
 *   e_actor.h        actors: pool, intents, movement, health, drawing
 *   e_vehicle.h      vehicles: pool, physics, collisions, enter / exit,
 *                    running actors over (needs the actors)
 *   e_ai.h           walking brains and their spawner (needs the actors);
 *                    traffic: driving brains and car spawning (needs the
 *                    vehicles and a road graph)
 *   e_game_camera.h  follow and free cameras (needs none)
 * A game starts the ones it uses from g_init, with const structs describing its
 * own types and tuning. A module that is not started costs no heap, and one
 * that is never referenced is left out of the binary (--gc-sections).
 *
 * ---------------------------------------------------------------------------
 * A small game
 * ---------------------------------------------------------------------------
 *     static e_follow_cam cam;
 *
 *     void g_init(e_engine *e)
 *     {
 *         const e_game_data *d = e_engine_world(e)->data;
 *         int me;
 *         e_actors_init(e, &my_actors);              const structs of the game
 *         e_vehicles_init(e, &my_vehicles);
 *         e_ai_init(e, &my_ai);
 *         e_ai_traffic_init(e, &my_traffic);
 *         me = e_actor_spawn(e, MY_HERO, d->spawn_pos[0], d->spawn_pos[2],
 *                            d->spawn_yaw, E_CTRL_NONE, E_ACTOR_PERSISTENT);
 *         e_actor_set_player(e, me);
 *         e_follow_cam_init(&cam, &my_camera, d);
 *     }
 *
 *     void g_update(e_engine *e, const e_input *in, e_fx dt)
 *     {
 *         e_actor *me = e_actor_player(e);
 *         e_cam_target t;
 *         me->intent = my_buttons_to_intent(in);     the game's controls
 *         e_play_update(e, dt, -1, NULL);            everything moves
 *         t = e_play_camera_target(e, e_actors_player(e), cam.full_dist);
 *         e_follow_cam_update(&cam, &my_camera, e_engine_world(e),
 *                             e_engine_camera(e), &t, 0, dt);
 *         e_play_draw(e);                            and everything is drawn
 *     }
 *
 * ---------------------------------------------------------------------------
 * Frame order (e_play_update)
 * ---------------------------------------------------------------------------
 * The game first writes the intents it controls (the player, scripts). Then:
 *   1. The AI (e_ai_update): spawner, then a few brains write the intents of the
 *      AI actors.
 *   2. Actors on foot, in pool order: e_actor_step with their own intent (a
 *      dead one with a zero intent: it only falls). A living one that then
 *      stands in water drowns (e_actor_drown) and does nothing more this
 *      frame. For a living one the hook
 *      actor_acted then sees the intent; the one-shot bits are cleared; then, if
 *      the intent had E_INTENT_USE and the hook did not handle it,
 *      e_vehicle_try_enter (an actor that just got in does not leave in step 4
 *      of the same frame).
 *   3. The hook actors_done (e.g. weapons).
 *   4. Vehicles, in pool order (e_vehicle_step with the driver's intent, a zero
 *      one without a driver; one that reaches water sinks and its driver
 *      drowns); the driver's one-shot bits are then cleared. A
 *      vehicle entered in step 2 moves in the same frame.
 *   5. e_actors_tick: the dead_time of every corpse.
 * The `frozen` actor, and the vehicle it drives, are not moved. The game then
 * moves the camera and calls e_play_draw (actors, then vehicles) and its own
 * drawing.
 */
#ifndef E_PLAY_H
#define E_PLAY_H

#include "e_engine.h"
#include "e_actor.h"
#include "e_vehicle.h"
#include "e_ai.h"
#include "e_game_camera.h"

/* ------------------------------------------------------------------------- */
/* Events                                                                    */
/* ------------------------------------------------------------------------- */

/* e_play_event.kind. Unused fields are -1 (value 0). */
enum {
    E_PLAY_ACTOR_SPAWNED = 0,  /* actor: new in its slot (e_actor_spawn) */
    E_PLAY_ACTOR_REMOVING = 1, /* actor: about to leave its slot */
    E_PLAY_ACTOR_HURT = 2,     /* actor lost `value` health and lives; other:
                                  the attacker */
    E_PLAY_ACTOR_DIED = 3,     /* actor died; other: the attacker; value:
                                  the cause, E_DEATH_* (e_actor.h) */
    E_PLAY_ACTOR_REVIVED = 4,  /* actor is alive again */
    E_PLAY_PLAYER_CHANGED = 5, /* actor now has the controls; other: the
                                  previous player */
    E_PLAY_VEHICLE_SPAWNED = 6,   /* vehicle: new in its slot */
    E_PLAY_VEHICLE_REMOVING = 7,  /* vehicle: about to leave its slot */
    E_PLAY_VEHICLE_ENTERED = 8,   /* actor got into the driver's seat of
                                     vehicle */
    E_PLAY_VEHICLE_LEFT = 9,      /* actor got out of vehicle (also thrown
                                     out, or dying at the wheel) */
    E_PLAY_VEHICLE_HIT = 10,      /* vehicle ran into actor hard enough to hurt
                                     it (it may have died: E_PLAY_ACTOR_DIED
                                     came before); value: the impact speed,
                                     e_fx m/s; other: the driver */
    E_PLAY_ENTITY_SPAWNED = 11,   /* a spawner entity (e_play_classes.h) brought
                                     actor or vehicle; value: the entity, whose
                                     keys tell the game what to give it */
    E_PLAY_PICKUP_TAKEN = 12      /* actor (the player) walked over an item_pickup;
                                     value: the entity, likewise */
};

/* One thing that happened to an actor or a vehicle. */
typedef struct e_play_event {
    uint8_t kind;       /* E_PLAY_* */
    int8_t  actor;      /* actor index, or -1 */
    int8_t  other;      /* a second actor index (see the kind), or -1 */
    int8_t  vehicle;    /* vehicle index, or -1 */
    int32_t value;      /* see the kind */
} e_play_event;

/*
 * Receives every event, synchronously, from inside the call that caused it,
 * after the engine's own modules have reacted. `ev` is only valid during the
 * call. The listener may read everything and change the game's own data; it must
 * not spawn or remove actors or vehicles (do that from the frame's code).
 */
typedef void (*e_play_listener_fn)(e_engine *e, const e_play_event *ev, void *user);

/* Sets the game's listener (one per engine, NULL: none), from g_init before the
 * first spawn to see them all. e_init forgets it. */
void e_play_set_listener(e_engine *e, e_play_listener_fn listener, void *user);

/* ------------------------------------------------------------------------- */
/* Frame                                                                     */
/* ------------------------------------------------------------------------- */

/* The game's insertion points in e_play_update; any function may be NULL. */
typedef struct e_play_hooks {
    /*
     * A living actor on foot has just moved (step 2), its intent still holding
     * this frame's one-shot bits: the place for the game's own actions. Return
     * non-zero when the game handled its E_INTENT_USE (a door, a pickup), so
     * that no vehicle is entered.
     */
    int (*actor_acted)(e_engine *e, int actor, void *user);
    /* Every actor has moved, no vehicle yet (step 3). */
    void (*actors_done)(e_engine *e, e_fx dt, void *user);
    void *user;         /* passed to both */
} e_play_hooks;

/*
 * Simulates one frame of dt seconds in the order above, for the modules that are
 * started. `frozen` is the index of an actor not to move this frame, with the
 * vehicle it drives (a paused player under a free camera), or -1. `hooks` may
 * be NULL. Call it once per g_update.
 */
void e_play_update(e_engine *e, e_fx dt, int frozen, const e_play_hooks *hooks);

/* Queues the actors then the vehicles for the next e_render (e_actors_draw,
 * e_vehicles_draw). Call it every frame, after the camera moved. */
void e_play_draw(e_engine *e);

/* Empties every started module: actors, vehicles and the AI's spawner (e.g.
 * after e_set_scene). No event is sent; the seed and switches of the AI stay. */
void e_play_reset(e_engine *e);

/* ------------------------------------------------------------------------- */
/* Camera                                                                    */
/* ------------------------------------------------------------------------- */

/*
 * What the follow camera orbits for actor `actor` (e_game_camera.h): on foot its
 * head (type head, dead_head once dead), behind its heading, at `foot_dist`
 * (normally e_follow_cam.full_dist); driving, a point cam_height above the
 * vehicle's floor, behind it, at the vehicle type's cam_dist. All zero for an
 * invalid actor.
 */
e_cam_target e_play_camera_target(e_engine *e, int actor, e_fx foot_dist);

#endif /* E_PLAY_H */
