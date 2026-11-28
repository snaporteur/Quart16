# Casio Graph 90+E / fx-CG50 port

The add-in is `main_casio.c` (at the repository root) plus the engine, built with the
[fxSDK](https://git.planet-casio.com/Lephenixnoir/fxsdk) and the
[gint](https://git.planet-casio.com/Lephenixnoir/gint) kernel. This folder holds the fxSDK
CMake project and the add-in icons.

| File | Role |
|---|---|
| `CMakeLists.txt` | fxSDK project: every `src/*.c`, `game.c`, `data.c`, `main_casio.c` → `TinyEngine.g3a` |
| `assets-cg/icon-uns.png`, `icon-sel.png` | Menu icons, 92×64 (placeholders: redraw them when you like) |

## Install the SDK (once)

The fxSDK is installed with GiteaPC, Planet Casio's package tool. It builds a GCC cross
compiler, so the first install takes a while. On macOS:

```bash
brew install cmake libpng libusb pkg-config gmp mpfr libmpc python3
pip3 install --user pillow          # fxconv (asset converter) needs Pillow

curl "https://git.planet-casio.com/Lephenixnoir/GiteaPC/raw/branch/master/install.sh" -o /tmp/giteapc-install.sh
bash /tmp/giteapc-install.sh        # then open a new shell so that giteapc is on the PATH

giteapc install Lephenixnoir/fxsdk Lephenixnoir/sh-elf-binutils Lephenixnoir/sh-elf-gcc
giteapc install Lephenixnoir/OpenLibm Lephenixnoir/fxlibc Lephenixnoir/gint
```

These are the steps of the fxSDK README at the time of writing; if one fails, check the
current [GiteaPC](https://git.planet-casio.com/Lephenixnoir/GiteaPC) and fxSDK READMEs.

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
- The gint installed this way has no `<gint/prof.h>`, so the add-in uses the 1 kHz
  timer fallback (see below).

Result: `sh-elf-gcc` 14.1.0 and fxSDK 2.11; `fxsdk build-cg` builds the add-in with no
warning (`.text` 205 KB, `.bss` 203 KB including the 200 KB engine heap).

### Microsecond timing

The front-end times frames with the TMU of gint's profiler, `<gint/prof.h>`. That header
is in gint since February 2025, after the 2.11.0 release. With an older gint, pick one:

- nothing: the add-in falls back to a 1 kHz gint timer (all times have a 1 ms resolution);
- `giteapc install Lephenixnoir/libprof`, then build with
  `fxsdk build-cg -DTINYENGINE_LIBPROF=ON`;
- a gint from its `dev` branch (`giteapc install Lephenixnoir/gint@dev`).

## Build

```bash
cd platform/casio
fxsdk build-cg
```

The result is `platform/casio/TinyEngine.g3a` (build files go to `platform/casio/build-cg/`,
both ignored by git). `fxsdk build-cg` must run in this folder: the root `CMakeLists.txt`
is the desktop build.

## Overclock and benchmark (T10)

- **Overclock** (`TINYENGINE_OVERCLOCK`, ON by default): the add-in runs the CPU at gint's
  `CLOCK_SPEED_F5` (191 MHz instead of 117) while it is in front, and gives the OS its speed
  back on EXIT and in the OS menu. The microsecond clock is recalibrated after every speed
  change (`clock_resync`), otherwise every time and the game's dt would be off by the clock
  ratio. Build without it: `fxsdk build-cg -c -DTINYENGINE_OVERCLOCK=OFF`.
- **TinyBench** (`fxsdk build-cg -c -DTINYENGINE_BENCH=ON`, then `fxsdk build-cg`; switch
  back with `-DTINYENGINE_BENCH=OFF`): builds `TinyBench.g3a`. Launched from MENU, it
  - runs memory and ALU micro-benchmarks at both clocks;
  - plays a fixed input script (stand, walk, turn, run, orbit) at a fixed 1/24 s step, once at
    117 MHz and once at 191 MHz;
  - writes `TEBENCH.txt` at the root of the storage memory: fps, every engine stage, the
    raster detail (clear, setup, clip, flat, tex, floor; `E_PROFILE_RASTER`), pixels and fps
    per script segment.
  Plug the calculator in over USB and read the file. Results so far are kept in
  `docs/bench/`. The report is written with one `BFile_Write` in the OS world: writing it
  through `fopen` crashed the calculator on the second 1 KB flush.
- **Measured (2026-11-28, Graph 90+E):** 11.7 fps at 117 MHz, **20.0 fps at 191 MHz**
  (`docs/bench/casio-2026-11-28-overclock.txt`). At 191 MHz a frame is 50 ms: raster 32.6
  (floors 12.9, setup 5.5, clear 4.3, flat 3.5, clip 3.5), dupdate 6.7, transform 4.6,
  present 4.0, update 1.3. The frame scales with the CPU clock, so it is CPU-bound.
- **After T10 (2026-11-28): 15.3 fps at 117 MHz, 25.5 fps at 191 MHz**
  (`docs/bench/casio-2026-11-28-t10b-deferred-sky.txt`). At 191 MHz a frame is 39.1 ms:
  raster 24.8 (floors 13.0, clear 4.4, flat 3.4, setup 1.1, clip 0.5), dupdate 6.8,
  transform 5.5, update 1.3, present 0.1. Steps: setup/clip once per frame and drawing
  into the VRAM gave 22.8 fps, but painting the sky into the slow VRAM first doubled the
  clear (9.1 ms); `e_band_fill_sky` (sky only where nothing was drawn) brought it back.
- **With the new formats and limbed characters (2026-11-28, develop c4403ca): 14.4 fps at
  117 MHz, 24.0 fps at 191 MHz** (`docs/bench/casio-2026-11-28-limbed-characters.txt`,
  same script). At 191 MHz a frame is 41.6 ms (+6.3%): raster 25.2 (floors 13.0), dupdate
  6.8, transform 6.4 (+0.9), update 2.2 (+0.9), cull 0.8 (+0.2); 143 triangle setups per
  frame (120 before), at most 257 triangles. Slowest segment: walking, 22.4 fps. The delta
  covers every change since T10 (formats, slopes, volumes, scenes, tilt, limbed characters);
  the likely costs, not isolated: the parts drawn one by one (transform, cull), the poses
  computed in g_update and the volume collisions (update).
- **How T10 works:** the bands are drawn
  straight into the VRAM (`band_target()` hands the engine `gint_vram` at (38, 1) with a
  396-pixel row stride, through `e_render_to`), so `present` should drop to ~0; triangles
  beyond the guard band are clipped once per frame instead of once per band, and each
  triangle is set up once per frame. In TinyBench, look at `pres`/`present`, `setup`,
  `clip`, `tri setups` (the old `tri x band setups`: now one per triangle, or one per band
  when the frame arena is full) and `guard clips` (guard-band clipper calls per frame).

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

The 320×222 image is centred in the 396×224 screen. The side margins show the overlay,
averaged over half a second:

- left: `fps`, `ms` (wall time per frame), `eng` (engine time per frame, ms),
  `Mcy` (engine megacycles per frame = µs × CPU MHz), `heap` (peak KB, then `/capacity`);
- right: engine time per stage in ms (`upd`, `cull`, `xfrm`, `rast`, `pres`).

`eng` and the stages come from `e_get_stats()`. They are 0 until the engine measures them.

See [docs/devices.md](../../docs/devices.md) for what is untested on hardware.
