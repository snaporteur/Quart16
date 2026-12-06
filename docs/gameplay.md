# Gameplay

The engine provides the parts of a living world: actors, vehicles, AI, cameras, the order in
which they move each frame, notifications of what happens to them, and cutscenes
(`src/engine/play/`). A game describes its own types and tuning with `const` structs and
decides the rules. Each header documents its module in full; this page is the overview.
[tests/test_play.c](../tests/test_play.c) exercises the modules with a game of its own, without
any code of the demo.

Units everywhere: metres and seconds in `e_fx`, angles in `e_angle` (65536 = one turn,
0 = north, counter-clockwise seen from above).

## Modules

| Module | Header | Needs | Persistent heap |
|---|---|---|---|
| Actors | `e_actor.h` | | 76 B per slot |
| Vehicles | `e_vehicle.h` | actors | 60 B per slot |
| AI: walkers and spawner | `e_ai.h` | actors | 33 B per actor slot, about 950 B shared |
| AI: traffic | `e_ai.h` | AI, vehicles, a road graph | 1 B per vehicle slot |
| Frame, events, camera targets | `e_play.h` | whatever is started | |
| Follow and free cameras | `e_game_camera.h` | nothing | none: the game owns the state |
| Cutscenes | `e_engine.h` | cutscenes in the data | part of the engine state |

Each module also takes a few tens of bytes for itself.

**Starting.** `e_actors_init`, `e_vehicles_init`, `e_ai_init` and `e_ai_traffic_init` are
called from `g_init`, in that dependency order, because the persistent arena closes when
`g_init` returns. Each returns 0 and changes nothing when its configuration is invalid, a
module it needs is missing, it already runs, or the heap is full. The structs and the tables
they point to are read in place: they must be static.

A module that is not started costs no RAM, and its functions then find nothing. The engine
reaches the vehicles and the AI through pointers, so a game that never calls their `init`
functions does not link them on the desktop and the NumWorks.

## The frame

The game first writes the intents it controls, then calls `e_play_update(e, dt, frozen,
hooks)` once per `g_update`:

