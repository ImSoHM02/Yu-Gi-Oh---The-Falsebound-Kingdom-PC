# Input: bindings, rebinding and scripted input

State (2026-10-09): the game reads pad port 0 from Aurora's PAD layer. The keyboard layout below is the default of a set of
settings (`input.key.*`, `input.pad.*`, `input.deadzone*`): the settings menu's Controls tab rebinds every GameCube input on the
keyboard (and mouse buttons) and on a gamepad, and the bindings are saved in `yugioh_fk.ini` ("Bindings as settings" below).
`--input-script` injects timed events at the PAD source for runs without a human. All of it sits below `PADRead`; no game state is
touched above it. **The mouse (2026-10-11, `mouse.md`)** is one more source for port 0: an Aurora input layer below the PAD layer, its clicks ORed into
the pad that `port_PADRead` returns (left = A, right = B), its wheel and middle drag added as trigger and C-stick values, and the position handled by the game side (the map's
pointer and menu hover, `port_mouse_game.c`).

## How the game reads the pad

`game_pad_update` (once per frame, `main.c` and `port_loop.c`) calls `HSD_PadRenewStatus`, which calls `PADRead(stat)`
(`controller.c`), queues the four `PADStatus` and derives button, trigger, release and repeat edges
(`HSD_PadCopyStatus`). The game's accessors (`game_pad_query(0, PAD_Q_TRIGGER, HSD_PAD_START)` and friends in `pad.c`)
read those. Aurora's `PADRead` turns SDL gamepad and keyboard state into the `PADStatus` of each port and reports
`PAD_ERR_NO_CONTROLLER` for a port with neither a gamepad nor a keyboard bound nor a virtual status. Aurora's keyboard
source has no default bindings (every key is `PAD_KEY_INVALID`).

## Default keyboard layout (port 0)

