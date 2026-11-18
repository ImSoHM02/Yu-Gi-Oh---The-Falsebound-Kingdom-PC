# Mouse support (stages 1 to 3, 2026-10-11 to 2026-10-14)

**EXPERIMENTAL, off by default (user decision 2026-10-11).** Turn it on in the Controls tab ("Mouse (experimental)"), or for one run with
`--mouse` / `PORT_MOUSE=1`. Not every screen follows the mouse yet ("Not done" below). Mouse buttons bound in the Controls table work even with it off.

Stage 1 is the device and the map scene; **stage 2 makes every menu, list, grid and selection follow the mouse, battles included** (the sections "Screen by screen", "Stage 2: how it works" and "Stage 2: the inventory", and the stage 2 parts of Verification, Decomp edits and Not done). **Stage 3 (2026-10-14) closes what stage 2 left: the map's unit list and its status window, the battle camera, the pause screen, the two side buttons, the card menu's L and R, and an inventory pass over every screen of the game** (section "Stage 3", with its own Verification and Not done). Story mission 1 and a whole challenge game are now played from the title to the results with the mouse alone (`mouse_flows.py mission1`, `challenge`). The stage 1 and 2 text follows unchanged where it still holds.

The game knows only the GameCube pad. The mouse is one more source for port 0 and for two things the pad cannot do (an absolute pointer
position, and menus that follow the pointer). Nothing in the game's logic changed: the mouse places the map scene's own pointer, selects
menu items through the same selection indices the D-pad changes, and presses pad buttons at the PAD source, the place the keyboard and a
scripted run use. Test runs inject mouse events inside the game process; nothing here ever touched the real mouse or keyboard.

What a player gets, on the map scene (where most of the game is played): the pointer follows the mouse anywhere on the screen, at 4:3
and in widescreen; a left click is A (select, confirm, order), a right click is B (cancel, back); the wheel zooms the camera; holding the
middle button and moving turns and tilts it; the pointer at the screen's edge scrolls the map. On the title menus the item under the
pointer is selected and a click confirms it. Everywhere else a click is A and a right click is B. It is experimental and off by default (`--mouse` or `PORT_MOUSE=1` turns it on for a run, `--no-mouse` or `PORT_MOUSE=0` off); the keyboard
and the gamepad keep working beside it, and every part is a setting of the Controls tab.

## Design

```
SDL mouse events -> Aurora's input router -> layer "port.mouse" (priority -1, below aurora.pad (0), far below Dear ImGui (200))
                                              | records position, buttons, wheel, drag; never consumes an event
per game tick (port_loop.c): port_input_begin_frame -> --autoplay -> port_mouse_game_begin_tick -> port_mouse_begin_frame
                                              | the snapshot: click state machine, wheel budget, drag budget
   pad read (HSD_PadRenewStatus -> port_PADRead):     buttons OR-ed in, triggers and C stick added for port 0
   port_mouse_game_hover (before the scene update):   menus with a known layout: selection set to the item under the pointer
   scene update -> map_pointer_update (TARGET_PC hooks):     the map pointer placed at the mouse, the box it lives in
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
  through that point finds the ground under it) is moved by `map_pointer_update` with the main stick. Under `TARGET_PC` that function calls two
  functions of `port_mouse_game.c`: `port_map_pointer_begin` at its start (which box the pointer may live in this tick) and
  `port_map_mouse_pointer` after the stick's movement (the mouse's point, when the mouse is the one moving the pointer). The game's own
  clamp, hover (`map_hover_update`), camera scroll (`map_cam_update` reads the overshoot) and lock-on-a-unit code do the rest. The mouse moves the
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
* **The box of the pointer** (`MAP_PTR_X_MAX` and friends in `map_pointer_update`): the game kept the pointer inside +-230 by -150..50 (a box in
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
  `map_input`'s). The values are chosen after the clamp the game's pad goes through (Aurora's `PADClamp`; "The pad values the game reads", below):
  a trigger of 30 + e is e (at most 150, so 15 distance units a tick) and a C-stick axis comes out as e from a raw 15 + ceil(e * 112 / 59), at most
  59 (stage 1 assumed 23 + e, which turned the camera at about 62 percent of the documented speed; corrected in stage 3 and checked by
  `mouse_flows.py map`). A wheel notch is `mouse.zoom_step` distance units (40; the camera runs
  from 100 to 700), spent over several ticks, and the rest is dropped when the map is not in a state that reads it. A drag turns 0.004
  radians per pixel (`mouse.rotate_speed` scales it).
* **Menus that follow the pointer** (`port_mouse_game_hover`, called between the pad read and the scene update): when the pointer moved or a button went
  down since the last tick, the item under it is selected through the index the D-pad changes, with the same cursor sound (`snd_play(0x9006)`).
  A resting pointer never takes the selection back, so keyboard and pad keep working. Layouts are tables in `port_mouse_game.c` (item plates are 200 by 39
  in the game's 640x480 screen units).
* **Cursor visibility** is Aurora's own pointer mode (`PointerMode`): `show`, `auto` (hidden after two idle seconds) or `hide`, always shown while the
  menu is open and in scripted runs.

## Screen by screen

What each screen does with the mouse now (stage 2 added every row below the title). "Hover" = the item under the pointer is selected the way the D-pad
selects it (same index, same cursor sound); "click" = a left click; a right click is B everywhere. On a screen with an item layout a click on **no item
and no button prompt does nothing** (an accidental click must not confirm whatever is selected); on a screen without one a click is A. The stage 2
inventory (state, positions, what a change triggers) follows this table.

| Screen | Hover | Left click | Wheel, middle |
|---|---|---|---|
| Title: NEW GAME / LOAD GAME, STORY / CHALLENGE, level list, hero select | selects the plate | A | |
| Opening movie, logo, PUSH START | | START (and A) | |
| Story and event scenes (scene 5): dialogue windows | | A: next window | |
| **Hub: the world map's menu** (A ASSEMBLE TEAM, Y CONFIG, Z SAVE, START START BATTLE) | | the plate presses its button; a click on the map does nothing | middle click = Y |
| **Hub: CONFIG window** | the row under the pointer | MONO / STEREO and ON / OFF set their value; a click or drag on a volume bar sets the volume; the A (ENTER) and B (CANCEL) plates | |
| **Card dialogs** (save / load YES and NO) | the label under the pointer (cursor sound) | A on the chosen label | |
| **Card menu, Marshal Select** (scenes 1 and 2, mode 0) | the marshal tile | A: opens his formation; the START prompt (challenge) and the others are clicks | |
| **Card menu, formation** (mode 3, unit view mode 1) | the slot tile | A: the monster grid | |
| **Card menu, monster grid** (mode 4) | the cell (the scroll follows the wheel) | A: puts the monster in the slot; the scroll bar scrolls and does not pick; **the L and R icons of the header press L and R, a sort key's icon selects that key** | wheel: one row a notch (also over the header) |
| **Card menu, unit and formation views** (modes 1, 2, 3, 5) | (as before) | **the orange arrows at the ends of the row of monster tiles are L and R: they turn the detail window's page** | |
| **Card menu, skills and traits** (modes 2, 5, 6, 7) | the row | A | wheel scrolls the skill card list; its scroll bar drags |
| Card menu, challenge results and ranking (modes 8 to 12) | | A turns the page | |
| **Battle: command menu** (phase 5), skill list (8) | | the button prompt under the pointer presses its button (ATTACK is A ...) | **wheel zooms the camera, a middle drag steps the viewpoint (the D-pad)** |
| **Battle: target selection** (phases 0x15, 0x16) | | a click on a monster's marker presses A, Y or X (its slot); a click elsewhere does nothing | **a sideways middle drag steps the view** |
| Battle: result pages and the rest | | A | |
| Map scene, free cursor | the pointer follows the mouse; the game's hover finds the unit or base under it | A: select, open the base menu, order; the **Z plate (ICON MODE) is a click** | wheel zoom, middle drag turns the camera, **middle click = Y: the info of the unit under the pointer** |
| Map scene, "Where should the team go?" (destination) | the pointer follows the mouse | A: order | |
| **Map: base menu** (mode 2, phase 0) | the command | A: TEAM COMMAND and the rest | |
| **Map: team list** (phases 0xA, 0x1E, 0x32) and the unit's three monsters (0x1F, 0x33) | the unit or monster | A | |
| **Map: shop and facility rows** (phases 0x20, 0x28), the two choices of phase 0x14 | the row or tile | A | |
| **Map: unit info window** (phase 0xB the three monsters, 0xC / 0x15 / 0x16 the three skill rows, 0xD) | the monster or skill row | A | |
| **Map: button plates** (A ATTACK, B RETURN ...: the rows of the map's button panel) | | the plate presses its button (not the A and Y plates where the mouse is the map's pointer) | |
| Map: message windows and pop-ups, confirmation windows | | A | |
| **Map: unit list** (Z, "ICON MODE", mode 1: the three tabs P, E, C and the rows of the tab) | the tab (selects the side) or the row (selects the unit) | a row is A (move the unit, or send the queue to the unit or base); a tab only selects; the plates work | middle click = Y (status window); **right click leaves the list (Z)**; X1 = X queues a unit |
| **Map: unit list, status window** (phases 0xA and 0xB) | the list stays live; in 0xB the unit's three monster tiles | a click presses nothing there (the plates work) | right click = B (back one step) |
| **Pause** (START on the map) | | **a click anywhere is START** | X2 = START pauses and resumes |
| Disc error screens | | none (the screen has no input; the PC port's drive never reports an error) | |

## Stage 2: how it works

`src/port_mouse_ui.c` (new), called once per tick from `port_mouse_game_begin_tick` before the game reads the pad:

1. **The prompts of the last drawn frame are taken** (`port_mouse_ui_begin_tick`): the dialog text blocks (`ui_text_block_draw`: the card menu's and the battle's
   button rows) and the battle's target markers (`battle_draw_hud`) report what they laid out through two hooks under `#ifdef TARGET_PC`
   (`port_text_prompt_note`, `port_battle_marker_note`). The map's and the hub's own button plates are read from their `HudPanel` rows (the same layout).