| Order | What moves |
|---|---|
| 1 | The AI: the spawner, then a few brains write intents |
| 2 | Actors on foot, in pool order: movement from their intent (a corpse only falls). For each living one the hook `actor_acted` sees the intent, the one-shot bits are cleared, and `E_INTENT_USE` enters the vehicle within reach unless the hook handled it |
| 3 | The hook `actors_done` (the demo's weapons) |
| 4 | Vehicles, in pool order, from their driver's intent (zero without a driver). A vehicle entered in this frame moves in it |
| 5 | The dead time of every corpse (`e_actors_tick`) |

`frozen` names an actor that is not moved, with the vehicle it drives (a paused player under a
free camera), or −1. The game then moves the camera and calls `e_play_draw`, which queues the
actors and the vehicles for the next render. Dynamic objects share `E_MAX_DYNAMIC` (28) per
frame: pools, cutscene actors and the game's own draws together.

`e_play_reset` empties every started pool and the spawner, without events (after a scene
change).

### Events

`e_play_set_listener(e, listener, user)` sets **the** listener, one per engine, called
synchronously from inside the call that caused the event, after the engine's modules reacted.
Set it in `g_init` before the first spawn to see every spawn.

| `e_play_event.kind` | When | `other`, `value` |
|---|---|---|
| `E_PLAY_ACTOR_SPAWNED`, `_REMOVING` | a slot is filled, or about to be freed | |
| `E_PLAY_ACTOR_HURT` | damage survived | attacker; health lost |
| `E_PLAY_ACTOR_DIED`, `_REVIVED` | death, revival | attacker (death) |
| `E_PLAY_PLAYER_CHANGED` | `e_actor_set_player` | previous player |
| `E_PLAY_VEHICLE_SPAWNED`, `_REMOVING` | vehicle slots | |
| `E_PLAY_VEHICLE_ENTERED`, `_LEFT` | an actor gets in or out (also thrown out or dying) | |
| `E_PLAY_ENTITY_SPAWNED` | a spawner entity brought an actor or a vehicle | the entity (its keys tell the game what to give it) |
| `E_PLAY_PICKUP_TAKEN` | the player walked over an `item_pickup` | the entity (likewise) |
| `E_PLAY_VEHICLE_HIT` | a vehicle hits an actor hard enough to hurt it | driver; impact speed, m/s |

The listener may read everything and change the game's own data. It **must not spawn or remove**
actors or vehicles; that rule is documented, not enforced. Do it from the frame's code.

## Actors

An actor (`e_actor`) is any character: the player, a pedestrian, a story character, a
creature. One function moves all of them from an intent.

- **Types** (`e_actor_type`, in a `const` table): the prefab and the corpse prefab, the body
  (`half_w`, `height`, eye heights, corpse length), the movement (`walk_speed`, `run_factor`,
  `accel`, `jump_speed`, `turn_rate`), the animations by name with their speed thresholds, and
  `max_health`.
- **Pools of types** (`e_type_pool`, optional, for actors and vehicles): types that stand for one
  kind, with the list to draw from. The spawner entities name a pool, and may choose an object of it.
- **Pool:** `e_actor_spawn` and `e_actor_remove`; slots are addressed by index. The player
  cannot be removed.
- **Controllers** (`ctrl`): `E_CTRL_NONE`, `E_CTRL_PLAYER`, `E_CTRL_AI`, `E_CTRL_SCRIPT`, and
  `E_CTRL_GAME` and above for the game's own. `e_actor_set_player` gives the controls to any
  living actor; the previous player goes back to its default controller with a zero intent.
- **Flags:** active, persistent (never despawned by the spawner), in a vehicle, dead, hidden,
  and three free for the game (`E_ACTOR_GAME_FLAGS`).

### Intents

A controller writes `actor->intent`: `move` and `turn` in [−1, 1] and button bits. The same
intent drives an actor on foot or its vehicle.

| Field | On foot | Driving |
|---|---|---|
| `move` | forwards / backwards | throttle / brake then reverse |
| `turn` | turn left (+) / right | steer left (+) / right |
| `E_INTENT_RUN` (held) | run | |
| `E_INTENT_JUMP` (once) | jump | |
| `E_INTENT_USE` (once) | enter a vehicle | leave it |
| `E_INTENT_GAME(0..7)` | the game's actions | |

`move`, `turn` and the held bits stay until the controller changes them. The one-shot bits (jump,
use and the game bits listed in `e_actors_config.oneshot`) are cleared once a frame applied
them, so a brain that thinks a few times per second acts once.

**Movement** (`e_actor_step`): tank turning, also in the air; speed towards
`walk_speed × move` (times `run_factor`) at `accel`, on the ground only; jumps; gravity,
steps and walls through `e_world_move_box`.

**Health and death.** `e_actor_damage` takes health (not from actors in vehicles) and kills at
0; `e_actor_kill` kills at once, throwing a driver out first, and turns the body so that it
lies clear of walls; `e_actor_revive` restores full health where the body is. A dead actor
ignores its intent. `E_PLAY_ACTOR_DIED` carries the cause (`E_DEATH_KILLED`,
`E_DEATH_DROWNED`).

**Water.** A living actor on foot whose feet touch the top of a water cell (`E_CELL_WATER`,
`e_world_in_water`) drowns at once (`e_actor_drown`: no attacker), in step 2 of the frame; a
bridge deck over the water is dry. The AI's pedestrians never step on water.

**Drawing** (`e_actors_draw`): the prefab with the idle, walk or run animation of its speed;
the corpse prefab when dead; nothing in a vehicle, when hidden, or for the player while a
cutscene's `player` actor stands in.

The engine keeps no inventory: a game stores its per-actor data in arrays indexed by slot and
resets them on `E_PLAY_ACTOR_SPAWNED`.

## Vehicles

A vehicle (`e_vehicle`) is driven by the intent of its driver.

- **Types** (`e_vehicle_type`): prefab, outline (`half_w`, `half_l`, `height`, `probe_half`),
  speeds and accelerations, steering (`yaw_per_mps` = 65536 / (2π R) for a turn radius R, up to
  `yaw_rate_max`), bounce, entry and exit distances, crush speeds and damage, and the follow
  camera's distance and height.
- **Limits checked by `e_vehicles_init`:** `half_w` ≤ `half_l` ≤ 5 × `probe_half`,
  1/16 m < `probe_half` ≤ `half_w`, and neither top speed above 40 m/s (a step is at most
  0.1 s, in at most 8 sub-steps of 0.5 m).
- **Physics:** an arcade bicycle model without sideways slip: speed from the throttle, brake,
  reverse, coasting and drag; yaw rate proportional to speed; no turning in place.
- **World collisions:** 7 square probes in the vehicle's frame (3 along the axis, 4 at the
  corners) against `e_world_floor_under`; a blocked axis is bisected and stops. It climbs and
  descends steps up to 0.5 m and falls otherwise; it never pitches or rolls.
