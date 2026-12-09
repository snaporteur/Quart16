# Editor

Specification and development plan of the Quart16 editor. **State:** milestones M0 (a prototype
with document tabs and the four views), M1 (the source formats, read and written), M2 (the
shell: project, content browser, undo, saving, problems, textures), M3 (the map: views, selection,
placement, properties, LoadGroups, Run), M4 (the terrain: displacement, painting),
M5 (the objects: modelling, collisions), M6 (blocks drawn in maps, zones), M7 (gamestates),
M8 (cinematics and animations) and M9 (project settings, folders, every error, Run game).

```bash
cargo run --manifest-path workflow/Cargo.toml -p quart16-editor -- projects/TinyCity/project.json
cargo run --manifest-path workflow/Cargo.toml -p quart16-editor -- <project> <files> --screenshot out.png
```

The second form draws one frame without a window.

- Interface mockup (private, drawn in French with illustrative content):
  <https://claude.ai/artifact/MkYnJpJjn8nti6w8ZVZiST>. Where it differs from this page, this
  page wins (the mockup still names the LoadGroups tab "Worldgroups").
- Source files the editor reads and writes: [formats.md](formats.md). Their runtime meaning:
  [world.md](world.md), [logic.md](logic.md), [rendering.md](rendering.md).
- The owner answered the design questions on 2026-11-29; the answers are part of the text.

## 1. Decisions

