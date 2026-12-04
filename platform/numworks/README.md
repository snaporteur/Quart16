# NumWorks port

The external app is `main_numworks.c` (at the repository root) plus the engine and the game,
cross compiled with `arm-none-eabi-gcc` and linked with
[nwlink](https://www.npmjs.com/package/nwlink), the NumWorks SDK. The build follows NumWorks'
[epsilon-sample-app-c](https://github.com/numworks/epsilon-sample-app-c) and is part of the
repository's CMake project (`cmake/TinyEngineNumWorks*.cmake`).

| File | Role |
|---|---|
| `icon.png` | launcher icon, 55×56 (a placeholder: redraw it when you like) |
| `emu/` | N0120 emulator: runs the device code on an emulated Cortex-M7, timed at 550 MHz |
| `sim/eadk.h`, `sim/eadk_sim.c` | EADK on raylib: the emulator's screen and keys, and the host (UBSan) build |
| `../common/` | code shared with the Casio front-end |

## Install the tools (once)

```bash
brew install cmake ninja numworks/tap/arm-none-eabi-gcc node
brew install qemu raylib pkg-config        # for the emulator and the host build
```

Any `arm-none-eabi-gcc` that ships newlib (`--specs=nano.specs`) works. You do not install
nwlink yourself: CMake runs it with `npx`, which downloads the version pinned in
`E_NUMWORKS_NWLINK_VERSION` (1.0.0) on first use. nwlink provides `eadk.h`, the device
compiler flags, the linker scripts, the icon converter and the USB installer. The asset
compiler also needs a Rust toolchain ([build requirements](../../docs/build.md#requirements)).

The calculator must run an Epsilon version that accepts external apps.

## Build

From the repository root:

```bash
cmake --preset numworks
cmake --build --preset numworks           # build/numworks/<name>.nwa and <name>.bin
cmake --build --preset numworks-size      # builds <name>.elf and prints its sections
```

nwlink's linker script provides `_start`, which copies `.data` and zeroes `.bss` before
`main`, so static variables start at zero as in C. RAM used = `.data` + `.bss` of
`numworks-size`; the `.heap` line is what is left of the external-app RAM the ELF is linked
against (`E_NUMWORKS_RAM_START` and `_LENGTH`: 149 080 B on Epsilon 22.2.8). nwlink alone
links against 256 KB and relinks against the calculator's range at installation, so the `.bin`
is linked against the real range for the build to fail first.

The build strips the `.ARM.exidx` unwind sections from the `.nwa` after linking it: libgcc's
64-bit division helper brings one, nwlink's linker script does not place it, and the app
header's end would then no longer match the end of the image.

Options (cache variables, with `-D`): `E_NUMWORKS_OPT` (`-O2`), `E_NUMWORKS_LTO` (off, like
NumWorks' C sample; an LTO build has never run on a calculator, and the emulator does not link
with it), `E_NUMWORKS_GC` (on), `E_NUMWORKS_NWLINK` (a command instead of `npx`),
`E_NUMWORKS_EADK_CFLAGS` and `_LDFLAGS` (instead of asking nwlink). Their effect on size and
speed is in [Compiling efficiently](../../docs/build.md#compiling-efficiently).

## Install on the calculator

Either:

- plug the calculator in over USB and run `cmake --build --preset numworks-install`
  (`nwlink install-nwa`; this **replaces the external apps already installed**), or
- upload `build/numworks/<name>.nwa` from Chrome at <https://my.numworks.com/apps>.

The app shows up on the home screen as **TinyEngine**.

## Use

| Key | Engine button |
|---|---|
| Arrows | UP / DOWN / LEFT / RIGHT |
| OK | A |
| Back | B |
| Shift | X |
| Alpha | Y |
| x,n,t / var | L / R |
| EXE | START |
| Toolbox | SELECT |
| Home | quit the app: it clears its RAM, then Epsilon's kernel ends it ([why](../../docs/devices.md#leaving-with-home)) |

What the demo game does with each button is in the
[controls table](../../docs/gameplay.md#the-demo-game).

The 320×222 image sits below the 18-pixel status bar. The status bar shows the overlay,
averaged over half a second: fps, wall time per frame, engine time per frame (from
`e_get_stats()`) and the engine heap peak / capacity in KB.

EADK only has a millisecond clock, so every time on the NumWorks has a 1 ms resolution. Use the
Casio for fine profiling.

The saved game is the Python script `<game>_save.py` of Epsilon's storage (where the Python
scripts are): `print("Save file for <game>")`, then a signed JWT in comments
(`platform/common/save_text.h`), written by `storage/nw_storage.c` after Epsilon's own sources (its comment says which): the EADK
has no file API. **It has never run on a calculator**: back up the scripts and follow the
[checklist](../../docs/devices.md#saving-on-the-calculators-never-run) first. The emulator has no
storage (`emu/guest.c`); the host build writes a file (`sim/storage_sim.c`, `EADK_SIM_SAVE`).

## Run on the Mac: the N0120 emulator

```bash
cmake --preset numworks-emu && cmake --build --preset numworks-emu
cmake --build --preset numworks-emu-run       # window, 2x, at the calculator's speed
cmake --build --preset numworks-emu-shots     # scripted run: report, PNGs in build/numworks-emu/shots/
```

It needs `brew install qemu raylib pkg-config` (capstone and glib come with qemu) and the
device toolchain above. The `numworks-emu` preset builds the emulator by default; the
`numworks` preset builds it only when its targets are asked for.

What runs is the **device code**: the same objects as the app (same compiler and flags), linked
for QEMU's Cortex-M7 board with the calculator's RAM limit (`E_NUMWORKS_RAM_LENGTH`).

| File (`emu/`) | Role |
|---|---|
| `nwemu.h` | memory map and protocol shared by the three parts |
| `guest.c`, `guest.ld` | in QEMU: startup, EADK calls, memory map |
| `timing.c`, `timing.h` | the time model and its hardware numbers (`nw_timing_defaults`) |
| `plugin.c` | QEMU plugin: feeds the model, serves the EADK calls, guards the memory |
| `host.c` | `nwemu`: starts QEMU, shows the window, holds frames to the device's speed |

What it enforces and reports:

- **Time:** the app's clock is the emulated one, so the overlay shows the modelled fps. In a
  window, a frame is never shown sooner than the calculator would show it; when the Mac cannot
  keep up, the game runs in slow motion and the window title gives the emulation speed.
  Scripted runs are not held back and are deterministic.
- **RAM:** `.data + .bss` beyond 149 080 B fails the link; an access past that range, a write
  to flash or a CPU fault stops the run with the address. The stack is separate (32 KB, the
  OS's on the calculator) and its deepest use is reported.
- **Report** at exit: ms and fps per frame, split between instructions, branches, flash, RAM,
  screen and OS; instructions per frame; cache miss rates.

### How close to the calculator

It is an estimate, **calibrated only on a memory of the real thing**. The instructions executed
are the real ones; their duration comes from a model (in-order dual-issue core, small branch
predictor, 32 KB + 32 KB caches), not from a cycle-exact Cortex-M7. QEMU does not model
hardware timing. Interrupts, DMA, the OS running in the background and wait states of the
peripherals are not modelled. This is not an emulator of Epsilon or of the STM32H725's
peripherals: the OS calls are replaced by `guest.c`.

`NW_CPU_FACTOR` multiplies the time of the instructions, branches and cache misses (not of the
screen). It is not a frame rate cap, every frame still costs what it executes, but it is a
fitted number standing for unknowns (the clock Epsilon sets, wait states, the model's
optimism). It closes the gap between the uncalibrated model, which peaked near 97 fps when it
was fitted, and what the owner remembers on an N0120: about 70 fps at most, 30 to 60
otherwise. `NW_CPU_FACTOR=1` gives the uncalibrated model.

| Variable | Default | Where it comes from |
|---|---|---|
| `NW_CPU_MHZ` | 550 | maximum of the STM32H725 (ST datasheet). The clock Epsilon sets while an app runs is not published |
| `NW_CPU_FACTOR` | 1.8 | calibration |
| `NW_FLASH_MBPS` | 50 | assumption: quad SPI, 100 MHz, single data rate |
| `NW_FLASH_LATENCY_NS` | 200 | assumption: command, address and dummy clocks |
| `NW_RAM_LATENCY_NS` | 36 | assumption: about 20 CPU cycles per cache line |
| `NW_LCD_PIXEL_NS` | 66 | assumption: minimum parallel write cycle of an ST7789 panel controller |
| `NW_OS_CALL_NS` | 2000 | assumption |

`QEMU=<path>` picks another `qemu-system-arm`. For example:

```bash
NW_CPU_FACTOR=2 cmake --build --preset numworks-emu-shots
```

Measured on 2026-11-29, on an older build (the default script has changed since):

| Script | Average | Fastest to slowest frame |
|---|---|---|
| Default `numworks-emu-shots`, 239 frames | 50.0 fps (19.99 ms) | 18.17 to 21.97 ms |
| Standing at the spawn point, 199 frames (`E_SIM_INPUT="1:toolbox;199:none"`, `E_SIM_FRAMES=200`) | 49.3 fps | 18.17 to 21.97 ms |

Sensitivity of the default script:

| Change | fps |
|---|---|
| CPU factor 1 / 2.5 | 73.4 / 38.8 |
| CPU 216 MHz | 26.5 |
| Screen 33 / 132 ns per pixel | 56.2 / 40.6 |
| Flash 25 / 100 MB/s | 46.3 / 52.1 |
| RAM line 72 ns | 47.8 |

**To calibrate properly:** run the app on the calculator, stand still at the spawn point, note
the overlay (fps, ms), then do the same in the emulator's window. One figure fixes only one
unknown; separate measures of the CPU, the memories and the screen on the device would replace
the factor and the assumptions. Put confirmed values in `nw_timing_defaults()`.

## Run on the Mac: the host build (UBSan)

`sim/` reimplements the EADK calls on raylib, so `main_numworks.c`, the engine and the game
also build for the Mac's own CPU with `E_TARGET_NUMWORKS` (the same heap and limits) and UBSan,
as do the unit tests. Use it to catch undefined behaviour; **its speed says nothing about the
calculator**.

```bash
cmake --preset numworks-host && cmake --build --preset numworks-host
cmake --build --preset numworks-host-run      # window, 2x
cmake --build --preset numworks-host-shots    # scripted run, PNGs in build/numworks-host/shots/
ctest --preset numworks-host
```

## Keys and scripted runs (emulator and host build)

Keys: arrows, Enter = OK, Backspace = Back, Esc or H = Home (quits), Left Shift = Shift,
Left Ctrl = Alpha, X = x,n,t, V = var, E = EXE, T = Toolbox.

The scripted runs (`-shots`) are set by CMake cache variables: `E_SIM_FRAMES`, `E_SIM_INPUT`
("count:keys;…", the default goes past the title with OK, skips the intro with Toolbox, then stands, walks,
turns, runs and orbits), `E_SIM_SHOT_AT` and, for the host build, `E_SIM_DT_MS`. CMake turns
them into the environment variables read by the programs (documented at the top of
`sim/eadk_sim.c`):

| Variable | Meaning |
|---|---|
| `EADK_SIM_FRAMES=N` | hold Home after N frames (the app quits) |
| `EADK_SIM_DT_MS=K` | host build only: virtual clock, K ms per frame (engine times then read 0) |
| `EADK_SIM_INPUT="20:none;60:up;25:up+left"` | keys held for a number of frames |
| `EADK_SIM_SHOT=prefix`, `EADK_SIM_SHOT_AT=20,105` | save `prefix_<frame>.png` at those frames |
| `EADK_SIM_HEADLESS=1` | no window at all (text drawn as boxes); otherwise a scripted run uses a hidden window, falling back to headless without a display |

What is untested on hardware: [docs/devices.md](../../docs/devices.md).
