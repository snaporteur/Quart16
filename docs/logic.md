# Entities and gamestates

How a game describes its logic as data. The formats are in [formats.md](formats.md#9-entities-classes-and-loadgroups);
the API is `src/engine/logic/e_logic.h`.

## The three ideas

- An **entity** is something placed in a scene that has a class. When something happens to it an
  **output** fires, and each line of its `outputs` sends an **input** to another entity.
- A **loadgroup** is a set of entities that come and go together.
- A **gamestate** is a state machine that listens to outputs, sends inputs, loads groups, and can
  run another gamestate. Chapters, missions, menus, quests or the weather are all gamestates: the
  engine has no word for any of them.

Use entities for what is local (this button opens that door) and gamestates for what follows an
order. A gamestate never has to clean up: what it or its state loaded is unloaded when it ends, and
the messages it sent with a delay are cancelled. Its variables are its own; gamestates only
share the flags declared by the project's ones and the results they ended with.

## Layers

| Part | Holds | Knows |
|---|---|---|
| `engine/logic/` | entities, messages, loadgroups, gamestates; `logic_*`, `math_counter`, `trigger_*`, `func_button`, `prop_dynamic` | the world and the data |
| `engine/play/e_play_classes.*` | `player`, `npc_spawner`, `vehicle_spawner`, `trigger_hurt`, `game_events`, `item_pickup`, `func_door`, `func_door_rotating` | the actors and vehicles |
| `engine/ui/` | `ui_panel`, `ui_button`: the panels ([ui](ui.md)) | the logic and the 2D layer |
| the game (`game/g_logic.c`) | its own classes (`projects/TinyCity/classes.json`), what a scene change or a cutscene means | everything |

The test `logic_knows_no_gameplay` checks the first line. A game registers the sets it wants
in `e_logic_config.sets`; a set that is not registered, or a game that never calls `e_logic_init`,
does not link the code. Without the module every entity is there, loadgroups included.

**To add a class to the game:** declare it in `projects/TinyCity/classes.json`, then answer to its inputs and
events (`E_ENT_EV_*`) in an `e_class_set`, like `g_lg_input` and `g_lg_event`. The numbers are
`DATA_CLASS_*`, `DATA_IN_*`, `DATA_OUT_*` and `DATA_KEY_<CLASS>_<KEY>`. A class of the game with the
name of an engine's class adds to it (the demo gives the player `GiveAmmo` and `ToggleFarView`).

**To add one to the engine:** `workflow/compiler/src/classes.json` (at the end of the list), the
enums of `e_assets.h`, and the code. The generated data asserts that they match.

## A frame

`e_logic_update(e, dt, &player)`, after everything moved:

1. the zones the player is in: touch, inside, untouch (the player only: one zone query, from the
   player's car while it drives). A `trigger_multiple` or `trigger_once` may ask for the player on
   foot or driving (`activator`), or driving the car of one `vehicle_spawner` (`vehicle`): the game
   tells the logic how the player is before the update (`e_play_set_activator`);
2. timers, of every scene; the sets' own update (spawners);
3. delays count down; the states' `after` rules;
4. the messages that are due, the oldest first.

Messages wait in one fixed queue, so an output can fire from anywhere (a play event, a callback), and
an input can spawn, remove or unload. A message without delay sent by another is delivered
in the same frame. At most `E_LOGIC_PER_FRAME` are: a loop of relays costs time but does not freeze
the game. A full queue (`E_LOGIC_QUEUE`) asserts in debug and counts in `e_logic_dropped`.

With `dt = 0` only what is due is delivered: the demo does that during a cutscene, where delays
and timers stand still.

## State

Everything is in one block without pointers to anything but flash (about 2.9 KB of the engine heap,
allocated only when the data has entities). It survives scene changes; an entity with
`"reset": true` starts again whenever its scene is entered. Loading a group resets its entities.
Entering a scene, a respawn or a teleport does not trigger the zones one lands in. An `item_pickup`
has no zone: its distance to the player is looked at every frame, so one that lies there is taken.
**This is how to give the first weapons:** items under the player's spawn. The player starts with
none, and keeps its weapons and its rounds when it dies.

A **spawner** owns what it spawned: it goes with its loadgroup, and comes back with its scene unless
it died. When the pool is full it takes the place of an AI actor or vehicle.

**The flow of a game is gamestates, not C** (the owner, 2026-12-01): the title, the intro and the
missions of the demo are. A gamestate changes scene with a `point_changescene` (`Change`, then
`OnArrive` in the frame the player is there) and plays a cutscene with a `point_cutscene`. C keeps
what runs every frame or is critical, and offers inputs and outputs.

**`snapshot`** keeps the variables and the state of the running gamestate; **`restore`** comes back
to them (or to the start), with its groups as new and without running `exit`. The demo adds
the player's place and revives it. With a `goto` after it, a snapshot comes back to the new state.

## Loadgroups

Content is in flash, so loading marks entities as present: no loading time, no memory.
The renderer (`e_render_cull.c`) and the volume iterator (`e_world_volume.c`) skip the absent ones,
for one test per instance or volume; `e_instance` and `e_volume` did not grow. What follows:

- what can disappear is never an occluder for the visibility sets: keep big buildings out;
- it may not stand on cells without a floor (the compiler refuses it);
- terrain and roads never change;
- a blocking object loaded around the player lets it walk out.

## Limits

`E_MAX_ENTS` 512, `E_MAX_ENT_VALUES` 128, `E_MAX_ONCE` 1 024, `E_MAX_GROUPS` 64, `E_MAX_GS_VARS` 64,
`E_MAX_GS_FLAGS` 64, `E_MAX_GS_RESULTS` 256, 4 stacks of 4 gamestates (`core/e_config.h`, checked by
the compiler). Scenery is not counted.

## Saving

A saved game is one blob that the platform stores (`e_platform_save_write` / `_read`, weak
defaults that store nothing): a header (magic `TSAV`, `E_SAVE_FORMAT`, the hash of the game data
`DATA_HASH`, the size, a CRC-32), then **parts** (`src/engine/core/e_save.h`). The engine gives two:

- the logic's (`e_logic_save_part`, `logic/e_logic_save.c`): the block of state above without its
  pointers and its zones: gamestates (states, times, snapshots), variables, flags, results,
  loadgroups, every entity's state bits and value, the messages waiting;
- the panels' (`e_ui_save_part`): the overlays shown; a loaded game has no menu open.

The game adds its own; the demo's (`game/g_save.c`): the scene, where the player is (its car's
place when it drives) and its heading, its health, its weapons and rounds, the place of the
gamestates' snapshot. Not saved: the other characters, the cars, the AI, the police (no stars
after a load), the impacts.

