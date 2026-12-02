# Licensing

tinyengine is licensed under the GNU General Public License, version 3 only ([LICENSE](LICENSE),
"GPLv3"). This page says how it applies to games, and to the owner of the project.

## Games made with tinyengine

A game built on tinyengine is one program: the engine, the game's C code and the game's data are
compiled and linked together (the asset compiler turns the game's project into `data.c` and
`data.h`, linked with the rest). If you distribute such a game (a desktop executable, a `.nwa`, a
`.g3a`), the whole program is a work based on tinyengine, and the GPLv3 applies to all of it:

- **its code** (`src/game/` or what replaces it), under the GPLv3;
- **its assets**: the game's project folder (`projects/<game>/`: `project.json`, scenes, objects,
  materials, profiles, cutscenes, gamestates, menus, textures, fonts, texts) is the preferred form
  for modifying the game's data, so it is part of the game's Corresponding Source. You must offer
  it with the game, under the GPLv3.

In short: a game made with tinyengine by anyone else than its owner must be open source, its
assets included.

## The owner

The owner of the tinyengine repository holds the copyright of tinyengine, and is not bound by the
license they give to others: they may distribute their own games, and the engine with them, under
other terms, closed ones included. This right is theirs alone; nobody else may use it, and it is
not given to anyone by this page or by the GPLv3.

## Contributions

By submitting a contribution to tinyengine (a pull request, a patch, a file), you license it under
the GPLv3, and you also give the owner of the repository the permission to distribute it under
other terms, as part of tinyengine or of their games. Do not submit work you cannot license this
way.
