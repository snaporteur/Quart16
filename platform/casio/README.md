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
