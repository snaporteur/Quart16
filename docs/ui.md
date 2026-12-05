# User interface

Title screens, menus, weapon selection, HUD: **panels**, declared in `<name>.ui.json` files and
edited in the editor ([editor §7.1](editor.md#71-panels)). The format is in
[formats §11](formats.md#11-panels); the API is `src/engine/ui/e_ui.h`.

## The ideas

- A panel is a **menu** or an **overlay**.

| | Menu | Overlay |
|---|---|---|
| Buttons of the calculator | taken: arrows, A presses, B cancels | never read |
| Focus | one of its buttons | none, and no buttons |
| Several at once | a stack of `E_UI_MAX_MENUS` (4), the last one reacts | all, drawn by `order` |
| The game | stands still, unless `"pause": false` | goes on |
| Background | `none`, `dim` or `opaque` (the world is not drawn) | none |

- A panel and each of its buttons is an **entity** of the logic, in no scene: `ui/title`,
  `ui/title/play`. Gamestates and outputs show, hide and listen to them with the messages they use
  for everything else. The engine has no word for a title or an inventory.
- What a panel shows of the game is a **value** (`ui_values` of `classes.json`), a 32-bit number the C
  code gives every frame with `e_ui_set`. A text writes it, a bar draws it, `visible` tests it.

| Class | Inputs | Outputs |
|---|---|---|
| `ui_panel` | `Show` (a text, optional), `Hide` | `OnShow`, `OnHide`, `OnCancel` (B, menus) |
| `ui_button` | `Press` | `OnPressed`, `OnFocus` |

`Enable` and `Disable` work on both: a disabled panel is not shown, a disabled button is dim and the
focus skips it. `OnCancel` closes nothing by itself: send `Hide` to `!self` from it.

## A screen, step by step

1. In the editor, New > UI panel, Menu. Draw the widgets; name the buttons.
2. In a gamestate, `{ "send": "ui/title", "input": "Show" }` in `enter`, `Hide` in `exit`, and a rule
   on `ui/title/play.OnPressed`.
3. Nothing in C, unless it shows a number the game does not give yet: `ui_values`, then `e_ui_set`
   in `g_hud_values` (`src/game/g_hud.c`).

## Subtitles while the game goes on

`Show` may carry a text, written in the gamestate itself ([formats §9.2](formats.md#92-outputs)):
the panel's `{@}` writes it. A `Show` to a panel already shown changes only its text, so one overlay
says one line after the other:

1. New > UI panel, Overlay; a `text` widget `{@}` (with a `color`, it gets a box behind it). Name it,
   say, `subtitles`.
2. In the gamestate:

```json
"enter": [
  { "send": "ui/subtitles", "input": "Show", "param": "Tony : rejoins-moi au port." },
  { "send": "ui/subtitles", "input": "Show", "param": "Et prends une voiture rapide.", "delay": 4 },
  { "send": "ui/subtitles", "input": "Hide", "delay": 8 } ]
```

The game goes on under an overlay: the player drives while the lines show. Leaving the state cancels
the delayed messages, not a line on screen: hide it in `exit`. A line is cut into at most 2 lines
as wide as a cutscene's subtitle; `"@<name>"` takes a text of the project. The panel's text is kept
in a saved game.

## The demo

The project starts in the scene `title`, which is empty. Its gamestate `main` shows `ui/title`; "play"
runs `story`, which changes scene (`point_changescene`), plays the intro (`point_cutscene`) and stays
in the city. A run that starts in another scene (Run map, tests, TinyBench) has no title and no intro.
`ui/hud` is an overlay shown from the start; `ui/weapons` opens with SELECT and sends `SelectWeapon`
(the number of a weapon in its pool, 0 bare hands) or `ToggleFarView` (the 52 m view) to the player.
It lists the pool `weapon` with one button per slot: `{@weapon_name_<k>} {weapon_ammo_<k>}`, shown
while the player holds rounds of weapon k (8 slots, `G_MAX_WEAPONS`); a new weapon needs no edit.
The HUD writes the weapon in hand with `{@weapon_name} {ammo}`. The weapon menu's "Sauver" sends
`SaveGame`; the title's "Continuer", shown while the ui value `save` is 1, sends `LoadGame`: the
loaded game has no menu open ([logic](logic.md#saving)). The stars of the HUD show the ui value `wanted`. Respawn is still C (`game.c`).

## A frame

`e_ui_update` comes first: with a menu, the buttons go to it and are removed from the input; without
one, a panel whose `open` was pressed is shown. A button held when the menu goes stays removed until
it is released. When it returns 1 the game calls `e_logic_update` with `dt = 0`: messages are
delivered, delays, timers and `after` rules stand still, as in a cutscene. `e_ui_draw` comes last:
overlays, then the stack from its last opaque menu. The demo draws no panel during a cutscene.

The module is allocated by `e_logic_init` when `e_ui_classes` is among the sets and the data has
panels. It allocates nothing afterwards and searches nothing: the compiler finds the neighbour of
each button in each direction, and turns the values of the texts into codes.

## Limits and costs

32 panels, 64 widgets and 62 queued elements in a panel, 32 values, 4 menus at once
(`core/e_config.h`, checked by the compiler). An image is at most 320×222 pixels, in 255 colours of
its own: a full screen takes 71.6 KB of flash.

RAM, all in the engine heap: 2D layer 1 280 B (736 more than before the panels), `e_ui` about 224 B
(64 of them the text of each panel),
and the logic module (about 2.9 KB), which a game with panels needs. On the N0120 emulator (2026-12-01),
a full-screen `dim` costs 1.85 ms a frame (20.22 to 22.07 ms); the opaque title takes 10.1 ms.
Neither was measured on the Casio.

No animation, scrolling list, text entry or second font. Renaming a panel or a button in the editor
is followed in every file, not in C.
