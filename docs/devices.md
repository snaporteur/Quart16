# Running tinyengine on the calculators

Each calculator has a front-end that owns the main loop: it reads the keys, measures the frame
time (at most 0.1 s per step), calls `e_update` and the renderer, and puts each band on the
screen. The Casio front-end uses `e_render_to`: the engine draws each band straight into
gint's VRAM, and `present` has nothing to copy.

| | Casio Graph 90+E / fx-CG50 | NumWorks N0120 |
|---|---|---|
| Front-end | `main_casio.c`, `platform/casio/` | `main_numworks.c` |
| SDK | fxSDK + gint | nwlink (EADK), through `npx` |
| Build | `cmake --preset casio && cmake --build --preset casio` | `cmake --preset numworks && cmake --build --preset numworks` |
| Output | `TinyEngine.g3a` at the repository root | `build/numworks/tinyengine.nwa` |
| Install | copy the `.g3a` to the calculator (USB Flash) | `cmake --build --preset numworks-install`, or my.numworks.com/apps |
| Screen | 396×224; image at (38, 1), overlay in the side margins | 320×240; image at y = 18, overlay in the status bar |
| Present | drawn into the VRAM, one `dupdate()` per frame | each band pushed as one rectangle (`eadk_display_push_rect`) |
| Clock | gint profiler TMU (µs), or a 1 kHz timer | `eadk_timing_millis()` (1 ms) |
| Quit | EXIT (MENU: the OS menu, resumable) | Home |

Setup, key maps and overlays are described in
[platform/casio/README.md](../platform/casio/README.md) and
[platform/numworks/README.md](../platform/numworks/README.md).

## What to install

- **Casio:** the fxSDK, its `sh-elf` GCC and gint, through GiteaPC (see the Casio README).
  libprof only for a gint without `<gint/prof.h>`, and for TinyBench.
- **NumWorks:** `arm-none-eabi-gcc` (with newlib) and Node.js; `npx` fetches nwlink 1.0.0 on
  the first configuration.

## Engine contract used by both

- Both define the platform hooks `e_platform_time_us()` and `e_assert_fail()` (the Casio in
  `platform/casio/casio_platform.c`), which replace the weak defaults of
  `src/engine/core/e_hooks.c`. A failed assertion shows the expression, file and line full
  screen and stops.
- Both link the objects of the engine, the game and the front-end directly (no archive), so
  the game and platform hooks always link.
- `dt` is the measured duration of the previous frame, clamped to 0.1 s, converted to `e_fx`
  without division (`platform/common/frontend.c`).
- `pressed` is `held & ~previous held`; keys already down at launch (EXE, OK) do not count as
  pressed on the first frame.
- The overlays read `e_get_stats()`: frame and stage times, and the heap peak and capacity.

## State of verification

| | Status |
|---|---|
| NumWorks build | builds; `.bss` 143 700 B of 149 080 B (2026-11-29) |
| NumWorks host build with UBSan | 28 tests pass; scripted run renders (2026-11-29) |
| N0120 emulator | 49.9 fps modelled on the scripted run (2026-11-29) |
| Casio build | `TinyEngine.g3a` 364 788 B and `TinyBench.g3a` build with fxSDK 2.11 / sh-elf-gcc 14.1 (2026-11-29) |
| NumWorks calculator | an earlier build ran correctly on the owner's calculator; **the current build has not been run on a calculator** |
| Casio calculator | an earlier build ran correctly on the owner's Graph 90+E, last measured 2026-11-28; **the current build has not been run on a calculator** |
| Official Epsilon simulator | not installed, never used |

## Measured on the calculators

All for builds older than the current one.

- **Casio Graph 90+E** (TinyBench, 2026-11-28, the last measured build): **24.0 fps at
  191 MHz, 14.4 fps at 117 MHz**. All reports: [bench](bench/README.md).
- **NumWorks N0120:** no measured figure. From memory, on a friend's N0120 (reported
  2026-11-28): usually 30 to 60 fps, about 70 at most. The N0120 emulator's model is
  calibrated on that memory only.

## Hardware checklist

To run on each calculator with the current build.

Casio:

1. The add-in builds, appears in the main menu with its icon and name, and starts.
2. The image fills x 38..357, y 1..222, with no offset, no tearing between bands and the right
   colours (the VRAM is RGB565 in the SH4's big-endian order, like `e_color`).
3. The overlay text fits in the 38-pixel margins.
4. Keys: each mapping, EXIT quits, MENU goes to the OS and coming back resumes.
5. The clock: the fps value is plausible, and with `<gint/prof.h>` or libprof the times are not
   rounded to whole milliseconds. Check against a stopwatch over a minute if in doubt.
6. TinyBench: copy `TEBENCH.txt` to `docs/bench/` and compare with the last report.

NumWorks:

1. The app installs, appears with its icon and name, and starts. An app that does not fit in the
   calculator's RAM fails to install with `linker.ld:61 cannot move location counter
   backwards`; the build checks this first against `E_NUMWORKS_RAM_*`, which must match the
   firmware.
2. The image starts right under the status bar (y = 18), and the overlay line does not overflow
   (the small font is assumed to be 7 px wide).
3. Keys: each mapping; Home quits (whether the OS also handles Home in an external app is
   unknown; the app checks it either way).
4. Speed: standing still at the spawn point, note the overlay (fps and engine ms), then do the
   same in the emulator and calibrate its model
   ([platform README](../platform/numworks/README.md#how-close-to-the-calculator)).
