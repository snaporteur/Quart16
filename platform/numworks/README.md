# NumWorks port

The external app is `main_numworks.c` (at the repository root) plus the engine, built by
`Makefile.numworks` (also at the root) with `arm-none-eabi-gcc` and
[nwlink](https://www.npmjs.com/package/nwlink), the NumWorks SDK. The build follows
NumWorks' [epsilon-sample-app-c](https://github.com/numworks/epsilon-sample-app-c).

| File | Role |
|---|---|
| `../../Makefile.numworks` | Builds `platform/numworks/build/tinyengine.nwa` |
| `icon.png` | Launcher icon, 55×56 (a placeholder: redraw it when you like) |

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
make -f Makefile.numworks clean
```

Useful variables: `LTO=0` (faster builds, easier debugging), `NWLINK_VERSION=...`,
`Q=` (show the full commands).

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