`port_input_init()` (`src/port_input.c`, called from `pc_main.c` right after `aurora_initialize`) calls `PADInit()`
(the game's own `HSD_PadInit` calls it again later: a no-op) and applies the bindings of the settings to port 0. Aurora's own
`keyboard_bindings.dat` is no longer consulted for the result (the settings are the one store; before the menu the layout was
only bound when that file did not define a keyboard). The defaults:

| GameCube | Key |
|---|---|
| A | Space |
| B | Left Shift |
| X | F |
| Y | R |
| Z | Tab |
| L | Q |
| R | E |
| START | Enter |
| D-pad up, down, left, right | Up, Down, Left, Right arrow |
| Main stick up, left, down, right | W, A, S, D (full deflection) |
| C-stick up, left, down, right | I, J, K, L (full deflection) |

Hold-to-fast-forward is one more keyboard input that is not a GameCube one: the backtick key by default (`ff.key`; Tab was taken by Z), and an optional gamepad button (`ff.pad`, none by default), both rebound in the Controls tab's "Fast forward (hold)" section (`fast-forward.md`). A key that is also bound as a game input does both; the tab warns.

L and R are digital on the keyboard: Aurora reads a pressed L or R button as a full analog press (180), which is what the
game's analog reads see. Opposite keys on one axis cancel. A connected gamepad (SDL) still works: Aurora gives it its own
default mapping and the keyboard is an additional source for port 0. The layout follows the one in Aurora's own pad
adapter test (A on Space, START on Enter, Tab for Z, Q and E for L and R, arrows, WASD, IJKL), with Left Shift for B and
F, R for X and Y (the test uses the mouse for B).

## Bindings as settings (2026-10-09, `settings-menu.md`)

Twenty GameCube inputs ("slots": A B X Y Z L R START, the four D-pad directions, the four directions of the main stick and of the
C-stick) each have two settings, a keyboard one and a gamepad one (`port_input.c`, table `k_slots`):

* `input.key.<slot>` (`a`, `start`, `dpad_up`, `lstick_left`, `cstick_down`, ...): an SDL scancode name (`Space`, `Left Shift`,
  `Return`, `F5`; `SDL_GetScancodeName` and `SDL_GetScancodeFromName`, so independent of the keyboard layout), `Mouse1` to `Mouse5` for
  a mouse button (Aurora's `-(button + 1)` encoding), or empty for none. A stick direction is a full deflection.
* `input.pad.<slot>`: empty = the controller type's own mapping in Aurora (for example `a` is the south button; the L and R
  slots default to the analog triggers), or an SDL gamepad button name (`a`, `x`, `leftshoulder`, `dpup`, `back`...), or an axis name
  with a sign for an analog source (`lefty-`, `lefttrigger+`; in SDL's y axis negative is up). A button slot accepts a button (and
  L and R also a trigger axis, which then replaces the digital press); a stick direction accepts an axis or a button.
* `input.deadzone`, `input.deadzone_c`: the deadzone of the main and C stick as a fraction of full travel (default 0.2441 =
  Aurora's 8000/32767; the keyboard has none).
* `input.deadzone_gc`, `input.deadzone_gc_c`: the same for a GameCube controller through an adapter (SDL's
  `SDL_GAMEPAD_TYPE_GAMECUBE`) or the Nintendo Switch Online GameCube controller (`057E:2073`), default 0.15, the console's own dead zone (since 2026-10-31, lane PADCARD; "A GameCube controller
  through an adapter" below). Every other pad takes the first pair.

`port_input_begin_frame` re-applies them to Aurora (`PADSetKeyButtonBindings`, `PADSetKeyAxisBindings`, `PADRestoreDefaultMapping` then
`PADSetButtonMapping` and `PADSetAxisMapping` for the overrides) whenever the settings generation, the number of
controllers or the name of port 0's controller changes, so a rebind takes effect at the next frame and a controller plugged in later
gets the saved overrides. The deadzones are written every frame, on all four ports (`apply_dead_zones`, only what differs): Aurora
keeps them in the controller (`GameController::m_deadZones`, reached by `PADGetDeadZones(port)`; 8000 when a controller is added), not
in the port, so a pad plugged in, swapped or moved to another port gets the pair of its type at the next frame. Two inputs never share a
key or a pad input through the menu: taking one swaps (`port_input_assign`).
`PADBlockInput` (Aurora) is what pauses the pad while the menu is open (`port_input_set_blocked`).

Verification: `--selftest` drives all of it with real SDL key events and an **SDL virtual gamepad** (`SDL_AttachVirtualJoystick`, no
hardware): the default layout, a rebind and its swap, a mouse button as a binding, clearing, saving to the file and reading it back,
reset to defaults, the capture ("press the key") for keyboard and gamepad including Esc and the wrong kind of input, that the captured
press does not reach the game, a gamepad rebind applied to the connected controller (west button becomes A and the old owner takes
the south button), a button for L, a button for a stick direction, the deadzone (55 percent push seen at the default, not at 60
percent) and the controller going away.

## Alt+Enter and a scripted pad (2026-10-09, `display.md`)

Enter is START and Alt+Enter toggles borderless fullscreen (F11 too). HSD's pad read goes through `port_PADRead`
(`controller.c` is compiled with `PADRead` redirected, `CMakeLists.txt`), which withholds START while Alt is held, so the
toggle does not also press START. A scripted run (`--input-script`) owns the pad: between its events a neutral virtual status
stays installed, so a real keyboard or controller cannot change what the script does. In online versus the last step of
`port_PADRead` is the lockstep ([netcore.md](netcore.md)): this PC's port-0 status (with the mouse and the menu's block) is sent
for a later tick, and the game reads the host's pad on port 0 and the guest's on port 1 on both PCs.

## Scripted input

`--input-script "<script>"` (`port_input_set_script`, `port_input_begin_frame`):

```
script = item { "," item }
item   = FRAME ":" input { "+" input } [ "/" HOLD ]
input  = A | B | X | Y | Z | L | R | START | UP | DOWN | LEFT | RIGHT       (buttons)
       | LX=n | LY=n | CX=n | CY=n                                          (sticks, -127 to 127)
       | TL=n | TR=n                                                        (triggers, 0 to 255)
```

Mouse items (2026-10-11, `mouse.md`) go in the same item: `MX=n` and `MY=n` (the pointer, in thousandths of the window, 0 to 1000; both are required together),
`M1`, `M2`, `M3` (the left, middle and right button, down for the hold) and `MW=n` (wheel notches, positive away from the user = zoom in). They are injected through
Aurora's input router from a synthetic mouse source at the item's first frame (the buttons are released at its end): `"120:MX=500+MY=500+M1/2,200:MW=2"`.

`FRAME` is the game frame (the number of completed frames, as in `--shot`); the inputs are down for `HOLD` frames
(default 4). Examples: `"400:START"`, `"120:START,180:A/10"`, `"300:UP+A"`, `"500:LY=100/30"`. Overlapping events are
OR-ed for buttons; a later non-zero stick or trigger value wins. A script has at most 1024 events (it was 256 until the
story-mode runs of `file-conversion.md`, which press A every 30 frames for 10,000 frames). A malformed script makes the
program exit with status 2 and a message.

At the start of each game frame, before the game reads the pads, `port_loop.c` calls `port_input_begin_frame(frame)`, which
installs the combined status with `PADSetVirtualStatus(0, ...)` (Aurora's own hook for injecting a status below `PADRead`;
the real keyboard and gamepad keep working in parallel) or removes it with `PADClearVirtualStatus(0)` when no event is
active. HSD then derives its edges from successive reads exactly as with a human.

## The stick clamp (2026-10-31, lane STICKCLAMP; release checklist D7)

The game clamps the sticks itself: `game_pad_adjust_sticks` (`pad.c`, after `HSD_PadRenewStatus`) runs the SDK's `PADClamp` on each
port (dead zone 15, an octagon of 72 for the main stick and 59 for the C stick; the triggers lose 30 and stop at 150). On the PC that
call goes to `port_PADClamp_one` (`decomp_shims.c`, through a compile definition on `pad.c`), which has two clamps to choose from:

* **Aurora's `PADClamp`** (`lib/dolphin/pad/pad.cpp`) first rescales the stick by `max / (127 - min)`, so that a modern stick's full
  travel (127) lands on the octagon's edge. Kept for **real devices**: a gamepad, the keyboard's stick keys and the mouse's wheel and
  drag (whose stick values are worked out for this clamp, `mouse.md`).
* **The SDK's own clamp**, the decomp's `decomp/src/dolphin/pad/PadClamp.c` compiled under another name (`src/sdk_padclamp.c`, nothing
  copied): the console's values. Used for **injected input**: `--input-script`, `--autoplay` (the glitch bot's tapes and replays,
  `story_play.py`, every flow tool).

