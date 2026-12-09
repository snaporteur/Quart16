<div align="center">

# Quart16

**A tiny 3D open-world engine for graphing calculators, written in C99.**

Streets, buildings, pedestrians, traffic and cars you can drive,<br>
in fixed point, in less than 200 KB of RAM, on a Casio Graph 90+E or a NumWorks N0120.

[![C99](https://img.shields.io/badge/C-99-00599C?logo=c&logoColor=white)](docs/architecture.md)
[![Rust tools](https://img.shields.io/badge/tools-Rust-DEA584?logo=rust&logoColor=white)](workflow/)
[![NumWorks N0120](https://img.shields.io/badge/NumWorks-N0120-FFB734)](platform/numworks/README.md)
[![Casio Graph 90+E](https://img.shields.io/badge/Casio-Graph%2090%2BE-1E5AA8)](platform/casio/README.md)
[![License: GPL v3](https://img.shields.io/badge/license-GPLv3-blue.svg)](LICENSE)

![Quart16 running TinyCity: a street corner, traffic, driving past a street lamp](docs/images/hero.png)

<sub>Frames of TinyCity, the example game, at the engine's 320×222 resolution (scaled ×2).</sub>

</div>

---

Quart16 draws a third-person 3D world on a graphing calculator, the way the open-world games of the
early 2000s did on consoles: a city of orthogonal streets, a short draw distance hidden by fog,
people walking on the pavements, cars driving on the roads, and every one of those cars yours to
take. It does all of this **without a single float** (the Casio has no FPU), **without `malloc`**,
in **one static heap**, with every model, texture and map read straight from flash.

It ships with **TinyCity**, an example game in `projects/TinyCity/`: a small city with a player on
foot, cars to steal, pedestrians, a pistol to pick up and a wanted level. Your own games live next
to it in `projects/`, each in its own git repository, and are made with the editor.

> **Made with AI.** Most of the engine, its tools and its documentation were written by an AI
> (Anthropic's Claude), directed and reviewed by the project's owner. The owner supports the use
> of AI **for the engine only**, not for the assets of the games made with it: models, textures,
> maps, stories and texts should be made by people.

## At a glance

<table>
<tr>
<td align="center"><b>320×222</b><br><sub>drawn in horizontal bands,<br>no framebuffer</sub></td>
<td align="center"><b>16.16</b><br><sub>fixed point everywhere,<br>no FPU needed</sub></td>
<td align="center"><b>140 KB</b><br><sub>engine heap on the NumWorks<br>(200 KB on the Casio)</sub></td>
<td align="center"><b>0 malloc</b><br><sub>arenas and fixed pools,<br>assets read in place</sub></td>
<td align="center"><b>~24 fps</b><br><sub>the target on a Casio<br>with no FPU</sub></td>
</tr>
</table>

## Screenshots

<table>
<tr>
<td width="50%"><img src="docs/images/title.png" alt="TinyCity's title menu"><br><sub><b>Menus in data.</b> The title, its buttons and the game's flow are panels and gamestates, not C.</sub></td>
<td width="50%"><img src="docs/images/pavement.png" alt="The player on a pavement, a pedestrian ahead"><br><sub><b>A living street.</b> Pedestrians follow walk files, slopes and kerbs follow the cell grid.</sub></td>
</tr>
<tr>
<td><img src="docs/images/driving.png" alt="Driving a car down a street lit by lamps"><br><sub><b>Every car is yours.</b> Arcade driving, traffic AI on road graphs, trucks and buses.</sub></td>
<td><img src="docs/images/aiming.png" alt="The player aiming a rifle at a pedestrian down the road"><br><sub><b>Weapons and the police.</b> Auto-aim, pickups, a wanted level that sends officers after you.</sub></td>
</tr>
<tr>
<td><img src="docs/images/characters.png" alt="A row of running characters with elbows and knees"><br><sub><b>Limbed characters.</b> Ten parts with elbows and knees, down to sprite impostors far away.</sub></td>
<td><img src="docs/images/weapon_menu.png" alt="The weapon menu over the game"><br><sub><b>Overlays.</b> The weapon menu, the HUD, subtitles: panels drawn over the running game.</sub></td>
</tr>
</table>

## Highlights

|  |  |
|---|---|
| **Built for tiny hardware** | 320×222 frames drawn in horizontal bands (no framebuffer), fixed point only, no `malloc`, a single static heap: 140 KB on the NumWorks, 200 KB on the Casio |
| **Open world** | a grid of 2 m cells with slopes, buildings with their own collisions, bridges and ceilings, water, 16×16-cell chunks streamed around the camera, interiors as separate scenes |
| **Rendering** | perspective-correct textures, fog, a far view, levels of detail down to sprite impostors, limbed characters, per-chunk visibility, text and menus |
| **Gameplay** | actors and vehicles, walking and driving AI on road and pavement files, the police, weapons, pickups, doors, cameras, cutscenes with subtitles, saving |
| **Game logic in data** | entities with inputs and outputs, loadgroups and gamestates (state machines in JSON) drive the flow of a game; C keeps what is critical |
| **Editor** | a Hammer-like editor (Rust, Dear ImGui) for maps, objects, materials, cutscenes, animations, gamestates and menus, with a one-click "Run game" |
| **One build** | CMake builds the asset compiler, compiles the assets into C arrays, then the engine and the game, for every target |

## How it works

```mermaid
flowchart LR
    A["Game project<br/>JSON · PNG · PGM"] -->|quart16-compiler<br/>Rust| B["data.c<br/>static const, in flash"]
    B --> C["Engine + game<br/>C99, fixed point"]
    C -->|one band<br/>at a time| D["present()<br/>Casio · NumWorks · desktop"]
    E["Editor<br/>Rust, Dear ImGui"] -->|reads and writes| A
```

A game is a folder of plain source files. The build compiles them into C arrays that stay in
flash and are read in place; the engine streams the chunks around the camera, simulates the
world, and draws each frame one horizontal band at a time, handing every band to the platform.
The whole frame never exists in memory. [docs/architecture.md](docs/architecture.md) tells the
full story.

## The editor

![The Quart16 editor: the city scene in a 3D camera view and three wireframe views](docs/images/editor.png)

A Hammer-like editor with four views, dockable windows and file tabs. It edits every source file
of a game (maps and their heights, objects and meshes, materials, traffic and walk files,
cutscenes, gamestates, menus), checks the project as you go, and builds and runs the game in one
click. See [docs/editor.md](docs/editor.md).

## Targets

| Target | CPU | Engine heap | Output |
|---|---|---|---|
| **NumWorks N0120** | Cortex-M7, up to 550 MHz | 140 KB | `<name>.nwa` |
| **Casio Graph 90+E / fx-CG50** | SH4A, ~117 MHz, no FPU | 200 KB | `<name>.g3a` |
| **Desktop** (macOS, Linux, Windows) | any | 140 KB, like the NumWorks | `<name>` (raylib), for development and tests |

The NumWorks build also runs in this repository's own N0120 emulator (QEMU) and as a host program
under UBSan. `<name>` is the `name` of the game's project file (`quart16` for the test project).

## Quick start

You need **CMake** 3.20+, **Ninja**, a C compiler, **Rust** (the asset compiler and the editor) and
**raylib**. On macOS:

```bash
brew install cmake ninja raylib
```

and Rust from <https://rustup.rs>. Then build, test and play:

```bash
cmake --preset desktop -DE_GAME_PROJECT=projects/TinyCity/project.json
cmake --build --preset desktop
ctest --preset desktop
./build/desktop/TinyCity
```

### Controls

| Action | Calculator | Keyboard (US layout) |
|---|---|---|
| Walk, turn / drive, steer | arrows | arrows |
| Run | A | Z |
| Jump | B | X |
| Fire (hold) | X | A |
| Enter or leave a car, use | Y | S |
| Weapon menu | SELECT | Backspace |
| Orbit the camera | L / R | Q / W |
| Menus: move, press, cancel | arrows, A, B | arrows, Z, X |
| Debug free camera | START | Enter |
| Quit | | Escape |

The physical keys of each calculator are listed in [platform/casio/README.md](platform/casio/README.md)
and [platform/numworks/README.md](platform/numworks/README.md).

## On a calculator

```bash
cmake --preset numworks && cmake --build --preset numworks               # build/numworks/<name>.nwa
cmake --preset numworks-emu && cmake --build --preset numworks-emu-run   # the N0120 emulator
cmake --preset casio && cmake --build --preset casio                     # <name>.g3a
```

The NumWorks app needs `arm-none-eabi-gcc` and Node.js; the Casio add-in needs the
[fxSDK](https://git.planet-casio.com/Lephenixnoir/fxsdk). Every preset, its requirements and its
outputs are in [docs/build.md](docs/build.md).

## Make your own game

1. **Create it** in the editor with **File > New project**, in an empty folder of `projects/`
   (for example `projects/MyGame`). Make it a git repository of its own: the engine's repository
   ignores every game but TinyCity ([projects/README.md](projects/README.md)).

   ```bash
   cargo run --manifest-path workflow/Cargo.toml -p quart16-editor
   ```

2. **Build its world in the editor:** maps, objects and their meshes, materials and textures,
   cutscenes, gamestates and menus, all JSON, PGM and PNG files described in
   [docs/formats.md](docs/formats.md). Its `name`, in `project.json`, names the programs and the
   calculator app.
3. **Build it:** the build makes only the game you give it, never another:
   `cmake --preset desktop -DE_GAME_PROJECT=projects/MyGame/project.json` (the build keeps it
   until another is given).
4. **Change its rules** in `src/game/` (C): the player, weapons, the police, the HUD.
   [docs/guide.md](docs/guide.md) says where to change what.

## Repository layout

```
src/engine/   the engine: public API (e_engine.h), data contract (e_assets.h),
              core/ render/ world/ logic/ ui/ play/
src/game/     the game's rules in C: tuning, controls, weapons, HUD, police
projects/     the games: TinyCity, the example, tracked here; yours, one git repository each
main*.c       one front-end per platform
platform/     platform code, the NumWorks emulator and host build
workflow/     host tools in Rust: asset compiler, source formats, editor
cmake/        build modules and toolchains
tests/        host unit tests and benchmarks, with their own frozen assets
docs/         documentation
```

## Documentation

| Read | For |
|---|---|
| [docs/guide.md](docs/guide.md) | where to change what, by goal |
| [docs/architecture.md](docs/architecture.md) | layers, the frame, the engine/game boundary |
| [docs/rendering.md](docs/rendering.md), [docs/world.md](docs/world.md), [docs/gameplay.md](docs/gameplay.md) | how each part works and its limits |
| [docs/logic.md](docs/logic.md), [docs/ui.md](docs/ui.md) | entities, loadgroups, gamestates; menus and the HUD |
| [docs/formats.md](docs/formats.md) | every source format |
| [docs/editor.md](docs/editor.md) | the editor |
| [docs/build.md](docs/build.md) | every build command |
| [docs/memory.md](docs/memory.md), [docs/devices.md](docs/devices.md) | RAM and flash budgets; the calculators and their measurements |
| [roadmap.md](roadmap.md) | what is ahead, known issues |

## Status

The engine, the editor and the base game are complete enough to build a small open-world game.
There is no audio, by design. Saving has never run on a real calculator, and the current build has
not been measured on one yet: see [roadmap.md](roadmap.md).

## License

Quart16 is free software under the [GNU General Public License v3.0](LICENSE). How it applies
to games is in [LICENSING.md](LICENSING.md):

- **A game made with Quart16 is open source, assets included.** The engine, the game's code and
  its data are linked into one program, so a distributed game falls under the GPLv3 as a whole:
  its C code and its project folder (scenes, models, textures, texts…) must be published with it.
- **The owner of the project is the only exception:** as the copyright holder, they may
  distribute their own games under other terms.
- **Contributions** are licensed under the GPLv3, and their authors also let the owner use them
  under other terms.
