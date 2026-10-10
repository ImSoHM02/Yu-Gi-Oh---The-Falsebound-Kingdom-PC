# Mouse support, stage 1 (2026-10-11)

The game knows only the GameCube pad. The mouse is one more source for port 0 and for two things the pad cannot do (an absolute pointer
position, and menus that follow the pointer). Nothing in the game's logic changed: the mouse places the map scene's own pointer, selects
menu items through the same selection indices the D-pad changes, and presses pad buttons at the PAD source, the place the keyboard and a
scripted run use. Test runs inject mouse events inside the game process; nothing here ever touched the real mouse or keyboard.

What a player gets, on the map scene (where most of the game is played): the pointer follows the mouse anywhere on the screen, at 4:3
and in widescreen; a left click is A (select, confirm, order), a right click is B (cancel, back); the wheel zooms the camera; holding the
middle button and moving turns and tilts it; the pointer at the screen's edge scrolls the map. On the title menus the item under the
pointer is selected and a click confirms it. Everywhere else a click is A and a right click is B. It is on by default, the keyboard
and the gamepad keep working beside it (`--no-mouse` or `PORT_MOUSE=0` turns it off), and every part is a setting of the Controls tab.

## Design

```
SDL mouse events -> Aurora's input router -> layer "port.mouse" (priority -1, below aurora.pad (0), far below Dear ImGui (200))
                                              | records position, buttons, wheel, drag; never consumes an event
per game tick (port_loop.c): port_input_begin_frame -> --autoplay -> port_mouse_game_begin_tick -> port_mouse_begin_frame
                                              | the snapshot: click state machine, wheel budget, drag budget
   pad read (HSD_PadRenewStatus -> port_PADRead):     buttons OR-ed in, triggers and C stick added for port 0
   port_mouse_game_hover (before the scene update):   menus with a known layout: selection set to the item under the pointer
   scene update -> fn_80016058 (TARGET_PC hooks):     the map pointer placed at the mouse, the box it lives in
```

* **The device layer** (`port_mouse.cpp`, in the `port_menu` library: C++20, Aurora and SDL only) is an Aurora input layer. The router
  gives the settings menu the mouse first: while Dear ImGui wants it (the pointer is over a menu window) the source is blocked for this
  layer and a held button is cancelled; while the menu is open with the pad paused (`menu.block_input`) the layer is disabled
  (`port_input_set_blocked` calls `port_mouse_set_blocked`); a rebind in progress takes the next mouse button for itself
  (`binding::capture_next`, above everything). So a click on the menu never reaches the game. A mouse button that the Controls table
  binds to a pad slot (`input.key.* = Mouse1`..`Mouse3`) is the PAD layer's: the mouse layer sees that it is bound and adds nothing for
  that button (the `mouse.left/right/middle` mappings are for the others).
* **Clicks are pad presses** because the game has no other way to hear them: `port_PADRead` (the redirected `PADRead` of `controller.c`)
  ORs the mouse's buttons into port 0 after the real read, once per tick. A click is shown to the game for at least one whole tick
  even if the button went down and up between two ticks (a state machine, `port_mouse_button_tick`: a press, a tick of release between
  two presses, a held button stays down).
* **The map pointer** (`MapScene.pointer`, `screen_x/y` in view-space units: x right and y up at 640x480 and focal length 633, a ray
  through that point finds the ground under it) is moved by `fn_80016058` with the main stick. Under `TARGET_PC` that function calls two
  functions of `port_mouse_game.c`: `port_map_pointer_begin` at its start (which box the pointer may live in this tick) and
  `port_map_mouse_pointer` after the stick's movement (the mouse's point, when the mouse is the one moving the pointer). The game's own
  clamp, hover (`fn_800174AC`), camera scroll (`fn_8001C74C` reads the overshoot) and lock-on-a-unit code do the rest. The mouse moves the
  pointer in exactly the situations where the stick does (`pointer_ctx`: the free cursor, and the choice of a destination in the base menu,
  map mode 2 phase 0xB), and not in menus where the pointer stands still.