How a stick is told apart: `port_PADRead` (the HSD read, `port_input.c`) compares port 0's main stick pair and C stick pair with the
virtual status the script or autoplay installed (`PADSetVirtualStatus`). A pair that equals it came from the injected status alone (no
device and no mouse added anything: Aurora's PAD layer sums the virtual status with the real sources) and takes the SDK's clamp; any
other pair, and every port but 0, takes Aurora's. The note is taken by the first clamp after the read, which is port 0's
(`game_pad_adjust_sticks` clamps the four ports in order right after the read). Without a script or autoplay nothing is noted.

`--scripted-clamp aurora` gives injected input Aurora's clamp as before; the glitch bot passes it for tapes recorded before this change
(`glitchbot.md`, "Replays"). Self test: "the SDK's clamp", "injected input ... takes the SDK's clamp on port 0" and five more in
`port_selftest_input.c`.

The difference: the raw 127,83 of mission 1's tape is 106,69 after HSD's own radial clamp to 127 (`HSD_PadClamp`, the defaults of
`HSD_PadInit`), then 48,28 on the console and 49,28 through Aurora's clamp; a part push differs most (`LX=64`: 49 on the console, 31
through Aurora's). A full push straight along an axis (72) and the buttons are the same in both (`lighting.md`, "Mission 1 against the
console", item 4).

**A GameCube controller through an adapter** (investigated 2026-10-31; the dead zone changed the same day, lane PADCARD, the owner's
yes): SDL 3.4's HIDAPI GameCube driver (the Wii U adapter, and the PC-mode adapters with another vendor id) does not hand on the
controller's raw bytes: it calibrates every axis from the range it has seen (starting at 128 +-88, widened by any value beyond) and maps
that onto the full axis range. A GameCube stick (about +-100 from its centre) therefore reaches 127 on the PC like a modern stick, and
Aurora's rescale is right for it: through SDL and Aurora a raw 100 comes out at 72, the console's edge too, and a raw 50 at 31 (console
35). Without the rescale the stick would be about 1.3 times as fast as on the console and reach the edge at a raw 68. Until the stick
has once gone past 88 the calibration is narrower and the stick a little faster. A console-exact mode for such pads would need the raw
bytes, which SDL does not expose (its calibration has no switch).

What differed was the dead zone: the general `input.deadzone` (0.2441, per axis) zeroes SDL values up to 31, a raw value of about 24,
where the console's ends at 15, and the first value past it is 10 rather than 1. SDL reports these pads as `SDL_GAMEPAD_TYPE_GAMECUBE`
(Aurora's `PADGetControllerType` hands that on), so they now take their own pair, `input.deadzone_gc` and `input.deadzone_gc_c`
(default 0.15: an SDL value of 19, a raw 15 as on the console), shown in the Controls tab under the general pair and reset by "Reset
controls to defaults". A separate pair rather than a changed default, so that a player's own `input.deadzone` keeps meaning what it
did for every other pad and a GameCube pad's choice is kept apart. The Nintendo Switch Online GameCube controller (Switch 2,
`057E:2073`) takes the GameCube pair too (owner's yes, 2026-10-31): `port_input_pad_is_gamecube` tells it by vendor and product
(`PADGetVidPid`) before the type, because Aurora's own `PADGetControllerTypeForIndex` expects SDL to call it a Switch Pro controller
while SDL 3.4.10 gives a virtual `057E:2073` pad `SDL_GAMEPAD_TYPE_GAMECUBE` (Aurora logs type 11); either way it is recognised, and
the Controls tab names it. Its stick is not the adapter's (no SDL calibration of raw bytes is known for it), so the table below is
for the adapter; 0.15 is the same fraction of travel.

The values near the edge of the dead zone (main stick X, measured by the self test with a virtual GameCube pad through Aurora's PAD
layer and the game's clamp; raw = the stick's offset from its centre, SDL = the axis value SDL hands on, as -127..127, for a
calibrated range of +-100; console = the SDK's `PADClamp` of the raw offset; "status" is what `PADRead` returns, "game" the value
after the clamp):

| Raw | SDL | PC 0.15 status / game | PC 0.2441 status / game | Console |
|---|---|---|---|---|
| 13 | 17 | 0 / 0 | 0 / 0 | 0 |
| 15 | 19 | 0 / 0 | 0 / 0 | 0 |
| 16 | 20 | 20 / 3 | 0 / 0 | 1 |
| 17 | 22 | 22 / 4 | 0 / 0 | 2 |
| 18 | 23 | 23 / 5 | 0 / 0 | 3 |
| 20 | 25 | 25 / 6 | 0 / 0 | 5 |
| 22 | 28 | 28 / 8 | 0 / 0 | 7 |
| 24 | 30 | 30 / 9 | 0 / 0 | 9 |
| 25 | 32 | 32 / 10 | 32 / 10 | 10 |
| 28 | 36 | 36 / 13 | 36 / 13 | 13 |
| 30 | 38 | 38 / 14 | 38 / 14 | 15 |
| 35 | 44 | 44 / 18 | 44 / 18 | 20 |
| 40 | 51 | 51 / 23 | 51 / 23 | 25 |
| 50 | 64 | 64 / 31 | 64 / 31 | 35 |
| 100 | 127 | 127 / 72 | 127 / 72 | 72 |

At 0.15 the stick starts where the console's does (a raw 16) and the gap at the start of travel shrinks from raw 16-24 (the console
already at 1 to 9, the PC at 0) to 1-2 units over raw 16-23; from raw 24 to 28 both are equal; past that Aurora's rescale (which the
owner kept for real devices, "The stick clamp" above) runs up to 4 units under the console's until it meets it again at the edge. The
self test (`test_gamecube_deadzone` in `port_selftest_menu.c`, 14 checks, and one in `test_virtual_gamepad`) attaches a virtual pad with the Wii U adapter's vendor
`057E` and product `0337`, which SDL 3.4 classifies as `SDL_GAMEPAD_TYPE_GAMECUBE` (Aurora logs type 11), and an ordinary virtual pad
on port 1 while the game runs: 0.15 on the GameCube pad, 0.2441 on the other, a push of 0.16 passes and 0.14 does not, the player's
GameCube values win and change only that pad, `input.deadzone` changes only the other, reset gives 0.15 again; a virtual `057E:2073`
pad (the Switch Online controller) takes 0.15 next to an ordinary pad that keeps 0.2441, and a push of 0.16 passes. Not tried with a
real adapter or a real Switch Online controller (release checklist H7). Aurora's binding layer takes a held axis again only when it moves after a deadzone change (the test
returns the stick to the centre first); a player who changes a deadzone in the menu with the stick held sees it at the next movement.

