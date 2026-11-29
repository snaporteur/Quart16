/*
 * tinybench.h - TinyBench, the benchmark add-in of the Casio port (CMake option
 * TINYENGINE_BENCH, which defines CASIO_BENCH and also turns on
 * E_PROFILE_RASTER and libprof).
 *
 * It runs memory and CPU micro-benchmarks, plays a fixed input script at a fixed
 * 1/24 s step, once at the default clock and once at CLOCK_SPEED_F5, shows the
 * frames as it goes, and writes the averages per stage and per raster sub-stage
 * to TEBENCH.txt at the root of the storage memory. Plug the calculator in over
 * USB to read it. The script and the report format stay fixed, so that
 * measurements compare over time (docs/bench/).
 */
#ifndef TINYENGINE_TINYBENCH_H
#define TINYENGINE_TINYBENCH_H

/* Runs the whole benchmark and waits for a key; the add-in's exit code. Call it
 * with the clock started (casio_clock_init); it stops the clock on return. */
int tinybench_run(void);

#endif /* TINYENGINE_TINYBENCH_H */
