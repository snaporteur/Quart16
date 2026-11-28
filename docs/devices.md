# Running tinyengine on the calculators

Two front-ends run the engine on the devices (task T4). Each one owns the main loop: it
reads the keys, measures the frame time, calls `e_update` and `e_render`, and puts each
band that `present` receives on the screen. The Casio front-end uses `e_render_to` instead:
the engine draws each band straight into gint's VRAM, and `present` has nothing to copy.

| | Casio Graph 90+E / fx-CG50 | NumWorks |
|---|---|---|
| Front-end | `main_casio.c` | `main_numworks.c` |
| SDK | fxSDK + gint | nwlink (EADK), via `npx` |
| Build files | `platform/casio/CMakeLists.txt` | `Makefile.numworks` |
| Build | `cd platform/casio && fxsdk build-cg` | `make -f Makefile.numworks` |
| Output | `platform/casio/TinyEngine.g3a` | `platform/numworks/build/tinyengine.nwa` |
| Install | copy the `.g3a` to the calculator (USB Flash) | `make -f Makefile.numworks run`, or my.numworks.com/apps |
| Screen | 396×224; image centred at (38, 1), overlay in the side margins | 320×240; image at y = 18, overlay in the status bar |
| Present | each band copied into the gint VRAM, one `dupdate()` per frame | each band pushed as one rectangle (`eadk_display_push_rect`) |
| Clock for `e_platform_time_us` | gint profiler TMU (µs), or a 1 kHz timer as fallback | `eadk_timing_millis()` (1 ms) |
| Quit | EXIT (MENU = OS menu, resumable) | Home |

Setup, key maps and the overlay are described in
[platform/casio/README.md](../platform/casio/README.md) and
[platform/numworks/README.md](../platform/numworks/README.md).

## What to install

- **Casio:** the fxSDK, its `sh-elf` GCC and gint, through GiteaPC (see the Casio README).
  Optional: `libprof`, only for a gint 2.11 or older that lacks `<gint/prof.h>`.
- **NumWorks:** `arm-none-eabi-gcc` (with newlib) and Node.js. Nothing else: `npx` fetches
  nwlink 1.0.0 when the Makefile first needs it.

## Engine contract used by both

- Both define the platform hooks `e_platform_time_us()` and `e_assert_fail()` in the
  front-end object, which overrides the weak defaults of `src/e_hooks.c`. An assertion shows
  the expression, file and line full screen and stops.
- Both build every `src/*.c` plus `game.c` and `data.c` as plain objects (no archive), so the
  game hooks and the platform hooks always link.
- `dt` is the measured duration of the previous frame, clamped to 0.1 s, converted to
  `e_fx` without division (`us * 4295 >> 16`).
- `pressed` is `held & ~previous held`; keys already down at launch (EXE, OK) do not count
  as pressed on the first frame.
- The overlay reads `e_get_stats()`: `frame_us`, `stage_us[]`, `heap_capacity`,
  `heap_persistent_peak + heap_frame_peak`.

## Verified so far (without hardware)

- NumWorks:
  - `make -f Makefile.numworks` runs nwlink 1.0.0 for real (icon, relocatable link) and
    produces the `.nwa`; `check` links the `.bin` and `size` the final ELF (`nwlink nwa-elf`).
    The whole build is clean with `-Werror -Wpedantic -Wconversion -Wsign-conversion`.
  - Device RAM, from `arm-none-eabi-size` on the final ELF: `.data` 0 B, `.bss` 143 536 B
    (the 143 360 B engine heap, the game state, the overlay), linked against the calculator's
    real external-app RAM (149 080 B on Epsilon 22.2.8): 5 544 B left. The stack is the OS's; the
    deepest engine call chain uses about 3 KB of it (`-fstack-usage`).
  - `main_numworks.c` runs on the host build (`make -f Makefile.numworks host-shots`): the
    city renders below the status bar, the overlay shows, the player walks, turns and runs,
    the camera follows and orbits, Home quits.
  - Not tested: the official Epsilon simulator (not installed), and anything on the calculator.
- Casio: `main_casio.c` compiles cleanly against stand-in gint headers (copied from gint's
  sources) with clang and with `arm-none-eabi-gcc -mbig-endian`, in both clock variants. The
  fxSDK CMake project configures and compiles with stand-in fxSDK modules. No SH4 compiler
  was available, so it was never built for the calculator.

## Untested on hardware: please check

Casio:

1. The add-in builds with `fxsdk build-cg` and appears in the menu with its icon and name.
2. The T0 test pattern fills x 38..357, y 1..222 with no offset, tearing between bands or
   swapped colours (gint's VRAM is RGB565 in the SH4's native big-endian order, like
   `e_color`).
3. The overlay text fits in the 38-pixel margins (the default font width is assumed).
4. Keys: each mapping, EXIT quits, MENU goes to the OS and coming back resumes.
5. The clock: the fps value is plausible; with `<gint/prof.h>` the times are not rounded to
   whole milliseconds. Check it against a stopwatch over a minute if in doubt.
6. Frame cost: `dupdate()` costs about 11 ms per frame on the fx-CG50 (gint's figure), which
   is a quarter of the 41.6 ms budget at 24 fps. Note the `ms` vs `eng` gap for task T10.

NumWorks:

1. `make -f Makefile.numworks` runs nwlink (icon conversion, link) without errors, and
   `make -f Makefile.numworks check` links the `.bin`.
2. The app installs, appears with its icon and name, and starts.
3. The image starts right under the status bar (y = 18) and the status bar shows the
   overlay line without overflowing (the small font is assumed to be 7 px wide).
4. Keys: each mapping, Home quits. Whether the OS itself also handles Home in an external
   app is unknown; the app checks it either way.
5. RAM: Epsilon 22.2.8 gives external apps 149 080 B (0x240129A8–0x24037000, read over
   USB). nwlink links against 256 KB when it builds and relinks against the calculator's own
   range when it installs, so an app that does not fit fails only then, with
   `linker.ld:61 cannot move location counter backwards` (the 150 KB heap did). The Makefile
   now links the `.bin` against `NW_RAM_START`/`NW_RAM_LENGTH` so `make` fails first; update
   them if a firmware changes the range. The heap is 140 KB (143 536 B of `.bss` in all).
6. Speed: seen by the owner on a friend's N0120, from memory (reported 2026-11-28): usually
   30 to 60 fps, about 70 at most. Still to note: the exact fps and `eng` time on the overlay,
   standing still at the spawn point. The
   N0120 emulator (`make -f Makefile.numworks sim-run`) estimates them from a hardware model
   that these numbers should calibrate
   ([platform/numworks/README.md](../platform/numworks/README.md), "How close to the
   calculator").