2. **The screen's table is asked what the pointer is on** (`port_mouse_ui_resolve`): per scene a function builds the item rectangles of the current mode and
   phase (screen units, 640 by 480, y down), puts the pointer into the screen units of the window it is over, and returns a `PortUiResult`:
   `known` (the screen has a layout), `suppress` (the click does nothing), `click_bits` (the click presses these buttons instead of A: a prompt, a marker, a plate),
   `hold` (the game is busy: a page is sliding, the selection cursor is travelling; a new press waits for at most 30 ticks, because the pad would be ignored).
3. **The selection is moved** when the pointer moved, was clicked or the wheel turned since the last tick (a resting pointer never takes the selection
   back from the keyboard or the pad): by writing the index the D-pad changes, plus exactly what the D-pad handler does besides (checked per screen
   against the decomp: the cursor sound `0x9006`; in the map's menus `FRAME_SNAP` of the cursor frame and the input guard `MapScene.input_guard`, which the HUD
   lowers when the cursor has arrived; nothing else depended on the index in the card menu, the hub's options and the card dialogs). Items the D-pad
   cannot reach are not selected either (an empty marshal tile, a team slot past the garrison, a shelf without a skill).
4. **A click means what it meant when the button went down** (`g_latch_*` in `port_mouse_game.c`): the second tick of a held click does not turn into
   another button when the screen changes under it (a click on the hub's CONFIG plate opens the options window, whose A plate is in the same place; found by the first test).
5. **Anchors in widescreen**: the card menu, the hub and the story scenes are composed 4:3 pictures (always in the middle); in the map and the battle each
   window may be anchored left, centre or right by the HUD rule (`display.md`). `port_display_hud_anchor_at` (new, `port_display_gx.c`) answers which anchor the
   last drawn frame gave to the window that covers a box; the pointer is placed in that window's screen units by `port_ui_anchor_shift` (0, or -/+ (320/a - 320) at the
   screen edge). The autoplay state line reports each prompt's and marker's anchor so that the flows click where the window really is.
6. **Wheel and scroll bars**: `port_mouse_take_menu_wheel` (whole notches, separate from the map's zoom budget). The monster grid scrolls one row a notch
   and its scroll bar (x 29 to 283, y 440) is dragged like a slider; the skill list the same.
7. **Middle button**: `mouse.middle` is Y by default (it was none). In a menu it is pressed at once; on the map, where holding the middle button and moving
   turns the camera, a click that did not move (under 6 window units) presses Y when it is released, and a press that moved is the drag.

## Stage 2: the inventory

Positions are screen units (640 by 480, y down), taken from the draw code (the rectangles of the animated selection cursor, `ui_box_queue_now` / `HudFrame.j*`, and the
layout arithmetic around them). "Triggers" is what changing the selection does in the original beyond moving the cursor; the mouse does the same.

| Screen / mode | State and its owner | Where the items are | What a selection change triggers | Mouse |
|---|---|---|---|---|
| Card menu mode 0, marshals (`cmenu_update`, `card_menu.c`) | `CardMenu.cur` 0..9, tiles valid when `marshal_is_unlocked(side, i)` and a formation | (304 + 72 (i / 5), 184 + 56 (i % 5)) 72 by 56 | sound 0x9006 (the preview and the stats are drawn from `cur` each frame) | hover, A, prompts |
| mode 3 and 1, formation / unit view | `sel` 0..2 (slot = `cmenu_slot_order[sel]`) | (29 + 87 sel, 346) 80 by 80 | sound | hover, A |
| mode 4, monster grid | `grid_col` column, `grid_row` row, `grid_top` first row (0..0x37 retail; 16-bit on the PC, up to `card_grid_last()` with new monsters, written as such since JUMPLAYER) | (29 + 87 c, 120 + 80 r) 80 by 80; scroll bar (25, 432) 262 by 28 | sound | hover, wheel, bar drag, A |
| mode 2, 5, traits and skills of a monster | `skill_slot` 0..2 | (22, 254 + 28 r) 268 by 32 | sound | hover |
| mode 6, the slot's skills | `skill_slot` | (317, 141 + 27 r) 254 by 27 | sound | hover, A |
| mode 7, skill card list | `skill_row` row 0..14, `skill_top` first | (29, 29 + 27 r) 254 by 27; bar as above | sound | hover, wheel, bar, A |
| modes 8..12 | automatic, then A / B | | | click = A |
| Card menu prompts (`cmenu_build_text_page`, `ui_text_block_draw`) | `cmenu_rows[mode]`, four rows | (464 - indent, 336 + 32 row), 12 per glyph + 56 | pressing the button | click = the row's button |
| Hub world map (`hub_update_menu`) | buttons only | A (424, 228) 204 by 34, Y (424, 258), Z (424, 288), START (424, 355) | the button | click = the button |
| Hub CONFIG (`hub_update_menu`, `hub_draw_options`) | `opt_row` 0..3, `opt_stereo`, `opt_swap_off`, volumes through `snd_set_vol_b` / `snd_set_vol_a` | window (110, 78) 300 by 325; bars (135, 201) and (135, 276) 250 by 28 | sound; the setters of the D-pad | hover, click, drag; plates A (424, 260), B (424, 323) |
| Card dialogs (`save_msg_draw`, `save.c`) | `SaveCtx.choice` 1 left, -1 right | labels at 198 - half_w and 466 + half_w, y 252 + half_h | sound 0x9006 | hover, A |
| Map free cursor (`map_input`) | the pointer in `MapScene.pointer` (stage 1) | | | A, B, wheel, drag, middle click Y, Z plate |
| Map base menu, mode 2 phase 0 | `menu_kind` 0..4 | (win_x + 8, win_y + 8 + 28 k) 120 by 28 | sound, `FRAME_SNAP(cursor)`, `input_guard++` | hover, A |
| phases 0xA 0x1E 0x32 | `menu_slot` 0..7, count `garrison_count` | (list_x + 64 (i % 4) + 15, list_y + 98 + 48 (i / 4)) 60 by 44 | same | hover, A |
| phases 0x14, 0x1F, 0x33 | `menu_item` (2) or `menu_mon` (3) | (list_x + 87 i + 15, list_y + list_h - 116) 76 by 76 | same | hover, A |
| phase 0x14 (the build window, EQUIPMENT), stage 3 | `menu_slot` 0..6: the facility shown; `menu_item`: the slot it is built in (the tiles above) | the arrows above and below the picture (win_x + 40, win_y + 33) and (win_x + 40, win_y + 143), 32 by 16 | sound, `FRAME_SNAP(cursor)`, `unk8++`, `menu_slot` wraps | **wheel (a facility a notch), the arrows press the D-pad's up and down** |
| phase 0x20, 0x28 | `menu_item` 0..2 | list rows (list_x + 8, list_y + 214 + 28 i) 264 by 28; shop (win_x + 8, win_y + 69 + 28 i) 304 by 28 | same | hover, A (**reached in a game run in stage 3**: REPLENISH, HEALING, EQUIPMENT and TRADER all walked) |
| Map unit info (mode 0, phases 0xB..0x16) | `tip_mon`, `tip_skill`, `info_mon` | monsters (info_x + 87 i + 15, info_y + 334) 76 by 76; skills (info_x + 8, info_y + 242 + 28 i) 264 by 28 | sound, `FRAME_SNAP(info_cursor)`, `unk8++` | hover, A |
| Map button plates (`map_menu_panel_set_row`, `map_draw_menu_panels`) | `map_menu_panels[map_menu_panel_cur]`: x 426, y 244, six rows | (x, y + 32 row), 12 per glyph + 56 | the button | click |
| Map unit list (Z, mode 1), "icon mode" | `sel_side`, `sel_unit`, the queue | tabs (378 + 48 i, 72) 48 by 48; rows (302, 80 + 48 i) 64 by 48; `sel_step` is 0 while it slides in | sound; left and right reset `sel_unit` | **stage 3: hover, A on a row, right click = Z** (below) |
| Map phases 0x16 0x1D 0x21 0x27 0x29 0x31 0x34 0x3B (confirmations) | A / B | | | click = A |
| Battle command menu (`battle_turn_step`, phase 5; skills 8; results 0x7D, 0x7E) | the buttons, not a selection | prompts at (464, 128 + 32 row) | the button | click = the row's button |
| Battle target selection (phases 0x13..0x16) | `phase_scratch` mask; A, Y, X pick slot 0, 1, 2 of the side; the D-pad moves the camera | the marker of each pickable monster, 64 by 64 at the projected point (hit radius 56) | the pick | click on the marker presses the slot's button |
| Battle camera (`battle_cam_cursor_step`, `battle_cam_push_out_cur`) | D-pad and stick | | | **stage 3: wheel and middle drag** (below) |
| Battle info (Y; phases 0x7D, 0x7E) | `phase_arg` the monster tile, `info_row` the row, `phase_mode` the page | tiles (29 + 87 i, 346) 80 by 80; rows (22, 254 + 28 i) 268 by 32; page arrows (4, 370) and (282, 370), 26 by 28 | sound | **stage 3: hover, a tile click is A (CHECK), the arrows are L and R, the prompts work** |

**Why prompts and markers instead of selection indices in the battle**: the battle has no cursor to move. The command menu reads the buttons directly
(`pressed & entry.mask`) and a target is picked by the button of its slot, so the equivalent of the arrow keys' effect is the button itself.

## Stage 3 (2026-10-14)

Stage 2's "Not done" list, the inventory pass and what the pass found. The approach is unchanged (rectangle tables in 640x480 units placed through the HUD's anchors,
hover writes the index the D-pad changes with its side effects, a click keeps its press-time meaning); what is new is below. **No decomp file was touched.**

### The map's unit list (Z, "ICON MODE", map mode 1)

`ui_map_list` in `port_mouse_ui.c`. The panel is three tabs, P (the player's units), E (the enemy's) and C (the bases), at (378 + 48 i, 72) 48 by 48, and the rows of the
tab at (302, 80 + 48 i) 64 by 48, where 48 is `MapScene.sel_step` (0 while the rows slide in, with `input_guard` raised; the click waits). Hover over a tab selects the side
(`sel_unit` = 0, sound 0x9006, exactly what left and right do), over a row selects the unit (up and down); only rows that exist are targets (the player has two units,
the enemy two, the bases four in mission 2). **A click on a row is A** (phase 0 and 1: move this unit, which asks for a destination in phase 2; phase 2: send the
queue to this unit or base), **a click on a tab only selects it** (A on the player's tab would start a move), a click on nothing does nothing, and the plates at the
right work as everywhere (A MOVE, Y ? MARSHALL, R FOCUS, Z 3D MODE, B CANCEL). The status window of Y (phase 0xA) leaves the list live and A does nothing there, so a click
on a row only selects; in phase 0xB (the monsters of the unit) the list is frozen as the D-pad's is and the three monster tiles (stat_x + 87 i + 15, stat_y + stat_prog - 116)
76 by 76 follow the pointer (`stat_mon`). **The list's "back" is Z, not B** (B does nothing in phase 0 and 1), so a right click in phase 0 and 1 presses Z
(`PortUiResult.right_bits`, latched when the button goes down like the left click's meaning); in phase 2 and in the status window B is B. The middle click is Y and X1 is X
(queues a unit, phase 1: the way to send several units together).

### The pause screen, the side buttons and the right click

The pause screen (START on the map: `decomp/src/game/main.c`, `pause_overlay_draw`) reads nothing but START, so **a left click anywhere on it is START** (`port_mouse_ui_resolve`
answers `click_bits = START` while `sys_paused_get()` says paused). To pause with the mouse alone, `mouse.x2` (SDL's second side button, "Mouse 5" in the Controls table) is
START by default, and `mouse.x1` is X. They are buttons 4 and 5 of the device layer (`PortMouseButtonState btn[5]`), bindable in the Controls table as `Mouse4` and
`Mouse5` (the PAD layer's, and then this layer steps aside, as for the other three); the script items `M4` and `M5` and the autoplay `MBTN 4|5` inject them. A scripted
`START` still pauses. The disc error screen has no input at all (and the PC drive never reports an error), so there is nothing to click there.

### The battle camera

`battle_camera_ctx` in `port_mouse_game.c` and the overlay in `port_mouse.cpp`. In the command menu and the skill list (phases 5 and 8, `battle_turn_step`) the D-pad steps a viewpoint
through a grid of 10 by 3 (`BattleState.cam_pos_idx[0..1]`, the cells an arena allows are `ArenaDef.cursor_mask`) and the main stick's Y changes the depth at that viewpoint by
`4 * stick / 72` a tick (`battle_cam_push_out_cur`, within the arena's `cam_min` and `cam_max` and never so close that a monster leaves the view). While a target is chosen (0x15, 0x16)
left and right step the groups of pickable monsters. The mouse: **the wheel is the stick** (a notch is 24 depth units, at most 4 a tick, so six ticks; the overlay is added to
port 0's main stick Y, `port_mouse_pad_overlay` gained the two stick arguments), **a middle drag is the D-pad** (a drag of a twentieth of the window's width, at least 32 pixels,
is one step in the direction of the drag, the longer axis first, a tick of release between two presses so that each is an edge, the tail of a fast drag cut at two steps;
vertical steps only in the command menu, horizontal ones also while a target is chosen). A middle click that did not move is still Y (INFO), pressed when the button is released
(the same deferral as the map's drag). `mouse.battle_camera` turns all of it off. In a run the first notch took the camera from depth 160 to 140 (the arena's limit) and the
drag stepped the viewpoint (2, 1) to (1, 1) and (1, 0); the target choice's sideways drag moved the target group.

The battle's INFO (Y in the command menu: phases 0x7D and 0x7E, the Team Make Up detail window over the battle) follows the pointer: the three monster tiles (the card menu's slot
tiles, `phase_arg`), the rows of the check page (the card menu's trait rows, `info_row`), a click on a tile is A (CHECK), the two orange page arrows at the ends of the row of
tiles are L and R, and the prompts (A CHECK, Y FLIP, B RETURN) work as always.

### The pad values the game reads (measured)

The mouse cannot give the game a stick value directly: the game reads it after the pad library's clamp, which on the host is Aurora's `PADClamp` (the console's `PadClamp.c`
cuts a value at the maximum; Aurora's takes `min` = 15 off, maps the rest, 0 to 112, **linearly onto 0 to max** and rounds down). The autoplay state line's `stk=` shows what
the game reads. A raw stick axis of 15 + r gives r * 72 / 112 on the main stick and r * 59 / 112 on the C stick, so the raw value that comes out as e is
`15 + ceil(e * 112 / max)` (max 72 and 59); the triggers are exact (raw - 30). Stage 1's compensation assumed "23 + e" for the C stick, which turned the camera at about 62
percent of the documented 0.004 radians a pixel (measured: 0.0025); **fixed here** and checked by `mouse_flows.py map` (a 20 pixel drag turns the camera 0.080 radians). Two
consequences: the cap of one tick's drag is e = 59 now (before: a raw 127 as well, but reached by a much faster drag), and anyone who tuned `mouse.rotate_speed` against
stage 1 will find the camera 1.6 times faster at the same setting (0.004 instead of 0.0025 radians a pixel).

### Plates that fade, and a click that waits

The map's button plates are rows of two `HudPanel`s that swap whenever what the pointer is over changes (`map_menu_panel_set_row`: a hover change rebuilds the hidden panel, which then fades in
over about eight ticks); a row both panels agree on is drawn at full alpha through the fade (flag `i + 20`). Stage 2 treated "alpha below 0x70" as not clickable, which was wrong
for the plates that were solid and which lost a click made within a quarter of a second of moving: the effective alpha of a row is now `0x80` when its flag is set, and a
click on a plate that is still fading in **waits** (`hold`) instead of being A at the map pointer. The click's meaning is now taken again while it waits (`g_latch_open` in
`port_mouse_game_begin_tick`): a click that the game does not see yet means what is under the pointer when it does, instead of what was there when the button went down. The
Z plate (ICON MODE) was not verified before; it is now (`unitlist` opens the list with it).

The widescreen flows found one more timing problem of the same family: **the anchors a hit test uses are those of the frame before** (`port_display_hud_anchor_at` reads the last drawn HUD pass), so a
pointer that moves while a window's selection cursor travels, or a click that arrives one tick after the game says the cursor has arrived, is tested against clusters that may still be the travelling
frame's (the cursor's frame touches several windows and merges their groups, which are then drawn in the middle for those frames). Two small rules cover it: **a press that waited for a busy menu waits two
more ticks** (`g_ui_hold_after`), and **the selection under a pointer that moved is asked for again on the next three ticks, while the same page of the same screen is up** (`g_apply_retry`,
`screen_key`; it changes only when the item differs, a D-pad step made four ticks later is not taken back, and a page change in between ends it: a first version without that condition selected
the marshal under a resting pointer after a right click had gone back to the marshal list, and the challenge flow then started with the wrong marshal). Both are invisible at 4:3, where every anchor is the middle. A screen whose HUD itself flipped between the edge and the middle (the REPLENISH and HEALING garrison lists in widescreen: the pulsing
cursor joined two windows into one group, `display.md` "Anchor changes", cause 4) lost a click that landed in a flip; that is fixed in the display layer (2026-10-14), the `facility2` flow's
`settled_at` wait is gone and the flow checks that both windows keep their anchors for 45 frames.

### The card menu's shoulder buttons, the wheel and the previews

* The monster grid's header row draws the L and R icons (42, 68) and (270, 68), 32 by 32, with the nine sort keys' icons between them (centres 72 + 21 i, 68, 21 by 21): a click on L
  or R presses it, **a click on a key's icon selects that key directly** (`sort_key[0]`, `cmenu_sort_list` sorts, sound 0x9006), the wheel scrolls the list over the header as well.
* The detail window of the unit and formation views (modes 1, 2, 3, 5; also the battle's INFO) has three pages (`detail_page`) turned by L and R, marked by two small orange arrows at
  the ends of the row of monster tiles, (15..25, 382..388) and (287..299, 382..389): a click in a 26 by 28 box around each is L and R.
* A middle drag turns the 3D preview of the selected monster in modes 3 to 7 (the C stick: `cam_yaw` yaw, `cam_pitch` pitch), the middle click is still Y; the marshal list has no
  preview and the middle button is Y at once there. `mouse.drag_rotate` governs this as well as the map.

### The build window, REPLENISH and HEALING

The base menu's commands are named TEAM COMMAND, EQUIPMENT, REPLENISH, TRADER and HEALING. EQUIPMENT (`menu_kind` 1, phase 0x14) is "What do you want to build?": the picture, name,
price and text of one of seven facilities (`menu_slot`), with two orange arrows above and below the picture; up and down step the facility (wrapping, with the cursor's snap and the
input guard), left and right pick which of the base's two facility slots it goes in (the two tiles at the bottom left, stage 2's layout), A asks (0x16) and A builds (0x1D).
**The wheel steps the facility** (a notch, the direction of the D-pad: up for wheel up), and the two arrows press the D-pad's up and down (`click_bits`). The facility
takes 3,600 ticks to build, after which REPLENISH (a facility 7, the supply unit: garrison 0x1E, the unit's monsters 0x1F, three item rows 0x20) and HEALING (a facility 4: 0x32,
0x33) are enabled. Stage 2 wrote these layouts from the draw code; the `facility` and `facility2` flows now walk all four screens in a game run from the mission 2 save (hover over
the tiles, the rows and the shop's rows, the wheel and the arrows, the build and the questions) and nothing had to change but the wheel and the arrows.

### Inventory of every screen

What each part of the game does with the mouse after stage 3. "Verified" names the flow that reaches it in a game run (`mouse_flows.py`, 4:3 and 16:9 both pass them).

| Screen | Hover | Left click | Right, middle, wheel, side | Verified |
|---|---|---|---|---|
| Opening movie, logo, PUSH START | | START | | `menus` |
| Title: NEW GAME / LOAD GAME, STORY / CHALLENGE, the five levels, the hero | the plate | A | right = B | `menus`, `challenge`, `mission1` |
| Title, LOAD GAME: the card dialogs | the YES / NO label | A (the message pages) | | `m2save` (the load), `hub` (the dialogs) |
| Hub: story windows | | A | | `mission1` |
| Hub: world map plates, CONFIG, SAVE | the CONFIG rows and bars | the plate's button, a value, a bar | | `hub`, `m2save` |
| Hub: mission start and ending movies | | none: the movie code reads no button (from the code; not run) | | |
| Team Make Up and Marshal Select: marshals, formation, grid, skills, skill list, results | tile, cell, row | A, the prompt's button, **L and R icons, sort keys, page arrows** | wheel scrolls the grid and the list; **middle drag turns the preview**; middle = Y; right = B | `challenge`, `cards2`, `hub` |
| Map: free cursor | the pointer, the unit or base under it | A | wheel zoom, middle drag turns, middle click = Y, X1 = X, **X2 = START (pause)** | `map`, `order`, `mission1` |
| Map: the orders (base menu, the garrison, the destination, the plates) | the command, the unit | A | right = B | `menus2`, `order`, `mission1` |
| **Map: unit list and its status window** | **tab, row, monster tile** | **a row is A, a tab selects** | **right = Z (phase 0, 1)**; middle = Y | **`unitlist`** |
| Map: unit info (Y) | the monster, the skill row | A | right = B | `info` |
| **Map: build window, trader, REPLENISH, HEALING** | tile, row, **wheel, arrows** | A | right = B | **`facility`, `facility2`** |
| Map: confirmations, messages, results, popups | | A | | `facility`, `mission1` |
| **Pause** | | **START** | **X2 = START** | **`pause`** |
| Battle: command menu, skill list | | the prompt's button | **wheel zooms, middle drag steps the viewpoint**; middle click = Y | `challenge`, **`battlecam`**, `mission1` |
| Battle: target choice | | a marker's button | **a sideways drag steps the view** | `challenge`, **`battlecam`** |
| **Battle: INFO (0x7D, 0x7E)** | **tile, row** | **tile = A (CHECK), arrows = L and R** | right = B | **`battlecam`** |
| Battle: result pages | | A | | `challenge`, `mission1` |
| Disc error screens | | none (no input in the game; the PC drive never reports an error) | | |
| The debug menu (scene -1, an editable table) and the debug movie player (scene 10) | | not reachable in a normal run (the port can open the menu: `debug-menu.md`; it has no mouse layout) | | |

### Verification (stage 3, 2026-10-14)

See "Verification (stage 3)" at the end.

## Settings

All in the Controls tab (`Mouse` section, above the binding table), saved in `yugioh_fk.ini`, live, each overridable by a flag or `PORT_*`.

| Key | Values | Default |
|---|---|---|
| `mouse.enabled` | bool, experimental (`--mouse` / `PORT_MOUSE=1`, `--no-mouse` / `PORT_MOUSE=0`) | off |
| `mouse.cursor` | `show`, `auto`, `hide`: the system pointer over the game | show |
| `mouse.left`, `mouse.right`, `mouse.middle` | `none a b x y z l r start`: the pad button a click presses (a middle click is Y by default since stage 2: the info of the unit under the pointer on the map; there a middle press that moved is the camera drag) | a, b, y |
| `mouse.x1`, `mouse.x2` | the same for the two side buttons (stage 3; SDL's X1 and X2, "Mouse 4" and "Mouse 5" in the Controls table): X queues a unit in the map's unit list and marks items in the shops; START pauses the map and resumes | x, start |
| `mouse.battle_camera` | the wheel zooms a battle's camera (the main stick) and a middle drag steps it (the D-pad) in the command menu; a sideways drag steps the view while a target is chosen | on |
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
  down for the hold), `M4`, `M5` (the side buttons, stage 3), `MW=<n>` (wheel notches, positive zooms in): `"120:MX=500+MY=500+M1/2,200:MW=2"`.
* `--autoplay` lines: `MOUSE <x> <y>` (the view space), `MOUSEPM <x> <y>` (thousandths of the window), `MBTN <1..5> <0|1>`, `WHEEL <notches>`; the state line
  gained `pscr` (the pointer on the screen), `cam` (yaw, pitch, distance), `us0`, `us1`, `ns` (units and bases on the screen) and `title`.
  `tools/autoplay.py` has `mouse`, `mouse_pm`, `mbtn`, `click`, `wheel`. Stage 2 added to the state line: `cardmenu=` for scenes 1 and 2 (mode, previous mode, slot, formation, grid column,
  row and first row, skill row, first skill, skill list row, challenge), `prompts=` (icon:x:y:width:alpha:anchor of every button prompt the last frame drew), `marks=` (side:monster:x:y:anchor
  of the battle's target markers), `mwin=` (the map's windows: command window, garrison list, unit info, the input guard), `minfo=`, `mpanel=` (the map's button plates; stage 3 added
  the row's effective alpha as a sixth field) and `hubopt=`. Stage 3 added: `stk=` (the main stick, the C stick and the triggers as the game reads them), `mlist=` (the unit list: row step, rows of the tab,
  units per side, the status window's rectangle and monster, the HUD anchors of the tabs, rows and window), `bcam=` (a battle's viewpoint column, row, two target groups and the depth there), `paused=1`
  while the pause screen is up, and `cardmenu=` gained the monster list's sort key and the detail window's page.
* `tools/checks/mouse_flows.py map | menus | order | capture | challenge | hub | menus2 | info | unitlist | battlecam | pause | mission1 | m2save [--aspect wide --window 1600x900]`: the flows below (`challenge`, `hub`, `menus2`, `info` are stage 2: a whole challenge game by mouse, the story's world map and CONFIG window, the base menu, the unit info; `unitlist`, `battlecam`, `pause`, `mission1` and `m2save` are stage 3); `[check] PASS/FAIL` lines. The game, the card folder and the settings come from `YUGIOH_EXE`, `YUGIOH_CARD_DIR`, `PORT_SETTINGS`; screenshots go to `MOUSE_SHOTS`. Pass `--windowed --settings <scratch ini>` after the flow's name (they go to the game; the flows do not add them). (`capture`: with the settings menu open, an
  injected click does not reach the game's pad; after it closes it does.)
* These events go through Aurora's router from a synthetic mouse source (`create_source`, `inject`): the same layers, the same capture rules as a
  real mouse. A scripted or `--autoplay` run is **hermetic**: real mouse events are ignored (a person moving the mouse over a test window cannot change
  what the run does), only injected ones count, and the system pointer stays visible.

## Verification (stage 1, 2026-10-11)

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

## Decomp edits (stage 1: two, both under `#ifdef TARGET_PC`, the GameCube branch unchanged)

1. `decomp/src/game/map.c`, `map_pointer_update` (map pointer): the eight literals `230.0f` / `-230.0f` / `50.0f` / `-150.0f` of its clamps are the macros `MAP_PTR_X_MAX`,
   `MAP_PTR_X_MIN`, `MAP_PTR_Y_MAX`, `MAP_PTR_Y_MIN` (on the GameCube they expand to the same literals, on PC to four `f32` variables of `port_mouse_game.c`), a call of
   `port_map_pointer_begin()` at the start and a block after the stick's movement that lets `port_map_mouse_pointer()` place the pointer and unlock it from a unit exactly as the
   stick does. Declarations are in the file under `TARGET_PC`.
2. `decomp/src/game/title.c`: `static TitleState title_state` is not static on PC (the hover tables write its selection indices).

Gate for both: `build/GYFEA4/src/game/map.o` and `title.o` are **byte-identical** with and without the edits (compiled with the project's CodeWarrior; both
units are not linked yet, so the DOL hash alone would not have shown a change), `rm -f build/GYFEA4/ok; python decomp/configure.py && ninja -j4` prints `build/GYFEA4/main.dol: OK` and
`233 files OK`.

## What a person should check with a real mouse (stage 1)

* The feel: edge scrolling speed and the width of the band at a real window size and in fullscreen, wheel notch size (a free-spinning wheel sends many events), middle-drag
  sensitivity, and whether the hovered item follows quickly enough at 30 ticks a second (the pointer is placed once per tick).
* The system pointer over the game (`mouse.cursor`: show, auto, hide), and that it is always back over the settings menu (F1).
* The settings menu with the mouse (already unverified in `settings-menu.md`: ImGui's own backend), a click on its window not reaching the game, and a right click inside it.
* High-DPI displays and a mouse that leaves the window while scrolling the map (the pointer stops being "present" when it leaves; the edge scroll stops).
* A touchpad's two-finger scroll as the wheel, and mice with side buttons (buttons 4 and 5 are the side buttons since stage 3: X and START by default).
* Click-and-hold behaviour: a held left button is A held (the game reads A as a press edge in nearly every place).

## Verification (stage 2, 2026-10-11)

* `--selftest`: 758 checks, 0 failures (696 on main, 62 new: layouts and hit tests of each table, the prompts, markers, the hub, the map's menus, the click
  latch, the middle click, the menu wheel, the anchor shift). The mouse tests set every setting they read (`mouse.*`, `input.key.*`, `display.aspect` and the
  display module's aspect) to the default for the run and put them back (`isolate_settings`), so a user's settings file (wide, fullscreen, 4x) cannot change
  them: the run with a copy of the user's `yugioh_fk.ini` and the run with an empty file both give 758 / 0, and the copy is byte-identical afterwards.
* `mouse_flows.py challenge [--aspect wide --window 1600x900]` (23 checks, 4:3 and 16:9): title to Marshal Select by clicks (PUSH START, NEW GAME, CHALLENGE, a
  level, a hero); hover over four marshals; click opens a formation; hover over three slots; click opens the grid; hover over three cells; the wheel scrolls the
  grid three rows and one back; a press on the scroll bar jumps there and does not pick; a click on a monster picks it; the same for the other two slots; a
  right click goes back; the START prompt is listed and clicked; the challenge battle runs to its end with the mouse alone: the Attack prompt, then a click on
  the first target marker, 29 attacks, result pages by clicks.
* `hub` (21 checks): story Team Make Up (hover, an empty tile is not selectable, click, right click), the world map's CONFIG plate, the options rows, MONO and STEREO,
  a click and a drag on the volume bars (64 and 95 of 127), SWAP MODE OFF, the ENTER plate keeps the values, the SAVE plate opens the card screen; the first save is
  made by clicks and a second SAVE asks before overwriting: hover over the NO and YES labels selects them, a click between them leaves the choice, a click on NO answers it.
* `menus2` (8, also at 16:9) and `info` (13, also at 16:9): the base menu's five commands, the team list's units, a click on a unit picks it, two right clicks go
  back; the plates (RETURN), a middle click on a marching unit opens its info, the three monsters, the skill rows, right click back. `order` (7) at 4:3 and 16:9.
  At 16:9 the command window, the list and the plates are anchored to the screen's right edge or left edge, and the flows reach them through the anchors the
  game state reports (`manch=`, `mpanel=`).
* Stage 1's flows `menus` (14 checks), `map` (23, and 25 at 16:9), `order` and `capture` (2) pass; `order`'s clicks now point at the commands and units, because a click on no
  item does nothing; the middle drag still turns the camera. Each flow starts with its own empty memory card folder (a save made by one flow puts a card dialog in front of
  the next flow's NEW GAME: the hub flow saves).
* No change without the mouse: the idle title and the seeded battle demo (`PORT_SEED=1`, paced 30 Hz, 4:3, 1280x960, frames 300, 1800, 1900) are
  **pixel-identical** to a build of `fb0e00a6` (main). `playability_flows.py win` (muted) still wins mission 1 (gold 2,873, the mission 2 map with six bases).
* Screenshots: `%LOCALAPPDATA%/Temp/ps/reference/mouse2_review/` (and `wide/`; game content, not committed).

## Decomp edits (stage 2: two files, all under `#ifdef TARGET_PC`, the GameCube object unchanged)

1. `decomp/src/game/ui.c`, `ui_text_block_draw` (the dialog text block): **a fix, not only a hook.** It read raw 8-byte slots (`pages = block + (page << 6)`,
   the flags byte at +7, the text pointer at +0) and a big-endian bit-field byte, so on x64 (16-byte `TextSlot`, host bit order) nothing was drawn: **the
   button prompts of the card menu and the battle's command menu were invisible on the PC build** (nothing reported it). Under `TARGET_PC` the two pages are copied
   from the typed slots into the console layout (`shadow[2][64]`, `texts[2][8]`) and the rest of the function reads that copy; plus a call of `port_text_prompt_note`
   per drawn row (box, icon, alpha) for the mouse. Five small blocks. **Since 2026-10-18** (game-code polishing lane D) both builds read the slots through
   `TextSlot* pages[2]` by member name (that is also what matched the original's unsigned compares), so the shadow copy is gone; only the
   `port_text_prompt_note` call is still under `TARGET_PC` (it passes `pages[k][s].style` and `.lit`).
2. `decomp/src/game/battle.c`: a prototype and one call, `port_battle_marker_note(side, mon, x, y)` after `battle_draw_portrait_cell` in `battle_draw_hud`'s target-marker loop.

Gate: both objects compiled with the project's CodeWarrior with and without the edits are byte-identical (`gc_compare.py`), and the objects built by the gate in this
worktree equal the ones in the main checkout's build; `rm -f build/GYFEA4/ok; python decomp/configure.py && ninja -j4` prints `build/GYFEA4/main.dol: OK` and `233 files OK`.

## What a person should check with a real mouse (stage 2)

* The feel of hover in the grids and lists at 30 ticks a second, the wheel's one row a notch (a free-spinning wheel sends many events; a touchpad sends fractions,
  which are accumulated), the scroll bar drag, and that a quick click right after moving does not get lost (a click waits while the cursor is travelling).
* Whether a click on empty space doing nothing is what you want on the menus that have a layout (the rule is `PortUiResult.suppress`; the title keeps stage 1's
  "click is A").
* Widescreen: prompts and plates are placed by the anchor the HUD gave them; checked at 16:9 (1600x900) and 4:3 only. The battle's target markers follow the
  3D view since 2026-10-11 (`display.md`, "Anchor changes"): `port_battle_marker_note` marks the marker prim `battle_draw_portrait_cell` just drew as `TRACK`, so it is never
  anchored left or right, and the hit test maps markers with `TRACK` (no edge shift; the autoplay state line reports `anchor 4`). `port_display_hud_anchor_at` now
  returns the anchor the window's prims were drawn at (which differs from the rule's for one frame while a change is held).
* The middle click as Y (and how often a middle drag of under 6 pixels is meant as a click), the Z plate (ICON MODE), and that **a click on the A plate of a menu
  is not also an A at the pointer**.
* High-DPI, real multi-button mice, and a gamepad and a mouse used together on the card menu.

## Verification (stage 3, 2026-10-14)

* `--selftest`: 1,281 checks, 0 failures (1,208 on main before this task, so 73 new, and the C stick's expectation changed): the side buttons, `right_bits`, the battle camera's zoom
  and steps with the PADClamp mapping, the drag steps' timing, the middle click's deferral in the battle, the unit list's tabs, rows, tiles and phases, the pause screen, plates that
  fade and the re-taken latch (and its two extra ticks), the selection retry, the build window's wheel and arrows, the card menu's L, R, sort icons and arrows, the preview drag. The
  mouse tests still set every setting they read: the run with a copy of the user's own `yugioh_fk.ini` gives 1,283 / 0 (two checks of other modules count more with it) and the copy
  is byte-identical afterwards.
* `mouse_flows.py`, every flow at 4:3 and at 16:9 (`--aspect wide --window 1600x900`; `run_all.py` in `build/cw/worker_tools/mouse3/` runs them all and writes a summary), 0 failures
  in each, PASS counts (4:3 / 16:9): `map` 24 / 25, `menus` 14 / 14, `order` 7 / 7, `capture` 2, `challenge` 31 / 31, `hub` 21 / 21, `menus2` 8 / 8, `info` 13 / 13, `unitlist` 27 / 27,
  `battlecam` 22 / 22, `pause` 6 / 6, `facility` 15 / 15, `facility2` 15 / 15, `cards2` 7 / 7, plus the long `mission1` and `m2save` (4:3 and 16:9). The stage 1 and 2 flows still pass
  (the card menu's `challenge` gained the arrows, the sort keys, the preview drag and the middle click; `map` gained the 0.004 radians a pixel check) and the new ones are
  * `unitlist`: the Z plate opens the list; hover over the three tabs and the rows of the bases; a row past the last unit is not selectable; a click on a tab selects it and presses
    nothing; a click on the map behind does nothing; a click on a player unit asks for the destination (phase 2) and the tabs and rows follow the pointer there; a right click cancels;
    a middle click opens the status window, the list stays live, a click on a row there presses nothing; the Y plate, the three monster tiles by hover; right clicks go back out and
    a right click in the list leaves it with Z.
  * `battlecam`: a challenge battle to the command menu; a wheel notch is stick Y 72 as the game reads it (`stk=`); the depth moves 160 to 140 (the arena's limit), back, and stops at
    240; a middle drag steps the viewpoint horizontally then vertically; INFO by middle click, the three tiles, the page arrows, A on a tile, the three rows, two right clicks back; a
    sideways drag steps the target view.
  * `pause`: X2 pauses (the state line says `paused=1`, the clock stands still), a right click does not end it, a left click anywhere does (and is not also A), X2 toggles.
  * `mission1`: **story mission 1 won with the mouse alone from the power-on screen** (PUSH START, NEW GAME, STORY, the hero, the story's windows, Team Make Up, the world map's START
    BATTLE plate, the map intro, both teams ordered to Makhad through the base menu with the pointer panning the map at the screen's edge, the battles with the command prompts and
    target markers, the results, the capture, the story hub, to the Team Make Up of mission 2). `m2save` is the same followed by the world map's SAVE plate, which makes the save that
    the flows below start from; it is also the first load of a game by mouse (`mouse_load_game`: PUSH START, LOAD GAME, the dialogs).
  * `facility`: EQUIPMENT (the build window: the slot tiles, the wheel, the arrows, the confirmation, a facility built), TRADER (the three rows, the purchase question, a right click out);
    `facility2`: both REPLENISH and HEALING facilities built, 4,200 ticks waited, then the garrison, the unit's monsters and the item rows of both walked; `cards2`: Team Make Up of the
    story, the skill slots (mode 6) and the skill card list (mode 7).
* No change without the mouse: the title at frame 400 with the mouse off is **pixel-identical** to the stage 2 reference screenshot (`ps/reference/mouse2_review/menus_pre_push_start.png`, 1280x960).
  With `mouse.enabled` off `port_mouse_begin_frame` returns before it touches the overlay, and the ui resolver before it touches the game.
* Screenshots: `%LOCALAPPDATA%/Temp/ps/m3/shots/` (game content, not committed): `ulist_*` (the unit list), `bcam_*` (the battle camera and INFO), `fac_*` and `fac2_*` (the build
  window, the trader, REPLENISH, HEALING), `pause_00`, `m1_*`, `chal_02b_arrows`, `chal_04b_sorted`, `cards2_*`.

## Decomp edits (stage 3: none)

No file of `decomp/src/`, `decomp/include/`, `decomp/config/`, `decomp/configure.py` or `decomp/tools/` was touched, so the GameCube build is byte-identical by construction (`git diff` against the start shows only port files and
`decomp/docs/game-engine.md`). The facts learned about the game (the unit list, the build window and the base menu's phases, the battle camera and INFO, the card menu's shoulder buttons, which scene
can pause) are in `decomp/docs/game-engine.md` (3.5, 3.6, 3.8, 1.4). The port-side C hooks for the mouse from stages 1 and 2 (`map.c`, `title.c`, `ui.c`, `battle.c`) are unchanged.

## What a person should check with a real mouse (stage 3)

* The battle camera: whether a notch of the wheel (24 depth units, one step of zoom in about a fifth of a second) and a middle drag of a twentieth of the window's width a step feel right,
  and whether the drag's direction matches what you expect (a drag to the right is the D-pad's right).
* The map camera's turn speed: it is 1.6 times faster than before (stage 1's compensation was wrong; see "The pad values the game reads"). `mouse.rotate_speed` rescales it.
* Side buttons (SDL's X1 and X2: usually "back" and "forward" on the thumb): X for X1, START for X2. A mouse whose side buttons are used by a driver tool will not send them.
* The unit list: right click as "back" (Z), a click on a tab, the middle click for the status window.
* A click on a plate right after moving the pointer (it waits for the plate to fade in, a few ticks) and the wheel in the build window.
* Whether every screen that you reach is covered by the inventory table; the flows cannot reach everything (the skill list of a battle, REPLENISH's purchase, HEALING's heal).

## Not done (after stage 3)

* Map: the L / R camera cycle of the free cursor (no plate shows it; `mouse.x1` or `mouse.x2` set to `l` or `r` reach it), the CURSOR / CAMERA labels are analog (the pointer, the middle drag).
* Battle: hovering a target marker to show who would be hit, a second middle-click path for the L and R commands (the prompts work), the skill list (phase 8) only through its prompts.
* Card menu: drag and drop of a monster into a slot (click, then click works), the 3D previews as click targets (they turn by middle drag), hover feedback on the button prompts and plates.
* A cursor drawn by the game, a context menu on right click.
* Written from the draw code and covered by the self test only, not reached in a game run: REPLENISH's item purchase (A on a row with items: the stock is empty at the start of mission 2) and
  HEALING's heal (A on a damaged monster: nobody was hurt); the stories 2 and 3 and the other heroes (the flows play story 1); the hub's movies (no button is read while they play, from the code).
* Real hardware: a real mouse, a touchpad, high-DPI scaling, the settings menu's clicks (ImGui's own backend).
