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
