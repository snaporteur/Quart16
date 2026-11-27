# NumWorks port

The external app is `main_numworks.c` (at the repository root) plus the engine, built by
`Makefile.numworks` (also at the root) with `arm-none-eabi-gcc` and
[nwlink](https://www.npmjs.com/package/nwlink), the NumWorks SDK. The build follows
NumWorks' [epsilon-sample-app-c](https://github.com/numworks/epsilon-sample-app-c).

| File | Role |
|---|---|
| `../../Makefile.numworks` | Builds `platform/numworks/build/tinyengine.nwa`, and the emulator |
| `icon.png` | Launcher icon, 55×56 (a placeholder: redraw it when you like) |
| `sim/eadk.h`, `sim/eadk_sim.c` | EADK emulator on raylib: runs `main_numworks.c` on the Mac |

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

## Run on the Mac: the EADK emulator

`platform/numworks/sim/` reimplements the EADK calls the front-end uses on top of raylib, so
`main_numworks.c` and the engine build unchanged for the host (`E_TARGET_NUMWORKS`: the same
heap and limits as the device, plus UBSan). It is not the official Epsilon simulator: no OS, no
timing model of the calculator, only the API.

```bash
make -f Makefile.numworks sim-run     # window, 2x; keys below
make -f Makefile.numworks sim-shots   # scripted run, PNGs in platform/numworks/build-sim/shots/
```

Emulator keys: arrows, Enter = OK, Backspace = Back, Esc or H = Home (quits), Left Shift = Shift,
Left Ctrl = Alpha, X = x,n,t, V = var, E = EXE, T = Toolbox.

Scripted runs are driven by environment variables (all documented at the top of
`sim/eadk_sim.c`):

| Variable | Meaning |
|---|---|
| `EADK_SIM_FRAMES=N` | hold Home after N frames (the app quits) and print the host time per frame |
| `EADK_SIM_DT_MS=K` | virtual clock, K ms per frame: deterministic runs (engine times then read 0) |
| `EADK_SIM_INPUT="20:none;60:up;25:up+left"` | keys held for a number of frames |
| `EADK_SIM_SHOT=prefix`, `EADK_SIM_SHOT_AT=20,105` | save `prefix_<frame>.png` at those frames |
| `EADK_SIM_HEADLESS=1` | no window at all (text drawn as boxes); otherwise a scripted run uses a hidden window |

The frame times it prints are the Mac's, not the calculator's.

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
