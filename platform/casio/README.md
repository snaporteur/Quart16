# Casio Graph 90+E / fx-CG50 port

The add-in is `main_casio.c` (at the repository root) plus the engine and the game, built with
the [fxSDK](https://git.planet-casio.com/Lephenixnoir/fxsdk) and the
[gint](https://git.planet-casio.com/Lephenixnoir/gint) kernel, as part of the repository's CMake
project (`cmake/TinyEngineCasio.cmake`, `cmake/toolchains/casio.cmake`).

| File | Role |
|---|---|
| `casio_platform.c`, `.h` | microsecond clock, CPU speed, bands drawn into the VRAM, error messages, the platform hooks |
| `tinybench.c`, `.h` | TinyBench, the benchmark add-in |
| `assets-cg/icon-uns.png`, `icon-sel.png` | menu icons, 92×64 (placeholders: redraw them when you like) |
| `../common/` | code shared with the NumWorks front-end |

## Install the SDK (once)

The fxSDK is installed with GiteaPC, Planet Casio's package tool. It builds a GCC cross
compiler, so the first install takes a while. On macOS:

```bash
brew install cmake ninja libpng libusb pkg-config gmp mpfr libmpc python3
pip3 install --user pillow          # fxconv (asset converter) needs Pillow

curl "https://git.planet-casio.com/Lephenixnoir/GiteaPC/raw/branch/master/install.sh" -o /tmp/giteapc-install.sh
bash /tmp/giteapc-install.sh        # then open a new shell so that giteapc is on the PATH

giteapc install Lephenixnoir/fxsdk Lephenixnoir/sh-elf-binutils Lephenixnoir/sh-elf-gcc
giteapc install Lephenixnoir/OpenLibm Lephenixnoir/fxlibc Lephenixnoir/gint
```

These are the steps of the fxSDK README at the time of writing; if one fails, check the
current [GiteaPC](https://git.planet-casio.com/Lephenixnoir/GiteaPC) and fxSDK READMEs. The
asset compiler also needs a Rust toolchain ([build requirements](../../docs/build.md#requirements)).

### macOS notes (measured on the dev Mac, Apple Silicon, November 2026)

The commands above do not work as-is on a recent macOS. What it took:

- **Pillow:** `pip3 install --user` is refused by Homebrew's Python (PEP 668); use
  `brew install pillow` instead.
- **Extra Homebrew packages** for binutils and GCC: `brew install texinfo flex bison isl`, and
  put them first on the PATH while building:
  `export PATH="/opt/homebrew/opt/texinfo/bin:/opt/homebrew/opt/bison/bin:/opt/homebrew/opt/flex/bin:$PATH"`.
- **The GiteaPC installer** asks to append `~/.local/bin` to a shell startup file; answering
  `-` skips it when `~/.local/bin` is already on the PATH.
- **fxSDK:** install it as `Lephenixnoir/fxsdk:noudisks2` (udisks2 is Linux-only).
  `fxsdk/gdb-bridge.c` also misses `#include <string.h>`: add it at the top of
  `~/.local/share/giteapc/Lephenixnoir/fxsdk/fxsdk/gdb-bridge.c`, then
  `giteapc build -i --skip-configure Lephenixnoir/fxsdk:noudisks2`.
- **binutils 2.42 and GCC 14.1 bundle a zlib** whose `zutil.h` redefines `fdopen` on macOS,
  which the current SDK rejects. In both `binutils-2.42/zlib/zutil.h` and
  `gcc-14.1.0/zlib/zutil.h` (under `~/.local/share/giteapc/Lephenixnoir/sh-elf-*`), change
  `#if defined(MACOS) || defined(TARGET_OS_MAC)` to `#if defined(MACOS)`, then resume with
  `giteapc build -i --skip-configure Lephenixnoir/sh-elf-binutils` (or `sh-elf-gcc`). Do not
  rerun the configure step: it extracts the sources again and drops the fix.
- **GCC's libgcc** can fail once with `libgcc_tm.h: No such file or directory` (a parallel
  build race); rerunning the same `giteapc build -i --skip-configure` finishes it.
- **fxlibc** moved to `Vhex-Kernel-Core/fxlibc`: `giteapc install Lephenixnoir/fxlibc` fails
  with `KeyError: 'full_name'`, but `giteapc install Lephenixnoir/gint` pulls the right one.
- The gint installed this way (2.11) has no `<gint/prof.h>`, so the add-in uses the 1 kHz
  timer fallback (see below); TinyBench uses libprof.

Result: `sh-elf-gcc` 14.1.0 and fxSDK 2.11.

### Microsecond timing

The front-end times frames with the TMU of gint's profiler, `<gint/prof.h>`. That header
is in gint since February 2025, after the 2.11.0 release. With an older gint, pick one:

- nothing: the add-in falls back to a 1 kHz gint timer (all times have a 1 ms resolution);
- `giteapc install Lephenixnoir/libprof`, then configure with `-DTINYENGINE_LIBPROF=ON`;
- a gint from its `dev` branch (`giteapc install Lephenixnoir/gint@dev`).

## Build

From the repository root:

```bash
cmake --preset casio && cmake --build --preset casio                 # TinyEngine.g3a
cmake --preset casio-bench && cmake --build --preset casio-bench     # TinyBench.g3a
```

or with the fxSDK helper:

```bash
fxsdk build-cg                                            # build-cg/, TinyEngine.g3a
fxsdk build-cg -c -B build-bench -DTINYENGINE_BENCH=ON    # configure TinyBench
cmake --build build-bench -j                              # build it
```

Both add-ins are written at the repository root (ignored by git). `fxsdk` passes options to
CMake only after `-c`, so `-c` comes first.

| Option (`-D`) | Default | Meaning |
|---|---|---|
| `TINYENGINE_OVERCLOCK` | ON | run at gint's `CLOCK_SPEED_F5` (191 MHz instead of 117) while in front; the OS gets its speed back on EXIT and in its menu. The clock is recalibrated after every speed change, or all times and the game's dt would be off by the clock ratio |
| `TINYENGINE_BENCH` | OFF | build TinyBench instead (turns on the raster profile and libprof) |
| `TINYENGINE_LIBPROF` | OFF | use libprof for the clock |

An option stays in its build directory's cache until set again.

## TinyBench

TinyBench (`TinyBench.g3a`) is the benchmark of the Casio port. Launched from MENU, it

- runs memory and ALU micro-benchmarks at both clocks;
- plays a fixed input script (stand, walk, turn, run, orbit; 336 frames of 1/24 s) once at 117 MHz and once at 191 MHz, showing the frames;
- writes `TEBENCH.txt` at the root of the storage memory: fps, every engine stage, the raster
  detail (clear, setup, clip, flat, tex, floor), pixels, triangle setups, and fps per script
  segment. The report is written with one `BFile_Write` in the OS world: writing it through
  `fopen` crashed the calculator on the second 1 KB flush.

Plug the calculator in over USB to read the file, and keep it in
[docs/bench](../../docs/bench/README.md). The script and the report format stay fixed so that
measurements compare over time. TinyBench plays the demo game from the scene `city`, without the title and the
intro: the preset `casio-bench` sets `E_GAME_START=city`.

**Last measurement** (2026-11-28, Graph 90+E, a build older than the current one):
**24.0 fps at 191 MHz, 14.4 fps at 117 MHz**; at 191 MHz a frame was 41.6 ms: rasterizing 25.2
(floors 13.0), `dupdate` 6.8, transform 6.4, update 2.2, cull 0.8
([report](../../docs/bench/casio-2026-11-28-limbed-characters.txt)). The current build has not
been measured.

## Install on the calculator

1. Plug the calculator in with a USB cable and pick **USB Flash** (F1) on its screen.
2. Copy `TinyEngine.g3a` to the root of the drive that appears, then eject it.
3. The add-in shows up in the main menu (MENU) as **TinyEngine**.

## Use

| Key | Engine button |
|---|---|
| Arrows | UP / DOWN / LEFT / RIGHT |
| SHIFT | A |
| ALPHA | B |
| OPTN | X |
| VARS | Y |
| F1 / F2 | L / R |
| EXE | START |
| F6 | SELECT |
| EXIT | quit the add-in |
| MENU | OS main menu; open the add-in again to resume |

What the demo game does with each button is in the
[controls table](../../docs/gameplay.md#the-demo-game).

The 320×222 image is centred in the 396×224 screen. The engine draws each band straight into
the VRAM (`casio_band_target`, 396-pixel row stride), and `dupdate()` sends the VRAM to the
display once per frame. The side margins show the overlay, averaged over half a second:

- left: `fps`, `ms` (wall time per frame), `eng` (engine time per frame, ms), `Mcy` (engine
  megacycles per frame = µs × CPU MHz), `heap` (peak KB, then `/capacity`);
- right: engine time per stage in ms (`upd`, `cull`, `xfrm`, `rast`, `pres`), from
  `e_get_stats()`.

What is untested on hardware: [docs/devices.md](../../docs/devices.md).
