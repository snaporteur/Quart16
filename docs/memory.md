# Memory

RAM is the scarcest resource, on the NumWorks above all. The engine never calls `malloc`: its
RAM is one static heap plus a few small static variables, and the game content stays in flash.

All figures below were measured on the demo game on 2026-11-29 unless said otherwise.

## Budgets

| Limit | Value | Enforced by |
|---|---|---|
| NumWorks external app, `.data + .bss` | 149 080 B (0x240129A8–0x24037000, read from a calculator on Epsilon 22.2.8); the stack is the OS's | the `numworks` build links `<name>.bin` against that range and fails past it |
| Engine heap, NumWorks and desktop | 143 360 B (140 KB) | `E_HEAP_SIZE` |
| Engine heap, Casio | 204 800 B (200 KB) | `E_HEAP_SIZE` |
| Engine core RAM (`src/`, game, heap) | at most 200 KB; platform buffers (VRAM, raylib) not counted | design rule |
| Game data in flash | 5 120 KiB for the demo (`budget.flash_kb` in `projects/TinyCity/project.json`; the compiler's default is 512) | the asset compiler |

The desktop uses the NumWorks heap size on purpose, so that an overflow shows up there first.

## NumWorks static RAM

| | Bytes |
|---|---|
| `.data` | 0 |
| `.bss` | 143 872 |
| of which the engine heap (`e_heap`) | 143 360 |
| of which everything else: heap state, the game's and front-end's static variables (the police 20 B, the weapons 12 × 18 B, the save 4 B) | 512 |
| **Free of 149 080** | **5 208** |

The deepest stack use in the emulator's scripted run was 3 376 B, on the OS stack. The Casio
build has 206 112 B of `.bss` (the 200 KB heap and 1 312 B of the rest); its stack use is not
measured.

## The engine heap

`e_memory.h` owns the heap and has three kinds of allocator.

- **Arenas** (`e_arena`): bump allocation, 8-byte aligned, `mark` and `reset_to`, high-water
  mark.
- **Pools** (`e_pool`): fixed-size blocks with an O(1) free list. The engine and the demo do not
  currently use them: the gameplay modules allocate their arrays from the persistent arena.
- **The heap**, in two phases:
  1. after `e_mem_init` (inside `e_init`), the persistent arena owns the whole heap; the engine
     state, the band buffers and, in `g_init`, the gameplay pools are allocated there;
  2. `e_mem_seal` shrinks it to what it used; the rest becomes the **frame arena**, emptied at
     the start of every `e_render`. A persistent allocation after the seal fails.

An allocation that does not fit calls the overflow hook, which asserts in debug builds, returns
`NULL` and is counted in `e_mem_stats.overflows`. The renderer checks for `NULL`, so in release
builds a full frame arena drops triangles and never corrupts memory. The setup cache is
optional: it checks the room first and only costs speed when there is none.

### Persistent use

On the 32-bit calculators, from the struct sizes of the ARM build (the desktop, with 8-byte
pointers, measured **56 256 B** on the test city, 2026-12-01):

| Allocation | Bytes |
|---|---|
| Band colour buffer, 320 × 37 × 2 | 23 680 |
| Band depth buffer, 320 × 37 × 2 | 23 680 |
| Engine state: renderer (2 172 B, with the 28 dynamic objects and the 2D layer), world, camera, cutscene player, statistics | 2 540 |
| Actors: module and 12 × 76 B | 928 |
| Vehicles: module and 8 × 60 B | 496 |
| AI and traffic: orders and ways (12 × 32 B), path search, threats, one byte per slot | about 1 400 |
| Logic (`e_logic`) and panels (`e_ui`, 160 B), in a game that has panels | about 3 060 |
| **Total** | **about 56 000** |

The logic module (`e_logic`, about 2.9 KB) is added only when the data has entities, panels included.

That leaves about 88 KB of the NumWorks heap to the frame arena, and about 150 KB on the Casio.

### The frame arena

| Buffer | Bytes (32-bit) | Allocated |
|---|---|---|
| Screen vertices, `E_MAX_VERTS` × 20 | 40 960 | always |
| Triangles, `E_MAX_TRIS` × 12 | 12 288 | always |
| Horizontal planes, `E_RENDER_MAX_PLANES` × 124 | 5 952 | always |
| Kept instances, `E_MAX_INSTANCES_VISIBLE` × 36 | 4 608 | always |
| Band bins, 2 per triangle and band | at most 8 192 | as used |
| Setup cache: 4 per triangle, plus 64 B (128 B textured) per triangle crossing bands at once | | as used, if it fits |
| Mesh scratch, 16 per vertex of the mesh being transformed | at most 16 384 | temporary |
| A saved game being written or read (`e_save.h`), during `e_update` | about 1.5 KB for the test maps | temporary, outside the render |

The first four, **63 808 B**, are allocated at their full capacity every frame: lowering a limit
of `e_config.h` frees that RAM at once. The measured peak on the desktop is **73 216 B**
(`bench_city`, 3 000 random cameras), and about 69–73 KB along the city drive.

With the demo, persistent use plus the peak is about 127 KB of 140 KB (`numworks-host`).

## What each part costs

| Part | RAM |
|---|---|
| One more actor slot | 76 B, plus 33 B with the AI (the demo also 18 B of weapons, static: 2 + 2 × `G_MAX_WEAPONS`) |
| One more vehicle slot | 60 B, plus 1 B with the traffic |
| One more dynamic object (`E_MAX_DYNAMIC`) | 28 B |
| The 2D layer | 12 B per item (`E_MAX_OVERLAY_ITEMS`), 1 B per character |
| A bigger map, more scenes, more textures | no RAM: flash only |
| A door (`func_door`) | 16 B of engine heap per door of the scene that has the most, only with doors; a value slot (4 B) per door |
| An item, a door, any entity with a value | 4 B of the logic block, at most `E_MAX_ENT_VALUES` (128) in the whole game |
| The police | 20 B of the game's static variables; its officers take slots of the pools |
| Weapons | 2 B per weapon (`G_MAX_WEAPONS`, 8) and per character slot, static (`g_arms`): 144 B more than with two |
| Saving | 4 B static; the blob in the frame arena while it is written or read; the logic's part is the state of `e_logic` (no RAM of its own) |
| The far view compiled (`E_FAR_VIEW`) | 128 B of engine heap; 132 B of flash per chunk (masks and a pointer); switched on, frame arena peak 79 816 B instead of 73 216 (host, `bench_city far`) |

## Flash

The game data of the demo city takes **194 214 B** (189.7 KiB):

| Section | Bytes | What |
|---|---|---|
| chunks | 76 832 | 16 384 cells and 489 instances |
| textures | 43 048 | 5 textures, impostor atlases included |
| volumes | 25 632 | 336 volumes and their chunk lists |
| palettes | 17 478 | one palette and its shade table |
| meshes | 9 332 | 29 meshes, 488 triangles |
| pvs | 4 096 | 64 B per chunk (and 128 B with the far view) |
| roads | 13 254 | 52 nodes, 136 lanes, their routes |
| tables, text, cutscenes | 4 005 | materials, objects, font, texts, the intro |

Cost drivers: a chunk costs 1 KB of cells before its content; each scene **fog colour** beyond
the first adds a shade table (up to 64 KB with 256 colours in use); a limbed character's sprite
atlas takes up to 16 KB.

Programs (code and data):

| Build | Size |
|---|---|
| NumWorks `tinyengine.bin` | 461 445 B (`.text` 117 756, `.rodata` 337 806, icon and name; the officer, the police car, the truck and the bus take 54 KB of `.rodata`, most of it their sprites) |
| Casio `TinyEngine.g3a` | 483 620 B |

The Casio links every engine object without removing unused sections, so modules a game does not
use still take flash there ([build.md](build.md#compiling-efficiently)).

## How to check

| What | How |
|---|---|
| Flash of the data, per section and object | `cmake --preset desktop && cmake --build --preset asset-report` |
| NumWorks RAM and flash | `cmake --preset numworks && cmake --build --preset numworks-size` (`.heap` is what is left free) |
| Casio sections | `sh-elf-size -A build/casio/tinyengine` after the `casio` build |
| Heap use on the host | `./build/desktop/test_city` and `./build/desktop/test_rendering` print persistent use and frame peaks; `bench_city` the frame arena peak |
| Heap use of a module | `./build/desktop/test_play` prints what each gameplay module adds |
| In a running game | `e_get_stats`: `heap_capacity`, `heap_persistent_peak`, `heap_frame_peak`; the calculator overlays show the peak |
| Pools, overflows | `e_mem_get_stats` |
| Stack | the N0120 emulator report (`app stack`) |

`E_ASSERT` and the overflow assertion are active in the `desktop-debug` preset and in every unit
test.

## Rules when adding state

1. Prefer flash (`static const`) to RAM, and the engine heap to new static variables.
2. Allocate persistent memory in `g_init` or `e_init`, per-frame memory from the frame arena.
3. After adding any static or growing the heap, run the `numworks-size` target: the margin is
   about 5 KB.
4. Put new limits in `e_config.h` with their RAM cost, and a `E_STATIC_ASSERT` where a bound can
   be checked at compile time.
