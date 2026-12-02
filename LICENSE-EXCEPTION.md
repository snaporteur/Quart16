# tinyengine Game Exception, version 1.0

tinyengine is licensed under the GNU General Public License, version 3 ([LICENSE](LICENSE),
"GPLv3"), with the following additional permission, given under section 7 of the GPLv3.

## Definitions

- **The Engine:** every file of the tinyengine repository except those under `projects/` and
  `src/game/`, and any work based on them: the engine (`src/engine/`), the front-ends (`main*.c`),
  the platform code (`platform/`), the build (`CMakeLists.txt`, `cmake/`) and the host tools
  (`workflow/`).
- **Game Content:** the source files of a game's project (a folder of `projects/`: its
  `project.json`, scenes, objects, materials, profiles, cutscenes, gamestates, menus, textures,
  fonts and texts), and the data the Engine's asset compiler makes from them (`data.c`, `data.h`).
- **Game Code:** the C source files of a game's own rules, in `src/game/` or in a folder that
  replaces it, including copies of the files of `src/game/` that you modify.
- **A Game:** a program made by combining the Engine with Game Content and Game Code, such as a
  desktop executable, a `.nwa` or a `.g3a`.

## Permission

You may convey a Game under terms of your choice for its Game Content and its Game Code, without
the GPLv3 applying to them, provided that:

1. the Engine, including any modification you make to it, stays under the GPLv3 with this
   exception, and you provide its Corresponding Source as the GPLv3 requires for the Engine's
   part of the Game;
2. you tell the Game's recipients that it uses tinyengine, under the GPLv3, and where its source
   can be found.

## Notes

- This exception does not apply to the Engine itself: a modified Engine, distributed alone or in a
  Game, stays under the GPLv3.
- The files shipped in `projects/TinyCity/` and `src/game/` stay under the GPLv3 with this
  exception when you distribute them as they are. Your own Game may start from them: as part of a
  Game, your modified copies count as Game Content and Game Code.
- If you modify the Engine, you may extend this exception to your version, or remove it from your
  version.