Every part has one size for given data, so the blob has one size (1.5 KB for the small test map,
1.46 KB for the test city). It is built in the frame arena for the time of the call. A blob of other
data (the hash), of another format, cut short or damaged (the CRC) is refused and nothing
changes; every part checks its bytes before any is taken.

**Loading** puts the logic back without running anything (no `enter` action, no output, the
gamestates' time goes on), then the game enters the saved scene as a scene change does: the
entities flagged `reset` start again, `logic_auto` fires `OnMapSpawn`, the spawners bring their
actors and cars back (a dead one stays dead), and the player is put at its place, out of any car,
without touching the zones there.

In data: the player's inputs `SaveGame` and `LoadGame` (done after the logic of the frame), its
outputs `OnGameSaved`, `OnSaveFailed` (dead, or the platform could not store it), `OnGameLoaded`,
`OnLoadFailed`; the ui value `save` is 1 while a valid save is stored. The demo: "Sauver" in the
weapon menu, "Continuer" on the title (shown while `save` is 1), nothing in the gamestates.

Where it is stored: desktop, `tinyengine.sav` next to the executable (`--save PATH`); NumWorks, the
Python script `<game>_save.py` of Epsilon's storage, a signed token in comments
(`platform/common/save_text.h`; the host build: a file, `EADK_SIM_SAVE`; the N0120 emulator:
none); Casio, `\\fls0\TESAVE.dat`. The calculators' storage has never run
([devices](devices.md#saving-on-the-calculators-never-run)).

## Showing where to go

A **marker** is a `prop_dynamic` on the demo's object `marker` (a bright unlit ring 3 m wide, no
collision): placed with `"hidden": true`, a gamestate sends it `Show` with the objective and `Hide`
when it is reached. To ask for a car somewhere, put a `trigger_once` with `"vehicle": "<spawner>"`
(or `"activator": "in_vehicle"` for any car) on the same spot; its `OnTrigger` hides the marker and
tells the gamestate (`test_features`, `zones_can_ask_for_the_player_on_foot_or_driving`).

## Doors

A `func_door` slides, a `func_door_rotating` turns around its object's origin. It stays an
instance of the scene, drawn displaced (`e_world.moves`, 16 B of engine heap per door of the scene
that has the most): it takes none of the `E_MAX_DYNAMIC` places, and only the instances of an entity
look in that table. Its volumes never move: they block while it is shut, and not while it opens, is
open or shuts. While somebody, a car included, stands in them it stops shutting, so it never crushes
nor shuts anybody in. The compiler grows the chunk boxes and the PVS targets by how far the door
reaches. USE in the zone of its object opens or shuts it (`use`).
