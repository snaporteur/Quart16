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
| Output | `<name>.g3a` at the repository root | `build/numworks/<name>.nwa` |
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

- Both define the platform hooks `e_platform_time_us()`, `e_assert_fail()` and the saved game's
  `e_platform_save_write()` / `_read()` (the Casio in `platform/casio/casio_platform.c`, the
  NumWorks through `platform/numworks/nw_storage.h`), which replace the weak defaults of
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
3. Keys: each mapping; a short press on Home quits at once, at the title, in a cutscene and in
   the city, and Epsilon goes on without a crash ([leaving with Home](#leaving-with-home)).
4. Speed: standing still at the spawn point, note the overlay (fps and engine ms), then do the
   same in the emulator and calibrate its model
   ([platform README](../platform/numworks/README.md#how-close-to-the-calculator)).

### Leaving with Home

Epsilon's kernel ends an external app on Home by itself: a keyboard scan that sees Home notes
it, and the kernel jumps back to the checkpoint Epsilon set before starting the app, inside
`eadk_event_get`, or from a 500 ms timer for an app that never calls it (Epsilon 18.2 sources,
the last with the kernel: `ion/src/shared/events.cpp`, `ion/src/shared/keyboard.cpp`, kernel
`drivers/events.cpp`, `drivers/circuit_breaker.cpp`). On Epsilon 26.4.0 two things crashed the
calculator once back in Epsilon, mostly in the city and in cutscenes:

- returning from `main` on Home: the Home the kernel had noted was taken later, in Epsilon;
- leaving the app's RAM dirty: the title, which leaves most of the engine heap zero, did not
  crash; the same title with the free RAM filled with 0xA5 did. What Epsilon keeps there is not
  known.

So the app calls `eadk_event_get` once a frame without waiting, and on Home clears its whole RAM
(`nw_leave` in `main_numworks.c`) before the kernel ends it in that call. Verified on the
owner's N0120, Epsilon 26.4.0, 2026-12-02.

### Saving on the calculators (never run)

The saved game ([logic](logic.md#saving)) goes, on the NumWorks, into a Python script
`<game>_save.py` (`tinycity_save.py`: the project's name in lower case, `-` made `_`, as Epsilon
wants script names) of Epsilon's storage, the memory that holds the Python scripts, written by
`platform/numworks/storage/nw_storage.c` (the official EADK has no write API). That file follows
Epsilon's sources (github.com/numworks/epsilon, master of 2026-10-12; its comment gives the
files): the userland header of the running slot gives the `FileSystem` object; the bytes after
the last record are not cleared by Epsilon, so a new record writes the size 0 that ends them;
Epsilon keeps a pointer to the last record it found and does not clear it when an app returns, so
records of others move only when the save changes size and is not the last record, and then that
cache is cleared as Epsilon does (its place, +168 to +176 after the buffer, is checked first, and
was checked with the ARM compiler). The record logic is tested on the host (`test_nw_storage`). The script's text
(`platform/common/save_text.h`) is `print("Save file for <game>")`, then, in comments, a JWT
(HS256, payload the save's bytes in base64url): a script changed by accident, or the save of
another game, is refused. It is about 2.2 KB of the scripts' memory for TinyCity; its status byte
is 0, so the Python console does not import it. The host build writes and reads the same script
(tested). **It has never run on a calculator**: a mistake there can damage the scripts. On the Casio it is the file `TESAVE.dat` of the storage
memory, written with BFile (`platform/casio/casio_platform.c`): built, never run.

NumWorks, in this order:

1. **Back up the Python scripts** (my.numworks.com, or copy them by hand) before anything else.
2. Note the scripts that are there and the free memory the Python app shows.
3. Start the app, play, save (SELECT, "Sauver"). The game must go on without a freeze.
4. Leave the app (Home). The Python app still lists the same scripts, which open and run, and
   `tinycity_save.py`: running it prints "Save file for TinyCity". Open it without changing it.
5. Start the app: the title shows "Continuer"; take it: the scene, the place, the health and the
   weapons are those of the save.
6. Save again somewhere else, power off and on, start the app, "Continuer": the second place.
7. Reset the calculator (the button at the back): Epsilon starts, the scripts are as before the
   reset would leave them (a reset may clear the storage: then the save is gone too, which is
   expected); the app starts and shows no "Continuer" when the save is gone.
8. Change one character of the token in `tinycity_save.py`: the title no longer shows "Continuer";
   back it up from my.numworks.com and send it back: "Continuer" again.
9. If anything is wrong (a script damaged, Epsilon asks to reset its memory): stop, restore the
   scripts, and report what was seen; the app then saves nothing until the code is fixed.

Casio:

1. Save, leave with EXIT, start again: "Continuer" is there and takes the game back.
2. The storage memory (LINK or USB) holds `TESAVE.dat`, about 2 KB; delete it: no "Continuer".

The N0120 emulator has no storage: "Continuer" never shows there and "Sauver" fails cleanly
(OnSaveFailed).