- **Other vehicles:** three circles each (five for a long one); the moving one is pushed out and bounces.
- **Actors:** pushed aside; hit by the front (or the back when reversing) they take damage from
  `crush_speed` and die from `crush_kill_speed`, with the driver as attacker.
- **Getting in and out:** `e_vehicle_try_enter` takes the nearest vehicle within `enter_dist`,
  throwing out its driver unless it is the player's; the player's last vehicle becomes
  persistent (`E_VEHICLE_LAST_DRIVEN`). `e_vehicle_exit` puts the driver beside the door, or on
  another free side.
- **Water:** a vehicle whose centre ends a step on a water cell sinks (`E_VEHICLE_SUNK`): it
  stops for good, its driver drowns, and no one gets in again. The AI's cars stay on their
  lanes, so only a car pushed or driven there sinks.

## AI

`e_ai.h` documents the brains in detail. A brain only writes intents; the movement is the same
as the player's.

- **Walkers** (`e_ai_init`, actors with `E_CTRL_AI` on foot): stroll on the walkable cells, keep
  right, pause, choose a place of the neighbourhood and go there. Before a crossing they wait until
  no car comes. A per-frame reflex stops them before they step off the pavement.
- **Variety:** the spawner draws from the lists of types of the configuration, a type listed several
  times coming more often; one that is already in the world is drawn again, once. A list of one
  type draws no random number.
- **Threats** (`e_ai_threat.c`): a vehicle that is about to run them over (they step aside, or
  freeze, 1 in `freeze_odds`), one that somebody else than the AI drives on the pavement, an alert,
  being thrown out of a car. A parked car, the traffic on the road and the player on foot
  (`flee_player_dist` 0) frighten nobody.
- **Paths** (`e_ai_path.c`): a breadth-first search in a window of 32 × 32 cells, one at a time for
  everybody, 32 cells per frame. A walker keeps the first 24 steps and asks again at their end; a
  goal outside the window is reached in several searches. A way that first goes away from the goal
  by more than the window is not found.
- **Traffic** (`e_ai_traffic_init`): drivers follow the lanes, slow down for turns and keep to the
  limits. They look along their way, so what is beside a bend does not stop them; let pedestrians
  finish crossing; take turns at the junctions (the first to ask goes, after about 10 s they go
  anyway); drive round what is parked when the left is free; back out when stuck; speed up for a
  while when there is an alert.
- **Orders** (`e_ai_order`): wander, stay, go to a point, follow an actor, flee from a point, attack an
  actor, on foot or at the wheel; flags to run, to leave the pavement, to fear nothing. `e_ai_order_state` tells
  when it is done. In data: the inputs of `npc_spawner`.
- **Attacks** (`E_AI_ORDER_ATTACK`): the engine approaches, faces, checks the range and the line of
  sight, and sets the intent bits `attack_buttons`; how far the actor reaches comes from the game
  (`attack_range`). Attackers fear nothing. One at the wheel drives near its target and gets out.
  Nobody shoots at who drives: actors in a vehicle cannot be hurt. In the demo an attacker hits
  nobody but its target, for a third of the damage and half as often (`G_WPN_NPC_*`).
