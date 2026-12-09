# Building

CMake is the only build system, for every target. It builds the asset compiler with `cargo`,
compiles the assets into C, and builds the engine, the game, the front-end of the target and, on
the host, the tests. There is no generated file to refresh by hand. Run every command from the
repository root.

## Requirements

| For | Needs | macOS (Homebrew) |
|---|---|---|
| Everything | CMake ≥ 3.20, a Rust toolchain with `cargo` (edition 2024) | `brew install cmake`, <https://rustup.rs> |
| The presets | Ninja | `brew install ninja` |
| Desktop app, tests, benchmarks | a C99 compiler | Xcode command line tools |
| Desktop app, NumWorks host build, emulator window | raylib (found through its CMake package or pkg-config) | `brew install raylib` |
| NumWorks | `arm-none-eabi-gcc` with newlib, Node.js (`npx` runs nwlink 1.0.0) | `brew install numworks/tap/arm-none-eabi-gcc node` |
| N0120 emulator | QEMU (with its plugin header and capstone), glib, pkg-config, raylib | `brew install qemu raylib pkg-config` |
| Casio | the fxSDK and gint ([installation](../platform/casio/README.md#install-the-sdk-once)) | |

The first build downloads: `cargo` fetches the compiler's crates (`Cargo.lock` pins them), and
the first NumWorks configuration lets `npx` fetch nwlink. Later builds work offline with
`-DE_CARGO_FLAGS="--locked --offline"`. Without raylib the desktop app is skipped with a
warning; tests and benchmarks still build.

On Linux (GCC + glibc, checked on Fedora), the host presets build as on macOS. The packages are
`cmake ninja-build gcc raylib-devel` (Fedora names), plus `libubsan` for the `numworks-host`
preset, whose link fails without it. The host tests define `_POSIX_C_SOURCE` there so that
`clock_gettime` is declared under `-std=c99`.

## Presets

```bash
cmake --preset <name> -DE_GAME_PROJECT=projects/<game>/project.json   # configure, into build/<name>/
cmake --build --preset <name>            # build
ctest --preset <name>                    # test (desktop, desktop-debug, strict, numworks-host)
cmake --list-presets                     # configure presets
cmake --list-presets=build               # build presets, including the extra targets
```

**The game is always given:** every preset needs `E_GAME_PROJECT` the first time it is
configured, and configuring without it fails. Nothing is guessed (neither the games of
`projects/` nor the tests' project), so which game a build makes is never ambiguous. The build
keeps it in its cache: a later `cmake --preset <name>` without it keeps the same game, and
`-DE_GAME_PROJECT=...` again switches games. The commands below leave it out for brevity. A
personal default goes in `CMakeUserPresets.json` (ignored by git), in a preset that inherits a
shared one and sets `E_GAME_PROJECT`.

| Configure preset | Builds | Main outputs in `build/<preset>/` |
|---|---|---|
| `desktop` | engine, game, raylib app, tests, benchmarks; `-O2`, warnings are errors | `quart16`, `test_*`, `bench_city`, `bench_raster` |
| `desktop-debug` | the same with `-g` and the engine assertions (`E_DEBUG`) | same |
| `strict` | `desktop` plus `-Wconversion -Wsign-conversion` on device code | same |
| `numworks` | the external app, cross compiled, linked against the calculator's RAM | `<name>.nwa`, `<name>.bin` |
| `numworks-emu` | the app and the N0120 emulator | also `quart16_emu.elf`, `nwemu`, `nwplugin.so` |
| `numworks-host` | `main_numworks.c`, the engine, the game and the tests on this computer, with UBSan and the NumWorks limits | `quart16_sim`, `test_*` |
| `casio` | the add-in | `<name>.g3a` at the repository root |
| `casio-bench` | the benchmark add-in | `TinyBench.g3a` at the repository root |

| Extra build preset | Does |
|---|---|
| `asset-report` | prints the asset compiler's budget report (desktop build directory) |
| `numworks-size` | prints the section sizes of the app; RAM is `.data + .bss`, `.heap` what is left |
| `numworks-install` | installs the app over USB (**replaces the external apps** on the calculator) |
| `numworks-emu-run`, `numworks-emu-shots` | emulator in a window; scripted run with a timing report |
| `numworks-host-run`, `numworks-host-shots` | host build in a window; scripted run |

A build preset needs its configure preset to have run once. The generator of the presets is
Ninja.

## Shortcut scripts

Scripts at the repository root wrap the commands below for daily use. Each configures its preset
the first time (when `build/<preset>/CMakeCache.txt` is missing) or when `E_GAME_PROJECT` is set
in the environment, then builds. The first time, `E_GAME_PROJECT` is required
(`E_GAME_PROJECT=projects/<game>/project.json ./build_numworks.sh`), except for `run_game.sh`,
the one script with a default: it configures TinyCity, the example, to show the engine at once
(it passes it to CMake explicitly; CMake never picks a game).

| Script | Does |
|---|---|
| `./run_game.sh [args]` | builds `desktop`, plays the game of the build's cache (TinyCity the first time); arguments go to it (`--frames`, `--screenshot`, `--save`) |
| `./run_editor.sh` | opens the editor (File > Open project) |
| `./run_tests.sh [preset]` | builds and runs `ctest` (default `desktop`), then the Rust tests |
| `./build_numworks.sh` | builds the `.nwa` and `.bin`, prints the RAM use (`numworks-size`) |
| `./run_numworks_install.sh` | builds and installs over USB (**replaces the external apps**) |
| `./run_numworks_emu.sh [shots]` | the N0120 emulator in a window; `shots`: the scripted run |
| `./build_casio.sh [bench]` | the `.g3a` (`bench`: `TinyBench.g3a`) |

`E_GAME_PROJECT=projects/<game>/project.json` before a script reconfigures its preset for that
game. Change a script with the commands it wraps.

## Desktop

```bash
cmake --preset desktop && cmake --build --preset desktop
./build/desktop/TinyCity
./build/desktop/TinyCity --frames 60 --screenshot out.png
```

`--frames N` quits after N frames with a fixed 1/60 s step, so the run is deterministic.
`--screenshot PATH` saves the 320×222 engine frame after the last one (60 frames without
`--frames`). Both still open a window. `--save PATH` is where the saved game goes (default
`quart16.sav` next to the executable). Keys are in the [README](../README.md#controls).

The pictures of the README are in `docs/images/`: frames of the tests written with
`E_TEST_PPM_DIR` (see [Tests](#tests)) and of `numworks-host-shots` (the 18-pixel status bar
cropped), scaled ×2 with nearest-neighbour, and the editor's `--screenshot` on
`projects/TinyCity/scenes/city.scene.json`. Remake them when the look of the game changes.

## Tests

```bash
cmake --preset desktop && cmake --build --preset desktop
ctest --preset desktop                        # 26 tests, 8 at a time
./build/desktop/test_math trig                # one executable; only the tests matching "trig"
cmake --preset strict && cmake --build --preset strict && ctest --preset strict
cmake --preset desktop-debug && cmake --build --preset desktop-debug && ctest --preset desktop-debug
cmake --preset numworks-host && cmake --build --preset numworks-host && ctest --preset numworks-host
```

- Every `tests/test_*.c` is its own executable, linked with the engine built with `E_DEBUG`.
- The game and its data are not linked into tests: a test includes the data it runs on,
  `city/data.c` (the demo city of `tests/assets/`) or `small/data.c` (the small test map), both generated into
  `build/<preset>/generated/`, and `tests/game_unity.h` when it runs the real game.
- `E_TEST_PPM_DIR=<dir>` makes many tests save frames as PPM images; `test_raster` uses
  `E_RASTER_PPM_DIR`.
- `no_float_in_src` fails if floating point appears in `src/` or in the generated data.
- The test presets of the `strict` and `numworks-host` builds run the same tests with the
  conversion warnings or UBSan.

The compiler, the asset generator and the editor have their own Rust tests:

```bash
cargo test --manifest-path workflow/Cargo.toml --workspace
cargo clippy --manifest-path workflow/Cargo.toml --workspace --all-targets -- -D warnings
cargo fmt --manifest-path workflow/Cargo.toml --all --check
```

A plain `cargo test` in the workspace covers the compiler only (`default-members`); `--workspace`
adds the generator, the editor and the source formats. The editor needs a C++ compiler (Dear ImGui).

## Benchmarks

They are host programs built by the desktop presets, not CTest tests; use a Release build.

```bash
cmake --build build/desktop --target bench_city bench_city_prof bench_raster
./build/desktop/bench_city          # whole city frames: time, counters, frame hashes
./build/desktop/bench_city_prof     # the same with raster counters (their clock reads cost time)
./build/desktop/bench_raster        # each fill mode, ns per pixel
```

`bench_city` runs a scripted drive and 3 000 random cameras and prints a hash of every pixel:
today `cb48ac5a` (drive) and `a33569fc` (random). A change that should not alter the image must
keep them. Host times only rank changes.

The Casio benchmark TinyBench is a preset of its own, run on the calculator
([platform README](../platform/casio/README.md#tinybench)).

## NumWorks

```bash
cmake --preset numworks && cmake --build --preset numworks     # <name>.nwa and .bin
cmake --build --preset numworks-size                           # RAM and flash sections
cmake --build --preset numworks-install                        # on a calculator, over USB
```

The build follows NumWorks' C sample app; `eadk.h`, the compiler flags, the linker scripts, the
icon converter and the installer come from the nwlink package. The `.bin` is linked against
the external-app RAM of the calculator, so an app that does not fit fails the build instead of
failing at install time.

### N0120 emulator

```bash
cmake --preset numworks-emu && cmake --build --preset numworks-emu
cmake --build --preset numworks-emu-run       # window, at the calculator's modelled speed
cmake --build --preset numworks-emu-shots     # headless script: report and PNGs in build/numworks-emu/shots/
NW_CPU_FACTOR=1 cmake --build --preset numworks-emu-shots     # change a model parameter
```

The device objects of the app run on QEMU's Cortex-M7 with a time model; the parameters, their
calibration and the report are in the [platform README](../platform/numworks/README.md).

### Host build (UBSan)

```bash
cmake --preset numworks-host && cmake --build --preset numworks-host
cmake --build --preset numworks-host-run      # window
cmake --build --preset numworks-host-shots    # script, PNGs in build/numworks-host/shots/
ctest --preset numworks-host
```

Without a display, the scripted runs fall back to a headless mode (`EADK_SIM_HEADLESS=1` asks
for it), where text is drawn as boxes. The host build keeps the saved game in a file
(`EADK_SIM_SAVE`, default the script's name, `<game>_save.py`, in the current directory); the emulator has no
storage.

The script of both scripted runs is set by cache variables (`E_SIM_FRAMES`, `E_SIM_INPUT`,
`E_SIM_SHOT_AT`, and `E_SIM_DT_MS` for the host build):

```bash
cmake --preset numworks-emu -DE_SIM_FRAMES=200 -DE_SIM_INPUT="1:toolbox;199:none"
cmake --build --preset numworks-emu-shots
cmake --preset numworks-emu -UE_SIM_FRAMES -UE_SIM_INPUT     # back to the default script
```

## Casio

```bash
cmake --preset casio && cmake --build --preset casio                 # <name>.g3a
cmake --preset casio-bench && cmake --build --preset casio-bench     # TinyBench.g3a
```

The presets find `fxsdk` in the `PATH` or in `~/.local/bin`. The fxSDK helper works too, from
the repository root:

```bash
fxsdk build-cg                                        # build-cg/, <name>.g3a
fxsdk build-cg -c -B build-bench -DQUART16_BENCH=ON      # configure TinyBench
cmake --build build-bench -j                                # build it
```

`fxsdk` passes options on to CMake only after `-c` (configure), so `-c` comes before `-B` and
`-D`. Both add-ins are written at the repository root. An option given to a build directory
stays in its cache until set again, for instance
`cmake --preset casio -DQUART16_OVERCLOCK=OFF`.

`cmake -B build-casio-host -DE_TARGET=casio` without the fxSDK builds the host tests with the
Casio limits (a 200 KB heap).

## Without presets

```bash
cmake -B build && cmake --build build -j           # desktop, Release
ctest --test-dir build --output-on-failure
cmake -B build-numworks -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/numworks.cmake
cmake --build build-numworks -j
```

## Assets

The build compiles the assets itself: it builds `workflow/compiler` with `cargo` (only when its
sources changed), then runs it when a file of the asset project changed, was added or removed.
The output is `data.c` and `data.h` in `build/<preset>/generated/`:

| Directory | Project | Used by |
|---|---|---|
| `generated/game/` | `E_GAME_PROJECT` (required, no default) | the game |
| `generated/city/` | `tests/assets/project.json` | tests and benchmarks |
| `generated/small/` | `tests/assets/project.json` from its scene `test` | tests |
| `generated/bends/` | the same from `bends`, roads of any angle | tests |

The tests and the benchmarks use `tests/assets/`, a frozen copy of the demo's assets: editing
a game in `projects/` breaks none of them. A change of the formats or of the classes the game's code uses
must be made in both.

**Another game's project:** `cmake --preset desktop -DE_GAME_PROJECT=path/to/project.json`
(relative to the repository root, or absolute). The files next to it are its inputs. See
[Building another game](architecture.md#building-another-game).

**By hand**, to see errors or inspect the output:

```bash
cargo run --manifest-path workflow/Cargo.toml -- assets -o build/compiled --report
cargo run --manifest-path workflow/Cargo.toml -- tests/assets --start test --scenes test,test_room -o build/compiled-small
```

| Option | Meaning |
|---|---|
| `<ASSETS_DIR>` | the folder with the project file, `scenes/`, `objects/`... |
| `--start <place>` | where the game starts instead: `scene`, `scene:spawn`, `scene@x,z,yaw` or `scene@x,y,z,yaw` (metres, degrees) |
| `--scenes <a,b>` | the scenes to compile instead of the project's |
| `-o, --out <dir>` | where `data.c` and `data.h` go (default: the current directory) |
| `--report` | print the budget report |
| `--flash-kb`, `--max-tris`, `--max-verts` | override the project's budgets |

The generator of the demo's textures and terrain grids is a separate program, never run by the
build: [workflow/test_assets_gen](../workflow/test_assets_gen/README.md).

## CMake cache variables

| Variable | Default | Meaning |
|---|---|---|
| `E_TARGET` | from the toolchain, else `desktop` | `desktop`, `numworks` or `casio`; `numworks` without a cross toolchain is the host build |
| `E_GAME_PROJECT` | none: required, configuring without it fails | asset project of the game; its `name` names every program built (`<name>` on this page): the desktop executable, `<name>.nwa`/`.bin`/`.elf`, `<name>.g3a`, and the app on the calculators |
| `E_GAME_START`, `E_GAME_SCENES` | empty | the compiler's `--start` and `--scenes` |
| `E_FAR_VIEW` | ON | the 52 m view: `OFF` not compiled, `ON` off at start, `START` on at start |
| `E_WERROR` | OFF (ON in the desktop presets) | warnings are errors |
| `E_STRICT_CONVERSION` | OFF (ON in `strict`) | `-Wconversion -Wsign-conversion` on device code |
| `E_BUILD_TESTS` | ON, OFF when cross compiling | tests and benchmarks |
| `E_USE_CCACHE` | ON | compile through ccache when installed |
| `E_CARGO` | found in `PATH` or `~/.cargo/bin` | the cargo executable |
| `E_CARGO_TARGET_DIR` | `$CARGO_TARGET_DIR`, else `workflow/target` | cargo's target directory |
| `E_CARGO_FLAGS` | `--locked` | extra `cargo build` arguments |
| `E_NUMWORKS_NWLINK_VERSION` | `1.0.0` | nwlink version (0.0.16 crashes under a recent Node) |
| `E_NUMWORKS_NWLINK` | empty | nwlink command instead of `npx` |
| `E_NUMWORKS_EADK_CFLAGS`, `_LDFLAGS` | empty (asked to nwlink) | device flags |
| `E_NUMWORKS_RAM_START`, `_LENGTH` | `0x240129A8`, `149080` | the calculator's external-app RAM; update them if a firmware changes it |
| `E_NUMWORKS_OPT` | `-O2` | device optimisation flags |
| `E_NUMWORKS_LTO` | OFF | link-time optimisation |
| `E_NUMWORKS_GC` | ON | remove unused sections |
| `E_NUMWORKS_EMULATOR` | OFF (ON in `numworks-emu`) | build the emulator by default |
| `E_HOST_CC`, `E_HOMEBREW`, `E_RAYLIB_ROOT` | found | host compiler and prefixes of the emulator |
| `E_UBSAN` | ON | UBSan in the NumWorks host build |
| `E_SIM_FRAMES`, `_INPUT`, `_SHOT_AT`, `_DT_MS` | see above | scripted NumWorks runs |
| `QUART16_OVERCLOCK` | ON | Casio: run at gint's `CLOCK_SPEED_F5` while in front |
| `QUART16_BENCH` | OFF | Casio: build TinyBench |
| `QUART16_LIBPROF` | OFF (forced ON by the bench) | Casio: use libprof, for a gint without `<gint/prof.h>` |

The build files are `CMakeLists.txt` (targets and options), `CMakePresets.json`,
`cmake/Quart16*.cmake` (compile settings, assets, one module per platform), the toolchains in
`cmake/toolchains/`, and the `CMakeLists.txt` of `workflow/`, `src/engine/`, `src/game/` and
`tests/`. Sources are globbed: adding a file needs no build change.

## VS Code

The repository ships a configuration in `.vscode/`:

- **Extensions:** C/C++, CMake Tools, rust-analyzer (`extensions.json`).
- **CMake Tools** drives the presets: pick the configure, build and test presets in the side bar
  or status bar.
- **IntelliSense** reads each preset's `compile_commands.json`: configure the preset once.
  `c_cpp_properties.json` has the configurations "CMake" (follows the active preset), "NumWorks"
  and "Casio" to browse a calculator front-end.
- **Tasks:** build desktop, debug and strict; test; asset report; NumWorks app, sizes, emulator
  and host runs; Casio add-in and TinyBench. Installing on a calculator stays in the terminal.
- **Debugging** (macOS, LLDB through the C/C++ extension): the desktop app, the test open in the
  editor, or a test picked by name, all from `desktop-debug`.
- Rust analysis points at `workflow/Cargo.toml`.

These files have not been tried inside the editor.

## Compiling efficiently

### Build speed

- **Use the presets (Ninja).** A build with nothing to do takes a fraction of a second.
- **Share cargo's target directory** between build directories and worktrees
  (`E_CARGO_TARGET_DIR` or `CARGO_TARGET_DIR`): the compiler is then built once. Within one
  checkout the default `workflow/target` is already shared by every preset.
- **Build what you need:** `cmake --build --preset desktop --target quart16` skips the tests;
  `-DE_BUILD_TESTS=OFF` removes them. A change to a game file also rebuilds the tests that
  include the game.
- **ccache** is used automatically when installed (`E_USE_CCACHE`); it is not installed on the
  development Mac, so this path is untested.
- The compiler is rebuilt only when its own sources change; the other workspace members never
  trigger it. Assets are recompiled when a file of the project changes.

Measured on the 8-core development Mac on 2026-11-29 while it was busy (a quieter run the same
day configured and built the desktop preset from scratch, compiler included, in 17 s):

| Build | Time |
|---|---|
| Asset compiler from scratch | 22 s |
| Fresh `desktop` preset | 24–33 s; 3.9 s with the compiler already built |
| Makefile generator, serial / `-j8` | 15.5 s / 6.2 s |
| Nothing to do | 0.05 s (Ninja), 0.4 s (Make) |
| After editing one engine `.c` | 0.7 s |
| After editing one game `.c` | 4.9 s |
| After editing one asset | 3.1 s |
| `ctest` | 4 s (`desktop`), 39 s (`desktop-debug`) |

### Generated code

| Target | Compile flags | Link |
|---|---|---|
| Desktop | `-std=c99 -O2 -DNDEBUG` (not CMake's `-O3`, to stay close to the devices) | engine as a static library |
| NumWorks | `-std=c99 -O2 -mthumb -mcpu=cortex-m7 -mfloat-abi=hard -mfpu=fpv5-sp-d16 -ffunction-sections -fdata-sections -ggdb` (from nwlink and `E_NUMWORKS_*`) | `--gc-sections`, `--specs=nano.specs` |
| Casio | `-std=gnu99 -m4-nofpu -mb -ffreestanding -O2` (gint's flags) | `libgint`, OpenLibm, no section removal |

What matters for the speed and size of the device code:

- **Objects, not libraries.** Calculator programs link the object files directly, in the order
  engine, game, front-end (`e_add_calculator_program`). Taking the engine from an archive would
  scatter its code in the order the linker resolves symbols and cost instruction-cache misses.
- **Hot paths are written for inlining:** the per-triangle transform is one translation unit,
  its inner functions forced inline (`E_INLINE`); fill loops are marked hot (`E_HOT`) and
  specialised with constant flags. Moving code of these paths into other files can slow the
  devices without changing the host benchmark much: measure on the emulator.
- **Assertions** exist only with `E_DEBUG`; release builds have none.
- **Section removal** keeps unused engine modules out of the NumWorks app. The Casio links
  everything; adding `-ffunction-sections -fdata-sections` and `--gc-sections` there made the
  add-in 2.9 KB smaller in a trial that has never run on a calculator, so it is not the default.

Measured on the N0120 emulator's scripted run (2026-11-29, before the logic module; the model is only roughly
calibrated, so read the differences, not the absolute numbers):

| NumWorks build | `.text` | `.bin` | Modelled speed |
|---|---|---|---|
| `-O2` (default) | 78 472 B | 271 788 B | 50.0 fps |
| `-O3` (`E_NUMWORKS_OPT`) | 98 540 B | 291 712 B | 48.9 fps |
| `-Os` | 68 348 B | 261 632 B | 48.2 fps |
| `E_NUMWORKS_GC=OFF` | 80 508 B | 273 888 B | 50.1 fps; 41 B more `.bss` |
| `E_NUMWORKS_LTO=ON` | 78 972 B | 272 284 B | not measurable: the emulator does not link with LTO |

LTO is off like in NumWorks' sample app; an LTO build has never run on a calculator.

To change flags for an experiment, use a separate build directory, for instance
`cmake --preset numworks-emu -B build/o3 -DE_NUMWORKS_OPT=-O3`, then
`cmake --build build/o3 --target numworks_emu_shots`.

### Content

The frame rate also depends on the assets: shorter level-of-detail distances, far meshes and
sprites for detailed objects, fog that hides the far geometry, and the visibility sets all cut
work per frame. Check the effect with `bench_city`, the emulator or TinyBench.