| Topic | Decision |
|---|---|
| Language | Rust, in `workflow/editor`, a member of the Cargo workspace |
| UI | Dear ImGui through `imgui-rs`, rendered with `wgpu` |
| Platforms | Windows, macOS, Linux |
| Language of the UI and of the code | English only |
| Style | Valve Hammer, modern but sparse: few windows, docked or floating as one likes |
| Scope | all the content of a game: maps, objects (meshes included), cutscenes, gamestates, textures. Game rules stay in C |
| C code | editor work never changes C. A need for a C change is reported to the owner ([§10](#10-changes-needed-outside-the-editor)) |
| Simplicity | the plainest behaviour wins: no extra logic for a feature of doubtful use |

Left out on purpose: a calculator preview, a scene outliner, node
graphs, texture painting, a C code editor.

## 2. Window

At first; every window can be moved, docked elsewhere, grouped in tabs or left floating by
dragging its title or its tab:

```
+----------------------------------------------------------------------+
| Menu bar                      Run game | Build map | Run map | Stop |
+------+------------------------------------------------+--------------+
|      city.scene | car.object | story.gamestate | …    | Class to     |
| Tool |                                                | place        |
| bar  |                 Documents                      +--------------+
|      |                                                | Tool         |
+------+------------------------------------------------+--------------+
| Content | Cinematic or Animation | Problems | Console | LoadGroups   |
+-------------------------------------------------------+--------------+
| Status bar         selection, coordinates, size, grid, budgets       |
+----------------------------------------------------------------------+
```

- **One window per open file**, in tabs at first; several can be visible at once. The file's type
  picks the editor. A dot marks unsaved changes. Menus and panels act on the last one used.
- The windows on the side depend on the document in use: "Class to place" and "LoadGroups" for a
  scene, "Tool" for an object or a panel. "Tool" also shows for a scene with the tools that have settings
  (block, texture, clipping, vertex, displacement). A hidden window keeps its place.
- **The menu bar on macOS** is the system's (`menu_bar.rs`): the editor's menus join an
  application menu "Quart16" (About, Services, Hide, Quit), and the window keeps a thin bar with
  only the Run game, Build map, Run map and Stop buttons, on the left. Other systems keep the
  menu bar drawn in the window. Both show the same model (`ui/menu.rs`: `Editor::menu_model`,
  `Action`, `Editor::menu_action`). The system catches the Cmd shortcuts of enabled items and F5,
  F9: Cmd+Z, Cmd+Shift+Z, Cmd+X, Cmd+C and Cmd+V are given back to a text field being typed in,
  which takes them. `[`, `]` and Cmd+Enter stay with the window (a key alone would no longer reach
  the text fields; the system's Enter is the keypad's), so the bar shows no keys for them. While a
  dialog waits for an answer, every item is disabled.
- The layout is saved beside the list of recent projects (`layout.ini`). The **Window** menu shows
  or hides each window, and resets the layout.
- The **properties** are windows too: work goes on next to them. The one "Edit Properties" opens
  floats and never docks, and OK closes it. Window > Properties shows another one, which docks and
  stays, with Apply and Revert; it is hidden at first. What asks a question (unsaved
  changes, deletion, a name, an error) stays a dialog over everything.
- The keys of the views do nothing while Content, Problems, Console or the properties have the focus.
- Opening a project means opening its `project.json`. **File > New project** makes one in an empty
  folder of the engine's (hidden entries such as `.git` do not count): a flat scene, a player, the font, the texts and the classes the C code
  needs. It is played with the C code of the repository.

| Document | Tool bar | Document area | Windows around | Extra window |
|---|---|---|---|---|
| Scene | map tools | four views | Class to place (Edit Properties), Tool (brush, current texture), LoadGroups | Cinematic |
| Object | object tools | four views | Tool (current texture, block options, display) | Animation |
| Gamestate | none | tree, states, rules | none | none |
| Material | none | form (§2) | none | none |
| Panel | widgets | the screen | Tool (grid, order, values of the preview), Properties | none |
| Texture | none | enlarged image | information, Replace | none |
| Project Settings | none | form (§8) | none | none |

**Content browser**: a file explorer. On the left the tree of the folders; on the right what the
chosen one holds, folders first, then every file the editor knows by name; above, the path, each part
of which leads to its folder. It starts in the assets folder. Double click enters a folder or opens
a file; dragging a file onto a view places an object. There is no filter by type; the search looks in every
folder. A cutscene opens its scene, a sub-gamestate its main one.

**Folders** are free ([formats §2](formats.md#2-layout)). A right click creates, renames, colours or
deletes one (when it is empty); dragging an asset or a folder onto a folder (in the tree, among the
files or in the path) moves it, saved first and without undo. A scene moves with its grids, traffic and loadgroups, and the open tabs follow. New
assets and imports go to the folder that is shown. The
editor gives a folder it creates a `folder.json`, so git keeps it when it is empty; two folders with
the same `id` are a warning in Problems. `fonts` and `objects/maps` stay where they are.

The browser also creates, duplicates, renames and deletes. A rename updates every
reference; a deletion lists the references first. Map blocks are not listed (§4.4).

**Materials** are files like the others ([formats §3.1](formats.md#31-material-file)), created grey.
A click in the content browser makes one the current material; double click opens its tab, a form with
a colour or a texture, `unlit` and `no_fog`. A change shows at once where the material is drawn.

**Problems**: errors and warnings of the compiler and of the editor's own checks, for every
scene, in the game or not: one error per file, object, instance, entity, cutscene or gamestate at
once, as far as the checks that need the others allow. Double click opens the file, at the cell or
the entity the message names, and selects that entity. "Copy all" copies them, a right click copies one.
**Console**: output of the build and of the running game; its text can be selected, copied
("Copy" takes all of it) and cleared.

## 3. Common behaviour

- **Views:** `camera` (free), `top`, `left`, `right`; a menu in each view also offers `front`.
  `left` and `right` show the same plane mirrored. `Space` on a view maximizes it.
- **Navigation:** 2D views: wheel zooms, middle or right drag pans. Camera view: right drag looks,
  movement keys fly. Keys are read by physical position, so AZERTY gets ZQSD. The button next to
  the camera view's name gives its speed (12 m/s at first, 1 to 500, shared by every document);
  the wheel moves it in proportion. The same menu says how far the camera view draws the terrain
  (500 m at first, 50 to 2 000).
- **Big maps:** the terrain is drawn in blocks of 4 x 4 chunks (`BLOCK_CHUNKS`, `ui/map.rs`), and
  each view draws only the blocks it can see (`in_view`): in its rectangle, or in front of the
  camera within the draw distance. The mouse meets the terrain chunk by chunk, nearest first
  (`MapState::ground_hit`). The development build optimises the dependencies
  (`[profile.dev.package."*"]` in `workflow/Cargo.toml`): wgpu is about ten times slower without.
  On GVV's 624 x 416 map (dev Mac, screenshot mode): 3.9 ms a frame in the development build
  (64 ms before), a terrain pick 15 us (2.9 ms before).
- **Origin:** a scene whose "(0, 0) at the centre" property is checked (`origin` of
  [formats §4](formats.md#4-scene-file)) is drawn around the world's origin; checking or unchecking
  it moves its spawns and entities with the terrain, not its cutscenes.
- **Grid:** 1/16 m to 16 m, `[` and `]`. Snapping on by default.
- **Properties:** the "Edit Properties" button, double click or `Ctrl+Enter` (`Cmd+Enter` on macOS)
  opens the properties of the selection; with nothing selected, the document's. Both windows
  (§2) follow the selection: what was changed in them is then applied if it is valid, and without a
  selection they only say so. What moves in the views moves in them.
- **Undo and redo:** one history per tab. Creating, duplicating, renaming and deleting files
  save every document first, are confirmed and cannot be undone. C code that names an asset is
  not changed by a rename.
- **Saving:** explicit. Files are written atomically (temporary file, then rename). A file
  changed on disk by something else asks to be reloaded.

| Tool | Shortcut | Scene | Object |
|---|---|---|---|
| Selection (move, rotate) | `Shift+S` | yes | yes |
| Magnify | `Shift+G` | yes | yes |
| Camera | `Shift+C` | yes | yes |
| Entity (place) | `Shift+E` | yes | |
| Block | `Shift+B` | yes | yes |
| Texture application | `Shift+A` | yes | yes |
| Clipping | `Shift+X` | yes | yes |
| Vertex | `Shift+V` | yes | yes |
| Displacement | `Shift+D` | yes | |
| Traffic | `Shift+T` | yes | |
| Walk | `Shift+W` | yes | |

`Enter` commits a tool's pending operation, `Esc` cancels it. Clipping cycles between keeping
one side, the other or both.

## 4. Scene editor

Selection tool: click selects (Cmd or Ctrl adds), a drag on the selection moves it onto the grid, with
Shift it copies, a drag elsewhere selects what the rectangle contains. Clicking the selection again
shows handles that turn it by 15° (objects without collisions also tilt, in the side views). Arrows
nudge, Delete removes, Cut, Copy and Paste work between scenes. Magnify: click zooms in, Alt+click
out. Camera: click in a 2D view moves the free camera there, a drag turns it.

### 4.1 Entities

- There is **one placement tool**. It places the class chosen in "Class to place". A
  class that has an object gets the first one of the project; the properties change it. An object
  dragged from Content is placed as it is. `prop_static` is scenery; changing the
  class in the properties makes an entity of it, and back. A class gets what it needs: a default
  zone, the first value of an enum; its properties open when another key has no default.
- A class without an object places a point of logic (`logic_relay`, `logic_timer`…), shown as a small
  cube; it needs a class before the scene can be saved. The editor keeps its `pos` in the file
  (accepted by the compiler's checks; to be covered by a test).
- A **spawn** is shown as an entity of the editor class `info_spawn` and saved in `spawns` (name,
  `pos`, `yaw`). It has no outputs.
- A block given a class that needs a zone (`trigger_*`, `func_button`) is saved as an entity with a
  `zone`, without an object.
- Identifiers are generated (`<object>_001`), unique in the scene and its loadgroups, and never
  renumbered. Changing the object in the properties regenerates an identifier that was
  `<old object>_<number>`; one that was written, or that something targets, stays. The order of the entities in a file is preserved.
- Objects rotate in yaw; pitch and roll are offered only for objects without blocking volumes or
  zones. **There is no scale** in the format.

**Properties** (as Hammer's):

| Tab | Content |
|---|---|
| Class | class list (engine's `classes.json` plus the project's), identifier, name, object, position, angles, the class's keys with a control per type, integer `props` |
| Outputs | the output table: output, target, input, parameter, delay, once; "go to target" |
| Inputs | who sends to this entity or listens to it: outputs of other entities and gamestate rules |
| Flags | `disabled`, `reset` |

Map properties (nothing selected): size, sky, fog, sun and ambient light, camera distance, `pvs`, and
what happens when the game starts there: spawn, gamestates.

### 4.2 LoadGroups

A window listing `world` (the scene file) and one entry per loadgroup file of the scene:
visibility check boxes, new, edit (`start_loaded`; deletion when empty), "Move here" for the
selection, show all. The highlighted one receives what is placed. Renaming a loadgroup is not done.
Moving an entity moves it between files. These are the engine's loadgroups; there is no
editor-only grouping of this kind.

### 4.3 Terrain

- **Displacement:** a brush with a radius shown in every view. Modes: raise, lower, smooth,
  flatten, and "Set height", which puts what the brush covers at the height typed in its field
  (y in metres, 2 at first) at once, with a hard edge: weld off, the cells whose centre is inside
  the radius and the one under the mouse (radius 1: that cell alone). Steps of 0.25 m, heights 0
  to 63.75 m, resolution one cell corner every 2 m.
- "Weld neighbouring corners" on gives smooth slopes; off makes kerbs and cliffs.
- Cells steeper than 45° are highlighted: going up, they are walls.
- It works in the top and camera views. A stroke is one step to undo; Shift swaps raise and lower;
  Ctrl + wheel changes the radius. The Tool window shows the sloped cells of the fullest chunk (256 at
  most).
- The texture tool paints the cells with the current material (from its list, or clicked in the
  content browser) and completes `terrain.materials`. `nodraw` sets the "do not draw" flag; `water` paints water with the material (painting
  without it dries the cells). Alt+click
  takes the material of a cell. A new scene is made of a plain colour.
- **Traffic** ([formats §4.3](formats.md#43-traffic)), in the top and camera views. "Draw": a click
  adds a node on the ground and joins it to the chosen one; on a node, it joins it; Escape or
  "Deselect" ends the road. "Edit": a click chooses a node or a road, dragging moves a node. The Tool
  window has the lanes, width and limit of a road, "Split", the height, radius and turns of a node,
  "Put on the ground" and "Delete". What the compiler refuses shows in Problems.
- **Walk**, in the same views: a brush paints pavement (green), crossing (yellow) or nothing. "Fill
  this material" gives a value to every cell of the current material.

### 4.4 Blocks in a map

The format has no map brushes, so **each block drawn in a map is an object** created by the
editor: a mesh, whose faces are textured one by one, with its collision; its origin at the bottom
centre, and one entity.

- **Block** tool: drag from a corner to the opposite one in a 2D view. In the top view the block
  stands on the ground; in a side view it has the depth of the selected blocks, else it is in the
  middle of the view. A handle stretches it, dragging its inside moves it, dragging elsewhere
  draws another one; then Enter or "Create". Shapes: box, wedge, cylinder (8 sides). "It collides"
  is on at first.
- **Selection** tool: handles on the sides and the corners stretch blocks and zones; their corners,
  not their origin, land on the grid.
- **Clipping** and **vertex** work on the selected blocks and zones, in all of them at once. With
  both sides kept, a cut makes two entities.
- **Texture**, in the camera view and in the 2D views: "Paint" gives the face under the mouse the
  current material, or the whole block; the ground is painted where no block is in front. "Select
  faces" selects them (Cmd or Ctrl adds) for their mapping. Alt takes a material. A library object
  is not painted: the Tool window says so, with "Open object".
- A block that was turned and is then edited keeps its shape, with a yaw of 0.
- **Collisions** follow the mesh: the prism itself when it is upright (its top and bottom may
  slope), else its outline, one per mesh. "Collide" and "Do not collide" change those selected.
- **Copying a block copies it entirely:** the copy has its own object file. Blocks never share an
  object. Deleting a block deletes its file when the scene is saved.
- Block files are `objects/maps/<scene>/<scene>_block_001.object.json`, hidden from the content
  browser. They are part of the scene's document (undo, save, rename, duplicate, delete) and
  compiled only with their scene.
- A block whose class needs a zone (`trigger_once`…) becomes that zone. The base of every zone is
  edited with the same tools.
- The compiler merges the geometry **inside one object**, not between objects: every block is one
  of the 128 instances drawn per frame. **Map > Group blocks** (`Ctrl+G`, `Cmd+G`) merges the
  selected blocks into the first one; only that one may have a class. There is no ungrouping but
  undo. The compiler warns above 16 m.
- A library object (placed from the content browser) stays shared by its instances, and copying
  one adds an instance. It is not edited in the map: "Open object" opens its tab.

### 4.5 Cinematics

The **Cinematic** window, next to the content browser. The cutscenes of a scene
([formats §6](formats.md#6-cutscene-file)) are part of its document: undo, save, deletion.

- Choose or create a cutscene; "(no cutscene)" shows none. Rename also changes the entities of the
  scene that play it. C code (`DATA_CUTSCENE_…`) and other scenes are not changed.
- Tracks: camera, one per actor (the player included), events, subtitles. On the time line: drag the
  ruler to scrub, double click a track to add a key, drag keys to move them (Shift copies, Cmd or
  Ctrl selects several), Delete removes them, Space plays. Times land on 0.05 s; any time can be
  typed. "Copy to the play head" and "Delete keys" do it with buttons.
- The form shows the selected key. Without one: the actors, and what can be added at the play head.
- "Key from the free camera" writes the camera key at the play head: it looks at the ground it sees,
  else 5 m ahead. Transition linear, smooth or cut. "Go there" takes the free camera to a key.
- The views show the actors in their pose, the paths, the camera now (red) and what it looks at.
  With the selection tool, the positions, the points looked at (small squares) and the actors' keys
  are dragged in the 2D views. An actor on the ground stays there unless it is moved up or down.
- "Look through": the camera view is the cutscene's camera, with the game's field of view (its
  height; the view is not cut to the shape of the screen). A subtitle that waits does not stop it.
- What the compiler would refuse is shown on one line, the first one first; a click selects its key.
  A test compares it to the compiler.

### 4.6 Run

**Run game** (`F5`, or its button) saves, compiles the project as it is and plays it from its start.
No scene has to be open. **Build map** does what Run map does without starting the game: the console
says what does not compile, or that the build succeeded.

**Run map** (`F9`) saves, builds the desktop preset in the editor's own build directory and
starts the game in the open scene, at the selected spawn, else at its default one; the output goes to
the Console (Stop ends it). Every scene is compiled, and the gamestates are
the global ones with those of the scene: the title and the intro, which are the title scene's, are not
there. **Map > Run map from the camera** starts on the ground under the free
camera. Nothing is written in the project: CMake gets `E_GAME_START` and `E_GAME_SCENES`. It needs
the desktop toolchain (CMake, a C compiler, raylib).

## 5. Object editor

Four views and the tools of §3. An object is made of **meshes** (drawn, never blocking) and of
**volumes** with a role: `collision` (orange), `zone` (yellow), `solid` (white), `detail` (grey),
`occluder` (purple). The Tool window shows or hides each kind; what is hidden cannot be picked. Alt+click
selects the next part under the mouse.

- **Selection:** move (Shift copies), resize with the handles, turn after a second click, mirror. A
  volume only turns around Y: it stays upright.
- **Block:** draw a box in a 2D view, adjust it in the others, Enter (or Create). It becomes a mesh or a
  volume: box, wedge or cylinder.
- **Clipping:** draw a line in a 2D view, choose what is kept, Enter (or Cut). Meshes stay closed. Any
  plane cuts a volume: what is left is made of one or two prisms.
- **Vertex:** vertices one behind the other go together. A face that is bent is cut in triangles: the
  faces of a mesh stay convex and flat, which the compiler does not check. What would not be a prism
  any more is refused for a volume. Weld, create face.
- **Texture application**, in the camera view: click selects a face, Shift+click paints it with the
  current material, Alt+click takes its material. Scale, shift, angle and fit write the `uv` of the faces
  of a mesh; a volume has a material for its top, sides and bottom and one scale. Extrude, flip, delete,
  double sided. The textures of horizontal faces cannot be shifted or turned (C3).
- **Collisions:** one box, a box per mesh, or the outline seen from above (8 sides), of the selected
  meshes or of all of them. Custom ones are cut and shaped with the clipping and vertex tools, and an
  object may have as many as it needs. The engine's collisions are upright prisms (C2 would lift this).
  The map shows them too ("Show collisions"). An object with collisions cannot be tilted.
- **Properties:** of a part (name, role, tag, place and size), or of the object (levels of detail, sprite,
  the parts of a character with their joints). The authored far mesh is kept, not edited.
- The **Animation** window, for characters: choose or create an animation ("(at rest)" to edit the
  object again), its duration and loop, and its keys on a time line as above. The form has the
  angles of every part at the play head; a change between keys makes one. The views show the pose:
  click a part, drag it in a 2D view to turn it by 5 degrees around its joint (pitch in the side
  views, yaw from above, roll from the front). Angles turn in the space of the part's parent. A
  rename changes the sprites of the object; cutscenes and C code are not changed.

## 6. Gamestate editor

A form editor, no graph.

- **One tab per main gamestate.** It owns its sub-gamestates: they are undone and saved with it,
  and opening one opens the tab of its main one.
- Left: a **tree** of the main gamestate and its sub-gamestates, then the states of the selected
  one: "General", "(all states)", then each state.
- The tree is only a display, computed from the `run` keys of the files. Nothing is stored for it.
- "+ Sub-gamestate" creates a gamestate and sets it as the `run` of the selected state; its file is
  written when saving. One that nothing runs any more stays under "Unattached" until the tab is
  closed, and is a main one for the content browser afterwards. Undoing its creation after having
  saved leaves its file: "Delete file" deletes it.
- **General:** start state, variables, results, loadgroups, the gamestate's `data`, and for a main
  gamestate its flags and when it starts: **global**, with every game (the project file), or **scene**,
  when the game starts in the checked scenes (`start.gamestates` of their files). At most 4 in a
  game, and one is not both. These are changes of those files, saved with Save all.
- **State:** data, sub-gamestate (with "Open"), loadgroups, enter actions, rules table (when, if,
  do), exit actions. The rules of a state come before those of all states.
- Double click or "Edit rule" opens the **rule window**, which floats and does not dock. Every name
  (entity, output, variable, result, flag, input) comes from a list; a target can also be typed,
  for the `*`s.
- Renaming a state, a variable, a result or a flag renames its uses in the tab. Uses in another
  main gamestate are not changed: they become problems.
- What is typed in a field is one step to undo, once the field is left.
- The compiler's rules show while editing, under the form, for the whole tab; a click goes there.
  A test compares them to what the compiler refuses.

## 7. Textures

A viewer: zoom, tiled preview, size, materials using the texture. **Replace** takes another PNG
under the same name, after checking that its sides are powers of two from 8 to 128. Like any
change it can be undone, and it is written when saved. Import adds a texture. (The compiler reduces
all the colours to the shared palette by itself: there is nothing to check about it.)

### 7.1 Panels

A panel of the user interface ([ui](ui.md)) has a tab. New > UI panel asks for its name and its type,
menu or overlay; New > Import UI image copies an image for them.

- **Canvas:** the screen of the calculator, with the project's font and images, as large as it fits.
  A widget tool draws from point A to point B; Select moves (arrows: one grid step), resizes with the
  handles, adds with Cmd or Ctrl, and selects what a rectangle contains. Delete, Cut, Copy and Paste
  (between panels too). A drag or a field is one step to undo. The first button shows its focus.
- **Tool:** grid (1 to 16 px), zoom, another panel shown behind, Bring forward and Send backward, and
  the values of the preview: they are not saved. What they hide is outlined, and can be selected.
- **Properties** (docked; Ctrl+Enter, double click or Edit Properties show it): the selected widget, or
  the panel without a selection, with the outputs and the files that name it. Changes apply at once.
- **Names:** panels and buttons are proposed wherever an entity is named (outputs, gamestates). Renaming
  one (the panel in the content browser, the button in its properties) is followed in every file.

## 8. Project settings

A tab opened by **Edit > Project Settings**. What is typed is one step to undo, once the field is
left; what the compiler would refuse of the file shows at the top.

| Section | Content |
|---|---|
| Game | start scene, the scenes of the game, the global gamestates |
| Objects | the object of each role of `classes.json`; for a pool (cars, pedestrians, weapons…), its objects with their profile and their weight, and the share of each; "Edit profile" opens a profile (`.vehicle`, `.actor`, `.weapon`) in a tab |
| Texts | add, change, rename (followed in the files, not in C), delete with its uses listed |
| Font | image (import, preview), glyph size, characters |
| Budgets | flash, triangles, vertices, next to the sizes of the last check |
| Classes | read-only: a class needs C code |

Materials and profiles are files (§2), each edited in a tab of its own; a profile says at once what
the compiler would refuse. Spawn, gamestates and light of the start are the scene's
(§4.1).

## 9. Architecture

### 9.1 Crates

| Crate | Role |
|---|---|
| `workflow/formats` | the source file types: reading, per-file checks, **writing**, PGM grids. No compile pass |
| `workflow/compiler` | depends on `formats`; also gives the editor its geometry and diagnostics |
| `workflow/editor` | the application |

The editor uses the files as written (`SceneFile`, `GroupFile`, `ProjectFile`, `Object`,
`Cutscene`, `Gamestate`), which keep the order of the entities; the compiler's `Scene` and
`Project` are derived from them and cannot be written. Named lists (spawns, actors) and free
values (keys, props, gamestate actions) are written in alphabetical order of their keys.

`editor` is added to the workspace `members`, not to `default-members`, so the game build does not
compile it. `-DE_CARGO_FLAGS="--locked --offline"` must keep working.

### 9.2 Editor modules

| Module | Holds | Needs a GPU |
|---|---|---|
| `doc/` | open documents, edits, undo history, references between files, saving | no |
| `geom/` | picking, snapping, prisms, clipping, vertex edits, terrain brushes | no |
| `check/` | checks, compilation in a background thread, running the game | no |
| `view/` | `wgpu` renderers of the four views | yes |
| `tools/` | one file per tool: input to edits | no |
| `ui/` | ImGui windows: shell, browser, dialogs, timeline, gamestate forms | yes |
| `app` | window, events, frame loop | yes |
| `menu_bar` | the system's menu bar, macOS only | no |

Everything that changes data goes through `doc/`, so it can be tested without a window.

### 9.3 Choices

| Topic | Choice |
|---|---|
| Versions | `imgui` 0.12, `imgui-wgpu` 0.28, `wgpu` 29, `imgui-winit-support` 0.13, `winit` 0.30: they work together on macOS. Exact versions pinned in `workflow/editor/Cargo.toml` |
| Rust | 1.92 is installed and above the minimum `wgpu` 29 declares (1.87) |
| Trade-off | `imgui-rs` is the long-established binding, but its last release (May 2024) carries an old Dear ImGui. Its API is kept inside `ui/` and `app`, to limit the cost of a change |
| Native file dialogs | `rfd` 0.18, without blocking the window |
| Rendering | each view draws into a texture shown by ImGui; textured faces with nearest filtering and the scene's sun; fog optional |
| Geometry | the same rules as the compiler (terrain diagonal, side faces, volume faces and texture mapping), shared code rather than a copy |
| Redraw | only on input or change, to leave the CPU idle |
| Undo | snapshots of the edited document; an operation touching several files is one step |
| Validation | the compiler as a library, which collects its errors (`formats/src/errors.rs`) |
| Written files | one canonical layout close to today's (one entity, vertex or face per line). The first save of a hand-written file reformats it |
| Settings | recent projects in the user's configuration directory, nothing in the project |

## 10. Changes needed outside the editor

**Compiler and formats** (Rust, approved with the plan):

| Id | Change | Why | When |
|---|---|---|---|
| R1 | `formats` crate with writing | saving any file | M1 |
| R2 | object files in subfolders | map blocks | M6 |
| R4 | all errors, each with file and position | Problems tab | M9 |
| R5 | cache of textures and font | not done: the city compiles in 0.28 s (dev Mac, release) | - |

**C code** (reported only; each needs the owner's separate approval):

| Id | Change | Without it |
|---|---|---|
| C2 | collision volumes as any convex solid | vertex and clipping on volumes keep upright prisms |
| C3 | horizontal faces honouring their texture coordinates (the renderer takes them from world X/Z) | no shift or rotation on floors and roofs |
| C4 | the player's type as data | it stays edited in C (the pedestrians, cars and weapons are profiles) |

**To measure:** the cost of sloped ground on the Casio ([roadmap](../roadmap.md)) before much
terrain is displaced.

## 11. Tests and the demo content

The compiler's tests and the C tests depend on the exact content of their assets (object names and
count, volume counts, the layout of the test map), and `workflow/test_assets_gen` owns the demo's
terrain grids and textures. They use a frozen copy, `tests/assets/`, so the games of `projects/` are free to edit.
No C file changed for it. A change of the formats, or of what the game's C code expects of the
assets, must be made in both folders.

Tests of the editor:

- **Round trip:** every source file, read then written, compiles to byte-identical `data.c`.
- `doc/`, `geom/` and `tools/` unit tests: each edit, its undo, and the format's invariants.
- **GitHub workflows** build and test the editor on macOS, Windows and Linux. They run once the
  commits are pushed to `origin`, which happens only when the owner asks.
- Each milestone ends with a check by hand on macOS.

## 12. Plan

Each milestone leaves a usable program, builds, passes the tests, and updates this page and
[guide.md](guide.md). The first task of a milestone that several agents share is its contract
(types and signatures); the lots then own disjoint files.

| Milestone | Content | Done when | Parallel lots |
|---|---|---|---|
| M0 Prototype | window, `wgpu` + ImGui, document tabs, four views drawing a grid and a cube, camera; GitHub workflow for the three systems | runs on macOS with the pinned versions; the workflow passes once pushed | no |
| M1 Formats | R1, round-trip test; test assets moved to `tests/assets/` | identical `data.c` after rewriting every asset; all tests pass | formats, test move |
| M2 Shell | open a project, content browser with materials, tabs, undo, save, Problems, Console, texture viewer and Replace | files open, save and validate | doc, ui |
| M3 Map | terrain and objects in the four views, selection, move and rotate, placement, properties dialog, LoadGroups, map properties, Run at a spawn | the test map's content can be edited and played | view, tools, dialogs, run |
| M4 Terrain | displacement, texture painting, new scene | a new map with relief and roads plays | geom, tools |
| M5 Objects | block, clipping, vertex, mesh commands, volumes, texture application, object properties, collisions | `car` and a building can be rebuilt from nothing | geom, tools, ui |
| M6 Map blocks | blocks in a map, grouping, the base of zones, R2 | a building drawn in the map blocks the player | doc, tools |
| M7 Gamestates | the editor of §6 | `story` and its missions can be rebuilt | doc, ui |
| M8 Timelines | cinematics, character animations | `intro` and the `walk` animation can be rebuilt | timeline, views |
| M9 Finish | Project Settings, folders, new projects, R4, Run game, Run from the camera; check by hand on Windows and Linux | a small game can be made without editing a JSON file | settings, diagnostics, platforms |