- **Spawner:** every `spawn_period` frames it removes its own walkers, corpses and vehicles
  that are too far or hidden too long, and spawns at most one vehicle (with its driver) and one
  walker, out of view, between `spawn_min_dist` and `spawn_max_dist` from the camera, in the
  active chunks. It keeps `free_actors` and `free_vehicles` slots free and never removes the
  player, persistent actors or vehicles.
- **Reinforcements:** `e_ai_spawn_walker` and `e_ai_spawn_driver` bring an actor of a type as the
  spawner would, out of view, keeping the free slots (a hidden walker makes room); `e_ai_pick_type`
  draws its type from a pool. The demo's police (`g_police.h`) is crimes, a level, these and the order
  to attack: the engine knows no police.
- **Alerts:** `e_ai_alert(e, x, z, radius)` makes walkers flee; the module raises one itself
  around a death and around an actor a vehicle hurt.
- **Thinking budget:** `thinks_per_frame` decisions in turn over all slots, plus up to
  `urgent_per_frame` urgent ones. The random numbers come from the config's seed
  (`e_ai_seed`), so runs repeat.

Other controls: `e_ai_set_enabled` stops it (tests, scripted scenes), `e_ai_clear` removes what
it owns, `e_ai_think` and `e_ai_drive` make one decision on demand.

Several driving heuristics (look-ahead distances for obstacles, braking factors, the distance
at which a driver counts as lost) are constants of `e_ai_traffic.c` tuned for a car 4.2 m long;
a longer vehicle (a truck, a bus) adds to the distances what it has more (`e_traffic_more`), and
needs more room to spawn. The follow camera of the demo stands back and rises by the size of the
vehicle.

## Cameras

`e_game_camera.h` has two cameras that write the engine's camera (`e_engine_camera`). The
state is a struct of the game, the tuning a `const` struct.

**Follow camera** (`e_follow_cam_update`): orbits a focus near the target's head, behind its
heading, with lag. It tries the configured elevations, lowest first, and rises over a wall
rather than entering it; pulls in at once when a wall comes between and eases back out; keeps
clear of walls and above the floor; and never climbs onto a roof. At most
`nelevations + 2` raycasts per frame. `orbit` input turns it; `e_follow_cam_cut` places it
without lag after a teleport; a scene's `camera_dist` overrides the distance
(`e_follow_cam_set_scene`).