## Card menu jumps (2026-10-31, lane JUMPLAYER)

With new monsters the monster grid of the card menu (mode 4: Team Make Up in the story, scene 1, and the challenge, scene 2) can hold
thousands of entries (9,986 with the cap mod: 3,329 rows); the game's own main stick pages 4 rows a repeat and needs 1,671 frames held
(56 s) to reach the end. A port layer (`src/port_cardjump.c`) adds faster ways. It sets the game's own grid state between ticks
(`CardMenu.grid_top`, 16-bit on the PC, `grid_row`, `grid_col`, within `card_grid_last()`) and plays the game's own sounds (0x9004, the
grid's page step, when the grid scrolled; 0x9006, a D-pad step, when only the cursor moved; 0x900A when a number finds nothing). No pad
input is faked and nothing in `decomp/src/` changed.

| Input | What it does |
|---|---|
| Page Up / Page Down | a screen of rows (4), the cursor keeps its place on the screen; at the first or last screen the cursor goes to the top or bottom row |
| Home / End | the first / the last entry |
| digits (top row or keypad) | open a small prompt over the grid, "Go to No.: 52_"; Enter (or keypad Enter) or 1.5 s without a key confirms, Backspace deletes, Esc cancels |
| Z + main stick up / down (gamepad) | the game's own page step, ten times as far: 40 rows a repeat (the end of a 9,986 grid in 175 frames held) |
| Z + main stick left / right | the first / the last entry |

