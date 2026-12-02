# Test asset generator

`tinyengine-test-assets-gen` recreates from code the demo and test assets that are tedious to
edit by hand. It is separate from the asset compiler and **never run by the build**: run it
after editing a map or a texture here, and commit its output.

## What it generates

| Files in `tests/assets/` | Source |
|---|---|
| `textures/road.png`, `textures/sidewalk.png` | `src/textures.rs` |
| `scenes/bends.scene.*` (grids and traffic) | `src/maps/bends.rs` |
| `scenes/city.scene.{ground,heights,flags,walk}.pgm`, `.traffic.bin` | `src/maps/city.rs` |
| `scenes/features.scene.{ground,heights}.pgm` | `src/maps/features.rs` |
| `scenes/test.scene.{ground,heights,flags,walk}.pgm`, `.traffic.bin` | `src/maps/test_map.rs` |
| `scenes/test_room.scene.{ground,heights}.pgm` (no flags file) | `src/maps/test_room.rs` |

It does **not** generate the scene, object, project or cutscene JSON files, nor the font.

## Usage

From the repository root:

```bash
cargo run --manifest-path workflow/Cargo.toml -p tinyengine-test-assets-gen -- --check tests/assets   # compare, write nothing
cargo run --manifest-path workflow/Cargo.toml -p tinyengine-test-assets-gen -- tests/assets           # write what differs
```

- The argument is an assets directory, which must exist.
- Without `--check`, only missing or different files are written; textures are compared pixel
  by pixel, grids byte by byte. A file the map should not have (a flags file without flags) is
  reported and left for you to delete.
- Exit status: 0 when the directory matches the code, 1 when it does not, 2 on an error.

`--check` also tells which asset files were edited by other means, for instance with an image
tool. That is allowed: either keep the hand edit and stop generating that file, or carry the
change into the code.

The tests use `tests/assets/`, which must match the code. A game of `projects/` (`projects/TinyCity/` started as a copy of it)
may be edited freely: running the generator on it would overwrite that work.

The traffic and the walk grid of `city` and `test` are derived from their `road` and `sidewalk` cells
(`src/roads/`). `--convert <scene files>` does it once for scene files of version 2, which become
version 3. Afterwards the editor changes these files.

## Editing a map

The terrain is drawn with the helpers of `src/terrain.rs` (`road`, `sidewalk`, `lawn`,
`under_buildings`, `ramp_to_platform`...) on cells of 2 m, `x` eastwards and `z` southwards,
heights in 0.25 m steps.

**Keep the scene file in step.** The map's size and the order of its ground materials repeat
`size` and `terrain.materials` of the scene file, and the buildings and ramps the terrain makes
room for are instances written by hand in that file. Change both together. The host tests rely
on the layout of the test map.

## Tests

```bash
cargo test --manifest-path workflow/Cargo.toml -p tinyengine-test-assets-gen
```
