# Games

Each folder here is one game made with tinyengine: its `project.json` and every source file of its
content (scenes, objects, materials, profiles, cutscenes, gamestates, menus, textures, font), in
the formats of [docs/formats.md](../docs/formats.md).

**TinyCity** is the example game shipped with the engine: this repository tracks it. Any other
folder is ignored (see `.gitignore`): each game is its own git repository, cloned or created here.

- **Make a game:** in the editor, **File > New project** in an empty folder of `projects/`:

  ```bash
  cargo run --manifest-path workflow/Cargo.toml -p tinyengine-editor
  ```

- **Build it:** the build takes the first `projects/<game>/project.json` in alphabetical order,
  or the one given by `E_GAME_PROJECT`:

  ```bash
  cmake --preset desktop -DE_GAME_PROJECT=projects/<game>/project.json
  ```

  The programs take the `name` of the project file (`build/desktop/<name>`, `<name>.nwa`,
  `<name>.g3a`). With no game here, the build uses the tests' project, `tests/assets/`.