`e_play_camera_target(e, actor, dist)` gives the target for an actor: its head on foot, a
point above its vehicle while driving (with the vehicle type's distance), the body once dead.

**Free camera** (`e_fly_cam_update`): flies through walls from five axes (move, strafe, rise,
turn, pitch). For debugging or a photo mode.

## Cutscenes

The engine plays one cutscene at a time: a clock, a camera track, up to 12 actors on their own
tracks, events and subtitles ([formats.md](formats.md#6-cutscene-file)). Cutscenes are compiled
from the `cutscenes/` of the game or written as `e_cutscene` structs in C.

| Call | Role |
|---|---|
| `e_cutscene_play(e, DATA_CUTSCENE_X)`, `_play_data` | start; refused for another scene, while one runs, or with events left to take |
| `e_cutscene_step(e, in, dt)` | one frame, from `g_update`: buttons (`E_CUTSCENE_BTN_NEXT` = A, `_SKIP` = SELECT), clock, camera, actors, subtitle |
| `e_cutscene_event(e)` | the next event, or −1; all remaining events fire when it ends or is skipped |
| `e_cutscene_player(e, &pos, &yaw)` | the pose of the `player` actor, also after the end |
| `_advance`, `_skip`, `_running`, `_waiting` | control and state |

The game decides everything around it: what stops moving, what stays drawn, what the events do,
where the player ends up. The demo's `g_cutscene.c` is one answer.

## A minimal game

A complete game on the engine's modules and the demo's assets: a hero who walks and drives,
pedestrians, traffic and a follow camera. It compiles for the three targets with
`-Wconversion -Wsign-conversion`, and was run headless with assertions and UBSan. To build it,
make it the only source of `src/game/` and follow
[Building another game](architecture.md#building-another-game).

```c
/*
 * my_game.c - a small game on the engine's gameplay modules: a hero who walks
 * and drives, pedestrians, traffic and a follow camera, on the assets of the
 * demo project.
 */
#include "e_engine.h"
#include "e_play.h"
#include "data.h"

/* ---- The game's own types and tuning: const structs, read in place ------- */

enum { MY_HERO, MY_WALKER, MY_ACTOR_TYPES };
enum { MY_CAR, MY_VEHICLE_TYPES };

#define MY_ACTORS   8
#define MY_VEHICLES 4

/* Each actor and each vehicle is one object of the frame. */
E_STATIC_ASSERT(MY_ACTORS + MY_VEHICLES <= E_MAX_DYNAMIC, everything_can_be_drawn);

#define MY_PERSON(prefab_id)                                                  \
    {                                                                         \
        .prefab = (prefab_id), .corpse_prefab = DATA_OBJECT_CORPSE,           \
        .half_w = E_FX_FRAC(1, 4), .height = E_FX_FRAC(9, 5),                 \
        .head = E_FX_FRAC(8, 5), .dead_head = E_FX_FRAC(3, 5),                \
        .corpse_length = E_FX_FRAC(9, 5), .walk_speed = E_FX(4),              \
        .run_factor = E_FX_FRAC(9, 5), .accel = E_FX(24),                     \
        .jump_speed = E_FX_FRAC(9, 2), .turn_rate = 0x8000,                   \
        .anim_idle = "idle", .anim_walk = "walk", .anim_run = "run",          \
        .anim_walk_speed = E_FX_FRAC(1, 5),                                   \
        .anim_run_speed = E_FX_FRAC(22, 5), .anim_wrap = E_FX(64),            \
        .max_health = 100                                                     \
    }

static const e_actor_type actor_types[MY_ACTOR_TYPES] = {
    [MY_HERO] = MY_PERSON(DATA_PREFAB_PLAYER),
    [MY_WALKER] = MY_PERSON(DATA_PREFAB_PEDESTRIAN),
};

static const e_vehicle_type vehicle_types[MY_VEHICLE_TYPES] = {
    [MY_CAR] = {
        .prefab = DATA_PREFAB_CAR,
        .half_w = E_FX_FRAC(9, 10), .half_l = E_FX_FRAC(21, 10),
        .height = E_FX_FRAC(7, 5), .probe_half = E_FX_FRAC(4, 5),
        .max_speed = E_FX(14), .max_reverse = E_FX(4), .accel = E_FX(7),
        .brake = E_FX(12), .rev_accel = E_FX(5), .roll = E_FX_FRAC(5, 2),
        .drag = E_FX_FRAC(1, 50), .steer_rate = E_FX(5),
        .yaw_per_mps = 10430 / 5,         /* a 5 m turn radius */
        .yaw_rate_max = 0x4000, .bounce = E_FX_FRAC(1, 4),
        .enter_dist = E_FX_FRAC(3, 2), .enter_dy = E_FX_FRAC(3, 2),
        .exit_gap = E_FX_FRAC(1, 5), .door_ahead = E_FX_FRAC(2, 5),
        .crush_speed = E_FX(3), .crush_kill_speed = E_FX(6),
        .crush_damage = 17, .cam_dist = E_FX(10), .cam_height = E_FX(3),
    },
};

static const e_actors_config actors = {
    .types = actor_types, .ntypes = MY_ACTOR_TYPES, .capacity = MY_ACTORS,
};
static const e_vehicles_config vehicles = {
    .types = vehicle_types, .ntypes = MY_VEHICLE_TYPES, .capacity = MY_VEHICLES,
};

static const uint8_t walker_types[] = { MY_WALKER };
static const uint8_t car_types[] = { MY_CAR };

static const e_ai_config ai = {
    .walker_types = walker_types, .nwalker_types = E_ARRAY_COUNT(walker_types),
    .walkers = 4, .free_actors = 1,
    .spawn_min_dist = E_FX(18), .spawn_max_dist = E_FX(24),
    .despawn_dist = E_FX(34),
    .spawn_period = 4, .spawn_tries = 6,
    .hidden_limit = 120, .corpse_hidden_limit = 24, .corpse_time = E_FX(20),
    .thinks_per_frame = 2, .urgent_per_frame = 2,
    .walk_move = E_FX_HALF, .ahead_cells = 3, .search_cells = 4,
    .pause_odds = 40, .turn_odds = 8,
    .cross_time = E_FX(8), .flee_vehicle_dist = E_FX(9),
    .dodge_time = E_FX_FRAC(9, 10), .freeze_odds = 3, .flee_player_dist = 0, .flee_time = E_FX(3),
    .alert_flee_time = E_FX(5), .death_alarm_radius = E_FX(12),
    .hit_alarm_radius = E_FX(10),
    .seed = 1u,
};

static const e_traffic_config traffic = {
    .vehicle_types = car_types, .nvehicle_types = E_ARRAY_COUNT(car_types),
    .driver_types = walker_types, .ndriver_types = E_ARRAY_COUNT(walker_types),
    .vehicles = 2, .free_vehicles = 1,
    .cruise_speed = E_FX(8), .turn_speed = E_FX(4),
    .uturn_speed = E_FX_FRAC(5, 2), .look = E_FX(4), .gap = E_FX(2),
    .pass_room = E_FX(3), .stop_back = E_FX_FRAC(5, 2),
    .walker_gap = E_FX_FRAC(3, 2), .lane_search = E_FX(8),
};

static const e_follow_cam_config camera = {
    .distance = E_FX_FRAC(9, 2),
    .elevations = { E_ANGLE_DEG(15), E_ANGLE_DEG(45), E_ANGLE_DEG(75) },
    .nelevations = 3,
    .min_dist = E_FX(1), .wall_margin = E_FX_FRAC(7, 20),
    .floor_gap = E_FX_FRAC(3, 10), .clearance = E_FX_FRAC(3, 10),
    .pull_step = E_FX_FRAC(1, 4), .look_up = E_FX_FRAC(1, 4),
    .orbit_rate = 0x5555,
    .rate_focus = E_FX(10), .rate_yaw = E_FX(4), .rate_elev = E_FX(2),
    .rate_dist = E_FX(3),
};

/* ---- State: static, no allocation ---------------------------------------- */

static struct {
    e_follow_cam cam;
    uint16_t deaths;
} my;

/* ---- The game ------------------------------------------------------------ */

/* Everything that happens to actors and vehicles arrives here. It must not
 * spawn or remove any: g_update does that. */
static void on_event(e_engine *e, const e_play_event *ev, void *user)
{
    (void)e;
    (void)user;
    if (ev->kind == E_PLAY_ACTOR_DIED) {
        my.deaths++;
    }
}

/* -1, 0 or +1 from two buttons. */
static e_fx axis(uint32_t held, uint32_t plus, uint32_t minus)
{
    return (((held & plus) != 0) - ((held & minus) != 0)) * E_FX_ONE;
}

/* The controls: one intent, whether the hero walks or drives. */
static e_intent intent_from(const e_input *in)
{
    e_intent it = { 0, 0, 0, 0 };
    it.move = axis(in->held, E_BTN_UP, E_BTN_DOWN);
    it.turn = axis(in->held, E_BTN_LEFT, E_BTN_RIGHT);
    if (in->held & E_BTN_A) it.buttons |= E_INTENT_RUN;
    if (in->pressed & E_BTN_B) it.buttons |= E_INTENT_JUMP;
    if (in->pressed & E_BTN_Y) it.buttons |= E_INTENT_USE;
    return it;
}

/* Called once by e_init: the only moment where the modules can be started. */
void g_init(e_engine *e)
{
    const e_game_data *d = e_engine_world(e)->data;
    int ok, hero;

    ok = e_actors_init(e, &actors) && e_vehicles_init(e, &vehicles) &&
         e_ai_init(e, &ai) && e_ai_traffic_init(e, &traffic);
    E_ASSERT(ok);
    (void)ok;
    my.deaths = 0;
    e_play_set_listener(e, on_event, NULL);
    hero = e_actor_spawn(e, MY_HERO, d->spawn_pos[0], d->spawn_pos[2],
                         d->spawn_yaw, E_CTRL_NONE, E_ACTOR_PERSISTENT);
    (void)e_actor_set_player(e, hero);
    e_follow_cam_init(&my.cam, &camera, d);
}

/* Called by every e_update. */
void g_update(e_engine *e, const e_input *in, e_fx dt)
{
    const e_game_data *d = e_engine_world(e)->data;
    e_actor *hero = e_actor_player(e);
    e_cam_target target;

    /* The game writes the intents it controls, and applies its rules. */
    if ((hero->flags & E_ACTOR_DEAD) && (in->pressed & E_BTN_Y)) {
        e_actor_revive(e, e_actors_player(e));
        e_actor_place(e, hero, d->spawn_pos[0], d->spawn_pos[2], d->spawn_yaw);
        e_follow_cam_cut(&my.cam);
    } else {
        hero->intent = intent_from(in);
    }

    /* The engine moves the AI, the actors and the vehicles. */
    e_play_update(e, dt, -1, NULL);

    /* The camera, once everything has moved. */
    target = e_play_camera_target(e, e_actors_player(e), my.cam.full_dist);
    e_follow_cam_update(&my.cam, &camera, e_engine_world(e), e_engine_camera(e),
                        &target, axis(in->held, E_BTN_L, E_BTN_R), dt);

    /* Draw: queued for the next e_render, so every frame. A red bar counts the
     * deaths. */
    e_play_draw(e);
    e_draw_rect(e, 4, 4, 6 * my.deaths, 4, E_RGB(255, 0, 0));
    if (hero->flags & E_ACTOR_DEAD) {
        e_draw_text(e, 4, 12, "Y: get up", E_RGB(255, 255, 255));
    }
}
```

## The demo game

`src/game/` holds what belongs to this game only.

| Module | Holds |
|---|---|
| `game.c`, `game.h` | `g_init` / `g_update` and their frame order, the buttons, respawn, doors, scene switching, which camera follows what |
| `g_defs.c`, `g_defs.h` | the character and car types, pool sizes (12 characters, 8 cars), AI, traffic and camera settings, the intent bits `G_INTENT_FIRE` and `G_INTENT_NEXT_WEAPON` |
| `g_weapon.c`, `g_weapon.h` | the pool `weapon` of the data (the pistol; the tests add a rifle): ammunition per actor slot, hitscan with auto-aim, impact markers, the weapon in hand, the alert around a shot |
| `g_hud.c`, `g_hud.h` | the values of the panels ([ui](ui.md)); frame rate and camera position in the debug camera |
| `g_cutscene.c`, `g_cutscene.h` | the world frozen during a cutscene |
| `g_logic.c`, `g_logic.h` | the game's entity classes, the objective and the messages |

**Frame** (`game.h` documents it): a running cutscene takes the whole frame; otherwise
the menus take the buttons ([ui](ui.md); under one that pauses, nothing moves), START
toggles the debug camera; a dead player respawns after 3 s (or SELECT in debug mode) with its
weapons; the player's buttons become its intent; `e_play_update` runs with the weapon hooks;
the entities and gamestates run; a scene asked for by a door is switched to; the follow or free camera moves; characters,
cars, weapons and the panels are drawn. The title, the intro and what follows are gamestates.

**Doors** are `trigger_changescene` entities ([logic](logic.md)): USE inside one goes there. Only the
player's state follows (health, weapons, ammunition); every other character, car and impact is
removed. The demo city has no entity; the test project has two doors and two missions.

**Controls:**

| Button (desktop key) | On foot | Driving |
|---|---|---|
| Up / Down | walk | throttle / brake and reverse |
| Left / Right | turn | steer |
| A (Z) | run | |
| B (X) | jump | |
| Y (S) | use (door, button), enter a car | leave the car |
| X (A) | fire (hold) | |
| SELECT (Backspace) | weapon menu (next weapon without a panel that SELECT opens) | weapon menu |
| L / R (Q / W) | orbit the camera | orbit the camera |
| START (Enter) | debug free camera | debug free camera |

In the debug camera the player is frozen; arrows fly and turn, L / R strafe, A / B rise and
sink, X / Y pitch, SELECT respawns the player. In a cutscene, A goes past a waiting subtitle
and SELECT skips it. In a menu, the arrows move the focus, A (Z) presses and B (X) cancels.