**The number follows the active sort** (`sort_key[0]`, the key the list is sorted by; L and R change it): it goes to the first entry, in
the list's own order, that reaches the number as the key orders. For the keys that sort lowest first (book order: `book_order`, the
default; name order: `alpha_order`; level) that is the first value at or above the number; for the keys that sort highest first (HP, ATK,
DEF, energy) the first at or below it, so the cursor lands where the number sits in the list (HP 600 lands on the first monster with 600
or less). Entries whose value the grid does not show (not seen: the comparators sort them last) are skipped; past every value the jump
goes to the last entry that shows one; when none does, the cursor stays and the game's refusal sound plays. The two keys the grid shows
as icons (class, affinity) have no number: there the number is the entry's place in the list (1 = the first), and the prompt says "Go to
entry". The prompt names the key ("No.", "Name No.", "Level", "HP", "ATK", "DEF", "Energy"). The number shown while X is held is the
second key's; the jump still follows the first, which orders the list.

**Where the cursor lands:** the grid scrolls only when the entry's row is not on the screen, then so that the row is the top one (or as far
as the last first row allows). The layer writes only what the game's own D-pad and stick can reach (any cell of the visible rows, the first
row 0 to `card_grid_last()`), so it never puts the cursor where the game's input could not; whether the entry may be picked stays the
game's decision (`cmenu_build_text_page` disables DECIDE for a monster not owned or already in a formation).

