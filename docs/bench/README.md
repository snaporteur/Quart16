# Casio benchmark reports

`TEBENCH.txt` files written by [TinyBench](../../platform/casio/README.md#tinybench) on the
owner's Graph 90+E. Each plays the same script of 336 frames at a fixed 1/24 s step, first at
117 MHz, then at 191 MHz. Times are averages per frame.

All are from 2026-11-28 and **older than the current code**: the current build has not been
measured on a calculator.

| Report | Build measured | fps at 117 / 191 MHz | What it shows |
|---|---|---|---|
| [casio-2026-11-28-baseline.txt](casio-2026-11-28-baseline.txt) | first TinyBench build (added to the repository by `b8fc124`) | 11.7 / 12.2 | No memory micro-benchmarks. The second pass is hardly faster than the first, unlike later reports: the clock change had probably not taken effect |
| [casio-2026-11-28-memtest-truncated.txt](casio-2026-11-28-memtest-truncated.txt) | same | 11.8 / 12.3 | Adds the memory and ALU micro-benchmarks, which show that the clock had not changed (same ALU time at both). The file is cut off in the middle of the second pass |
| [casio-2026-11-28-overclock.txt](casio-2026-11-28-overclock.txt) | same, with a working overclock | 11.7 / **20.0** | Triangles set up and clipped in every band they touch, bands copied into the VRAM: the frame scales with the clock, so it is CPU-bound |
| [casio-2026-11-28-single-setup-vram.txt](casio-2026-11-28-single-setup-vram.txt) | each triangle clipped and set up once per frame, bands drawn straight into the VRAM | 13.6 / 22.8 | `present` falls to about 0.1 ms; setups and clips drop. Painting the sky into the slow VRAM first doubles the clear (9.1 ms) |
| [casio-2026-11-28-deferred-sky.txt](casio-2026-11-28-deferred-sky.txt) | the same plus the sky written only where nothing was drawn (added by `8c8efb1`) | 15.3 / **25.5** | The clear is back to 4.4 ms |
| [casio-2026-11-28-limbed-characters.txt](casio-2026-11-28-limbed-characters.txt) | `c4403ca`: new asset formats, slopes, object volumes, scenes, tilted objects and limbed characters | 14.4 / **24.0** | At 191 MHz a frame is 41.6 ms (+6.3% on the report above): mostly transform (+0.9 ms), update (+0.9 ms) and cull (+0.2 ms). Walking is the slowest segment (22.4 fps) |

The content of the demo also changed between the last two reports, so their difference does not
isolate any one feature.

When adding a report, name it `casio-<date>-<what changed>.txt` and add a row saying which
commit was measured.
