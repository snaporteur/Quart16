# NumWorks port

The external app is `main_numworks.c` (at the repository root) plus the engine, built by
`Makefile.numworks` (also at the root) with `arm-none-eabi-gcc` and
[nwlink](https://www.npmjs.com/package/nwlink), the NumWorks SDK. The build follows
NumWorks' [epsilon-sample-app-c](https://github.com/numworks/epsilon-sample-app-c).

| File | Role |
|---|---|
| `../../Makefile.numworks` | Builds `platform/numworks/build/tinyengine.nwa`, and the emulators |
| `icon.png` | Launcher icon, 55×56 (a placeholder: redraw it when you like) |
| `emu/` | N0120 emulator: runs the device code on an emulated Cortex-M7, timed at 550 MHz |
| `sim/eadk.h`, `sim/eadk_sim.c` | EADK on raylib: the emulator's screen and keys, and the host (UBSan) build |

## Install the tools (once)

```bash
brew install numworks/tap/arm-none-eabi-gcc node
```

Any `arm-none-eabi-gcc` that ships newlib (`--specs=nano.specs`) works. You do not install
nwlink yourself:
the Makefile runs it with `npx`, which downloads the version pinned in `NWLINK_VERSION`
(1.0.0) on first use. nwlink provides `eadk.h`, the device compiler flags, the linker
scripts, the icon converter and the USB installer.

The calculator must run an Epsilon version that accepts external apps (any recent official
firmware).

## Build

From the repository root:

```bash
make -f Makefile.numworks          # -> platform/numworks/build/tinyengine.nwa
make -f Makefile.numworks check    # also links the final .bin, to catch missing symbols
make -f Makefile.numworks size     # links the final ELF (nwlink nwa-elf), prints its sections
make -f Makefile.numworks clean
```

Useful variables: `OPT=-Os` (default `-O2`), `LTO=1` (off by default, like NumWorks' C sample
and the owner's app that runs on the calculator; LTO builds but was never run on a device),
`NWLINK_VERSION=...` (1.0.0; 0.0.16 crashes under a recent Node), `Q=` (show the commands).

nwlink's linker script provides `_start`, which copies `.data` and zeroes `.bss` before `main`,
so static variables start at zero as in C. RAM = `.data` + `.bss` of `make ... size`; the
`.heap` line is what nwlink leaves up to the end of the external-app RAM it links against (a
placeholder at build time; `install-nwa` relinks against the range the calculator reports, and
fails if the app does not fit).

## Run on the Mac: the N0120 emulator

```bash
make -f Makefile.numworks sim-run     # window, 2x, at the calculator's speed; keys below
make -f Makefile.numworks sim-shots   # scripted run: timing report, PNGs in build-emu/shots/
```

It needs `brew install qemu raylib` (capstone and glib come with qemu) and the device
toolchain above.

What runs is the **device code**: the same objects as the `.nwa` (same compiler and flags),
linked for QEMU's Cortex-M7 board with the calculator's RAM limit (`NW_RAM_LENGTH`).

| File (`emu/`) | Role |
|---|---|
| `nwemu.h` | Memory map and protocol shared by the three parts |
| `guest.c`, `guest.ld` | In QEMU: startup, EADK calls, memory map |
| `timing.c`, `timing.h` | The time model, and its hardware numbers (`nw_timing_defaults`) |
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

The hardware numbers alone give 78 fps on the `sim-shots` script and peaks near 97 fps, while
the owner remembers about **70 fps at most** on an N0120 (30 to 60 otherwise).
`NW_CPU_FACTOR` closes that gap: it multiplies the time of the instructions, branches and
cache misses (not of the screen). It is not a frame rate cap, every frame still costs what it
executes, but it is a fitted number standing for unknowns (the clock Epsilon sets, wait
states, the model's optimism). `NW_CPU_FACTOR=1` gives the uncalibrated model.

| Variable | Default | Where it comes from |
|---|---|---|
| `NW_CPU_MHZ` | 550 | Maximum of the STM32H725 (ST datasheet). The clock Epsilon sets while an app runs is not published |
| `NW_CPU_FACTOR` | 1.8 | Calibration on the owner's "70 fps at most" |
| `NW_FLASH_MBPS` | 50 | Assumption: quad SPI, 100 MHz, single data rate |
| `NW_FLASH_LATENCY_NS` | 200 | Assumption: command, address and dummy clocks |
| `NW_RAM_LATENCY_NS` | 36 | Assumption: about 20 CPU cycles per cache line |
| `NW_LCD_PIXEL_NS` | 66 | Assumption: minimum parallel write cycle of an ST7789 panel controller |
| `NW_OS_CALL_NS` | 2000 | Assumption |

Measured on the emulator (2026-11-28):

| Script | Average | Slowest to fastest frame |
|---|---|---|
| Standing at the spawn point, 199 frames | 56.4 fps | 55 to 58 fps |
| `sim-shots`, 239 frames | 51.8 fps | 43 to 58 fps |
| Three longer walks, 1575 to 1859 frames | 53 to 55 fps | 40 to 71 fps |

Sensitivity on the `sim-shots` script:

| Change | fps |
|---|---|
| CPU factor 1 / 2.5 | 77.8 / 41.2 |
| CPU 216 MHz | 27.7 |
| Screen 33 ns / 132 ns per pixel | 58.7 / 42.2 |
| Flash 25 / 100 MB/s | 48.3 / 53.6 |
| RAM line 72 ns | 49.3 |

**To calibrate properly:** run the app on the calculator, stand still at the spawn point, note
the overlay (fps, ms), then do the same in `sim-run`. One figure fixes only one unknown;
separate measures of the CPU, the memories and the screen on the device would replace the
factor and the assumptions. Put confirmed values in `nw_timing_defaults()`.

```bash
NW_CPU_FACTOR=2 make -f Makefile.numworks sim-run
```

## Run on the Mac: the host build (UBSan)

`sim/` reimplements the EADK calls on raylib, so `main_numworks.c` and the engine also build
for the Mac's own CPU (`E_TARGET_NUMWORKS`: the same heap and limits, plus UBSan). Use it to
catch undefined behaviour; **its speed says nothing about the calculator**.

```bash
make -f Makefile.numworks host-run     # window, 2x
make -f Makefile.numworks host-shots   # scripted run, PNGs in platform/numworks/build-sim/shots/
```

## Keys and scripted runs (both)

Emulator keys: arrows, Enter = OK, Backspace = Back, Esc or H = Home (quits), Left Shift = Shift,
Left Ctrl = Alpha, X = x,n,t, V = var, E = EXE, T = Toolbox.

Scripted runs are driven by environment variables (all documented at the top of
`sim/eadk_sim.c`):

| Variable | Meaning |
|---|---|
| `EADK_SIM_FRAMES=N` | hold Home after N frames (the app quits) |
| `EADK_SIM_DT_MS=K` | host build only: virtual clock, K ms per frame (engine times then read 0) |
| `EADK_SIM_INPUT="20:none;60:up;25:up+left"` | keys held for a number of frames |
| `EADK_SIM_SHOT=prefix`, `EADK_SIM_SHOT_AT=20,105` | save `prefix_<frame>.png` at those frames |
| `EADK_SIM_HEADLESS=1` | no window at all (text drawn as boxes); otherwise a scripted run uses a hidden window |

With make, the script of `sim-shots` and `host-shots` is `SIM_FRAMES`, `SIM_INPUT` and
`SIM_SHOT_AT`.

## Install on the calculator

Either:

- plug the calculator in over USB and run `make -f Makefile.numworks run`
  (`nwlink install-nwa`; this **replaces the external apps already installed**), or
- upload `platform/numworks/build/tinyengine.nwa` from Chrome at
  <https://my.numworks.com/apps>.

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
| Home | quit the app |

The 320×222 image sits below the 18-pixel status bar. The status bar shows the overlay,
averaged over half a second: fps, wall time per frame, engine time per frame (from
`e_get_stats()`) and the engine heap peak / capacity in KB.

EADK only has a millisecond clock, so every time on NumWorks has a 1 ms resolution. Use the
Casio for fine profiling.

See [docs/devices.md](../../docs/devices.md) for what is untested on hardware.