**When it acts:** only on the grid (mode 4 of scenes 1 and 2, not the ranking-only entry), never in the other card menu modes (formation,
details, skills) or other scenes. Keys arrive as events and wait in a small queue (32) until the game itself takes input in the grid (the
page fully in, `page_fade >= 0x80`, and the selection box at rest, `ui_box_moving(-1) == 0`, as `cmenu_update` checks); the queue and the
prompt are dropped when the menu leaves the grid. The prompt waits while the settings menu is open. The gamepad combinations are read right
after `scene_update`, from the pad the game just used: Z with a stick page the game made goes 36 rows further the same way (the game's own
4 rows and its sound come first, so the bounds and the input gates are the game's); Z with the stick sideways (unused by the grid; only a
push that is more sideways than vertical) goes to an end.

**Why these inputs:** in mode 4 the game uses the D-pad (cursor), the main stick up and down (pages), L and R (the sort key; with X held the
second key), X held (the second key's numbers), A (pick), B (back), Y (details) and the C stick (the 3D preview). Free are Z, START and the
main stick sideways. Z alone does nothing there, so Z as a modifier changes nothing the game does; the stick sideways alone stays unused
(only with Z, so a sloppy diagonal push while paging cannot jump). On the keyboard Page Up, Page Down, Home, End, the digits, Backspace and
Esc have no default binding (the layout above); Enter is START, which the grid does not use, so Enter confirms the prompt (it also reaches
the game as START, harmlessly). A key bound to a game input (`input.key.*`), the menu key, the fast-forward key or the flight recorder's key
keeps its job and does not jump; the prompt's own keys (Enter, Backspace, Esc) work while it is up whatever they are bound to. Key
combinations with Alt, Ctrl or the system key are left alone (Alt+Enter is fullscreen).

**The mouse** (experimental, off by default, `mouse.md`) already scrolled the grid one row a wheel notch and by its scroll bar; both wrote
`grid_top` as a byte (`(u8)row`), which wrapped past 255 rows with many new monsters. Fixed (16-bit); self test "the wheel scrolls from
first row 300 to 302".

**Drawing:** the game's own scroll bar (a thumb on a 222-unit track, `grid_top / card_grid_last()`) shows the position well enough as a
fraction, but at thousands of rows one unit of the track is 15 rows. For a list longer than the retail one (more than 177 entries) a small
line under the bar says the entry under the cursor and the list's length ("4,812 / 9,986"); with the retail list nothing is added, so the
picture stays the game's own. The prompt and the line are drawn by the settings menu's overlay (`port_menu.cpp`, `draw_cardjump`), placed in
the card menu's 4:3 picture (always in the middle of the window) and sized with it.

**Setting:** `input.card_jumps` (Controls tab, "Card menu jumps", on by default; the Help tab lists the keys while it is on). On by default
because none of the keys does anything else in that screen; the switch is there for a player who types digits or presses Z there by habit
and wants the console's grid exactly.

**Verification:** self test (`port_selftest_cardjump.c`, 49 checks): every jump's bounds on the retail grid and on 9,986 entries, the
number in each kind of key (ascending, descending, the list place, the game's own book-order sort), the prompt through key events (typing,
Backspace, Esc, Enter, the pause with a test clock, a digit bound to A, another mode, another scene, the setting off, a page still sliding
in, keys in order), the gamepad step (Z with a page, without Z, at the end, sideways, a diagonal push). In the game
(`build/cw/worker_tools/jumplayer/jump_flow.py`, `--autoplay` with `KEY`): the challenge and the story's first Team Make Up, each with the
cap mod (9,986) and without mods (177): End, Home, Page Down and Up, typing 50 and Enter, Esc, 12 and the pause, HP 600 in the HP sort,
Z with the stick (the end of 9,986 in 175 frames held; the stick alone reached row 784 in 400 frames), Z sideways to both ends, the
stick sideways alone doing nothing, the wheel with the mouse on (challenge), nothing on the formation; once in a 16:9 window
(`display.aspect = wide`) for the overlay's place. Not verified: real key presses and a real gamepad by a person.

## Autoplay: a controller process that plays from the game's state (2026-10-09, dev tool)

A timed script (`--input-script`) breaks whenever the game takes a few frames more or less (a movie in front of the title, a fade, a
different random number). `--autoplay` closes the loop without touching the game (`port_autoplay.c`): once per game frame, right after
`port_input_begin_frame` and before the game reads the pad, the game prints one line of its state on **stdout** and waits for one
answer on **stdin**, which becomes the virtual pad status at the PAD source (`port_input_set_virtual`, the same `PADSetVirtualStatus` an
event of an input script uses). Nothing above `PADRead` changes and no game function is called by the tool; the program that answers
is any process, in practice `tools/autoplay.py` (a Python class) and the helpers of `tools/story_play.py`.

```
game -> controller, once per frame:  @S f=123 scene=6 stack=1 fade=0/0 started=1 mv=-1 story=0 mission=0 gold=1000 gd=79a0939d map=0,0 ptr=... u0=... hp0=... nodeown=...
controller -> game, any number of:   SHOT <path>   screenshot of the frame that was presented last
                                     LOG <text>    printed as "[autoplay] <text>"
                                     MOUSE <x> <y>   the mouse goes to a point of the view space (x -320..320 across the 4:3 picture, y 240 at the top;
                                                     MOUSEPM x y in thousandths of the window), MBTN <1|2|3> <0|1> a button, WHEEL <notches> the wheel (mouse.md)
                                     KEY <name>    a keyboard key pressed and released as SDL events (SDL key names: PageDown, End, 5, Return,
                                                   Escape), read at the next event pump; for keys that are not pad inputs (the card menu jumps)
                                     CHEAT <op>    a cheat action, the text of --menu-script's cheat=<op> (on, gold_set:5000, monsters:all:99, ...; cheats.md)
                                     FF <0|1|auto> hold-to-fast-forward forced down / up, or back to the real key and button (fast-forward.md)
                                     TERRAIN       the map scene's 90 x 90 terrain id grid as one line "@T <hex>" (playability.md, "Story runs")
                                     ROSTER        both sides' teams and grown monsters as one line "@R ..." (glitchbot.md)
                                     FLIGHT        saves the flight recorder's frames (flight-recorder.md; with --set dev.flight_enabled=true),
                                                   the capture that also works where SHOT does not (Linux, linux.md; 2026-10-31)
                                     QUIT          the game leaves its loop after this frame
                                     and exactly one line that ends the frame:   PAD [A B X Y Z L R START UP DOWN LEFT RIGHT] [LX=n LY=n CX=n CY=n TL=n TR=n]
```

Since 2026-10-13 the state line also has `lv=team:marshal/monster/monster/monster,...` (the levels of the ten teams, read from the roster; 0 = none), `cheat=enabled,invincible,onehit,blocked,one_hits,actions` (once cheats were switched on), `ff=<speed>` while fast forward is in force and `paused=1` on the pause screen. Since 2026-10-30 (lane GLITCH1) it also has `rng=<state>,<retraces>` (the outcome generator `HSD_Rand`'s state through `HSD_RandSeedPtr`, the word at 0x802849B8 on the console, and `VIGetRetraceCount()`: two lines give the values a frame drew, for `decomp/tools/rng_predict.py` and `decomp/docs/speedrun-notes.md`) and, in the map scene, `mgold=` (the scene's own gold counter, which reaches `GameData` only when the map ends). Since 2026-10-30 (lane GLITCH2, [glitchbot.md](glitchbot.md)) the map scene also has `uwall=side.unit,...` when a switched-on unit's centre is in a 0x63 cell by the game's own `map_terrain_at` (absent otherwise). With `PORT_AUTOPLAY_PRECISE=1` in the environment (2026-10-31,
lane STICKCLAMP, for console comparisons) the map scene's line also has `camf=x,z` (the map camera's focus) and `ptrp=x,z` (the
pointer's position) to four decimals; without it the line is as before, so traces recorded without it stay valid. Since 2026-10-31
(lane JUMPLAYER) the card menu's line has `jump=1,<digits>` while the card menu jumps' number prompt is up (`<digits>` -1 before the
first; absent otherwise).

The state line has numbers only: `f` frame, `scene` (`g_sys.cur_scene`, -2 = a change in progress), `stack`, `fade`, `mv` movie frame, `story`, `mission`, `gold`,
`gd` (CRC-32 of the part of `GameData` that a save holds, so that a load can be compared), `pad=buttons,trigger edges,e<err>,c<connected>,q<queue>`
(what the HSD pad layer holds for port 0, to see whether a press arrived), per scene: the hub (`hub=mode,timer,ctx mode,
pc,wait`; while an event script runs `evt=script,sel<window>,wait<frames>,cmd<group>.<command>.<argument>`: the hub's `pc` stays put for the whole
script, so `evt` is what shows progress), the card dialogs (`save=state,sub,step,substep,msgId,choice,mode,cardResult,shownId`; `shown` is the text on screen), the Team Make Up menu, the map scene (mode and
phase, clock, `mflags`, `popup`, cursor `ptr` and `dest`, `menu`, `sel`, every unit's flags, position and base, the monsters' hit points,
the owner and position of every base, the script's pc) and the battle (phase, queue, hit points and energy of the six monsters). Nothing
of the game's text or pictures. Standard input closing ends the autoplay (the pad is released and the run goes on); a normal run never
reads stdin. The controller runs the game unpaced and muted (`autoplay.py` sets `PORT_TURBO=1` and `--mute`).

## Verification

* `--selftest` (`port_selftest_input.c`, 40 checks): the parser (good scripts, four kinds of malformed ones); a script read
  through `PADRead` frame by frame (START, two buttons, a hold, stick values, a digital L with a trigger value, nothing
  left behind); every key of the layout through real SDL key events (`SDL_PushEvent`, then `aurora_update()`, then
  `PADRead`): 12 buttons, 4 main stick directions, 4 C-stick directions, the analog L from the digital Q, and release.
* A run: `yugioh_fk.exe --disc <image> --input-script "400:START" --shot-dir <dir> --shot 395,500` shows "PUSH START" at frame
  395 and the NEW GAME / LOAD GAME menu at frame 500 (`boot-bringup.md`).

## Not verified

* A real mouse by a human (see `mouse.md`, "What a person should check"): the mouse paths are verified with injected events and synthesised SDL events.
* Real key presses and a real gamepad by a human (the key path is verified with synthesised SDL key events; the
  gamepad path is Aurora's).
* The keyboard layout on a non-US keyboard: bindings are by scancode (physical key position), as Aurora's adapter does.
* Ports 1 to 3 and rumble (`PADControlMotor` is Aurora's).