* **The mapping from the window to the view space** (`port_mouse_map_to_view`, a pure function, tested) follows the display mode
  (`display.md`): 4:3 is the largest centred 4:3 rectangle (a point on a bar clamps to the picture's edge), stretch is the whole window,
  wide is the whole window with x covering -320/a .. 320/a (a = 4/3 * h / w, 0.75 at 16:9): the same Hor+ the projection hook applies
  to the 3D camera, so the ray through the pointer goes through the object drawn under the mouse.
* **Who owns the pointer**: the mouse takes it when it moves (or a button goes down), the stick takes it back when it is pushed. While
  the mouse owns it the pointer's box is the visible screen (below), otherwise the pad's box. The ordering matters for clicks: the
  game places the pointer at the end of the tick and finds the unit under it in the same tick, but reads A at the start of the next
  one, so a click that arrives together with a move is held back one tick (`hold_press`, at most two ticks).
* **The box of the pointer** (`MAP_PTR_X_MAX` and friends in `fn_80016058`): the game kept the pointer inside +-230 by -150..50 (a box in
  the lower middle of the 4:3 screen; touching its edge scrolls the camera). On PC the four limits are variables the port sets before each
  call. The pad's box is the game's own on a 4:3 picture and `230 / a` wide on a wider one, so the stick reaches the same share of the
  wider screen (306.7 at 16:9; before, the pointer could never enter the extra width). The mouse's box is the whole visible screen less an
  edge band of 3 percent of the window; above, the horizon limits it: the ground is found by intersecting the line through the eye and the ray
  point with the ground plane, so a point above the horizon would land behind the camera (the game's own `y <= 50` was the worst case of this for
  its lowest tilt; the port computes the real limit from the camera, with a margin of 1.7 degrees).
* **Edge scrolling uses the game's own mechanism.** When the stick pushes the pointer past its box the game clamps `screen_*` and keeps the
  unclamped point in `prev_*`; the camera follows the ground between the two (at most 25 units a tick). The mouse does the same: its point goes to
  `screen_*`, the clamp pulls it into the box, and `prev_*` is the box edge plus the overshoot times `2 * mouse.edge_pan_speed`. So the speed
  rises from zero at the start of the edge band to about the main stick's full travel at the window's edge, and a mouse resting in the band keeps
  scrolling. `mouse.edge_pan = false` makes the box larger than the screen: nothing scrolls.
* **Wheel and middle drag are the analog triggers and the C stick** (map camera zoom `distance += 0.1 * (R - L)` per tick, turn
  `yaw += 0.002 * C-stick x`, `pitch += 0.0025 * C-stick y`), applied only where the game reads them (`camera_ctx`, the same condition as
  `fn_8001CFEC`'s). The values are chosen after the game's own `PADClamp` (`HSD_PadRenewStatus`): a trigger of 30 + e is e (at most 150, so
  15 distance units a tick) and a C-stick axis of 23 + e is e. A wheel notch is `mouse.zoom_step` distance units (40; the camera runs
  from 100 to 700), spent over several ticks, and the rest is dropped when the map is not in a state that reads it. A drag turns 0.004
  radians per pixel (`mouse.rotate_speed` scales it).
* **Menus that follow the pointer** (`port_mouse_game_hover`, called between the pad read and the scene update): when the pointer moved or a button went
  down since the last tick, the item under it is selected through the index the D-pad changes, with the same cursor sound (`fn_800CA714(0x9006)`).
  A resting pointer never takes the selection back, so keyboard and pad keep working. Layouts are tables in `port_mouse_game.c` (item plates are 200 by 39
  in the game's 640x480 screen units).
* **Cursor visibility** is Aurora's own pointer mode (`PointerMode`): `show`, `auto` (hidden after two idle seconds) or `hide`, always shown while the
  menu is open and in scripted runs.

## Screen by screen

| Screen | Pointer / hover | Left click | Right click | Wheel, middle drag |
|---|---|---|---|---|
| Title: NEW GAME / LOAD GAME, STORY / CHALLENGE, the five-item list, hero select | **hover** selects the item under the pointer (plates, 4 tables) | A: confirm | B: back | |
| Opening movie, the logo, PUSH START | | **START** (and A): these wait for START only, so on the title's first three steps a left click is START (`click_start`) | | |
| Story and event scenes (scene 5): dialogue windows, the world map menu (SAVE and the rest), Team Make Up (scenes 1, 2) | click only (no layout known) | A: next window / confirm | B: back | |
| **Map scene, free cursor** | the pointer follows the mouse anywhere on the screen; the game's hover finds the unit or base under it | A: select, open the base menu, order | B: cancel | zoom, turn, edge scroll |
| Map scene, "Where should the team go?" (base menu) | the pointer follows the mouse (the destination) | A: order | B: back | |
| Map scene, base menu, unit info windows, shops, icon mode | click only: the menu's own selection moves with the D-pad / arrow keys | A | B | |
| Map scene, message windows and pop-ups | | A: next | | |
| Battle: command menu, targets | click only | A | B | |
| Pause (START), disc error screens | | | | |

Hover exists only where a layout is a short table of plates in a fixed place: the title's four menus. The map's menus move their cursor
rectangle by phase (`fn_8001CFEC`, `fn_80017780` and the draw code around `0x8999`: per phase a different grid, sizes and anchors) and in widescreen
each window may be anchored left, centre or right by the HUD rule (`display.md`), so a pointer layout for them needs the anchor of each window; that is
the first thing to do next (the base menu's command list and team grid, the battle command menu, Team Make Up). Until then they take a click for A and a right
click for B and the keyboard or pad moves the selection.

## Settings

All in the Controls tab (`Mouse` section, above the binding table), saved in `yugioh_fk.ini`, live, each overridable by a flag or `PORT_*`.

| Key | Values | Default |
|---|---|---|
| `mouse.enabled` | bool (`--no-mouse`, `PORT_MOUSE=0`) | on |
| `mouse.cursor` | `show`, `auto`, `hide`: the system pointer over the game | show |
| `mouse.left`, `mouse.right`, `mouse.middle` | `none a b x y z l r start`: the pad button a click presses | a, b, none |
| `mouse.hover_select` | menus select the item under the pointer | on |
| `mouse.edge_pan`, `mouse.edge_pan_speed` | scroll the map at the screen edge; 0.25 to 3, 1 is about the stick's full travel | on, 1.0 |
| `mouse.wheel_zoom`, `mouse.zoom_step` | the wheel zooms the map; 10 to 120 distance units per notch | on, 40 |
| `mouse.drag_rotate`, `mouse.rotate_speed` | the middle drag turns the camera; 0.25 to 3 | on, 1.0 |

A mouse button can also be bound to any pad slot in the Controls table (Aurora's `binding::capture_next` already took mouse buttons; the
cell says "Mouse 1" for the left, "Mouse 2" for the middle, "Mouse 3" for the right button); that binding is the PAD layer's and replaces
the mapping above for that button. "Reset controls to defaults" resets the mouse settings too.

## Tools

* `PORT_TRACE_MOUSE=1` (Developer tab): buttons, the wheel, the pad values each tick, the pointer's placement and the menu item the pointer selects.
* `--input-script`: `MX=<0..1000>`, `MY=<0..1000>` (the pointer, in thousandths of the window, both required), `M1`, `M2`, `M3` (left, middle, right,
  down for the hold), `MW=<n>` (wheel notches, positive zooms in): `"120:MX=500+MY=500+M1/2,200:MW=2"`.
* `--autoplay` lines: `MOUSE <x> <y>` (the view space), `MOUSEPM <x> <y>` (thousandths of the window), `MBTN <1|2|3> <0|1>`, `WHEEL <notches>`; the state line
  gained `pscr` (the pointer on the screen), `cam` (yaw, pitch, distance), `us0`, `us1`, `ns` (units and bases on the screen) and `title`.
  `port/tools/autoplay.py` has `mouse`, `mouse_pm`, `mbtn`, `click`, `wheel`.
* `port/tools/mouse_flows.py map | menus | order | capture [--aspect wide --window 1600x900]`: the flows below; `[check] PASS/FAIL` lines. (`capture`: with the settings menu open, an
  injected click does not reach the game's pad; after it closes it does.)
* These events go through Aurora's router from a synthetic mouse source (`create_source`, `inject`): the same layers, the same capture rules as a
  real mouse. A scripted or `--autoplay` run is **hermetic**: real mouse events are ignored (a person moving the mouse over a test window cannot change
  what the run does), only injected ones count, and the system pointer stays visible.

## Verification (2026-10-11)

* `--selftest`: 696 checks, 0 failures (108 new, 588 before, `port_selftest_mouse.c`): the window-to-view mapping at 4:3, wide and stretch at eleven window shapes (corners,
  bars, taller than 4:3, 21:9, round trips on a grid), the pointer boxes (pad and mouse, with the horizon), the click state machine (a click shorter than a tick, held,
  two clicks in a tick, the gate), injected events reaching the pad (A, B, a remapped button, the middle button, disabled, a button bound in the table, wheel and drag
  as trigger and C stick values after `PADClamp`, nothing outside the map), what the menu captures (a forced `WantCaptureMouse`: the held click is cancelled, clicks, wheel
  and moves never arrive; the pad-paused menu; a rebind taking a real SDL mouse button and the PAD layer pressing the bound one), hermetic runs ignoring real SDL events,
  the pointer mode, the map pointer's placement (view to ground box, edge overshoot, horizon, the stick taking it back), the script items, and the settings (file round trip,
  `--no-mouse` as an override that is never written).
* `mouse_flows.py map` (4:3 and `--aspect wide --window 1600x900`): the pointer follows the mouse to five points and to a corner outside the stick's box (and to x = +-400 at 16:9), the stick
  still stops at its box (230, -150..50; 306.7 wide), the castle under the pointer is the hover and a click opens the base menu, a right click closes it, the wheel zooms 40
  units a notch and stops at 100 and 700, a middle drag turns and tilts the camera, the pointer at the right edge scrolls the ground about 2,000 units in three seconds (the camera's cap is 25 units a tick; it stops at the map's border) and rests
  when it is back in the middle. `order`: castle (A), TEAM COMMAND (A), team (A), a ground point chosen with the mouse (A: the order is exactly the ground under the pointer),
  two right clicks (the menu closes and the team marches out of the castle), the marching unit hovered and clicked (A: move), a new point (A: it is redirected there).
  `menus`: the title's menus and the hero select by hover and click, B back. Screenshots in `%LOCALAPPDATA%/Temp/ps/reference/mouse_review/` (game content, not committed).
* No change without the mouse: the idle title and the seeded battle demo (`PORT_SEED=1`, paced 30 Hz, 4:3, 1280x960) at frames 300, 1800 and 1900 are **pixel-identical** to a build of
  `c8bc0cba` (main before this task). `playability_flows.py win` (muted): mission 1 won, gold 2,873, the mission 2 map with six bases, same as before.

## Decomp edits (two, both under `#ifdef TARGET_PC`, the GameCube branch unchanged)

1. `src/game/unit_800060C8.c`, `fn_80016058` (map pointer): the eight literals `230.0f` / `-230.0f` / `50.0f` / `-150.0f` of its clamps are the macros `MAP_PTR_X_MAX`,
   `MAP_PTR_X_MIN`, `MAP_PTR_Y_MAX`, `MAP_PTR_Y_MIN` (on the GameCube they expand to the same literals, on PC to four `f32` variables of `port_mouse_game.c`), a call of
   `port_map_pointer_begin()` at the start and a block after the stick's movement that lets `port_map_mouse_pointer()` place the pointer and unlock it from a unit exactly as the
   stick does. Declarations are in the file under `TARGET_PC`.
2. `src/game/unit_800CCF1C.c`: `static TitleState lbl_801D108C` is not static on PC (the hover tables write its selection indices).

Gate for both: `build/GYFEA4/src/game/unit_800060C8.o` and `unit_800CCF1C.o` are **byte-identical** with and without the edits (compiled with the project's CodeWarrior; both
units are not linked yet, so the DOL hash alone would not have shown a change), `rm -f build/GYFEA4/ok; python configure.py && ninja -j4` prints `build/GYFEA4/main.dol: OK` and
`233 files OK`.

## What a person should check with a real mouse

* The feel: edge scrolling speed and the width of the band at a real window size and in fullscreen, wheel notch size (a free-spinning wheel sends many events), middle-drag
  sensitivity, and whether the hovered item follows quickly enough at 30 ticks a second (the pointer is placed once per tick).
* The system pointer over the game (`mouse.cursor`: show, auto, hide), and that it is always back over the settings menu (F1).
* The settings menu with the mouse (already unverified in `settings-menu.md`: ImGui's own backend), a click on its window not reaching the game, and a right click inside it.
* High-DPI displays and a mouse that leaves the window while scrolling the map (the pointer stops being "present" when it leaves; the edge scroll stops).
* A touchpad's two-finger scroll as the wheel, and mice with side buttons (buttons 4 and 5 are not used).
* Click-and-hold behaviour: a held left button is A held (the game reads A as a press edge in nearly every place).

## Not done (stage 2)

* Hover in the map's menus (base menu command list, team grid, unit info, shops), the battle command menu, Team Make Up, the hub's menu. They need the per-phase
  rectangles and, in widescreen, the anchor each window got (a table from `display.md`'s HUD rule keyed by what the draw code calls); the title tables show the shape.
* Mouse in the battle scene (target selection by clicking a monster), drag panning (grab the ground), and a context menu on right click.
* Mouse buttons 4 and 5, and a cursor drawn by the game instead of the system pointer.
